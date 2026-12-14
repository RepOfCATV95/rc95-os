/*
 * PROJECT:     GCC C++ support library
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     _fseeki64/_ftelli64 shims for GCC 15 libstdc++
 * COPYRIGHT:   Copyright 2026 Ahmed Arif <arif.ing@outlook.com>
 *
 * GCC 15's libstdc++ ext11-inst.o references _fseeki64 and _ftelli64 as
 * DLL imports. _fseeki64 is version-gated to >= 0x600; _ftelli64 is not
 * exported from msvcrt at all. Delegate to fseek/ftell (32-bit offset).
 */

typedef struct _iobuf FILE;
int __cdecl fseek(FILE *, long, int);

int __cdecl _fseeki64(FILE *stream, long long offset, int origin)
{
    return fseek(stream, (long)offset, origin);
}

#ifdef _M_IX86
void *_imp___fseeki64 = _fseeki64;
#else
void *__imp__fseeki64 = _fseeki64;
#endif