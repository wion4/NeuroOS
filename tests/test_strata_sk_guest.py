"""Decode packed rows inside an ordinary ring-3 .nos using sealed file windows."""
import json
import os
from pathlib import Path
import random
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import neuro
import large_files as pack
from desktop_guest import DesktopGuest
from native_fixture import seed_native_disk
from scoped_fixture import compile_scoped_test
from test_compiler import snapshot_files
from test_strata_sk import BLOCK, reference


def rows():
    model = os.environ.get('NEUROOS_MODEL_PACK')
    if not model:
        rng = random.Random(29637)
        return [(code, (struct.pack('<H4B', 0x3555, 0, 1, 127, 255) +
                       rng.randbytes(size - 6)) * 8) for code, size in BLOCK.items()]
    result = {}
    with Path(model).open('rb') as image:
        header = image.read(4096)
        assert header[:8] == b'STRATA\0\1' and struct.unpack_from('<H', header, 14)[0] == 6
        sections = [struct.unpack_from('<QQ32sIIQ', header, 32 + i * 64) for i in range(6)]
        offset, length = sections[3][:2]
        assert 0 < length <= 1024 * 1024
        image.seek(offset)
        directory = image.read(length)
        assert len(directory) == length
        for i in range(length // 32):
            e = struct.unpack_from('<HBBHHQIIII', directory, i * 32)
            if not e[6]:
                continue
            for code, offset, columns in ((e[1], e[5] + 1024, 2048), (e[2], e[5] + e[7], 512)):
                if code in result:
                    continue
                assert code in BLOCK
                size = BLOCK[code] * (columns // 256)
                assert offset + size <= sections[4][1]
                image.seek(sections[4][0] + offset)
                raw = image.read(size)
                assert len(raw) == size
                result[code] = raw
            if set(result) == set(BLOCK):
                break
    assert set(result) == set(BLOCK)
    return list(sorted(result.items()))


def main():
    folder = ROOT / 'build/strata-sk-guest'
    folder.mkdir(parents=True, exist_ok=True)
    report = folder / 'result.json'
    report.write_text('{"passed":false,"status":"running"}\n')
    blob = bytearray(b'SKR1\0\0\0\0' + struct.pack('<II', 5, 0) + bytes(5 * 32))
    raw_bytes = output_values = 0
    for i, (code, raw) in enumerate(rows()):
        columns = len(raw) // BLOCK[code] * 256
        start = len(blob)
        blob.extend(raw)
        blob.extend(bytes(-len(blob) % 4))
        expected = len(blob)
        blob.extend(reference(code, raw))
        struct.pack_into('<IIIIQQ', blob, 16 + i * 32, code, columns, len(raw), 0, start, expected)
        raw_bytes += len(raw)
        output_values += columns
    fixture = folder / 'rows.bin'
    fixture.write_bytes(blob)
    seed = folder / 'seed-test-only.img'
    disk = folder / 'strata-test-only.img'
    os.environ.update(NEUROOS_DESKTOP='1', NEUROOS_AI_DEMO='0', NEUROOS_BOOTSTRAP_SDK='0',
                      NEUROOS_FS_BACKEND='3', NEUROOS_DATA_DISK=str(disk))
    target = neuro.build()
    app = compile_scoped_test(neuro, target, folder, 'tests/user_strata_sk.c', 'filedemo')
    controller = compile_scoped_test(neuro, target, folder, 'tests/user_strata_sk.c', 'desktop')
    expected_files = seed_native_disk(seed, target, {'sk.nos': app})
    # Replacing only this dedicated generated fixture, never an input or VM disk.
    if disk.exists():
        disk.unlink()
    pack.create_image(disk, [('sk-rows.bin', fixture)], seed)
    desktop = target / 'esp/boot/desktop.nos'
    original = desktop.read_bytes()
    try:
        desktop.write_bytes(controller)
        for mode in ('healthy', 'cold'):
            with DesktopGuest(neuro, target, folder, boot_timeout=50) as guest:
                guest.wait(b'DESKTOP EXIT CLEAN', timeout=60)
                data = guest.log.read_bytes()
                (folder / (mode + '-serial.log')).write_bytes(data)
                assert b'STRATA CPU GUEST PASS' in data, data[-2500:]
                assert b'STRATA CPU FAIL' not in data and b'DESKTOP SESSION FAILED' not in data
            assert snapshot_files(disk) == expected_files
    finally:
        desktop.write_bytes(original)
    report.write_text(json.dumps(dict(passed=True, actual_model_rows=bool(os.environ.get('NEUROOS_MODEL_PACK')),
        raw_bytes=raw_bytes, decoded_values=output_values, native_inference=False,
        checks=['ordinary ring-3 .nos, 128 MiB guest', 'five codecs, exact float32 bits',
                'verified sealed file windows with explicit Read grant',
                'read denial preserves output, cold boot, PMM and FS3 conservation']), indent=2) + '\n')
    print('PASS: native CPU weight decoding, sealed file windows, Read denial and cold boot')


if __name__ == '__main__':
    main()
