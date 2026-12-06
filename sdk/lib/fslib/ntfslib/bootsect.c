/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS NTFS FS library
 * FILE:        lib/fslib/ntfslib/bootsect.c
 * PURPOSE:     NTFS lib
 * PROGRAMMERS: Pierre Schweitzer, Klachkov Valery
 */

/* INCLUDES ******************************************************************/

#include <ntfslib.h>

#define NDEBUG
#include <debug.h>


/* FUNCTIONS *****************************************************************/

//
// Minimal real-mode bootstrap. A freshly formatted volume has no boot loader
// (the installer / bootcode tool puts one there), but a BIOS may still jump to
// offset 0x54 if the user picks the partition. 426 zero bytes there decode as
// "add [bx+si],al" and run off into the weeds, so print a message and halt
// instead. The code is position-independent apart from the message address
// (0x7C00 + BOOTSTUB_MSG_OFFSET).
//
//   cli ; xor ax,ax ; mov ds,ax ; mov ss,ax ; mov sp,7C00h ; sti
//   mov si,7C73h
// L:lodsb ; or al,al ; jz H ; mov ah,0Eh ; mov bx,7 ; int 10h ; jmp L
// H:hlt ; jmp H
//
#define BOOTSTUB_MSG_OFFSET  0x73   // Sector offset of the message

static const BYTE BootStubCode[] =
{
    0xFA,                   // cli
    0x31, 0xC0,             // xor ax, ax
    0x8E, 0xD8,             // mov ds, ax
    0x8E, 0xD0,             // mov ss, ax
    0xBC, 0x00, 0x7C,       // mov sp, 0x7C00
    0xFB,                   // sti
    0xBE, 0x73, 0x7C,       // mov si, 0x7C73 (message)
    0xAC,                   // lodsb
    0x08, 0xC0,             // or al, al
    0x74, 0x09,             // jz halt
    0xB4, 0x0E,             // mov ah, 0x0E
    0xBB, 0x07, 0x00,       // mov bx, 7
    0xCD, 0x10,             // int 0x10
    0xEB, 0xF2,             // jmp lodsb
    0xF4,                   // halt: hlt
    0xEB, 0xFD              // jmp halt
};

static const CHAR BootStubMessage[] =
    "\r\nReactOS NTFS: no boot loader installed on this volume.\r\n";

//
// Compile-time layout guard: the message must start exactly where the stub's
// hard-coded 'mov si' points (sector offset 0x73 == 0x54 + code size).
//
typedef char BootStubLayoutCheck[(0x54 + sizeof(BootStubCode) == BOOTSTUB_MSG_OFFSET) ? 1 : -1];

static
VOID
FillBootstrap(OUT PBOOT_SECTOR BootSector)
{
    RtlCopyMemory(BootSector->BootStrap, BootStubCode, sizeof(BootStubCode));
    RtlCopyMemory(BootSector->BootStrap + sizeof(BootStubCode),
                  BootStubMessage, sizeof(BootStubMessage));
}

static
VOID
FillJumpInstruction(OUT PBOOT_SECTOR BootSector)
{
    BootSector->Jump[0] = 0xEB;  // jmp
    BootSector->Jump[1] = 0x52;  // 82
    BootSector->Jump[2] = 0x90;  // nop
}

static
VOID
FillOemId(OUT PBOOT_SECTOR BootSector)
{
    BootSector->OEMID.QuadPart = OEM_ID;
}

static
VOID
FillBiosParametersBlock(OUT PBIOS_PARAMETERS_BLOCK BiosParametersBlock)
{
    // See: https://en.wikipedia.org/wiki/BIOS_parameter_block

    BiosParametersBlock->BytesPerSector    = (USHORT)BYTES_PER_SECTOR;
    BiosParametersBlock->SectorsPerCluster = (BYTE)SECTORS_PER_CLUSTER;

    BiosParametersBlock->MediaId = IS_HARD_DRIVE ? 0xF8 : 0xF0;

    BiosParametersBlock->SectorsPerTrack = (USHORT)SECTORS_PER_TRACK;
    BiosParametersBlock->Heads           = DISK_HEADS;
    BiosParametersBlock->HiddenSectorsCount = HIDDEN_SECTORS;
}

