/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS NTFS FS library
 * FILE:        lib/fslib/ntfslib/logfile.c
 * PURPOSE:     NTFS $LogFile (Log File Service) parser, update-sequence helpers
 *
 * The parser is strictly read-only. It understands the on-disk LFS layout:
 *
 *   page 0, 1      restart pages ('RSTR'; 'CHKD' once chkdsk rewrote them)
 *   page 2 ...     log record pages ('RCRD'), 0xFF when never written
 *
 * Every page is protected by an update sequence array (512-byte stride), which
 * doubles as torn-write detection: a mismatching sector tail means the page
 * write was interrupted, which is exactly the situation crash recovery has to
 * notice.
 *
 * Recovery policy (see chkdsk.c): this library does not replay redo/undo
 * records. A log that is not clean is reported, and an explicit repair resets
 * it (all 0xFF, which a driver reinitializes on the next mount) and then lets
 * the chkdsk phases verify and repair the metadata the replay would have
 * produced.
 */

/* INCLUDES ******************************************************************/

#include "ntfslib.h"

#define NDEBUG
#include <debug.h>


/* UPDATE SEQUENCE ARRAY *****************************************************/

NTSTATUS
NtfsLibFixupRead(IN OUT PBYTE Record,
                 IN ULONG     Size)
{
    USHORT  UsaOffset;
    USHORT  UsaCount;
    PUSHORT Usa;
    USHORT  Usn;
    ULONG   i;

    if (Size < NTFS_USA_STRIDE || (Size % NTFS_USA_STRIDE) != 0)
        return STATUS_INVALID_PARAMETER;

    UsaOffset = *(PUSHORT)(Record + 0x04);
    UsaCount  = *(PUSHORT)(Record + 0x06);

    if (UsaCount != (Size / NTFS_USA_STRIDE) + 1 ||
        UsaOffset < 8 || (UsaOffset & 1) ||
        (ULONG)UsaOffset + (ULONG)UsaCount * 2 > NTFS_USA_STRIDE - 2)
    {
        return STATUS_DISK_CORRUPT_ERROR;
    }

    Usa = (PUSHORT)(Record + UsaOffset);
    Usn = Usa[0];

    // Verify every tail first so a torn page is left untouched.
    for (i = 1; i < UsaCount; i++)
    {
        if (*(PUSHORT)(Record + i * NTFS_USA_STRIDE - 2) != Usn)
            return STATUS_DATA_ERROR;
    }

    for (i = 1; i < UsaCount; i++)
        *(PUSHORT)(Record + i * NTFS_USA_STRIDE - 2) = Usa[i];

    return STATUS_SUCCESS;
}

NTSTATUS
NtfsLibFixupWrite(IN OUT PBYTE Record,
                  IN ULONG     Size)
{
    USHORT  UsaOffset;
    USHORT  UsaCount;
    PUSHORT Usa;
    USHORT  Usn;
    ULONG   i;

    if (Size < NTFS_USA_STRIDE || (Size % NTFS_USA_STRIDE) != 0)
        return STATUS_INVALID_PARAMETER;

    UsaOffset = *(PUSHORT)(Record + 0x04);
    UsaCount  = *(PUSHORT)(Record + 0x06);

    if (UsaCount != (Size / NTFS_USA_STRIDE) + 1 ||
        UsaOffset < 8 || (UsaOffset & 1) ||
        (ULONG)UsaOffset + (ULONG)UsaCount * 2 > NTFS_USA_STRIDE - 2)
    {
        return STATUS_DISK_CORRUPT_ERROR;
    }

    Usa = (PUSHORT)(Record + UsaOffset);
    Usn = (USHORT)(Usa[0] + 1);
    if (Usn == 0 || Usn == 0xFFFF)
        Usn = 1;
    Usa[0] = Usn;

    for (i = 1; i < UsaCount; i++)
    {
        Usa[i] = *(PUSHORT)(Record + i * NTFS_USA_STRIDE - 2);
        *(PUSHORT)(Record + i * NTFS_USA_STRIDE - 2) = Usn;
    }

    return STATUS_SUCCESS;
}


/* PAGE HELPERS **************************************************************/

static
BOOLEAN
IsPow2(IN ULONG Value)
{
    return Value != 0 && (Value & (Value - 1)) == 0;
}

