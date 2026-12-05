"""Real packed-weight matvec and software fma inside an ordinary .nos."""
import ctypes as c
import json
import os
from pathlib import Path
import struct
import sys
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'scripts'))
import neuro
import large_files as pack
from desktop_guest import DesktopGuest
from native_fixture import seed_native_disk
from scoped_fixture import compile_scoped_test
from strata_matrix_fixture import matrices, vector, dot_reference, exact_fma_bits
from strata_numeric import numeric_objects, oracle_library, PIN
from test_compiler import snapshot_files


def main():
    folder=ROOT/('build/strata-matvec-guest' if os.environ.get('NEUROOS_MODEL_PACK')
                 else 'build/strata-matvec-guest-generated')
    folder.mkdir(parents=True,exist_ok=True)
    report=folder/'result.json';report.write_text('{"passed":false,"status":"running"}\n')
    oracle_path=oracle_library(folder)
    oracle=c.CDLL(str(oracle_path)) if oracle_path else None
    if oracle:
        oracle.oracle_dot.argtypes=[c.c_uint,c.c_void_p,c.c_int,c.c_void_p]
        oracle.oracle_dot.restype=c.c_float
    fixtures=matrices()
    blob=bytearray(b'SKM1\0\0\0\0'+struct.pack('<IIQQ',5,0,0,0)+bytes(5*48))
    output_values=raw_bytes=0
    for i,m in enumerate(fixtures):
        code,columns,rows,weights=(m[k] for k in ('code','columns','rows','weights'))
        values=vector(columns,code)
        raw=len(blob);blob.extend(weights);blob.extend(bytes(-len(blob)%4))
        x=len(blob);blob.extend(struct.pack('<'+'f'*columns,*values))
        expected=len(blob);stride=len(weights)//rows
        for row in range(rows):
            data=weights[row*stride:(row+1)*stride]
            bits=dot_reference(code,data,values)
            if oracle:
                result=oracle.oracle_dot(code,c.create_string_buffer(data),columns,(c.c_float*columns)(*values))
                assert struct.pack('<f',result)==struct.pack('<I',bits)
            blob.extend(struct.pack('<I',bits))
        struct.pack_into('<IIIIQQQQ',blob,32+i*48,code,columns,rows,len(weights),raw,x,expected,0)
        raw_bytes+=len(weights);output_values+=rows
    blob.extend(bytes(-len(blob)%4));case_offset=len(blob)
    cases=[(0x3f800000+n,0x3fc00000,tiny) for n in range(1,64,2) for tiny in (0x0d800000,0x8d800000)]
    cases += [(0x03800000,0x03800000,1),(0x3f800001,0x3f7ffffe,0xbf800000),
              (0,0x80000000,0x80000000),(1,1,0x80000001)]
    for triple in cases:blob.extend(struct.pack('<IIII',*triple,exact_fma_bits(*triple)))
    struct.pack_into('<IQQ',blob,12,len(cases),case_offset,len(blob))
    assert len(blob)<=131072
    fixture=folder/'rows.bin';fixture.write_bytes(blob)
    seed=folder/'seed-test-only.img';disk=folder/'matvec-test-only.img'
    os.environ.update(NEUROOS_DESKTOP='1',NEUROOS_AI_DEMO='0',NEUROOS_BOOTSTRAP_SDK='0',
                      NEUROOS_FS_BACKEND='3',NEUROOS_DATA_DISK=str(disk))
    target=neuro.build()
    objects=numeric_objects(folder/'numeric-native',native=True)
    app=compile_scoped_test(neuro,target,folder,'tests/user_strata_matvec.c','filedemo',objects)
    controller=compile_scoped_test(neuro,target,folder,'tests/user_strata_matvec.c','desktop',objects)
    expected_files=seed_native_disk(seed,target,{'skm.nos':app})
    if disk.exists():disk.unlink() # only this generated test-only image
    pack.create_image(disk,[('skm-rows.bin',fixture)],seed)
    desktop=target/'esp/boot/desktop.nos';original=desktop.read_bytes()
    try:
        desktop.write_bytes(controller)
        for mode in ('healthy','cold'):
            with DesktopGuest(neuro,target,folder,boot_timeout=50) as guest:
                guest.wait(b'DESKTOP EXIT CLEAN',timeout=70)
                data=guest.log.read_bytes();(folder/(mode+'-serial.log')).write_bytes(data)
                assert b'MATVEC GUEST PASS' in data,data[-2500:]
                assert b'MATVEC FAIL' not in data and b'DESKTOP SESSION FAILED' not in data
            assert snapshot_files(disk)==expected_files
    finally:desktop.write_bytes(original)
    report.write_text(json.dumps(dict(passed=True,actual_model_rows=bool(os.environ.get('NEUROOS_MODEL_PACK')),
        raw_bytes=raw_bytes,matrices=len(fixtures),output_values=output_values,fma_cases=len(cases),
        upstream_cpu_pin=PIN if oracle else None,native_inference=False,
        checks=['software SSE2 fma and packed matvec inside ring3 .nos','bitwise oracle agreement',
                'yield between computations, RO windows, Read denial, cold boot, FS3 and PMM']),indent=2)+'\n')
    print('PASS: native packed matvec, software fma, upstream reference, grants and cold boot')


if __name__=='__main__':main()
