/*
 *  ReactOS kernel
 *  Copyright (C) 2002 ReactOS Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA.
 *
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * FILE:             drivers/filesystems/ntfs/fsctl.c
 * PURPOSE:          NTFS filesystem driver
 * PROGRAMMER:       Eric Kohl
 *                   Valentin Verkhovsky
 *                   Pierre Schweitzer
 */

/* INCLUDES *****************************************************************/

#include "ntfs.h"

#include <ntdddisk.h>

#define NDEBUG
#include <debug.h>

/* FUNCTIONS ****************************************************************/

/*
 * FUNCTION: Tests if the device contains a filesystem that can be mounted
 *           by this fsd.
 */
static
NTSTATUS
NtfsHasFileSystem(PDEVICE_OBJECT DeviceToMount)
{
    DISK_GEOMETRY DiskGeometry;
    ULONG ClusterSize, Size, k;
    PBOOT_SECTOR BootSector;
    NTSTATUS Status;

    DPRINT("NtfsHasFileSystem() called\n");

    Size = sizeof(DISK_GEOMETRY);
    Status = NtfsDeviceIoControl(DeviceToMount,
                                 IOCTL_DISK_GET_DRIVE_GEOMETRY,
                                 NULL,
                                 0,
                                 &DiskGeometry,
                                 &Size,
                                 TRUE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtfsDeviceIoControl() failed (Status %lx)\n", Status);
        return Status;
    }

    if (Size != sizeof(DiskGeometry))
    {
        return STATUS_DEVICE_DATA_ERROR;
    }

    /* Identify NTFS by its boot sector, not the legacy MBR partition type.
     * GPT and whole-device volumes need not expose PARTITION_IFS. */
    if (DiskGeometry.BytesPerSector < 512 || DiskGeometry.BytesPerSector > 4096 ||
        (DiskGeometry.BytesPerSector & (DiskGeometry.BytesPerSector - 1)))
        return STATUS_UNRECOGNIZED_VOLUME;
    DPRINT("BytesPerSector: %lu\n", DiskGeometry.BytesPerSector);
    BootSector = ExAllocatePoolWithTag(NonPagedPool,
                                       DiskGeometry.BytesPerSector,
                                       TAG_NTFS);
    if (BootSector == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = NtfsReadSectors(DeviceToMount,
                             0,
                             1,
                             DiskGeometry.BytesPerSector,
                             (PVOID)BootSector,
                             TRUE);
    if (!NT_SUCCESS(Status))
    {
        goto ByeBye;
    }

    /*
     * Check values of different fields. If those fields have not expected
     * values, we fail, to avoid mounting partitions that Windows won't mount.
     */

    /* OEMID: this field must be NTFS */
    if (BootSector->EndSector != 0xaa55 ||
        RtlCompareMemory(BootSector->OEMID, "NTFS    ", 8) != 8)
    {
        DPRINT1("Failed with NTFS-identifier: [%.8s]\n", BootSector->OEMID);
        Status = STATUS_UNRECOGNIZED_VOLUME;
        goto ByeBye;
    }

    /* Unused0: this field must be COMPLETELY null */
    for (k = 0; k < 7; k++)
    {
        if (BootSector->BPB.Unused0[k] != 0)
        {
            DPRINT1("Failed in field Unused0: [%.7s]\n", BootSector->BPB.Unused0);
            Status = STATUS_UNRECOGNIZED_VOLUME;
            goto ByeBye;
        }
    }

    /* Unused3: this field must be COMPLETELY null */
    for (k = 0; k < 4; k++)
    {
        if (BootSector->BPB.Unused3[k] != 0)
        {
            DPRINT1("Failed in field Unused3: [%.4s]\n", BootSector->BPB.Unused3);
            Status = STATUS_UNRECOGNIZED_VOLUME;
            goto ByeBye;
        }
    }

    if (BootSector->BPB.BytesPerSector != DiskGeometry.BytesPerSector)
    {
        Status = STATUS_UNRECOGNIZED_VOLUME;
        goto ByeBye;
    }
    /* Check cluster size */
    ClusterSize = BootSector->BPB.BytesPerSector * BootSector->BPB.SectorsPerCluster;
    if (ClusterSize != 512 && ClusterSize != 1024 &&
        ClusterSize != 2048 && ClusterSize != 4096 &&
        ClusterSize != 8192 && ClusterSize != 16384 &&
        ClusterSize != 32768 && ClusterSize != 65536)
    {
        DPRINT1("Cluster size failed: %hu, %hu, %hu\n",
                BootSector->BPB.BytesPerSector,
                BootSector->BPB.SectorsPerCluster,
                ClusterSize);
        Status = STATUS_UNRECOGNIZED_VOLUME;
        goto ByeBye;
    }

ByeBye:
    ExFreePool(BootSector);

    return Status;
}


static
ULONG
NtfsQueryMftZoneReservation(VOID)
{
    ULONG ZoneReservation = 1;
    RTL_QUERY_REGISTRY_TABLE QueryTable[2];

    RtlZeroMemory(QueryTable, sizeof(QueryTable));
    QueryTable[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    QueryTable[0].Name = L"NtfsMftZoneReservation";
    QueryTable[0].EntryContext = &ZoneReservation;

    RtlQueryRegistryValues(RTL_REGISTRY_CONTROL,
                           L"FileSystem",
                           QueryTable,
                           NULL,
                           NULL);

    return ZoneReservation;
}


static
NTSTATUS
NtfsGetVolumeData(PDEVICE_OBJECT DeviceObject,
                  PDEVICE_EXTENSION DeviceExt)
{
    DISK_GEOMETRY DiskGeometry;
    GET_LENGTH_INFORMATION LengthInfo;
    PARTITION_INFORMATION PartitionInfo;
    PFILE_RECORD_HEADER VolumeRecord;
    PVOLINFO_ATTRIBUTE VolumeInfo;
    PBOOT_SECTOR BootSector;
    ULONG Size;
    PNTFS_INFO NtfsInfo = &DeviceExt->NtfsInfo;
    NTSTATUS Status;
    PNTFS_ATTR_CONTEXT AttrCtxt;
    PNTFS_ATTR_RECORD Attribute;
    PNTFS_FCB VolumeFcb;
    PWSTR VolumeNameU;

    DPRINT("NtfsGetVolumeData() called\n");

    Size = sizeof(DISK_GEOMETRY);
    Status = NtfsDeviceIoControl(DeviceObject,
                                 IOCTL_DISK_GET_DRIVE_GEOMETRY,
                                 NULL,
                                 0,
                                 &DiskGeometry,
                                 &Size,
                                 TRUE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT("NtfsDeviceIoControl() failed (Status %lx)\n", Status);
        return Status;
    }

    if (Size != sizeof(DiskGeometry))
    {
        return STATUS_DEVICE_DATA_ERROR;
    }

    if (DiskGeometry.BytesPerSector < 512 || DiskGeometry.BytesPerSector > 4096 ||
        (DiskGeometry.BytesPerSector & (DiskGeometry.BytesPerSector - 1)))
        return STATUS_UNRECOGNIZED_VOLUME;
    /* The length IOCTL also works on GPT. Fall back to the legacy length
     * if the newer request is unavailable. */
    Size = sizeof(LengthInfo);
    Status = NtfsDeviceIoControl(DeviceObject, IOCTL_DISK_GET_LENGTH_INFO,
                                 NULL, 0, &LengthInfo, &Size, TRUE);
    if (!NT_SUCCESS(Status))
    {
        Size = sizeof(PartitionInfo);
        Status = NtfsDeviceIoControl(DeviceObject, IOCTL_DISK_GET_PARTITION_INFO,
                                     NULL, 0, &PartitionInfo, &Size, TRUE);
        if (!NT_SUCCESS(Status))
            return Status;
        if (Size < sizeof(PartitionInfo))
            return STATUS_DEVICE_DATA_ERROR;
        LengthInfo.Length = PartitionInfo.PartitionLength;
    }
    else if (Size < sizeof(LengthInfo))
        return STATUS_DEVICE_DATA_ERROR;
    if (LengthInfo.Length.QuadPart < DiskGeometry.BytesPerSector)
        return STATUS_UNRECOGNIZED_VOLUME;

    DPRINT("BytesPerSector: %lu\n", DiskGeometry.BytesPerSector);
    BootSector = ExAllocatePoolWithTag(NonPagedPool,
                                       DiskGeometry.BytesPerSector,
                                       TAG_NTFS);
    if (BootSector == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = NtfsReadSectors(DeviceObject,
                             0, /* Partition boot sector */
                             1,
                             DiskGeometry.BytesPerSector,
                             (PVOID)BootSector,
                             TRUE);
    if (!NT_SUCCESS(Status))
    {
        ExFreePool(BootSector);
        return Status;
    }

    if (BootSector->EndSector != 0xaa55 ||
        RtlCompareMemory(BootSector->OEMID, "NTFS    ", 8) != 8 ||
        !BootSector->EBPB.SectorCount ||
        BootSector->EBPB.SectorCount > (ULONGLONG)LengthInfo.Length.QuadPart / DiskGeometry.BytesPerSector ||
        BootSector->BPB.BytesPerSector != DiskGeometry.BytesPerSector ||
        !BootSector->BPB.SectorsPerCluster ||
        (BootSector->BPB.SectorsPerCluster & (BootSector->BPB.SectorsPerCluster - 1)) ||
        BootSector->BPB.SectorsPerCluster > 65536 / DiskGeometry.BytesPerSector ||
        !BootSector->EBPB.ClustersPerMftRecord || !BootSector->EBPB.ClustersPerIndexRecord ||
        BootSector->EBPB.ClustersPerMftRecord < -16 ||
        BootSector->EBPB.ClustersPerIndexRecord < -16)
    {
        ExFreePool(BootSector);
        return STATUS_UNRECOGNIZED_VOLUME;
    }
    /* Read data from the bootsector */
    NtfsInfo->BytesPerSector = BootSector->BPB.BytesPerSector;
    NtfsInfo->SectorsPerCluster = BootSector->BPB.SectorsPerCluster;
    NtfsInfo->BytesPerCluster = BootSector->BPB.BytesPerSector * BootSector->BPB.SectorsPerCluster;
    NtfsInfo->SectorCount = BootSector->EBPB.SectorCount;
    NtfsInfo->ClusterCount = DeviceExt->NtfsInfo.SectorCount / (ULONGLONG)DeviceExt->NtfsInfo.SectorsPerCluster;

    NtfsInfo->MftStart.QuadPart = BootSector->EBPB.MftLocation;
    NtfsInfo->MftMirrStart.QuadPart = BootSector->EBPB.MftMirrLocation;
    NtfsInfo->SerialNumber = BootSector->EBPB.SerialNumber;
    if (BootSector->EBPB.ClustersPerMftRecord > 0)
        NtfsInfo->BytesPerFileRecord = BootSector->EBPB.ClustersPerMftRecord * NtfsInfo->BytesPerCluster;
    else
        NtfsInfo->BytesPerFileRecord = 1 << (-BootSector->EBPB.ClustersPerMftRecord);
    if (BootSector->EBPB.ClustersPerIndexRecord > 0)
        NtfsInfo->BytesPerIndexRecord = BootSector->EBPB.ClustersPerIndexRecord * NtfsInfo->BytesPerCluster;
    else
        NtfsInfo->BytesPerIndexRecord = 1 << (-BootSector->EBPB.ClustersPerIndexRecord);

    DPRINT("Boot sector information:\n");
    DPRINT("  BytesPerSector:         %hu\n", BootSector->BPB.BytesPerSector);
    DPRINT("  SectorsPerCluster:      %hu\n", BootSector->BPB.SectorsPerCluster);
    DPRINT("  SectorCount:            %I64u\n", BootSector->EBPB.SectorCount);
    DPRINT("  MftStart:               %I64u\n", BootSector->EBPB.MftLocation);
    DPRINT("  MftMirrStart:           %I64u\n", BootSector->EBPB.MftMirrLocation);
    DPRINT("  ClustersPerMftRecord:   %lx\n", BootSector->EBPB.ClustersPerMftRecord);
    DPRINT("  ClustersPerIndexRecord: %lx\n", BootSector->EBPB.ClustersPerIndexRecord);
    DPRINT("  SerialNumber:           %I64x\n", BootSector->EBPB.SerialNumber);

    ExFreePool(BootSector);

    if (NtfsInfo->BytesPerFileRecord < NtfsInfo->BytesPerSector ||
        NtfsInfo->BytesPerFileRecord > 65536 ||
        (NtfsInfo->BytesPerFileRecord & (NtfsInfo->BytesPerFileRecord - 1)) ||
        NtfsInfo->BytesPerIndexRecord < NtfsInfo->BytesPerSector ||
        NtfsInfo->BytesPerIndexRecord > 65536 ||
        (NtfsInfo->BytesPerIndexRecord & (NtfsInfo->BytesPerIndexRecord - 1)) ||
        (ULONGLONG)NtfsInfo->MftStart.QuadPart >= NtfsInfo->ClusterCount ||
        (ULONGLONG)NtfsInfo->MftMirrStart.QuadPart >= NtfsInfo->ClusterCount ||
        NtfsInfo->BytesPerFileRecord / NtfsInfo->BytesPerSector >
            NtfsInfo->SectorCount - NtfsInfo->MftStart.QuadPart * NtfsInfo->SectorsPerCluster ||
        NtfsInfo->BytesPerFileRecord / NtfsInfo->BytesPerSector >
            NtfsInfo->SectorCount - NtfsInfo->MftMirrStart.QuadPart * NtfsInfo->SectorsPerCluster)
        return STATUS_UNRECOGNIZED_VOLUME;

    ExInitializeNPagedLookasideList(&DeviceExt->FileRecLookasideList,
                                    NULL, NULL, 0, NtfsInfo->BytesPerFileRecord, TAG_FILE_REC, 0);

    DeviceExt->MasterFileTable = ExAllocateFromNPagedLookasideList(&DeviceExt->FileRecLookasideList);
    if (DeviceExt->MasterFileTable == NULL)
    {
        ExDeleteNPagedLookasideList(&DeviceExt->FileRecLookasideList);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = NtfsReadSectors(DeviceObject,
                             (ULONGLONG)NtfsInfo->MftStart.QuadPart * NtfsInfo->SectorsPerCluster,
                             NtfsInfo->BytesPerFileRecord / NtfsInfo->BytesPerSector,
                             NtfsInfo->BytesPerSector,
                             (PVOID)DeviceExt->MasterFileTable,
                             TRUE);
    if (NT_SUCCESS(Status))
    {
        /* Record zero was read directly rather than through ReadFileRecord.
         * Restore and verify its update sequence before parsing attributes. */
        if (DeviceExt->MasterFileTable->Ntfs.Type != NRH_FILE_TYPE)
            Status = STATUS_FILE_CORRUPT_ERROR;
        else
            Status = FixupUpdateSequenceArray(DeviceExt, &DeviceExt->MasterFileTable->Ntfs);
    }
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed reading MFT.\n");
        ExFreeToNPagedLookasideList(&DeviceExt->FileRecLookasideList, DeviceExt->MasterFileTable);
        ExDeleteNPagedLookasideList(&DeviceExt->FileRecLookasideList);
        return Status;
    }

    /* A non-resident attribute list in $MFT is read through this */
    DeviceExt->StorageDevice = DeviceObject;

    Status = FindAttribute(DeviceExt,
                           DeviceExt->MasterFileTable,
                           AttributeData,
                           L"",
                           0,
                           &DeviceExt->MFTContext,
                           &DeviceExt->MftDataOffset);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Can't find data attribute for Master File Table.\n");
        ExFreeToNPagedLookasideList(&DeviceExt->FileRecLookasideList, DeviceExt->MasterFileTable);
        ExDeleteNPagedLookasideList(&DeviceExt->FileRecLookasideList);
        return Status;
    }

    VolumeRecord = ExAllocateFromNPagedLookasideList(&DeviceExt->FileRecLookasideList);
    if (VolumeRecord == NULL)
    {
        DPRINT1("Allocation failed for volume record\n");
        ExFreeToNPagedLookasideList(&DeviceExt->FileRecLookasideList, DeviceExt->MasterFileTable);
        ExDeleteNPagedLookasideList(&DeviceExt->FileRecLookasideList);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Read Volume File (MFT index 3) */
    Status = ReadFileRecord(DeviceExt,
                            NTFS_FILE_VOLUME,
                            VolumeRecord);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed reading volume file\n");
        ExFreeToNPagedLookasideList(&DeviceExt->FileRecLookasideList, VolumeRecord);
        ExFreeToNPagedLookasideList(&DeviceExt->FileRecLookasideList, DeviceExt->MasterFileTable);
        ExDeleteNPagedLookasideList(&DeviceExt->FileRecLookasideList);
        return Status;
    }

    /* Enumerate attributes */
    NtfsDumpFileAttributes(DeviceExt, DeviceExt->MasterFileTable);

    /* Enumerate attributes */
    NtfsDumpFileAttributes(DeviceExt, VolumeRecord);

    /* Get volume name */
    Status = FindAttribute(DeviceExt, VolumeRecord, AttributeVolumeName, L"", 0, &AttrCtxt, NULL);

    if (NT_SUCCESS(Status) && AttrCtxt->pRecord->Resident.ValueLength != 0)
    {
        Attribute = AttrCtxt->pRecord;
        DPRINT("Data length %lu\n", AttributeDataLength(Attribute));
        NtfsInfo->VolumeLabelLength =
           min (Attribute->Resident.ValueLength, MAXIMUM_VOLUME_LABEL_LENGTH);
        RtlCopyMemory(NtfsInfo->VolumeLabel,
                      (PVOID)((ULONG_PTR)Attribute + Attribute->Resident.ValueOffset),
                      NtfsInfo->VolumeLabelLength);
        VolumeNameU = NtfsInfo->VolumeLabel;
    }
    else
    {
        NtfsInfo->VolumeLabelLength = 0;
        VolumeNameU = L"\0";
    }

    if (NT_SUCCESS(Status))
    {
        ReleaseAttributeContext(AttrCtxt);
    }

    VolumeFcb = NtfsCreateFCB(VolumeNameU, NULL, DeviceExt);
    if (VolumeFcb == NULL)
    {
        DPRINT1("Failed allocating volume FCB\n");
        ExFreeToNPagedLookasideList(&DeviceExt->FileRecLookasideList, VolumeRecord);
        ExFreeToNPagedLookasideList(&DeviceExt->FileRecLookasideList, DeviceExt->MasterFileTable);
        ExDeleteNPagedLookasideList(&DeviceExt->FileRecLookasideList);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    VolumeFcb->Flags = FCB_IS_VOLUME;
    VolumeFcb->RFCB.FileSize.QuadPart = DeviceExt->NtfsInfo.SectorCount * DeviceExt->NtfsInfo.BytesPerSector;
    VolumeFcb->RFCB.ValidDataLength = VolumeFcb->RFCB.FileSize;
    VolumeFcb->RFCB.AllocationSize = VolumeFcb->RFCB.FileSize;
    VolumeFcb->MFTIndex = 0;
    DeviceExt->VolumeFcb = VolumeFcb;

    /* Get volume information */
    Status = FindAttribute(DeviceExt, VolumeRecord, AttributeVolumeInformation, L"", 0, &AttrCtxt, NULL);

    if (NT_SUCCESS(Status) && AttrCtxt->pRecord->Resident.ValueLength != 0)
    {
        Attribute = AttrCtxt->pRecord;
        DPRINT("Data length %lu\n", AttributeDataLength (Attribute));
        VolumeInfo = (PVOID)((ULONG_PTR)Attribute + Attribute->Resident.ValueOffset);

        NtfsInfo->MajorVersion = VolumeInfo->MajorVersion;
        NtfsInfo->MinorVersion = VolumeInfo->MinorVersion;
        NtfsInfo->Flags = VolumeInfo->Flags;

        /* The flag is set while the volume is mounted for writing and cleared on a
         * clean dismount, so seeing it here means the last session did not end cleanly
         * (or chkdsk still has work to do). This driver does not replay $LogFile, so
         * the metadata may be inconsistent until chkdsk has run. */
        if (VolumeInfo->Flags & NTFS_VOLUME_IS_DIRTY)
        {
            DPRINT1("WARNING: NTFS volume is marked dirty (unclean shutdown); run chkdsk /f\n");
        }
    }

    if (NT_SUCCESS(Status))
    {
        ReleaseAttributeContext(AttrCtxt);
    }

    ExFreeToNPagedLookasideList(&DeviceExt->FileRecLookasideList, VolumeRecord);

    NtfsInfo->MftZoneReservation = NtfsQueryMftZoneReservation();

    /* NTFS defines its own case folding through $UpCase; without it every
     * case-insensitive comparison on this volume would use the wrong table. */
    Status = NtfsLoadUpCaseTable(DeviceExt);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to load $UpCase (Status %lx)\n", Status);
        return Status;
    }

    return Status;
}


static
NTSTATUS
NtfsMountVolume(PDEVICE_OBJECT DeviceObject,
                PIRP Irp)
{
    PDEVICE_OBJECT NewDeviceObject = NULL;
    PDEVICE_OBJECT DeviceToMount;
    PIO_STACK_LOCATION Stack;
    PNTFS_FCB Fcb = NULL;
    PNTFS_CCB Ccb = NULL;
    PNTFS_VCB Vcb = NULL;
    NTSTATUS Status;
    BOOLEAN Lookaside = FALSE;

    DPRINT("NtfsMountVolume() called\n");

    if (DeviceObject != NtfsGlobalData->DeviceObject)
    {
        Status = STATUS_INVALID_DEVICE_REQUEST;
        goto ByeBye;
    }

    Stack = IoGetCurrentIrpStackLocation(Irp);
    DeviceToMount = Stack->Parameters.MountVolume.DeviceObject;

    Status = NtfsHasFileSystem(DeviceToMount);
    if (!NT_SUCCESS(Status))
    {
        goto ByeBye;
    }

    Status = IoCreateDevice(NtfsGlobalData->DriverObject,
                            sizeof(DEVICE_EXTENSION),
                            NULL,
                            FILE_DEVICE_DISK_FILE_SYSTEM,
                            0,
                            FALSE,
                            &NewDeviceObject);
    if (!NT_SUCCESS(Status))
        goto ByeBye;

    NewDeviceObject->Flags |= DO_DIRECT_IO;
    Vcb = (PVOID)NewDeviceObject->DeviceExtension;
    RtlZeroMemory(Vcb, sizeof(NTFS_VCB));

    Vcb->Identifier.Type = NTFS_TYPE_VCB;
    Vcb->Identifier.Size = sizeof(NTFS_TYPE_VCB);

    Status = NtfsGetVolumeData(DeviceToMount,
                               Vcb);
    if (!NT_SUCCESS(Status))
        goto ByeBye;

    Lookaside = TRUE;

    NewDeviceObject->Vpb = DeviceToMount->Vpb;

    Vcb->StorageDevice = DeviceToMount;
    Vcb->StorageDevice->Vpb->DeviceObject = NewDeviceObject;
    Vcb->StorageDevice->Vpb->RealDevice = Vcb->StorageDevice;
    Vcb->StorageDevice->Vpb->Flags |= VPB_MOUNTED;
    NewDeviceObject->StackSize = Vcb->StorageDevice->StackSize + 1;
    NewDeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;

    Vcb->StreamFileObject = IoCreateStreamFileObject(NULL,
                                                     Vcb->StorageDevice);

    InitializeListHead(&Vcb->FcbListHead);

    Fcb = NtfsCreateFCB(NULL, NULL, Vcb);
    if (Fcb == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto ByeBye;
    }

    Ccb = ExAllocatePoolWithTag(NonPagedPool,
                                sizeof(NTFS_CCB),
                                TAG_CCB);
    if (Ccb == NULL)
    {
        Status =  STATUS_INSUFFICIENT_RESOURCES;
        goto ByeBye;
    }

    RtlZeroMemory(Ccb, sizeof(NTFS_CCB));

    Ccb->Identifier.Type = NTFS_TYPE_CCB;
    Ccb->Identifier.Size = sizeof(NTFS_TYPE_CCB);

    Vcb->StreamFileObject->FsContext = Fcb;
    Vcb->StreamFileObject->FsContext2 = Ccb;
    Vcb->StreamFileObject->SectionObjectPointer = &Fcb->SectionObjectPointers;
    Vcb->StreamFileObject->PrivateCacheMap = NULL;
    Vcb->StreamFileObject->Vpb = Vcb->Vpb;
    Ccb->PtrFileObject = Vcb->StreamFileObject;
    Fcb->FileObject = Vcb->StreamFileObject;
    /* FCB operations resolve through the mounted VCB, not the lower disk device. */
    Fcb->Vcb = Vcb;

    Fcb->Flags = FCB_IS_VOLUME_STREAM;

    Fcb->RFCB.FileSize.QuadPart = Vcb->NtfsInfo.SectorCount * Vcb->NtfsInfo.BytesPerSector;
    Fcb->RFCB.ValidDataLength.QuadPart = Vcb->NtfsInfo.SectorCount * Vcb->NtfsInfo.BytesPerSector;
    Fcb->RFCB.AllocationSize.QuadPart = Vcb->NtfsInfo.SectorCount * Vcb->NtfsInfo.BytesPerSector; /* Correct? */

//    Fcb->Entry.ExtentLocationL = 0;
//    Fcb->Entry.DataLengthL = DeviceExt->CdInfo.VolumeSpaceSize * BLOCKSIZE;

    _SEH2_TRY
    {
        CcInitializeCacheMap(Vcb->StreamFileObject,
                             (PCC_FILE_SIZES)(&Fcb->RFCB.AllocationSize),
                             TRUE,
                             &(NtfsGlobalData->CacheMgrCallbacks),
                             Fcb);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        goto ByeBye;
    }
    _SEH2_END;

    Status = NtfsLoadVolumeBitmap(Vcb);
    if (!NT_SUCCESS(Status))
        goto ByeBye;

    ExInitializeResourceLite(&Vcb->DirResource);
    ExInitializeResourceLite(&Vcb->IndexResource);
    ExInitializeResourceLite(&Vcb->BitmapResource);

    KeInitializeSpinLock(&Vcb->FcbListLock);

    /* Get serial number */
    NewDeviceObject->Vpb->SerialNumber = Vcb->NtfsInfo.SerialNumber;

    /* Get volume label */
    NewDeviceObject->Vpb->VolumeLabelLength = Vcb->NtfsInfo.VolumeLabelLength;
    RtlCopyMemory(NewDeviceObject->Vpb->VolumeLabel,
                  Vcb->NtfsInfo.VolumeLabel,
                  Vcb->NtfsInfo.VolumeLabelLength);

    FsRtlNotifyVolumeEvent(Vcb->StreamFileObject, FSRTL_VOLUME_MOUNT);

    Status = STATUS_SUCCESS;

ByeBye:
    if (!NT_SUCCESS(Status))
    {
        /* Cleanup */
        if (Vcb && Vcb->StreamFileObject)
            ObDereferenceObject(Vcb->StreamFileObject);

        if (Fcb)
            NtfsDestroyFCB(Fcb);

        if (Ccb)
            ExFreePool(Ccb);

        if (Vcb != NULL)
            NtfsFreeVolumeBitmap(Vcb);

        if (Vcb != NULL && Vcb->UpCaseTable != NULL)
        {
            ExFreePoolWithTag(Vcb->UpCaseTable, TAG_NTFS);
            Vcb->UpCaseTable = NULL;
        }

        if (Lookaside)
            ExDeleteNPagedLookasideList(&Vcb->FileRecLookasideList);

        if (NewDeviceObject)
            IoDeleteDevice(NewDeviceObject);
    }

    DPRINT("NtfsMountVolume() done (Status: %lx)\n", Status);

    return Status;
}


static
NTSTATUS
NtfsVerifyVolume(PDEVICE_OBJECT DeviceObject,
                 PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);
    DPRINT1("NtfsVerifyVolume() called\n");
    return STATUS_WRONG_VOLUME;
}


/*
 * FUNCTION: FSCTL_IS_VOLUME_DIRTY - reports the dirty state recorded in $Volume
 * at mount time, so tools (autochk, chkdsk) can tell whether the volume needs
 * checking without reading the raw metadata themselves.
 */
static
NTSTATUS
NtfsIsVolumeDirty(PDEVICE_EXTENSION DeviceExt,
                  PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PULONG Result = (PULONG)Irp->AssociatedIrp.SystemBuffer;

    if (Result == NULL ||
        Stack->Parameters.FileSystemControl.OutputBufferLength < sizeof(ULONG))
    {
        return STATUS_INVALID_PARAMETER;
    }

    *Result = (DeviceExt->NtfsInfo.Flags & NTFS_VOLUME_IS_DIRTY) ? NTFS_VOLUME_IS_DIRTY : 0;
    Irp->IoStatus.Information = sizeof(ULONG);

    return STATUS_SUCCESS;
}


static
NTSTATUS
GetNfsVolumeData(PDEVICE_EXTENSION DeviceExt,
                 PIRP Irp)
{
    PIO_STACK_LOCATION Stack;
    PNTFS_VOLUME_DATA_BUFFER DataBuffer;
    PNTFS_ATTR_RECORD Attribute;
    FIND_ATTR_CONTXT Context;
    NTSTATUS Status;

    DataBuffer = (PNTFS_VOLUME_DATA_BUFFER)Irp->AssociatedIrp.SystemBuffer;
    Stack = IoGetCurrentIrpStackLocation(Irp);

    if (Stack->Parameters.FileSystemControl.OutputBufferLength < sizeof(NTFS_VOLUME_DATA_BUFFER) ||
        Irp->UserBuffer == NULL)
    {
        DPRINT1("Invalid output! %d %p\n", Stack->Parameters.FileSystemControl.OutputBufferLength, Irp->UserBuffer);
        return STATUS_INVALID_PARAMETER;
    }

    DataBuffer->VolumeSerialNumber.QuadPart = DeviceExt->NtfsInfo.SerialNumber;
    DataBuffer->NumberSectors.QuadPart = DeviceExt->NtfsInfo.SectorCount;
    DataBuffer->TotalClusters.QuadPart = DeviceExt->NtfsInfo.ClusterCount;
    DataBuffer->FreeClusters.QuadPart = NtfsGetFreeClusters(DeviceExt);
    DataBuffer->TotalReserved.QuadPart = 0LL; // FIXME
    DataBuffer->BytesPerSector = DeviceExt->NtfsInfo.BytesPerSector;
    DataBuffer->BytesPerCluster = DeviceExt->NtfsInfo.BytesPerCluster;
    DataBuffer->BytesPerFileRecordSegment = DeviceExt->NtfsInfo.BytesPerFileRecord;
    DataBuffer->ClustersPerFileRecordSegment = DeviceExt->NtfsInfo.BytesPerFileRecord / DeviceExt->NtfsInfo.BytesPerCluster;
    DataBuffer->MftStartLcn.QuadPart = DeviceExt->NtfsInfo.MftStart.QuadPart;
    DataBuffer->Mft2StartLcn.QuadPart = DeviceExt->NtfsInfo.MftMirrStart.QuadPart;
    DataBuffer->MftZoneStart.QuadPart = 0; // FIXME
    DataBuffer->MftZoneEnd.QuadPart = 0; // FIXME

    Status = FindFirstAttribute(&Context, DeviceExt, DeviceExt->MasterFileTable, FALSE, &Attribute);
    while (NT_SUCCESS(Status))
    {
        if (Attribute->Type == AttributeData)
        {
            ASSERT(Attribute->IsNonResident);
            DataBuffer->MftValidDataLength.QuadPart = Attribute->NonResident.DataSize;

            break;
        }

        Status = FindNextAttribute(&Context, &Attribute);
    }
    FindCloseAttribute(&Context);

    Irp->IoStatus.Information = sizeof(NTFS_VOLUME_DATA_BUFFER);

    if (Stack->Parameters.FileSystemControl.OutputBufferLength >= sizeof(NTFS_EXTENDED_VOLUME_DATA) + sizeof(NTFS_VOLUME_DATA_BUFFER))
    {
        PNTFS_EXTENDED_VOLUME_DATA ExtendedData = (PNTFS_EXTENDED_VOLUME_DATA)((ULONG_PTR)Irp->UserBuffer + sizeof(NTFS_VOLUME_DATA_BUFFER));

        ExtendedData->ByteCount = sizeof(NTFS_EXTENDED_VOLUME_DATA);
        ExtendedData->MajorVersion = DeviceExt->NtfsInfo.MajorVersion;
        ExtendedData->MinorVersion = DeviceExt->NtfsInfo.MinorVersion;
        Irp->IoStatus.Information += sizeof(NTFS_EXTENDED_VOLUME_DATA);
    }

    return STATUS_SUCCESS;
}


static
NTSTATUS
GetNtfsFileRecord(PDEVICE_EXTENSION DeviceExt,
                  PIRP Irp)
{
    NTSTATUS Status;
    PIO_STACK_LOCATION Stack;
    PNTFS_FILE_RECORD_INPUT_BUFFER InputBuffer;
    PFILE_RECORD_HEADER FileRecord;
    PNTFS_FILE_RECORD_OUTPUT_BUFFER OutputBuffer;
    ULONGLONG MFTRecord;
    ULONGLONG MftRecordCount;

    Stack = IoGetCurrentIrpStackLocation(Irp);

    if (Stack->Parameters.FileSystemControl.InputBufferLength < sizeof(NTFS_FILE_RECORD_INPUT_BUFFER) ||
        Irp->AssociatedIrp.SystemBuffer == NULL)
    {
        DPRINT1("Invalid input! %d %p\n", Stack->Parameters.FileSystemControl.InputBufferLength, Irp->AssociatedIrp.SystemBuffer);
        return STATUS_INVALID_PARAMETER;
    }

    if (Stack->Parameters.FileSystemControl.OutputBufferLength < (FIELD_OFFSET(NTFS_FILE_RECORD_OUTPUT_BUFFER, FileRecordBuffer) + DeviceExt->NtfsInfo.BytesPerFileRecord) ||
        Irp->AssociatedIrp.SystemBuffer == NULL)
    {
        DPRINT1("Invalid output! %d %p\n", Stack->Parameters.FileSystemControl.OutputBufferLength, Irp->AssociatedIrp.SystemBuffer);
        return STATUS_BUFFER_TOO_SMALL;
    }

    FileRecord = ExAllocateFromNPagedLookasideList(&DeviceExt->FileRecLookasideList);
    if (FileRecord == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    InputBuffer = (PNTFS_FILE_RECORD_INPUT_BUFFER)Irp->AssociatedIrp.SystemBuffer;

    /*
     * A file reference stores the MFT index in its low 48 bits and the
     * sequence number in its high 16 bits. Bound the backwards search by
     * the actual $MFT stream to prevent sequence bits, invalid indices, or
     * a deleted record at index zero from causing an unbounded lookup.
     */
    if (DeviceExt->NtfsInfo.BytesPerFileRecord == 0 ||
        DeviceExt->MFTContext == NULL ||
        DeviceExt->MFTContext->pRecord == NULL)
    {
        Status = STATUS_FILE_CORRUPT_ERROR;
        goto CleanupFileRecord;
    }

    MftRecordCount = AttributeDataLength(DeviceExt->MFTContext->pRecord) /
                     DeviceExt->NtfsInfo.BytesPerFileRecord;
    if (MftRecordCount == 0)
    {
        Status = STATUS_FILE_CORRUPT_ERROR;
        goto CleanupFileRecord;
    }

    MFTRecord = InputBuffer->FileReferenceNumber.QuadPart & NTFS_MFT_MASK;
    if (MFTRecord >= MftRecordCount)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto CleanupFileRecord;
    }

    DPRINT1("Requesting: %I64x\\n", MFTRecord);

    for (;;)
    {
        Status = ReadFileRecord(DeviceExt, MFTRecord, FileRecord);
        if (!NT_SUCCESS(Status))
        {
            /* I/O and metadata failures must not be mistaken for free slots. */
            goto CleanupFileRecord;
        }

        if (FileRecord->Flags & FRH_IN_USE)
            break;

        if (MFTRecord == 0)
        {
            Status = STATUS_FILE_INVALID;
            goto CleanupFileRecord;
        }

        --MFTRecord;
    }

    DPRINT1("Returning: %I64x\\n", MFTRecord);
    OutputBuffer = (PNTFS_FILE_RECORD_OUTPUT_BUFFER)Irp->AssociatedIrp.SystemBuffer;
    OutputBuffer->FileReferenceNumber.QuadPart = MFTRecord;
    OutputBuffer->FileRecordLength = DeviceExt->NtfsInfo.BytesPerFileRecord;
    RtlCopyMemory(OutputBuffer->FileRecordBuffer, FileRecord, DeviceExt->NtfsInfo.BytesPerFileRecord);

    ExFreeToNPagedLookasideList(&DeviceExt->FileRecLookasideList, FileRecord);

    Irp->IoStatus.Information = FIELD_OFFSET(NTFS_FILE_RECORD_OUTPUT_BUFFER, FileRecordBuffer) + DeviceExt->NtfsInfo.BytesPerFileRecord;

    return STATUS_SUCCESS;

CleanupFileRecord:
    ExFreeToNPagedLookasideList(&DeviceExt->FileRecLookasideList, FileRecord);
    return Status;
}


NTSTATUS
NtfsCalculateVolumeBitmapRange(
    _In_ LONGLONG RequestedStart,
    _In_ ULONGLONG ClusterCount,
    _In_ ULONG OutputLength,
    _Out_ PULONGLONG AlignedStart,
    _Out_ PULONG ByteCount,
    _Out_ PULONGLONG BitCount,
    _Out_ PBOOLEAN Overflow)
{
    ULONGLONG Start;
    ULONGLONG Remaining;
    ULONGLONG RequiredBytes;
    ULONGLONG Capacity;
    ULONG Bytes;

    if (AlignedStart == NULL || ByteCount == NULL ||
        BitCount == NULL || Overflow == NULL)
        return STATUS_INVALID_PARAMETER;

    if (RequestedStart < 0 ||
        (ULONGLONG)RequestedStart > ClusterCount ||
        OutputLength < FIELD_OFFSET(VOLUME_BITMAP_BUFFER, Buffer))
        return STATUS_INVALID_PARAMETER;

    Start = (ULONGLONG)RequestedStart & ~7ULL;
    Remaining = ClusterCount - Start;
    RequiredBytes = (Remaining / 8) + ((Remaining % 8) != 0);
    Capacity = OutputLength - FIELD_OFFSET(VOLUME_BITMAP_BUFFER, Buffer);
    Bytes = (RequiredBytes > Capacity) ? (ULONG)Capacity : (ULONG)RequiredBytes;

    *AlignedStart = Start;
    *ByteCount = Bytes;
    *BitCount = (Remaining < (ULONGLONG)Bytes * 8) ?
                Remaining : (ULONGLONG)Bytes * 8;
    *Overflow = (RequiredBytes > Capacity);
    return STATUS_SUCCESS;
}


NTSTATUS
NtfsCalculateBitmapStorageRange(
    _In_ ULONGLONG StartingLcn,
    _In_ ULONG ByteCount,
    _In_ ULONG BitmapSize,
    _Out_ PULONG ByteOffset)
{
    ULONGLONG Offset;

    if (ByteOffset == NULL || (StartingLcn & 7) != 0)
        return STATUS_INVALID_PARAMETER;

    Offset = StartingLcn / 8;
    if (Offset > BitmapSize ||
        (ULONGLONG)ByteCount > (ULONGLONG)BitmapSize - Offset ||
        Offset > MAXULONG)
        return STATUS_FILE_CORRUPT_ERROR;

    *ByteOffset = (ULONG)Offset;
    return STATUS_SUCCESS;
}


static
NTSTATUS
GetVolumeBitmap(PDEVICE_EXTENSION DeviceExt,
                PIRP Irp)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PIO_STACK_LOCATION Stack;
    PVOLUME_BITMAP_BUFFER BitmapBuffer;
    LONGLONG StartingLcn;
    ULONGLONG AlignedStart;
    ULONGLONG BitCount;
    ULONG ByteCount;
    ULONG BitmapByteOffset;
    BOOLEAN Overflow = FALSE;

    DPRINT("GetVolumeBitmap(%p, %p)\n", DeviceExt, Irp);

    Stack = IoGetCurrentIrpStackLocation(Irp);

    if (Stack->Parameters.FileSystemControl.InputBufferLength < sizeof(STARTING_LCN_INPUT_BUFFER))
    {
        DPRINT1("Invalid input! %d\n", Stack->Parameters.FileSystemControl.InputBufferLength);
        return STATUS_INVALID_PARAMETER;
    }

    if (Stack->Parameters.FileSystemControl.OutputBufferLength < sizeof(VOLUME_BITMAP_BUFFER))
    {
        DPRINT1("Invalid output! %d\n", Stack->Parameters.FileSystemControl.OutputBufferLength);
        return STATUS_BUFFER_TOO_SMALL;
    }

    BitmapBuffer = NtfsGetUserBuffer(Irp, FALSE);
    if (Irp->RequestorMode == UserMode)
    {
        _SEH2_TRY
        {
            ProbeForRead(Stack->Parameters.FileSystemControl.Type3InputBuffer,
                         sizeof(STARTING_LCN_INPUT_BUFFER),
                         sizeof(ULONG));
            ProbeForWrite(BitmapBuffer, Stack->Parameters.FileSystemControl.OutputBufferLength,
                          sizeof(CHAR));
            StartingLcn =
                ((PSTARTING_LCN_INPUT_BUFFER)Stack->Parameters.FileSystemControl.Type3InputBuffer)->StartingLcn.QuadPart;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }
    else
    {
        if (Stack->Parameters.FileSystemControl.Type3InputBuffer == NULL ||
            BitmapBuffer == NULL)
        {
            Status = STATUS_INVALID_PARAMETER;
        }
        else
        {
            StartingLcn =
                ((PSTARTING_LCN_INPUT_BUFFER)Stack->Parameters.FileSystemControl.Type3InputBuffer)->StartingLcn.QuadPart;
        }
    }

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Invalid buffer! %p %p\n", Stack->Parameters.FileSystemControl.Type3InputBuffer, BitmapBuffer);
        return Status;
    }

    Status = NtfsCalculateVolumeBitmapRange(
        StartingLcn,
        DeviceExt->NtfsInfo.ClusterCount,
        Stack->Parameters.FileSystemControl.OutputBufferLength,
        &AlignedStart,
        &ByteCount,
        &BitCount,
        &Overflow);
    if (!NT_SUCCESS(Status))
        return Status;

    BitmapBuffer->StartingLcn.QuadPart = (LONGLONG)AlignedStart;
    BitmapBuffer->BitmapSize.QuadPart = BitCount;

    Irp->IoStatus.Information = FIELD_OFFSET(VOLUME_BITMAP_BUFFER, Buffer);

    KeEnterCriticalRegion();
    ExAcquireResourceSharedLite(&DeviceExt->BitmapResource, TRUE);
    _SEH2_TRY
    {
        /* The request must fit both the caller's buffer and the actual
         * cached $Bitmap extent before any byte is copied to user memory. */
        if (DeviceExt->BitmapBuffer == NULL)
        {
            Status = STATUS_FILE_CORRUPT_ERROR;
        }
        else
        {
            Status = NtfsCalculateBitmapStorageRange(
                AlignedStart,
                ByteCount,
                DeviceExt->BitmapSize,
                &BitmapByteOffset);
            if (NT_SUCCESS(Status))
            {
                RtlCopyMemory(BitmapBuffer->Buffer,
                              (PUCHAR)DeviceExt->BitmapBuffer + BitmapByteOffset,
                              ByteCount);
                Irp->IoStatus.Information += ByteCount;
                Status = (Overflow ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS);
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    ExReleaseResourceLite(&DeviceExt->BitmapResource);
    KeLeaveCriticalRegion();

    return Status;
}


static
NTSTATUS
LockOrUnlockVolume(PDEVICE_EXTENSION DeviceExt,
                   PIRP Irp,
                   BOOLEAN Lock)
{
    PFILE_OBJECT FileObject;
    PNTFS_FCB Fcb;
    PIO_STACK_LOCATION Stack;

    DPRINT("LockOrUnlockVolume(%p, %p, %d)\n", DeviceExt, Irp, Lock);

    Stack = IoGetCurrentIrpStackLocation(Irp);
    FileObject = Stack->FileObject;
    Fcb = FileObject->FsContext;

    /* Only allow locking with the volume open */
    if (!(Fcb->Flags & FCB_IS_VOLUME))
    {
        return STATUS_ACCESS_DENIED;
    }

    /* Bail out if it's already in the demanded state */
    if (((DeviceExt->Flags & VCB_VOLUME_LOCKED) && Lock) ||
        (!(DeviceExt->Flags & VCB_VOLUME_LOCKED) && !Lock))
    {
        return STATUS_ACCESS_DENIED;
    }

    /* Deny locking if we're not alone */
    if (Lock && DeviceExt->OpenHandleCount != 1)
    {
        return STATUS_ACCESS_DENIED;
    }

    /* Finally, proceed */
    if (Lock)
    {
        DeviceExt->Flags |= VCB_VOLUME_LOCKED;
    }
    else
    {
        DeviceExt->Flags &= ~VCB_VOLUME_LOCKED;
    }

    return STATUS_SUCCESS;
}


/**
* @name NtfsDismountVolume
* @implemented
*
* Takes the volume offline so the caller can reformat or eject the media.
*
* @param DeviceExt
* Volume control block of the volume to dismount
*
* @param Irp
* The FSCTL_DISMOUNT_VOLUME request
*
* @return
* STATUS_SUCCESS once the volume is offline, STATUS_INVALID_PARAMETER if the
* request did not come through a handle on the volume itself, or
* STATUS_VOLUME_DISMOUNTED if it already was.
*
* @remarks The VCB is not torn down here: the caller keeps its handle open and
* goes on writing over the volume through it, so the device object has to stay
* alive. What changes is that the volume is no longer mounted,
* VPB_DIRECT_WRITES_ALLOWED lets raw writes through, and anything needing
* on-disk metadata is refused.
*
*/
static
NTSTATUS
NtfsDismountVolume(PDEVICE_EXTENSION DeviceExt,
                   PIRP Irp)
{
    PIO_STACK_LOCATION Stack;
    PFILE_OBJECT FileObject;
    PNTFS_FCB Fcb;
    KIRQL SavedIrql;

    Stack = IoGetCurrentIrpStackLocation(Irp);
    FileObject = Stack->FileObject;
    Fcb = FileObject->FsContext;

    /* Only a handle on the volume itself may dismount it */
    if (!(Fcb->Flags & FCB_IS_VOLUME))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (DeviceExt->Flags & VCB_VOLUME_DISMOUNTED)
    {
        return STATUS_VOLUME_DISMOUNTED;
    }

    DPRINT1("Dismounting volume\n");

    FsRtlNotifyVolumeEvent(FileObject, FSRTL_VOLUME_DISMOUNT);

    ExAcquireResourceExclusiveLite(&DeviceExt->DirResource, TRUE);

    DeviceExt->Flags |= VCB_VOLUME_DISMOUNTED;

    /* Drop the mounted state and allow raw writes, so the I/O manager stops
     * handing us opens of a partition that's being overwritten */
    IoAcquireVpbSpinLock(&SavedIrql);
    if (DeviceExt->StorageDevice->Vpb != NULL)
    {
        DeviceExt->StorageDevice->Vpb->Flags |= VPB_DIRECT_WRITES_ALLOWED;
        DeviceExt->StorageDevice->Vpb->Flags &= ~VPB_MOUNTED;
    }
    IoReleaseVpbSpinLock(SavedIrql);

    ExReleaseResourceLite(&DeviceExt->DirResource);

    return STATUS_SUCCESS;
}


/*
 * Return the physical cluster runs for a file's unnamed or named $DATA
 * attribute.  The MCB is built by PrepareAttributeContext from validated
 * mapping pairs.  A single attribute extent is accepted only when it covers
 * the complete logical stream; incomplete attribute-list chains are rejected
 * rather than returning a deceptively valid prefix to the hibernation writer.
 */
static
NTSTATUS
NtfsCopyFsctlOutput(PIRP Irp, PVOID Destination, const VOID *Source, ULONG Length)
{
    if (Irp->RequestorMode == UserMode)
    {
        _SEH2_TRY
        {
            RtlCopyMemory(Destination, Source, Length);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            return _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }
    else
    {
        RtlCopyMemory(Destination, Source, Length);
    }
    return STATUS_SUCCESS;
}

static
NTSTATUS
NtfsGetRetrievalPointers(PDEVICE_EXTENSION DeviceExt,
                         PIRP Irp)
{
    PIO_STACK_LOCATION Stack;
    PFILE_OBJECT FileObject;
    PNTFS_FCB Fcb;
    PSTARTING_VCN_INPUT_BUFFER Input;
    PRETRIEVAL_POINTERS_BUFFER Output;
    PFILE_RECORD_HEADER FileRecord = NULL;
    PNTFS_ATTR_CONTEXT DataContext = NULL;
    ULONGLONG RequestedVcn, TotalClusters, DataSize, ExpectedVcn = 0;
    LARGE_INTEGER StartingVcn;
    LONGLONG RunVcn, RunLcn, RunLength;
    ULONG OutputLength, Capacity, RunIndex;
    NTSTATUS Status = STATUS_SUCCESS;
    BOOLEAN FoundRequested = FALSE;
    RETRIEVAL_POINTERS_BUFFER Header;
    struct { LARGE_INTEGER NextVcn; LARGE_INTEGER Lcn; } Extent;

    Stack = IoGetCurrentIrpStackLocation(Irp);
    FileObject = Stack->FileObject;
    if (FileObject == NULL || FileObject->FsContext == NULL)
        return STATUS_INVALID_PARAMETER;

    Fcb = (PNTFS_FCB)FileObject->FsContext;
    Input = (PSTARTING_VCN_INPUT_BUFFER)Stack->Parameters.FileSystemControl.Type3InputBuffer;
    Output = (PRETRIEVAL_POINTERS_BUFFER)NtfsGetUserBuffer(Irp, FALSE);
    OutputLength = Stack->Parameters.FileSystemControl.OutputBufferLength;

    if (Stack->Parameters.FileSystemControl.InputBufferLength <
            sizeof(STARTING_VCN_INPUT_BUFFER) ||
        Input == NULL || Output == NULL)
        return STATUS_INVALID_PARAMETER;

    if (OutputLength < FIELD_OFFSET(RETRIEVAL_POINTERS_BUFFER, Extents))
        return STATUS_BUFFER_TOO_SMALL;

    if (Irp->RequestorMode == UserMode)
    {
        _SEH2_TRY
        {
            ProbeForRead(Input, sizeof(*Input), sizeof(ULONG));
            ProbeForWrite(Output, OutputLength, sizeof(ULONG));
            StartingVcn = Input->StartingVcn;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            return _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }
    else
    {
        StartingVcn = Input->StartingVcn;
    }

    if (StartingVcn.QuadPart < 0)
        return STATUS_INVALID_PARAMETER;
    RequestedVcn = (ULONGLONG)StartingVcn.QuadPart;

    FileRecord = ExAllocateFromNPagedLookasideList(&DeviceExt->FileRecLookasideList);
    if (FileRecord == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    KeEnterCriticalRegion();
    ExAcquireResourceSharedLite(&Fcb->MainResource, TRUE);

    Status = ReadFileRecord(DeviceExt, Fcb->MFTIndex, FileRecord);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    Status = FindAttribute(DeviceExt, FileRecord, AttributeData,
                           Fcb->Stream, (ULONG)wcslen(Fcb->Stream),
                           &DataContext, NULL);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    if (DataContext->pRecord == NULL || !DataContext->pRecord->IsNonResident)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (DeviceExt->NtfsInfo.BytesPerCluster == 0)
    {
        Status = STATUS_FILE_CORRUPT_ERROR;
        goto Cleanup;
    }

    DataSize = DataContext->pRecord->NonResident.DataSize;
    TotalClusters = DataSize / DeviceExt->NtfsInfo.BytesPerCluster;
    if ((DataSize % DeviceExt->NtfsInfo.BytesPerCluster) != 0)
        ++TotalClusters;

    if (RequestedVcn >= TotalClusters)
    {
        Status = STATUS_END_OF_FILE;
        goto Cleanup;
    }

    /*
     * Do not expose an incomplete physical map.  Attribute-list extension
     * records are resolved by FindAttribute for the selected attribute, but
     * this context currently represents one mapping-pairs extent.  Until all
     * continuation extents are assembled, fail closed if this extent does
     * not span the stream's logical VCN range.
     */
    if (DataContext->pRecord->NonResident.HighestVCN == (ULONGLONG)-1 ||
        (ULONGLONG)DataContext->pRecord->NonResident.HighestVCN + 1 < TotalClusters)
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Cleanup;
    }

    Capacity = (OutputLength -
                FIELD_OFFSET(RETRIEVAL_POINTERS_BUFFER, Extents)) /
               sizeof(Output->Extents[0]);
    if (Capacity == 0)
    {
        Status = STATUS_BUFFER_TOO_SMALL;
        goto Cleanup;
    }
    if (TotalClusters > MAXLONGLONG)
    {
        Status = STATUS_FILE_CORRUPT_ERROR;
        goto Cleanup;
    }
    RtlZeroMemory(&Header, sizeof(Header));
    Header.StartingVcn.QuadPart = (LONGLONG)RequestedVcn;
    Header.ExtentCount = 0;
    Status = NtfsCopyFsctlOutput(Irp, Output, &Header,
                                 FIELD_OFFSET(RETRIEVAL_POINTERS_BUFFER, Extents));
    if (!NT_SUCCESS(Status)) goto Cleanup;

    for (RunIndex = 0;
         FsRtlGetNextLargeMcbEntry(&DataContext->DataRunsMCB, RunIndex,
                                   &RunVcn, &RunLcn, &RunLength);
         ++RunIndex)
    {
        ULONGLONG StartVcn, EndVcn, StartLcn;
        if (RunVcn < 0 || RunLength <= 0 ||
            (ULONGLONG)RunVcn > (ULONGLONG)MAXLONGLONG -
                                (ULONGLONG)RunLength)
        {
            Status = STATUS_FILE_CORRUPT_ERROR;
            goto Cleanup;
        }

        StartVcn = (ULONGLONG)RunVcn;
        EndVcn = StartVcn + (ULONGLONG)RunLength;
        if (StartVcn != ExpectedVcn)
        {
            Status = STATUS_FILE_CORRUPT_ERROR;
            goto Cleanup;
        }
        ExpectedVcn = EndVcn;
        if (StartVcn >= TotalClusters || EndVcn <= RequestedVcn)
            continue;
        if (EndVcn > TotalClusters)
            EndVcn = TotalClusters;

        if (!FoundRequested)
        {
            if (StartVcn > RequestedVcn)
            {
                Status = STATUS_FILE_CORRUPT_ERROR;
                goto Cleanup;
            }
            FoundRequested = TRUE;
        }

        if (Header.ExtentCount == Capacity)
        {
            Status = (Header.ExtentCount == 0) ? STATUS_BUFFER_TOO_SMALL : STATUS_BUFFER_OVERFLOW;
            Irp->IoStatus.Information = FIELD_OFFSET(RETRIEVAL_POINTERS_BUFFER, Extents) +
                                        Header.ExtentCount * sizeof(Extent);
            goto Cleanup;
        }

        if (StartVcn < RequestedVcn)
            StartVcn = RequestedVcn;

        if (RunLcn == -1)
        {
            StartLcn = (ULONGLONG)-1;
        }
        else
        {
            if (RunLcn < 0 ||
                (ULONGLONG)RunLcn > (ULONGLONG)MAXLONGLONG -
                                    (StartVcn - (ULONGLONG)RunVcn))
            {
                Status = STATUS_FILE_CORRUPT_ERROR;
                goto Cleanup;
            }
            StartLcn = (ULONGLONG)RunLcn +
                       (StartVcn - (ULONGLONG)RunVcn);
        }

        Extent.NextVcn.QuadPart = (LONGLONG)EndVcn;
        Extent.Lcn.QuadPart = (RunLcn == -1) ? -1 : (LONGLONG)StartLcn;
        Status = NtfsCopyFsctlOutput(Irp,
            (PUCHAR)Output + FIELD_OFFSET(RETRIEVAL_POINTERS_BUFFER, Extents) +
                Header.ExtentCount * sizeof(Extent), &Extent, sizeof(Extent));
        if (!NT_SUCCESS(Status)) goto Cleanup;
        ++Header.ExtentCount;
        Status = NtfsCopyFsctlOutput(Irp,
            (PUCHAR)Output + FIELD_OFFSET(RETRIEVAL_POINTERS_BUFFER, ExtentCount),
            &Header.ExtentCount, sizeof(Header.ExtentCount));
        if (!NT_SUCCESS(Status)) goto Cleanup;
    }

    if (!FoundRequested || Header.ExtentCount == 0 ||
        ExpectedVcn < TotalClusters)
    {
        Status = STATUS_FILE_CORRUPT_ERROR;
        goto Cleanup;
    }

    Irp->IoStatus.Information =
        FIELD_OFFSET(RETRIEVAL_POINTERS_BUFFER, Extents) +
        Header.ExtentCount * sizeof(Extent);

Cleanup:
    if (DataContext != NULL)
        ReleaseAttributeContext(DataContext);
    ExReleaseResourceLite(&Fcb->MainResource);
    KeLeaveCriticalRegion();
    ExFreeToNPagedLookasideList(&DeviceExt->FileRecLookasideList, FileRecord);
    return Status;
}

/* Query the selected $DATA attribute, not the file-wide DOS flags. */
static NTSTATUS
NtfsQueryStreamCompression(PDEVICE_EXTENSION DeviceExt, PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PNTFS_FCB Fcb;
    PFILE_RECORD_HEADER Record;
    PNTFS_ATTR_CONTEXT Context = NULL;
    USHORT Format = 0;
    NTSTATUS Status;
    if (!Stack->FileObject || !Stack->FileObject->FsContext)
        return STATUS_INVALID_PARAMETER;
    if (Stack->Parameters.FileSystemControl.OutputBufferLength < sizeof(Format) ||
        !Irp->AssociatedIrp.SystemBuffer)
        return STATUS_BUFFER_TOO_SMALL;
    Fcb = Stack->FileObject->FsContext;
    Record = ExAllocateFromNPagedLookasideList(&DeviceExt->FileRecLookasideList);
    if (!Record) return STATUS_INSUFFICIENT_RESOURCES;
    KeEnterCriticalRegion();
    ExAcquireResourceSharedLite(&Fcb->MainResource, TRUE);
    Status = ReadFileRecord(DeviceExt, Fcb->MFTIndex, Record);
    if (NT_SUCCESS(Status))
        Status = FindAttribute(DeviceExt, Record, AttributeData,
                               Fcb->Stream, (ULONG)wcslen(Fcb->Stream), &Context, NULL);
    if (NT_SUCCESS(Status))
    {
        USHORT Method = Context->pRecord->Flags & NTFS_ATTR_COMPRESSION_MASK;
        if (Method == 1) Format = COMPRESSION_FORMAT_LZNT1;
        else if (Method != 0) Status = STATUS_NOT_SUPPORTED;
    }
    if (NT_SUCCESS(Status))
    {
        RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer, &Format, sizeof(Format));
        Irp->IoStatus.Information = sizeof(Format);
    }
    if (Context) ReleaseAttributeContext(Context);
    ExReleaseResourceLite(&Fcb->MainResource);
    KeLeaveCriticalRegion();
    ExFreeToNPagedLookasideList(&DeviceExt->FileRecLookasideList, Record);
    return Status;
}

/* Return logical allocated ranges, clipped to the request and EOF.
 * Never expose physical cluster addresses through this interface. */
static NTSTATUS
NtfsQueryAllocatedRanges(PDEVICE_EXTENSION DeviceExt, PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PNTFS_FCB Fcb;
    PFILE_RECORD_HEADER Record;
    PNTFS_ATTR_CONTEXT Context = NULL;
    FILE_ALLOCATED_RANGE_BUFFER Query, Range;
    PVOID Input = Stack->Parameters.FileSystemControl.Type3InputBuffer;
    PUCHAR Output = NtfsGetUserBuffer(Irp, FALSE);
    ULONG Capacity, Count = 0, Index, Cluster = DeviceExt->NtfsInfo.BytesPerCluster;
    LONGLONG Start, End, Size, Vcn, Lcn, Run, Expected = 0, A, B;
    NTSTATUS Status;
    if (!Stack->FileObject || !Stack->FileObject->FsContext || !Input || !Output ||
        Stack->Parameters.FileSystemControl.InputBufferLength < sizeof(Query) || !Cluster)
        return STATUS_INVALID_PARAMETER;
    Capacity = Stack->Parameters.FileSystemControl.OutputBufferLength / sizeof(Range);
    if (!Capacity) return STATUS_BUFFER_TOO_SMALL;
    if (Irp->RequestorMode == UserMode)
    {
        _SEH2_TRY
        {
            ProbeForRead(Input, sizeof(Query), sizeof(ULONG));
            ProbeForWrite(Output, Stack->Parameters.FileSystemControl.OutputBufferLength, sizeof(ULONG));
            RtlCopyMemory(&Query, Input, sizeof(Query));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { return _SEH2_GetExceptionCode(); }
        _SEH2_END;
    }
    else RtlCopyMemory(&Query, Input, sizeof(Query));
    Start = Query.FileOffset.QuadPart;
    if (Start < 0 || Query.Length.QuadPart < 0 || Query.Length.QuadPart > MAXLONGLONG - Start)
        return STATUS_INVALID_PARAMETER;
    End = Start + Query.Length.QuadPart;
    Fcb = Stack->FileObject->FsContext;
    Record = ExAllocateFromNPagedLookasideList(&DeviceExt->FileRecLookasideList);
    if (!Record) return STATUS_INSUFFICIENT_RESOURCES;
    KeEnterCriticalRegion();
    ExAcquireResourceSharedLite(&Fcb->MainResource, TRUE);
    Status = ReadFileRecord(DeviceExt, Fcb->MFTIndex, Record);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = FindAttribute(DeviceExt, Record, AttributeData, Fcb->Stream,
                           (ULONG)wcslen(Fcb->Stream), &Context, NULL);
    if (!NT_SUCCESS(Status)) goto Done;
    if (!Context->pRecord) { Status = STATUS_FILE_CORRUPT_ERROR; goto Done; }
    if (Context->pRecord->IsNonResident)
    {
        if (Context->pRecord->NonResident.DataSize > MAXLONGLONG)
        { Status = STATUS_FILE_CORRUPT_ERROR; goto Done; }
        Size = (LONGLONG)Context->pRecord->NonResident.DataSize;
    }
    else Size = Context->pRecord->Resident.ValueLength;
    if (End > Size) End = Size;
    if (Start >= End) goto Done;
    if (!Context->pRecord->IsNonResident || !(Context->pRecord->Flags & NTFS_ATTR_SPARSE))
    {
        Range.FileOffset.QuadPart = Start;
        Range.Length.QuadPart = End - Start;
        Status = NtfsCopyFsctlOutput(Irp, Output, &Range, sizeof(Range));
        if (NT_SUCCESS(Status)) Count = 1;
        goto Done;
    }
    if (Context->pRecord->NonResident.HighestVCN == (ULONGLONG)-1 ||
        Context->pRecord->NonResident.HighestVCN + 1 < (ULONGLONG)(Size / Cluster + !!(Size % Cluster)))
    { Status = STATUS_NOT_SUPPORTED; goto Done; }
    for (Index = 0; FsRtlGetNextLargeMcbEntry(&Context->DataRunsMCB, Index, &Vcn, &Lcn, &Run); ++Index)
    {
        if (Vcn != Expected || Run <= 0 || Vcn < 0 || Lcn < -1 ||
            Vcn > MAXLONGLONG / Cluster || Run > MAXLONGLONG / Cluster - Vcn)
        { Status = STATUS_FILE_CORRUPT_ERROR; goto Done; }
        Expected = Vcn + Run;
        A = Vcn * Cluster;
        B = Expected * Cluster;
        if (Lcn == -1 || B <= Start || A >= End) continue;
        if (Count == Capacity) { Status = STATUS_BUFFER_OVERFLOW; goto Done; }
        if (A < Start) A = Start;
        if (B > End) B = End;
        Range.FileOffset.QuadPart = A;
        Range.Length.QuadPart = B - A;
        Status = NtfsCopyFsctlOutput(Irp, Output + Count * sizeof(Range), &Range, sizeof(Range));
        if (!NT_SUCCESS(Status)) goto Done;
        ++Count;
    }
    if (Expected < Size / Cluster + !!(Size % Cluster)) Status = STATUS_FILE_CORRUPT_ERROR;
Done:
    if (NT_SUCCESS(Status) || Status == STATUS_BUFFER_OVERFLOW)
        Irp->IoStatus.Information = Count * sizeof(Range);
    if (Context) ReleaseAttributeContext(Context);
    ExReleaseResourceLite(&Fcb->MainResource);
    KeLeaveCriticalRegion();
    ExFreeToNPagedLookasideList(&DeviceExt->FileRecLookasideList, Record);
    return Status;
}

/* Accept an already satisfied layout request. Actual format conversion
 * requires rewriting mapping pairs and compression units transactionally. */
static NTSTATUS
NtfsSetStreamLayout(PDEVICE_EXTENSION DeviceExt, PIRP Irp, BOOLEAN Compression)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PFILE_OBJECT File = Stack->FileObject;
    PNTFS_FCB Fcb;
    PFILE_RECORD_HEADER Record;
    PNTFS_ATTR_CONTEXT Context = NULL;
    ULONG AttrOffset = 0;
    BOOLEAN PagingLocked = FALSE;
    ULONG Length = Stack->Parameters.FileSystemControl.InputBufferLength;
    USHORT Requested = 0, Current;
    NTSTATUS Status;
    if (!File || !File->FsContext || !File->WriteAccess)
        return STATUS_ACCESS_DENIED;
    if (Compression)
    {
        if (Length < sizeof(USHORT) || !Irp->AssociatedIrp.SystemBuffer)
            return STATUS_INVALID_PARAMETER;
        RtlCopyMemory(&Requested, Irp->AssociatedIrp.SystemBuffer, sizeof(Requested));
        if (Requested == COMPRESSION_FORMAT_DEFAULT)
            Requested = COMPRESSION_FORMAT_LZNT1;
        if (Requested != COMPRESSION_FORMAT_NONE && Requested != COMPRESSION_FORMAT_LZNT1)
            return STATUS_INVALID_PARAMETER;
    }
    else
    {
        Requested = TRUE;
        if (Length)
        {
            if (Length < sizeof(FILE_SET_SPARSE_BUFFER) || !Irp->AssociatedIrp.SystemBuffer)
                return STATUS_INVALID_PARAMETER;
            Requested = !!((PFILE_SET_SPARSE_BUFFER)Irp->AssociatedIrp.SystemBuffer)->SetSparse;
        }
    }
    Fcb = File->FsContext;
    if ((Fcb->Flags & FCB_IS_VOLUME) || NtfsFCBIsDirectory(Fcb) ||
        NtfsFCBIsEncrypted(Fcb) || NtfsFCBIsReparsePoint(Fcb))
        return STATUS_NOT_SUPPORTED;
    Record = ExAllocateFromNPagedLookasideList(&DeviceExt->FileRecLookasideList);
    if (!Record) return STATUS_INSUFFICIENT_RESOURCES;
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&Fcb->MainResource, TRUE);
    if (!Compression)
    {
        if (Fcb->Stream[0] || Fcb->LinkCount != 1 || Fcb->OpenHandleCount != 1 ||
            Fcb->SectionObjectPointers.DataSectionObject ||
            Fcb->SectionObjectPointers.ImageSectionObject ||
            Fcb->SectionObjectPointers.SharedCacheMap)
        { Status = STATUS_NOT_SUPPORTED; goto Done; }
        ExAcquireResourceExclusiveLite(&Fcb->PagingIoResource, TRUE);
        PagingLocked = TRUE;
    }
    Status = ReadFileRecord(DeviceExt, Fcb->MFTIndex, Record);
    if (NT_SUCCESS(Status))
        Status = FindAttribute(DeviceExt, Record, AttributeData, Fcb->Stream,
                               (ULONG)wcslen(Fcb->Stream), &Context, &AttrOffset);
    if (NT_SUCCESS(Status))
    {
        if (!Context->pRecord) Status = STATUS_FILE_CORRUPT_ERROR;
        else
        {
            Current = Compression ? (Context->pRecord->Flags & NTFS_ATTR_COMPRESSION_MASK) :
                                    !!(Context->pRecord->Flags & NTFS_ATTR_SPARSE);
            if (Compression && Current == 1) Current = COMPRESSION_FORMAT_LZNT1;
            if (Current == Requested) Status = STATUS_SUCCESS;
            else if (Compression) Status = STATUS_NOT_SUPPORTED;
            else
            {
                Status = NtfsPublishSparseHeader(DeviceExt, Context, Record, AttrOffset, !!Requested);
                if (NT_SUCCESS(Status))
                {
                    if (Requested) Fcb->Entry.FileAttributes |= FILE_ATTRIBUTE_SPARSE_FILE;
                    else Fcb->Entry.FileAttributes &= ~FILE_ATTRIBUTE_SPARSE_FILE;
                }
            }
        }
    }
Done:
    if (Context) ReleaseAttributeContext(Context);
    if (PagingLocked) ExReleaseResourceLite(&Fcb->PagingIoResource);
    ExReleaseResourceLite(&Fcb->MainResource);
    KeLeaveCriticalRegion();
    ExFreeToNPagedLookasideList(&DeviceExt->FileRecLookasideList, Record);
    return Status;
}

/* Zero existing ordinary data without extending EOF. Sparse and compressed
 * streams require a separate allocation-aware mutation implementation. */
static NTSTATUS
NtfsSetZeroData(PDEVICE_EXTENSION DeviceExt, PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PFILE_OBJECT File = Stack->FileObject;
    PNTFS_FCB Fcb;
    PFILE_RECORD_HEADER Record;
    PNTFS_ATTR_CONTEXT Context = NULL;
    FILE_ZERO_DATA_INFORMATION Request;
    PUCHAR Zero;
    ULONGLONG At, End, Size;
    ULONG Chunk, Written;
    NTSTATUS Status;
    if (!File || !File->FsContext || !File->WriteAccess)
        return STATUS_ACCESS_DENIED;
    if (Stack->Parameters.FileSystemControl.InputBufferLength < sizeof(Request) ||
        !Irp->AssociatedIrp.SystemBuffer)
        return STATUS_INVALID_PARAMETER;
    RtlCopyMemory(&Request, Irp->AssociatedIrp.SystemBuffer, sizeof(Request));
    if (Request.FileOffset.QuadPart < 0 ||
        Request.BeyondFinalZero.QuadPart < Request.FileOffset.QuadPart)
        return STATUS_INVALID_PARAMETER;
    Fcb = File->FsContext;
    if ((Fcb->Flags & FCB_IS_VOLUME) || NtfsFCBIsDirectory(Fcb) ||
        NtfsFCBIsEncrypted(Fcb) || NtfsFCBIsReparsePoint(Fcb))
        return STATUS_NOT_SUPPORTED;
    Zero = ExAllocatePoolWithTag(NonPagedPool, 65536, TAG_NTFS);
    if (!Zero) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Zero, 65536);
    Record = ExAllocateFromNPagedLookasideList(&DeviceExt->FileRecLookasideList);
    if (!Record)
    {
        ExFreePoolWithTag(Zero, TAG_NTFS);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&Fcb->MainResource, TRUE);
    if (DeviceExt->Flags & (VCB_VOLUME_DISMOUNTED | VCB_BITMAP_WRITE_FAILED))
    { Status = STATUS_ACCESS_DENIED; goto Done; }
    /* Flush dirty cached pages before direct writes, then purge stale pages.
     * A live mapping that cannot be purged must not be modified this way. */
    if (Fcb->SectionObjectPointers.ImageSectionObject)
    { Status = STATUS_USER_MAPPED_FILE; goto Done; }
    if (Fcb->SectionObjectPointers.DataSectionObject ||
        Fcb->SectionObjectPointers.SharedCacheMap)
    {
        IO_STATUS_BLOCK CacheIo;
        CcFlushCache(&Fcb->SectionObjectPointers, NULL, 0, &CacheIo);
        Status = CacheIo.Status;
        if (!NT_SUCCESS(Status)) goto Done;
        if (!CcPurgeCacheSection(&Fcb->SectionObjectPointers, NULL, 0, FALSE))
        { Status = STATUS_USER_MAPPED_FILE; goto Done; }
    }
    Status = ReadFileRecord(DeviceExt, Fcb->MFTIndex, Record);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = FindAttribute(DeviceExt, Record, AttributeData, Fcb->Stream,
                           (ULONG)wcslen(Fcb->Stream), &Context, NULL);
    if (!NT_SUCCESS(Status)) goto Done;
    if (!Context->pRecord) { Status = STATUS_FILE_CORRUPT_ERROR; goto Done; }
    if (Context->pRecord->Flags & (NTFS_ATTR_SPARSE | NTFS_ATTR_COMPRESSION_MASK | 0x4000))
    { Status = STATUS_NOT_SUPPORTED; goto Done; }
    Size = AttributeDataLength(Context->pRecord);
    At = Request.FileOffset.QuadPart;
    End = min(Size, (ULONGLONG)Request.BeyondFinalZero.QuadPart);
    while (At < End)
    {
        Chunk = (ULONG)min((ULONGLONG)65536, End - At);
        Written = 0;
        Status = WriteAttribute(DeviceExt, Context, At, Zero, Chunk, &Written, Record);
        if (!NT_SUCCESS(Status)) goto Done;
        if (Written != Chunk) { Status = STATUS_UNEXPECTED_IO_ERROR; goto Done; }
        At += Chunk;
    }
Done:
    if (Context) ReleaseAttributeContext(Context);
    ExReleaseResourceLite(&Fcb->MainResource);
    KeLeaveCriticalRegion();
    ExFreeToNPagedLookasideList(&DeviceExt->FileRecLookasideList, Record);
    ExFreePoolWithTag(Zero, TAG_NTFS);
    return Status;
}

static
NTSTATUS
NtfsUserFsRequest(PDEVICE_OBJECT DeviceObject,
                  PIRP Irp)
{
    NTSTATUS Status;
    PIO_STACK_LOCATION Stack;
    PDEVICE_EXTENSION DeviceExt;

    DPRINT("NtfsUserFsRequest(%p, %p)\n", DeviceObject, Irp);

    Stack = IoGetCurrentIrpStackLocation(Irp);
    DeviceExt = DeviceObject->DeviceExtension;
    switch (Stack->Parameters.FileSystemControl.FsControlCode)
    {
        case FSCTL_CREATE_USN_JOURNAL:
        case FSCTL_DELETE_USN_JOURNAL:
        case FSCTL_ENUM_USN_DATA:
        case FSCTL_EXTEND_VOLUME:
        //case FSCTL_GET_RETRIEVAL_POINTER_BASE:
        //case FSCTL_LOOKUP_STREAM_FROM_CLUSTER:
        case FSCTL_MARK_HANDLE:
        case FSCTL_MOVE_FILE:
        case FSCTL_QUERY_USN_JOURNAL:
        case FSCTL_READ_FILE_USN_DATA:
        case FSCTL_READ_USN_JOURNAL:
        //case FSCTL_SHRINK_VOLUME:
        case FSCTL_WRITE_USN_CLOSE_RECORD:
            UNIMPLEMENTED;
            DPRINT1("Unimplemented user request: %x\n", Stack->Parameters.FileSystemControl.FsControlCode);
            Status = STATUS_NOT_IMPLEMENTED;
            break;

        case FSCTL_LOCK_VOLUME:
            Status = LockOrUnlockVolume(DeviceExt, Irp, TRUE);
            break;

        case FSCTL_UNLOCK_VOLUME:
            Status = LockOrUnlockVolume(DeviceExt, Irp, FALSE);
            break;

        case FSCTL_DISMOUNT_VOLUME:
            Status = NtfsDismountVolume(DeviceExt, Irp);
            break;

        case FSCTL_GET_NTFS_VOLUME_DATA:
            Status = GetNfsVolumeData(DeviceExt, Irp);
            break;

        case FSCTL_IS_VOLUME_DIRTY:
            Status = NtfsIsVolumeDirty(DeviceExt, Irp);
            break;

        case FSCTL_GET_NTFS_FILE_RECORD:
            Status = GetNtfsFileRecord(DeviceExt, Irp);
            break;

        case FSCTL_GET_VOLUME_BITMAP:
            Status = GetVolumeBitmap(DeviceExt, Irp);
            break;

        case FSCTL_SET_COMPRESSION:
            Status = NtfsSetStreamLayout(DeviceExt, Irp, TRUE);
            break;

        case FSCTL_SET_SPARSE:
            Status = NtfsSetStreamLayout(DeviceExt, Irp, FALSE);
            break;

        case FSCTL_SET_ZERO_DATA:
            Status = NtfsSetZeroData(DeviceExt, Irp);
            break;

        case FSCTL_QUERY_ALLOCATED_RANGES:
            Status = NtfsQueryAllocatedRanges(DeviceExt, Irp);
            break;

        case FSCTL_GET_COMPRESSION:
            Status = NtfsQueryStreamCompression(DeviceExt, Irp);
            break;

        case FSCTL_GET_RETRIEVAL_POINTERS:
            Status = NtfsGetRetrievalPointers(DeviceExt, Irp);
            break;

        default:
            DPRINT("Invalid user request: %x\n", Stack->Parameters.FileSystemControl.FsControlCode);
            Status = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

    return Status;
}


NTSTATUS
NtfsFileSystemControl(PNTFS_IRP_CONTEXT IrpContext)
{
    NTSTATUS Status;
    PIRP Irp;
    PDEVICE_OBJECT DeviceObject;

    DPRINT("NtfsFileSystemControl() called\n");

    DeviceObject = IrpContext->DeviceObject;
    Irp = IrpContext->Irp;
    Irp->IoStatus.Information = 0;

    switch (IrpContext->MinorFunction)
    {
        case IRP_MN_KERNEL_CALL:
            DPRINT1("NTFS: IRP_MN_USER_FS_REQUEST\n");
            Status = STATUS_INVALID_DEVICE_REQUEST;
            break;

        case IRP_MN_USER_FS_REQUEST:
            Status = NtfsUserFsRequest(DeviceObject, Irp);
            break;

        case IRP_MN_MOUNT_VOLUME:
            DPRINT("NTFS: IRP_MN_MOUNT_VOLUME\n");
            Status = NtfsMountVolume(DeviceObject, Irp);
            break;

        case IRP_MN_VERIFY_VOLUME:
            DPRINT1("NTFS: IRP_MN_VERIFY_VOLUME\n");
            Status = NtfsVerifyVolume(DeviceObject, Irp);
            break;

        default:
            DPRINT1("NTFS FSC: MinorFunction %d\n", IrpContext->MinorFunction);
            Status = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

    return Status;
}

/* EOF */
