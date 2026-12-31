/*
 * PROJECT:    RC95-OS WIM filesystem
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Read-only filesystem dispatch and volume management
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
#include "wimfs.h"
#include <reactos/drivers/wimfs.h>
#include <pseh/pseh2.h>
#include <ntddstor.h>

typedef struct _WIMFS_DEVICE {
    WIMFS_MOUNT Mount;
    BOOLEAN ControlDevice;
    PDEVICE_OBJECT StorageDevice;
    PDEVICE_OBJECT RealDevice;
    PUCHAR ReadReserve;
    PIRP ReservedIrp;
    PMDL ReservedMdl;
    ULONG Sector;
    UCHAR ArchiveHeader[208];
    KMUTEX Lock;
    LIST_ENTRY Files;
    LONG RetiredCount;
    PVOID ActivePaging;
    BOOLEAN Dismounting;
    BOOLEAN DismountPending;
    LIST_ENTRY DismountLink;
    PDEVICE_OBJECT DismountDevice;
    ULONG CreatesInFlight;
    KSPIN_LOCK AdmissionLock;
    ULONG Dispatches;
    BOOLEAN AdmissionClosed;
    PFILE_OBJECT LockOwner;
    volatile LONG InvalidVolume;
} WIMFS_DEVICE;

/* FCBs remain resident for the lifetime of the mounted device. */
typedef struct _WIMFS_FCB {
    FSRTL_COMMON_FCB_HEADER Header;
    SECTION_OBJECT_POINTERS Sections;
    ERESOURCE Resource;
    ERESOURCE PagingResource;
    LIST_ENTRY Link;
    WIM_DIRECTORY_NODE *Node;
    SIZE_T Stream;
    BOOLEAN IsDirectory;
    BOOLEAN VolumeOpen;
    ULONGLONG Id;
    ULONG Opens;
    SHARE_ACCESS ShareAccess;
    volatile LONG PagingRequests;
} WIMFS_FCB;

typedef struct _WIMFS_CCB {
    KMUTEX DirectoryLock;
    WIM_DIRECTORY_NODE *OpenedNode;
    BOOLEAN VolumeOpen;
    SIZE_T DirectoryIndex;
    UNICODE_STRING SearchPattern;
    BOOLEAN SearchInitialized;
    BOOLEAN ShareRegistered;
    BOOLEAN CacheInitialized;
    BOOLEAN CleanedUp;
    BOOLEAN CacheTeardownPending;
    CACHE_UNINITIALIZE_EVENT CacheEvent;
    LIST_ENTRY RetiredLink;
    PDEVICE_OBJECT RetiredDevice;
    ACCESS_MASK Access;
    ULONG Mode;
    UNICODE_STRING Name;
} WIMFS_CCB;

#define WIMFS_FCB_TAG 'fcMW'
#define WIMFS_CCB_TAG 'ccMW'

/* Immutable files never need lazy writeback. Read-ahead holds the main
 * resource; paging reads bypass Cc and use the archive reader directly. */
static BOOLEAN NTAPI AcquireCache(PVOID Context, BOOLEAN Wait)
{
    WIMFS_FCB *Fcb = Context;
    KeEnterCriticalRegion();
    if (!ExAcquireResourceSharedLite(&Fcb->Resource, Wait)) {
        KeLeaveCriticalRegion();
        return FALSE;
    }
    return TRUE;
}

static VOID NTAPI ReleaseCache(PVOID Context)
{
    WIMFS_FCB *Fcb = Context;
    ExReleaseResourceLite(&Fcb->Resource);
    KeLeaveCriticalRegion();
}

static CACHE_MANAGER_CALLBACKS CacheCallbacks = {
    AcquireCache, ReleaseCache, AcquireCache, ReleaseCache
};

static VOID NTAPI AcquireSection(PFILE_OBJECT File)
{
    WIMFS_FCB *Fcb = File->FsContext;
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&Fcb->Resource, TRUE);
}

static VOID NTAPI ReleaseSection(PFILE_OBJECT File)
{
    WIMFS_FCB *Fcb = File->FsContext;
    ExReleaseResourceLite(&Fcb->Resource);
    KeLeaveCriticalRegion();
}

static FAST_IO_DISPATCH FastIo;
static EX_RUNDOWN_REF MountRundown;
static EX_RUNDOWN_REF DispatchRundown;

/* Conservative dismount: refuse while handles, cache maps or sections exist.
 * No cache purge under the volume mutex: it may reenter the filesystem. */
static NTSTATUS DismountVolume(PDEVICE_OBJECT Device, BOOLEAN Deferred)
{
    WIMFS_DEVICE *Ext = Device->DeviceExtension;
    PDEVICE_OBJECT Storage, Real;
    PVPB Vpb;
    KIRQL Irql;
    PLIST_ENTRY Entry;
    WIMFS_FCB *Fcb;
    KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
    if (Ext->CreatesInFlight || Ext->Dismounting || Ext->LockOwner ||
        Ext->DismountPending != Deferred) {
        KeReleaseMutex(&Ext->Lock, FALSE);
        return STATUS_DEVICE_BUSY;
    }
    for (Entry = Ext->Files.Flink; Entry != &Ext->Files; Entry = Entry->Flink) {
        Fcb = CONTAINING_RECORD(Entry, WIMFS_FCB, Link);
        if (Fcb->Opens || Fcb->PagingRequests || Fcb->Sections.DataSectionObject ||
            Fcb->Sections.ImageSectionObject || Fcb->Sections.SharedCacheMap) {
            KeReleaseMutex(&Ext->Lock, FALSE);
            return STATUS_DEVICE_BUSY;
        }
    }
    if (InterlockedCompareExchange(&Ext->RetiredCount, 0, 0)) {
        KeReleaseMutex(&Ext->Lock, FALSE);
        return STATUS_DEVICE_BUSY;
    }
    Storage = Ext->StorageDevice;
    Real = Ext->RealDevice;
    Vpb = Device->Vpb;
    if (!Storage || !Real || !Vpb) {
        KeReleaseMutex(&Ext->Lock, FALSE);
        return STATUS_INVALID_DEVICE_STATE;
    }
    /* A direct dismount IRP must be the only admitted dispatch; a deferred
     * teardown must have no admitted dispatches at all. */
    KeAcquireSpinLock(&Ext->AdmissionLock, &Irql);
    if (Ext->Dispatches != (Deferred ? 0u : 1u) || Ext->AdmissionClosed) {
        KeReleaseSpinLock(&Ext->AdmissionLock, Irql);
        KeReleaseMutex(&Ext->Lock, FALSE);
        return STATUS_DEVICE_BUSY;
    }
    Ext->AdmissionClosed = TRUE;
    KeReleaseSpinLock(&Ext->AdmissionLock, Irql);
    IoAcquireVpbSpinLock(&Irql);
    if (Real->Vpb != Vpb || Vpb->RealDevice != Real ||
        Vpb->DeviceObject != Device || Vpb->ReferenceCount != 0 ||
        !(Vpb->Flags & VPB_MOUNTED)) {
        IoReleaseVpbSpinLock(Irql);
        KeAcquireSpinLock(&Ext->AdmissionLock, &Irql);
        Ext->AdmissionClosed = FALSE;
        KeReleaseSpinLock(&Ext->AdmissionLock, Irql);
        KeReleaseMutex(&Ext->Lock, FALSE);
        return STATUS_DEVICE_BUSY;
    }
    Ext->Dismounting = TRUE;
    Vpb->Flags &= ~(VPB_MOUNTED | VPB_LOCKED);
    Vpb->DeviceObject = NULL;
    Vpb->VolumeLabelLength = 0;
    Vpb->SerialNumber = 0;
    Device->Vpb = NULL;
    Ext->StorageDevice = NULL;
    Ext->RealDevice = NULL;
    IoReleaseVpbSpinLock(Irql);
    while (!IsListEmpty(&Ext->Files)) {
        Entry = RemoveHeadList(&Ext->Files);
        Fcb = CONTAINING_RECORD(Entry, WIMFS_FCB, Link);
        ExDeleteResourceLite(&Fcb->PagingResource);
        ExDeleteResourceLite(&Fcb->Resource);
        ExFreePoolWithTag(Fcb, WIMFS_FCB_TAG);
    }
    KeReleaseMutex(&Ext->Lock, FALSE);
    WimFsUnmountArchive(&Ext->Mount);
    if (Ext->ReservedMdl) IoFreeMdl(Ext->ReservedMdl);
    if (Ext->ReservedIrp) IoFreeIrp(Ext->ReservedIrp);
    ExFreePoolWithTag(Ext->ReadReserve, WIMFS_FCB_TAG);
    Ext->ReadReserve = NULL;
    ObDereferenceObject(Real);
    ObDereferenceObject(Storage);
    IoDeleteDevice(Device);
    return STATUS_SUCCESS;
}

/* Only a direct volume handle may own an exclusive volume lock. Cleanup
 * releases ownership; never retain an unreferenced FILE_OBJECT pointer. */
static VOID UnlockVolumeLocked(PDEVICE_OBJECT Device, PFILE_OBJECT File)
{
    WIMFS_DEVICE *Ext = Device->DeviceExtension;
    KIRQL Irql;
    if (Ext->LockOwner != File || !File) return;
    IoAcquireVpbSpinLock(&Irql);
    if (Device->Vpb && !Ext->DismountPending) Device->Vpb->Flags &= ~VPB_LOCKED;
    Ext->LockOwner = NULL;
    IoReleaseVpbSpinLock(Irql);
}

static NTSTATUS ControlVolumeLock(PDEVICE_OBJECT Device, PFILE_OBJECT File, BOOLEAN Lock)
{
    WIMFS_DEVICE *Ext = Device->DeviceExtension;
    WIMFS_CCB *Ccb;
    WIMFS_FCB *OwnerFcb, *Fcb;
    PLIST_ENTRY Entry;
    NTSTATUS Status = STATUS_ACCESS_DENIED;
    KIRQL Irql;
    if (!File || !File->FsContext || !File->FsContext2) return STATUS_INVALID_PARAMETER;
    Ccb = File->FsContext2;
    OwnerFcb = File->FsContext;
    if (!Ccb->VolumeOpen || Ccb->CleanedUp) return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
    if (Ext->DismountPending) { Status = STATUS_VOLUME_DISMOUNTED; goto Exit; }
    if (!Lock) {
        if (Ext->LockOwner == File) { UnlockVolumeLocked(Device, File); Status = STATUS_SUCCESS; }
        goto Exit;
    }
    if (Ext->LockOwner == File) { Status = STATUS_SUCCESS; goto Exit; }
    if (Ext->LockOwner || Ext->Dismounting || Ext->CreatesInFlight ||
        InterlockedCompareExchange(&Ext->RetiredCount, 0, 0)) goto Exit;
    for (Entry = Ext->Files.Flink; Entry != &Ext->Files; Entry = Entry->Flink) {
        Fcb = CONTAINING_RECORD(Entry, WIMFS_FCB, Link);
        if (Fcb->Opens != (Fcb == OwnerFcb ? 1u : 0u) || Fcb->PagingRequests ||
            Fcb->Sections.DataSectionObject || Fcb->Sections.ImageSectionObject ||
            Fcb->Sections.SharedCacheMap) goto Exit;
    }
    IoAcquireVpbSpinLock(&Irql);
    if (Device->Vpb && (Device->Vpb->Flags & VPB_MOUNTED) && !(Device->Vpb->Flags & VPB_LOCKED)) {
        Device->Vpb->Flags |= VPB_LOCKED;
        Ext->LockOwner = File;
        Status = STATUS_SUCCESS;
    }
    IoReleaseVpbSpinLock(Irql);
Exit:
    KeReleaseMutex(&Ext->Lock, FALSE);
    return Status;
}

static NTSTATUS BuildContext(WIM_DIRECTORY_NODE *, SIZE_T, WIMFS_CCB **);

static NTSTATUS AttachFile(WIMFS_DEVICE *Ext, PFILE_OBJECT File,
                           WIM_DIRECTORY_NODE *OpenedNode, SIZE_T Stream,
                           ACCESS_MASK Access, ULONG Share, ULONG Mode, BOOLEAN VolumeOpen)
{
    WIM_DIRECTORY_NODE *Node = OpenedNode->Identity;
    WIMFS_FCB *Fcb = NULL, *Candidate;
    WIMFS_CCB *Ccb;
    PLIST_ENTRY Entry;
    NTSTATUS Status;
    if (!Node) return STATUS_FILE_CORRUPT_ERROR;
    Status = BuildContext(OpenedNode, Stream, &Ccb);
    if (!NT_SUCCESS(Status)) return Status;
    KeInitializeMutex(&Ccb->DirectoryLock, 0);
    Ccb->OpenedNode = OpenedNode;
    Ccb->Access = Access;
    Ccb->Mode = Mode;
    Ccb->VolumeOpen = VolumeOpen;
    KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
    if (Ext->LockOwner || Ext->Dismounting) { Status = STATUS_ACCESS_DENIED; goto Fail; }
    if (InterlockedCompareExchange(&Ext->InvalidVolume, 0, 0)) { Status = STATUS_WRONG_VOLUME; goto Fail; }
    for (Entry = Ext->Files.Flink; Entry != &Ext->Files; Entry = Entry->Flink) {
        Candidate = CONTAINING_RECORD(Entry, WIMFS_FCB, Link);
        if (Candidate->Node == Node && Candidate->Stream == Stream && Candidate->VolumeOpen == VolumeOpen) { Fcb = Candidate; break; }
    }
    if (!Fcb) {
        Fcb = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Fcb), WIMFS_FCB_TAG);
        if (!Fcb) { Status = STATUS_INSUFFICIENT_RESOURCES; goto Fail; }
        RtlZeroMemory(Fcb, sizeof(*Fcb));
        Status = ExInitializeResourceLite(&Fcb->Resource);
        if (!NT_SUCCESS(Status)) { ExFreePoolWithTag(Fcb, WIMFS_FCB_TAG); goto Fail; }
        Status = ExInitializeResourceLite(&Fcb->PagingResource);
        if (!NT_SUCCESS(Status)) {
            ExDeleteResourceLite(&Fcb->Resource);
            ExFreePoolWithTag(Fcb, WIMFS_FCB_TAG);
            goto Fail;
        }
        Fcb->Header.NodeByteSize = sizeof(*Fcb);
        /* Cached file reads use IRP_MJ_READ / CcCopyRead. The Fast I/O
         * table contains section callbacks only; do not advertise data
         * Fast I/O through the common FCB header. */
        Fcb->Header.IsFastIoPossible = FastIoIsNotPossible;
        Fcb->Header.Resource = &Fcb->Resource;
        Fcb->Header.PagingIoResource = &Fcb->PagingResource;
        Fcb->Stream = Stream;
        Fcb->VolumeOpen = VolumeOpen;
        Fcb->IsDirectory = Stream == WIMFS_MAIN_STREAM && Node->IsDirectory;
        Fcb->Header.FileSize.QuadPart = Stream == WIMFS_MAIN_STREAM ?
            (Node->ReparseTag ? 0 : Node->MainStreamSize) : Node->NamedStreams[Stream].Size;
        Fcb->Header.AllocationSize = Fcb->Header.ValidDataLength = Fcb->Header.FileSize;
        Fcb->Node = Node;
        Fcb->Id = Node->MetadataOffset;
        InsertTailList(&Ext->Files, &Fcb->Link);
    }
    /* Share access is independent of the lifetime of a cache or image section. */
    if (!Fcb->ShareAccess.OpenCount) {
        IoSetShareAccess(Access, Share, File, &Fcb->ShareAccess);
        Status = STATUS_SUCCESS;
    } else {
        Status = IoCheckShareAccess(Access, Share, File, &Fcb->ShareAccess, TRUE);
    }
    if (!NT_SUCCESS(Status)) goto Fail;
    Ccb->ShareRegistered = TRUE;
    ++Fcb->Opens;
    File->FsContext = Fcb;
    File->FsContext2 = Ccb;
    File->SectionObjectPointer = &Fcb->Sections;
    if (VolumeOpen) File->Flags |= FO_VOLUME_OPEN;
    KeReleaseMutex(&Ext->Lock, FALSE);
    return STATUS_SUCCESS;
