#ifndef NEUROOS_STRATA_SK_INTERNAL_H
#define NEUROOS_STRATA_SK_INTERNAL_H
#include "sk.h"
/* Call only after code, byte range and finite scale validation. */
void strata_sk_unpack_block(unsigned code, const uint8_t *input, int32_t raw[256], float scale[4]);
static inline float strata_sk_center(unsigned code) {
    return code == 8 ? 0.0f : (float)((1u << (code - 1)) - 1u) + 0.5f;
}
#endif
