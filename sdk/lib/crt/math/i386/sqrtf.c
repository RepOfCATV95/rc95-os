/**
 * This file has no copyright assigned and is placed in the Public Domain.
 * This file is part of the w64 mingw-runtime package.
 * No warranty is given; refer to the file DISCLAIMER.PD within this package.
 */
#include <math.h>

float
sqrtf(float x)
{
   /* A volatile function pointer prevents LLVM's sqrt(double)->sqrtf(float)
    * fold from recursively calling this very compatibility function. */
   double (*volatile sqrt_double)(double) = sqrt;
   return (float)sqrt_double((double)x);
}