Fail:
    KeReleaseMutex(&Ext->Lock, FALSE);
    ExFreePoolWithTag(Ccb, WIMFS_CCB_TAG);
    return Status;
}

static NTSTATUS Complete(PIRP Irp, NTSTATUS Status, ULONG_PTR Bytes)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Bytes;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* Decode the UTF-8 names emitted by libwim without using the ANSI codepage. */
static BOOLEAN DecodeNameEx(const char *Name, PWCHAR Wide, ULONG Capacity, PUNICODE_STRING Candidate)
{
    ULONG Count = 0, Cp, Extra, I;
    UCHAR Ch;
    if (!Name) return FALSE;
    while (*Name) {
        Ch = (UCHAR)*Name++;
        if (Ch < 0x80) { Cp = Ch; Extra = 0; }
        else if (Ch >= 0xc2 && Ch <= 0xdf) { Cp = Ch & 31; Extra = 1; }
        else if (Ch >= 0xe0 && Ch <= 0xef) { Cp = Ch & 15; Extra = 2; }
        else if (Ch >= 0xf0 && Ch <= 0xf4) { Cp = Ch & 7; Extra = 3; }
        else return FALSE;
        for (I = 0; I < Extra; ++I) {
            Ch = (UCHAR)*Name;
            if ((Ch & 0xc0) != 0x80) return FALSE;
            ++Name;
            Cp = (Cp << 6) | (Ch & 63);
        }
        if ((Extra == 2 && Cp < 0x800) || (Extra == 3 && Cp < 0x10000) ||
            Cp > 0x10ffff || (Cp >= 0xd800 && Cp <= 0xdfff)) return FALSE;
        if (Count >= Capacity) return FALSE;
        if (Cp >= 0x10000) {
            if (Count + 1 >= Capacity) return FALSE;
            Cp -= 0x10000;
            Wide[Count++] = (WCHAR)(0xd800 + (Cp >> 10));
            Cp = 0xdc00 + (Cp & 1023);
        }
        Wide[Count++] = (WCHAR)Cp;
    }
    Candidate->Buffer = Wide;
    Candidate->Length = Candidate->MaximumLength = (USHORT)(Count * sizeof(WCHAR));
    return TRUE;
}

static BOOLEAN DecodeName(const char *Name, PWCHAR Wide, PUNICODE_STRING Candidate)
{
    return DecodeNameEx(Name, Wide, 256, Candidate);
}

/* Accept the writer's :name:$DATA form as well as bare metadata stream
 * names. Only data streams are exposed; other NT attribute types are not. */
static BOOLEAN StreamComponent(PUNICODE_STRING Name, PUNICODE_STRING Part)
{
    static const UNICODE_STRING DataType = RTL_CONSTANT_STRING(L"$DATA");
    ULONG Count = Name->Length / sizeof(WCHAR), Begin = 0, I;
    UNICODE_STRING Type;
    if (!Count || !Name->Buffer || (Name->Length & 1)) return FALSE;
    if (Name->Buffer[0] == L':') Begin = 1;
    for (I = Begin; I < Count && Name->Buffer[I] != L':'; ++I)
        if (!Name->Buffer[I] || Name->Buffer[I] == L'\\' || Name->Buffer[I] == L'/') return FALSE;
    Part->Buffer = Name->Buffer + Begin;
    Part->Length = Part->MaximumLength = (USHORT)((I - Begin) * sizeof(WCHAR));
    if (Part->Length > 255 * sizeof(WCHAR)) return FALSE;
    if (I == Count) return TRUE;
    Type.Buffer = Name->Buffer + I + 1;
    Type.Length = Type.MaximumLength = (USHORT)((Count - I - 1) * sizeof(WCHAR));
    return RtlEqualUnicodeString(&Type, (PUNICODE_STRING)&DataType, TRUE);
}

static BOOLEAN GetStreamName(const WIM_NAMED_STREAM *Stream, PWCHAR Wide, PUNICODE_STRING Part)
{
    UNICODE_STRING Name;
    return DecodeNameEx(Stream->Name, Wide, 262, &Name) &&
           StreamComponent(&Name, Part) && Part->Length != 0;
}

static ULONGLONG StreamLength(const WIM_DIRECTORY_NODE *Node, SIZE_T Stream)
{
    return Stream == WIMFS_MAIN_STREAM ? Node->MainStreamSize : Node->NamedStreams[Stream].Size;
}

/* Generate a canonical absolute path even when FileName contains an eight
 * byte binary ID, a relative name, or an alternate-stream suffix. Preserve
 * the chosen hard-link alias separately from the shared FCB. */
static NTSTATUS BuildContext(WIM_DIRECTORY_NODE *Node, SIZE_T Stream, WIMFS_CCB **Context)
{
    WIM_DIRECTORY_NODE *At;
    WCHAR Wide[262], StreamWide[262];
    UNICODE_STRING Name, StreamName;
    ULONG PathLength = 0, Total, Depth = 0, Offset;
    WIMFS_CCB *Ccb;
    if (Stream != WIMFS_MAIN_STREAM &&
        (Stream >= Node->NamedStreamCount || !GetStreamName(&Node->NamedStreams[Stream], StreamWide, &StreamName)))
        return STATUS_FILE_CORRUPT_ERROR;
    for (At = Node; At->Parent != At; At = At->Parent) {
        if (!At->Parent || ++Depth > 256 || !DecodeName(At->Name, Wide, &Name))
            return STATUS_FILE_CORRUPT_ERROR;
        PathLength += Name.Length + sizeof(WCHAR);
        if (PathLength > MAXUSHORT) return STATUS_NAME_TOO_LONG;
    }
    if (!PathLength) PathLength = sizeof(WCHAR);
    Total = PathLength;
    if (Stream != WIMFS_MAIN_STREAM) Total += StreamName.Length + 7 * sizeof(WCHAR);
    if (Total > MAXUSHORT) return STATUS_NAME_TOO_LONG;
    Ccb = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Ccb) + Total, WIMFS_CCB_TAG);
    if (!Ccb) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Ccb, sizeof(*Ccb));
    Ccb->Name.Buffer = (PWCHAR)(Ccb + 1);
    Ccb->Name.Length = Ccb->Name.MaximumLength = (USHORT)Total;
    Ccb->Name.Buffer[0] = L'\\';
    Offset = PathLength;
    for (At = Node; At->Parent != At; At = At->Parent) {
        DecodeName(At->Name, Wide, &Name);
        Offset -= Name.Length;
        RtlCopyMemory((PUCHAR)Ccb->Name.Buffer + Offset, Name.Buffer, Name.Length);
        Offset -= sizeof(WCHAR);
        Ccb->Name.Buffer[Offset / sizeof(WCHAR)] = L'\\';
    }
    if (Stream != WIMFS_MAIN_STREAM) {
        PWCHAR Out = Ccb->Name.Buffer + PathLength / sizeof(WCHAR);
        *Out++ = L':';
        RtlCopyMemory(Out, StreamName.Buffer, StreamName.Length);
        Out += StreamName.Length / sizeof(WCHAR);
        RtlCopyMemory(Out, L":$DATA", 6 * sizeof(WCHAR));
    }
    *Context = Ccb;
    return STATUS_SUCCESS;
}

static BOOLEAN MatchName(const char *Name, PUNICODE_STRING Part)
{
    WCHAR Wide[256];
    UNICODE_STRING Candidate;
    return DecodeName(Name, Wide, &Candidate) && RtlEqualUnicodeString(&Candidate, Part, TRUE);
}

/* Check traverse access on actual ancestors before following a link or
 * leaving a directory via "..". This is separate from final-object access
 * because a relative redirect may leave the original ancestor chain. */
static NTSTATUS CheckTraversal(WIMFS_DEVICE *Ext, WIM_DIRECTORY_NODE *Node,
                                PIO_STACK_LOCATION Stack, PIRP Irp, BOOLEAN Link)
{
    PACCESS_STATE State = Stack->Parameters.Create.SecurityContext->AccessState;
    KPROCESSOR_MODE Mode = (Stack->Flags & SL_FORCE_ACCESS_CHECK) ? UserMode : Irp->RequestorMode;
    PGENERIC_MAPPING Mapping = IoGetFileObjectGenericMapping();
    PSECURITY_DESCRIPTOR Sd;
    PPRIVILEGE_SET Privileges;
    ACCESS_MASK Granted, Desired;
    NTSTATUS Status;
    BOOLEAN First = TRUE, Allowed;
    if (Mode == KernelMode) return STATUS_SUCCESS;
    if (!State) return STATUS_ACCESS_DENIED;
    for (;;) {
        Desired = (First && Link) ? FILE_READ_ATTRIBUTES : FILE_TRAVERSE;
        if (Desired != FILE_TRAVERSE || !(State->Flags & TOKEN_HAS_TRAVERSE_PRIVILEGE)) {
            Sd = WimFsSecurityDescriptor(&Ext->Mount, Node);
            if (!Sd) return STATUS_FILE_CORRUPT_ERROR;
            Privileges = NULL;
            Allowed = SeAccessCheck(Sd, &State->SubjectSecurityContext, FALSE,
                                    Desired, 0, &Privileges, Mapping, Mode, &Granted, &Status);
            if (Privileges) SeFreePrivileges(Privileges);
            if (!Allowed) return Status;
        }
        First = FALSE;
        if (Node == Node->Parent) break;
        if (!Node->Parent) return STATUS_FILE_CORRUPT_ERROR;
        Node = Node->Parent;
    }
    return STATUS_SUCCESS;
}

/* Only same-volume relative NT symlinks are resolved here. Absolute NT
 * namespace paths, junctions and third-party reparse tags must not be
 * translated or followed by a boot archive filesystem. */
static NTSTATUS Resolve(WIMFS_DEVICE *Ext, WIM_DIRECTORY_NODE *Root, PUNICODE_STRING Path,
                        WIM_DIRECTORY_NODE **Result, BOOLEAN RawReparse,
                        PIO_STACK_LOCATION Stack, PIRP Irp)
{
    ULONG At = 0, Start, Count = Path->Length / sizeof(WCHAR), Redirects = 0;
    SIZE_T I;
    WIM_DIRECTORY_NODE *Node = Root, *Child;
    UNICODE_STRING Part;
    PWCHAR Text = Path->Buffer, Owned = NULL, Combined;
    PUCHAR Raw = NULL;
    NTSTATUS Status = STATUS_SUCCESS;
    if (!Root || (Path->Length & 1) || (Count && !Text))
        return STATUS_INVALID_PARAMETER;
    for (;;) {
        while (At < Count && Text[At] == L'\\') ++At;
        if (Node->ReparseTag) {
            ULONG Used, Flags, Tail, TargetChars, TargetOffset, Total;
            PWCHAR Target;
            if (At == Count && RawReparse) break;
            if (Node->ReparseTag != IO_REPARSE_TAG_SYMLINK || Node == Node->Parent) {
                Status = STATUS_IO_REPARSE_TAG_NOT_HANDLED; goto Exit;
            }
            if (++Redirects > 32) { Status = STATUS_REPARSE_POINT_NOT_RESOLVED; goto Exit; }
            Status = CheckTraversal(Ext, Node, Stack, Irp, TRUE);
            if (!NT_SUCCESS(Status)) goto Exit;
            if (!Raw) {
                Raw = ExAllocatePoolWithTag(PagedPool, 16384, WIMFS_CCB_TAG);
                if (!Raw) { Status = STATUS_INSUFFICIENT_RESOURCES; goto Exit; }
            }
            KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
            if (InterlockedCompareExchange(&Ext->InvalidVolume, 0, 0)) Status = STATUS_WRONG_VOLUME;
            else Status = WimFsReadReparse(&Ext->Mount, Node, Raw, 16384, &Used);
            KeReleaseMutex(&Ext->Lock, FALSE);
            if (!NT_SUCCESS(Status)) goto Exit;
            /* LIBWIM has already validated the native symlink path ranges. */
            if (Used < 20) { Status = STATUS_IO_REPARSE_DATA_INVALID; goto Exit; }
            TargetOffset = Raw[8] | ((ULONG)Raw[9] << 8);
            TargetChars = (Raw[10] | ((ULONG)Raw[11] << 8)) / sizeof(WCHAR);
            RtlCopyMemory(&Flags, Raw + 16, sizeof(Flags));
            if (Flags != 1 || !TargetChars || TargetOffset > Used - 20 ||
                TargetChars > (Used - 20 - TargetOffset) / sizeof(WCHAR)) {
                Status = STATUS_IO_REPARSE_TAG_NOT_HANDLED; goto Exit;
            }
            Target = (PWCHAR)(Raw + 20 + TargetOffset);
            if (Target[0] == L'\\' || Target[0] == L'/') {
                Status = STATUS_IO_REPARSE_TAG_NOT_HANDLED; goto Exit;
            }
            for (I = 0; I < TargetChars; ++I)
                if (!Target[I] || Target[I] == L':' || Target[I] == L'/') {
                    Status = STATUS_IO_REPARSE_TAG_NOT_HANDLED; goto Exit;
                }
            Tail = Count - At;
            Total = TargetChars + (Tail ? 1 + Tail : 0);
            if (Total > MAXUSHORT / sizeof(WCHAR)) { Status = STATUS_NAME_TOO_LONG; goto Exit; }
            Combined = ExAllocatePoolWithTag(PagedPool, Total * sizeof(WCHAR), WIMFS_CCB_TAG);
            if (!Combined) { Status = STATUS_INSUFFICIENT_RESOURCES; goto Exit; }
            RtlCopyMemory(Combined, Target, TargetChars * sizeof(WCHAR));
            if (Tail) {
                Combined[TargetChars] = L'\\';
                RtlCopyMemory(Combined + TargetChars + 1, Text + At, Tail * sizeof(WCHAR));
            }
            if (Owned) ExFreePoolWithTag(Owned, WIMFS_CCB_TAG);
            Owned = Text = Combined;
            Count = Total; At = 0; Node = Node->Parent;
            continue;
        }
        if (At == Count) break;
        if (!Node->IsDirectory) { Status = STATUS_OBJECT_PATH_NOT_FOUND; goto Exit; }
        Start = At;
        while (At < Count && Text[At] != L'\\') {
            if (!Text[At] || Text[At] == L':') { Status = STATUS_OBJECT_NAME_INVALID; goto Exit; }
            ++At;
        }
        Part.Buffer = Text + Start;
        Part.Length = Part.MaximumLength = (USHORT)((At - Start) * sizeof(WCHAR));
        if ((At - Start == 1 && Part.Buffer[0] == L'.') ||
            (At - Start == 2 && Part.Buffer[0] == L'.' && Part.Buffer[1] == L'.')) {
            if (!Redirects) { Status = STATUS_OBJECT_NAME_INVALID; goto Exit; }
            Status = CheckTraversal(Ext, Node, Stack, Irp, FALSE);
            if (!NT_SUCCESS(Status)) goto Exit;
            if (At - Start == 2) {
                if (Node == Node->Parent) { Status = STATUS_OBJECT_PATH_NOT_FOUND; goto Exit; }
                Node = Node->Parent;
            }
            continue;
        }
        Child = NULL;
        for (I = 0; I < Node->ChildCount; ++I)
            if (MatchName(Node->Children[I]->Name, &Part)) {
                Child = Node->Children[I]; break;
            }
        if (!Child) { Status = STATUS_OBJECT_NAME_NOT_FOUND; goto Exit; }
        Node = Child;
    }
    *Result = Node;
Exit:
    if (Owned) ExFreePoolWithTag(Owned, WIMFS_CCB_TAG);
    if (Raw) ExFreePoolWithTag(Raw, WIMFS_CCB_TAG);
    return Status;
}

