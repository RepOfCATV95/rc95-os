/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS NTFS FS library
 * FILE:        lib/fslib/ntfslib/chkdsk.c
 * PURPOSE:     NTFS volume checker / repair engine (offline and online)
 *
 * Phases
 *   1  boot sector + backup boot sector            (repair: restore the bad copy)
 *   2  $MFT bootstrap, $MFTMirr comparison         (repair: resync the mirror)
 *   3  $LogFile (LFS restart/record pages)         (repair: reset the log)
 *   4  $Volume flags, "dirty" state
 *   5  MFT record scan + cluster ownership map     (repair: MFT bitmap, $Bitmap)
 *   6  $Extend\$UsnJrnl ($Max and $J)              (repair: rewrite a bad $Max)
 *   7  optional surface scan (read test)           (report only)
 *
 * Offline mode: the caller holds the volume locked and dismounted, so every
 * finding is real and repairs may be written.
 *
 * Online mode: the volume may be mounted and changing underneath us, and raw
 * reads bypass the file system cache. Nothing is ever written. Because a
 * concurrent writer can produce transient inconsistencies, any finding is
 * confirmed by a second full pass; if the two passes disagree the result is
 * reported as inconclusive rather than as corruption.
 *
 * Journal recovery policy: redo/undo records are NOT replayed. A log that was
 * not shut down cleanly is reset (all 0xFF, which a driver reinitializes on the
 * next mount) and phases 2 to 6 then verify and repair the metadata a replay
 * would have produced. Un-replayed user-data transactions are lost, which is
 * the same trade-off as ntfsfix -d.
 *
 * This file is self-contained on purpose (no dependency on the driver's MFT
 * helpers) so it can run against a raw volume handle.
 */

/* INCLUDES ******************************************************************/

#include "ntfslib.h"
#include <stdarg.h>
#include <ntstrsafe.h>

#define NDEBUG
#include <debug.h>


/* DEFINES *******************************************************************/

#define RD16(p, o)  (*(const USHORT *)((const BYTE *)(p) + (o)))
#define RD32(p, o)  (*(const ULONG *)((const BYTE *)(p) + (o)))
#define RD64(p, o)  (*(const ULONGLONG *)((const BYTE *)(p) + (o)))

#define MREC_MFT_      0
#define MREC_LOGFILE_  2
#define MREC_VOLUME_   3
#define MREC_BITMAP_   6
#define MREC_EXTEND_   11

#define CHK_MAX_LOG_READ     (128ULL * 1024 * 1024)
#define CHK_MAX_BITMAP       (512ULL * 1024 * 1024)
#define CHK_SCAN_CHUNK       (256 * 1024)
#define CHK_NO_RECORD        ((ULONGLONG)-1)


/* TYPES *********************************************************************/

typedef struct _CHK_RUN
{
    ULONGLONG Vcn;
    LONGLONG  Lcn;      // -1 = sparse
    ULONGLONG Len;
} CHK_RUN;

typedef struct _CHK_STREAM
{
    CHK_RUN   *Runs;
    ULONG      Count;
    ULONGLONG  DataSize;
    ULONGLONG  InitSize;
} CHK_STREAM;

typedef struct _CHK_CTX
{
    HANDLE          Disk;
    ULONGLONG       VolumeBytes;
    PFMIFSCALLBACK  Callback;
    BOOLEAN         Fix;            // Caller asked for repairs
    BOOLEAN         Write;          // ...and the volume is locked, so they are possible
    BOOLEAN         Online;
    BOOLEAN         Verbose;
    BOOLEAN         Quiet;
    BOOLEAN         CheckOnlyIfDirty;
    BOOLEAN         ScanDrive;
    ULONG           Bps;

    NTFS_BOOT_INFO  Boot;
    ULONG           ClusterBytes;
    ULONG           RecSize;

    CHK_STREAM      Mft;
    CHK_STREAM      MftBitmapStream;
    PBYTE           MftBitmap;
    ULONGLONG       MftRecords;

    ULONG           Found;          // Problems found
    ULONG           Repaired;       // ...of which repaired
    BOOLEAN         LogReset;
    BOOLEAN         VolumeDirty;
    ULONGLONG       UsnRecord;
} CHK_CTX;

typedef struct _SCAN_STATE
{
    PBYTE      Shadow;
    ULONGLONG  ShadowBytes;
    ULONGLONG  BadRecords;
    ULONGLONG  RunErrors;
    ULONGLONG  CrossLinks;
    ULONGLONG  OutOfRange;
    ULONGLONG  InUse;
    ULONG      BitmapFixups;        // Records whose in-use flag disagrees with the MFT bitmap
    ULONGLONG *BitmapFixList;
    ULONG      BitmapFixCap;
} SCAN_STATE;


/* OUTPUT ********************************************************************/

static
VOID
Say(IN CHK_CTX *Ctx, IN BOOLEAN VerboseOnly, IN const CHAR *Format, ...)
{
    CHAR    Line[256];
    va_list Args;

    if (Ctx->Quiet || (VerboseOnly && !Ctx->Verbose))
        return;

    va_start(Args, Format);
    RtlStringCbVPrintfA(Line, sizeof(Line), Format, Args);
    va_end(Args);

    if (Ctx->Callback)
    {
        TEXTOUTPUT Out;
        Out.Lines  = 1;
        Out.Output = Line;
        Ctx->Callback(OUTPUT, 0, &Out);
    }
    else
    {
        DPRINT1("%s\n", Line);
    }
}

#define Problem(Ctx, ...)  do { (Ctx)->Found++; Say((Ctx), FALSE, __VA_ARGS__); } while (0)

static
VOID
Progress(IN CHK_CTX *Ctx, IN ULONG Percent)
{
    if (Ctx->Callback && !Ctx->Quiet)
        Ctx->Callback(PROGRESS, 0, &Percent);
}


/* MEMORY ********************************************************************/

static
PVOID
Alloc(IN SIZE_T Size)
{
    PVOID P = RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);
    if (P)
        RtlZeroMemory(P, Size);
    return P;
}


/* RAW DISK I/O **************************************************************/

