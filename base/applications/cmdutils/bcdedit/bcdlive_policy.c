/*
 * PROJECT:    Republic of CATV 95 Boot Configuration Data Editor
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Verify a loaded hive's canonical system-partition path
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "bcdlive_policy.h"

static wchar_t
FoldAscii(wchar_t Ch)
{
    return Ch >= L'A' && Ch <= L'Z' ? Ch + (L'a' - L'A') : Ch;
}

static int
Consume(const wchar_t **Path, const wchar_t *Prefix)
{
    const wchar_t *Current = *Path;
    while (*Prefix)
    {
        if (!*Current || FoldAscii(*Current) != FoldAscii(*Prefix))
            return 0;
        ++Current;
        ++Prefix;
    }
    *Path = Current;
    return 1;
}

static int
ConsumeNumber(const wchar_t **Path)
{
    const wchar_t *Current = *Path;
    while (*Current >= L'0' && *Current <= L'9')
        ++Current;
    if (Current == *Path)
        return 0;
    *Path = Current;
    return 1;
}

int
BcdIsCanonicalLivePath(const wchar_t *Partition, const wchar_t *HivePath)
{
    const wchar_t *Cursor, *Path;
    if (!Partition || !HivePath)
        return 0;

    /* The I/O manager's ARC system partition resolves to a physical
       HarddiskVolumeN or HarddiskN\PartitionN NT device path. */
    Cursor = Partition;
    if (!Consume(&Cursor, L"\\Device\\Harddisk"))
        return 0;
    if (Consume(&Cursor, L"Volume"))
    {
        if (!ConsumeNumber(&Cursor) || *Cursor)
            return 0;
    }
    else if (!ConsumeNumber(&Cursor) ||
             !Consume(&Cursor, L"\\Partition") ||
             !ConsumeNumber(&Cursor) || *Cursor)
        return 0;

    Path = HivePath;
    if (!Consume(&Path, Partition))
        return 0;
    if (Consume(&Path, L"\\Boot\\BCD"))
        return *Path == 0;
    if (Consume(&Path, L"\\EFI\\catv95\\Boot\\BCD"))
        return *Path == 0;
    return 0;
}