static
BOOLEAN
IsAllFF(IN const BYTE *Data,
        IN ULONG       Length)
{
    ULONG i;

    for (i = 0; i < Length; i++)
    {
        if (Data[i] != 0xFF)
            return FALSE;
    }
    return TRUE;
}

typedef struct _RESTART_SUMMARY
{
    ULONG      SystemPageSize;
    ULONG      LogPageSize;
    ULONG      SeqNumberBits;
    ULONG      OpenCount;
    USHORT     Flags;
    USHORT     LogPageDataOffset;
    ULONGLONG  FileSize;
    ULONGLONG  CurrentLsn;
    ULONGLONG  ClientRestartLsn;
    ULONGLONG  ClientOldestLsn;
    BOOLEAN    ChkdskTouched;
} RESTART_SUMMARY;

//
// Validates a restart page. Page is a private copy (the update sequence is
// stripped in place). Returns STATUS_SUCCESS and fills Out, or an error.
//
static
NTSTATUS
CheckRestartPage(IN OUT PBYTE           Page,
                 IN ULONG               PageSize,
                 IN ULONGLONG           LogLength,
                 OUT RESTART_SUMMARY   *Out)
{
    PLFS_RESTART_PAGE_HEADER Header = (PLFS_RESTART_PAGE_HEADER)Page;
    PLFS_RESTART_AREA        Area;
    PLFS_CLIENT_RECORD       Client;
    NTSTATUS                 Status;
    ULONG                    UsaEnd, AreaEnd;

    RtlZeroMemory(Out, sizeof(*Out));

    if (Header->Magic == LFS_MAGIC_CHKD)
    {
        // chkdsk rewrote the log: not a usable restart area, but worth reporting.
        Out->ChkdskTouched = TRUE;
        return STATUS_DISK_CORRUPT_ERROR;
    }

    if (Header->Magic != LFS_MAGIC_RSTR)
        return STATUS_DISK_CORRUPT_ERROR;

    Status = NtfsLibFixupRead(Page, PageSize);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!IsPow2(Header->SystemPageSize) || Header->SystemPageSize < 512 ||
        Header->SystemPageSize > 0x10000 ||
        !IsPow2(Header->LogPageSize) || Header->LogPageSize < 512 ||
        Header->LogPageSize > 0x10000)
        return STATUS_DISK_CORRUPT_ERROR;

    // Only LFS version 1.1 exists on disk (a negative major means "upgrading").
    if (Header->MajorVersion != 1 || Header->MinorVersion != 1)
        return STATUS_NOT_SUPPORTED;

    UsaEnd = (ULONG)Header->UsaOffset + (ULONG)Header->UsaCount * 2;
    if ((Header->RestartAreaOffset & 7) ||
        Header->RestartAreaOffset < UsaEnd ||
        (ULONG)Header->RestartAreaOffset + sizeof(LFS_RESTART_AREA) > PageSize)
        return STATUS_DISK_CORRUPT_ERROR;

    Area = (PLFS_RESTART_AREA)(Page + Header->RestartAreaOffset);
    AreaEnd = (ULONG)Header->RestartAreaOffset + Area->RestartAreaLength;

    if (Area->RestartAreaLength < sizeof(LFS_RESTART_AREA) || AreaEnd > PageSize ||
        (Area->ClientArrayOffset & 7) ||
        Area->ClientArrayOffset < sizeof(LFS_RESTART_AREA) ||
        Area->ClientArrayOffset > Area->RestartAreaLength ||
        Area->SeqNumberBits == 0 || Area->SeqNumberBits > 63 ||
        Area->FileSize < LFS_MIN_FILE_SIZE ||
        (Area->FileSize & (Header->LogPageSize - 1)) ||
        (LogLength != 0 && Area->FileSize > LogLength) ||
        Area->LogPageDataOffset == 0 ||
        Area->LogPageDataOffset >= Header->LogPageSize ||
        (Area->LogPageDataOffset & 7))
        return STATUS_DISK_CORRUPT_ERROR;

    // The client array must fit inside the restart area.
    if ((ULONG)Area->LogClients * LFS_CLIENT_RECORD_SIZE >
        (ULONG)Area->RestartAreaLength - Area->ClientArrayOffset)
        return STATUS_DISK_CORRUPT_ERROR;

    Out->SystemPageSize    = Header->SystemPageSize;
    Out->LogPageSize       = Header->LogPageSize;
    Out->SeqNumberBits     = Area->SeqNumberBits;
    Out->OpenCount         = Area->RestartLogOpenCount;
    Out->Flags             = Area->Flags;
    Out->LogPageDataOffset = Area->LogPageDataOffset;
    Out->FileSize          = Area->FileSize;
    Out->CurrentLsn        = Area->CurrentLsn;

    // NTFS registers a single client ("NTFS"); use the first one in use.
    if (Area->LogClients != 0 && Area->ClientInUseList != LFS_NO_CLIENT &&
        Area->ClientInUseList < Area->LogClients)
    {
        Client = (PLFS_CLIENT_RECORD)((PBYTE)Area + Area->ClientArrayOffset) +
                 Area->ClientInUseList;
        Out->ClientRestartLsn = Client->ClientRestartLsn;
        Out->ClientOldestLsn  = Client->OldestLsn;
    }

    return STATUS_SUCCESS;
}