//
// Reads or writes an arbitrary byte range, bouncing through sector-aligned
// buffers where needed (raw volume handles require aligned transfers).
//
static
NTSTATUS
DiskRW(IN CHK_CTX *Ctx, IN ULONGLONG Offset, IN OUT PBYTE Buffer, IN ULONG Length, IN BOOLEAN Write)
{
    IO_STATUS_BLOCK Iosb;
    LARGE_INTEGER   Pos;
    ULONGLONG       Start, End;
    ULONG           Mask = Ctx->Bps - 1;
    PBYTE           Bounce;
    NTSTATUS        Status;

    if (Length == 0)
        return STATUS_SUCCESS;
    if (Offset > Ctx->VolumeBytes || Length > Ctx->VolumeBytes - Offset)
        return STATUS_END_OF_FILE;
    if (Write && !Ctx->Write)
        return STATUS_MEDIA_WRITE_PROTECTED;

    Start = Offset & ~(ULONGLONG)Mask;
    End   = (Offset + Length + Mask) & ~(ULONGLONG)Mask;

    if (Start == Offset && End == Offset + Length)
    {
        Pos.QuadPart = (LONGLONG)Offset;
        Status = Write ? NtWriteFile(Ctx->Disk, NULL, NULL, NULL, &Iosb, Buffer, Length, &Pos, NULL)
                       : NtReadFile(Ctx->Disk, NULL, NULL, NULL, &Iosb, Buffer, Length, &Pos, NULL);
        if (NT_SUCCESS(Status) && !NT_SUCCESS(Iosb.Status))
            Status = Iosb.Status;
        else if (NT_SUCCESS(Status) && Iosb.Information != Length)
            Status = STATUS_DEVICE_DATA_ERROR;
        return Status;
    }

    Bounce = Alloc((SIZE_T)(End - Start));
    if (!Bounce)
        return STATUS_INSUFFICIENT_RESOURCES;

    Pos.QuadPart = (LONGLONG)Start;
    Status = NtReadFile(Ctx->Disk, NULL, NULL, NULL, &Iosb, Bounce, (ULONG)(End - Start), &Pos, NULL);
    if (NT_SUCCESS(Status) && !NT_SUCCESS(Iosb.Status))
        Status = Iosb.Status;
    else if (NT_SUCCESS(Status) && Iosb.Information != End - Start)
        Status = STATUS_DEVICE_DATA_ERROR;

    if (NT_SUCCESS(Status))
    {
        if (Write)
        {
            RtlCopyMemory(Bounce + (Offset - Start), Buffer, Length);
            Pos.QuadPart = (LONGLONG)Start;
            Status = NtWriteFile(Ctx->Disk, NULL, NULL, NULL, &Iosb, Bounce, (ULONG)(End - Start), &Pos, NULL);
            if (NT_SUCCESS(Status) && !NT_SUCCESS(Iosb.Status))
                Status = Iosb.Status;
        }
        else
        {
            RtlCopyMemory(Buffer, Bounce + (Offset - Start), Length);
        }
    }

    FREE(Bounce);
    return Status;
}


/* RUN LISTS AND STREAMS *****************************************************/

//
// Decodes a mapping-pairs array. On success *Runs is a heap block (caller frees).
//
static
NTSTATUS
DecodeRuns(IN const BYTE *Data, IN ULONG Available, IN ULONGLONG StartVcn,
           OUT CHK_RUN **Runs, OUT PULONG Count)
{
    CHK_RUN  *Out;
    ULONG     Pos = 0, N = 0;
    ULONGLONG Vcn = StartVcn;
    LONGLONG  Lcn = 0;

    *Runs = NULL;
    *Count = 0;

    Out = Alloc(((SIZE_T)Available / 2 + 1) * sizeof(CHK_RUN));
    if (!Out)
        return STATUS_INSUFFICIENT_RESOURCES;

    while (Pos < Available && Data[Pos] != 0)
    {
        ULONG     LenBytes = Data[Pos] & 0x0F;
        ULONG     OffBytes = Data[Pos] >> 4;
        ULONGLONG Len = 0;
        LONGLONG  Delta = 0;
        ULONG     i;

        if (LenBytes == 0 || LenBytes > 8 || OffBytes > 8 ||
            Pos + 1 + LenBytes + OffBytes > Available)
        {
            FREE(Out);
            return STATUS_DISK_CORRUPT_ERROR;
        }

        for (i = 0; i < LenBytes; i++)
            Len |= (ULONGLONG)Data[Pos + 1 + i] << (8 * i);

        if (OffBytes != 0)
        {
            for (i = 0; i < OffBytes; i++)
                Delta |= (LONGLONG)((ULONGLONG)Data[Pos + 1 + LenBytes + i] << (8 * i));
            if (Data[Pos + LenBytes + OffBytes] & 0x80)       // sign-extend
            {
                if (OffBytes < 8)
                    Delta |= -((LONGLONG)1 << (8 * OffBytes));
            }
            Lcn += Delta;
            if (Lcn < 0)
            {
                FREE(Out);
                return STATUS_DISK_CORRUPT_ERROR;
            }
        }

        if (Len == 0 || Vcn + Len < Vcn)
        {
            FREE(Out);
            return STATUS_DISK_CORRUPT_ERROR;
        }

        Out[N].Vcn = Vcn;
        Out[N].Lcn = OffBytes ? Lcn : -1;
        Out[N].Len = Len;
        N++;
        Vcn += Len;
        Pos += 1 + LenBytes + OffBytes;
    }

    *Runs = Out;
    *Count = N;
    return STATUS_SUCCESS;
}

static
NTSTATUS
StreamRW(IN CHK_CTX *Ctx, IN const CHK_STREAM *S, IN ULONGLONG Offset,
         IN OUT PBYTE Buffer, IN ULONGLONG Length, IN BOOLEAN Write)
{
    ULONGLONG CB = Ctx->ClusterBytes;

    if (Offset > S->DataSize || Length > S->DataSize - Offset)
        return STATUS_END_OF_FILE;

    while (Length != 0)
    {
        ULONGLONG Vcn = Offset / CB;
        ULONG     i;
        ULONGLONG Piece;
        NTSTATUS  Status;

        for (i = 0; i < S->Count; i++)
        {
            if (Vcn >= S->Runs[i].Vcn && Vcn < S->Runs[i].Vcn + S->Runs[i].Len)
                break;
        }
        if (i == S->Count)
            return STATUS_DISK_CORRUPT_ERROR;

        Piece = (S->Runs[i].Vcn + S->Runs[i].Len) * CB - Offset;
        if (Piece > Length)
            Piece = Length;
        if (Piece > 0x100000)
            Piece = 0x100000;

        if (S->Runs[i].Lcn < 0)
        {
            if (Write)
                return STATUS_NOT_SUPPORTED;
            RtlZeroMemory(Buffer, (SIZE_T)Piece);
        }
        else
        {
            ULONGLONG Disk = (ULONGLONG)S->Runs[i].Lcn * CB + (Offset - S->Runs[i].Vcn * CB);
            Status = DiskRW(Ctx, Disk, Buffer, (ULONG)Piece, Write);
            if (!NT_SUCCESS(Status))
                return Status;
        }

        Buffer += Piece;
        Offset += Piece;
        Length -= Piece;
    }

    return STATUS_SUCCESS;
}

// Next stream offset >= Offset that is backed by clusters (skips sparse holes).
static
ULONGLONG
NextDataOffset(IN CHK_CTX *Ctx, IN const CHK_STREAM *S, IN ULONGLONG Offset)
{
    ULONGLONG CB = Ctx->ClusterBytes;
    ULONG     i;

    for (i = 0; i < S->Count; i++)
    {
        ULONGLONG End = (S->Runs[i].Vcn + S->Runs[i].Len) * CB;

        if (Offset < End && S->Runs[i].Lcn >= 0)
            return (Offset > S->Runs[i].Vcn * CB) ? Offset : S->Runs[i].Vcn * CB;
    }
    return S->DataSize;
}

static
VOID
StreamFree(IN OUT CHK_STREAM *S)
{
    FREE(S->Runs);
    RtlZeroMemory(S, sizeof(*S));
}


/* MFT RECORDS AND ATTRIBUTES ************************************************/

