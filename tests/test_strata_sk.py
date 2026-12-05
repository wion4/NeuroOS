"""CPU packed-weight decoder: bitwise float32 oracle and optional real pack rows."""
import ctypes as c
import os
from pathlib import Path
import random
import struct
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import neuro

BLOCK = {3: 102, 4: 134, 5: 166, 6: 198, 8: 262}


def f32(value):
    return struct.unpack('<f', struct.pack('<f', value))[0]


def reference(code, raw):
    """Treat payload planes as packed integers, independent of byte-index decoder."""
    output = bytearray()
    for offset in range(0, len(raw), BLOCK[code]):
        header = raw[offset:offset + 6]
        scale = struct.unpack('<e', header[:2])[0]
        payload = raw[offset + 6:offset + BLOCK[code]]
        plane = int.from_bytes(payload[:64 if code == 3 else 128], 'little')
        high = int.from_bytes(payload[64 if code == 3 else 128:], 'little')
        for i in range(256):
            if code == 8:
                value = struct.unpack('b', payload[i:i + 1])[0]
            else:
                width = 2 if code == 3 else 4
                value = (plane >> (width * i)) & ((1 << width) - 1)
                extra = code - width
                if extra:
                    value += ((high >> (extra * i)) & ((1 << extra) - 1)) << width
                value -= ((1 << code) - 1) / 2
            effective = f32(scale * f32(header[2 + i // 64] / 255))
            output.extend(struct.pack('<f', f32(value * effective)))
    return bytes(output)


class StrataSKTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        folder = ROOT / 'build/strata-sk-tests'
        folder.mkdir(parents=True, exist_ok=True)
        clang = neuro.tool('CLANG', 'clang', [r'C:\Program Files\LLVM\bin\clang.exe'])
        linker = neuro.tool('LLD_LINK', 'lld-link', [r'C:\Program Files\LLVM\bin\lld-link.exe'])
        # Microsoft's ABI declares this marker whenever a TU uses floating point.
        marker = folder / 'marker.c'
        marker.write_text('int _fltused;\n')
        objects = []
        for source in (ROOT / 'ports/strata/sk.c', marker):
            obj = folder / (source.stem + '.obj')
            subprocess.run([clang, '--target=x86_64-pc-windows-msvc', '-march=x86-64',
                '-mno-avx', '-mno-fma', '-ffp-contract=off', '-O2', '-ffreestanding',
                '-fno-builtin', '-fno-stack-protector', '-Wall', '-Wextra', '-Werror',
                '-c', str(source), '-o', str(obj)], check=True)
            objects.append(str(obj))
        subprocess.run([linker, '/dll', '/noentry', '/nodefaultlib', *objects,
            '/export:strata_sk_decode', '/export:strata_sk_row_bytes',
            '/out:' + str(folder / 'sk.dll')], check=True)
        cls.lib = c.CDLL(str(folder / 'sk.dll'))
        cls.lib.strata_sk_decode.argtypes = [c.c_uint, c.c_void_p, c.c_size_t,
                                             c.c_void_p, c.c_size_t]
        cls.lib.strata_sk_decode.restype = c.c_long
        cls.lib.strata_sk_row_bytes.argtypes = [c.c_uint, c.c_size_t, c.c_void_p]
        cls.lib.strata_sk_row_bytes.restype = c.c_long

    def decode(self, code, raw, count=None):
        if count is None:
            count = len(raw) // BLOCK[code] * 256
        data = c.create_string_buffer(raw)
        guarded = (c.c_ubyte * (count * 4 + 8))()
        c.memset(c.addressof(guarded), 0xa5, c.sizeof(guarded))
        result = self.lib.strata_sk_decode(code, data, len(raw), c.byref(guarded, 4), count)
        self.assertEqual(bytes(guarded[:4]) + bytes(guarded[-4:]), b'\xa5' * 8)
        return result, bytes(guarded[4:-4])

    def test_packed_rows_match_every_output_bit(self):
        rng = random.Random(58291)
        for code, size in BLOCK.items():
            # Distinct signs, subnormals, negative zero and all four subscales.
            raw = b''.join(struct.pack('<H4B', half, 0, 1, 127, 255) +
                rng.randbytes(size - 6) for half in (0x0001, 0x8000, 0x3555, 0xbc00))
            result, output = self.decode(code, raw)
            self.assertEqual(result, 0)
            self.assertEqual(output, reference(code, raw), code)

    def test_every_finite_half_scale(self):
        halves = [n for n in range(65536) if n & 0x7c00 != 0x7c00]
        for start in range(0, len(halves), 512):
            batch = halves[start:start + 512]
            raw = b''.join(struct.pack('<H4B', n, 255, 255, 255, 255) + b'\1' * 256
                           for n in batch)
            result, output = self.decode(8, raw)
            self.assertEqual(result, 0)
            for i, half in enumerate(batch):
                expected = struct.pack('<f', struct.unpack('<e', struct.pack('<H', half))[0])
                self.assertEqual(output[i * 1024:i * 1024 + 4], expected, half)

    def test_bad_scale_in_later_block_preserves_entire_output(self):
        good = struct.pack('<H4B', 0x3c00, 255, 255, 255, 255) + b'\1' * 256
        for half in (0x7c00, 0x7c01, 0x7fff, 0xfc00, 0xffff):
            bad = struct.pack('<H', half) + good[2:]
            result, output = self.decode(8, good + bad)
            self.assertEqual(result, -22)
            self.assertEqual(output, b'\xa5' * len(output))

    def test_bounds_and_unsupported_codes_preserve_outputs(self):
        raw = b'\0' * BLOCK[8]
        for code, data, count in ((8, raw, 255), (8, raw[:-1], 256),
                                   (8, raw + b'\0', 256), (7, raw, 256), (2, raw, 256)):
            result, output = self.decode(code, data, count)
            self.assertEqual(result, -22)
            self.assertEqual(output, b'\xa5' * len(output))
        size = c.c_size_t(123)
        self.assertEqual(self.lib.strata_sk_row_bytes(8, (1 << 64) - 256, c.byref(size)), -75)
        self.assertEqual(size.value, 123)
        self.assertEqual(self.lib.strata_sk_row_bytes(8, 256, None), -22)
        self.assertEqual(self.lib.strata_sk_decode(8, None, 262, None, 256), -22)

    @unittest.skipUnless(os.environ.get('NEUROOS_MODEL_PACK'), 'local model path not supplied')
    def test_actual_pack_rows(self):
        path = Path(os.environ['NEUROOS_MODEL_PACK'])
        with path.open('rb') as image:
            header = image.read(4096)
            self.assertEqual(header[:8], b'STRATA\0\1')
            self.assertEqual(struct.unpack_from('<H', header, 14)[0], 6)
            sections = [struct.unpack_from('<QQ32sIIQ', header, 32 + i * 64)
                        for i in range(6)]
            offset, length = sections[3][:2]
            self.assertLessEqual(length, 1024 * 1024)
            image.seek(offset)
            directory = image.read(length)
            self.assertEqual(len(directory), length)
            checked = set()
            for i in range(length // 32):
                expert = struct.unpack_from('<HBBHHQIIII', directory, i * 32)
                if not expert[6]:
                    continue
                for code, row_offset, columns in ((expert[1], expert[5] + 1024, 2048),
                                                  (expert[2], expert[5] + expert[7], 512)):
                    if code in checked:
                        continue
                    self.assertIn(code, BLOCK)
                    size = BLOCK[code] * (columns // 256)
                    self.assertLessEqual(row_offset + size, sections[4][1])
                    image.seek(sections[4][0] + row_offset)
                    raw = image.read(size)
                    self.assertEqual(len(raw), size)
                    result, output = self.decode(code, raw)
                    self.assertEqual(result, 0)
                    self.assertEqual(output, reference(code, raw), (i, code))
                    checked.add(code)
                if checked == set(BLOCK):
                    break
            self.assertEqual(checked, set(BLOCK))


if __name__ == '__main__':
    unittest.main(verbosity=2)
