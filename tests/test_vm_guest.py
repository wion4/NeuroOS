"""Private high-address regions and read-only file windows in the actual kernel."""
import json
import os
import struct
import sys
import zlib
from large_fixture import ROOT, append_fixture, allocated_bytes, pack
import neuro
from desktop_guest import DesktopGuest
from native_fixture import seed_native_disk
from scoped_fixture import compile_scoped_test
from test_compiler import snapshot_files


def main():
    folder = ROOT / 'build/vm-regions-guest'
    folder.mkdir(parents=True, exist_ok=True)
    report = folder / 'result.json'
    report.write_text('{"passed":false,"status":"running"}\n')
    disk = folder / 'vm-test-only.img'
    os.environ.update(NEUROOS_DESKTOP='1', NEUROOS_AI_DEMO='0', NEUROOS_BOOTSTRAP_SDK='0',
                      NEUROOS_FS_BACKEND='3', NEUROOS_DATA_DISK=str(disk))
    target = neuro.build()
    app = compile_scoped_test(neuro, target, folder, 'tests/user_vm_app.c', 'filedemo')
    controller = compile_scoped_test(neuro, target, folder, 'tests/user_vm_control.c', 'desktop')
    desktop = target / 'esp/boot/desktop.nos'
    original = desktop.read_bytes()
    try:
        desktop.write_bytes(controller)
        for mode in ('healthy', 'cold', 'corrupt'):
            if mode != 'cold':
                expected = seed_native_disk(disk, target, {'vm.nos': app})
                records, _ = append_fixture(disk)
                if mode == 'corrupt':
                    with disk.open('r+b') as image:
                        image.seek(pack.BASE + records[0]['start'] * pack.BLOCK + pack.BLOCK)
                        image.write(b'bad')
                        image.seek(64 * 512)
                        data = bytearray(image.read(258 * 512))
                        payload = data[512:512 + 131264]
                        offset = list(expected).index('sentinel.txt') * 16408 + 24
                        payload[offset:offset + 4] = b'corr'
                        data[512:512 + 131264] = payload
                        struct.pack_into('<Q', data, 24, zlib.crc32(payload))
                        struct.pack_into('<Q', data, 32, zlib.crc32(data[:32]))
                        image.seek(64 * 512); image.write(data)
                    expected['sentinel.txt'] = b'corr'
            with DesktopGuest(neuro, target, folder, boot_timeout=50) as guest:
                guest.wait(b'DESKTOP EXIT CLEAN', timeout=100)
                data = guest.log.read_bytes()
                (folder / (mode + '-serial.log')).write_bytes(data)
                assert b'VM REGION GUEST PASS' in data, data[-3500:]
                assert b'VM APP FAIL' not in data and b'VM CONTROL FAIL' not in data
            assert snapshot_files(disk) == expected
    finally:
        desktop.write_bytes(original)
    report.write_text(json.dumps(dict(passed=True, fixture_allocated_bytes=allocated_bytes(disk),
        checks=['high VA and multi-table region, zeroing and monotonic handles',
                'quota, slots, malformed requests and region page charging',
                'real physical exhaustion rolls back and permits a smaller request',
                'private parent pages and foreign handle rejection', 'RO, NX, unmapped #PF contained',
                'Stop and parent-exit cleanup without PMM leak',
                'read-only file window above 16 GiB, padding and unmap',
                'read denial, bounds and CRC failure roll back allocations',
                'cold boot and original FS3 files preserved']), indent=2) + '\n')
    print('PASS: high-address private VM regions, RO file windows, faults, quota and cleanup')


if __name__ == '__main__':
    main()
