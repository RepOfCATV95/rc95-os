/*******************************************************************************
*                                                                              *
* ACPI Component Architecture Operating System Layer (OSL) for ReactOS         *
*                                                                              *
*******************************************************************************/

#include "precomp.h"

#include <arc/arc.h>
#include <reactos/drivers/acpi/acpi.h>
#include <pseh/pseh2.h>

#define NDEBUG
#include <debug.h>

#define TAG_ACPI_LOADER_RSDP_TABLE   'RpcA'

static PKINTERRUPT AcpiInterrupt;
static BOOLEAN AcpiInterruptHandlerRegistered = FALSE;
static ACPI_OSD_HANDLER AcpiIrqHandler = NULL;
static PVOID AcpiIrqContext = NULL;
static ULONG AcpiIrqNumber = 0;
static KIRQL AcpiSciIrql;
/* Internal ACPICA locks used by SCI and thread contexts. */
extern ACPI_SPINLOCK AcpiGbl_GpeLock;
extern ACPI_SPINLOCK AcpiGbl_HardwareLock;
extern ACPI_SPINLOCK AcpiGbl_GlobalLockPendingLock;
static CM_PARTIAL_RESOURCE_DESCRIPTOR AcpiSciResource;
static BOOLEAN AcpiSciResourceValid;
static BOOLEAN AcpiSciResourcesProvided;
static VOID AcpiOsUnmapFixedRegisters(VOID);

/* The ACPI PDO's translated SCI is authoritative; its raw GSI may already
 * include a MADT override and must not be translated a second time. */
NTSTATUS
AcpiOsSetInterruptResources(PCM_RESOURCE_LIST Resources)
{
    ULONG i;
    PCM_PARTIAL_RESOURCE_LIST List;

    AcpiSciResourceValid = FALSE;
    AcpiSciResourcesProvided = Resources != NULL;
    if (!Resources || Resources->Count == 0)
        return STATUS_SUCCESS;
    if (Resources->Count != 1)
        return STATUS_INVALID_PARAMETER;

    List = &Resources->List[0].PartialResourceList;
    for (i = 0; i < List->Count; i++)
    {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR Desc = &List->PartialDescriptors[i];
        if (Desc->Type != CmResourceTypeInterrupt)
            continue;
        if (AcpiSciResourceValid || !Desc->u.Interrupt.Vector ||
            !Desc->u.Interrupt.Affinity || Desc->u.Interrupt.Level <= DISPATCH_LEVEL ||
            Desc->u.Interrupt.Level > HIGH_LEVEL)
            return STATUS_INVALID_PARAMETER;
        AcpiSciResource = *Desc;
        AcpiSciResourceValid = TRUE;
    }
    return STATUS_SUCCESS;
}

/* TODO: Replace these local declarations with <ndk/kefuncs.h> once the
 * acpi.sys build context can consume the required NDK dependencies cleanly.
 */
extern NTSYSAPI PLOADER_PARAMETER_BLOCK KeLoaderBlock;
extern NTSYSAPI
PCONFIGURATION_COMPONENT_DATA
NTAPI
KeFindConfigurationNextEntry(
    _In_ PCONFIGURATION_COMPONENT_DATA Child,
    _In_ CONFIGURATION_CLASS Class,
    _In_ CONFIGURATION_TYPE Type,
    _In_opt_ PULONG ComponentKey,
    _Inout_ PCONFIGURATION_COMPONENT_DATA *NextLink);

static ACPI_TABLE_RSDP *AcpiLoaderRsdp = NULL;

/* Track queued ACPICA callbacks so subsystem teardown can drain them. */
typedef struct _ACPI_OS_EXEC_CONTEXT
{
    WORK_QUEUE_ITEM WorkItem;
    KDPC Dpc;
    ACPI_OSD_EXEC_CALLBACK Function;
    void *Context;
    UINT32 SignalUnits;
    BOOLEAN Reserved;
    BOOLEAN InUse;
} ACPI_OS_EXEC_CONTEXT, *PACPI_OS_EXEC_CONTEXT;

static KSPIN_LOCK AcpiOsExecuteLock;
static KEVENT AcpiOsExecuteCompleteEvent;
static ULONG AcpiOsExecuteCount;
/* Protected by AcpiOsExecuteLock; closed before teardown drains callbacks. */
static BOOLEAN AcpiOsExecuteAccepting;
#define ACPI_ISR_WORK_SLOTS 128
static ACPI_OS_EXEC_CONTEXT AcpiIsrWork[ACPI_ISR_WORK_SLOTS];

/* This lock is acquired by the SCI ISR, DPCs and passive workers. Keep
 * it at one common IRQL regardless of which context submits work. */
static KIRQL
AcpiOsLockExecute(VOID)
{
    KIRQL OldIrql;
    KeRaiseIrql(HIGH_LEVEL, &OldIrql);
    KeAcquireSpinLockAtDpcLevel(&AcpiOsExecuteLock);
    return OldIrql;
}

static VOID
AcpiOsUnlockExecute(KIRQL OldIrql)
{
    KeReleaseSpinLockFromDpcLevel(&AcpiOsExecuteLock);
    KeLowerIrql(OldIrql);
}

static VOID
AcpiOsFinishExecute(PACPI_OS_EXEC_CONTEXT ExecContext)
{
    KIRQL OldIrql;
    BOOLEAN Empty;
    BOOLEAN Reserved = ExecContext->Reserved;

    if (!Reserved)
        ExFreePoolWithTag(ExecContext, 'ExcA');

    OldIrql = AcpiOsLockExecute();
    if (Reserved)
        ExecContext->InUse = FALSE;
    ASSERT(AcpiOsExecuteCount != 0);
    Empty = --AcpiOsExecuteCount == 0;
    AcpiOsUnlockExecute(OldIrql);
    if (Empty)
        KeSetEvent(&AcpiOsExecuteCompleteEvent, IO_NO_INCREMENT, FALSE);
}

static
VOID
NTAPI
AcpiOsExecuteWorker(
    _In_ PVOID Parameter)
{
    PACPI_OS_EXEC_CONTEXT ExecContext = Parameter;
    ExecContext->Function(ExecContext->Context);
    AcpiOsFinishExecute(ExecContext);
}

static VOID NTAPI
AcpiOsInterruptWorkDpc(PKDPC Dpc, PVOID Context, PVOID Arg1, PVOID Arg2)
{
    PACPI_OS_EXEC_CONTEXT ExecContext = Context;
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    if (!ExecContext->Function)
    {
        /* A global-lock fixed event must wake its waiter at DPC level,
         * not wait for a possibly blocked system worker pool. */
        AcpiOsSignalSemaphore(ExecContext->Context, ExecContext->SignalUnits);
        AcpiOsFinishExecute(ExecContext);
    }
    else
    {
        ExInitializeWorkItem(&ExecContext->WorkItem, AcpiOsExecuteWorker, ExecContext);
        ExQueueWorkItem(&ExecContext->WorkItem, DelayedWorkQueue);
    }
}