/* The I/O manager keeps RelatedFileObject referenced during IRP_MJ_CREATE.
 * Validate that its FCB belongs to this mounted volume before using it. */
static NTSTATUS ResolveCreate(WIMFS_DEVICE *Ext, PFILE_OBJECT File, ULONG Options,
                              WIM_DIRECTORY_NODE **Node, SIZE_T *Stream, PIO_STACK_LOCATION Stack, PIRP Irp)
{
    PFILE_OBJECT Related = File->RelatedFileObject;
    WIM_DIRECTORY_NODE *Root = Ext->Mount.Root;
    WIMFS_FCB *Fcb = NULL;
    WIMFS_CCB *RelatedCcb = NULL;
    PLIST_ENTRY Entry;
    UNICODE_STRING Path = File->FileName, Suffix, Part, Candidate;
    WCHAR Wide[262];
    ULONG I;
    SIZE_T J;
    NTSTATUS Status;
    *Stream = WIMFS_MAIN_STREAM;
    if ((Path.Length & 1) || (Path.Length && !Path.Buffer)) return STATUS_INVALID_PARAMETER;
    if (Related) {
        if (Related->Vpb && File->Vpb && Related->Vpb != File->Vpb)
            return STATUS_INVALID_PARAMETER;
        KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
        for (Entry = Ext->Files.Flink; Entry != &Ext->Files; Entry = Entry->Flink) {
            WIMFS_FCB *Check = CONTAINING_RECORD(Entry, WIMFS_FCB, Link);
            if (Check == Related->FsContext) { Fcb = Check; break; }
        }
        if (Fcb) RelatedCcb = Related->FsContext2;
        if (!RelatedCcb || Fcb->Stream != WIMFS_MAIN_STREAM) {
            KeReleaseMutex(&Ext->Lock, FALSE);
            return STATUS_INVALID_PARAMETER;
        }
        Root = RelatedCcb->OpenedNode;
        KeReleaseMutex(&Ext->Lock, FALSE);
    }
    if (Options & FILE_OPEN_BY_FILE_ID) {
        ULONGLONG Id;
        if (Path.Length != sizeof(Id) || (RelatedCcb && !RelatedCcb->VolumeOpen))
            return STATUS_INVALID_PARAMETER;
        RtlCopyMemory(&Id, Path.Buffer, sizeof(Id));
        *Node = WimImageFindFileId(&Ext->Mount.FileIndex, Id);
        if (!*Node) return STATUS_OBJECT_NAME_NOT_FOUND;
        return (((*Node)->Attributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                !(Options & FILE_OPEN_REPARSE_POINT)) ?
            STATUS_IO_REPARSE_TAG_NOT_HANDLED : STATUS_SUCCESS;
    }
    if (Related && Path.Length && Path.Buffer[0] == L'\\') return STATUS_OBJECT_NAME_INVALID;
    for (I = 0; I < Path.Length / sizeof(WCHAR); ++I)
        if (Path.Buffer[I] == L':') break;
    Suffix.Buffer = Path.Buffer ? Path.Buffer + I : NULL;
    Suffix.Length = Suffix.MaximumLength = Path.Length - (USHORT)(I * sizeof(WCHAR));
    Path.Length = Path.MaximumLength = (USHORT)(I * sizeof(WCHAR));
    if (Related && Path.Length && !Root->IsDirectory) return STATUS_NOT_A_DIRECTORY;
    if (Related && Root->ReparseTag && Path.Length) return STATUS_IO_REPARSE_TAG_NOT_HANDLED;
    Status = Resolve(Ext, Root, &Path, Node, !!(Options & FILE_OPEN_REPARSE_POINT), Stack, Irp);
    if (!NT_SUCCESS(Status) || !Suffix.Length) return Status;
    if (!StreamComponent(&Suffix, &Part)) return STATUS_OBJECT_NAME_INVALID;
    if (!Part.Length) return STATUS_SUCCESS; /* : or ::$DATA */
    if ((*Node)->ReparseTag) return STATUS_IO_REPARSE_TAG_NOT_HANDLED;
    for (J = 0; J < (*Node)->NamedStreamCount; ++J) {
        if (!GetStreamName(&(*Node)->NamedStreams[J], Wide, &Candidate))
            return STATUS_FILE_CORRUPT_ERROR;
        if (RtlEqualUnicodeString(&Candidate, &Part, TRUE)) {
            if (*Stream != WIMFS_MAIN_STREAM) return STATUS_FILE_CORRUPT_ERROR;
            *Stream = J;
        }
    }
    return *Stream == WIMFS_MAIN_STREAM ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_SUCCESS;
}

/* The archive is immutable: MAXIMUM_ALLOWED may grant only read/execute
 * rights, even if the archived ACL permits writes. Forced kernel opens
 * must pass the same subject-context checks as user opens. */
static NTSTATUS CheckOpenAccess(WIMFS_DEVICE *Ext, WIM_DIRECTORY_NODE *Node,
                                PIO_STACK_LOCATION Stack, PIRP Irp, PACCESS_MASK Granted)
{
    PIO_SECURITY_CONTEXT Context = Stack->Parameters.Create.SecurityContext;
    PACCESS_STATE State = Context->AccessState;
    PGENERIC_MAPPING Mapping = IoGetFileObjectGenericMapping();
    KPROCESSOR_MODE Mode = (Stack->Flags & SL_FORCE_ACCESS_CHECK) ? UserMode : Irp->RequestorMode;
    const ACCESS_MASK ReadMask = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE | ACCESS_SYSTEM_SECURITY;
    ACCESS_MASK Desired = Context->DesiredAccess, Previous = 0, Actual, Traverse;
    PSECURITY_DESCRIPTOR Sd;
    PPRIVILEGE_SET Privileges = NULL;
    WIM_DIRECTORY_NODE *Parent;
    NTSTATUS Status = STATUS_ACCESS_DENIED;
    *Granted = 0;
    RtlMapGenericMask(&Desired, Mapping);
    if (State) {
        Actual = State->RemainingDesiredAccess;
        RtlMapGenericMask(&Actual, Mapping);
        Desired |= Actual;
        Previous = State->PreviouslyGrantedAccess;
        RtlMapGenericMask(&Previous, Mapping);
    }
    if (Desired & ~(ReadMask | MAXIMUM_ALLOWED)) return STATUS_MEDIA_WRITE_PROTECTED;
    if (!(Desired & MAXIMUM_ALLOWED) && (Previous & ~ReadMask))
        return STATUS_MEDIA_WRITE_PROTECTED;
    Previous &= ReadMask;
    if (Mode == KernelMode && !State) {
        *Granted = (Desired & MAXIMUM_ALLOWED) ?
            ((ReadMask & ~ACCESS_SYSTEM_SECURITY) | (Desired & ACCESS_SYSTEM_SECURITY)) : Desired;
        return STATUS_SUCCESS;
    }
    if (!State) return STATUS_ACCESS_DENIED;
    if (Mode != KernelMode && !(State->Flags & TOKEN_HAS_TRAVERSE_PRIVILEGE)) {
        for (Parent = Node == Node->Parent ? NULL : Node->Parent; Parent;
             Parent = Parent == Parent->Parent ? NULL : Parent->Parent) {
            Sd = WimFsSecurityDescriptor(&Ext->Mount, Parent);
            if (!Sd) return STATUS_FILE_CORRUPT_ERROR;
            if (!SeAccessCheck(Sd, &State->SubjectSecurityContext, FALSE, FILE_TRAVERSE,
                               0, &Privileges, Mapping, Mode, &Traverse, &Status)) {
                if (Privileges) SeFreePrivileges(Privileges);
                return Status;
            }
            if (Privileges) { SeFreePrivileges(Privileges); Privileges = NULL; }
        }
    }
    Sd = WimFsSecurityDescriptor(&Ext->Mount, Node);
    if (!Sd) return STATUS_FILE_CORRUPT_ERROR;
    if (SeAccessCheck(Sd, &State->SubjectSecurityContext, FALSE, Desired, Previous,
                      &Privileges, Mapping, Mode, &Actual, &Status)) {
        Actual &= ReadMask;
        if ((Desired & ~MAXIMUM_ALLOWED & ~Actual) ||
            ((Desired & MAXIMUM_ALLOWED) && !Actual)) Status = STATUS_ACCESS_DENIED;
        else if (Privileges) Status = SeAppendPrivileges(State, Privileges);
        else Status = STATUS_SUCCESS;
        if (NT_SUCCESS(Status)) {
            *Granted = Actual;
            State->PreviouslyGrantedAccess = Actual;
            State->RemainingDesiredAccess &= ~(Actual | MAXIMUM_ALLOWED);
        }
    }
    if (Privileges) SeFreePrivileges(Privileges);
    return Status;
}

/* Security queries are METHOD_NEITHER on this path: pin and map the caller
 * output before invoking the security manager. Never return an archived
 * SACL to a handle that was not granted ACCESS_SYSTEM_SECURITY. */
static NTSTATUS QuerySecurity(WIMFS_DEVICE *Ext, PIRP Irp, PIO_STACK_LOCATION Stack, PULONG Bytes)
{
    PFILE_OBJECT File = Stack->FileObject;
    WIMFS_CCB *Ccb;
    SECURITY_INFORMATION Info = Stack->Parameters.QuerySecurity.SecurityInformation;
    ULONG Length = Stack->Parameters.QuerySecurity.Length, Capacity = Length;
    PSECURITY_DESCRIPTOR Sd, Buffer = NULL;
    SECURITY_DESCRIPTOR_RELATIVE Dummy;
    PMDL Mdl = NULL;
    BOOLEAN Locked = FALSE;
    NTSTATUS Status = STATUS_SUCCESS;
    if (!File || !File->FsContext || !File->FsContext2) return STATUS_INVALID_PARAMETER;
    Ccb = File->FsContext2;
    if (!Info || (Info & ~(OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                           DACL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION)))
        return STATUS_INVALID_PARAMETER;
    if ((Info & ~SACL_SECURITY_INFORMATION) && !(Ccb->Access & READ_CONTROL))
        return STATUS_ACCESS_DENIED;
    if ((Info & SACL_SECURITY_INFORMATION) && !(Ccb->Access & ACCESS_SYSTEM_SECURITY))
        return STATUS_ACCESS_DENIED;
    Sd = WimFsSecurityDescriptor(&Ext->Mount, Ccb->OpenedNode);
    if (!Sd) return STATUS_FILE_CORRUPT_ERROR;
    if (!Length) Buffer = (PSECURITY_DESCRIPTOR)&Dummy;
    else if (Irp->MdlAddress) {
        if (MmGetMdlByteCount(Irp->MdlAddress) < Length) return STATUS_INVALID_USER_BUFFER;
        Buffer = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
    } else if ((Irp->Flags & IRP_BUFFERED_IO) && Irp->AssociatedIrp.SystemBuffer)
        Buffer = Irp->AssociatedIrp.SystemBuffer;
    else if (Irp->UserBuffer) {
        Mdl = IoAllocateMdl(Irp->UserBuffer, Length, FALSE, FALSE, NULL);
        if (!Mdl) return STATUS_INSUFFICIENT_RESOURCES;
        _SEH2_TRY {
            MmProbeAndLockPages(Mdl, Irp->RequestorMode, IoWriteAccess);
            Locked = TRUE;
        } _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
            Status = _SEH2_GetExceptionCode();
        } _SEH2_END;
        if (Locked) Buffer = MmGetSystemAddressForMdlSafe(Mdl, NormalPagePriority);
    } else Status = STATUS_INVALID_USER_BUFFER;
    if (Buffer) {
        Status = SeQuerySecurityDescriptorInfo(&Info, Buffer, &Length, &Sd);
        if (Status == STATUS_BUFFER_TOO_SMALL || Status == STATUS_BUFFER_OVERFLOW)
            *Bytes = Length;
        else if (NT_SUCCESS(Status)) {
            if (Length <= Capacity) *Bytes = Length;
            else Status = STATUS_INTERNAL_ERROR;
        }
    } else if (NT_SUCCESS(Status)) Status = STATUS_INSUFFICIENT_RESOURCES;
    if (Locked) MmUnlockPages(Mdl);
    if (Mdl) IoFreeMdl(Mdl);
    return Status;
}

#include <ntdddisk.h>
extern NTSTATUS WimFsOpenArchive(WIMFS_MOUNT *, ULONG);

typedef struct _WIMFS_PAGING_WORK {
    LIST_ENTRY Link;
    PDEVICE_OBJECT Device;
    PIRP Irp;
    PFILE_OBJECT File;
    WIMFS_FCB *Fcb;
    BOOLEAN Cancelled;
    KEVENT CancelEvent;
} WIMFS_PAGING_WORK;

static KSPIN_LOCK QueueLock;
static LIST_ENTRY PagingQueue, RetiredQueue, DismountQueue;
static KEVENT QueueEvent;
static volatile LONG StopWorkers;
#define WIMFS_PAGING_THREADS 4
#define WIMFS_MAX_PAGING_REQUESTS 128
static volatile LONG PagingOutstanding;
static WIMFS_PAGING_WORK PagingContexts[WIMFS_MAX_PAGING_REQUESTS];
static LIST_ENTRY FreePagingContexts;
static HANDLE PagingHandles[WIMFS_PAGING_THREADS];
static HANDLE ReclaimHandle;
static KEVENT StopEvent;
static PDEVICE_OBJECT ControlDevice;

static NTSTATUS NTAPI LowerReadComplete(PDEVICE_OBJECT Device, PIRP Irp, PVOID Context)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Irp);
    KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* Own the child IRP until completion, including after IoCancelIrp. */
static NTSTATUS ReadReservedDisk(WIMFS_DEVICE *Ext, PVOID Buffer, ULONG Length,
                                 LONGLONG Position, WIMFS_PAGING_WORK *Work)
{
    PDEVICE_OBJECT Disk = Ext->StorageDevice;
    PIRP Child;
    PIO_STACK_LOCATION Stack;
    KEVENT Done;
    PVOID Events[2];
    NTSTATUS Status;
    if (Work && KeReadStateEvent(&Work->CancelEvent)) return STATUS_CANCELLED;
    Child = Ext->ReservedIrp;
    if (!Child || Buffer != Ext->ReadReserve || Length > 65536)
        return STATUS_INVALID_PARAMETER;
    IoReuseIrp(Child, STATUS_NOT_SUPPORTED);
    /* Supply a locked nonpaged buffer for direct I/O, or a system buffer
       for buffered I/O. The caller owns the bounce allocation. */
    if (Disk->Flags & DO_BUFFERED_IO) {
        Child->AssociatedIrp.SystemBuffer = Buffer;
        Child->Flags |= IRP_BUFFERED_IO;
    } else if (Disk->Flags & DO_DIRECT_IO) {
        Child->MdlAddress = Ext->ReservedMdl;
        if (!Child->MdlAddress) return STATUS_INSUFFICIENT_RESOURCES;
        Child->MdlAddress->ByteCount = Length;
    } else Child->UserBuffer = Buffer;
    Child->RequestorMode = KernelMode;
    Child->Flags |= IRP_READ_OPERATION | IRP_NOCACHE;
    Stack = IoGetNextIrpStackLocation(Child);
    Stack->MajorFunction = IRP_MJ_READ;
    Stack->Flags = SL_OVERRIDE_VERIFY_VOLUME;
    Stack->Parameters.Read.Length = Length;
    Stack->Parameters.Read.ByteOffset.QuadPart = Position;
    KeInitializeEvent(&Done, NotificationEvent, FALSE);
    IoSetCompletionRoutine(Child, LowerReadComplete, &Done, TRUE, TRUE, TRUE);
    IoCallDriver(Disk, Child);
    if (Work) {
        Events[0] = &Done;
        Events[1] = &Work->CancelEvent;
        Status = KeWaitForMultipleObjects(2, Events, WaitAny, Executive, KernelMode,
                                          FALSE, NULL, NULL);
        if (Status == STATUS_WAIT_1) {
            IoCancelIrp(Child);
            KeWaitForSingleObject(&Done, Executive, KernelMode, FALSE, NULL);
        }
    } else KeWaitForSingleObject(&Done, Executive, KernelMode, FALSE, NULL);
    Status = Work && KeReadStateEvent(&Work->CancelEvent) ? STATUS_CANCELLED : Child->IoStatus.Status;
    if (NT_SUCCESS(Status) && Child->IoStatus.Information != Length) Status = STATUS_END_OF_FILE;
    Child->MdlAddress = NULL;
    Child->AssociatedIrp.SystemBuffer = NULL;
    Child->UserBuffer = NULL;
    return Status;
}

