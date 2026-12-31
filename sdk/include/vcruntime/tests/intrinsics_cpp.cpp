/*
 * PROJECT:    RC95-OS SDK tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Exercise the intrinsic headers in a C++ translation unit
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95
 */

/* Test the reverse include order in C++ as well. */
#include <malloc.h>
#include <xmmintrin.h>
#include "intrinsics.c"