static ACPI_STATUS
AcpiOsQueueInterruptWork(ACPI_OSD_EXEC_CALLBACK Function, PVOID Context, UINT32 Units)
{
    KIRQL OldIrql;
    ULONG i;
    PACPI_OS_EXEC_CONTEXT Entry = NULL;

    OldIrql = AcpiOsLockExecute();
    if (AcpiOsExecuteAccepting && AcpiOsExecuteCount != MAXULONG)
    {
        for (i = 0; i < (Function ? ACPI_ISR_WORK_SLOTS - 4 : ACPI_ISR_WORK_SLOTS); ++i)
        {
            if (!AcpiIsrWork[i].InUse)
            {
                Entry = &AcpiIsrWork[i];
                Entry->InUse = TRUE;
                Entry->Function = Function;
                Entry->Context = Context;
                Entry->SignalUnits = Units;
                ++AcpiOsExecuteCount;
                break;
            }
        }
    }
    AcpiOsUnlockExecute(OldIrql);
    if (!Entry)
        return AE_LIMIT;

    /* Reserved slots are never queued twice, and require no allocation. */
    KeInsertQueueDpc(&Entry->Dpc, NULL, NULL);
    return AE_OK;
}

static
UCHAR
AcpiChecksumBuffer(
    _In_reads_bytes_(Length) const UCHAR *Buffer,
    _In_ ULONG Length)
{
    ULONG Index;
    UCHAR Sum;

    Sum = 0;
    for (Index = 0; Index < Length; ++Index)
        Sum = (UCHAR)(Sum + Buffer[Index]);

    return (UCHAR)(0 - Sum);
}

static
PACPI_BIOS_MULTI_NODE
AcpiGetLoaderAcpiBiosNode(VOID)
{
    PCONFIGURATION_COMPONENT_DATA ComponentEntry = NULL;
    PCONFIGURATION_COMPONENT_DATA Next = NULL;
    PCM_PARTIAL_RESOURCE_LIST ResourceList;

    if (!KeLoaderBlock || !KeLoaderBlock->ConfigurationRoot)
        return NULL;

    ComponentEntry = KeFindConfigurationNextEntry(KeLoaderBlock->ConfigurationRoot,
                                                  AdapterClass,
                                                  MultiFunctionAdapter,
                                                  NULL,
                                                  &Next);
    while (ComponentEntry)
    {
        if ((ComponentEntry->ComponentEntry.Identifier != NULL) &&
            !_stricmp(ComponentEntry->ComponentEntry.Identifier, "ACPI BIOS"))
        {
            break;
        }

        Next = ComponentEntry;
        ComponentEntry = KeFindConfigurationNextEntry(KeLoaderBlock->ConfigurationRoot,
                                                      AdapterClass,
                                                      MultiFunctionAdapter,
                                                      NULL,
                                                      &Next);
    }

    if (!ComponentEntry)
        return NULL;

    ResourceList = ComponentEntry->ConfigurationData;
    if (!ResourceList ||
        (ComponentEntry->ComponentEntry.ConfigurationDataLength <
         FIELD_OFFSET(CM_PARTIAL_RESOURCE_LIST, PartialDescriptors[1]) +
         FIELD_OFFSET(ACPI_BIOS_MULTI_NODE, E820Entry)) ||
        (ResourceList->Count != 1) ||
        (ResourceList->PartialDescriptors[0].Type != CmResourceTypeDeviceSpecific) ||
        (ResourceList->PartialDescriptors[0].u.DeviceSpecificData.DataSize <
         FIELD_OFFSET(ACPI_BIOS_MULTI_NODE, E820Entry)) ||
        (ResourceList->PartialDescriptors[0].u.DeviceSpecificData.DataSize >
         ComponentEntry->ComponentEntry.ConfigurationDataLength - sizeof(CM_PARTIAL_RESOURCE_LIST)))
    {
        DPRINT1("Loader ACPI BIOS node is missing valid device-specific data\n");
        return NULL;
    }

    return (PACPI_BIOS_MULTI_NODE)(ResourceList + 1);
}

static
ACPI_PHYSICAL_ADDRESS
AcpiBuildLoaderRootPointer(VOID)
{
    PACPI_BIOS_MULTI_NODE NodeData;
    ACPI_TABLE_HEADER *RootTable = NULL;
    PHYSICAL_ADDRESS PhysicalAddress;

    if (AcpiLoaderRsdp != NULL)
    {
        PhysicalAddress = MmGetPhysicalAddress(AcpiLoaderRsdp);
        return (ACPI_PHYSICAL_ADDRESS)PhysicalAddress.QuadPart;
    }

    NodeData = AcpiGetLoaderAcpiBiosNode();
    if (!NodeData || (NodeData->RsdtAddress.QuadPart == 0))
        goto Failure;

    RootTable = MmMapIoSpace(NodeData->RsdtAddress, sizeof(*RootTable), MmNonCached);
    if (!RootTable)
    {
        DPRINT1("Unable to map loader ACPI root table at 0x%I64x\n",
                NodeData->RsdtAddress.QuadPart);
        goto Failure;
    }

    AcpiLoaderRsdp = ExAllocatePoolZero(NonPagedPool,
                                        sizeof(*AcpiLoaderRsdp),
                                        TAG_ACPI_LOADER_RSDP_TABLE);
    if (!AcpiLoaderRsdp)
    {
        DPRINT1("Unable to allocate synthetic RSDP for loader ACPI tables\n");
        goto Failure;
    }

    RtlCopyMemory(AcpiLoaderRsdp->Signature,
                  ACPI_SIG_RSDP,
                  sizeof(AcpiLoaderRsdp->Signature));
    RtlCopyMemory(AcpiLoaderRsdp->OemId, "ROS   ", sizeof(AcpiLoaderRsdp->OemId));

    if (RtlEqualMemory(RootTable->Signature, ACPI_SIG_XSDT, ACPI_NAMESEG_SIZE))
    {
        AcpiLoaderRsdp->Revision = 2;
        AcpiLoaderRsdp->Length = sizeof(*AcpiLoaderRsdp);
        AcpiLoaderRsdp->XsdtPhysicalAddress = NodeData->RsdtAddress.QuadPart;
    }
    else if (RtlEqualMemory(RootTable->Signature, ACPI_SIG_RSDT, ACPI_NAMESEG_SIZE))
    {
        if (NodeData->RsdtAddress.QuadPart > MAXULONG)
        {
            DPRINT1("Loader RSDT address does not fit in 32 bits: 0x%I64x\n",
                    NodeData->RsdtAddress.QuadPart);
            goto Failure;
        }

        AcpiLoaderRsdp->Revision = 0;
        AcpiLoaderRsdp->RsdtPhysicalAddress = NodeData->RsdtAddress.LowPart;
    }
    else
    {
        DPRINT1("Loader ACPI root table has unexpected signature '%.4s'\n",
                RootTable->Signature);
        goto Failure;
    }

    AcpiLoaderRsdp->Checksum = AcpiChecksumBuffer((const UCHAR *)AcpiLoaderRsdp,
                                                  ACPI_RSDP_CHECKSUM_LENGTH);
    if (AcpiLoaderRsdp->Revision >= 2)
    {
        AcpiLoaderRsdp->ExtendedChecksum =
            AcpiChecksumBuffer((const UCHAR *)AcpiLoaderRsdp,
                               sizeof(*AcpiLoaderRsdp));
    }

    MmUnmapIoSpace(RootTable, sizeof(*RootTable));
    PhysicalAddress = MmGetPhysicalAddress(AcpiLoaderRsdp);
    return (ACPI_PHYSICAL_ADDRESS)PhysicalAddress.QuadPart;

Failure:
    if (AcpiLoaderRsdp)
    {
        ExFreePoolWithTag(AcpiLoaderRsdp, TAG_ACPI_LOADER_RSDP_TABLE);
        AcpiLoaderRsdp = NULL;
    }
    if (RootTable)
        MmUnmapIoSpace(RootTable, sizeof(*RootTable));
    return 0;
}

