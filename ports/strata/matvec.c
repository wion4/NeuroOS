/* Adapted from the pinned Strata q4_moe_cpu.cpp dot_row: MIT, LICENSE.upstream.
 * Same 32-lane accumulation and butterfly, using software IEEE fmaf on SSE2. */
#include "matvec.h"
#include "math/fenv.h"
#include "sk_internal.h"
static int finite(float value) {
    union {
        float value;
        uint32_t bits;
    } u = {.value = value};
    return (u.bits & 0x7f800000u) != 0x7f800000u;
}
static float dot_unchecked(unsigned code, const uint8_t *row, size_t columns, size_t block,
                           const float *x) {
    float lane[32] = {0};
    float center = strata_sk_center(code);
    for (size_t b = 0; b < columns / 256; ++b) {
        int32_t raw[256];
        float effective[4];
        strata_sk_unpack_block(code, row + b * block, raw, effective);
        for (unsigned l = 0; l < 32; ++l) {
            float sum = 0.0f;
            for (unsigned j = 0; j < 8; ++j)
                sum = strata_fmaf((float)raw[8 * l + j] - center, x[b * 256 + 8 * l + j], sum);
            lane[l] = strata_fmaf(effective[l / 8], sum, lane[l]);
        }
    }
    for (unsigned offset = 16; offset; offset /= 2)
        for (unsigned l = 0; l < offset; ++l)
            lane[l] = lane[l] + lane[l + offset];
    return lane[0];
}
long strata_sk_matvec(unsigned code, const void *weights, size_t bytes, size_t rows, size_t columns,
                      const float *x, float *output) {
    size_t row_bytes, block;
    long error = strata_sk_row_bytes(code, columns, &row_bytes);
    if (error)
        return error;
    if (!rows || rows > STRATA_SK_MAX_ROWS || !weights || !x || !output || !strata_float_env_ok())
        return -22;
    if (row_bytes > SIZE_MAX / rows)
        return -75;
    if (bytes != row_bytes * rows)
        return -22;
    (void)strata_sk_row_bytes(code, 256, &block);
    const uint8_t *source = weights;
    for (size_t i = 0; i < bytes; i += block)
        if ((source[i + 1] & 0x7cu) == 0x7cu)
            return -22;
    for (size_t i = 0; i < columns; ++i)
        if (!finite(x[i]))
            return -22;
    /* A bounded tile needs only 512 bytes of temporary output. No partially
     * computed vector becomes visible even if a later row overflows. */
    float result[STRATA_SK_MAX_ROWS];
    for (size_t r = 0; r < rows; ++r) {
        result[r] = dot_unchecked(code, source + r * row_bytes, columns, block, x);
        if (!finite(result[r]))
            return -34;
    }
    for (size_t r = 0; r < rows; ++r)
        output[r] = result[r];
    return 0;
}
long strata_sk_dot(unsigned code, const void *weights, size_t bytes, size_t columns, const float *x,
                   float *output) {
    return strata_sk_matvec(code, weights, bytes, 1, columns, x, output);
}