static
VOID
FillExBiosParametersBlock(OUT PEXTENDED_BIOS_PARAMETERS_BLOCK ExBiosParametersBlock)
{
    // See: https://en.wikipedia.org/wiki/BIOS_parameter_block

    ExBiosParametersBlock->Header      = EBPB_HEADER;
    ExBiosParametersBlock->SectorCount = TOTAL_SECTORS;

    ExBiosParametersBlock->MftLocation     = LAYOUT.MftLcn;
    ExBiosParametersBlock->MftMirrLocation = LAYOUT.MftMirrLcn;

    ExBiosParametersBlock->ClustersPerMftRecord   = LAYOUT.ClustersPerMftRecord;
    ExBiosParametersBlock->ClustersPerIndexRecord = LAYOUT.ClustersPerIndexRecord;

    ExBiosParametersBlock->SerialNumber = LAYOUT.SerialNumber;
}

//
// Writes the backup boot sector to the last sector of the volume, which is the
// sector immediately following the addressable area (LAYOUT.TotalSectors).
//
static
NTSTATUS
WriteBackupBootSector(IN PBOOT_SECTOR BootSector)
{
    NTSTATUS        Status;
    IO_STATUS_BLOCK IoStatusBlock;
    LARGE_INTEGER   Offset;
    PBYTE           Sector;
    ULONG           Bps = BYTES_PER_SECTOR;

    Sector = RtlAllocateHeap(RtlGetProcessHeap(), 0, Bps);
    if (!Sector)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Sector, Bps);
    RtlCopyMemory(Sector, BootSector, (Bps < sizeof(BOOT_SECTOR)) ? Bps : sizeof(BOOT_SECTOR));

    Offset.QuadPart = (LONGLONG)TOTAL_SECTORS * Bps;

    Status = NtWriteFile(DISK_HANDLE,
                         NULL,
                         NULL,
                         NULL,
                         &IoStatusBlock,
                         Sector,
                         Bps,
                         &Offset,
                         NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Backup boot sector write failed (Status %lx)\n", Status);
    }

    FREE(Sector);

    return Status;
}

//
// Reads both boot sectors back and compares them with what was written, so a
// silently failing write (or a device that ignores it) is caught at format time.
//
static
NTSTATUS
VerifyBootSectors(IN PBOOT_SECTOR BootSector)
{
    NTSTATUS        Status;
    IO_STATUS_BLOCK IoStatusBlock;
    LARGE_INTEGER   Offset;
    PBYTE           Sector;
    ULONG           Bps = BYTES_PER_SECTOR;
    ULONG           Pass;

    Sector = RtlAllocateHeap(RtlGetProcessHeap(), 0, Bps);
    if (!Sector)
        return STATUS_INSUFFICIENT_RESOURCES;

    for (Pass = 0; Pass < 2; Pass++)
    {
        Offset.QuadPart = (Pass == 0) ? 0LL : (LONGLONG)TOTAL_SECTORS * Bps;

        Status = NtReadFile(DISK_HANDLE, NULL, NULL, NULL, &IoStatusBlock,
                            Sector, Bps, &Offset, NULL);
        if (NT_SUCCESS(Status) && !NT_SUCCESS(IoStatusBlock.Status))
            Status = IoStatusBlock.Status;
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Boot sector readback failed (pass %lu, Status %lx)\n", Pass, Status);
            break;
        }

        if (RtlCompareMemory(Sector, BootSector, sizeof(BOOT_SECTOR)) != sizeof(BOOT_SECTOR))
        {
            DPRINT1("Boot sector readback mismatch (pass %lu)\n", Pass);
            Status = STATUS_DEVICE_DATA_ERROR;
            break;
        }
    }

    FREE(Sector);
    return Status;
}