ACPI_STATUS
AcpiOsInitialize (void)
{
    ULONG i;
    DPRINT("AcpiOsInitialize called\n");

#ifndef NDEBUG
    /* Verboseness level of the acpica core */
    AcpiDbgLevel = 0x00FFFFFF;
    AcpiDbgLayer = 0xFFFFFFFF;
#endif

    (VOID)AcpiBuildLoaderRootPointer();

    KeInitializeSpinLock(&AcpiOsExecuteLock);
    KeInitializeEvent(&AcpiOsExecuteCompleteEvent, NotificationEvent, TRUE);
    AcpiOsExecuteCount = 0;
    for (i = 0; i < ACPI_ISR_WORK_SLOTS; ++i)
    {
        RtlZeroMemory(&AcpiIsrWork[i], sizeof(AcpiIsrWork[i]));
        AcpiIsrWork[i].Reserved = TRUE;
        KeInitializeDpc(&AcpiIsrWork[i].Dpc, AcpiOsInterruptWorkDpc, &AcpiIsrWork[i]);
    }
    AcpiOsExecuteAccepting = TRUE;

    return AE_OK;
}

ACPI_STATUS
AcpiOsTerminate(void)
{
    KIRQL OldIrql;

    DPRINT("AcpiOsTerminate() called\n");

    /* This routine must be able to wait for the worker queue to drain. */
    if (KeGetCurrentIrql() > APC_LEVEL)
    {
        DPRINT1("AcpiOsTerminate called above APC_LEVEL\n");
        ASSERT(FALSE);
        return AE_ERROR;
    }

    /*
     * Close the queue while holding the same lock used by AcpiOsExecute.
     * This makes rejecting new work and observing the outstanding count
     * atomic with respect to callback submission. A submission which won
     * the lock first is included in the drain; all later submissions fail.
     */
    OldIrql = AcpiOsLockExecute();
    AcpiOsExecuteAccepting = FALSE;
    AcpiOsUnlockExecute(OldIrql);

    if (AcpiInterruptHandlerRegistered && AcpiInterrupt != NULL)
    {
        IoDisconnectInterrupt(AcpiInterrupt);
        AcpiInterrupt = NULL;
        AcpiInterruptHandlerRegistered = FALSE;
    }

    AcpiOsWaitEventsComplete();
    AcpiOsUnmapFixedRegisters();
    AcpiSciIrql = 0;
    AcpiSciResourcesProvided = FALSE;
    AcpiSciResourceValid = FALSE;

    AcpiIrqNumber = 0;
    AcpiIrqHandler = NULL;
    AcpiIrqContext = NULL;

    /*
     * All queued/running OSL work has drained and the interrupt is detached.
     * ACPICA owns and frees its mutexes, semaphores, spinlocks, mappings and
     * table descriptors during its own subsystem shutdown. The synthetic
     * RSDP is OSL-owned, so release it here.
     */
    if (AcpiLoaderRsdp != NULL)
    {
        ExFreePoolWithTag(AcpiLoaderRsdp, TAG_ACPI_LOADER_RSDP_TABLE);
        AcpiLoaderRsdp = NULL;
    }

    return AE_OK;
}

ACPI_PHYSICAL_ADDRESS
AcpiOsGetRootPointer (
    void)
{
    ACPI_PHYSICAL_ADDRESS pa = 0;
    PHYSICAL_ADDRESS PhysicalAddress;

    DPRINT("AcpiOsGetRootPointer\n");

    if (AcpiLoaderRsdp != NULL)
    {
        PhysicalAddress = MmGetPhysicalAddress(AcpiLoaderRsdp);
        return (ACPI_PHYSICAL_ADDRESS)PhysicalAddress.QuadPart;
    }

    AcpiFindRootPointer(&pa);
    return pa;
}

ACPI_STATUS
AcpiOsPredefinedOverride(
    const ACPI_PREDEFINED_NAMES *PredefinedObject,
    ACPI_STRING                 *NewValue)
{
    if (!PredefinedObject || !NewValue)
    {
        DPRINT1("Invalid parameter\n");
        return AE_BAD_PARAMETER;
    }

    /* No override */
    *NewValue = NULL;

    return AE_OK;
}

ACPI_STATUS
AcpiOsTableOverride(
    ACPI_TABLE_HEADER *ExistingTable,
    ACPI_TABLE_HEADER **NewTable)
{
    if (!ExistingTable || !NewTable)
    {
        DPRINT1("Invalid parameter\n");
        return AE_BAD_PARAMETER;
    }

    /* No override */
    *NewTable = NULL;

    return AE_OK;
}

ACPI_STATUS
AcpiOsPhysicalTableOverride(
    ACPI_TABLE_HEADER       *ExistingTable,
    ACPI_PHYSICAL_ADDRESS   *NewAddress,
    UINT32                  *NewTableLength)
{
    if (!ExistingTable || !NewAddress || !NewTableLength)
    {
        DPRINT1("Invalid parameter\n");
        return AE_BAD_PARAMETER;
    }

    /* No override */
    *NewAddress     = 0;
    *NewTableLength = 0;

    return AE_OK;
}

void *
AcpiOsMapMemory (
    ACPI_PHYSICAL_ADDRESS   phys,
    ACPI_SIZE               length)
{
    PHYSICAL_ADDRESS Address;
    PVOID Ptr;

    if (length == 0 || length > MAXULONG ||
        (UINT64)phys > ACPI_UINT64_MAX - ((UINT64)length - 1))
        return NULL;

    DPRINT("AcpiOsMapMemory(phys 0x%p  size 0x%X)\n", phys, length);

    Address.QuadPart = (ULONGLONG)phys;
    /* The synthetic RSDP is backed by nonpaged pool, not MMIO. Avoid
     * creating a second, uncached alias of that RAM on AMD64. */
    if (AcpiLoaderRsdp)
    {
        UINT64 RsdpPhysical = MmGetPhysicalAddress(AcpiLoaderRsdp).QuadPart;
        if (phys >= RsdpPhysical && phys - RsdpPhysical < sizeof(*AcpiLoaderRsdp))
        {
            if (length > sizeof(*AcpiLoaderRsdp) - (phys - RsdpPhysical))
                return NULL;
            return (PUCHAR)AcpiLoaderRsdp + (SIZE_T)(phys - RsdpPhysical);
        }
    }
    Ptr = MmMapIoSpace(Address, length, MmNonCached);
    if (!Ptr)
    {
        DPRINT1("Mapping failed\n");
    }

    return Ptr;
}

void
AcpiOsUnmapMemory (
    void                    *virt,
    ACPI_SIZE               length)
{
    if (!virt || length == 0)
        return;

    if (AcpiLoaderRsdp && (ULONG_PTR)virt >= (ULONG_PTR)AcpiLoaderRsdp &&
        (ULONG_PTR)virt - (ULONG_PTR)AcpiLoaderRsdp < sizeof(*AcpiLoaderRsdp))
        return;

    DPRINT("AcpiOsUnmapMemory(virt %p)\n", virt);
    MmUnmapIoSpace(virt, length);
}