static NTSTATUS ReadDisk(PDEVICE_OBJECT Disk, PVOID Buffer, ULONG Length, LONGLONG Position)
{
    KEVENT Event;
    IO_STATUS_BLOCK Io;
    LARGE_INTEGER Offset;
    PIRP Request;
    NTSTATUS Status;
    Offset.QuadPart = Position;
    RtlZeroMemory(&Io, sizeof(Io));
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Request = IoBuildSynchronousFsdRequest(IRP_MJ_READ, Disk, Buffer, Length,
                                           &Offset, &Event, &Io);
    if (!Request) return STATUS_INSUFFICIENT_RESOURCES;
    IoGetNextIrpStackLocation(Request)->Flags |= SL_OVERRIDE_VERIFY_VOLUME;
    Status = IoCallDriver(Disk, Request);
    if (Status == STATUS_PENDING) {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = Io.Status;
    }
    if (NT_SUCCESS(Status) && Io.Information != Length) return STATUS_END_OF_FILE;
    return Status;
}

extern NTSTATUS WimFsOpenDiskSource(WIMFS_MOUNT *, ULONG, WIM_READ_AT, void *);

static WIM_READER_STATUS ReadArchive(void *Context, uint64_t Offset, void *Buffer, size_t Length)
{
    WIMFS_DEVICE *Ext = Context;
    ULONG Sector = Ext->Sector;
    PUCHAR Bounce, Out = Buffer;
    NTSTATUS Status = STATUS_SUCCESS;
    if ((Length && !Buffer) || Sector < 512 || Sector > 4096 ||
        (Sector & (Sector - 1)) || Offset > Ext->Mount.Length ||
        Length > Ext->Mount.Length - Offset)
        return WIM_READER_BAD_RESOURCE;
    /* All archive reads are serialized by the volume lock, or mount-private. */
    Bounce = Ext->ReadReserve;
    if (!Bounce) return WIM_READER_OUT_OF_MEMORY;
    while (Length) {
        ULONG Skip = (ULONG)(Offset & (Sector - 1));
        ULONG Copy = (ULONG)min(Length, 65536 - Skip);
        ULONG Read = (Skip + Copy + Sector - 1) & ~(Sector - 1);
        Status = ReadReservedDisk(Ext, Bounce, Read, Offset - Skip, Ext->ActivePaging);
        if (!NT_SUCCESS(Status)) break;
        RtlCopyMemory(Out, Bounce + Skip, Copy);
        Out += Copy;
        Offset += Copy;
        Length -= Copy;
    }
    return NT_SUCCESS(Status) ? WIM_READER_OK : WIM_READER_CORRUPT_DATA;
}

/* Query backing identity before taking the archive mutex; lower I/O may
 * allocate or wait and a concurrent dispatch prevents dismount meanwhile. */
static NTSTATUS QueryStorage(PDEVICE_OBJECT Disk, ULONG Code, PVOID Output, ULONG Size)
{
    KEVENT Event;
    IO_STATUS_BLOCK Io;
    PIRP Request;
    NTSTATUS Status;
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    RtlZeroMemory(&Io, sizeof(Io));
    Request = IoBuildDeviceIoControlRequest(Code, Disk, NULL, 0, Output, Size, FALSE, &Event, &Io);
    if (!Request) return STATUS_INSUFFICIENT_RESOURCES;
    Status = IoCallDriver(Disk, Request);
    if (Status == STATUS_PENDING) {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = Io.Status;
    }
    if (NT_SUCCESS(Status) && Io.Information != Size) return STATUS_INVALID_PARAMETER;
    return Status;
}

/* A locked direct-volume handle may initiate logical dismount, but its
 * live VPB cannot be detached until all I/O-manager references disappear.
 * Hold a device reference on the reclaimer queue. Keep VPB_LOCKED until
 * the final detach so a second mount cannot race the old volume. */
static NTSTATUS RequestDismount(PDEVICE_OBJECT Device, PFILE_OBJECT File)
{
    WIMFS_DEVICE *Ext = Device->DeviceExtension;
    WIMFS_CCB *Ccb;
    KIRQL Irql;
    NTSTATUS Status = STATUS_ACCESS_DENIED;
    if (!File || !File->FsContext || !File->FsContext2) return STATUS_INVALID_PARAMETER;
    Ccb = File->FsContext2;
    KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
    if (Ccb->VolumeOpen && !Ccb->CleanedUp && Ext->LockOwner == File &&
        !Ext->Dismounting && !Ext->CreatesInFlight) {
        if (!Ext->DismountPending) {
            Ext->DismountPending = TRUE;
            InterlockedExchange(&Ext->InvalidVolume, 1);
            Ext->DismountDevice = Device;
            ObReferenceObject(Device);
            KeAcquireSpinLock(&QueueLock, &Irql);
            InsertTailList(&DismountQueue, &Ext->DismountLink);
            KeReleaseSpinLock(&QueueLock, Irql);
        }
        Status = STATUS_SUCCESS;
    }
    KeReleaseMutex(&Ext->Lock, FALSE);
    return Status;
}

static NTSTATUS VerifyVolume(PDEVICE_OBJECT Device)
{
    WIMFS_DEVICE *Ext = Device->DeviceExtension;
    UCHAR Header[208];
    GET_LENGTH_INFORMATION Length;
    ULONG ImageIndex = 1;
    NTSTATUS Status;
    if (!Ext->StorageDevice || !Ext->Mount.Root) return STATUS_WRONG_VOLUME;
    Status = QueryStorage(Ext->StorageDevice, IOCTL_DISK_GET_LENGTH_INFO, &Length, sizeof(Length));
    if (!NT_SUCCESS(Status)) return Status;
    if (Length.Length.QuadPart != (LONGLONG)Ext->Mount.Length) {
        InterlockedExchange(&Ext->InvalidVolume, 1);
        return STATUS_WRONG_VOLUME;
    }
    Status = QueryStorage(Ext->StorageDevice, IOCTL_WIMFS_QUERY_IMAGE, &ImageIndex, sizeof(ImageIndex));
    if (Status == STATUS_INVALID_DEVICE_REQUEST || Status == STATUS_NOT_SUPPORTED) ImageIndex = 1;
    else if (!NT_SUCCESS(Status)) return Status;
    if (ImageIndex != Ext->Mount.ImageIndex) {
        InterlockedExchange(&Ext->InvalidVolume, 1);
        return STATUS_WRONG_VOLUME;
    }
    Status = STATUS_WRONG_VOLUME;
    KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
    if (!Ext->Dismounting && !Ext->DismountPending && Ext->StorageDevice && Ext->Mount.Root &&
        ReadArchive(Ext, 0, Header, sizeof(Header)) == WIM_READER_OK &&
        RtlCompareMemory(Header, Ext->ArchiveHeader, sizeof(Header)) == sizeof(Header)) {
        Status = WimFsVerifyArchive(&Ext->Mount);
        if (NT_SUCCESS(Status)) {
            Ext->StorageDevice->Flags &= ~DO_VERIFY_VOLUME;
            if (Device->Vpb && Device->Vpb->RealDevice)
                Device->Vpb->RealDevice->Flags &= ~DO_VERIFY_VOLUME;
        }
    }
    if (NT_SUCCESS(Status)) InterlockedExchange(&Ext->InvalidVolume, 0);
    else if (Status == STATUS_WRONG_VOLUME || Status == STATUS_FILE_CORRUPT_ERROR)
        InterlockedExchange(&Ext->InvalidVolume, 1);
    KeReleaseMutex(&Ext->Lock, FALSE);
    return Status;
}

static NTSTATUS MountDiskInternal(PDEVICE_OBJECT Control, PIO_STACK_LOCATION Stack)
{
    PDEVICE_OBJECT Disk = Stack->Parameters.MountVolume.DeviceObject, Volume;
    PVPB Vpb = Stack->Parameters.MountVolume.Vpb;
    WIMFS_DEVICE *Ext;
    NTSTATUS Status;
    PUCHAR Header;
    ULONG Sector;
    if (!Disk || !Vpb || !Vpb->RealDevice) return STATUS_INVALID_PARAMETER;
    Sector = Disk->SectorSize ? Disk->SectorSize : 512;
    if (Sector < 512 || Sector > 4096 || (Sector & (Sector - 1)))
        return STATUS_UNRECOGNIZED_VOLUME;
    Header = ExAllocatePoolWithTag(NonPagedPool, Sector, WIMFS_FCB_TAG);
    if (!Header) return STATUS_INSUFFICIENT_RESOURCES;
    Status = ReadDisk(Disk, Header, Sector, 0);
    if (NT_SUCCESS(Status) && RtlCompareMemory(Header, "MSWIM\0\0\0", 8) != 8)
        Status = STATUS_UNRECOGNIZED_VOLUME;
    ExFreePoolWithTag(Header, WIMFS_FCB_TAG);
    if (!NT_SUCCESS(Status)) return Status;
    {
        KEVENT Event;
        IO_STATUS_BLOCK Io;
        GET_LENGTH_INFORMATION Length;
        PIRP Request;
        ULONG ImageIndex = 1, Selected = 0;
        KIRQL Irql;
        KeInitializeEvent(&Event, NotificationEvent, FALSE);
        RtlZeroMemory(&Length, sizeof(Length));
        RtlZeroMemory(&Io, sizeof(Io));
        Request = IoBuildDeviceIoControlRequest(IOCTL_DISK_GET_LENGTH_INFO,
            Disk, NULL, 0, &Length, sizeof(Length), FALSE, &Event, &Io);
        if (!Request) return STATUS_INSUFFICIENT_RESOURCES;
        Status = IoCallDriver(Disk, Request);
        if (Status == STATUS_PENDING) {
            KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
            Status = Io.Status;
        }
        if (!NT_SUCCESS(Status)) return Status;
        if (Io.Information != sizeof(Length) || Length.Length.QuadPart < Sector ||
            Length.Length.QuadPart > 1024LL * 1024 * 1024 ||
            (Length.Length.QuadPart & (Sector - 1)))
            return STATUS_UNRECOGNIZED_VOLUME;
        KeClearEvent(&Event);
        RtlZeroMemory(&Io, sizeof(Io));
        Request = IoBuildDeviceIoControlRequest(IOCTL_WIMFS_QUERY_IMAGE,
            Disk, NULL, 0, &Selected, sizeof(Selected), FALSE, &Event, &Io);
        if (!Request) return STATUS_INSUFFICIENT_RESOURCES;
        Status = IoCallDriver(Disk, Request);
        if (Status == STATUS_PENDING) {
            KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
            Status = Io.Status;
        }
        if (NT_SUCCESS(Status)) {
            if (Io.Information != sizeof(Selected) || !Selected)
                return STATUS_INVALID_PARAMETER;
            ImageIndex = Selected;
        } else if (Status != STATUS_INVALID_DEVICE_REQUEST && Status != STATUS_NOT_SUPPORTED)
            return Status;
        Status = IoCreateDevice(Control->DriverObject, sizeof(WIMFS_DEVICE),
            NULL, FILE_DEVICE_DISK_FILE_SYSTEM, FILE_READ_ONLY_DEVICE, FALSE, &Volume);
        if (!NT_SUCCESS(Status)) return Status;
        Ext = Volume->DeviceExtension;
        RtlZeroMemory(Ext, sizeof(*Ext));
        KeInitializeMutex(&Ext->Lock, 0);
        KeInitializeSpinLock(&Ext->AdmissionLock);
        InitializeListHead(&Ext->Files);

        Ext->Mount.Length = (SIZE_T)Length.Length.QuadPart;
        Ext->StorageDevice = Disk;
        Ext->RealDevice = Vpb->RealDevice;
        Ext->Sector = Sector;
        ObReferenceObject(Disk);
        ObReferenceObject(Ext->RealDevice);
        Ext->ReadReserve = ExAllocatePoolWithTag(NonPagedPool, 65536, WIMFS_FCB_TAG);
        if (!Ext->ReadReserve) { Status = STATUS_INSUFFICIENT_RESOURCES; goto Failed; }
        Ext->ReservedIrp = IoAllocateIrp(Disk->StackSize, FALSE);
        if (!Ext->ReservedIrp) { Status = STATUS_INSUFFICIENT_RESOURCES; goto Failed; }
        if ((Disk->Flags & DO_DIRECT_IO) && !(Disk->Flags & DO_BUFFERED_IO)) {
            Ext->ReservedMdl = IoAllocateMdl(Ext->ReadReserve, 65536, FALSE, FALSE, NULL);
            if (!Ext->ReservedMdl) { Status = STATUS_INSUFFICIENT_RESOURCES; goto Failed; }
            MmBuildMdlForNonPagedPool(Ext->ReservedMdl);
        }
        if (ReadArchive(Ext, 0, Ext->ArchiveHeader, sizeof(Ext->ArchiveHeader)) != WIM_READER_OK) {
            Status = STATUS_UNRECOGNIZED_VOLUME;
            goto Failed;
        }
        Status = WimFsOpenDiskSource(&Ext->Mount, ImageIndex, ReadArchive, Ext);
        if (!NT_SUCCESS(Status)) goto Failed;
        Volume->StackSize = Disk->StackSize + 1;
        Volume->Flags |= DO_DIRECT_IO;
        Volume->AlignmentRequirement = Disk->AlignmentRequirement;
        Volume->SectorSize = Sector;
        IoAcquireVpbSpinLock(&Irql);
        if (Ext->RealDevice->Vpb != Vpb || Vpb->RealDevice != Ext->RealDevice ||
            Vpb->DeviceObject || (Vpb->Flags & VPB_MOUNTED)) {
            IoReleaseVpbSpinLock(Irql);
            Status = STATUS_DEVICE_BUSY;
            goto Failed;
        }
        Volume->Vpb = Vpb;
        Vpb->DeviceObject = Volume;
        Vpb->Flags |= VPB_MOUNTED;
        /* WIM GUID is at byte 24 of the fixed header. Fold its four words
         * into a deterministic volume serial without exposing kernel pointers. */
        {
            ULONG GuidWords[4];
            RtlCopyMemory(GuidWords, Ext->ArchiveHeader + 24, sizeof(GuidWords));
            Vpb->SerialNumber = GuidWords[0] ^ GuidWords[1] ^ GuidWords[2] ^ GuidWords[3] ^ ImageIndex;
        }
        Vpb->VolumeLabelLength = 6 * sizeof(WCHAR);
        RtlCopyMemory(Vpb->VolumeLabel, L"WIMVOL", Vpb->VolumeLabelLength);
        IoReleaseVpbSpinLock(Irql);
        Volume->Flags &= ~DO_DEVICE_INITIALIZING;
        return STATUS_SUCCESS;
Failed:
        WimFsUnmountArchive(&Ext->Mount);
        if (Ext->ReservedMdl) IoFreeMdl(Ext->ReservedMdl);
        if (Ext->ReservedIrp) IoFreeIrp(Ext->ReservedIrp);
        if (Ext->ReadReserve) ExFreePoolWithTag(Ext->ReadReserve, WIMFS_FCB_TAG);
        ObDereferenceObject(Ext->RealDevice);
        ObDereferenceObject(Disk);
        IoDeleteDevice(Volume);
        return Status;
    }
}