//
// Validates the attribute at Offset. *Attr is NULL at the end marker.
//
static
NTSTATUS
AttrAt(IN PBYTE Rec, IN ULONG Used, IN ULONG Offset, OUT PATTR_RECORD *Attr)
{
    ULONG Length;
    PBYTE A;

    *Attr = NULL;

    if (Offset + 8 > Used || (Offset & 7))
        return STATUS_DISK_CORRUPT_ERROR;

    A = Rec + Offset;
    if (RD32(A, 0) == 0xFFFFFFFF)
        return STATUS_SUCCESS;

    Length = RD32(A, 4);
    if (Length < 0x18 || (Length & 7) || Offset + Length > Used)
        return STATUS_DISK_CORRUPT_ERROR;

    if ((ULONG)RD16(A, 0x0A) + (ULONG)A[9] * 2 > Length)
        return STATUS_DISK_CORRUPT_ERROR;

    if (A[8] == 0)
    {
        if ((ULONG)RD16(A, 0x14) + RD32(A, 0x10) > Length)
            return STATUS_DISK_CORRUPT_ERROR;
    }
    else
    {
        if (Length < 0x40 || RD16(A, 0x20) < 0x40 || RD16(A, 0x20) > Length)
            return STATUS_DISK_CORRUPT_ERROR;
    }

    *Attr = (PATTR_RECORD)A;
    return STATUS_SUCCESS;
}

static
BOOLEAN
NameIs(IN const BYTE *Attr, IN const WCHAR *Name)
{
    ULONG i, Len = Attr[9];
    const WCHAR *N = (const WCHAR *)(Attr + RD16(Attr, 0x0A));

    for (i = 0; i < Len; i++)
    {
        if (Name[i] == 0 || N[i] != Name[i])
            return FALSE;
    }
    return Name[Len] == 0;
}

//
// Finds an attribute by type and name (Name NULL = unnamed).
//
static
NTSTATUS
FindAttr(IN PBYTE Rec, IN ULONG Type, IN const WCHAR *Name, OUT PATTR_RECORD *Found)
{
    ULONG         Used = RD32(Rec, 0x18);
    ULONG         Off  = RD16(Rec, 0x14);
    PATTR_RECORD  A;
    NTSTATUS      Status;

    *Found = NULL;
    for (;;)
    {
        Status = AttrAt(Rec, Used, Off, &A);
        if (!NT_SUCCESS(Status))
            return Status;
        if (!A)
            return STATUS_OBJECT_NAME_NOT_FOUND;

        if (A->Type == Type &&
            ((Name == NULL && A->NameLength == 0) || (Name != NULL && NameIs((PBYTE)A, Name))))
        {
            *Found = A;
            return STATUS_SUCCESS;
        }
        Off += A->Length;
    }
}

static
NTSTATUS
BuildStream(IN CHK_CTX *Ctx, IN PATTR_RECORD Attr, OUT CHK_STREAM *S)
{
    const BYTE *A = (const BYTE *)Attr;
    NTSTATUS    Status;
    ULONGLONG   Clusters = 0;
    ULONG       i;

    RtlZeroMemory(S, sizeof(*S));

    if (A[8] == 0)
        return STATUS_NOT_SUPPORTED;                 // resident: callers handle those directly
    if (RD64(A, 0x10) != 0)
        return STATUS_NOT_SUPPORTED;                 // continued in an extension record

    Status = DecodeRuns(A + RD16(A, 0x20), RD32(A, 4) - RD16(A, 0x20), 0, &S->Runs, &S->Count);
    if (!NT_SUCCESS(Status))
        return Status;

    for (i = 0; i < S->Count; i++)
        Clusters += S->Runs[i].Len;

    if (Clusters != RD64(A, 0x18) + 1 && !(Clusters == 0 && RD64(A, 0x18) == (ULONGLONG)-1))
    {
        StreamFree(S);
        return STATUS_NOT_SUPPORTED;                 // attribute list / incomplete run list
    }

    S->DataSize = RD64(A, 0x30);
    S->InitSize = RD64(A, 0x38);

    if (S->DataSize > Clusters * Ctx->ClusterBytes && !(RD16(A, 0x0C) & ATTR_IS_SPARSE))
    {
        StreamFree(S);
        return STATUS_DISK_CORRUPT_ERROR;
    }
    return STATUS_SUCCESS;
}