ACPI_STATUS
AcpiOsGetPhysicalAddress(
    void *LogicalAddress,
    ACPI_PHYSICAL_ADDRESS *PhysicalAddress)
{
    PHYSICAL_ADDRESS PhysAddr;

    if (!LogicalAddress || !PhysicalAddress)
    {
        DPRINT1("Bad parameter\n");
        return AE_BAD_PARAMETER;
    }

    PhysAddr = MmGetPhysicalAddress(LogicalAddress);

    *PhysicalAddress = (ACPI_PHYSICAL_ADDRESS)PhysAddr.QuadPart;

    return AE_OK;
}

void *
AcpiOsAllocate (ACPI_SIZE size)
{
    DPRINT("AcpiOsAllocate size %d\n",size);
    return ExAllocatePoolWithTag(NonPagedPool, size, 'ipcA');
}

void
AcpiOsFree(void *ptr)
{
    if (!ptr)
        return;

    ExFreePoolWithTag(ptr, 'ipcA');
}

BOOLEAN
AcpiOsReadable(
    void *Memory,
    ACPI_SIZE Length)
{
    BOOLEAN Ret = FALSE;

    _SEH2_TRY
    {
        ProbeForRead(Memory, Length, sizeof(UCHAR));
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Ret = FALSE;
    }
    _SEH2_END;

    return Ret;
}

BOOLEAN
AcpiOsWritable(
    void *Memory,
    ACPI_SIZE Length)
{
    BOOLEAN Ret = FALSE;

    _SEH2_TRY
    {
        ProbeForWrite(Memory, Length, sizeof(UCHAR));
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Ret = FALSE;
    }
    _SEH2_END;

    return Ret;
}

ACPI_THREAD_ID
AcpiOsGetThreadId (void)
{
    /* Thread ID must be non-zero */
    return (ULONG_PTR)PsGetCurrentThreadId() + 1;
}

ACPI_STATUS
AcpiOsExecute (
    ACPI_EXECUTE_TYPE       Type,
    ACPI_OSD_EXEC_CALLBACK  Function,
    void                    *Context)
{
    PACPI_OS_EXEC_CONTEXT ExecContext;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(Type);

    if (!Function)
        return AE_BAD_PARAMETER;
    if (KeGetCurrentIrql() > DISPATCH_LEVEL)
        return AcpiOsQueueInterruptWork(Function, Context, 0);

    ExecContext = ExAllocatePoolWithTag(NonPagedPool,
                                        sizeof(*ExecContext),
                                        'ExcA');
    if (!ExecContext)
        return AE_NO_MEMORY;

    ExecContext->Reserved = FALSE;
    ExecContext->Function = Function;
    ExecContext->Context = Context;
    ExInitializeWorkItem(&ExecContext->WorkItem,
                         AcpiOsExecuteWorker,
                         ExecContext);

    OldIrql = AcpiOsLockExecute();
    if (!AcpiOsExecuteAccepting)
    {
        AcpiOsUnlockExecute(OldIrql);
        ExFreePoolWithTag(ExecContext, 'ExcA');
        return AE_ERROR;
    }

    if (AcpiOsExecuteCount == MAXULONG)
    {
        AcpiOsUnlockExecute(OldIrql);
        ExFreePoolWithTag(ExecContext, 'ExcA');
        return AE_LIMIT;
    }

    ++AcpiOsExecuteCount;
    AcpiOsUnlockExecute(OldIrql);

    ExQueueWorkItem(&ExecContext->WorkItem, DelayedWorkQueue);
    return AE_OK;
}

