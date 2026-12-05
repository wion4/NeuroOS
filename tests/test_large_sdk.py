"""One block RPC, legacy kernel/server fallback, and strict response validation."""
import ctypes as c
from pathlib import Path
import subprocess
import sys
import unittest
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import neuro


class LargeSDKTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        folder = ROOT / 'build/large-sdk-tests'
        folder.mkdir(parents=True, exist_ok=True)
        clang = neuro.tool('CLANG', 'clang', [r'C:\Program Files\LLVM\bin\clang.exe'])
        linker = neuro.tool('LLD_LINK', 'lld-link', [r'C:\Program Files\LLVM\bin\lld-link.exe'])
        objects = []
        for source in ('user/file.c', 'tests/large_sdk_harness.c', 'kernel/runtime.c'):
            obj = folder / (Path(source).stem + '.obj')
            subprocess.run([clang, '--target=x86_64-pc-windows-msvc', '-DNEUROOS_HOST_ABI',
                '-O2', '-ffreestanding', '-fno-builtin', '-fno-stack-protector',
                '-Wall', '-Wextra', '-Werror', '-c', str(ROOT / source), '-o', str(obj)], check=True)
            objects.append(str(obj))
        exports = ('nos_large_read', 'large_sdk_reset', 'large_sdk_sends',
                   'large_sdk_bulk_receives', 'large_sdk_legacy_receives')
        subprocess.run([linker, '/dll', '/noentry', '/nodefaultlib', *objects,
            *('/export:' + name for name in exports), '/out:' + str(folder / 'sdk.dll')], check=True)
        cls.lib = c.CDLL(str(folder / 'sdk.dll'))
        cls.lib.nos_large_read.argtypes = [c.c_char_p, c.c_uint64, c.c_void_p, c.c_uint]
        cls.lib.nos_large_read.restype = c.c_long
        cls.lib.large_sdk_reset.argtypes = [c.c_uint]

    def read(self, mode, count=4096):
        self.lib.large_sdk_reset(mode)
        data = (c.c_ubyte * 4098)(*[0xa5] * 4098)
        result = self.lib.nos_large_read(b'weights.bin', 16 << 30, c.byref(data, 1), count)
        self.assertEqual((data[0], data[4097]), (0xa5, 0xa5))
        return result, bytes(data[1:4097])

    def test_one_request_for_a_verified_block(self):
        result, data = self.read(0)
        self.assertEqual(result, 4096)
        self.assertEqual(data, bytes((i * 13 + 7) & 255 for i in range(4096)))
        self.assertEqual(self.lib.large_sdk_sends(), 1)
        self.assertEqual(self.lib.large_sdk_bulk_receives(), 1)
        self.assertEqual(self.lib.large_sdk_legacy_receives(), 0)

    def test_old_kernel_and_old_server_keep_the_existing_sdk_contract(self):
        for mode, sends, receives in ((1, 128, 0), (2, 129, 1)):
            result, data = self.read(mode)
            self.assertEqual(result, 4096)
            self.assertEqual(data, bytes((i * 13 + 7) & 255 for i in range(4096)))
            self.assertEqual(self.lib.large_sdk_sends(), sends)
            self.assertEqual(self.lib.large_sdk_bulk_receives(), receives)
            self.assertEqual(self.lib.large_sdk_legacy_receives(), 128)

    def test_errors_and_malformed_replies_do_not_change_output(self):
        for mode, code in ((3, -5), (4, -5), (5, -5), (6, -5), (7, -1)):
            result, data = self.read(mode)
            self.assertEqual(result, code)
            self.assertEqual(data, b'\xa5' * 4096)
        result, data = self.read(0, 0)
        self.assertEqual(result, 0)
        self.assertEqual(self.lib.large_sdk_sends(), 0)
        self.assertEqual(data, b'\xa5' * 4096)


if __name__ == '__main__':
    unittest.main(verbosity=2)
