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

The decoder is a numerical building block; the matrix/vector routines are
described below. Full model loading and inference remain unfinished.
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

## Packed matrix/vector tiles (0.0.26)

matvec.c implements the upstream 32-lane accumulation and butterfly, up to 128
output rows per call. Callers tile larger matrices. columns must be a nonzero
multiple of 256; the packed byte length must match exactly. Finite scales,
finite activations, dimensions and the SSE2 environment are checked before
arithmetic. A 128-float temporary result preserves output on a later overflow.
Input, activation and output buffers are caller-owned, valid and non-overlapping.
Errors are -22 (validation/environment), -75 (size overflow) and -34 (non-finite
arithmetic). No allocation or IO is performed by these routines.

The software fused multiply-add is the unchanged musl1.2.5 fmaf.c, compiled as
strata_fmaf with -Dfmaf=strata_fmaf and -Iports/strata/math. It originates in
FreeBSD and has its own two-clause BSD notice, retained in that source, rather
than this directory's upstream MIT notice. SHA-256 of the vendored file:
e5baf54228b74b036da629902d811f9f57de26133a03ce290879b5ec6de04433.
Source: https://github.com/ifduyue/musl/blob/v1.2.5/src/math/fmaf.c.

math/fenv.h is a private SSE2 adapter, not general libc fenv support. The required
environment is nearest-even, masked exceptions, gradual underflow with FTZ/DAZ
off. Matvec rejects other control settings. Status flags may change. Build with
SSE2 baseline, -mno-avx -mno-fma -ffp-contract=off, without fast-math. All float
and double expressions here must use SSE, not x87 excess precision.

`python tests/test_strata_matvec.py` checks exact integer-dyadic fma references,
double-rounding edge cases, tile bounds, environment rejection and atomic errors.
Set NEUROOS_STRATA_SOURCE to the pinned upstream checkout to additionally compile
unchanged q4_moe_cpu.cpp and compare its CPU results. The three directly compiled
upstream files are checked against pinned Git objects after CRLF normalization.
The host oracle uses existing MSVC/Windows SDK headers and libraries; the guest
component has no dependency on that C++ runtime. Paths can be overridden with
NEUROOS_ORACLE_MSVC, NEUROOS_ORACLE_WINSDK and NEUROOS_ORACLE_WINSDK_VERSION.

`python tests/test_strata_matvec_guest.py` runs the same C in an ordinary .nos,
including yield, Read denial and cold boot. Expected values are computed using
independent integer arithmetic and, when selected, checked against upstream C++.
The real-pack check reads 16,544 weight bytes, calculates five four-row tiles
and verifies 20 results and 68 fma edge cases inside the 128 MiB guest.
Generated inputs are used when NEUROOS_MODEL_PACK is absent. Neither test runs
full model inference. Core OS payloads and the public SDK still do not link this
experimental component.
