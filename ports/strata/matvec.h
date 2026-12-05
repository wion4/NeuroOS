#ifndef NEUROOS_STRATA_MATVEC_H
#define NEUROOS_STRATA_MATVEC_H
#include "sk.h"
#define STRATA_SK_MAX_ROWS 128u
/* Bounded row-major tile: 1..128 rows, columns a nonzero multiple of 256.
 * All buffers valid and non-overlapping; x contains columns floats, output rows.
 * Requires the SSE2 default environment (RNE, no FTZ/DAZ, masked exceptions).
 * Invalid inputs return -22, size overflow -75, non-finite arithmetic -34.
 * All errors preserve output. Caller tiles larger matrices; no allocation/IO. */
long strata_sk_matvec(unsigned code, const void *weights, size_t bytes, size_t rows, size_t columns,
                      const float *x, float *output);
long strata_sk_dot(unsigned code, const void *weights, size_t bytes, size_t columns, const float *x,
                   float *output);
/* Internal renamed musl routine: requires the same SSE2 floating environment. */
float strata_fmaf(float x, float y, float z);
#endif