static NTSTATUS MountDisk(PDEVICE_OBJECT Control, PIO_STACK_LOCATION Stack)
{
    NTSTATUS Status;
    if (!ExAcquireRundownProtection(&MountRundown))
        return STATUS_DEVICE_NOT_READY;
    Status = MountDiskInternal(Control, Stack);
    ExReleaseRundownProtection(&MountRundown);
    return Status;
}

/* Cancellation records intent; the worker owns completion and storage. */
static VOID NTAPI CancelPaging(PDEVICE_OBJECT Device, PIRP Irp)
{
    WIMFS_PAGING_WORK *Work = Irp->Tail.Overlay.DriverContext[0];
    UNREFERENCED_PARAMETER(Device);
    if (Work) {
        Work->Cancelled = TRUE;
        KeSetEvent(&Work->CancelEvent, IO_NO_INCREMENT, FALSE);
    }
    IoReleaseCancelSpinLock(Irp->CancelIrql);
}

static VOID NTAPI PagingWorker(PDEVICE_OBJECT Device, PVOID Context)
{
    WIMFS_PAGING_WORK *Work = Context;
    PIRP Irp = Work->Irp;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    WIMFS_DEVICE *Ext = Device->DeviceExtension;
    WIMFS_FCB *Fcb = Work->Fcb;
    ULONG Length = Stack->Parameters.Read.Length, Bytes = 0;
    LONGLONG Offset = Stack->Parameters.Read.ByteOffset.QuadPart;
    PVOID Buffer = Irp->MdlAddress ?
        MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority) : NULL;
    NTSTATUS Status = STATUS_INVALID_PARAMETER;
    KIRQL CancelIrql;
    BOOLEAN Cancelled;
    IoAcquireCancelSpinLock(&CancelIrql);
    Cancelled = Work->Cancelled || Irp->Cancel;
    IoReleaseCancelSpinLock(CancelIrql);
    if (Cancelled) Status = STATUS_CANCELLED;
    else if (Fcb && Offset >= 0 && !Fcb->IsDirectory && (Buffer || !Length)) {
        KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
        if (InterlockedCompareExchange(&Ext->InvalidVolume, 0, 0)) Status = STATUS_WRONG_VOLUME;
        else if (!Length) Status = STATUS_SUCCESS;
        else if (Offset >= Fcb->Header.FileSize.QuadPart) Status = STATUS_END_OF_FILE;
        else {
            Ext->ActivePaging = Work;
            Status = WimFsReadStream(&Ext->Mount, Fcb->Node, Fcb->Stream, Offset, Buffer, Length, &Bytes);
            Ext->ActivePaging = NULL;
        }
        KeReleaseMutex(&Ext->Lock, FALSE);
        if (NT_SUCCESS(Status) && Bytes < Length) {
            RtlZeroMemory((PUCHAR)Buffer + Bytes, Length - Bytes);
            Bytes = Length;
        }
    }
    /* Cancellation and completion linearize under the same spin lock.
     * Active lower-device reads are allowed to finish before completion. */
    IoAcquireCancelSpinLock(&CancelIrql);
    IoSetCancelRoutine(Irp, NULL);
    Cancelled = Work->Cancelled || Irp->Cancel;
    Irp->Tail.Overlay.DriverContext[0] = NULL;
    IoReleaseCancelSpinLock(CancelIrql);
    if (Cancelled) {
        Status = STATUS_CANCELLED;
        Bytes = 0;
    }
    Complete(Irp, Status, NT_SUCCESS(Status) ? Bytes : 0);
    InterlockedDecrement(&Fcb->PagingRequests);
    ObDereferenceObject(Work->File);
    ObDereferenceObject(Work->Device);
    KeAcquireSpinLock(&QueueLock, &CancelIrql);
    InsertTailList(&FreePagingContexts, &Work->Link);
    InterlockedDecrement(&PagingOutstanding);
    KeReleaseSpinLock(&QueueLock, CancelIrql);
}

static NTSTATUS QueuePagingRead(PDEVICE_OBJECT Device, PIRP Irp, PFILE_OBJECT File)
{
    WIMFS_PAGING_WORK *Work;
    KIRQL CancelIrql;
    if (!File || !File->FsContext || !Irp->MdlAddress)
        return Complete(Irp, STATUS_INVALID_PARAMETER, 0);
    if (((WIMFS_FCB *)File->FsContext)->Node->ReparseTag)
        return Complete(Irp, STATUS_IO_REPARSE_TAG_NOT_HANDLED, 0);
    if (MmGetMdlByteCount(Irp->MdlAddress) < IoGetCurrentIrpStackLocation(Irp)->Parameters.Read.Length)
        return Complete(Irp, STATUS_INVALID_USER_BUFFER, 0);
    KeAcquireSpinLock(&QueueLock, &CancelIrql);
    if (StopWorkers || IsListEmpty(&FreePagingContexts)) {
        KeReleaseSpinLock(&QueueLock, CancelIrql);
        return Complete(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    }
    Work = CONTAINING_RECORD(RemoveHeadList(&FreePagingContexts), WIMFS_PAGING_WORK, Link);
    InterlockedIncrement(&PagingOutstanding);
    KeReleaseSpinLock(&QueueLock, CancelIrql);
    RtlZeroMemory(Work, sizeof(*Work));
    Work->Device = Device;
    ObReferenceObject(Device);
    KeInitializeEvent(&Work->CancelEvent, NotificationEvent, FALSE);
    Work->Irp = Irp;
    Work->File = File;
    Work->Fcb = File->FsContext;
    ObReferenceObject(File);
    InterlockedIncrement(&Work->Fcb->PagingRequests);
    Work->Cancelled = FALSE;
    IoMarkIrpPending(Irp);
    IoAcquireCancelSpinLock(&CancelIrql);
    Irp->Tail.Overlay.DriverContext[0] = Work;
    if (Irp->Cancel) {
        Work->Cancelled = TRUE;
        KeSetEvent(&Work->CancelEvent, IO_NO_INCREMENT, FALSE);
    }
    else IoSetCancelRoutine(Irp, CancelPaging);
    IoReleaseCancelSpinLock(CancelIrql);
    KeAcquireSpinLock(&QueueLock, &CancelIrql);
    InsertTailList(&PagingQueue, &Work->Link);
    KeSetEvent(&QueueEvent, IO_NO_INCREMENT, FALSE);
    KeReleaseSpinLock(&QueueLock, CancelIrql);
    return STATUS_PENDING;
}

/* Boot filesystem is resident; these system threads live until shutdown. */
static VOID NTAPI PagingThread(PVOID Context)
{
    KIRQL Irql;
    WIMFS_PAGING_WORK *Work;
    UNREFERENCED_PARAMETER(Context);
    for (;;) {
        KeWaitForSingleObject(&QueueEvent, Executive, KernelMode, FALSE, NULL);
        KeAcquireSpinLock(&QueueLock, &Irql);
        if (IsListEmpty(&PagingQueue)) {
            if (InterlockedCompareExchange(&StopWorkers, 0, 0)) {
                KeReleaseSpinLock(&QueueLock, Irql);
                PsTerminateSystemThread(STATUS_SUCCESS);
            }
            KeClearEvent(&QueueEvent);
            KeReleaseSpinLock(&QueueLock, Irql);
            continue;
        }
        Work = CONTAINING_RECORD(RemoveHeadList(&PagingQueue), WIMFS_PAGING_WORK, Link);
        KeReleaseSpinLock(&QueueLock, Irql);
        PagingWorker(Work->Device, Work);
    }
}

static VOID NTAPI ReclaimThread(PVOID Context)
{
    LARGE_INTEGER Interval;
    KIRQL Irql;
    PLIST_ENTRY Entry, Next;
    WIMFS_CCB *Ccb;
    PDEVICE_OBJECT Device;
    WIMFS_DEVICE *Ext;
    LIST_ENTRY Pending;
    UNREFERENCED_PARAMETER(Context);
    Interval.QuadPart = -10000000LL;
    for (;;) {
        if (KeWaitForSingleObject(&StopEvent, Executive, KernelMode, FALSE, &Interval)
            == STATUS_SUCCESS) PsTerminateSystemThread(STATUS_SUCCESS);
        for (;;) {
            Ccb = NULL;
            KeAcquireSpinLock(&QueueLock, &Irql);
            for (Entry = RetiredQueue.Flink; Entry != &RetiredQueue; Entry = Next) {
                Next = Entry->Flink;
                Ccb = CONTAINING_RECORD(Entry, WIMFS_CCB, RetiredLink);
                if (KeReadStateEvent(&Ccb->CacheEvent.Event)) {
                    RemoveEntryList(Entry);
                    break;
                }
                Ccb = NULL;
            }
            KeReleaseSpinLock(&QueueLock, Irql);
            if (!Ccb) break;
            Device = Ccb->RetiredDevice;
            Ext = Device->DeviceExtension;
            ExFreePoolWithTag(Ccb, WIMFS_CCB_TAG);
            InterlockedDecrement(&Ext->RetiredCount);
            ObDereferenceObject(Device);
        }
        /* Take a snapshot so a busy VPB is retried once per interval,
         * not in a tight loop. No queue spin lock is held during teardown. */
        InitializeListHead(&Pending);
        KeAcquireSpinLock(&QueueLock, &Irql);
        while (!IsListEmpty(&DismountQueue))
            InsertTailList(&Pending, RemoveHeadList(&DismountQueue));
        KeReleaseSpinLock(&QueueLock, Irql);
        while (!IsListEmpty(&Pending)) {
            Ext = CONTAINING_RECORD(RemoveHeadList(&Pending), WIMFS_DEVICE, DismountLink);
            Device = Ext->DismountDevice;
            if (NT_SUCCESS(DismountVolume(Device, TRUE))) ObDereferenceObject(Device);
            else {
                KeAcquireSpinLock(&QueueLock, &Irql);
                InsertTailList(&DismountQueue, &Ext->DismountLink);
                KeReleaseSpinLock(&QueueLock, Irql);
            }
        }
    }
}

/* Directory control uses neither I/O on NT. Lock the caller's buffer
 * before taking the per-handle enumeration mutex. The immutable tree needs
 * no volume lock, so matching and allocations cannot block archive paging. */
static NTSTATUS QueryDirectory(PIRP Irp,
                               PIO_STACK_LOCATION Stack, PULONG Bytes)
{
    PFILE_OBJECT File = Stack->FileObject;
    WIMFS_CCB *Ccb;
    WIM_DIRECTORY_NODE *Node, *Child;
    FILE_INFORMATION_CLASS Class = Stack->Parameters.QueryDirectory.FileInformationClass;
    ULONG Capacity = Stack->Parameters.QueryDirectory.Length;
    ULONG Prefix, Needed, Start, Used = 0, Previous = 0, Copy;
    SIZE_T Index;
    PUCHAR Buffer = NULL;
    PMDL Mdl = NULL;
    BOOLEAN Locked = FALSE, Initial;
    NTSTATUS Status = STATUS_SUCCESS;
    UNICODE_STRING Name, Any = RTL_CONSTANT_STRING(L"*");
    PUNICODE_STRING Pattern = Stack->Parameters.QueryDirectory.FileName;
    WCHAR Wide[256];

    if (!File || !File->FsContext || !File->FsContext2) return STATUS_INVALID_PARAMETER;
    Ccb = File->FsContext2;
    Node = Ccb->OpenedNode;
    if (Irp->RequestorMode != KernelMode && !(Ccb->Access & FILE_LIST_DIRECTORY))
        return STATUS_ACCESS_DENIED;
    if (Node->ReparseTag) return STATUS_IO_REPARSE_TAG_NOT_HANDLED;
    if (!((WIMFS_FCB *)File->FsContext)->IsDirectory) return STATUS_NOT_A_DIRECTORY;
    switch (Class) {
    case FileNamesInformation: Prefix = FIELD_OFFSET(FILE_NAMES_INFORMATION, FileName); break;
    case FileDirectoryInformation: Prefix = FIELD_OFFSET(FILE_DIRECTORY_INFORMATION, FileName); break;
    case FileFullDirectoryInformation: Prefix = FIELD_OFFSET(FILE_FULL_DIR_INFORMATION, FileName); break;
    case FileBothDirectoryInformation: Prefix = FIELD_OFFSET(FILE_BOTH_DIR_INFORMATION, FileName); break;
    case FileIdFullDirectoryInformation: Prefix = FIELD_OFFSET(FILE_ID_FULL_DIR_INFORMATION, FileName); break;
    case FileIdBothDirectoryInformation: Prefix = FIELD_OFFSET(FILE_ID_BOTH_DIR_INFORMATION, FileName); break;
    default: return STATUS_INVALID_INFO_CLASS;
    }
    if (Capacity < Prefix) return STATUS_INFO_LENGTH_MISMATCH;
    if (Irp->MdlAddress) {
        if (MmGetMdlByteCount(Irp->MdlAddress) < Capacity) return STATUS_INVALID_USER_BUFFER;
        Buffer = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
    } else if (Irp->AssociatedIrp.SystemBuffer) {
        Buffer = Irp->AssociatedIrp.SystemBuffer;
    } else if (Irp->UserBuffer) {
        Mdl = IoAllocateMdl(Irp->UserBuffer, Capacity, FALSE, FALSE, NULL);
        if (!Mdl) return STATUS_INSUFFICIENT_RESOURCES;
        _SEH2_TRY {
            MmProbeAndLockPages(Mdl, Irp->RequestorMode, IoWriteAccess);
            Locked = TRUE;
        } _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
            Status = _SEH2_GetExceptionCode();
        } _SEH2_END;
        if (Locked) Buffer = MmGetSystemAddressForMdlSafe(Mdl, NormalPagePriority);
    } else return STATUS_INVALID_USER_BUFFER;
    if (!Buffer) {
        if (NT_SUCCESS(Status)) Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }
    KeWaitForSingleObject(&Ccb->DirectoryLock, Executive, KernelMode, FALSE, NULL);
    Initial = !Ccb->SearchInitialized;
    if (Initial) {
        if (!Pattern || !Pattern->Length) Pattern = &Any;
        if ((Pattern->Length & 1) || !Pattern->Buffer) {
            Status = STATUS_INVALID_PARAMETER;
            goto Unlock;
        }
        Status = RtlUpcaseUnicodeString(&Ccb->SearchPattern, Pattern, TRUE);
        if (!NT_SUCCESS(Status)) goto Unlock;
        Ccb->SearchInitialized = TRUE;
    }
    Index = Ccb->DirectoryIndex;
    if (Stack->Flags & SL_RESTART_SCAN) Index = 0;
    if (Stack->Flags & SL_INDEX_SPECIFIED) Index = Stack->Parameters.QueryDirectory.FileIndex;
    while (Index < Node->ChildCount) {
        BOOLEAN Match = FALSE;
        Child = Node->Children[Index];
        if (!DecodeName(Child->Name, Wide, &Name)) {
            Status = STATUS_FILE_CORRUPT_ERROR;
            break;
        }
        /* FsRtl requires an uppercase expression for case-insensitive matching
         * and can raise on temporary allocation failure. */
        _SEH2_TRY {
            Match = FsRtlIsNameInExpression(&Ccb->SearchPattern, &Name, TRUE, NULL);
        } _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
            Status = _SEH2_GetExceptionCode();
        } _SEH2_END;
        if (!NT_SUCCESS(Status)) break;
        if (!Match) { ++Index; continue; }
        Needed = Prefix + Name.Length;
        /* Align record starts without consuming padding after the last one. */
        if (Used > MAXULONG - 7) break;
        Start = (Used + 7) & ~7UL;
        if (Start > Capacity || Needed > Capacity - Start) {
            if (Used) break;
            /* The fixed portion plus a truncated name is returned on overflow.
             * Keep the cursor at this entry so a larger buffer can retry it. */
            Copy = (Capacity - Prefix) & ~1UL;
            Status = STATUS_BUFFER_OVERFLOW;
        } else Copy = Name.Length;
        RtlZeroMemory(Buffer + Used, Start - Used + Prefix + Copy);
        if (Used) *(PULONG)(Buffer + Previous) = Start - Previous;
        if (Class == FileNamesInformation) {
            PFILE_NAMES_INFORMATION Info = (PFILE_NAMES_INFORMATION)(Buffer + Start);
            Info->FileIndex = (ULONG)Index;
            Info->FileNameLength = Name.Length;
        } else {
            /* These WDK layouts have an identical fixed directory prefix. */
            PFILE_DIRECTORY_INFORMATION Info = (PFILE_DIRECTORY_INFORMATION)(Buffer + Start);
            Info->FileIndex = (ULONG)Index;
            Info->CreationTime.QuadPart = Child->CreationTime;
            Info->LastAccessTime.QuadPart = Child->LastAccessTime;
            Info->LastWriteTime.QuadPart = Child->LastWriteTime;
            Info->ChangeTime = Info->LastWriteTime;
            Info->EndOfFile.QuadPart = Child->MainStreamSize;
            Info->AllocationSize = Info->EndOfFile;
            Info->FileAttributes = Child->Attributes | FILE_ATTRIBUTE_READONLY;
            Info->FileNameLength = Name.Length;
            /* For reparse entries the EaSize slot carries the reparse tag
             * in the directory-information classes that have that field. */
            if (Class == FileIdFullDirectoryInformation) {
                ((PFILE_ID_FULL_DIR_INFORMATION)Info)->FileId.QuadPart = Child->Identity->MetadataOffset;
                ((PFILE_ID_FULL_DIR_INFORMATION)Info)->EaSize = Child->ReparseTag;
            } else if (Class == FileIdBothDirectoryInformation) {
                ((PFILE_ID_BOTH_DIR_INFORMATION)Info)->FileId.QuadPart = Child->Identity->MetadataOffset;
                ((PFILE_ID_BOTH_DIR_INFORMATION)Info)->EaSize = Child->ReparseTag;
            } else if (Class == FileFullDirectoryInformation)
                ((PFILE_FULL_DIR_INFORMATION)Info)->EaSize = Child->ReparseTag;
            else if (Class == FileBothDirectoryInformation)
                ((PFILE_BOTH_DIR_INFORMATION)Info)->EaSize = Child->ReparseTag;
            /* Short-name and ordinary EA information are not exposed. */
        }
        RtlCopyMemory(Buffer + Start + Prefix, Name.Buffer, Copy);
        Previous = Start;
        Used = Start + Prefix + Copy;
        if (Status == STATUS_BUFFER_OVERFLOW) break;
        ++Index;
        if (Stack->Flags & SL_RETURN_SINGLE_ENTRY) break;
    }
    Ccb->DirectoryIndex = Index;
    if (Used && Status != STATUS_BUFFER_OVERFLOW) Status = STATUS_SUCCESS;
    else if (!Used && NT_SUCCESS(Status))
        Status = Initial ? STATUS_NO_SUCH_FILE : STATUS_NO_MORE_FILES;
    *Bytes = Used;