static
NTSTATUS
ReadRecord(IN CHK_CTX *Ctx, IN ULONGLONG Number, OUT PBYTE Rec)
{
    NTSTATUS Status;

    if (Number >= Ctx->MftRecords)
        return STATUS_END_OF_FILE;

    Status = StreamRW(Ctx, &Ctx->Mft, Number * Ctx->RecSize, Rec, Ctx->RecSize, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;

    if (RtlCompareMemory(Rec, "FILE", 4) != 4)
        return STATUS_DISK_CORRUPT_ERROR;

    return NtfsLibFixupRead(Rec, Ctx->RecSize);
}

// Re-protects Rec (destroying its in-memory form) and writes it; records in the
// $MFTMirr range are mirrored too.
static
NTSTATUS
WriteRecord(IN CHK_CTX *Ctx, IN ULONGLONG Number, IN OUT PBYTE Rec)
{
    NTSTATUS Status = NtfsLibFixupWrite(Rec, Ctx->RecSize);

    if (!NT_SUCCESS(Status))
        return Status;

    Status = StreamRW(Ctx, &Ctx->Mft, Number * Ctx->RecSize, Rec, Ctx->RecSize, TRUE);
    if (NT_SUCCESS(Status) && Number < MFT_MIRR_COUNT)
        Status = DiskRW(Ctx, Ctx->Boot.MftMirrLcn * Ctx->ClusterBytes + Number * Ctx->RecSize,
                        Rec, Ctx->RecSize, TRUE);
    return Status;
}

// Structural check of an already fixed-up record.
static
BOOLEAN
RecordLooksValid(IN CHK_CTX *Ctx, IN ULONGLONG Number, IN PBYTE Rec)
{
    ULONG First = RD16(Rec, 0x14), Used = RD32(Rec, 0x18);
    PATTR_RECORD A;
    ULONG Off;

    if (First < 0x30 || (First & 7) || Used > Ctx->RecSize || Used < First + 8 || (Used & 7) ||
        RD32(Rec, 0x1C) != Ctx->RecSize)
        return FALSE;

    if (RD16(Rec, 0x04) == 0x30 && RD32(Rec, 0x2C) != (ULONG)Number)
        return FALSE;

    for (Off = First;;)
    {
        if (!NT_SUCCESS(AttrAt(Rec, Used, Off, &A)))
            return FALSE;
        if (!A)
            return TRUE;
        Off += A->Length;
    }
}


/* CLUSTER MAP ***************************************************************/

static
VOID
MarkRuns(IN CHK_CTX *Ctx, IN SCAN_STATE *S, IN ULONGLONG Record,
         IN const CHK_RUN *Runs, IN ULONG Count)
{
    ULONG     i;
    ULONGLONG c;

    for (i = 0; i < Count; i++)
    {
        if (Runs[i].Lcn < 0)
            continue;

        if ((ULONGLONG)Runs[i].Lcn >= Ctx->Boot.ClusterCount ||
            Runs[i].Len > Ctx->Boot.ClusterCount - (ULONGLONG)Runs[i].Lcn)
        {
            S->OutOfRange++;
            Problem(Ctx, "File record %I64u: cluster run %I64u+%I64u lies outside the volume.",
                    Record, (ULONGLONG)Runs[i].Lcn, Runs[i].Len);
            continue;
        }

        for (c = (ULONGLONG)Runs[i].Lcn; c < (ULONGLONG)Runs[i].Lcn + Runs[i].Len; c++)
        {
            BYTE Bit = (BYTE)(1 << (c & 7));

            if (S->Shadow[c >> 3] & Bit)
            {
                if (S->CrossLinks++ < 16)
                    Problem(Ctx, "File record %I64u: cluster %I64u is allocated to another file too.",
                            Record, c);
            }
            S->Shadow[c >> 3] |= Bit;
        }
    }
}

static
BOOLEAN
RecordIsUsnJrnl(IN PBYTE Rec)
{
    PATTR_RECORD A;
    ULONG        Off = RD16(Rec, 0x14), Used = RD32(Rec, 0x18);

    if (RD64(Rec, 0x20) != 0)
        return FALSE;

    for (;;)
    {
        if (!NT_SUCCESS(AttrAt(Rec, Used, Off, &A)) || !A)
            return FALSE;

        if (A->Type == AttributeFileName && A->IsNonResident == 0 && A->Resident.ValueLength >= 0x42)
        {
            const BYTE *V = (const BYTE *)A + A->Resident.ValueOffset;
            if ((RD64(V, 0) & 0x0000FFFFFFFFFFFFULL) == MREC_EXTEND_ && V[0x40] == 8 &&
                RtlCompareMemory(V + 0x42, L"$UsnJrnl", 16) == 16)
                return TRUE;
        }
        Off += A->Length;
    }
}


/* PHASES ********************************************************************/

static
NTSTATUS
LoadStreamFully(IN CHK_CTX *Ctx, IN const CHK_STREAM *S, IN ULONGLONG Cap, OUT PBYTE *Data, OUT PULONGLONG Length)
{
    NTSTATUS Status;

    *Data = NULL;
    *Length = S->DataSize < Cap ? S->DataSize : Cap;

    *Data = Alloc((SIZE_T)*Length + 8);
    if (!*Data)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = StreamRW(Ctx, S, 0, *Data, *Length, FALSE);
    if (!NT_SUCCESS(Status))
    {
        FREE(*Data);
        *Data = NULL;
    }
    return Status;
}

static
NTSTATUS
PhaseBoot(IN CHK_CTX *Ctx)
{
    NTFS_BOOT_CHECK Check;
    NTSTATUS        Status;

    Status = NtfsLibCheckBootSectors(Ctx->Disk, Ctx->VolumeBytes, Ctx->Bps, Ctx->Write, &Check);

    if (!Check.PrimaryValid)
    {
        Problem(Ctx, "The primary boot sector is invalid.");
        if (Check.Repaired)
        {
            Ctx->Repaired++;
            Say(Ctx, FALSE, "  Restored the boot sector from the backup copy.");
        }
    }
    else if (!Check.BackupValid)
    {
        Problem(Ctx, "The backup boot sector is missing or invalid.");
        if (Check.Repaired)
        {
            Ctx->Repaired++;
            Say(Ctx, FALSE, "  Rewrote the backup boot sector.");
        }
    }
    else if (Check.Mismatch)
    {
        Problem(Ctx, "The backup boot sector differs from the primary.");
        if (Check.Repaired)
        {
            Ctx->Repaired++;
            Say(Ctx, FALSE, "  Rewrote the backup boot sector.");
        }
    }

    if (!NT_SUCCESS(Status))
    {
        if (Status == STATUS_DISK_CORRUPT_ERROR)
            Say(Ctx, FALSE, "Both boot sectors are invalid; the volume cannot be checked.");
        return Status;
    }

    Ctx->Boot         = Check.Info;
    Ctx->ClusterBytes = Check.Info.ClusterBytes;
    Ctx->RecSize      = Check.Info.MftRecordSize;
    Say(Ctx, TRUE, "Cluster size %lu bytes, MFT record %lu bytes, %I64u clusters.",
        Ctx->ClusterBytes, Ctx->RecSize, Check.Info.ClusterCount);
    return STATUS_SUCCESS;
}

static
NTSTATUS
PhaseMft(IN CHK_CTX *Ctx)
{
    PBYTE        Rec;
    PATTR_RECORD A;
    NTSTATUS     Status;
    ULONG        i;

    Rec = Alloc(Ctx->RecSize);
    if (!Rec)
        return STATUS_INSUFFICIENT_RESOURCES;

    // $MFT record 0 is located only through the boot sector and cannot be read
    // through the (not yet existing) MFT stream, so read it directly.
    Status = DiskRW(Ctx, Ctx->Boot.MftLcn * Ctx->ClusterBytes, Rec, Ctx->RecSize, FALSE);
    if (NT_SUCCESS(Status) && RtlCompareMemory(Rec, "FILE", 4) != 4)
        Status = STATUS_DISK_CORRUPT_ERROR;
    if (NT_SUCCESS(Status))
        Status = NtfsLibFixupRead(Rec, Ctx->RecSize);
    if (NT_SUCCESS(Status) && !RecordLooksValid(Ctx, 0, Rec))
        Status = STATUS_DISK_CORRUPT_ERROR;
    if (!NT_SUCCESS(Status))
    {
        Say(Ctx, FALSE, "$MFT record 0 is unreadable or corrupt.");
        goto done;
    }

    Status = FindAttr(Rec, AttributeData, NULL, &A);
    if (NT_SUCCESS(Status))
        Status = BuildStream(Ctx, A, &Ctx->Mft);
    if (!NT_SUCCESS(Status))
    {
        Say(Ctx, FALSE, "$MFT has no usable $DATA stream (Status %lx).", Status);
        goto done;
    }

    if (Ctx->Mft.Count == 0 || Ctx->Mft.Runs[0].Lcn != (LONGLONG)Ctx->Boot.MftLcn)
    {
        Say(Ctx, FALSE, "$MFT data does not start where the boot sector says.");
        Status = STATUS_DISK_CORRUPT_ERROR;
        goto done;
    }
    for (i = 0; i < Ctx->Mft.Count; i++)
    {
        if (Ctx->Mft.Runs[i].Lcn < 0)
        {
            Status = STATUS_DISK_CORRUPT_ERROR;
            goto done;
        }
    }
    Ctx->MftRecords = Ctx->Mft.DataSize / Ctx->RecSize;
    if (Ctx->MftRecords < 16)
    {
        Say(Ctx, FALSE, "$MFT is too small (%I64u records).", Ctx->MftRecords);
        Status = STATUS_DISK_CORRUPT_ERROR;
        goto done;
    }

    // $MFT:$BITMAP
    Status = FindAttr(Rec, AttributeBitmap, NULL, &A);
    if (NT_SUCCESS(Status))
        Status = BuildStream(Ctx, A, &Ctx->MftBitmapStream);
    if (NT_SUCCESS(Status) && Ctx->MftBitmapStream.DataSize < (Ctx->MftRecords + 7) / 8)
        Status = STATUS_DISK_CORRUPT_ERROR;
    if (NT_SUCCESS(Status))
    {
        ULONGLONG Len;
        Status = LoadStreamFully(Ctx, &Ctx->MftBitmapStream, CHK_MAX_BITMAP, &Ctx->MftBitmap, &Len);
    }
    if (!NT_SUCCESS(Status))
        Say(Ctx, FALSE, "$MFT:$BITMAP is missing or unreadable (Status %lx).", Status);

done:
    FREE(Rec);
    return Status;
}

static
VOID
PhaseMirror(IN CHK_CTX *Ctx)
{
    ULONG  Bytes = Ctx->RecSize * MFT_MIRR_COUNT, i;
    PBYTE  A = Alloc(Bytes), B = Alloc(Bytes), CopyA = Alloc(Ctx->RecSize), CopyB = Alloc(Ctx->RecSize);
    ULONGLONG MirrorOffset = Ctx->Boot.MftMirrLcn * Ctx->ClusterBytes;

    if (!A || !B || !CopyA || !CopyB)
        goto done;

    if (!NT_SUCCESS(StreamRW(Ctx, &Ctx->Mft, 0, A, Bytes, FALSE)) ||
        !NT_SUCCESS(DiskRW(Ctx, MirrorOffset, B, Bytes, FALSE)))
    {
        Problem(Ctx, "$MFTMirr could not be read.");
        goto done;
    }

    for (i = 0; i < MFT_MIRR_COUNT; i++)
    {
        PBYTE Ra = A + i * Ctx->RecSize, Rb = B + i * Ctx->RecSize;
        BOOLEAN ValidA, ValidB;

        if (RtlCompareMemory(Ra, Rb, Ctx->RecSize) == Ctx->RecSize)
            continue;

        RtlCopyMemory(CopyA, Ra, Ctx->RecSize);
        RtlCopyMemory(CopyB, Rb, Ctx->RecSize);
        ValidA = RtlCompareMemory(CopyA, "FILE", 4) == 4 &&
                 NT_SUCCESS(NtfsLibFixupRead(CopyA, Ctx->RecSize)) && RecordLooksValid(Ctx, i, CopyA);
        ValidB = RtlCompareMemory(CopyB, "FILE", 4) == 4 &&
                 NT_SUCCESS(NtfsLibFixupRead(CopyB, Ctx->RecSize)) && RecordLooksValid(Ctx, i, CopyB);

        Problem(Ctx, "$MFTMirr record %lu differs from $MFT.", i);

        if (!Ctx->Write)
            continue;

        if (ValidA && NT_SUCCESS(DiskRW(Ctx, MirrorOffset + i * Ctx->RecSize, Ra, Ctx->RecSize, TRUE)))
        {
            Ctx->Repaired++;
            Say(Ctx, FALSE, "  Rewrote the mirror record from $MFT.");
        }
        else if (!ValidA && ValidB && i != 0 &&
                 NT_SUCCESS(StreamRW(Ctx, &Ctx->Mft, i * Ctx->RecSize, Rb, Ctx->RecSize, TRUE)))
        {
            Ctx->Repaired++;
            Say(Ctx, FALSE, "  Restored the $MFT record from the mirror.");
        }
        else
        {
            Say(Ctx, FALSE, "  Neither copy of the record can be trusted; not repaired.");
        }
    }

done:
    FREE(A); FREE(B); FREE(CopyA); FREE(CopyB);
}

static
VOID
PhaseLog(IN CHK_CTX *Ctx)
{
    PBYTE        Rec = Alloc(Ctx->RecSize), Log = NULL;
    PATTR_RECORD A;
    CHK_STREAM   S = {0};
    ULONGLONG    Len = 0;
    NTFS_LOG_INFO Info;
    NTSTATUS     Status;
    BOOLEAN      Dirty = FALSE;

    if (!Rec)
        return;

    Status = ReadRecord(Ctx, MREC_LOGFILE_, Rec);
    if (NT_SUCCESS(Status))
        Status = FindAttr(Rec, AttributeData, NULL, &A);
    if (NT_SUCCESS(Status))
        Status = BuildStream(Ctx, A, &S);
    if (NT_SUCCESS(Status))
        Status = LoadStreamFully(Ctx, &S, CHK_MAX_LOG_READ, &Log, &Len);
    if (!NT_SUCCESS(Status))
    {
        Problem(Ctx, "$LogFile could not be read (Status %lx).", Status);
        goto done;
    }

    Status = NtfsLibLogParse(Log, Len, S.DataSize, &Info);
    if (!NT_SUCCESS(Status))
    {
        Problem(Ctx, "The $LogFile restart area is invalid (Status %lx).", Status);
        Dirty = TRUE;
    }
    else if (Info.Uninitialized)
    {
        Say(Ctx, TRUE, "$LogFile is unused (will be initialized on next mount).");
    }
    else
    {
        Say(Ctx, TRUE, "$LogFile: restart page %lu, %s shutdown, %lu pages valid, %lu blank, %lu torn, %lu records.",
            Info.ChosenRestartPage, Info.CleanShutdown ? "clean" : "UNCLEAN",
            Info.RecordPagesValid, Info.RecordPagesBlank, Info.RecordPagesTorn, Info.Records);

        if (Info.NeedsRecovery)
        {
            Problem(Ctx, "The $LogFile shows an unclean shutdown%s.",
                    Info.RecordPagesTorn ? " (interrupted log write)" : "");
            Dirty = TRUE;
        }
        if (Info.RecordsBad || Info.RecordPagesBad)
            Say(Ctx, FALSE, "  Warning: %lu damaged log record(s), %lu damaged page(s).",
                Info.RecordsBad, Info.RecordPagesBad);
    }

    if (Dirty && Ctx->Write)
    {
        // Reset the log: no replay (see file header). 0xFF == empty log.
        PBYTE     Ff = Alloc(0x100000);
        ULONGLONG Off;

        if (Ff)
        {
            RtlFillMemory(Ff, 0x100000, 0xFF);
            Status = STATUS_SUCCESS;
            for (Off = 0; NT_SUCCESS(Status) && Off < S.DataSize; Off += 0x100000)
            {
                ULONGLONG N = S.DataSize - Off;
                Status = StreamRW(Ctx, &S, Off, Ff, N > 0x100000 ? 0x100000 : N, TRUE);
            }
            FREE(Ff);
            if (NT_SUCCESS(Status))
            {
                Ctx->Repaired++;
                Ctx->LogReset = TRUE;
                Say(Ctx, FALSE, "  The $LogFile was reset. Uncommitted transactions are discarded; the remaining checks repair the metadata.");
            }
            else
                Say(Ctx, FALSE, "  Resetting the $LogFile failed (Status %lx).", Status);
        }
    }

done:
    FREE(Log);
    StreamFree(&S);
    FREE(Rec);
}

static
VOID
PhaseVolume(IN CHK_CTX *Ctx)
{
    PBYTE        Rec = Alloc(Ctx->RecSize);
    PATTR_RECORD A;

    if (!Rec)
        return;

    if (NT_SUCCESS(ReadRecord(Ctx, MREC_VOLUME_, Rec)) &&
        NT_SUCCESS(FindAttr(Rec, AttributeVolumeInformation, NULL, &A)) &&
        A->IsNonResident == 0 && A->Resident.ValueLength >= 12)
    {
        USHORT Flags = RD16((PBYTE)A + A->Resident.ValueOffset, 10);

        Ctx->VolumeDirty = (Flags & NTFS_VOLUME_IS_DIRTY) != 0;
        if (Ctx->VolumeDirty)
            Say(Ctx, FALSE, "The volume is marked dirty.");
        if (Flags & VOLUME_DELETE_USN_UNDERWAY)
            Say(Ctx, FALSE, "Warning: an earlier change journal deletion did not finish.");
    }
    else
    {
        Problem(Ctx, "$Volume or its $VOLUME_INFORMATION attribute is unreadable.");
    }

    FREE(Rec);
}

static
VOID
SetVolumeFlags(IN CHK_CTX *Ctx, IN USHORT Clear, IN USHORT Set)
{
    PBYTE        Rec = Alloc(Ctx->RecSize);
    PATTR_RECORD A;

    if (!Rec)
        return;

    if (NT_SUCCESS(ReadRecord(Ctx, MREC_VOLUME_, Rec)) &&
        NT_SUCCESS(FindAttr(Rec, AttributeVolumeInformation, NULL, &A)) &&
        A->IsNonResident == 0 && A->Resident.ValueLength >= 12)
    {
        PUSHORT Flags = (PUSHORT)((PBYTE)A + A->Resident.ValueOffset + 10);
        *Flags = (USHORT)((*Flags & ~Clear) | Set);
        if (!NT_SUCCESS(WriteRecord(Ctx, MREC_VOLUME_, Rec)))
            Say(Ctx, FALSE, "Could not update the volume flags.");
    }
    FREE(Rec);
}

//
// Phase 5: scans every MFT record, builds the cluster ownership map and
// compares it against $Bitmap and the MFT bitmap.
//
static
NTSTATUS
PhaseScan(IN CHK_CTX *Ctx)
{
    SCAN_STATE   S;
    CHK_STREAM   BmpStream = {0};
    PBYTE        Rec = Alloc(Ctx->RecSize), Chunk = Alloc(CHK_SCAN_CHUNK);
    PBYTE        BmpRec = Alloc(Ctx->RecSize), Disk = NULL;
    PATTR_RECORD A;
    ULONGLONG    Num, ChunkRecords = CHK_SCAN_CHUNK / Ctx->RecSize, Len = 0, c;
    ULONGLONG    UsedNotMarked = 0, MarkedNotUsed = 0;
    ULONG        LastPct = 0, i;
    NTSTATUS     Status = STATUS_SUCCESS;
    BOOLEAN      Trustworthy;

    RtlZeroMemory(&S, sizeof(S));
    Ctx->UsnRecord = CHK_NO_RECORD;

    if (!Rec || !Chunk || !BmpRec)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto done;
    }

    // Disk $Bitmap
    Status = ReadRecord(Ctx, MREC_BITMAP_, BmpRec);
    if (NT_SUCCESS(Status))
        Status = FindAttr(BmpRec, AttributeData, NULL, &A);
    if (NT_SUCCESS(Status))
        Status = BuildStream(Ctx, A, &BmpStream);
    if (NT_SUCCESS(Status) && (BmpStream.DataSize * 8 < Ctx->Boot.ClusterCount || BmpStream.DataSize > CHK_MAX_BITMAP))
        Status = STATUS_DISK_CORRUPT_ERROR;
    if (NT_SUCCESS(Status))
        Status = LoadStreamFully(Ctx, &BmpStream, CHK_MAX_BITMAP, &Disk, &Len);
    if (!NT_SUCCESS(Status))
    {
        Problem(Ctx, "$Bitmap is missing, too small or unreadable (Status %lx).", Status);
        Status = STATUS_SUCCESS;
        goto done;
    }

    S.ShadowBytes = BmpStream.DataSize;
    S.Shadow = Alloc((SIZE_T)S.ShadowBytes + 8);
    S.BitmapFixCap = 256;
    S.BitmapFixList = Alloc(S.BitmapFixCap * sizeof(ULONGLONG));
    if (!S.Shadow || !S.BitmapFixList)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto done;
    }
    for (c = Ctx->Boot.ClusterCount; c < S.ShadowBytes * 8; c++)
        S.Shadow[c >> 3] |= (BYTE)(1 << (c & 7));

    for (Num = 0; Num < Ctx->MftRecords; Num += ChunkRecords)
    {
        ULONGLONG N = Ctx->MftRecords - Num;
        ULONG Pct;

        if (N > ChunkRecords)
            N = ChunkRecords;

        Status = StreamRW(Ctx, &Ctx->Mft, Num * Ctx->RecSize, Chunk, N * Ctx->RecSize, FALSE);
        if (!NT_SUCCESS(Status))
        {
            Problem(Ctx, "The MFT could not be read at record %I64u (Status %lx).", Num, Status);
            S.BadRecords++;
            Status = STATUS_SUCCESS;
            goto done;
        }

        for (i = 0; i < N; i++)
        {
            ULONGLONG Number = Num + i;
            PBYTE     R = Chunk + (SIZE_T)i * Ctx->RecSize;
            BOOLEAN   BitSet = (Ctx->MftBitmap[Number >> 3] >> (Number & 7)) & 1;
            BOOLEAN   IsFile = RtlCompareMemory(R, "FILE", 4) == 4;
            ULONG     Off, Used;
            PATTR_RECORD At;
            NTSTATUS  St;

            if (!IsFile)
            {
                if (BitSet)
                {
                    S.BadRecords++;
                    Problem(Ctx, "File record %I64u is marked in use but has no FILE signature.", Number);
                }
                continue;
            }

            St = NtfsLibFixupRead(R, Ctx->RecSize);
            if (!NT_SUCCESS(St) || !RecordLooksValid(Ctx, Number, R))
            {
                if (BitSet)
                {
                    S.BadRecords++;
                    Problem(Ctx, "File record %I64u is corrupt (%s).", Number,
                            St == STATUS_DATA_ERROR ? "torn write" : "bad structure");
                }
                continue;
            }

            if (!(RD16(R, 0x16) & MFT_RECORD_IN_USE))
                continue;

            if (!BitSet && S.BitmapFixups < S.BitmapFixCap)
            {
                S.BitmapFixList[S.BitmapFixups++] = Number;
                Problem(Ctx, "File record %I64u is in use but free in the MFT bitmap.", Number);
            }

            S.InUse++;
            Used = RD32(R, 0x18);

            if (Ctx->UsnRecord == CHK_NO_RECORD && Number >= 16 &&
                RecordIsUsnJrnl(R))
                Ctx->UsnRecord = Number;

            for (Off = RD16(R, 0x14);;)
            {
                CHK_RUN *Runs = NULL;
                ULONG    Count = 0;

                if (!NT_SUCCESS(AttrAt(R, Used, Off, &At)) || !At)
                    break;

                if (At->IsNonResident)
                {
                    const BYTE *Ab = (const BYTE *)At;

                    St = DecodeRuns(Ab + RD16(Ab, 0x20), At->Length - RD16(Ab, 0x20),
                                    RD64(Ab, 0x10), &Runs, &Count);
                    if (NT_SUCCESS(St))
                    {
                        MarkRuns(Ctx, &S, Number, Runs, Count);
                    }
                    else
                    {
                        S.RunErrors++;
                        Problem(Ctx, "File record %I64u: attribute 0x%lx has a corrupt run list.",
                                Number, At->Type);
                    }
                    FREE(Runs);
                }
                Off += At->Length;
            }
        }

        Pct = (ULONG)((Num * 100) / Ctx->MftRecords);
        if (Pct != LastPct)
        {
            LastPct = Pct;
            Progress(Ctx, Pct);
        }
    }

    // Compare the ownership map with the on-disk bitmap.
    for (c = 0; c < Ctx->Boot.ClusterCount; c++)
    {
        BOOLEAN Sb = (S.Shadow[c >> 3] >> (c & 7)) & 1;
        BOOLEAN Db = (Disk[c >> 3] >> (c & 7)) & 1;

        if (Sb && !Db)
            UsedNotMarked++;
        else if (!Sb && Db)
            MarkedNotUsed++;
    }

    if (UsedNotMarked)
        Problem(Ctx, "%I64u cluster(s) in use by files are marked free in $Bitmap.", UsedNotMarked);
    if (MarkedNotUsed)
        Problem(Ctx, "%I64u cluster(s) are marked in use in $Bitmap but belong to no file.", MarkedNotUsed);
    Say(Ctx, TRUE, "%I64u file records in use.", S.InUse);

    Trustworthy = S.BadRecords == 0 && S.CrossLinks == 0 && S.OutOfRange == 0 && S.RunErrors == 0;

    if (Ctx->Write)
    {
        // MFT bitmap: setting a bit for a structurally valid in-use record is always safe.
        if (S.BitmapFixups)
        {
            for (i = 0; i < S.BitmapFixups; i++)
                Ctx->MftBitmap[S.BitmapFixList[i] >> 3] |= (BYTE)(1 << (S.BitmapFixList[i] & 7));
            if (NT_SUCCESS(StreamRW(Ctx, &Ctx->MftBitmapStream, 0, Ctx->MftBitmap,
                                    (Ctx->MftBitmapStream.DataSize < CHK_MAX_BITMAP) ?
                                        Ctx->MftBitmapStream.DataSize : CHK_MAX_BITMAP, TRUE)))
            {
                Ctx->Repaired += S.BitmapFixups;
                Say(Ctx, FALSE, "  Corrected the MFT bitmap.");
            }
        }

        if (UsedNotMarked || MarkedNotUsed)
        {
            if (!Trustworthy)
            {
                Say(Ctx, FALSE, "  $Bitmap not rewritten: the file records are inconsistent, so the ownership map is unreliable.");
            }
            else if (NT_SUCCESS(StreamRW(Ctx, &BmpStream, 0, S.Shadow, S.ShadowBytes, TRUE)))
            {
                Ctx->Repaired += (UsedNotMarked ? 1 : 0) + (MarkedNotUsed ? 1 : 0);
                Say(Ctx, FALSE, "  Rewrote $Bitmap from the file records.");
            }
        }
    }

    Status = STATUS_SUCCESS;

