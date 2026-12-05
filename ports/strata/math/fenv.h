#ifndef NEUROOS_STRATA_PRIVATE_FENV_H
#define NEUROOS_STRATA_PRIVATE_FENV_H
/* Private SSE2 environment adapter for the bundled musl fmaf TU only.
 * This is not a general x87/SSE libc fenv implementation. */
#include <stdint.h>
#define FE_TONEAREST 0
#define FE_INEXACT 0x20
#define FE_UNDERFLOW 0x10
static inline uint32_t strata_mxcsr(void) {
    uint32_t csr;
    __asm__ volatile("stmxcsr %0" : "=m"(csr));
    return csr;
}
static inline void strata_set_mxcsr(uint32_t csr) {
    __asm__ volatile("ldmxcsr %0" : : "m"(csr) : "memory");
}
static inline int fegetround(void) { return (int)((strata_mxcsr() >> 13) & 3); }
static inline int fetestexcept(int flags) { return (int)strata_mxcsr() & flags; }
static inline int feclearexcept(int flags) {
    strata_set_mxcsr(strata_mxcsr() & ~(uint32_t)flags);
    return 0;
}
static inline int feraiseexcept(int flags) {
    strata_set_mxcsr(strata_mxcsr() | (uint32_t)flags);
    return 0;
}
/* RNE, masked exceptions, gradual underflow. Status flags may be sticky. */
static inline int strata_float_env_ok(void) { return (strata_mxcsr() & 0xffc0u) == 0x1f80u; }
#endif
