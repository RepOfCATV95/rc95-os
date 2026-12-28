/*
 * PROJECT:    RC95-OS Setup
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Win32 reader for the shared answer-file parser
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_UNATTEND_WIN32_H
#define RC95_UNATTEND_WIN32_H
#include <reactos/rc95unattend.h>

/* Return FALSE for absent, unreadable or malformed files; callers must not
 * apply settings unless the complete document validated. */
static __inline BOOL
Rc95ReadAnswerW(PCWSTR Path, RC95_ANSWER *Answer)
{
    HANDLE File;
    LARGE_INTEGER Size;
    DWORD Read;
    BOOL Result = FALSE;
    char *Bytes;
    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE) return FALSE;
    if (GetFileSizeEx(File, &Size) && Size.QuadPart > 0 &&
        Size.QuadPart <= RC95_ANSWER_MAX_BYTES)
    {
        Bytes = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)Size.QuadPart);
        if (Bytes)
        {
            if (ReadFile(File, Bytes, (DWORD)Size.QuadPart, &Read, NULL) &&
                Read == (DWORD)Size.QuadPart)
                Result = Rc95ParseAnswer(Bytes, Read, Answer);
            HeapFree(GetProcessHeap(), 0, Bytes);
        }
    }
    CloseHandle(File);
    return Result;
}

static __inline VOID
Rc95AnswerWide(PWSTR Dest, SIZE_T Capacity, const char *Source)
{
    SIZE_T I = 0;
    if (!Capacity) return;
    while (Source[I] && I + 1 < Capacity)
    {
        Dest[I] = (WCHAR)(unsigned char)Source[I];
        ++I;
    }
    Dest[I] = 0;
}
#endif