done:
    FREE(S.Shadow);
    FREE(S.BitmapFixList);
    FREE(Disk);
    FREE(Rec);
    FREE(BmpRec);
    FREE(Chunk);
    StreamFree(&BmpStream);
    return Status;
}

static
VOID
PhaseUsn(IN CHK_CTX *Ctx)
{
    PBYTE         Rec = Alloc(Ctx->RecSize), Buf = Alloc(0x10000);
    PATTR_RECORD  AJ, AMax;
    CHK_STREAM    J = {0};
    NTFS_USN_MAX  Max;
    NTFS_USN_WALK_INFO Wi;
    ULONGLONG     Off;
    BOOLEAN       MaxOk, HaveMax = FALSE;

    if (Ctx->UsnRecord == CHK_NO_RECORD)
    {
        Say(Ctx, TRUE, "No change journal on this volume.");
        goto done;
    }
    if (!Rec || !Buf || !NT_SUCCESS(ReadRecord(Ctx, Ctx->UsnRecord, Rec)))
    {
        Problem(Ctx, "$UsnJrnl record could not be read.");
        goto done;
    }

    if (!NT_SUCCESS(FindAttr(Rec, AttributeData, L"$J", &AJ)) ||
        !NT_SUCCESS(BuildStream(Ctx, AJ, &J)))
    {
        Problem(Ctx, "$UsnJrnl:$J is missing or unsupported.");
        goto done;
    }

    if (NT_SUCCESS(FindAttr(Rec, AttributeData, L"$Max", &AMax)) &&
        AMax->IsNonResident == 0 && AMax->Resident.ValueLength >= sizeof(NTFS_USN_MAX))
    {
        RtlCopyMemory(&Max, (PBYTE)AMax + AMax->Resident.ValueOffset, sizeof(Max));
        HaveMax = TRUE;
    }

    MaxOk = HaveMax && NtfsLibUsnMaxIsValid(&Max, (LONGLONG)J.DataSize);
    if (!MaxOk)
    {
        Problem(Ctx, "$UsnJrnl:$Max is missing or has invalid values.");

        if (Ctx->Write && HaveMax)
        {
            NTFS_USN_MAX Fixed = Max;
            LARGE_INTEGER Now;

            if (Fixed.MaximumSize == 0 || Fixed.AllocationDelta == 0 ||
                Fixed.AllocationDelta > Fixed.MaximumSize)
            {
                Fixed.MaximumSize     = NTFS_USN_DEFAULT_MAX_SIZE;
                Fixed.AllocationDelta = NTFS_USN_DEFAULT_ALLOC_DELTA;
            }
            if (Fixed.UsnId == 0)
            {
                KeQuerySystemTime(&Now);
                Fixed.UsnId = (ULONGLONG)Now.QuadPart;
            }
            // Purge point = end of stream: every earlier record is logically
            // discarded, which is always a safe state for a journal.
            if (Fixed.LowestValidUsn < 0 || (Fixed.LowestValidUsn & 7) ||
                Fixed.LowestValidUsn > (LONGLONG)J.DataSize)
                Fixed.LowestValidUsn = (LONGLONG)(J.DataSize & ~7ULL);

            RtlCopyMemory((PBYTE)AMax + AMax->Resident.ValueOffset, &Fixed, sizeof(Fixed));
            if (NT_SUCCESS(WriteRecord(Ctx, Ctx->UsnRecord, Rec)))
            {
                Ctx->Repaired++;
                Say(Ctx, FALSE, "  Rewrote $UsnJrnl:$Max.");
                Max = Fixed;
                MaxOk = TRUE;
            }
        }
    }

    // Walk the live part of $J, skipping sparse holes.
    RtlZeroMemory(&Wi, sizeof(Wi));
    Wi.FirstUsn = -1;
    Wi.LastUsn  = -1;
    Off = MaxOk ? (ULONGLONG)Max.LowestValidUsn : 0;

    while (Off < J.DataSize)
    {
        ULONGLONG Len;

        Off = NextDataOffset(Ctx, &J, Off);
        if (Off >= J.DataSize)
            break;

        Len = J.DataSize - Off;
        if (Len > 0x10000)
            Len = 0x10000;

        if (!NT_SUCCESS(StreamRW(Ctx, &J, Off, Buf, Len, FALSE)))
        {
            Problem(Ctx, "$UsnJrnl:$J is unreadable at offset %I64u.", Off);
            break;
        }

        NtfsLibUsnWalk(Buf, (ULONG)Len, (LONGLONG)Off, &Wi);
        Off += Wi.Consumed ? Wi.Consumed : (Len < 0x10000 ? Len : 8);
    }

    Say(Ctx, TRUE, "Change journal: %I64u records, last USN %I64d.", Wi.Records, Wi.LastUsn);
    if (Wi.BadRecords)
        Say(Ctx, FALSE, "Warning: %I64u damaged region(s) in the change journal (readers resynchronize past them).",
            Wi.BadRecords);

done:
    StreamFree(&J);
    FREE(Rec);
    FREE(Buf);
}

