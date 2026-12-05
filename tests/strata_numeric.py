"""Build the portable numeric C and an optional unchanged, pinned C++ oracle."""
from pathlib import Path
import os
import subprocess
import sys
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import neuro
PIN = 'f60fcb314f0e6e58f0609fbcd1b1e83eb263e800'


def numeric_objects(folder, native=False):
    folder.mkdir(parents=True, exist_ok=True)
    clang = neuro.tool('CLANG', 'clang', [r'C:\Program Files\LLVM\bin\clang.exe'])
    objects = []
    sources = ['ports/strata/sk.c', 'ports/strata/matvec.c', 'vendor/musl-1.2.5/fmaf.c']
    if not native:
        sources.append('tests/strata_numeric_harness.c')
    for source in sources:
        obj = folder / (Path(source).stem + ('.o' if native else '.obj'))
        flags = ['--target=' + ('x86_64-unknown-none-elf' if native else 'x86_64-pc-windows-msvc'),
                 '-std=c11', '-O2', '-march=x86-64', '-mno-avx', '-mno-fma', '-ffp-contract=off',
                 '-ffreestanding', '-fno-builtin', '-fno-stack-protector', '-Wall', '-Wextra', '-Werror']
        if native:
            flags += ['-fno-pic', '-fno-pie', '-mno-red-zone']
        if source.endswith('/fmaf.c'):
            flags += ['-Dfmaf=strata_fmaf', '-I' + str(ROOT / 'ports/strata/math')]
        subprocess.run([clang, *flags, '-c', str(ROOT / source), '-o', str(obj)], check=True)
        objects.append(obj)
    return objects


def numeric_library(folder):
    objects = numeric_objects(folder)
    linker = neuro.tool('LLD_LINK', 'lld-link', [r'C:\Program Files\LLVM\bin\lld-link.exe'])
    output = folder / 'numeric.dll'
    exports = ('numeric_fma_bits', 'numeric_env', 'strata_sk_dot', 'strata_sk_matvec')
    subprocess.run([linker, '/dll', '/noentry', '/nodefaultlib', *map(str, objects),
                    *('/export:' + name for name in exports), '/out:' + str(output)], check=True)
    return output


def oracle_library(folder):
    source = os.environ.get('NEUROOS_STRATA_SOURCE')
    if not source:
        return None
    source = Path(source).resolve()
    # Compare every directly compiled upstream file to its pinned Git object.
    files = ['engine/src/q4lite/' + n for n in ('q4_moe_cpu.cpp', 'q4_moe_cpu.hpp', 'q4_codec.hpp')]
    for name in files:
        exact = subprocess.check_output(['git', '-C', str(source), 'show', PIN + ':' + name])
        assert (source / name).read_bytes().replace(b'\r\n', b'\n') == exact.replace(b'\r\n', b'\n'), \
            'Upstream oracle source differs from pin: ' + name
    vc = Path(os.environ.get('NEUROOS_ORACLE_MSVC',
        'C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Tools/MSVC/14.29.30133'))
    sdk = Path(os.environ.get('NEUROOS_ORACLE_WINSDK', 'C:/Program Files (x86)/Windows Kits/10'))
    sdkver = os.environ.get('NEUROOS_ORACLE_WINSDK_VERSION', '10.0.19041.0')
    includes = [vc / 'include', *(sdk / 'Include' / sdkver / n for n in ('ucrt', 'shared', 'um'))]
    assert all(p.is_dir() for p in includes), 'C++ oracle needs installed MSVC/Windows SDK headers'
    wrapper = folder / 'oracle.cpp'
    wrapper.write_text('''#include <cmath>
#include "q4_moe_cpu.hpp"
extern "C" __declspec(dllexport) float oracle_dot(unsigned code, const uint8_t* row, int n, const float* x) {
    return strata::q4lite::cpu::dot_row(code, row, n, x);
}
extern "C" __declspec(dllexport) uint32_t oracle_fma_bits(uint32_t a, uint32_t b, uint32_t c) {
    union U { uint32_t bits; float value; }; U x{a},y{b},z{c},out;
    out.value = std::fmaf(x.value,y.value,z.value); return out.bits;
}
''')
    clang = neuro.tool('CLANG_CL', 'clang-cl', [r'C:\Program Files\LLVM\bin\clang-cl.exe'])
    objects = []
    for src in (wrapper, source / files[0]):
        obj = folder / (src.stem + '.obj')
        args = [clang, '/nologo', '/MD', '/EHsc', '/std:c++20', '/O2', '/fp:strict',
                '/clang:-mno-avx', '/clang:-mno-fma', '/clang:-ffp-contract=off',
                '/clang:-fno-builtin-fmaf', '/I' + str(source / 'engine/src/q4lite')]
        args += ['/imsvc' + str(p) for p in includes]
        subprocess.run([*args, '/c', str(src), '/Fo' + str(obj)], check=True)
        objects.append(obj)
    linker = neuro.tool('LLD_LINK', 'lld-link', [r'C:\Program Files\LLVM\bin\lld-link.exe'])
    output = folder / 'oracle.dll'
    libraries = [vc / 'lib/x64', *(sdk / 'Lib' / sdkver / n / 'x64' for n in ('ucrt', 'um'))]
    subprocess.run([linker, '/dll', *map(str, objects), *('/libpath:' + str(p) for p in libraries),
                    '/out:' + str(output)], check=True)
    return output
