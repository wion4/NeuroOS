#ifndef NEUROOS_STRATA_SK_H
#define NEUROOS_STRATA_SK_H
#include <stddef.h>
#include <stdint.h>
/* Bounded CPU decoder for the S3/4/5/6/8_K codes present in the local pack.
 * Count must be a nonzero multiple of 256; input_bytes must match exactly.
 * Non-finite fp16 scales are rejected. Errors leave output untouched.
 * Callers own valid, non-overlapping input and count-float output buffers. */
long strata_sk_decode(unsigned code, const void *input, size_t input_bytes, float *output,
                      size_t count);
long strata_sk_row_bytes(unsigned code, size_t count, size_t *bytes);
#endif