NTSTATUS
WriteBootSector(VOID)
{
    NTSTATUS        Status;
    IO_STATUS_BLOCK IoStatusBlock;
    PBOOT_SECTOR    BootSector;
    PBYTE           BootRegion;
    LARGE_INTEGER   Offset;
    ULONG           RegionSize;

    // The whole $Boot region (8192 bytes rounded up to clusters). Only the
    // first sector carries the BPB; the rest is zeroed bootstrap area.
    RegionSize = LAYOUT.BootClusters * BYTES_PER_CLUSTER;

    BootRegion = RtlAllocateHeap(RtlGetProcessHeap(), 0, RegionSize);
    if (!BootRegion)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(BootRegion, RegionSize);

    BootSector = (PBOOT_SECTOR)BootRegion;

    FillJumpInstruction(BootSector);
    FillOemId(BootSector);

    FillBiosParametersBlock(&(BootSector->BPB));
    FillExBiosParametersBlock(&(BootSector->EBPB));

    FillBootstrap(BootSector);

    BootSector->EndSector = BOOT_SECTOR_END;

    // Validate what we are about to write with the very same checks chkdsk and
    // a driver apply on mount. If the layout is inconsistent, bail out now:
    // the volume still reads as RAW (the stale boot sectors were zeroed first),
    // which is far better than a boot sector that looks valid but is not.
    {
        NTFS_BOOT_INFO Info;

        Status = NtfsLibCheckBootSector(BootSector, DISK_LEN->Length.QuadPart, &Info);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Refusing to write an invalid boot sector (Status %lx)\n", Status);
            FREE(BootRegion);
            return Status;
        }
    }

    // Write the $Boot region at LCN 0.
    Offset.QuadPart = 0LL;
    Status = NtWriteFile(DISK_HANDLE,
                         NULL,
                         NULL,
                         NULL,
                         &IoStatusBlock,
                         BootRegion,
                         RegionSize,
                         &Offset,
                         NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("BootSector write failed. NtWriteFile() failed (Status %lx)\n", Status);
        FREE(BootRegion);
        return Status;
    }

    // Write the backup boot sector at the very end of the volume.
    Status = WriteBackupBootSector(BootSector);
    if (NT_SUCCESS(Status))
        Status = VerifyBootSectors(BootSector);

    FREE(BootRegion);

    return Status;
}


/* BOOT SECTOR VALIDATION ****************************************************/

static
BOOLEAN
IsPowerOfTwo(IN ULONGLONG Value)
{
    return Value != 0 && (Value & (Value - 1)) == 0;
}

//
// Sectors per cluster: 1..0x80 is literal; values above 0x80 encode 2^(256-v)
// (used for clusters larger than 64 KiB).
//
static
BOOLEAN
DecodeSectorsPerCluster(IN BYTE Value, OUT PULONG Sectors)
{
    if (Value == 0)
        return FALSE;

    if (Value <= 0x80)
    {
        if (!IsPowerOfTwo(Value))
            return FALSE;
        *Sectors = Value;
        return TRUE;
    }

    if (256 - Value > 12)
        return FALSE;

    *Sectors = 1UL << (256 - Value);
    return TRUE;
}

//
// MFT / index record size: positive = clusters, negative = 2^-n bytes.
//
static
BOOLEAN
DecodeRecordSize(IN CHAR Value, IN ULONG ClusterBytes, OUT PULONG Bytes)
{
    ULONGLONG Size;

    if (Value > 0)
        Size = (ULONGLONG)Value * ClusterBytes;
    else if (Value < 0 && -(LONG)Value >= 9 && -(LONG)Value <= 16)
        Size = 1ULL << (-(LONG)Value);
    else
        return FALSE;

    if (Size < 512 || Size > 0x10000 || !IsPowerOfTwo(Size))
        return FALSE;

    *Bytes = (ULONG)Size;
    return TRUE;
}