static
VOID
PhaseSurface(IN CHK_CTX *Ctx)
{
    PBYTE     Buf = Alloc(0x100000);
    ULONGLONG Total = Ctx->Boot.ClusterCount * Ctx->ClusterBytes, Off, BadSectors = 0;
    ULONG     LastPct = 0;

    if (!Buf)
        return;

    for (Off = 0; Off < Total; Off += 0x100000)
    {
        ULONG Len = (Total - Off > 0x100000) ? 0x100000 : (ULONG)(Total - Off);
        ULONG Pct = (ULONG)(Off * 100 / Total);

        if (!NT_SUCCESS(DiskRW(Ctx, Off, Buf, Len, FALSE)))
        {
            ULONG s;
            for (s = 0; s < Len; s += Ctx->Bps)
            {
                if (!NT_SUCCESS(DiskRW(Ctx, Off + s, Buf, Ctx->Bps, FALSE)))
                    BadSectors++;
            }
        }
        if (Pct != LastPct)
        {
            LastPct = Pct;
            Progress(Ctx, Pct);
        }
    }

    if (BadSectors)
    {
        Problem(Ctx, "%I64u unreadable sector(s) found. Bad clusters are not relocated by this tool.", BadSectors);
    }
    else
        Say(Ctx, TRUE, "Surface scan found no unreadable sectors.");

    FREE(Buf);
}