void
AcpiOsSleep (UINT64 milliseconds)
{
    LARGE_INTEGER Interval;

    if (KeGetCurrentIrql() > APC_LEVEL)
    {
        DPRINT1("AcpiOsSleep called above APC_LEVEL\n");
        return;
    }

    if (milliseconds > ((ULONGLONG)MAXLONGLONG / 10000))
        milliseconds = (ULONGLONG)MAXLONGLONG / 10000;

    Interval.QuadPart = -(LONGLONG)(milliseconds * 10000);
    if (milliseconds != 0)
        KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

void
AcpiOsStall (UINT32 microseconds)
{
    DPRINT("AcpiOsStall %d\n",microseconds);
    KeStallExecutionProcessor(microseconds);
}

ACPI_STATUS
AcpiOsCreateMutex(
    ACPI_MUTEX *OutHandle)
{
    PFAST_MUTEX Mutex;

    if (!OutHandle)
        return AE_BAD_PARAMETER;
    *OutHandle = NULL;

    Mutex = ExAllocatePoolWithTag(NonPagedPool, sizeof(FAST_MUTEX), 'LpcA');
    if (!Mutex) return AE_NO_MEMORY;

    ExInitializeFastMutex(Mutex);

    *OutHandle = (ACPI_MUTEX)Mutex;

    return AE_OK;
}

void
AcpiOsDeleteMutex(
    ACPI_MUTEX Handle)
{
    if (!Handle)
    {
        DPRINT1("Bad parameter\n");
        return;
    }

    ExFreePoolWithTag(Handle, 'LpcA');
}

ACPI_STATUS
AcpiOsAcquireMutex(
    ACPI_MUTEX Handle,
    UINT16 Timeout)
{
    if (!Handle)
    {
        DPRINT1("Bad parameter\n");
        return AE_BAD_PARAMETER;
    }

    /* Check what the caller wants us to do */
    if (Timeout == ACPI_DO_NOT_WAIT)
    {
        /* Try to acquire without waiting */
        if (!ExTryToAcquireFastMutex((PFAST_MUTEX)Handle))
            return AE_TIME;
    }
    else
    {
        /* Block until we get it */
        ExAcquireFastMutex((PFAST_MUTEX)Handle);
    }

    return AE_OK;
}

void
AcpiOsReleaseMutex(
    ACPI_MUTEX Handle)
{
    if (!Handle)
    {
        DPRINT1("Bad parameter\n");
        return;
    }

    ExReleaseFastMutex((PFAST_MUTEX)Handle);
}

typedef struct _ACPI_SEM {
    UINT32 CurrentUnits;
    UINT32 MaxUnits;
    ULONG WaiterCount;
    BOOLEAN Deleting;
    KEVENT Event;
    KEVENT WaitersDrainedEvent;
    KSPIN_LOCK Lock;
} ACPI_SEM, *PACPI_SEM;

ACPI_STATUS
AcpiOsCreateSemaphore(
    UINT32 MaxUnits,
    UINT32 InitialUnits,
    ACPI_SEMAPHORE *OutHandle)
{
    PACPI_SEM Sem;

    if (!OutHandle || MaxUnits == 0 || InitialUnits > MaxUnits)
    {
        DPRINT1("Invalid semaphore parameters\n");
        return AE_BAD_PARAMETER;
    }

    *OutHandle = NULL;
    Sem = ExAllocatePoolWithTag(NonPagedPool, sizeof(ACPI_SEM), 'LpcA');
    if (!Sem)
        return AE_NO_MEMORY;

    Sem->CurrentUnits = InitialUnits;
    Sem->MaxUnits = MaxUnits;
    Sem->WaiterCount = 0;
    Sem->Deleting = FALSE;
    KeInitializeEvent(&Sem->Event, NotificationEvent, InitialUnits != 0);
    KeInitializeEvent(&Sem->WaitersDrainedEvent, NotificationEvent, TRUE);
    KeInitializeSpinLock(&Sem->Lock);

    *OutHandle = (ACPI_SEMAPHORE)Sem;
    return AE_OK;
}

ACPI_STATUS
AcpiOsDeleteSemaphore(
    ACPI_SEMAPHORE Handle)
{
    PACPI_SEM Sem = Handle;
    KIRQL OldIrql;
    BOOLEAN WaitForWaiters;

    if (!Handle)
        return AE_BAD_PARAMETER;
    if (KeGetCurrentIrql() > APC_LEVEL)
    {
        DPRINT1("AcpiOsDeleteSemaphore requires APC_LEVEL or lower\n");
        return AE_ERROR;
    }

    KeAcquireSpinLock(&Sem->Lock, &OldIrql);
    if (Sem->Deleting)
    {
        KeReleaseSpinLock(&Sem->Lock, OldIrql);
        return AE_ERROR;
    }

    /* Stop new operations and wake every thread blocked on Event. */
    Sem->Deleting = TRUE;
    WaitForWaiters = (Sem->WaiterCount != 0);
    if (WaitForWaiters)
        KeSetEvent(&Sem->Event, IO_NO_INCREMENT, FALSE);
    KeReleaseSpinLock(&Sem->Lock, OldIrql);

    if (WaitForWaiters)
    {
        KeWaitForSingleObject(&Sem->WaitersDrainedEvent,
                              Executive,
                              KernelMode,
                              FALSE,
                              NULL);
    }

    ExFreePoolWithTag(Sem, 'LpcA');
    return AE_OK;
}

ACPI_STATUS
AcpiOsWaitSemaphore(
    ACPI_SEMAPHORE Handle,
    UINT32 Units,
    UINT16 Timeout)
{
    PACPI_SEM Sem = Handle;
    KIRQL OldIrql;
    LARGE_INTEGER RemainingTime;
    ULONGLONG Deadline = 0;
    NTSTATUS WaitStatus;
    BOOLEAN RegisteredWaiter = FALSE;
    ACPI_STATUS Status = AE_ERROR;

    if (!Handle)
        return AE_BAD_PARAMETER;
    if (Units == 0)
        return AE_OK;

    if (Timeout != ACPI_WAIT_FOREVER && Timeout != ACPI_DO_NOT_WAIT)
        Deadline = KeQueryInterruptTime() + ((ULONGLONG)Timeout * 10000);

    KeAcquireSpinLock(&Sem->Lock, &OldIrql);
    if (Sem->Deleting || Units > Sem->MaxUnits)
    {
        KeReleaseSpinLock(&Sem->Lock, OldIrql);
        return AE_BAD_PARAMETER;
    }

    while (Sem->CurrentUnits < Units)
    {
        if (Timeout == ACPI_DO_NOT_WAIT)
        {
            KeReleaseSpinLock(&Sem->Lock, OldIrql);
            return AE_TIME;
        }

        if (!RegisteredWaiter)
        {
            ++Sem->WaiterCount;
            KeClearEvent(&Sem->WaitersDrainedEvent);
            RegisteredWaiter = TRUE;
        }

        /*
         * NotificationEvent wakes all waiters on deletion. Clear it while
         * holding the semaphore lock so a concurrent signal cannot be lost.
         */
        KeClearEvent(&Sem->Event);
        KeReleaseSpinLock(&Sem->Lock, OldIrql);

        if (Timeout == ACPI_WAIT_FOREVER)
        {
            WaitStatus = KeWaitForSingleObject(&Sem->Event, Executive,
                                               KernelMode, FALSE, NULL);
        }
        else
        {
            ULONGLONG Now = KeQueryInterruptTime();
            if (Now >= Deadline)
                WaitStatus = STATUS_TIMEOUT;
            else
            {
                RemainingTime.QuadPart = -(LONGLONG)(Deadline - Now);
                WaitStatus = KeWaitForSingleObject(&Sem->Event, Executive,
                                                   KernelMode, FALSE,
                                                   &RemainingTime);
            }
        }

        KeAcquireSpinLock(&Sem->Lock, &OldIrql);

        if (Sem->Deleting)
        {
            Status = AE_ERROR;
            break;
        }

        if (WaitStatus == STATUS_TIMEOUT)
        {
            Status = AE_TIME;
            break;
        }

        if (!NT_SUCCESS(WaitStatus))
        {
            Status = AE_ERROR;
            break;
        }
    }

    if (Sem->Deleting)
        Status = AE_ERROR;
    else if (Sem->CurrentUnits >= Units)
    {
        Sem->CurrentUnits -= Units;
        if (Sem->CurrentUnits != 0)
            KeSetEvent(&Sem->Event, IO_NO_INCREMENT, FALSE);
        else
            KeClearEvent(&Sem->Event);
        Status = AE_OK;
    }
    else if (!RegisteredWaiter)
        Status = (Timeout == ACPI_DO_NOT_WAIT) ? AE_TIME : AE_ERROR;

    if (RegisteredWaiter)
    {
        ASSERT(Sem->WaiterCount != 0);
        if (--Sem->WaiterCount == 0)
            KeSetEvent(&Sem->WaitersDrainedEvent, IO_NO_INCREMENT, FALSE);
    }

    KeReleaseSpinLock(&Sem->Lock, OldIrql);
    return Status;
}

ACPI_STATUS
AcpiOsSignalSemaphore(
    ACPI_SEMAPHORE Handle,
    UINT32 Units)
{
    PACPI_SEM Sem = Handle;
    KIRQL OldIrql;

    if (!Handle)
        return AE_BAD_PARAMETER;
    if (Units == 0)
        return AE_OK;
    if (KeGetCurrentIrql() > DISPATCH_LEVEL)
        return AcpiOsQueueInterruptWork(NULL, Handle, Units);

    KeAcquireSpinLock(&Sem->Lock, &OldIrql);
    if (Sem->Deleting)
    {
        KeReleaseSpinLock(&Sem->Lock, OldIrql);
        return AE_ERROR;
    }

    if (Units > (Sem->MaxUnits - Sem->CurrentUnits))
    {
        KeReleaseSpinLock(&Sem->Lock, OldIrql);
        return AE_LIMIT;
    }

    Sem->CurrentUnits += Units;
    KeSetEvent(&Sem->Event, IO_NO_INCREMENT, FALSE);
    KeReleaseSpinLock(&Sem->Lock, OldIrql);

    return AE_OK;
}

ACPI_STATUS
AcpiOsCreateLock(
    ACPI_SPINLOCK *OutHandle)
{
    PKSPIN_LOCK SpinLock;

    if (!OutHandle)
        return AE_BAD_PARAMETER;
    *OutHandle = NULL;

    SpinLock = ExAllocatePoolWithTag(NonPagedPool, sizeof(KSPIN_LOCK), 'LpcA');
    if (!SpinLock) return AE_NO_MEMORY;

    KeInitializeSpinLock(SpinLock);

    *OutHandle = (ACPI_SPINLOCK)SpinLock;

    return AE_OK;
}

void
AcpiOsDeleteLock(
    ACPI_SPINLOCK Handle)
{
    if (!Handle)
    {
        DPRINT1("Bad parameter\n");
        return;
    }

    ExFreePoolWithTag(Handle, 'LpcA');
}

ACPI_CPU_FLAGS
AcpiOsAcquireLock(
    ACPI_SPINLOCK Handle)
{
    KIRQL OldIrql, TargetIrql;

    if (!Handle)
        return 0;

    OldIrql = KeGetCurrentIrql();
    TargetIrql = DISPATCH_LEVEL;
    /* These locks are also used by the SCI ISR. Raising only to DPC
     * level lets the SCI preempt the same CPU while it owns the lock. */
    if (Handle == AcpiGbl_GpeLock || Handle == AcpiGbl_HardwareLock ||
        Handle == AcpiGbl_GlobalLockPendingLock)
        TargetIrql = AcpiSciIrql > TargetIrql ? AcpiSciIrql : TargetIrql;
    if (OldIrql < TargetIrql)
        KeRaiseIrql(TargetIrql, &OldIrql);
    KeAcquireSpinLockAtDpcLevel((PKSPIN_LOCK)Handle);
    return (ACPI_CPU_FLAGS)OldIrql;
}

void
AcpiOsReleaseLock(
    ACPI_SPINLOCK Handle,
    ACPI_CPU_FLAGS Flags)
{
    if (!Handle)
        return;

    KeReleaseSpinLockFromDpcLevel((PKSPIN_LOCK)Handle);
    if (KeGetCurrentIrql() > (KIRQL)Flags)
        KeLowerIrql((KIRQL)Flags);
}

/* Fixed/GPE registers can be accessed under the SCI spin locks. Map
 * memory-backed FADT banks once before connecting the ISR. */
typedef struct _ACPI_FIXED_MAPPING
{
    UINT64 Address;
    ULONG Length;
    PVOID Mapping;
} ACPI_FIXED_MAPPING;

static ACPI_FIXED_MAPPING AcpiFixedMappings[8];

static VOID
AcpiOsUnmapFixedRegisters(VOID)
{
    ULONG i;
    for (i = 0; i < RTL_NUMBER_OF(AcpiFixedMappings); i++)
    {
        if (AcpiFixedMappings[i].Mapping)
            MmUnmapIoSpace(AcpiFixedMappings[i].Mapping, AcpiFixedMappings[i].Length);
    }
    RtlZeroMemory(AcpiFixedMappings, sizeof(AcpiFixedMappings));
}

static ACPI_STATUS
AcpiOsMapFixedRegisters(VOID)
{
    ACPI_GENERIC_ADDRESS *Registers[] =
    {
        &AcpiGbl_FADT.XPm1aEventBlock, &AcpiGbl_FADT.XPm1bEventBlock,
        &AcpiGbl_FADT.XPm1aControlBlock, &AcpiGbl_FADT.XPm1bControlBlock,
        &AcpiGbl_FADT.XPm2ControlBlock, &AcpiGbl_FADT.XPmTimerBlock,
        &AcpiGbl_FADT.XGpe0Block, &AcpiGbl_FADT.XGpe1Block
    };
    ULONG Lengths[] =
    {
        AcpiGbl_FADT.Pm1EventLength, AcpiGbl_FADT.Pm1EventLength,
        AcpiGbl_FADT.Pm1ControlLength, AcpiGbl_FADT.Pm1ControlLength,
        AcpiGbl_FADT.Pm2ControlLength, AcpiGbl_FADT.PmTimerLength,
        AcpiGbl_FADT.Gpe0BlockLength, AcpiGbl_FADT.Gpe1BlockLength
    };
    ULONG i;
    PHYSICAL_ADDRESS Address;

    for (i = 0; i < RTL_NUMBER_OF(Registers); i++)
    {
        if (Registers[i]->SpaceId != ACPI_ADR_SPACE_SYSTEM_MEMORY ||
            !Registers[i]->Address || !Lengths[i] || AcpiFixedMappings[i].Mapping)
            continue;
        if (Registers[i]->Address > ACPI_UINT64_MAX - (Lengths[i] - 1))
            goto Failure;

        Address.QuadPart = Registers[i]->Address;
        AcpiFixedMappings[i].Mapping = MmMapIoSpace(Address, Lengths[i], MmNonCached);
        if (!AcpiFixedMappings[i].Mapping)
            goto Failure;
        AcpiFixedMappings[i].Address = Registers[i]->Address;
        AcpiFixedMappings[i].Length = Lengths[i];
    }
    return AE_OK;

Failure:
    AcpiOsUnmapFixedRegisters();
    return AE_NO_MEMORY;
}

static PVOID
AcpiOsFindFixedMapping(UINT64 Address, ULONG Length)
{
    ULONG i;
    for (i = 0; i < RTL_NUMBER_OF(AcpiFixedMappings); i++)
    {
        ACPI_FIXED_MAPPING *Range = &AcpiFixedMappings[i];
        if (Range->Mapping && Address >= Range->Address &&
            Address - Range->Address < Range->Length &&
            Length <= Range->Length - (Address - Range->Address))
            return (PUCHAR)Range->Mapping + (SIZE_T)(Address - Range->Address);
    }
    return NULL;
}

BOOLEAN NTAPI
OslIsrStub(
  PKINTERRUPT Interrupt,
  PVOID ServiceContext)
{
  INT32 Status;

  if (!AcpiIrqHandler)
      return FALSE;

  Status = (*AcpiIrqHandler)(AcpiIrqContext);

  if (Status == ACPI_INTERRUPT_HANDLED)
    return TRUE;
  else
    return FALSE;
}

UINT32
AcpiOsInstallInterruptHandler (
    UINT32                  InterruptNumber,
    ACPI_OSD_HANDLER        ServiceRoutine,
    void                    *Context)
{
    ULONG Vector;
    KIRQL DIrql;
    KAFFINITY Affinity;
    KINTERRUPT_MODE Mode = LevelSensitive;
    BOOLEAN Share = TRUE;
    NTSTATUS Status;

    if (AcpiInterruptHandlerRegistered)
    {
        DPRINT1("Reregister interrupt attempt failed\n");
        return AE_ALREADY_EXISTS;
    }

    if (!ServiceRoutine)
    {
        DPRINT1("Bad parameter\n");
        return AE_BAD_PARAMETER;
    }

    DPRINT("AcpiOsInstallInterruptHandler()\n");
    if (AcpiSciResourceValid)
    {
        Vector = AcpiSciResource.u.Interrupt.Vector;
        DIrql = (KIRQL)AcpiSciResource.u.Interrupt.Level;
        Affinity = AcpiSciResource.u.Interrupt.Affinity;
        Mode = (AcpiSciResource.Flags & CM_RESOURCE_INTERRUPT_LATCHED) ? Latched : LevelSensitive;
        Share = AcpiSciResource.ShareDisposition == CmResourceShareShared;
    }
    else if (!AcpiSciResourcesProvided)
    {
        Vector = HalGetInterruptVector(Internal, 0, InterruptNumber,
                                       InterruptNumber, &DIrql, &Affinity);
    }
    else
        return AE_NOT_FOUND;

    if (!Vector || !Affinity || DIrql <= DISPATCH_LEVEL || DIrql > HIGH_LEVEL)
        return AE_BAD_PARAMETER;
#ifdef _M_AMD64
    if (Vector > 0xFF || (Vector >> 4) != DIrql)
        return AE_BAD_PARAMETER;
#endif

    if (ACPI_FAILURE(AcpiOsMapFixedRegisters()))
        return AE_NO_MEMORY;
    AcpiSciIrql = DIrql;

    AcpiIrqNumber = InterruptNumber;
    AcpiIrqHandler = ServiceRoutine;
    AcpiIrqContext = Context;

    Status = IoConnectInterrupt(
        &AcpiInterrupt,
        OslIsrStub,
        NULL,
        NULL,
        Vector,
        DIrql,
        DIrql,
        Mode,
        Share,
        Affinity,
        FALSE);

    if (!NT_SUCCESS(Status))
    {
        AcpiInterrupt = NULL;
        AcpiSciIrql = 0;
        AcpiOsUnmapFixedRegisters();
        AcpiIrqNumber = 0;
        AcpiIrqHandler = NULL;
        AcpiIrqContext = NULL;
        AcpiInterruptHandlerRegistered = FALSE;
        DPRINT("Could not connect to interrupt %d\n", Vector);
        return AE_ERROR;
    }

    AcpiIrqNumber = InterruptNumber;
    AcpiIrqHandler = ServiceRoutine;
    AcpiIrqContext = Context;
    AcpiInterruptHandlerRegistered = TRUE;
    return AE_OK;
}

ACPI_STATUS
AcpiOsRemoveInterruptHandler (
    UINT32                  InterruptNumber,
    ACPI_OSD_HANDLER        ServiceRoutine)
{
    DPRINT("AcpiOsRemoveInterruptHandler()\n");

    if (!ServiceRoutine)
    {
        DPRINT1("Bad parameter\n");
        return AE_BAD_PARAMETER;
    }

    if (AcpiInterruptHandlerRegistered)
    {
        if (InterruptNumber != AcpiIrqNumber || ServiceRoutine != AcpiIrqHandler)
            return AE_BAD_PARAMETER;

        IoDisconnectInterrupt(AcpiInterrupt);
        AcpiInterrupt = NULL;
        AcpiSciIrql = 0;
        AcpiIrqNumber = 0;
        AcpiIrqHandler = NULL;
        AcpiIrqContext = NULL;
        AcpiInterruptHandlerRegistered = FALSE;
    }
    else
    {
        DPRINT1("Trying to remove non-existing interrupt handler\n");
        return AE_NOT_EXIST;
    }

    return AE_OK;
}

ACPI_STATUS
AcpiOsReadMemory (
    ACPI_PHYSICAL_ADDRESS   Address,
    UINT64                  *Value,
    UINT32                  Width)
{
    PHYSICAL_ADDRESS PhysicalAddress;
    PVOID Mapping;
    ULONG Length;
    BOOLEAN TemporaryMapping = FALSE;

    if (!Value || (Width != 8 && Width != 16 && Width != 32 && Width != 64))
        return AE_BAD_PARAMETER;

    Length = Width >> 3;
    if ((UINT64)Address > ACPI_UINT64_MAX - (Length - 1))
        return AE_BAD_PARAMETER;

    Mapping = AcpiOsFindFixedMapping(Address, Length);
    if (!Mapping)
    {
        if (KeGetCurrentIrql() > DISPATCH_LEVEL)
            return AE_ERROR;
        PhysicalAddress.QuadPart = Address;
        Mapping = MmMapIoSpace(PhysicalAddress, Length, MmNonCached);
        if (!Mapping)
            return AE_NO_MEMORY;
        TemporaryMapping = TRUE;
    }

    switch (Width)
    {
    case 8:  *Value = READ_REGISTER_UCHAR((PUCHAR)Mapping); break;
    case 16: *Value = READ_REGISTER_USHORT((PUSHORT)Mapping); break;
    case 32: *Value = READ_REGISTER_ULONG((PULONG)Mapping); break;
    default:
        *Value = (UINT64)READ_REGISTER_ULONG((PULONG)Mapping);
        *Value |= ((UINT64)READ_REGISTER_ULONG((PULONG)((PUCHAR)Mapping + sizeof(ULONG))) << 32);
        break;
    }

    if (TemporaryMapping)
        MmUnmapIoSpace(Mapping, Length);
    return AE_OK;
}

ACPI_STATUS
AcpiOsWriteMemory (
    ACPI_PHYSICAL_ADDRESS   Address,
    UINT64                  Value,
    UINT32                  Width)
{
    PHYSICAL_ADDRESS PhysicalAddress;
    PVOID Mapping;
    ULONG Length;
    BOOLEAN TemporaryMapping = FALSE;

    if (Width != 8 && Width != 16 && Width != 32 && Width != 64)
        return AE_BAD_PARAMETER;

    Length = Width >> 3;
    if ((UINT64)Address > ACPI_UINT64_MAX - (Length - 1))
        return AE_BAD_PARAMETER;

    Mapping = AcpiOsFindFixedMapping(Address, Length);
    if (!Mapping)
    {
        if (KeGetCurrentIrql() > DISPATCH_LEVEL)
            return AE_ERROR;
        PhysicalAddress.QuadPart = Address;
        Mapping = MmMapIoSpace(PhysicalAddress, Length, MmNonCached);
        if (!Mapping)
            return AE_NO_MEMORY;
        TemporaryMapping = TRUE;
    }

    switch (Width)
    {
    case 8:  WRITE_REGISTER_UCHAR((PUCHAR)Mapping, (UCHAR)Value); break;
    case 16: WRITE_REGISTER_USHORT((PUSHORT)Mapping, (USHORT)Value); break;
    case 32: WRITE_REGISTER_ULONG((PULONG)Mapping, (ULONG)Value); break;
    default:
        WRITE_REGISTER_ULONG((PULONG)Mapping, (ULONG)Value);
        WRITE_REGISTER_ULONG((PULONG)((PUCHAR)Mapping + sizeof(ULONG)), (ULONG)(Value >> 32));
        break;
    }

    if (TemporaryMapping)
        MmUnmapIoSpace(Mapping, Length);
    return AE_OK;
}

ACPI_STATUS
AcpiOsReadPort (
    ACPI_IO_ADDRESS         Address,
    UINT32                  *Value,
    UINT32                  Width)
{
    if (!Value || (Width != 8 && Width != 16 && Width != 32) ||
        Address > 0xFFFF || (Width / 8 - 1) > 0xFFFF - Address)
        return AE_BAD_PARAMETER;

    DPRINT("AcpiOsReadPort %p, width %d\n",Address,Width);

    switch (Width)
    {
    case 8:
        *Value = READ_PORT_UCHAR((PUCHAR)(ULONG_PTR)Address);
        break;

    case 16:
        *Value = READ_PORT_USHORT((PUSHORT)(ULONG_PTR)Address);
        break;

    case 32:
        *Value = READ_PORT_ULONG((PULONG)(ULONG_PTR)Address);
        break;

    default:
        DPRINT1("AcpiOsReadPort got bad width: %d\n",Width);
        return (AE_BAD_PARAMETER);
        break;
    }
    return (AE_OK);
}

ACPI_STATUS
AcpiOsWritePort (
    ACPI_IO_ADDRESS         Address,
    UINT32                  Value,
    UINT32                  Width)
{
    if ((Width != 8 && Width != 16 && Width != 32) ||
        Address > 0xFFFF || (Width / 8 - 1) > 0xFFFF - Address)
        return AE_BAD_PARAMETER;

    DPRINT("AcpiOsWritePort %p, width %d\n",Address,Width);
    switch (Width)
    {
    case 8:
        WRITE_PORT_UCHAR((PUCHAR)(ULONG_PTR)Address, Value);
        break;

    case 16:
        WRITE_PORT_USHORT((PUSHORT)(ULONG_PTR)Address, Value);
        break;

    case 32:
        WRITE_PORT_ULONG((PULONG)(ULONG_PTR)Address, Value);
        break;

    default:
        DPRINT1("AcpiOsWritePort got bad width: %d\n",Width);
        return (AE_BAD_PARAMETER);
        break;
    }
    return (AE_OK);
}

BOOLEAN
OslIsPciDevicePresent(ULONG BusNumber, ULONG SlotNumber)
{
    UINT32 ReadLength;
    PCI_COMMON_CONFIG PciConfig;

    /* Detect device presence by reading the PCI configuration space */

    ReadLength = HalGetBusDataByOffset(PCIConfiguration,
                                       BusNumber,
                                       SlotNumber,
                                       &PciConfig,
                                       0,
                                       sizeof(PciConfig.VendorID));
    if (ReadLength == 0)
    {
        DPRINT("PCI device is not present\n");
        return FALSE;
    }

    if (ReadLength < sizeof(PciConfig.VendorID))
        return FALSE;

    if (PciConfig.VendorID == PCI_INVALID_VENDORID)
    {
        DPRINT("Invalid vendor ID in PCI configuration space\n");
        return FALSE;
    }

    DPRINT("PCI device is present\n");

    return TRUE;
}

ACPI_STATUS
AcpiOsReadPciConfiguration (
    ACPI_PCI_ID             *PciId,
    UINT32                  Reg,
    UINT64                  *Value,
    UINT32                  Width)
{
    PCI_SLOT_NUMBER slot;
    ULONG Length;

    if (!PciId || !Value || PciId->Segment != 0 || PciId->Bus > 255 ||
        PciId->Device > 31 || PciId->Function > 7 ||
        (Width != 8 && Width != 16 && Width != 32 && Width != 64))
        return AE_BAD_PARAMETER;
    Length = Width >> 3;
    if (Reg > 256 - Length)
        return AE_BAD_PARAMETER;

    *Value = 0;
    slot.u.AsULONG = 0;
    slot.u.bits.DeviceNumber = PciId->Device;
    slot.u.bits.FunctionNumber = PciId->Function;

    DPRINT("AcpiOsReadPciConfiguration, slot=0x%X, func=0x%X\n", slot.u.AsULONG, Reg);

    if (!OslIsPciDevicePresent(PciId->Bus, slot.u.AsULONG))
        return AE_NOT_FOUND;

    /* Width is in BITS */
    if (HalGetBusDataByOffset(PCIConfiguration,
                              PciId->Bus,
                              slot.u.AsULONG,
                              Value,
                              Reg,
                              Length) != Length)
        return AE_ERROR;

    return AE_OK;
}

ACPI_STATUS
AcpiOsWritePciConfiguration (
    ACPI_PCI_ID              *PciId,
    UINT32                   Reg,
    UINT64                   Value,
    UINT32                   Width)
{
    UINT64 buf = Value;
    PCI_SLOT_NUMBER slot;
    ULONG Length;

    if (!PciId || PciId->Segment != 0 || PciId->Bus > 255 ||
        PciId->Device > 31 || PciId->Function > 7 ||
        (Width != 8 && Width != 16 && Width != 32 && Width != 64))
        return AE_BAD_PARAMETER;
    Length = Width >> 3;
    if (Reg > 256 - Length)
        return AE_BAD_PARAMETER;

    slot.u.AsULONG = 0;
    slot.u.bits.DeviceNumber = PciId->Device;
    slot.u.bits.FunctionNumber = PciId->Function;

    DPRINT("AcpiOsWritePciConfiguration, slot=0x%x\n", slot.u.AsULONG);
    if (!OslIsPciDevicePresent(PciId->Bus, slot.u.AsULONG))
        return AE_NOT_FOUND;

    /* Width is in BITS */
    if (HalSetBusDataByOffset(PCIConfiguration,
                              PciId->Bus,
                              slot.u.AsULONG,
                              &buf,
                              Reg,
                              Length) != Length)
        return AE_ERROR;

    return AE_OK;
}

void ACPI_INTERNAL_VAR_XFACE
AcpiOsPrintf (
    const char              *Fmt,
    ...)
{
    va_list                 Args;
    va_start (Args, Fmt);

    AcpiOsVprintf (Fmt, Args);

    va_end (Args);
    return;
}

void
AcpiOsVprintf (
    const char              *Fmt,
    va_list                 Args)
{
#ifndef NDEBUG
    vDbgPrintEx (-1, DPFLTR_ERROR_LEVEL, Fmt, Args);
#endif
    return;
}

void
AcpiOsRedirectOutput(
    void *Destination)
{
    /* No-op */
    DPRINT1("Output redirection not supported\n");
}

UINT64
AcpiOsGetTimer(
    void)
{
    /* ACPICA timeouts are relative to boot, not wall-clock time. */
    return KeQueryInterruptTime();
}

void
AcpiOsWaitEventsComplete(void)
{
    /*
     * ACPICA invokes this before teardown/reconfiguration. Drain callbacks
     * before allowing the subsystem state they use to be released.
     */
    if (KeGetCurrentIrql() > APC_LEVEL)
    {
        DPRINT1("AcpiOsWaitEventsComplete called above APC_LEVEL\n");
        ASSERT(FALSE);
        return;
    }

    for (;;)
    {
        BOOLEAN Empty;
        KIRQL OldIrql;
        LARGE_INTEGER Timeout;

        KeClearEvent(&AcpiOsExecuteCompleteEvent);
        OldIrql = AcpiOsLockExecute();
        Empty = AcpiOsExecuteCount == 0;
        AcpiOsUnlockExecute(OldIrql);
        if (Empty)
            break;

        /* Another draining thread can clear the notification event.
         * Recheck the count even if a notification was missed. */
        Timeout.QuadPart = -100000;
        KeWaitForSingleObject(&AcpiOsExecuteCompleteEvent,
                              Executive, KernelMode, FALSE, &Timeout);
    }
}

ACPI_STATUS
AcpiOsSignal (
    UINT32                  Function,
    void                    *Info)
{
    ACPI_SIGNAL_FATAL_INFO *FatalInfo = Info;

    switch (Function)
    {
    case ACPI_SIGNAL_FATAL:
        if (Info)
            DPRINT1 ("AcpiOsBreakpoint: %d %d %d ****\n", FatalInfo->Type, FatalInfo->Code, FatalInfo->Argument);
        else
            DPRINT1 ("AcpiOsBreakpoint ****\n");
        break;
    case ACPI_SIGNAL_BREAKPOINT:
        if (Info)
            DPRINT1 ("AcpiOsBreakpoint: %s ****\n", Info);
        else
            DPRINT1 ("AcpiOsBreakpoint ****\n");
        break;
    }

    ASSERT(FALSE);

    return (AE_OK);
}

ACPI_STATUS
AcpiOsEnterSleep(
    UINT8 SleepState,
    UINT32 RegaValue,
    UINT32 RegbValue)
{
    DPRINT1("Entering sleep state S%u.\n", SleepState);
    return AE_OK;
}

ACPI_STATUS
AcpiOsGetLine(
    char *Buffer,
    UINT32 BufferLength,
    UINT32 *BytesRead)
{
    DPRINT1("File reading not supported\n");
    return AE_ERROR;
}
