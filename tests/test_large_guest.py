"""Large-file IPC/ATA in a real 128 MiB guest, against a sparse disposable disk."""
import json
import os
import struct
import sys
import subprocess
from large_fixture import ROOT, SIZE, append_fixture, allocated_bytes, pack
import neuro
from desktop_guest import DesktopGuest
from native_fixture import seed_native_disk
from scoped_fixture import compile_scoped_test
from test_compiler import snapshot_files


def main():
    folder = ROOT / 'build/large-file-guest'
    folder.mkdir(parents=True, exist_ok=True)
    report = folder / 'result.json'
    report.write_text('{"passed":false,"status":"running"}\n')
    disk = folder / 'large-test-only.img'
    os.environ.update(NEUROOS_DESKTOP='1', NEUROOS_AI_DEMO='0', NEUROOS_BOOTSTRAP_SDK='0',
                      NEUROOS_FS_BACKEND='3', NEUROOS_DATA_DISK=str(disk))
    target = neuro.build()
    app = compile_scoped_test(neuro, target, folder, 'tests/user_large_app.c', 'filedemo')
    desktop = target / 'esp/boot/desktop.nos'
    original = desktop.read_bytes()
    server = target / 'esp/boot/ramfs.nos'
    original_server = server.read_bytes()
    controller = compile_scoped_test(neuro, target, folder, 'tests/user_large_control.c', 'desktop')
    results = []
    source = b'''#include <neuro.h>
int main(void) {
    uint64_t size = 0;
    unsigned char data[32];
    if (nos_large_size("weights.bin", &size)) return 1;
    if (size != 23ULL * 1024 * 1024 * 1024 + 73) return 2;
    if (nos_large_read("weights.bin", 16ULL << 30, data, 32) != 32) return 3;
    if (data[0] != 94) return 4;
    return 42;
}
'''
    try:
        desktop.write_bytes(controller)
        for mode in ('healthy', 'cold', 'max-payload', 'cancel-pending', 'corrupt'):
            if mode != 'cold':
                expected = seed_native_disk(disk, target, {'large.nos': app, 'largeapi.c': source})
                records, blocks = append_fixture(disk)
                if mode in ('corrupt', 'cancel-pending', 'max-payload'):
                    # The immutable blob is damaged while the guest is off.
                    with disk.open('r+b') as image:
                        if mode == 'corrupt':
                            image.seek(pack.BASE + records[0]['start'] * pack.BLOCK)
                            image.write(b'bad')
                        # Select the corrupt case using only the legacy fixture;
                        # regenerate its checksums before it is imported by FS3.
                        image.seek(64 * 512)
                        data = bytearray(image.read(258 * 512))
                        payload = data[512:512 + 131264]
                        sentinel = list(expected).index('sentinel.txt') * 16408 + 24
                        value = {'corrupt': b'corr', 'cancel-pending': b'pend',
                                 'max-payload': b'maxx'}[mode]
                        payload[sentinel:sentinel + 4] = value
                        import zlib
                        data[512:512 + 131264] = payload
                        struct.pack_into('<Q', data, 24, zlib.crc32(payload))
                        struct.pack_into('<Q', data, 32, zlib.crc32(data[:32]))
                        image.seek(64 * 512)
                        image.write(data)
                    expected['sentinel.txt'] = value
            if mode in ('cancel-pending', 'max-payload'):
                clang = neuro.tool('CLANG', 'clang', [r'C:\Program Files\LLVM\bin\clang.exe'])
                linker = neuro.tool('LD_LLD', 'ld.lld', [r'C:\Program Files\LLVM\bin\ld.lld.exe'])
                obj = folder / 'delayed-server.o'
                subprocess.run([clang, '--target=x86_64-unknown-none-elf', '-O2', '-ffreestanding',
                    '-fno-stack-protector', '-fno-pic', '-fno-pie', '-mno-red-zone', '-mno-avx',
                    '-fno-builtin', '-Wall', '-Wextra', '-Werror',
                    *(['-DBULK_MAX_REPLY=1'] if mode == 'max-payload' else []), '-c',
                    str(ROOT / 'tests/user_bulk_delay_fs.c'), '-o', str(obj)], check=True)
                binary = folder / 'delayed-server.nos'
                subprocess.run([linker, '-nostdlib', '-static', '-z', 'max-page-size=4096',
                    '--build-id=none', '-T', str(ROOT / 'user/linker.ld'),
                    *[str(target / ('ramfs-' + name + '.o')) for name in
                      ('start', 'runtime', 'fs', 'storage', 'fs3', 'large_file')],
                    str(obj), '-o', str(binary)], check=True)
                content = bytearray(binary.read_bytes())
                content[7] = 0x4e
                content[8] = 1
                server.write_bytes(content)
            else:
                server.write_bytes(original_server)
            with DesktopGuest(neuro, target, folder, boot_timeout=50) as guest:
                guest.wait(b'DESKTOP EXIT CLEAN', timeout=70)
                serial = guest.log.read_bytes()
                (folder / (mode + '-serial.log')).write_bytes(serial)
                assert b'LARGE FILE SERVICE READY' in serial, serial[-2500:]
                assert b'LARGE FILE GUEST PASS' in serial, serial[-2500:]
                assert b'LARGE APP FAIL' not in serial and b'LARGE CONTROL FAIL' not in serial
                if mode == 'cancel-pending':
                    markers = (b'FS BULK REPLY HELD', b'BULK REPLY PENDING',
                               b'NATIVE JOB CANCELLED', b'FS BULK REPLY RESUMED',
                               b'NATIVE JOB FS SESSION CLOSED')
                    positions = [serial.index(marker) for marker in markers]
                    assert positions == sorted(positions), serial[-2500:]
                if mode == 'healthy':
                    guest.shell('install-sdk', b'SDK INSTALLED 21 FILES', timeout=60)
                    guest.shell('cc largeapi.c largeapi.nos', b'EXIT CODE 0', timeout=60)
                    guest.shell('run largeapi.nos', b'EXIT CODE 1')
                    guest.shell('runfs largeapi.nos', b'EXIT CODE 42')
                elif mode == 'cold':
                    guest.shell('runfs largeapi.nos', b'EXIT CODE 42')
                (folder / (mode + '-serial.log')).write_bytes(guest.log.read_bytes())
            if mode == 'healthy':
                actual = snapshot_files(disk)
                for name, data in expected.items():
                    assert actual[name] == data
                sdk = json.loads((target / 'sdk/manifest.json').read_text())
                assert set(actual) == set(expected) | {entry['name'] for entry in sdk} | {'largeapi.nos'}
                import hashlib
                for entry in sdk:
                    assert hashlib.sha256(actual[entry['name']]).hexdigest() == entry['sha256']
                expected = actual
            assert snapshot_files(disk) == expected
            results.append(mode)
    finally:
        desktop.write_bytes(original)
        server.write_bytes(original_server)
    report.write_text(json.dumps(dict(passed=True, logical_file_bytes=SIZE, guest_memory_mib=128,
        fixture_allocated_bytes=allocated_bytes(disk),
        scenarios=results, checks=['64-bit sizes and reads above 4/16 GiB', '4096-byte SDK reads',
        'cross-block and EOF', 'exact read grants, wrong-name and write-only denial',
        '4096-byte bulk reply, old receive too short and invalid destinations retain message',
        '8192-byte maximum IPC payload and guard bytes, oversized receive rejected',
        'Stop while bulk reply is in flight drops obsolete body and closes FS session',
        'private snapshot and Stop cleanup', 'block CRC failure isolates immutable data',
        'native C compiler links new SDK API; denied run and successful runfs',
        'cold boot executes the same guest-compiled program',
        'original mutable files and guest PMM cleanup preserved']), indent=2) + '\n')
    print('PASS: 23 GiB large file in 128 MiB guest, restricted IPC, Stop, cold boot and corruption')


if __name__ == '__main__':
    main()