Unlock:
    KeReleaseMutex(&Ccb->DirectoryLock, FALSE);
Exit:
    if (Locked) MmUnlockPages(Mdl);
    if (Mdl) IoFreeMdl(Mdl);
    return Status;
}

static NTSTATUS QueryStreams(WIMFS_FCB *Fcb, PVOID Buffer, ULONG Capacity, PULONG Bytes)
{
    WIM_DIRECTORY_NODE *Node = Fcb->Node;
    const ULONG Prefix = FIELD_OFFSET(FILE_STREAM_INFORMATION, StreamName);
    SIZE_T I = 0, Stream;
    ULONG Start, Needed, Previous = 0, Used = 0, NameLength;
    WCHAR Wide[262];
    UNICODE_STRING Name;
    PFILE_STREAM_INFORMATION Info;
    *Bytes = 0;
    if (Capacity < Prefix) return STATUS_INFO_LENGTH_MISMATCH;
    /* Directories have no unnamed $DATA stream, but may carry named data. */
    if (!Node->IsDirectory) I = WIMFS_MAIN_STREAM;
    while (I == WIMFS_MAIN_STREAM || I < Node->NamedStreamCount) {
        Stream = I;
        if (Stream == WIMFS_MAIN_STREAM) Name.Length = 0;
        else if (!GetStreamName(&Node->NamedStreams[Stream], Wide, &Name))
            return STATUS_FILE_CORRUPT_ERROR;
        NameLength = Name.Length + 7 * sizeof(WCHAR);
        Needed = Prefix + NameLength;
        if (Used > MAXULONG - 7) break;
        Start = (Used + 7) & ~7UL;
        if (Start > Capacity || Needed > Capacity - Start) break;
        RtlZeroMemory((PUCHAR)Buffer + Used, Start - Used + Needed);
        if (Used) ((PFILE_STREAM_INFORMATION)((PUCHAR)Buffer + Previous))->NextEntryOffset = Start - Previous;
        Info = (PFILE_STREAM_INFORMATION)((PUCHAR)Buffer + Start);
        Info->StreamNameLength = NameLength;
        Info->StreamSize.QuadPart = StreamLength(Node, Stream);
        Info->StreamAllocationSize = Info->StreamSize;
        Info->StreamName[0] = L':';
        if (Name.Length) RtlCopyMemory(Info->StreamName + 1, Name.Buffer, Name.Length);
        RtlCopyMemory(Info->StreamName + 1 + Name.Length / sizeof(WCHAR), L":$DATA", 6 * sizeof(WCHAR));
        Previous = Start;
        Used = Start + Needed;
        I = I == WIMFS_MAIN_STREAM ? 0 : I + 1;
    }
    *Bytes = Used;
    return I != WIMFS_MAIN_STREAM && I >= Node->NamedStreamCount ? STATUS_SUCCESS : STATUS_BUFFER_OVERFLOW;
}

