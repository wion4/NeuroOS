"""Real large-file C backend against bounded, sparse virtual IO fixtures."""
import ctypes as c
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from test_services import Message
from large_fixture import ROOT, SIZE, POSITIONS, append_fixture, pattern, pack
import neuro

READ = c.CFUNCTYPE(c.c_bool, c.c_void_p, c.c_uint32, c.c_void_p)
class BlockReply(c.Structure):
    _fields_ = [('header', Message), ('data', c.c_ubyte * 4096)]


class LargeFileTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.folder = ROOT / 'build/large-file-tests'
        cls.folder.mkdir(parents=True, exist_ok=True)
        clang = neuro.tool('CLANG', 'clang', [r'C:\Program Files\LLVM\bin\clang.exe'])
        linker = neuro.tool('LLD_LINK', 'lld-link', [r'C:\Program Files\LLVM\bin\lld-link.exe'])
        objects = []
        for source in ('user/large_file.c', 'tests/large_file_harness.c', 'kernel/runtime.c'):
            obj = cls.folder / (Path(source).stem + '.obj')
            subprocess.run([clang, '--target=x86_64-pc-windows-msvc', '-O2', '-ffreestanding',
                            '-fno-builtin', '-fno-stack-protector', '-Wall', '-Wextra', '-Werror',
                            '-c', str(ROOT / source), '-o', str(obj)], check=True)
            objects.append(str(obj))
        subprocess.run([linker, '/dll', '/noentry', '/nodefaultlib', *objects,
                        '/export:large_files_sizeof', '/export:large_files_mount',
                        '/export:large_files_handle', '/export:large_files_block',
                        '/out:' + str(cls.folder / 'large.dll')], check=True)
        cls.lib = c.CDLL(str(cls.folder / 'large.dll'))
        cls.lib.large_files_sizeof.restype = c.c_size_t
        cls.lib.large_files_mount.argtypes = [c.c_void_p, c.c_void_p, READ, c.c_uint32]
        cls.lib.large_files_mount.restype = c.c_int
        cls.lib.large_files_handle.argtypes = [c.c_void_p, c.POINTER(Message), c.POINTER(Message)]
        cls.lib.large_files_block.argtypes = [c.c_void_p, c.POINTER(Message), c.POINTER(BlockReply)]
        cls.path = cls.folder / 'large-test-only.img'
        with cls.path.open('wb') as stream:
            pack.make_sparse(stream)
            pack.resize_sparse(stream, pack.BASE)
        cls.records, cls.blocks = append_fixture(cls.path)

    def setUp(self):
        self.stream = self.path.open('rb')
        self.addCleanup(self.stream.close)
        self.overrides = {}
        self.reads = []
        self.fail_sector = None

        @READ
        def read(context, sector, buffer):
            self.reads.append(sector)
            if sector == self.fail_sector:
                return False
            data = self.overrides.get(sector)
            if data is None:
                self.stream.seek(sector * 512)
                data = self.stream.read(512)
            if len(data) != 512:
                return False
            c.memmove(buffer, data, 512)
            return True
        self.read = read
        self.volume = c.create_string_buffer(self.lib.large_files_sizeof())
        self.sectors = self.path.stat().st_size // 512
        self.assertEqual(self.mount(), 1)

    def mount(self, sectors=None):
        return self.lib.large_files_mount(self.volume, None, self.read,
                                         self.sectors if sectors is None else sectors)

    def request(self, op=15, name='weights.bin', offset=0, size=32, edit=None):
        q = Message(op=op, name=name.encode(), size=size)
        c.memmove(c.addressof(q) + Message.data.offset, struct.pack('<Q', offset), 8)
        if edit:
            edit(q)
        before = bytes(q)
        r = Message()
        self.lib.large_files_handle(self.volume, c.byref(q), c.byref(r))
        self.assertEqual(bytes(q), before)
        return r, c.string_at(c.addressof(r) + Message.data.offset, r.size)

    def install_header(self, data):
        for i in range(8):
            self.overrides[pack.BASE // 512 + i] = bytes(data[i * 512:(i + 1) * 512])

    def test_sizes_and_address_boundaries(self):
        r, data = self.request(14, size=0)
        self.assertEqual((r.status, r.size, struct.unpack('<Q', data)[0]), (0, 8, SIZE))
        for i, position in enumerate(POSITIONS):
            r, data = self.request(offset=position + 31)
            self.assertEqual(r.status, 0)
            self.assertEqual(data, pattern(i)[31:63])
        r, data = self.request(offset=4 * 1024**3 - 7)
        self.assertEqual((r.status, data), (0, pattern(1)[-7:] + pattern(2)[:25]))
        for position in (1 * 1024**3, 16 * 1024**3 - 32):
            self.assertEqual(self.request(offset=position)[1], bytes(32))
        r, data = self.request(offset=SIZE - 5)
        self.assertEqual((r.status, data), (0, pattern(4)[68:73]))
        for position in (SIZE, SIZE + 1, 2**64 - 1):
            r, data = self.request(offset=position)
            self.assertEqual((r.status, r.size, data), (0, 0, b''))
        r, data = self.request(14, 'empty.bin', size=0)
        self.assertEqual((r.status, data), (0, bytes(8)))
        self.assertEqual(self.request(name='empty.bin')[0].size, 0)
        self.assertEqual(self.request(name='missing')[0].status, -2)

    def test_bounded_io_and_verified_cache(self):
        self.reads.clear()
        self.assertEqual(self.request(offset=16 * 1024**3)[0].status, 0)
        self.assertEqual(len(self.reads), 9)  # One checksum sector and one data block.
        self.assertEqual(self.request(offset=16 * 1024**3 + 32)[0].status, 0)
        self.assertEqual(len(self.reads), 9)
        self.assertLess(self.lib.large_files_sizeof(), 16384)

    def test_bulk_block_and_corruption_publish_only_a_complete_reply(self):
        q = Message(op=16, name=b'weights.bin', size=4096)
        c.memmove(c.addressof(q) + Message.data.offset, struct.pack('<Q', 16 * 1024**3), 8)
        r = BlockReply()
        self.reads.clear()
        self.lib.large_files_block(self.volume, c.byref(q), c.byref(r))
        self.assertEqual((r.header.status, r.header.size), (0, 4096))
        self.assertEqual(bytes(r.data), pattern(3))
        self.assertEqual(len(self.reads), 9)
        self.assertEqual(self.mount(), 1)
        data_sector = pack.BASE // 512 + self.records[0]['start'] * 8
        self.overrides[data_sector + 8] = b'x' + bytes(511)
        c.memmove(c.addressof(q) + Message.data.offset, struct.pack('<Q', 4090), 8)
        self.lib.large_files_block(self.volume, c.byref(q), c.byref(r))
        self.assertEqual((r.header.status, r.header.size), (-5, 0))
        self.assertEqual(c.string_at(c.addressof(r.header) + Message.data.offset, 32), bytes(32))

    def test_corruption_and_io_error_fail_closed_without_partial_reply(self):
        data_sector = pack.BASE // 512 + self.records[0]['start'] * 8
        self.overrides[data_sector + 8] = b'x' + bytes(511)
        r, _ = self.request(offset=pack.BLOCK - 8)
        self.assertEqual((r.status, r.size, c.string_at(c.addressof(r) + Message.data.offset, 32)),
                         (-5, 0, bytes(32)))
        self.assertEqual(self.request(offset=0)[0].status, -5)
        self.overrides.clear()
        self.assertEqual(self.mount(), 1)
        self.fail_sector = data_sector
        self.assertEqual(self.request()[0].status, -5)
        self.assertEqual(self.request(14, size=0)[0].status, -5)

    def test_headers_are_checked_before_payload_io(self):
        self.stream.seek(pack.BASE)
        original = self.stream.read(pack.BLOCK)
        mutations = ((8, '<I', 2), (16, '<Q', 2**64 - 1), (24, '<I', 33),
                     (28, '<I', 512), (64 + 16, '<Q', 2**64 - 1),
                     (64 + 24, '<Q', 0), (64 + 32, '<Q', 1), (64 + 40, '<I', 1))
        for offset, fmt, value in mutations:
            data = bytearray(original)
            struct.pack_into(fmt, data, offset, value)
            struct.pack_into('<I', data, 12, 0)
            struct.pack_into('<I', data, 12, zlib.crc32(data))
            self.install_header(data)
            self.reads.clear()
            self.assertEqual(self.mount(), -5, offset)
            self.assertEqual(len(self.reads), 8)
        self.install_header(original)
        self.assertEqual(self.mount(self.sectors - 8), -5)
        self.reads.clear()
        self.assertEqual(self.mount(pack.BASE // 512), 0)
        self.assertEqual(self.reads, [])
        self.assertEqual(self.request()[0].status, -2)
        self.install_header(bytes(pack.BLOCK))
        self.assertEqual(self.mount(), 0)

    def test_malformed_requests_do_no_io(self):
        cases = [dict(size=33), dict(op=16), dict(name='../bad'),
                 dict(op=14, size=0, offset=1), dict(edit=lambda q: setattr(q, 'offset', 1)),
                 dict(edit=lambda q: setattr(q, 'status', 1)),
                 dict(edit=lambda q: c.memmove(c.addressof(q) + Message.data.offset + 8, b'x', 1)),
                 dict(edit=lambda q: c.memmove(c.addressof(q) + Message.name.offset, b'a\0hidden', 8))]
        self.reads.clear()
        for case in cases:
            r, _ = self.request(**case)
            self.assertEqual((r.status, r.size), (-22, 0), case)
        self.assertEqual(self.reads, [])

    def test_builder_preserves_seed_and_exclusive_output(self):
        # This payload + its table/header would fill exactly 2**28 sectors,
        # one more than the maximum LBA28 count reported by IDENTIFY.
        with self.assertRaises(ValueError):
            pack.layout([('huge.bin', 33505326 * pack.BLOCK)])
        with tempfile.TemporaryDirectory(dir=self.folder) as temporary:
            folder = Path(temporary)
            source = folder / 'source.bin'
            source.write_bytes(b'hello' * 1001)
            seed = folder / 'seed.img'
            with seed.open('wb') as stream:
                pack.make_sparse(stream)
                stream.write(b'seed')
                pack.resize_sparse(stream, pack.BASE)
            output = folder / 'output.img'
            result = pack.create_image(output, [('small.bin', source)], seed)
            with output.open('rb') as image:
                self.assertEqual(image.read(4), b'seed')
                entry = result['files'][0]
                image.seek(pack.BASE + entry['start'] * pack.BLOCK)
                self.assertEqual(image.read(source.stat().st_size), source.read_bytes())
                original_stream = self.stream
                self.stream = image
                try:
                    self.assertEqual(self.mount(output.stat().st_size // 512), 1)
                    r, data = self.request(14, 'small.bin', size=0)
                    self.assertEqual((r.status, struct.unpack('<Q', data)[0]), (0, 5005))
                    r, data = self.request(name='small.bin', offset=4090)
                    self.assertEqual((r.status, data), (0, source.read_bytes()[4090:4122]))
                finally:
                    self.stream = original_stream
            before = output.stat().st_size
            with self.assertRaises(FileExistsError):
                pack.create_image(output, [('small.bin', source)])
            self.assertEqual(output.stat().st_size, before)
            with self.assertRaises(ValueError):
                pack.create_image(folder / 'invalid.img', [('a', source), ('a', source)])
            self.assertFalse((folder / 'invalid.img').exists())


if __name__ == '__main__':
    unittest.main(verbosity=2)