//
// Walks the records of one RCRD page (already fixed up). Counts records and
// those whose LSN does not point back at their own position.
//
static
VOID
WalkRecordPage(IN const BYTE       *Page,
               IN ULONG             PageSize,
               IN ULONGLONG         PageFileOffset,
               IN ULONG             FirstRecord,
               IN ULONG             SeqBits,
               IN OUT PNTFS_LOG_INFO Info)
{
    const LFS_RECORD_PAGE_HEADER *Header = (const LFS_RECORD_PAGE_HEADER *)Page;
    ULONG End = Header->NextRecordOffset;
    ULONG Pos = FirstRecord;

    if (End > PageSize)
        End = PageSize;

    while (Pos + LFS_RECORD_HEADER_SIZE <= End)
    {
        const LFS_RECORD_HEADER *Record = (const LFS_RECORD_HEADER *)(Page + Pos);
        ULONG Length;

        if (Record->ThisLsn == 0)
            break;

        Info->Records++;

        if (LFS_LSN_TO_OFFSET(Record->ThisLsn, SeqBits) != PageFileOffset + Pos)
            Info->RecordsBad++;

        if (Record->ThisLsn > Info->HighestLsn)
            Info->HighestLsn = Record->ThisLsn;

        // Record bodies longer than the page continue on the next page(s).
        if (Record->ClientDataLength > 0x100000)
        {
            Info->RecordsBad++;
            break;
        }

        Length = (LFS_RECORD_HEADER_SIZE + Record->ClientDataLength + 7) & ~7u;
        if (Length > End - Pos || (Record->Flags & LFS_RECORD_MULTI_PAGE))
            break;

        Pos += Length;
    }
}


/* PUBLIC API ****************************************************************/