static NTSTATUS NTAPI DispatchInternal(PDEVICE_OBJECT Device, PIRP Irp)
{
    WIMFS_DEVICE *Ext = Device->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PFILE_OBJECT File = Stack->FileObject;
    WIM_DIRECTORY_NODE *Node;
    NTSTATUS Status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG Bytes = 0;
    PVOID Buffer;
    if ((Stack->MajorFunction == IRP_MJ_CREATE || Stack->MajorFunction == IRP_MJ_READ ||
         Stack->MajorFunction == IRP_MJ_QUERY_INFORMATION || Stack->MajorFunction == IRP_MJ_QUERY_SECURITY ||
         Stack->MajorFunction == IRP_MJ_QUERY_VOLUME_INFORMATION ||
         Stack->MajorFunction == IRP_MJ_DIRECTORY_CONTROL) &&
        InterlockedCompareExchange(&Ext->InvalidVolume, 0, 0))
        return Complete(Irp, STATUS_WRONG_VOLUME, 0);
    if (Stack->MajorFunction == IRP_MJ_READ && (Irp->Flags & IRP_PAGING_IO))
        return QueuePagingRead(Device, Irp, File);
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return Complete(Irp, STATUS_INVALID_DEVICE_STATE, 0);
    switch (Stack->MajorFunction) {
    case IRP_MJ_CREATE:
    {
        SIZE_T Stream;
        ACCESS_MASK Granted;
        BOOLEAN IsDirectory, VolumeOpen;
        if (Ext->ControlDevice) return Complete(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
        if (!File || !Stack->Parameters.Create.SecurityContext)
            return Complete(Irp, STATUS_INVALID_PARAMETER, 0);
        if ((Stack->Parameters.Create.Options >> 24) != FILE_OPEN ||
            (Stack->Parameters.Create.Options & FILE_DELETE_ON_CLOSE) ||
            (Stack->Parameters.Create.SecurityContext->DesiredAccess &
             (FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA |
              FILE_WRITE_ATTRIBUTES | DELETE | WRITE_DAC | WRITE_OWNER)))
            return Complete(Irp, STATUS_MEDIA_WRITE_PROTECTED, 0);
        KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
        if (Ext->Dismounting || !Ext->Mount.Root || Ext->LockOwner) {
            KeReleaseMutex(&Ext->Lock, FALSE);
            return Complete(Irp, STATUS_DEVICE_NOT_READY, 0);
        }
        ++Ext->CreatesInFlight;
        KeReleaseMutex(&Ext->Lock, FALSE);
        VolumeOpen = !File->RelatedFileObject && !File->FileName.Length &&
            !(Stack->Parameters.Create.Options & FILE_OPEN_BY_FILE_ID);
        Status = ResolveCreate(Ext, File, Stack->Parameters.Create.Options, &Node, &Stream, Stack, Irp);
        if (NT_SUCCESS(Status)) {
            IsDirectory = Stream == WIMFS_MAIN_STREAM && Node->IsDirectory;
            if (IsDirectory && !VolumeOpen && (Stack->Parameters.Create.Options & FILE_NON_DIRECTORY_FILE))
                Status = STATUS_FILE_IS_A_DIRECTORY;
            else if (!IsDirectory && (Stack->Parameters.Create.Options & FILE_DIRECTORY_FILE))
                Status = STATUS_NOT_A_DIRECTORY;
            else {
                Status = CheckOpenAccess(Ext, Node, Stack, Irp, &Granted);
                if (NT_SUCCESS(Status))
                    Status = AttachFile(Ext, File, Node, Stream, Granted,
                        Stack->Parameters.Create.ShareAccess,
                        Stack->Parameters.Create.Options & 0x00ffffff, VolumeOpen);
                if (NT_SUCCESS(Status)) Bytes = FILE_OPENED;
            }
        }
        KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
        --Ext->CreatesInFlight;
        KeReleaseMutex(&Ext->Lock, FALSE);
        break;
    }
    case IRP_MJ_READ:
        if (!File || !File->FsContext || Stack->Parameters.Read.ByteOffset.QuadPart < 0)
            return Complete(Irp, STATUS_INVALID_PARAMETER, 0);
        if (Irp->MdlAddress && MmGetMdlByteCount(Irp->MdlAddress) < Stack->Parameters.Read.Length)
            return Complete(Irp, STATUS_INVALID_USER_BUFFER, 0);
        Buffer = Irp->MdlAddress ? MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority)
                                 : Irp->AssociatedIrp.SystemBuffer;
        if (!Buffer && Stack->Parameters.Read.Length)
            return Complete(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);
        {
            WIMFS_FCB *Fcb = File->FsContext;
            WIMFS_CCB *Ccb = File->FsContext2;
            LARGE_INTEGER Offset = Stack->Parameters.Read.ByteOffset;
            ULONG Length = Stack->Parameters.Read.Length;
            IO_STATUS_BLOCK Io;
            if (Fcb->Node->ReparseTag)
                return Complete(Irp, STATUS_IO_REPARSE_TAG_NOT_HANDLED, 0);
            if (Irp->RequestorMode != KernelMode && (!Ccb || !(Ccb->Access & FILE_READ_DATA)))
                return Complete(Irp, STATUS_ACCESS_DENIED, 0);
            if (Fcb->IsDirectory)
                return Complete(Irp, STATUS_FILE_IS_A_DIRECTORY, 0);
            if (!Length) return Complete(Irp, STATUS_SUCCESS, 0);
            if (Offset.QuadPart >= Fcb->Header.FileSize.QuadPart)
                return Complete(Irp, STATUS_END_OF_FILE, 0);
            if (!(Irp->Flags & IRP_PAGING_IO) &&
                Length > Fcb->Header.FileSize.QuadPart - Offset.QuadPart)
                Length = (ULONG)(Fcb->Header.FileSize.QuadPart - Offset.QuadPart);

            /* Random-access handles (including PE registry hive reads) do
             * not need a second cache on top of the WIM resource cache.
             * Preserve buffered caller semantics without creating a Cc
             * section or recursively issuing paging I/O for these reads.
             * Image sections and ordinary cached handles are unaffected. */
            if (!(Irp->Flags & (IRP_NOCACHE | IRP_PAGING_IO)) && Ccb &&
                !(File->Flags & (FO_NO_INTERMEDIATE_BUFFERING | FO_RANDOM_ACCESS))) {
                KeEnterCriticalRegion();
                ExAcquireResourceExclusiveLite(&Fcb->Resource, TRUE);
                Status = STATUS_SUCCESS;
                _SEH2_TRY {
                    if (Ccb->CleanedUp) {
                        Status = STATUS_FILE_CLOSED;
                    } else if (!Ccb->CacheInitialized) {
                        CcInitializeCacheMap(File, (PCC_FILE_SIZES)&Fcb->Header.AllocationSize,
                                             FALSE, &CacheCallbacks, Fcb);
                        Ccb->CacheInitialized = TRUE;
                    }
                } _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
                    Status = _SEH2_GetExceptionCode();
                } _SEH2_END;
                ExReleaseResourceLite(&Fcb->Resource);
                KeLeaveCriticalRegion();
                if (NT_SUCCESS(Status)) {
                    _SEH2_TRY {
                        if (CcCopyRead(File, &Offset, Length, TRUE, Buffer, &Io)) {
                            Status = Io.Status;
                            Bytes = (ULONG)Io.Information;
                        } else Status = STATUS_CANT_WAIT;
                    } _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
                        Status = _SEH2_GetExceptionCode();
                    } _SEH2_END;
                }
            } else {
                KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
                if (InterlockedCompareExchange(&Ext->InvalidVolume, 0, 0)) Status = STATUS_WRONG_VOLUME;
                else Status = WimFsReadStream(&Ext->Mount, Fcb->Node, Fcb->Stream, Offset.QuadPart,
                                              Buffer, Length, &Bytes);
                KeReleaseMutex(&Ext->Lock, FALSE);
                /* Paging reads may include the zero-filled tail of the last page. */
                if (NT_SUCCESS(Status) && (Irp->Flags & IRP_PAGING_IO) && Bytes < Length) {
                    RtlZeroMemory((PUCHAR)Buffer + Bytes, Length - Bytes);
                    Bytes = Length;
                }
            }
        }
        if (NT_SUCCESS(Status) && (File->Flags & FO_SYNCHRONOUS_IO) &&
            !(Irp->Flags & IRP_PAGING_IO))
            File->CurrentByteOffset.QuadPart = Stack->Parameters.Read.ByteOffset.QuadPart + Bytes;
        break;
    case IRP_MJ_DIRECTORY_CONTROL:
        if (Stack->MinorFunction != IRP_MN_QUERY_DIRECTORY)
            return Complete(Irp, STATUS_NOT_SUPPORTED, 0);
        Status = QueryDirectory(Irp, Stack, &Bytes);
        break;
    case IRP_MJ_QUERY_VOLUME_INFORMATION:
        Buffer = Irp->AssociatedIrp.SystemBuffer;
        if (!Buffer || !Ext->Mount.Root)
            return Complete(Irp, STATUS_DEVICE_NOT_READY, 0);
        switch (Stack->Parameters.QueryVolume.FsInformationClass) {
        case FileFsVolumeInformation:
        {
            PFILE_FS_VOLUME_INFORMATION Info = Buffer;
            ULONG Prefix = FIELD_OFFSET(FILE_FS_VOLUME_INFORMATION, VolumeLabel);
            ULONG Capacity = Stack->Parameters.QueryVolume.Length;
            ULONG LabelLength = sizeof(L"WIMVOL") - sizeof(WCHAR), Copy;
            if (Capacity < Prefix) return Complete(Irp, STATUS_INFO_LENGTH_MISMATCH, 0);
            Copy = min(LabelLength, (Capacity - Prefix) & ~1UL);
            RtlZeroMemory(Info, Prefix);
            Info->VolumeSerialNumber = Device->Vpb ? Device->Vpb->SerialNumber : 0;
            Info->VolumeLabelLength = LabelLength;
            RtlCopyMemory(Info->VolumeLabel, L"WIMVOL", Copy);
            Bytes = Prefix + Copy;
            Status = Copy == LabelLength ? STATUS_SUCCESS : STATUS_BUFFER_OVERFLOW;
            break;
        }
        case FileFsSizeInformation:
        {
            PFILE_FS_SIZE_INFORMATION Info = Buffer;
            if (Stack->Parameters.QueryVolume.Length < sizeof(*Info))
                return Complete(Irp, STATUS_INFO_LENGTH_MISMATCH, 0);
            RtlZeroMemory(Info, sizeof(*Info));
            Info->TotalAllocationUnits.QuadPart = Ext->Mount.Length / Ext->Sector;
            Info->SectorsPerAllocationUnit = 1;
            Info->BytesPerSector = Ext->Sector;
            Bytes = sizeof(*Info);
            Status = STATUS_SUCCESS;
            break;
        }
        case FileFsFullSizeInformation:
        {
            PFILE_FS_FULL_SIZE_INFORMATION Info = Buffer;
            if (Stack->Parameters.QueryVolume.Length < sizeof(*Info))
                return Complete(Irp, STATUS_INFO_LENGTH_MISMATCH, 0);
            RtlZeroMemory(Info, sizeof(*Info));
            Info->TotalAllocationUnits.QuadPart = Ext->Mount.Length / Ext->Sector;
            Info->SectorsPerAllocationUnit = 1;
            Info->BytesPerSector = Ext->Sector;
            Bytes = sizeof(*Info);
            Status = STATUS_SUCCESS;
            break;
        }
        case FileFsDeviceInformation:
            if (Stack->Parameters.QueryVolume.Length < sizeof(FILE_FS_DEVICE_INFORMATION))
                return Complete(Irp, STATUS_BUFFER_TOO_SMALL, 0);
            ((PFILE_FS_DEVICE_INFORMATION)Buffer)->DeviceType = FILE_DEVICE_DISK;
            ((PFILE_FS_DEVICE_INFORMATION)Buffer)->Characteristics = FILE_READ_ONLY_DEVICE;
            Bytes = sizeof(FILE_FS_DEVICE_INFORMATION);
            Status = STATUS_SUCCESS;
            break;
        case FileFsAttributeInformation:
            Bytes = FIELD_OFFSET(FILE_FS_ATTRIBUTE_INFORMATION, FileSystemName) + 5 * sizeof(WCHAR);
            if (Stack->Parameters.QueryVolume.Length < Bytes)
                return Complete(Irp, STATUS_BUFFER_TOO_SMALL, 0);
            {
                PFILE_FS_ATTRIBUTE_INFORMATION Info = Buffer;
                RtlZeroMemory(Info, Bytes);
                Info->FileSystemAttributes = FILE_CASE_PRESERVED_NAMES | FILE_UNICODE_ON_DISK | FILE_READ_ONLY_VOLUME | FILE_NAMED_STREAMS |
                    FILE_SUPPORTS_HARD_LINKS | FILE_SUPPORTS_OPEN_BY_FILE_ID | FILE_PERSISTENT_ACLS |
                    FILE_SUPPORTS_REPARSE_POINTS;
                Info->MaximumComponentNameLength = 255;
                Info->FileSystemNameLength = 5 * sizeof(WCHAR);
                RtlCopyMemory(Info->FileSystemName, L"WIMFS", Info->FileSystemNameLength);
            }
            Status = STATUS_SUCCESS;
            break;
        default:
            Status = STATUS_INVALID_INFO_CLASS;
        }
        break;
    case IRP_MJ_QUERY_SECURITY:
        Status = QuerySecurity(Ext, Irp, Stack, &Bytes);
        break;
    case IRP_MJ_QUERY_INFORMATION:
        if (!File || !File->FsContext || !Irp->AssociatedIrp.SystemBuffer)
            return Complete(Irp, STATUS_INVALID_PARAMETER, 0);
        Node = ((WIMFS_FCB *)File->FsContext)->Node;
        Buffer = Irp->AssociatedIrp.SystemBuffer;
        switch (Stack->Parameters.QueryFile.FileInformationClass) {
        case FileAttributeTagInformation:
            if (Stack->Parameters.QueryFile.Length < sizeof(FILE_ATTRIBUTE_TAG_INFORMATION))
                return Complete(Irp, STATUS_BUFFER_TOO_SMALL, 0);
            ((PFILE_ATTRIBUTE_TAG_INFORMATION)Buffer)->FileAttributes =
                Node->Attributes | FILE_ATTRIBUTE_READONLY;
            ((PFILE_ATTRIBUTE_TAG_INFORMATION)Buffer)->ReparseTag = Node->ReparseTag;
            Bytes = sizeof(FILE_ATTRIBUTE_TAG_INFORMATION);
            Status = STATUS_SUCCESS;
            break;
        case FileStreamInformation:
            Status = QueryStreams(File->FsContext, Buffer, Stack->Parameters.QueryFile.Length, &Bytes);
            break;
        case FileInternalInformation:
            if (Stack->Parameters.QueryFile.Length < sizeof(FILE_INTERNAL_INFORMATION))
                return Complete(Irp, STATUS_BUFFER_TOO_SMALL, 0);
            ((PFILE_INTERNAL_INFORMATION)Buffer)->IndexNumber.QuadPart =
                ((WIMFS_FCB *)File->FsContext)->Id;
            Bytes = sizeof(FILE_INTERNAL_INFORMATION);
            Status = STATUS_SUCCESS;
            break;
        case FileNameInformation:
        case FileAllInformation:
            {
                WIMFS_CCB *Ccb = File->FsContext2;
                WIMFS_FCB *Fcb = File->FsContext;
                PFILE_NAME_INFORMATION NameInfo;
                ULONG Prefix, Capacity, Copy;
                BOOLEAN All = Stack->Parameters.QueryFile.FileInformationClass == FileAllInformation;
                Prefix = All ? FIELD_OFFSET(FILE_ALL_INFORMATION, NameInformation.FileName) :
                               FIELD_OFFSET(FILE_NAME_INFORMATION, FileName);
                Capacity = Stack->Parameters.QueryFile.Length;
                if (Capacity < Prefix) return Complete(Irp, STATUS_INFO_LENGTH_MISMATCH, 0);
                Copy = min((ULONG)Ccb->Name.Length, (Capacity - Prefix) & ~1UL);
                RtlZeroMemory(Buffer, Prefix);
                if (All) {
                    PFILE_ALL_INFORMATION Info = Buffer;
                    Info->BasicInformation.CreationTime.QuadPart = Node->CreationTime;
                    Info->BasicInformation.LastAccessTime.QuadPart = Node->LastAccessTime;
                    Info->BasicInformation.LastWriteTime.QuadPart = Node->LastWriteTime;
                    Info->BasicInformation.ChangeTime = Info->BasicInformation.LastWriteTime;
                    Info->BasicInformation.FileAttributes = Node->Attributes | FILE_ATTRIBUTE_READONLY;
                    Info->StandardInformation.EndOfFile = Fcb->Header.FileSize;
                    Info->StandardInformation.AllocationSize = Fcb->Header.AllocationSize;
                    Info->StandardInformation.NumberOfLinks = Node->LinkCount;
                    Info->StandardInformation.Directory = Fcb->IsDirectory;
                    Info->InternalInformation.IndexNumber.QuadPart = Fcb->Id;
                    Info->AccessInformation.AccessFlags = Ccb->Access;
                    Info->PositionInformation.CurrentByteOffset = File->CurrentByteOffset;
                    Info->ModeInformation.Mode = Ccb->Mode &
                        (FILE_WRITE_THROUGH | FILE_SEQUENTIAL_ONLY | FILE_NO_INTERMEDIATE_BUFFERING |
                         FILE_SYNCHRONOUS_IO_ALERT | FILE_SYNCHRONOUS_IO_NONALERT);
                    Info->AlignmentInformation.AlignmentRequirement = Device->AlignmentRequirement;
                    NameInfo = &Info->NameInformation;
                } else NameInfo = Buffer;
                NameInfo->FileNameLength = Ccb->Name.Length;
                if (Copy) RtlCopyMemory(NameInfo->FileName, Ccb->Name.Buffer, Copy);
                Bytes = Prefix + Copy;
                Status = Copy == Ccb->Name.Length ? STATUS_SUCCESS : STATUS_BUFFER_OVERFLOW;
            }
            break;
        case FileNetworkOpenInformation:
            if (Stack->Parameters.QueryFile.Length < sizeof(FILE_NETWORK_OPEN_INFORMATION))
                return Complete(Irp, STATUS_BUFFER_TOO_SMALL, 0);
            {
                PFILE_NETWORK_OPEN_INFORMATION Info = Buffer;
                RtlZeroMemory(Info, sizeof(*Info));
                Info->CreationTime.QuadPart = Node->CreationTime;
                Info->LastAccessTime.QuadPart = Node->LastAccessTime;
                Info->LastWriteTime.QuadPart = Node->LastWriteTime;
                Info->ChangeTime = Info->LastWriteTime;
                Info->AllocationSize = ((WIMFS_FCB *)File->FsContext)->Header.AllocationSize;
                Info->EndOfFile = ((WIMFS_FCB *)File->FsContext)->Header.FileSize;
                Info->FileAttributes = Node->Attributes | FILE_ATTRIBUTE_READONLY;
                Bytes = sizeof(*Info);
                Status = STATUS_SUCCESS;
            }
            break;
        case FileStandardInformation:
            if (Stack->Parameters.QueryFile.Length < sizeof(FILE_STANDARD_INFORMATION))
                return Complete(Irp, STATUS_BUFFER_TOO_SMALL, 0);
            {
                PFILE_STANDARD_INFORMATION Info = Buffer;
                RtlZeroMemory(Info, sizeof(*Info));
                Info->EndOfFile = ((WIMFS_FCB *)File->FsContext)->Header.FileSize;
                Info->AllocationSize = ((WIMFS_FCB *)File->FsContext)->Header.AllocationSize;
                Info->NumberOfLinks = Node->LinkCount;
                Info->Directory = ((WIMFS_FCB *)File->FsContext)->IsDirectory;
                Bytes = sizeof(*Info);
            }
            Status = STATUS_SUCCESS;
            break;
        case FileBasicInformation:
            if (Stack->Parameters.QueryFile.Length < sizeof(FILE_BASIC_INFORMATION))
                return Complete(Irp, STATUS_BUFFER_TOO_SMALL, 0);
            {
                PFILE_BASIC_INFORMATION Info = Buffer;
                RtlZeroMemory(Info, sizeof(*Info));
                Info->CreationTime.QuadPart = Node->CreationTime;
                Info->LastAccessTime.QuadPart = Node->LastAccessTime;
                Info->LastWriteTime.QuadPart = Node->LastWriteTime;
                Info->ChangeTime = Info->LastWriteTime;
                Info->FileAttributes = Node->Attributes | FILE_ATTRIBUTE_READONLY;
                Bytes = sizeof(*Info);
            }
            Status = STATUS_SUCCESS;
            break;
        case FileAccessInformation:
            if (Stack->Parameters.QueryFile.Length < sizeof(FILE_ACCESS_INFORMATION))
                return Complete(Irp, STATUS_INFO_LENGTH_MISMATCH, 0);
            ((PFILE_ACCESS_INFORMATION)Buffer)->AccessFlags = ((WIMFS_CCB *)File->FsContext2)->Access;
            Bytes = sizeof(FILE_ACCESS_INFORMATION);
            Status = STATUS_SUCCESS;
            break;
        case FileAlignmentInformation:
            if (Stack->Parameters.QueryFile.Length < sizeof(FILE_ALIGNMENT_INFORMATION))
                return Complete(Irp, STATUS_INFO_LENGTH_MISMATCH, 0);
            ((PFILE_ALIGNMENT_INFORMATION)Buffer)->AlignmentRequirement = Device->AlignmentRequirement;
            Bytes = sizeof(FILE_ALIGNMENT_INFORMATION);
            Status = STATUS_SUCCESS;
            break;
        case FileModeInformation:
            if (Stack->Parameters.QueryFile.Length < sizeof(FILE_MODE_INFORMATION))
                return Complete(Irp, STATUS_INFO_LENGTH_MISMATCH, 0);
            ((PFILE_MODE_INFORMATION)Buffer)->Mode = ((WIMFS_CCB *)File->FsContext2)->Mode &
                (FILE_WRITE_THROUGH | FILE_SEQUENTIAL_ONLY | FILE_NO_INTERMEDIATE_BUFFERING |
                 FILE_SYNCHRONOUS_IO_ALERT | FILE_SYNCHRONOUS_IO_NONALERT);
            Bytes = sizeof(FILE_MODE_INFORMATION);
            Status = STATUS_SUCCESS;
            break;
        case FileEaInformation:
            if (Stack->Parameters.QueryFile.Length < sizeof(FILE_EA_INFORMATION))
                return Complete(Irp, STATUS_INFO_LENGTH_MISMATCH, 0);
            ((PFILE_EA_INFORMATION)Buffer)->EaSize = 0;
            Bytes = sizeof(FILE_EA_INFORMATION);
            Status = STATUS_SUCCESS;
            break;
        case FilePositionInformation:
            if (Stack->Parameters.QueryFile.Length < sizeof(FILE_POSITION_INFORMATION))
                return Complete(Irp, STATUS_BUFFER_TOO_SMALL, 0);
            ((PFILE_POSITION_INFORMATION)Buffer)->CurrentByteOffset = File->CurrentByteOffset;
            Bytes = sizeof(FILE_POSITION_INFORMATION);
            Status = STATUS_SUCCESS;
            break;
        default:
            Status = STATUS_INVALID_INFO_CLASS;
        }
        break;
    case IRP_MJ_DEVICE_CONTROL:
        if (!Ext->ControlDevice && Ext->StorageDevice &&
            Stack->Parameters.DeviceIoControl.IoControlCode == IOCTL_WIMFS_QUERY_SOURCE_HINT)
        {
            WIMFS_SOURCE_HINT Hint;
            KEVENT Event;
            IO_STATUS_BLOCK Io;
            PIRP Request;
            if (!Irp->AssociatedIrp.SystemBuffer ||
                Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(Hint)) {
                Status = STATUS_BUFFER_TOO_SMALL; break;
            }
            if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
                Status = STATUS_INVALID_DEVICE_REQUEST; break;
            }
            RtlZeroMemory(&Hint, sizeof(Hint));
            KeInitializeEvent(&Event, NotificationEvent, FALSE);
            Request = IoBuildDeviceIoControlRequest(IOCTL_WIMFS_QUERY_SOURCE_HINT,
                Ext->StorageDevice, NULL, 0, &Hint, sizeof(Hint), FALSE, &Event, &Io);
            if (!Request) { Status = STATUS_INSUFFICIENT_RESOURCES; break; }
            Status = IoCallDriver(Ext->StorageDevice, Request);
            if (Status == STATUS_PENDING) {
                KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
                Status = Io.Status;
            }
            if (NT_SUCCESS(Status)) {
                if (Io.Information != sizeof(Hint) || Hint.Size != sizeof(Hint) ||
                    Hint.Version != WIMFS_SOURCE_HINT_VERSION ||
                    !Hint.ArcPath[0] || Hint.ArcPath[sizeof(Hint.ArcPath)-1])
                    Status = STATUS_INVALID_PARAMETER;
                else {
                    RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer, &Hint, sizeof(Hint));
                    Bytes = sizeof(Hint);
                }
            }
            break;
        }
        /* Query only: never forward arbitrary controls to the backing disk.
         * RAM disks without physical provenance must return unsupported. */
        if (!Ext->ControlDevice && Ext->StorageDevice &&
            Stack->Parameters.DeviceIoControl.IoControlCode == IOCTL_STORAGE_GET_DEVICE_NUMBER &&
            Stack->Parameters.DeviceIoControl.OutputBufferLength >= sizeof(STORAGE_DEVICE_NUMBER) &&
            Irp->AssociatedIrp.SystemBuffer && KeGetCurrentIrql() == PASSIVE_LEVEL)
        {
            KEVENT Event;
            IO_STATUS_BLOCK Io;
            PIRP Request;
            STORAGE_DEVICE_NUMBER Number;
            KeInitializeEvent(&Event, NotificationEvent, FALSE);
            RtlZeroMemory(&Number, sizeof(Number));
            RtlZeroMemory(&Io, sizeof(Io));
            Request = IoBuildDeviceIoControlRequest(IOCTL_STORAGE_GET_DEVICE_NUMBER,
                Ext->StorageDevice, NULL, 0, &Number, sizeof(Number), FALSE, &Event, &Io);
            if (!Request) { Status = STATUS_INSUFFICIENT_RESOURCES; break; }
            Status = IoCallDriver(Ext->StorageDevice, Request);
            if (Status == STATUS_PENDING) {
                KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
                Status = Io.Status;
            }
            if (NT_SUCCESS(Status)) {
                if (Io.Information != sizeof(Number) ||
                    Number.DeviceType != FILE_DEVICE_DISK || Number.DeviceNumber == MAXULONG)
                    Status = STATUS_NOT_SUPPORTED;
                else {
                    RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer, &Number, sizeof(Number));
                    Bytes = sizeof(Number);
                }
            }
        }
        else Status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    case IRP_MJ_FILE_SYSTEM_CONTROL:
        if (Ext->ControlDevice && Stack->MinorFunction == IRP_MN_MOUNT_VOLUME)
            Status = MountDisk(Device, Stack);
        else if (Stack->MinorFunction == IRP_MN_VERIFY_VOLUME && !Ext->ControlDevice)
            Status = VerifyVolume(Device);
        else if (!Ext->ControlDevice && Stack->MinorFunction == IRP_MN_USER_FS_REQUEST) {
            switch (Stack->Parameters.FileSystemControl.FsControlCode) {
            case FSCTL_GET_REPARSE_POINT:
                if (!File || !File->FsContext2 || !File->FsContext ||
                    ((WIMFS_FCB *)File->FsContext)->Stream != WIMFS_MAIN_STREAM ||
                    ((WIMFS_CCB *)File->FsContext2)->VolumeOpen) {
                    Status = STATUS_INVALID_PARAMETER;
                    break;
                }
                if (InterlockedCompareExchange(&Ext->InvalidVolume, 0, 0)) {
                    Status = STATUS_WRONG_VOLUME;
                    break;
                }
                if (!Irp->AssociatedIrp.SystemBuffer) {
                    Status = STATUS_BUFFER_TOO_SMALL;
                    break;
                }
                KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
                if (InterlockedCompareExchange(&Ext->InvalidVolume, 0, 0)) Status = STATUS_WRONG_VOLUME;
                else Status = WimFsReadReparse(&Ext->Mount, ((WIMFS_CCB *)File->FsContext2)->OpenedNode,
                    Irp->AssociatedIrp.SystemBuffer,
                    Stack->Parameters.FileSystemControl.OutputBufferLength, &Bytes);
                KeReleaseMutex(&Ext->Lock, FALSE);
                break;
            case FSCTL_SET_REPARSE_POINT:
            case FSCTL_DELETE_REPARSE_POINT:
                Status = STATUS_MEDIA_WRITE_PROTECTED;
                break;
            case FSCTL_IS_VOLUME_MOUNTED:
                if (!Ext->Mount.Root || Ext->Dismounting || Ext->DismountPending) Status = STATUS_VOLUME_DISMOUNTED;
                else if (InterlockedCompareExchange(&Ext->InvalidVolume, 0, 0) ||
                         (Ext->RealDevice && (Ext->RealDevice->Flags & DO_VERIFY_VOLUME)))
                    Status = VerifyVolume(Device);
                else Status = STATUS_SUCCESS;
                break;
            case FSCTL_LOCK_VOLUME:
            case FSCTL_UNLOCK_VOLUME:
                if (Irp->RequestorMode != KernelMode &&
                    !SeSinglePrivilegeCheck(RtlConvertLongToLuid(SE_MANAGE_VOLUME_PRIVILEGE), Irp->RequestorMode)) {
                    Status = STATUS_PRIVILEGE_NOT_HELD;
                    break;
                }
                Status = ControlVolumeLock(Device, File,
                    Stack->Parameters.FileSystemControl.FsControlCode == FSCTL_LOCK_VOLUME);
                break;
            case FSCTL_DISMOUNT_VOLUME:
                if (Irp->RequestorMode == KernelMode && (!File || !File->FsContext))
                    Status = DismountVolume(Device, FALSE);
                else if (Irp->RequestorMode != KernelMode &&
                    !SeSinglePrivilegeCheck(RtlConvertLongToLuid(SE_MANAGE_VOLUME_PRIVILEGE), Irp->RequestorMode))
                    Status = STATUS_PRIVILEGE_NOT_HELD;
                else Status = RequestDismount(Device, File);
                break;
            default: Status = STATUS_INVALID_DEVICE_REQUEST;
            }
        } else Status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    case IRP_MJ_CLEANUP:
        if (File && File->FsContext && File->FsContext2) {
            WIMFS_FCB *Fcb = File->FsContext;
            WIMFS_CCB *Ccb = File->FsContext2;
            BOOLEAN StartTeardown = FALSE;
            KeEnterCriticalRegion();
            ExAcquireResourceExclusiveLite(&Fcb->Resource, TRUE);
            Ccb->CleanedUp = TRUE;
            if (Ccb->CacheInitialized) {
                Ccb->CacheInitialized = FALSE;
                RtlZeroMemory(&Ccb->CacheEvent, sizeof(Ccb->CacheEvent));
                KeInitializeEvent(&Ccb->CacheEvent.Event, NotificationEvent, FALSE);
                Ccb->CacheTeardownPending = TRUE;
                StartTeardown = TRUE;
            }
            ExReleaseResourceLite(&Fcb->Resource);
            KeLeaveCriticalRegion();
            if (StartTeardown)
                CcUninitializeCacheMap(File, NULL, &Ccb->CacheEvent);
            KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
            UnlockVolumeLocked(Device, File);
            if (Ccb->ShareRegistered) {
                IoRemoveShareAccess(File, &Fcb->ShareAccess);
                Ccb->ShareRegistered = FALSE;
            }
            KeReleaseMutex(&Ext->Lock, FALSE);
            /* No completion wait. CLOSE retains the event if still pending. */
        }
        Status = STATUS_SUCCESS;
        break;
    case IRP_MJ_CLOSE:
        if (File && File->FsContext) {
            WIMFS_CCB *Ccb = File->FsContext2;
            KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
            UnlockVolumeLocked(Device, File);
            --((WIMFS_FCB *)File->FsContext)->Opens;
            if (Ccb) {
                if (Ccb->ShareRegistered) {
                    IoRemoveShareAccess(File, &((WIMFS_FCB *)File->FsContext)->ShareAccess);
                    Ccb->ShareRegistered = FALSE;
                }
                if (Ccb->SearchPattern.Buffer) RtlFreeUnicodeString(&Ccb->SearchPattern);
                if (Ccb->CacheTeardownPending &&
                    !KeReadStateEvent(&Ccb->CacheEvent.Event))
                {
                    KIRQL Irql;
                    Ccb->RetiredDevice = Device;
                    ObReferenceObject(Device);
                    InterlockedIncrement(&Ext->RetiredCount);
                    KeAcquireSpinLock(&QueueLock, &Irql);
                    InsertTailList(&RetiredQueue, &Ccb->RetiredLink);
                    KeReleaseSpinLock(&QueueLock, Irql);
                }
                else
                    ExFreePoolWithTag(Ccb, WIMFS_CCB_TAG);
            }
            File->FsContext = NULL;
            File->FsContext2 = NULL;
            File->SectionObjectPointer = NULL;
            KeReleaseMutex(&Ext->Lock, FALSE);
        }
        Status = STATUS_SUCCESS;
        break;
    case IRP_MJ_FLUSH_BUFFERS:
        Status = Ext->Mount.Root ? STATUS_SUCCESS : STATUS_INVALID_DEVICE_REQUEST;
        break;
    case IRP_MJ_QUERY_EA:
        Status = File && File->FsContext ? STATUS_NO_EAS_ON_FILE : STATUS_INVALID_PARAMETER;
        break;
    case IRP_MJ_SET_SECURITY:
    case IRP_MJ_SET_VOLUME_INFORMATION:
    case IRP_MJ_SET_EA:
    case IRP_MJ_WRITE:
        Status = STATUS_MEDIA_WRITE_PROTECTED;
        break;
    case IRP_MJ_SET_INFORMATION:
        if (Stack->Parameters.SetFile.FileInformationClass == FilePositionInformation &&
            File && File->FsContext && Irp->AssociatedIrp.SystemBuffer &&
            Stack->Parameters.SetFile.Length >= sizeof(FILE_POSITION_INFORMATION)) {
            LARGE_INTEGER Position = ((PFILE_POSITION_INFORMATION)
                Irp->AssociatedIrp.SystemBuffer)->CurrentByteOffset;
            if (Position.QuadPart < 0 ||
                ((File->Flags & FO_NO_INTERMEDIATE_BUFFERING) &&
                 (Position.QuadPart & (Ext->Sector - 1)))) Status = STATUS_INVALID_PARAMETER;
            else { File->CurrentByteOffset = Position; Status = STATUS_SUCCESS; }
        } else Status = STATUS_MEDIA_WRITE_PROTECTED;
        break;
    }
    return Complete(Irp, Status, Bytes);
}

