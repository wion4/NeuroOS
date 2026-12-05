"""Create a NEW virtual image containing FS3 and immutable 64-bit data files."""
import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import zlib

BLOCK = 4096
BASE = 64 * 1024 * 1024
# IDENTIFY words 60/61 can advertise 0x0fffffff sectors. Leave the final
# sector outside the builder's bound so the aligned image mounts at that cap.
MAX_BYTES = ((1 << 28) - 1) * 512
MAGIC = b'NEUROLF1'
MAX_FILES = 32


def layout(entries):
    """Return canonical extents from (short_name, uint64_size) pairs."""
    if len(entries) > MAX_FILES:
        raise ValueError('At most 32 large files per image')
    result = []
    names = set()
    next_block = 1
    for name, size in entries:
        if not re.fullmatch(r'[A-Za-z0-9_-][A-Za-z0-9_.-]{0,14}', name, re.ASCII) or name in names:
            raise ValueError(f'Invalid or duplicate large-file name: {name}')
        if not isinstance(size, int) or size < 0 or size > MAX_BYTES - BASE:
            raise ValueError('Large-file size out of range')
        names.add(name)
        blocks = (size + BLOCK - 1) // BLOCK
        table_blocks = (blocks + 1023) // 1024
        result.append(dict(name=name, size=size, table=next_block,
                           start=next_block + table_blocks, blocks=blocks))
        next_block += table_blocks + blocks
    if BASE + next_block * BLOCK > MAX_BYTES:
        raise ValueError('Image exceeds the current LBA28 address space')
    return result, next_block


def header(records, blocks):
    data = bytearray(BLOCK)
    struct.pack_into('<8sIIQII', data, 0, MAGIC, 1, 0, blocks, len(records), BLOCK)
    for i, record in enumerate(records):
        struct.pack_into('<16sQQQ', data, 64 + i * 64, record['name'].encode('ascii'),
                         record['size'], record['table'], record['start'])
    struct.pack_into('<I', data, 12, zlib.crc32(data))
    return data


def make_sparse(stream):
    # On Windows truncate alone reserves physical clusters for the entire file.
    if os.name == 'nt':
        import msvcrt
        handle = msvcrt.get_osfhandle(stream.fileno())
        returned = ctypes.c_ulong()
        device_io = ctypes.WinDLL('kernel32', use_last_error=True).DeviceIoControl
        device_io.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_void_p,
                              ctypes.c_ulong, ctypes.c_void_p, ctypes.c_ulong,
                              ctypes.POINTER(ctypes.c_ulong), ctypes.c_void_p]
        device_io.restype = ctypes.c_int
        if not device_io(handle, 0x900C4, None, 0, None, 0, ctypes.byref(returned), None):
            raise ctypes.WinError(ctypes.get_last_error())


def resize_sparse(stream, size):
    """Set logical EOF without the Windows CRT's zero-filling _chsize_s."""
    stream.flush()
    if os.name == 'nt':
        import msvcrt
        handle = msvcrt.get_osfhandle(stream.fileno())
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        seek = kernel.SetFilePointerEx
        seek.argtypes = [ctypes.c_void_p, ctypes.c_longlong,
                         ctypes.POINTER(ctypes.c_longlong), ctypes.c_ulong]
        seek.restype = ctypes.c_int
        end = kernel.SetEndOfFile
        end.argtypes = [ctypes.c_void_p]
        end.restype = ctypes.c_int
        position = stream.tell()
        if not seek(handle, size, None, 0) or not end(handle):
            raise ctypes.WinError(ctypes.get_last_error())
        stream.seek(position)
    else:
        stream.truncate(size)


def create_image(output, sources, seed=None):
    output = Path(output).resolve()
    if output.suffix.lower() != '.img':
        raise ValueError('Output must be a new .img file')
    sources = [(name, Path(path).resolve()) for name, path in sources]
    if any(not path.is_file() for _, path in sources):
        raise ValueError('Every input must be an existing regular file')
    records, blocks = layout([(name, path.stat().st_size) for name, path in sources])
    if seed is not None:
        seed = Path(seed).resolve()
        if not seed.is_file() or seed.stat().st_size < BASE:
            raise ValueError('Seed must contain an existing 64 MiB virtual FS3 image')
    # Exclusive creation also rejects existing images and live VM disks.
    with output.open('x+b') as image:
        try:
            make_sparse(image)
            resize_sparse(image, BASE + blocks * BLOCK)
            if seed is not None:
                with seed.open('rb') as original:
                    for _ in range(BASE // (1024 * 1024)):
                        data = original.read(1024 * 1024)
                        if len(data) != 1024 * 1024:
                            raise OSError('Seed changed during import')
                        image.write(data)
            for record, (_, path) in zip(records, sources):
                digest = hashlib.sha256()
                with path.open('rb') as source:
                    before = os.fstat(source.fileno())
                    if before.st_size != record['size']:
                        raise OSError('Source changed before import')
                    image.seek(BASE + record['start'] * BLOCK)
                    table = bytearray()
                    for index in range(record['blocks']):
                        needed = min(BLOCK, record['size'] - index * BLOCK)
                        data = source.read(needed)
                        if len(data) != needed:
                            raise OSError('Source shortened during import')
                        digest.update(data)
                        padded = data.ljust(BLOCK, b'\0')
                        image.write(padded)
                        table.extend(struct.pack('<I', zlib.crc32(padded)))
                    after = os.fstat(source.fileno())
                    if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
                        raise OSError('Source changed during import')
                image.seek(BASE + record['table'] * BLOCK)
                image.write(table)
                record['sha256'] = digest.hexdigest()
            image.flush()
            os.fsync(image.fileno())
            image.seek(BASE)
            image.write(header(records, blocks))
            image.flush()
            os.fsync(image.fileno())
        except BaseException:
            # Only the file exclusively created by this call is removed.
            image.close()
            output.unlink()
            raise
    return dict(image=str(output), bytes=BASE + blocks * BLOCK, files=records)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--seed', type=Path, help='Copy the first 64 MiB of a powered-off virtual image')
    parser.add_argument('--file', action='append', required=True, metavar='NAME=PATH')
    args = parser.parse_args()
    sources = []
    for entry in args.file:
        name, separator, path = entry.partition('=')
        if not separator:
            parser.error('--file requires NAME=PATH')
        sources.append((name, path))
    print(json.dumps(create_image(args.output, sources, args.seed), indent=2))


if __name__ == '__main__':
    main()
