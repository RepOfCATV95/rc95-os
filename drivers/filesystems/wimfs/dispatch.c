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
    ULONGLONG NextId;
    BOOLEAN Dismounting;
    ULONG CreatesInFlight;
    KSPIN_LOCK AdmissionLock;
    ULONG Dispatches;
    BOOLEAN AdmissionClosed;
} WIMFS_DEVICE;

/* FCBs remain resident for the lifetime of the mounted device. */
typedef struct _WIMFS_FCB {
    FSRTL_COMMON_FCB_HEADER Header;
    SECTION_OBJECT_POINTERS Sections;
    ERESOURCE Resource;
    ERESOURCE PagingResource;
    LIST_ENTRY Link;
    WIM_DIRECTORY_NODE *Node;
    ULONGLONG Id;
    ULONG Opens;
    volatile LONG PagingRequests;
} WIMFS_FCB;

typedef struct _WIMFS_CCB {
    SIZE_T DirectoryIndex;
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

/* Conservative dismount: refuse while handles, cache maps or sections exist.
 * No cache purge under the volume mutex: it may reenter the filesystem. */
static NTSTATUS DismountVolume(PDEVICE_OBJECT Device)
{
    WIMFS_DEVICE *Ext = Device->DeviceExtension;
    PDEVICE_OBJECT Storage, Real;
    PVPB Vpb;
    KIRQL Irql;
    PLIST_ENTRY Entry;
    WIMFS_FCB *Fcb;
    KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
    if (Ext->CreatesInFlight || Ext->Dismounting) {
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
    /* The dismount IRP must be the only admitted dispatch. */
    KeAcquireSpinLock(&Ext->AdmissionLock, &Irql);
    if (Ext->Dispatches != 1 || Ext->AdmissionClosed) {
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

static NTSTATUS AttachFile(WIMFS_DEVICE *Ext, PFILE_OBJECT File,
                           WIM_DIRECTORY_NODE *Node, ACCESS_MASK Access, ULONG Mode)
{
    WIMFS_FCB *Fcb = NULL, *Candidate;
    WIMFS_CCB *Ccb;
    PLIST_ENTRY Entry;
    NTSTATUS Status;
    Ccb = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Ccb) + File->FileName.Length,
                               WIMFS_CCB_TAG);
    if (!Ccb) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Ccb, sizeof(*Ccb));
    Ccb->Access = Access;
    Ccb->Mode = Mode;
    Ccb->Name.Buffer = (PWCHAR)(Ccb + 1);
    Ccb->Name.Length = Ccb->Name.MaximumLength = File->FileName.Length;
    if (Ccb->Name.Length)
        RtlCopyMemory(Ccb->Name.Buffer, File->FileName.Buffer, Ccb->Name.Length);
    KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
    for (Entry = Ext->Files.Flink; Entry != &Ext->Files; Entry = Entry->Flink) {
        Candidate = CONTAINING_RECORD(Entry, WIMFS_FCB, Link);
        if (Candidate->Node == Node) { Fcb = Candidate; break; }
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
        Fcb->Header.Resource = &Fcb->Resource;
        Fcb->Header.PagingIoResource = &Fcb->PagingResource;
        Fcb->Header.FileSize.QuadPart = Node->MainStreamSize;
        Fcb->Header.AllocationSize = Fcb->Header.ValidDataLength = Fcb->Header.FileSize;
        Fcb->Node = Node;
        Fcb->Id = ++Ext->NextId;
        InsertTailList(&Ext->Files, &Fcb->Link);
    }
    ++Fcb->Opens;
    File->FsContext = Fcb;
    File->FsContext2 = Ccb;
    File->SectionObjectPointer = &Fcb->Sections;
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
static BOOLEAN DecodeName(const char *Name, PWCHAR Wide, PUNICODE_STRING Candidate)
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
        if (Count >= 256) return FALSE;
        if (Cp >= 0x10000) {
            if (Count + 1 >= 256) return FALSE;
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

static BOOLEAN MatchName(const char *Name, PUNICODE_STRING Part)
{
    WCHAR Wide[256];
    UNICODE_STRING Candidate;
    return DecodeName(Name, Wide, &Candidate) && RtlEqualUnicodeString(&Candidate, Part, TRUE);
}

static NTSTATUS Resolve(WIM_DIRECTORY_NODE *Root, PUNICODE_STRING Path,
                        WIM_DIRECTORY_NODE **Result)
{
    ULONG At = 0, Start, Count = Path->Length / sizeof(WCHAR);
    SIZE_T I;
    WIM_DIRECTORY_NODE *Node = Root, *Child;
    UNICODE_STRING Part;
    if (!Root || (Path->Length & 1) || (Count && !Path->Buffer))
        return STATUS_INVALID_PARAMETER;
    while (At < Count) {
        while (At < Count && Path->Buffer[At] == L'\\') ++At;
        if (At == Count) break;
        if (!Node->IsDirectory) return STATUS_OBJECT_PATH_NOT_FOUND;
        Start = At;
        while (At < Count && Path->Buffer[At] != L'\\') {
            if (!Path->Buffer[At] || Path->Buffer[At] == L':')
                return STATUS_OBJECT_NAME_INVALID;
            ++At;
        }
        Part.Buffer = Path->Buffer + Start;
        Part.Length = Part.MaximumLength = (USHORT)((At - Start) * sizeof(WCHAR));
        if ((At - Start == 1 && Part.Buffer[0] == L'.') ||
            (At - Start == 2 && Part.Buffer[0] == L'.' && Part.Buffer[1] == L'.'))
            return STATUS_OBJECT_NAME_INVALID;
        Child = NULL;
        for (I = 0; I < Node->ChildCount; ++I)
            if (MatchName(Node->Children[I]->Name, &Part)) {
                Child = Node->Children[I]; break;
            }
        if (!Child) return STATUS_OBJECT_NAME_NOT_FOUND;
        Node = Child;
    }
    *Result = Node;
    return STATUS_SUCCESS;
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
static LIST_ENTRY PagingQueue, RetiredQueue;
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
static NTSTATUS ReadDiskCancelable(PDEVICE_OBJECT Disk, PVOID Buffer, ULONG Length,
                                   LONGLONG Position, WIMFS_PAGING_WORK *Work)
{
    WIMFS_DEVICE *Ext = Work->Device->DeviceExtension;
    PIRP Child;
    PIO_STACK_LOCATION Stack;
    KEVENT Done;
    PVOID Events[2];
    NTSTATUS Status;
    if (KeReadStateEvent(&Work->CancelEvent)) return STATUS_CANCELLED;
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
    Events[0] = &Done;
    Events[1] = &Work->CancelEvent;
    Status = KeWaitForMultipleObjects(2, Events, WaitAny, Executive, KernelMode,
                                      FALSE, NULL, NULL);
    if (Status == STATUS_WAIT_1) {
        IoCancelIrp(Child);
        KeWaitForSingleObject(&Done, Executive, KernelMode, FALSE, NULL);
    }
    Status = KeReadStateEvent(&Work->CancelEvent) ? STATUS_CANCELLED : Child->IoStatus.Status;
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
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Request = IoBuildSynchronousFsdRequest(IRP_MJ_READ, Disk, Buffer, Length,
                                           &Offset, &Event, &Io);
    if (!Request) return STATUS_INSUFFICIENT_RESOURCES;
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
    if (Offset > Ext->Mount.Length || Length > Ext->Mount.Length - Offset)
        return WIM_READER_BAD_RESOURCE;
    /* All archive reads are serialized by the volume lock, or mount-private. */
    Bounce = Ext->ReadReserve;
    if (!Bounce) return WIM_READER_OUT_OF_MEMORY;
    while (Length) {
        ULONG Skip = (ULONG)(Offset & (Sector - 1));
        ULONG Copy = (ULONG)min(Length, 65536 - Skip);
        ULONG Read = (Skip + Copy + Sector - 1) & ~(Sector - 1);
        Status = Ext->ActivePaging ?
            ReadDiskCancelable(Ext->StorageDevice, Bounce, Read, Offset - Skip, Ext->ActivePaging) :
            ReadDisk(Ext->StorageDevice, Bounce, Read, Offset - Skip);
        if (!NT_SUCCESS(Status)) break;
        RtlCopyMemory(Out, Bounce + Skip, Copy);
        Out += Copy;
        Offset += Copy;
        Length -= Copy;
    }
    return NT_SUCCESS(Status) ? WIM_READER_OK : WIM_READER_CORRUPT_DATA;
}

static NTSTATUS VerifyVolume(PDEVICE_OBJECT Device)
{
    WIMFS_DEVICE *Ext = Device->DeviceExtension;
    UCHAR Header[208];
    NTSTATUS Status = STATUS_WRONG_VOLUME;
    KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
    if (!Ext->Dismounting && Ext->StorageDevice && Ext->Mount.Root &&
        ReadArchive(Ext, 0, Header, sizeof(Header)) == WIM_READER_OK &&
        RtlCompareMemory(Header, Ext->ArchiveHeader, sizeof(Header)) == sizeof(Header)) {
        Ext->StorageDevice->Flags &= ~DO_VERIFY_VOLUME;
        if (Device->Vpb && Device->Vpb->RealDevice)
            Device->Vpb->RealDevice->Flags &= ~DO_VERIFY_VOLUME;
        Status = STATUS_SUCCESS;
    }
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
        Request = IoBuildDeviceIoControlRequest(IOCTL_DISK_GET_LENGTH_INFO,
            Disk, NULL, 0, &Length, sizeof(Length), FALSE, &Event, &Io);
        if (!Request) return STATUS_INSUFFICIENT_RESOURCES;
        Status = IoCallDriver(Disk, Request);
        if (Status == STATUS_PENDING) {
            KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
            Status = Io.Status;
        }
        if (!NT_SUCCESS(Status)) return Status;
        if (Io.Information < sizeof(Length) || Length.Length.QuadPart < Sector ||
            Length.Length.QuadPart > 1024LL * 1024 * 1024 ||
            (Length.Length.QuadPart & (Sector - 1)))
            return STATUS_UNRECOGNIZED_VOLUME;
        KeClearEvent(&Event);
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
    else if (Fcb && Offset >= 0 && !Fcb->Node->IsDirectory && (Buffer || !Length)) {
        KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
        if (!Length) Status = STATUS_SUCCESS;
        else if (Offset >= Fcb->Header.FileSize.QuadPart) Status = STATUS_END_OF_FILE;
        else {
            Ext->ActivePaging = Work;
            Status = WimFsReadNode(&Ext->Mount, Fcb->Node, Offset, Buffer, Length, &Bytes);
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
    }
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
    if (Stack->MajorFunction == IRP_MJ_READ && (Irp->Flags & IRP_PAGING_IO))
        return QueuePagingRead(Device, Irp, File);
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return Complete(Irp, STATUS_INVALID_DEVICE_STATE, 0);
    switch (Stack->MajorFunction) {
    case IRP_MJ_CREATE:
        if (Ext->ControlDevice) return Complete(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
        /* Kernel boot coordinator opens the device itself before mounting. */
        if (File && !File->FileName.Length && Irp->RequestorMode == KernelMode &&
            !Ext->Mount.Root)
            return Complete(Irp, STATUS_SUCCESS, FILE_OPENED);

        if (!File || File->RelatedFileObject)
            return Complete(Irp, STATUS_NOT_SUPPORTED, 0);
        if ((Stack->Parameters.Create.Options >> 24) != FILE_OPEN ||
            (Stack->Parameters.Create.Options & FILE_DELETE_ON_CLOSE) ||
            (Stack->Parameters.Create.SecurityContext->DesiredAccess &
             (FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA |
              FILE_WRITE_ATTRIBUTES | DELETE | WRITE_DAC | WRITE_OWNER)))
            return Complete(Irp, STATUS_MEDIA_WRITE_PROTECTED, 0);
        KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
        if (Ext->Dismounting || !Ext->Mount.Root) {
            KeReleaseMutex(&Ext->Lock, FALSE);
            return Complete(Irp, STATUS_DEVICE_NOT_READY, 0);
        }
        ++Ext->CreatesInFlight;
        KeReleaseMutex(&Ext->Lock, FALSE);
        Status = Resolve(Ext->Mount.Root, &File->FileName, &Node);
        if (NT_SUCCESS(Status)) {
            if (Node->IsDirectory && (Stack->Parameters.Create.Options & FILE_NON_DIRECTORY_FILE))
                Status = STATUS_FILE_IS_A_DIRECTORY;
            else if (!Node->IsDirectory && (Stack->Parameters.Create.Options & FILE_DIRECTORY_FILE))
                Status = STATUS_NOT_A_DIRECTORY;
            else {
                Status = AttachFile(Ext, File, Node,
                    Stack->Parameters.Create.SecurityContext->DesiredAccess,
                    Stack->Parameters.Create.Options & 0x00ffffff);
                if (NT_SUCCESS(Status)) Bytes = FILE_OPENED;
            }
        }
        KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
        --Ext->CreatesInFlight;
        KeReleaseMutex(&Ext->Lock, FALSE);
        break;
    case IRP_MJ_READ:
        if (!File || !File->FsContext || Stack->Parameters.Read.ByteOffset.QuadPart < 0)
            return Complete(Irp, STATUS_INVALID_PARAMETER, 0);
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
            if (Fcb->Node->IsDirectory)
                return Complete(Irp, STATUS_FILE_IS_A_DIRECTORY, 0);
            if (!Length) return Complete(Irp, STATUS_SUCCESS, 0);
            if (Offset.QuadPart >= Fcb->Header.FileSize.QuadPart)
                return Complete(Irp, STATUS_END_OF_FILE, 0);
            if (!(Irp->Flags & (IRP_NOCACHE | IRP_PAGING_IO)) && Ccb &&
                !(File->Flags & FO_NO_INTERMEDIATE_BUFFERING)) {
                if (Length > Fcb->Header.FileSize.QuadPart - Offset.QuadPart)
                    Length = (ULONG)(Fcb->Header.FileSize.QuadPart - Offset.QuadPart);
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
                Status = WimFsReadNode(&Ext->Mount, Fcb->Node, Offset.QuadPart,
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
        if (!File || !File->FsContext)
            return Complete(Irp, STATUS_INVALID_PARAMETER, 0);
        Node = ((WIMFS_FCB *)File->FsContext)->Node;
        if (!Node->IsDirectory) return Complete(Irp, STATUS_NOT_A_DIRECTORY, 0);
        if (Stack->Parameters.QueryDirectory.FileInformationClass != FileNamesInformation)
            return Complete(Irp, STATUS_INVALID_INFO_CLASS, 0);
        /* This initial implementation returns one entry per call. */
        {
            SIZE_T Index;
            WCHAR Wide[256];
            UNICODE_STRING Name;
            PFILE_NAMES_INFORMATION Info;
            ULONG Needed;
            PUNICODE_STRING Pattern = Stack->Parameters.QueryDirectory.FileName;
            if (Pattern && Pattern->Length &&
                !(Pattern->Length == sizeof(WCHAR) && Pattern->Buffer[0] == L'*'))
                return Complete(Irp, STATUS_NOT_SUPPORTED, 0);
            Buffer = Irp->MdlAddress ?
                MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority) :
                Irp->AssociatedIrp.SystemBuffer;
            /* Never write directly to an unprobed user-mode buffer. */
            if (!Buffer) return Complete(Irp, STATUS_INVALID_USER_BUFFER, 0);
            KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
            Index = ((WIMFS_CCB *)File->FsContext2)->DirectoryIndex;
            if (Stack->Flags & SL_RESTART_SCAN) Index = 0;
            if (Stack->Flags & SL_INDEX_SPECIFIED)
                Index = Stack->Parameters.QueryDirectory.FileIndex;
            if (Index >= Node->ChildCount) Status = STATUS_NO_MORE_FILES;
            else if (!DecodeName(Node->Children[Index]->Name, Wide, &Name))
                Status = STATUS_FILE_CORRUPT_ERROR;
            else {
                Needed = FIELD_OFFSET(FILE_NAMES_INFORMATION, FileName) + Name.Length;
                if (Stack->Parameters.QueryDirectory.Length < Needed)
                    Status = STATUS_BUFFER_TOO_SMALL;
                else {
                    Info = Buffer;
                    RtlZeroMemory(Info, Needed);
                    Info->FileIndex = (ULONG)Index;
                    Info->FileNameLength = Name.Length;
                    RtlCopyMemory(Info->FileName, Name.Buffer, Name.Length);
                    ((WIMFS_CCB *)File->FsContext2)->DirectoryIndex = Index + 1;
                    Bytes = Needed;
                    Status = STATUS_SUCCESS;
                }
            }
            KeReleaseMutex(&Ext->Lock, FALSE);
        }
        break;
    case IRP_MJ_QUERY_VOLUME_INFORMATION:
        Buffer = Irp->AssociatedIrp.SystemBuffer;
        if (!Buffer || !Ext->Mount.Root)
            return Complete(Irp, STATUS_DEVICE_NOT_READY, 0);
        switch (Stack->Parameters.QueryVolume.FsInformationClass) {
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
                Info->FileSystemAttributes = FILE_CASE_PRESERVED_NAMES | FILE_UNICODE_ON_DISK | FILE_READ_ONLY_VOLUME;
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
    case IRP_MJ_QUERY_INFORMATION:
        if (!File || !File->FsContext || !Irp->AssociatedIrp.SystemBuffer)
            return Complete(Irp, STATUS_INVALID_PARAMETER, 0);
        Node = ((WIMFS_FCB *)File->FsContext)->Node;
        Buffer = Irp->AssociatedIrp.SystemBuffer;
        switch (Stack->Parameters.QueryFile.FileInformationClass) {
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
                    Info->StandardInformation.NumberOfLinks = 1;
                    Info->StandardInformation.Directory = Node->IsDirectory;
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
                Info->EndOfFile.QuadPart = Node->MainStreamSize;
                Info->AllocationSize.QuadPart = Node->MainStreamSize;
                Info->NumberOfLinks = 1;
                Info->Directory = Node->IsDirectory;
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
            Request = IoBuildDeviceIoControlRequest(IOCTL_STORAGE_GET_DEVICE_NUMBER,
                Ext->StorageDevice, NULL, 0, &Number, sizeof(Number), FALSE, &Event, &Io);
            if (!Request) { Status = STATUS_INSUFFICIENT_RESOURCES; break; }
            Status = IoCallDriver(Ext->StorageDevice, Request);
            if (Status == STATUS_PENDING) {
                KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
                Status = Io.Status;
            }
            if (NT_SUCCESS(Status)) {
                if (Io.Information < sizeof(Number) ||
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
        else if (!Ext->ControlDevice && Stack->MinorFunction == IRP_MN_USER_FS_REQUEST &&
            Stack->Parameters.FileSystemControl.FsControlCode == FSCTL_DISMOUNT_VOLUME &&
            Irp->RequestorMode == KernelMode)
            Status = DismountVolume(Device);
        else Status = STATUS_INVALID_DEVICE_REQUEST;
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
            /* No completion wait. CLOSE retains the event if still pending. */
        }
        Status = STATUS_SUCCESS;
        break;
    case IRP_MJ_CLOSE:
        if (File && File->FsContext) {
            WIMFS_CCB *Ccb = File->FsContext2;
            KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
            --((WIMFS_FCB *)File->FsContext)->Opens;
            if (Ccb) {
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
            KeReleaseMutex(&Ext->Lock, FALSE);
        }
        Status = STATUS_SUCCESS;
        break;
    case IRP_MJ_WRITE:
        Status = STATUS_MEDIA_WRITE_PROTECTED;
        break;
    case IRP_MJ_SET_INFORMATION:
        if (Stack->Parameters.SetFile.FileInformationClass == FilePositionInformation &&
            File && File->FsContext && Irp->AssociatedIrp.SystemBuffer &&
            Stack->Parameters.SetFile.Length >= sizeof(FILE_POSITION_INFORMATION)) {
            LARGE_INTEGER Position = ((PFILE_POSITION_INFORMATION)
                Irp->AssociatedIrp.SystemBuffer)->CurrentByteOffset;
            if (Position.QuadPart < 0) Status = STATUS_INVALID_PARAMETER;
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
    ObReferenceObject(Device);
    KeAcquireSpinLock(&Ext->AdmissionLock, &Irql);
    if (Ext->AdmissionClosed) {
        KeReleaseSpinLock(&Ext->AdmissionLock, Irql);
        Status = Complete(Irp, STATUS_VOLUME_DISMOUNTED, 0);
        ObDereferenceObject(Device);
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
    StopAndJoinWorkers();
    ASSERT(IsListEmpty(&PagingQueue));
    ASSERT(IsListEmpty(&RetiredQueue));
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
