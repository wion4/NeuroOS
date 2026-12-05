/* CPU adaptation of Strata q4_codec.hpp / q4_moe_cpu.cpp.
 * Copyright (c) 2026 Niko1221 and the Strata contributors.
 * MIT license; see LICENSE.upstream and README.md for pinned provenance.
 * No allocation, C++ runtime, vector ISA beyond the target's baseline, or IO. */
#include "sk_internal.h"
static unsigned block_bytes(unsigned code) {
    switch (code) {
    case 3:
        return 102;
    case 4:
        return 134;
    case 5:
        return 166;
    case 6:
        return 198;
    case 8:
        return 262;
    default:
        return 0;
    }
}
long strata_sk_row_bytes(unsigned code, size_t count, size_t *bytes) {
    unsigned block = block_bytes(code);
    if (!block || !count || count % 256 || !bytes)
        return -22;
    if (count / 256 > SIZE_MAX / block || count > SIZE_MAX / sizeof(float))
        return -75;
    *bytes = count / 256 * block;
    return 0;
}
static float half_float(uint16_t half) {
    uint32_t sign = (uint32_t)(half & 0x8000u) << 16;
    unsigned exponent = (half >> 10) & 31u, mantissa = half & 1023u;
    uint32_t bits = sign;
    if (exponent)
        bits |= (exponent + 112u) << 23 | mantissa << 13;
    else if (mantissa) {
        int shift = 0;
        while (!(mantissa & 1024u)) {
            mantissa <<= 1;
            ++shift;
        }
        bits |= (uint32_t)(113 - shift) << 23 | (mantissa & 1023u) << 13;
    }
    union {
        uint32_t bits;
        float value;
    } converted = {.bits = bits};
    return converted.value;
}
void strata_sk_unpack_block(unsigned code, const uint8_t *head, int32_t values[256],
                            float effective[4]) {
    const uint8_t *payload = head + 6;
    float scale = half_float((uint16_t)(head[0] | (head[1] << 8)));
    for (unsigned g = 0; g < 4; ++g)
        effective[g] = scale * ((float)head[2 + g] / 255.0f);
    for (unsigned i = 0; i < 256; ++i) {
        int raw;
        if (code == 8) {
            raw = payload[i] < 128 ? payload[i] : (int)payload[i] - 256;
        } else if (code == 3) {
            raw = ((payload[i / 4] >> (2 * (i % 4))) & 3) |
                  (((payload[64 + i / 8] >> (i % 8)) & 1) << 2);
        } else {
            raw = (payload[i / 2] >> (4 * (i % 2))) & 15;
            if (code == 5)
                raw |= ((payload[128 + i / 8] >> (i % 8)) & 1) << 4;
            else if (code == 6)
                raw |= ((payload[128 + i / 4] >> (2 * (i % 4))) & 3) << 4;
        }
        values[i] = raw;
    }
}
long strata_sk_decode(unsigned code, const void *input, size_t input_bytes, float *output,
                      size_t count) {
    size_t expected;
    long error = strata_sk_row_bytes(code, count, &expected);
    if (error)
        return error;
    if (!input || !output || input_bytes != expected)
        return -22;
    unsigned block = block_bytes(code);
    const uint8_t *src = input;
    /* Preflight every scale before writing even the first output block. */
    for (size_t offset = 0; offset < expected; offset += block)
        if ((src[offset + 1] & 0x7cu) == 0x7cu)
            return -22;
    float center = strata_sk_center(code);
    for (size_t b = 0; b < count / 256; ++b) {
        int32_t raw[256];
        float effective[4];
        strata_sk_unpack_block(code, src + b * block, raw, effective);
        for (unsigned i = 0; i < 256; ++i)
            output[b * 256 + i] = ((float)raw[i] - center) * effective[i / 64];
    }
    return 0;
}