NTSTATUS
NtfsLibLogParse(IN const BYTE      *Log,
                IN ULONGLONG        Length,
                IN ULONGLONG        FullSize,
                OUT PNTFS_LOG_INFO  Info)
{
    RESTART_SUMMARY  Summary[2];
    NTSTATUS         PageStatus[2];
    PBYTE            Page;
    ULONG            PageSize, SysSize;
    ULONG            i;
    ULONGLONG        Offset;
    ULONG            Chosen;

    if (!Log || !Info)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(Info, sizeof(*Info));
    Info->ChosenRestartPage = 0xFFFFFFFF;
    Info->Partial = (FullSize > Length);

    if (Length < 2 * LFS_DEFAULT_PAGE_SIZE)
        return STATUS_DISK_CORRUPT_ERROR;

    // A freshly formatted / chkdsk-reset log is all 0xFF: valid, "empty".
    if (IsAllFF(Log, LFS_DEFAULT_PAGE_SIZE))
    {
        Info->Uninitialized = TRUE;
        Info->CleanShutdown = TRUE;
        return STATUS_SUCCESS;
    }

    // The second restart page lives one system page after the first.
    SysSize = LFS_DEFAULT_PAGE_SIZE;
    {
        const LFS_RESTART_PAGE_HEADER *H = (const LFS_RESTART_PAGE_HEADER *)Log;
        if ((H->Magic == LFS_MAGIC_RSTR || H->Magic == LFS_MAGIC_CHKD) &&
            IsPow2(H->SystemPageSize) && H->SystemPageSize >= 512 &&
            H->SystemPageSize <= 0x10000)
            SysSize = H->SystemPageSize;
    }
    if (Length < 2ULL * SysSize)
        return STATUS_DISK_CORRUPT_ERROR;

    Page = RtlAllocateHeap(RtlGetProcessHeap(), 0, 0x10000);
    if (!Page)
        return STATUS_INSUFFICIENT_RESOURCES;

    for (i = 0; i < 2; i++)
    {
        RtlCopyMemory(Page, Log + (ULONGLONG)i * SysSize, SysSize);
        PageStatus[i] = CheckRestartPage(Page, SysSize, FullSize, &Summary[i]);
        Info->RestartPageValid[i] = NT_SUCCESS(PageStatus[i]);
        if (Summary[i].ChkdskTouched)
            Info->ChkdskTouched = TRUE;
    }

    // Prefer the valid page with the higher current LSN (the later write).
    if (Info->RestartPageValid[0] && Info->RestartPageValid[1])
        Chosen = (Summary[1].CurrentLsn > Summary[0].CurrentLsn) ? 1 : 0;
    else if (Info->RestartPageValid[0])
        Chosen = 0;
    else if (Info->RestartPageValid[1])
        Chosen = 1;
    else
    {
        FREE(Page);
        return NT_SUCCESS(PageStatus[0]) ? STATUS_DISK_CORRUPT_ERROR : PageStatus[0];
    }

    Info->ChosenRestartPage = Chosen;
    Info->SystemPageSize    = Summary[Chosen].SystemPageSize;
    Info->LogPageSize       = Summary[Chosen].LogPageSize;
    Info->SeqNumberBits     = Summary[Chosen].SeqNumberBits;
    Info->OpenCount         = Summary[Chosen].OpenCount;
    Info->FileSize          = Summary[Chosen].FileSize;
    Info->CurrentLsn        = Summary[Chosen].CurrentLsn;
    Info->ClientRestartLsn  = Summary[Chosen].ClientRestartLsn;
    Info->ClientOldestLsn   = Summary[Chosen].ClientOldestLsn;
    Info->CleanShutdown     = (Summary[Chosen].Flags & LFS_RESTART_VOLUME_IS_CLEAN) != 0;
    Info->NeedsRecovery     = !Info->CleanShutdown;
    Info->HighestLsn        = Info->CurrentLsn;

    if (Info->FileSize > FullSize && FullSize != 0)
        Info->Partial = TRUE;

    // Walk the record pages that follow the restart pages.
    PageSize = Info->LogPageSize;
    if (PageSize < 512 || PageSize > 0x10000 || !IsPow2(PageSize))
    {
        FREE(Page);
        return STATUS_DISK_CORRUPT_ERROR;
    }

    for (Offset = 2ULL * SysSize; Offset + PageSize <= Length; Offset += PageSize)
    {
        const LFS_RECORD_PAGE_HEADER *Header;
        NTSTATUS PS;

        Info->RecordPages++;

        if (IsAllFF(Log + Offset, PageSize))
        {
            Info->RecordPagesBlank++;
            continue;
        }

        RtlCopyMemory(Page, Log + Offset, PageSize);
        Header = (const LFS_RECORD_PAGE_HEADER *)Page;

        if (Header->Magic != LFS_MAGIC_RCRD)
        {
            Info->RecordPagesBad++;
            continue;
        }

        PS = NtfsLibFixupRead(Page, PageSize);
        if (PS == STATUS_DATA_ERROR)
        {
            Info->RecordPagesTorn++;
            continue;
        }
        if (!NT_SUCCESS(PS) ||
            Header->NextRecordOffset > PageSize ||
            Header->PagePosition >= Header->PageCount ||
            Header->PageCount == 0)
        {
            Info->RecordPagesBad++;
            continue;
        }

        Info->RecordPagesValid++;

        // Only the first page of a (possibly multi-page) write carries
        // records starting at the data offset.
        if (Header->PagePosition == 0 || Header->PageCount == 1)
        {
            WalkRecordPage(Page, PageSize, Offset,
                           Summary[Chosen].LogPageDataOffset,
                           Info->SeqNumberBits, Info);
        }

    }

    // A torn record page means a log write was interrupted. The clean flag is
    // only set on an orderly dismount, so it is the authoritative recovery
    // indicator; LSN ordering heuristics are deliberately not used because
    // they cannot be verified without replaying the log.
    if (Info->RecordPagesTorn != 0)
        Info->NeedsRecovery = TRUE;

    FREE(Page);
    return STATUS_SUCCESS;
}
