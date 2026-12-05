"""Software fmaf, exact integer arithmetic, and pinned upstream CPU matvec."""
import ctypes as c
import json
import os
from pathlib import Path
import random
import struct
import unittest
from strata_numeric import ROOT, PIN, numeric_library, oracle_library
from strata_matrix_fixture import exact_fma_bits, dot_reference, matrices, vector
from test_strata_sk import BLOCK


def bits(value):
    return struct.pack('<f', value)


class NumericTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.folder = ROOT / 'build/strata-matvec-tests'
        cls.folder.mkdir(parents=True, exist_ok=True)
        cls.lib = c.CDLL(str(numeric_library(cls.folder)))
        cls.lib.numeric_fma_bits.argtypes = [c.c_uint32] * 3
        cls.lib.numeric_fma_bits.restype = c.c_uint32
        cls.lib.numeric_env.argtypes = [c.c_uint32, c.c_uint]
        cls.lib.numeric_env.restype = c.c_uint32
        cls.lib.strata_sk_matvec.argtypes = [c.c_uint, c.c_void_p, c.c_size_t, c.c_size_t,
                                           c.c_size_t, c.c_void_p, c.c_void_p]
        cls.lib.strata_sk_matvec.restype = c.c_long
        oracle = oracle_library(cls.folder)
        cls.oracle = c.CDLL(str(oracle)) if oracle else None
        if cls.oracle:
            cls.oracle.oracle_dot.argtypes = [c.c_uint, c.c_void_p, c.c_int, c.c_void_p]
            cls.oracle.oracle_dot.restype = c.c_float
            cls.oracle.oracle_fma_bits.argtypes = [c.c_uint32] * 3
            cls.oracle.oracle_fma_bits.restype = c.c_uint32

    def matvec(self, code, raw, rows, columns, values):
        weight = c.create_string_buffer(raw)
        activation = (c.c_float * len(values))(*values)
        guarded = (c.c_ubyte * (rows * 4 + 8))()
        c.memset(c.addressof(guarded), 0xa5, c.sizeof(guarded))
        result = self.lib.strata_sk_matvec(code, weight, len(raw), rows, columns,
                                           activation, c.byref(guarded, 4))
        self.assertEqual(bytes(guarded[:4]) + bytes(guarded[-4:]), b'\xa5' * 8)
        return result, bytes(guarded[4:-4]), weight, activation

    def test_exact_fma_integer_oracle(self):
        rng = random.Random(53734)
        cases = [(rng.getrandbits(32), rng.getrandbits(32), rng.getrandbits(32))
                 for _ in range(50000)]
        cases = [v for v in cases if all(n & 0x7f800000 != 0x7f800000 for n in v)]
        # Product exactly at a float midpoint; tiny z is lost in float64 addition.
        cases += [(0x3f800000 + n, 0x3fc00000, tiny)
                  for n in range(1, 256, 2) for tiny in (0x0d800000, 0x8d800000)]
        cases += [(0x03800000, 0x03800000, 1), (0x3f800001, 0x3f7ffffe, 0xbf800000),
                  (0, 0x80000000, 0x80000000), (1, 1, 0x80000001)]
        for inputs in cases:
            expected = exact_fma_bits(*inputs)
            self.assertEqual(self.lib.numeric_fma_bits(*inputs), expected, tuple(map(hex, inputs)))
            if self.oracle:
                self.assertEqual(self.oracle.oracle_fma_bits(*inputs), expected)
        type(self).fma_cases = len(cases)

    def test_nonfinite_inputs_remain_ieee_in_internal_fma(self):
        result = self.lib.numeric_fma_bits(0x7f800000, 0, 0)
        self.assertEqual(result & 0x7f800000, 0x7f800000)
        self.assertNotEqual(result & 0x7fffff, 0)
        self.assertEqual(self.lib.numeric_fma_bits(0x7f800000, 0x3f800000, 0), 0x7f800000)

    def test_validation_and_late_errors_preserve_output(self):
        good = struct.pack('<H4B', 0x3c00, 255, 255, 255, 255) + b'\1' * 256
        for raw, rows, columns, values, error in (
            (good, 1, 255, [1.] * 256, -22), (good[:-1], 1, 256, [1.] * 256, -22),
            (good * 2, 2, 256, [float('nan')] + [1.] * 255, -22),
            (good + b'\0\x7c' + good[2:], 2, 256, [1.] * 256, -22),
            (good * 129, 129, 256, [1.] * 256, -22),
            (good, 128, (((1 << 64) - 1) // 4) & ~255, [1.], -75),
            (good[:6] + bytes(256) + good[:6] + b'\x7f' * 256,
             2, 256, [struct.unpack('<f', b'\xff\xff\x7f\x7f')[0]] * 256, -34)):
            result, output, _, _ = self.matvec(8, raw, rows, columns, values)
            self.assertEqual(result, error)
            self.assertEqual(output, b'\xa5' * len(output))

    def test_unsupported_environment_is_rejected_and_restored(self):
        previous = self.lib.numeric_env(0, 0)
        raw = struct.pack('<H4B', 0x3c00, 255, 255, 255, 255) + b'\1' * 256
        try:
            for changed in (previous | 0x8000, previous | 0x40, previous | 0x2000):
                self.lib.numeric_env(changed, 1)
                result, output, _, _ = self.matvec(8, raw, 1, 256, [1.] * 256)
                self.assertEqual(result, -22)
                self.assertEqual(output, b'\xa5' * 4)
        finally:
            self.lib.numeric_env(previous, 1)

    def test_matvec_matches_unchanged_upstream_cpu(self):
        if not self.oracle:
            self.skipTest('NEUROOS_STRATA_SOURCE not supplied')
        rng = random.Random(45294)
        fixtures = matrices()
        fixtures += [dict(code=code, rows=128, columns=512,
            weights=b''.join(struct.pack('<H4B', 0xb555 if b % 3 else 1, 255, 83, 14, 127) +
                              rng.randbytes(size - 6) for b in range(128 * 2)))
                     for code, size in BLOCK.items()]
        for fixture in fixtures:
            code, rows, columns, raw = (fixture[k] for k in ('code', 'rows', 'columns', 'weights'))
            values = vector(columns, code)
            result, output, weight, activation = self.matvec(code, raw, rows, columns, values)
            self.assertEqual(result, 0)
            stride = len(raw) // rows
            expected = b''.join(bits(self.oracle.oracle_dot(code, c.byref(weight, i * stride),
                                                           columns, activation)) for i in range(rows))
            self.assertEqual(output, expected, (code, rows, columns))

    def test_matvec_matches_independent_integer_reference(self):
        for fixture in matrices():
            code, rows, columns, raw = (fixture[k] for k in ('code', 'rows', 'columns', 'weights'))
            values = vector(columns, code)
            result, output, _, _ = self.matvec(code, raw, rows, columns, values)
            self.assertEqual(result, 0)
            stride = len(raw) // rows
            expected = b''.join(struct.pack('<I', dot_reference(code, raw[i * stride:(i + 1) * stride], values))
                                for i in range(rows))
            self.assertEqual(output, expected, code)


if __name__ == '__main__':
    result = unittest.main(verbosity=2, exit=False).result
    folder = ROOT / 'build/strata-matvec-tests'
    (folder / 'result.json').write_text(json.dumps(dict(passed=result.wasSuccessful(),
        tests=result.testsRun, skipped=len(result.skipped), fma_cases=getattr(NumericTests,'fma_cases',0),
        actual_model_rows=bool(os.environ.get('NEUROOS_MODEL_PACK')),
        upstream_cpu_pin=PIN if os.environ.get('NEUROOS_STRATA_SOURCE') else None,
        native_inference=False), indent=2) + '\n')
    raise SystemExit(not result.wasSuccessful())
