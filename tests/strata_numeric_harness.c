#include "../ports/strata/math/fenv.h"
#include "../ports/strata/matvec.h"
int _fltused;
uint32_t numeric_fma_bits(uint32_t a, uint32_t b, uint32_t c) {
    union {
        uint32_t bits;
        float value;
    } x = {.bits = a}, y = {.bits = b}, z = {.bits = c}, out;
    out.value = strata_fmaf(x.value, y.value, z.value);
    return out.bits;
}
uint32_t numeric_env(uint32_t value, unsigned set) {
    uint32_t previous = strata_mxcsr();
    if (set)
        strata_set_mxcsr(value);
    return previous;
}
