"""Sparse 23 GiB fixture with distinct sentinels above the old address limits."""
import struct
import sys
import ctypes
import os
from pathlib import Path
import zlib
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import large_files as pack

SIZE = 23 * 1024**3 + 73
POSITIONS = (0, 1024**3 * 4 - 4096, 1024**3 * 4,
             1024**3 * 16, 1024**3 * 23)


def pattern(index):
    return bytes((i * 13 + index * 29 + 7) & 255 for i in range(pack.BLOCK))


def allocated_bytes(path):
    if os.name != 'nt':
        return path.stat().st_blocks * 512
    high = ctypes.c_ulong()
    function = ctypes.WinDLL('kernel32', use_last_error=True).GetCompressedFileSizeW
    function.argtypes = [ctypes.c_wchar_p, ctypes.POINTER(ctypes.c_ulong)]
    function.restype = ctypes.c_ulong
    ctypes.set_last_error(0)
    low = function(str(path.resolve()), ctypes.byref(high))
    if low == 0xffffffff and ctypes.get_last_error():
        raise ctypes.WinError(ctypes.get_last_error())
    return low | high.value << 32


def append_fixture(path):
    records, blocks = pack.layout([('weights.bin', SIZE), ('empty.bin', 0)])
    record = records[0]
    marked = {offset // pack.BLOCK: pattern(i) for i, offset in enumerate(POSITIONS)}
    with path.open('r+b') as image:
        pack.make_sparse(image)
        pack.resize_sparse(image, pack.BASE + blocks * pack.BLOCK)
        assert allocated_bytes(path) < 128 * 1024**2, 'Sparse EOF allocated physical payload'
        image.seek(pack.BASE + record['table'] * pack.BLOCK)
        zero_crc = struct.pack('<I', zlib.crc32(bytes(pack.BLOCK)))
        remaining = record['blocks']
        while remaining:
            count = min(remaining, 65536)
            image.write(zero_crc * count)
            remaining -= count
        for index, content in marked.items():
            used = min(pack.BLOCK, SIZE - index * pack.BLOCK)
            padded = content[:used].ljust(pack.BLOCK, b'\0')
            image.seek(pack.BASE + (record['start'] + index) * pack.BLOCK)
            image.write(padded)
            image.seek(pack.BASE + record['table'] * pack.BLOCK + index * 4)
            image.write(struct.pack('<I', zlib.crc32(padded)))
        image.seek(pack.BASE)
        image.write(pack.header(records, blocks))
    assert allocated_bytes(path) < 128 * 1024**2, 'Fixture exceeded physical allocation bound'
    return records, blocks