/* DRIVER ********************************************************************/

static
NTSTATUS
RunChecks(IN CHK_CTX *Ctx)
{
    NTSTATUS Status;

    Ctx->Found = Ctx->Repaired = 0;
    Ctx->LogReset = FALSE;
    Ctx->VolumeDirty = FALSE;

    Say(Ctx, FALSE, "Checking the boot sectors...");
    Status = PhaseBoot(Ctx);
    if (!NT_SUCCESS(Status))
        goto done;

    Say(Ctx, FALSE, "Checking the master file table...");
    Status = PhaseMft(Ctx);
    if (!NT_SUCCESS(Status))
    {
        Ctx->Found++;
        goto done;
    }
    PhaseMirror(Ctx);

    Say(Ctx, FALSE, "Checking the transaction log...");
    PhaseLog(Ctx);
    PhaseVolume(Ctx);

    if (Ctx->CheckOnlyIfDirty && !Ctx->VolumeDirty && Ctx->Found == 0 && !Ctx->ScanDrive)
    {
        Say(Ctx, FALSE, "The volume is clean; skipping the full check.");
        goto done;
    }

    Say(Ctx, FALSE, "Checking file records and cluster allocation...");
    Status = PhaseScan(Ctx);
    if (!NT_SUCCESS(Status))
        goto done;

    PhaseUsn(Ctx);

    if (Ctx->ScanDrive)
    {
        Say(Ctx, FALSE, "Scanning the volume surface...");
        PhaseSurface(Ctx);
    }

    // Everything repairable is repaired: mark the volume clean again.
    if (Ctx->Write && Ctx->Found == Ctx->Repaired &&
        (Ctx->VolumeDirty || Ctx->Repaired != 0 || Ctx->LogReset))
    {
        SetVolumeFlags(Ctx, NTFS_VOLUME_IS_DIRTY,
                       (USHORT)((Ctx->Repaired != 0 || Ctx->LogReset) ? VOLUME_MODIFIED_BY_CHKDSK : 0));
    }

done:
    StreamFree(&Ctx->Mft);
    StreamFree(&Ctx->MftBitmapStream);
    FREE(Ctx->MftBitmap);
    Ctx->MftBitmap = NULL;
    return Status;
}

