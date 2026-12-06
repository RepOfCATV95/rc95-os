/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS NTFS FS library
 * FILE:        lib/fslib/ntfslib/usnjrnl.c
 * PURPOSE:     NTFS change journal ($Extend\$UsnJrnl) structures and validation
 *
 * $UsnJrnl has two data streams:
 *   $Max  32 bytes: MaximumSize, AllocationDelta, UsnId, LowestValidUsn
 *   $J    sparse log of USN records. A record's USN is its byte offset in $J;
 *         everything below LowestValidUsn has been purged (a hole).
 */

/* INCLUDES ******************************************************************/

#include "ntfslib.h"

#define NDEBUG
#include <debug.h>


/* FUNCTIONS *****************************************************************/

VOID
NtfsLibSetUsnJournalOnFormat(IN BOOLEAN Enable)
{
    NtfsFormatData.CreateUsnJournal = Enable;
}

VOID
NtfsLibUsnBuildMax(OUT PNTFS_USN_MAX Max,
                   IN ULONGLONG      UsnId)
{
    RtlZeroMemory(Max, sizeof(*Max));
    Max->MaximumSize     = NTFS_USN_DEFAULT_MAX_SIZE;
    Max->AllocationDelta = NTFS_USN_DEFAULT_ALLOC_DELTA;
    Max->UsnId           = UsnId;
    Max->LowestValidUsn  = 0;
}

BOOLEAN
NtfsLibUsnMaxIsValid(IN const NTFS_USN_MAX *Max,
                     IN LONGLONG            JournalDataSize)
{
    // The allocation delta is the granularity the journal grows/trims by, so
    // it must be non-zero and no larger than the maximum size. UsnId is a
    // creation stamp and is never zero on a created journal. Both USN limits
    // are record-aligned and the purge point cannot lie beyond the stream.
    if (Max->MaximumSize == 0 || Max->AllocationDelta == 0 ||
        Max->AllocationDelta > Max->MaximumSize)
        return FALSE;

    if (Max->UsnId == 0)
        return FALSE;

    if (Max->LowestValidUsn < 0 || (Max->LowestValidUsn & 7) ||
        Max->LowestValidUsn > JournalDataSize)
        return FALSE;

    return TRUE;
}

NTSTATUS
NtfsLibUsnValidateRecord(IN const BYTE *Buffer,
                         IN ULONG       Available,
                         IN LONGLONG    ExpectedUsn,
                         OUT PULONG     RecordLength)
{
    const NTFS_USN_RECORD_V2 *Record = (const NTFS_USN_RECORD_V2 *)Buffer;
    ULONG                     Length;
    ULONG                     MinHeader;

    if (RecordLength)
        *RecordLength = 0;

    if (Available < 0x40)
        return STATUS_BUFFER_TOO_SMALL;

    Length = Record->RecordLength;
    if (Length < 0x40 || Length > NTFS_USN_MAX_RECORD_LENGTH || (Length & 7))
        return STATUS_DISK_CORRUPT_ERROR;

    if (Length > Available)
        return STATUS_BUFFER_TOO_SMALL;

    // Major 2: 64-bit references; major 3: 128-bit references (longer header);
    // major 4 (range tracking) is only length-checked.
    switch (Record->MajorVersion)
    {
        case 2: MinHeader = 0x3C; break;
        case 3: MinHeader = 0x4C; break;
        case 4: MinHeader = 0;    break;
        default: return STATUS_DISK_CORRUPT_ERROR;
    }

    if (MinHeader != 0)
    {
        // Name offset/length fields sit at 0x38/0x3A (v2) or 0x48/0x4A (v3).
        USHORT NameLength = *(const USHORT *)(Buffer + MinHeader - 4);
        USHORT NameOffset = *(const USHORT *)(Buffer + MinHeader - 2);

        if ((NameLength & 1) || NameOffset < MinHeader ||
            (ULONG)NameOffset + NameLength > Length)
            return STATUS_DISK_CORRUPT_ERROR;

        if (Record->MajorVersion == 2 && Record->Reason == 0)
            return STATUS_DISK_CORRUPT_ERROR;
    }

    if (ExpectedUsn >= 0 && Record->MajorVersion != 4 && Record->Usn != ExpectedUsn)
        return STATUS_DISK_CORRUPT_ERROR;

    if (RecordLength)
        *RecordLength = Length;

    return STATUS_SUCCESS;
}

VOID
NtfsLibUsnWalk(IN const BYTE         *Buffer,
               IN ULONG               Length,
               IN LONGLONG            BaseUsn,
               IN OUT PNTFS_USN_WALK_INFO Info)
{
    ULONG   Pos = 0;
    BOOLEAN InBadRun = FALSE;

    while (Pos + 8 <= Length)
    {
        ULONG    RecLength = 0;
        NTSTATUS Status;

        // Zero padding between records (and at the end of a page) is legal.
        if (*(const ULONG *)(Buffer + Pos) == 0)
        {
            Pos += 8;
            continue;
        }

        Status = NtfsLibUsnValidateRecord(Buffer + Pos, Length - Pos,
                                          BaseUsn + (LONGLONG)Pos, &RecLength);
        if (Status == STATUS_BUFFER_TOO_SMALL)
        {
            // A record that straddles the end of the buffer (or a tail too
            // small to hold a header): leave it for the next call.
            break;
        }

        if (!NT_SUCCESS(Status))
        {
            // Resynchronize on the next 8-byte boundary; one damaged region
            // counts once however many bytes it spans.
            if (!InBadRun)
                Info->BadRecords++;
            InBadRun = TRUE;
            Pos += 8;
            continue;
        }

        InBadRun = FALSE;
        if (Info->FirstUsn < 0)
            Info->FirstUsn = BaseUsn + (LONGLONG)Pos;
        Info->LastUsn = BaseUsn + (LONGLONG)Pos;
        Info->Records++;
        Pos += RecLength;
    }

    Info->Consumed = Pos;
}