static NTSTATUS NTAPI Dispatch(PDEVICE_OBJECT Device, PIRP Irp)
{
    WIMFS_DEVICE *Ext = Device->DeviceExtension;
    KIRQL Irql;
    NTSTATUS Status;
    if (!ExAcquireRundownProtection(&DispatchRundown))
        return Complete(Irp, STATUS_DEVICE_NOT_READY, 0);
    ObReferenceObject(Device);
    KeAcquireSpinLock(&Ext->AdmissionLock, &Irql);
    if (Ext->AdmissionClosed) {
        KeReleaseSpinLock(&Ext->AdmissionLock, Irql);
        Status = Complete(Irp, STATUS_VOLUME_DISMOUNTED, 0);
        ObDereferenceObject(Device);
        ExReleaseRundownProtection(&DispatchRundown);
        return Status;
    }
    ++Ext->Dispatches;
    KeReleaseSpinLock(&Ext->AdmissionLock, Irql);
    Status = DispatchInternal(Device, Irp);
    /* Pending paging requests retain their own device and FCB references. */
    KeAcquireSpinLock(&Ext->AdmissionLock, &Irql);
    --Ext->Dispatches;
    KeReleaseSpinLock(&Ext->AdmissionLock, Irql);
    ObDereferenceObject(Device);
    ExReleaseRundownProtection(&DispatchRundown);
    return Status;
}

static VOID StopAndJoinWorkers(VOID)
{
    ULONG I;
    KIRQL Irql;
    KeAcquireSpinLock(&QueueLock, &Irql);
    InterlockedExchange(&StopWorkers, 1);
    KeSetEvent(&QueueEvent, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&StopEvent, IO_NO_INCREMENT, FALSE);
    KeReleaseSpinLock(&QueueLock, Irql);
    for (I = 0; I < WIMFS_PAGING_THREADS; ++I) {
        if (PagingHandles[I]) {
            ZwWaitForSingleObject(PagingHandles[I], FALSE, NULL);
            ZwClose(PagingHandles[I]);
            PagingHandles[I] = NULL;
        }
    }
    if (ReclaimHandle) {
        ZwWaitForSingleObject(ReclaimHandle, FALSE, NULL);
        ZwClose(ReclaimHandle);
        ReclaimHandle = NULL;
    }
}

/* Unload is only exposed after the I/O manager has released mounted devices.
 * The filesystem registration must be removed before stopping its workers. */
static VOID NTAPI WimFsUnload(PDRIVER_OBJECT Driver)
{
    ASSERT(Driver->DeviceObject == ControlDevice);
    ASSERT(ControlDevice->NextDevice == NULL);
    IoUnregisterFileSystem(ControlDevice);
    ExWaitForRundownProtectionRelease(&MountRundown);
    ExWaitForRundownProtectionRelease(&DispatchRundown);
    StopAndJoinWorkers();
    ASSERT(IsListEmpty(&PagingQueue));
    ASSERT(IsListEmpty(&RetiredQueue));
    ASSERT(IsListEmpty(&DismountQueue));
    IoDeleteDevice(ControlDevice);
    ControlDevice = NULL;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\WimFs");
    PDEVICE_OBJECT Device;
    WIMFS_DEVICE *Ext;
    NTSTATUS Status;
    ULONG I;
    OBJECT_ATTRIBUTES ThreadAttributes;
    UNREFERENCED_PARAMETER(RegistryPath);
    Status = IoCreateDevice(Driver, sizeof(WIMFS_DEVICE), &Name,
        FILE_DEVICE_DISK_FILE_SYSTEM, FILE_READ_ONLY_DEVICE | FILE_DEVICE_SECURE_OPEN,
        FALSE, &Device);
    if (!NT_SUCCESS(Status)) return Status;
    Ext = Device->DeviceExtension;
    RtlZeroMemory(Ext, sizeof(*Ext));
    KeInitializeMutex(&Ext->Lock, 0);
    KeInitializeSpinLock(&Ext->AdmissionLock);
    InitializeListHead(&Ext->Files);
    Ext->ControlDevice = TRUE;
    KeInitializeSpinLock(&QueueLock);
    InitializeListHead(&PagingQueue);
    InitializeListHead(&FreePagingContexts);
    for (I = 0; I < WIMFS_MAX_PAGING_REQUESTS; ++I)
        InsertTailList(&FreePagingContexts, &PagingContexts[I].Link);
    InitializeListHead(&RetiredQueue);
    InitializeListHead(&DismountQueue);
    KeInitializeEvent(&QueueEvent, NotificationEvent, FALSE);
    InitializeObjectAttributes(&ThreadAttributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    KeInitializeEvent(&StopEvent, NotificationEvent, FALSE);
    Status = PsCreateSystemThread(&ReclaimHandle, SYNCHRONIZE, &ThreadAttributes,
                                  NULL, NULL, ReclaimThread, NULL);
    if (!NT_SUCCESS(Status)) { IoDeleteDevice(Device); return Status; }
    for (I = 0; I < WIMFS_PAGING_THREADS; ++I) {
        Status = PsCreateSystemThread(&PagingHandles[I], SYNCHRONIZE, &ThreadAttributes,
                                      NULL, NULL, PagingThread, NULL);
        if (!NT_SUCCESS(Status)) {
            StopAndJoinWorkers();
            IoDeleteDevice(Device);
            return Status;
        }
    }
    ControlDevice = Device;
    ExInitializeRundownProtection(&MountRundown);
    ExInitializeRundownProtection(&DispatchRundown);
    /* Boot volumes remain resident. Do not expose unload until mount rundown
       and I/O manager unload eligibility have been validated. */
    Driver->DriverUnload = NULL;
    UNREFERENCED_PARAMETER(WimFsUnload);
    for (I = 0; I <= IRP_MJ_MAXIMUM_FUNCTION; ++I)
        Driver->MajorFunction[I] = Dispatch;
    RtlZeroMemory(&FastIo, sizeof(FastIo));
    FastIo.SizeOfFastIoDispatch = sizeof(FastIo);
    FastIo.AcquireFileForNtCreateSection = AcquireSection;
    FastIo.ReleaseFileForNtCreateSection = ReleaseSection;
    Driver->FastIoDispatch = &FastIo;
    Device->Flags |= DO_DIRECT_IO;
    Device->Flags &= ~DO_DEVICE_INITIALIZING;
    IoRegisterFileSystem(Device);
    return STATUS_SUCCESS;
}