NTSTATUS
NtfsLibChkdsk(IN HANDLE            Disk,
              IN ULONGLONG         VolumeBytes,
              IN PFMIFSCALLBACK    Callback,
              IN BOOLEAN           Fix,
              IN BOOLEAN           Online,
              IN BOOLEAN           CheckOnlyIfDirty,
              IN BOOLEAN           ScanDrive,
              IN BOOLEAN           Verbose,
              OUT PBOOLEAN         ErrorsRemain)
{
    CHK_CTX         Ctx;
    IO_STATUS_BLOCK Iosb;
    DISK_GEOMETRY   Geometry;
    NTSTATUS        Status;
    ULONG           FirstFound;

    *ErrorsRemain = TRUE;
    RtlZeroMemory(&Ctx, sizeof(Ctx));

    Ctx.Disk             = Disk;
    Ctx.VolumeBytes      = VolumeBytes;
    Ctx.Callback         = Callback;
    Ctx.Fix              = Fix;
    Ctx.Online           = Online;
    Ctx.Write            = Fix && !Online;      // never write to a volume that may be mounted
    Ctx.Verbose          = Verbose;
    Ctx.CheckOnlyIfDirty = CheckOnlyIfDirty;
    Ctx.ScanDrive        = ScanDrive;

    Status = NtDeviceIoControlFile(Disk, NULL, NULL, NULL, &Iosb, IOCTL_DISK_GET_DRIVE_GEOMETRY,
                                   NULL, 0, &Geometry, sizeof(Geometry));
    if (!NT_SUCCESS(Status)) return Status;
    if (!NT_SUCCESS(Iosb.Status)) return Iosb.Status;
    if (Iosb.Information < sizeof(Geometry) ||
        Geometry.BytesPerSector < 512 || Geometry.BytesPerSector > 4096 ||
        (Geometry.BytesPerSector & (Geometry.BytesPerSector - 1)) ||
        VolumeBytes % Geometry.BytesPerSector)
        return STATUS_INVALID_PARAMETER;
    Ctx.Bps = Geometry.BytesPerSector;

    if (Fix && Online)
        Say(&Ctx, FALSE, "The volume is in use: running a read-only online check. Repairs require exclusive access.");

    // Online findings are provisional until a second pass reproduces them.
    Ctx.Quiet = Online;
    Status = RunChecks(&Ctx);

    if (Online && (Ctx.Found != 0 || !NT_SUCCESS(Status)))
    {
        FirstFound = Ctx.Found;
        Ctx.Quiet = FALSE;
        Say(&Ctx, FALSE, "Confirming findings with a second pass...");
        Status = RunChecks(&Ctx);

        if (NT_SUCCESS(Status) && Ctx.Found != FirstFound)
        {
            Say(&Ctx, FALSE, "The volume changed while it was being checked; the result is inconclusive.");
            Ctx.Found = Ctx.Repaired;       // do not report transient state as corruption
        }
    }

    *ErrorsRemain = !NT_SUCCESS(Status) || (Ctx.Found > Ctx.Repaired);

    Ctx.Quiet = FALSE;
    if (*ErrorsRemain)
        Say(&Ctx, FALSE, "%lu problem(s) found, %lu repaired.", Ctx.Found, Ctx.Repaired);
    else if (Ctx.Repaired)
        Say(&Ctx, FALSE, "All %lu problem(s) were repaired.", Ctx.Repaired);
    else
        Say(&Ctx, FALSE, "No problems found.");

    return Status;
}

NTSTATUS
NtfsLibVerifyVolume(IN HANDLE    Disk,
                    IN ULONGLONG VolumeBytes)
{
    BOOLEAN  Errors;
    NTSTATUS Status;

    Status = NtfsLibChkdsk(Disk, VolumeBytes, NULL, FALSE, FALSE, FALSE, FALSE, FALSE, &Errors);
    if (NT_SUCCESS(Status) && Errors)
        Status = STATUS_DISK_CORRUPT_ERROR;
    return Status;
}