NTSTATUS
NtfsLibCheckBootSector(IN const BOOT_SECTOR *BootSector,
                       IN ULONGLONG          VolumeBytes,
                       OUT PNTFS_BOOT_INFO   Info)
{
    NTFS_BOOT_INFO Local;
    ULONG          Spc, i;

    RtlZeroMemory(&Local, sizeof(Local));

    if (BootSector->Jump[0] != 0xEB && BootSector->Jump[0] != 0xE9)
        return STATUS_DISK_CORRUPT_ERROR;

    if (BootSector->OEMID.QuadPart != OEM_ID || BootSector->EndSector != BOOT_SECTOR_END)
        return STATUS_DISK_CORRUPT_ERROR;

    Local.BytesPerSector = BootSector->BPB.BytesPerSector;
    if (Local.BytesPerSector < 512 || Local.BytesPerSector > 4096 ||
        !IsPowerOfTwo(Local.BytesPerSector))
        return STATUS_DISK_CORRUPT_ERROR;

    if (!DecodeSectorsPerCluster(BootSector->BPB.SectorsPerCluster, &Spc))
        return STATUS_DISK_CORRUPT_ERROR;

    Local.SectorsPerCluster = Spc;
    Local.ClusterBytes = Local.BytesPerSector * Spc;
    if (Local.ClusterBytes > 64UL * 1024 * 1024)
        return STATUS_DISK_CORRUPT_ERROR;

    // FAT-era fields that must be zero on NTFS: reserved sectors, FAT count,
    // root entries, small sector count, sectors per FAT, large sector count.
    for (i = 0; i < sizeof(BootSector->BPB.Unused0); i++)
    {
        if (BootSector->BPB.Unused0[i] != 0)
            return STATUS_DISK_CORRUPT_ERROR;
    }
    if (BootSector->BPB.Unused1 != 0 || BootSector->BPB.Unused2 != 0)
        return STATUS_DISK_CORRUPT_ERROR;

    Local.SectorCount = BootSector->EBPB.SectorCount;
    if (Local.SectorCount == 0 ||
        Local.SectorCount > VolumeBytes / Local.BytesPerSector)
        return STATUS_DISK_CORRUPT_ERROR;

    Local.ClusterCount = Local.SectorCount / Spc;
    if (Local.ClusterCount == 0)
        return STATUS_DISK_CORRUPT_ERROR;

    if (!DecodeRecordSize(BootSector->EBPB.ClustersPerMftRecord, Local.ClusterBytes,
                          &Local.MftRecordSize) ||
        !DecodeRecordSize(BootSector->EBPB.ClustersPerIndexRecord, Local.ClusterBytes,
                          &Local.IndexRecordSize))
        return STATUS_DISK_CORRUPT_ERROR;

    Local.MftLcn     = BootSector->EBPB.MftLocation;
    Local.MftMirrLcn = BootSector->EBPB.MftMirrLocation;
    if (Local.MftLcn >= Local.ClusterCount || Local.MftMirrLcn >= Local.ClusterCount ||
        Local.MftLcn == Local.MftMirrLcn)
        return STATUS_DISK_CORRUPT_ERROR;

    Local.SerialNumber = BootSector->EBPB.SerialNumber;

    if (Info)
        *Info = Local;
    return STATUS_SUCCESS;
}

static
NTSTATUS
RawSectorIo(IN HANDLE    Disk,
            IN ULONGLONG Offset,
            IN OUT PBYTE Buffer,
            IN ULONG     Length,
            IN BOOLEAN   Write)
{
    IO_STATUS_BLOCK Iosb;
    LARGE_INTEGER   Pos;
    NTSTATUS        Status;

    Pos.QuadPart = (LONGLONG)Offset;
    if (Write)
        Status = NtWriteFile(Disk, NULL, NULL, NULL, &Iosb, Buffer, Length, &Pos, NULL);
    else
        Status = NtReadFile(Disk, NULL, NULL, NULL, &Iosb, Buffer, Length, &Pos, NULL);

    if (NT_SUCCESS(Status) && !NT_SUCCESS(Iosb.Status))
        Status = Iosb.Status;
    else if (NT_SUCCESS(Status) && Iosb.Information != Length)
        Status = STATUS_DEVICE_DATA_ERROR;

    return Status;
}

//
// HiddenSectors changes legitimately when a partition moves, and only the
// primary copy is updated by the OS, so it is ignored when comparing copies.
//
static
BOOLEAN
BootSectorsEquivalent(IN const BOOT_SECTOR *A, IN const BOOT_SECTOR *B)
{
    BOOT_SECTOR CopyA = *A;
    BOOT_SECTOR CopyB = *B;

    CopyA.BPB.HiddenSectorsCount = 0;
    CopyB.BPB.HiddenSectorsCount = 0;

    return RtlCompareMemory(&CopyA, &CopyB, sizeof(BOOT_SECTOR)) == sizeof(BOOT_SECTOR);
}

