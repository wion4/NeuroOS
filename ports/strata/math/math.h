#ifndef NEUROOS_STRATA_PRIVATE_MATH_H
#define NEUROOS_STRATA_PRIVATE_MATH_H
/* Only the declaration needed by the unchanged vendored fmaf.c.
 * Compile that TU with -Dfmaf=strata_fmaf and this private include directory. */
float fmaf(float, float, float);
#endif
