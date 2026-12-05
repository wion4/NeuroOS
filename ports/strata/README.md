# Strata CPU components

Pinned source: [Strata f60fcb314f0e6e58f0609fbcd1b1e83eb263e800](https://github.com/Niko1221/Strata/tree/f60fcb314f0e6e58f0609fbcd1b1e83eb263e800).
The upstream MIT notice is retained in LICENSE.upstream. This directory's
adapted decoder follows engine/src/q4lite/q4_codec.hpp and q4_moe_cpu.cpp.
It does not change the license status of NeuroOS's independent code.

sk.c decodes the five codes actually present in the inspected local pack.
It has no system calls, IO, allocation, C++ dependency or AVX requirement.
Lengths and all fp16 scales are checked before output is written. Finite scales,
including negative zero and subnormals, follow the upstream float32 formula.
The input and output buffers must be valid and must not overlap. Unsupported
codes return -22; size overflow returns -75. No silent zero-weight fallback.

This is a numerical building block. It is not a complete model runtime, a matrix
kernel, a native model loader, or evidence that inference already works.
The default OS build and SDK do not yet link it. Tests compile the same C with
SSE2 baseline flags, compare every output bit with a separate packed-integer
Python reference and can read a few actual rows when NEUROOS_MODEL_PACK is set.

`python tests/test_strata_sk.py` checks all 63,488 finite fp16 scales, rejected
non-finite scales and malformed lengths, plus packed reference rows.
`python tests/test_strata_sk_guest.py` links this C into a test-only `.nos`,
reads rows through a Read-scoped immutable file window and compares every
decoded bit inside the guest. The fixture contains reference values computed
independently on the host. A second child with no Read grant must be denied.
Healthy and cold boots verify FS3 and complete-run PMM conservation.

Both use generated data by default. Setting NEUROOS_MODEL_PACK to an existing
local q4_lite 16 KiB-layout pack instead extracts one real row for each of the
five codecs. This option currently expects the inspected geometry D2048/I512;
it is a validation fixture, not a general model importer. Weight bytes and
generated images stay under ignored build/. The real-model guest check read
4,136 weight bytes and compared 7,168 decoded float32 values on 2026-12-05.
