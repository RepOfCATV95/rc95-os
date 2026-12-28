/*
 * PROJECT:     GCC C++ support library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     64-bit file offset shims for GCC 16 libstdc++
 * COPYRIGHT:   Copyright 2026 LiberNT Team
 *              Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 *
 * GCC 16's libstdc++ uses the mingw-w64 POSIX-style large-file wrappers.
 * Redirect them to the equivalent MSVCRT entry points exported by ReactOS.
 */

#include <errno.h>
#include <limits.h>
#include <windows.h>

typedef struct _iobuf FILE;

long long __cdecl _lseeki64(int, long long, int);
int __cdecl _fstat64(int, void *);
int __cdecl _fseeki64(FILE *, long long, int);
long long __cdecl _ftelli64(FILE *);
#if DLL_EXPORT_VERSION >= 0x600
int __cdecl _chsize_s(int, long long);
#else
int __cdecl _chsize(int, long);
intptr_t __cdecl _get_osfhandle(int);
#endif

long long __cdecl lseek64(int descriptor, long long offset, int origin)
{
    return _lseeki64(descriptor, offset, origin);
}

int __cdecl fstat64(int descriptor, void *status)
{
    return _fstat64(descriptor, status);
}

int __cdecl ftruncate64(int descriptor, long long length)
{
    if (length < 0)
    {
        errno = EINVAL;
        return -1;
    }
#if DLL_EXPORT_VERSION >= 0x600
    {
        int error = _chsize_s(descriptor, length);
        if (error)
        {
            errno = error;
            return -1;
        }
        return 0;
    }
#else
    /* NT 5.x MSVCRT only exports the 32-bit _chsize interface. */
    if (length <= LONG_MAX)
        return _chsize(descriptor, (long)length);
    {
        HANDLE file = (HANDLE)_get_osfhandle(descriptor);
        LARGE_INTEGER zero, original, target;
        DWORD error = ERROR_SUCCESS;
        if (file == INVALID_HANDLE_VALUE)
        {
            errno = EBADF;
            return -1;
        }
        zero.QuadPart = 0;
        target.QuadPart = length;
        if (!SetFilePointerEx(file, zero, &original, FILE_CURRENT))
            error = GetLastError();
        else
        {
            if (!SetFilePointerEx(file, target, NULL, FILE_BEGIN) ||
                !SetEndOfFile(file))
                error = GetLastError();
            if (!SetFilePointerEx(file, original, NULL, FILE_BEGIN) &&
                error == ERROR_SUCCESS)
                error = GetLastError();
        }
        if (error != ERROR_SUCCESS)
        {
            errno = (error == ERROR_ACCESS_DENIED) ? EACCES :
                    (error == ERROR_DISK_FULL || error == ERROR_HANDLE_DISK_FULL) ? ENOSPC :
                    (error == ERROR_INVALID_HANDLE) ? EBADF : EIO;
            return -1;
        }
        return 0;
    }
#endif
}

int __cdecl fseeko64(FILE *stream, long long offset, int origin)
{
    return _fseeki64(stream, offset, origin);
}

long long __cdecl ftello64(FILE *stream)
{
    return _ftelli64(stream);
}

#ifdef _M_IX86
void *_imp__fseeko64 = fseeko64;
void *_imp__ftello64 = ftello64;
#else
void *__imp_fseeko64 = fseeko64;
void *__imp_ftello64 = ftello64;
#endif