NTSTATUS
NtfsLibCheckBootSectors(IN HANDLE            Disk,
                        IN ULONGLONG         VolumeBytes,
                        IN ULONG             BytesPerSector,
                        IN BOOLEAN           Repair,
                        OUT PNTFS_BOOT_CHECK Result)
{
    PBYTE        Primary = NULL, Backup = NULL;
    NTSTATUS     Status, PrimaryIo, BackupIo;
    ULONGLONG    BackupOffset;
    NTFS_BOOT_INFO PrimaryInfo, BackupInfo;
    const BOOT_SECTOR *P, *B;

    RtlZeroMemory(Result, sizeof(*Result));

    if (BytesPerSector < 512 || BytesPerSector > 4096 || !IsPowerOfTwo(BytesPerSector) ||
        VolumeBytes < 2ULL * BytesPerSector)
        return STATUS_INVALID_PARAMETER;

    Primary = RtlAllocateHeap(RtlGetProcessHeap(), 0, BytesPerSector);
    Backup  = RtlAllocateHeap(RtlGetProcessHeap(), 0, BytesPerSector);
    if (!Primary || !Backup)
    {
        FREE(Primary);
        FREE(Backup);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    P = (const BOOT_SECTOR *)Primary;
    B = (const BOOT_SECTOR *)Backup;

    PrimaryIo = RawSectorIo(Disk, 0, Primary, BytesPerSector, FALSE);
    if (NT_SUCCESS(PrimaryIo) &&
        NT_SUCCESS(NtfsLibCheckBootSector(P, VolumeBytes, &PrimaryInfo)) &&
        PrimaryInfo.BytesPerSector == BytesPerSector)
    {
        Result->PrimaryValid = TRUE;
        Result->Info = PrimaryInfo;
    }

    // The backup sits right after the addressable area, which is the last
    // sector of the volume for any volume we format.
    BackupOffset = (VolumeBytes / BytesPerSector - 1) * BytesPerSector;
    if (Result->PrimaryValid)
    {
        ULONGLONG Recorded = PrimaryInfo.SectorCount * BytesPerSector;
        if (Recorded + BytesPerSector <= VolumeBytes)
            BackupOffset = Recorded;
    }

    BackupIo = RawSectorIo(Disk, BackupOffset, Backup, BytesPerSector, FALSE);
    if (NT_SUCCESS(BackupIo) &&
        NT_SUCCESS(NtfsLibCheckBootSector(B, VolumeBytes, &BackupInfo)) &&
        BackupInfo.BytesPerSector == BytesPerSector)
    {
        Result->BackupValid = TRUE;
        if (!Result->PrimaryValid)
            Result->Info = BackupInfo;
    }

    if (Result->PrimaryValid && Result->BackupValid)
        Result->Mismatch = !BootSectorsEquivalent(P, B);

    Status = STATUS_SUCCESS;

    if (!Result->PrimaryValid && !Result->BackupValid)
    {
        Status = STATUS_DISK_CORRUPT_ERROR;
    }
    else if (Repair)
    {
        if (!Result->PrimaryValid)
        {
            // Restore the primary from the backup, keeping whatever bootstrap
            // bytes lie beyond the first 512-byte sector.
            if (!NT_SUCCESS(PrimaryIo))
                RtlZeroMemory(Primary, BytesPerSector);
            RtlCopyMemory(Primary, Backup, sizeof(BOOT_SECTOR));
            Status = RawSectorIo(Disk, 0, Primary, BytesPerSector, TRUE);
            Result->Repaired = NT_SUCCESS(Status);
        }
        else if (!Result->BackupValid || Result->Mismatch)
        {
            if (!NT_SUCCESS(BackupIo))
                RtlZeroMemory(Backup, BytesPerSector);
            RtlCopyMemory(Backup, Primary, sizeof(BOOT_SECTOR));
            Status = RawSectorIo(Disk, BackupOffset, Backup, BytesPerSector, TRUE);
            Result->Repaired = NT_SUCCESS(Status);
        }
    }
    else if (!Result->PrimaryValid || !Result->BackupValid || Result->Mismatch)
    {
        // Damage found, repair not requested.
        Status = STATUS_SUCCESS;
    }

    FREE(Primary);
    FREE(Backup);
    return Status;
}
