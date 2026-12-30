/*
 * PROJECT:         ReactOS HAL
 * LICENSE:         BSD - See COPYING.ARM in the top level directory
 * FILE:            hal/halx86/acpi/halacpi.c
 * PURPOSE:         HAL ACPI Code
 * PROGRAMMERS:     ReactOS Portable Systems Group
 */

/* INCLUDES *******************************************************************/

#include <hal.h>
#define NDEBUG
#include <debug.h>

/* ACPI copies are CPU-accessed HAL heap pages, not ISA DMA buffers.
 * The native WIM loader may already occupy the first 16 MiB. Preserve
 * the legacy x86 limit, but allow AMD64 phase-zero allocations below 4 GiB. */
#ifdef _M_AMD64
#define HALP_ACPI_CACHE_MAX_ADDRESS 0x100000000ULL
#else
#define HALP_ACPI_CACHE_MAX_ADDRESS 0x1000000ULL
#endif

#undef HalSetWakeEnable
#undef HalSetWakeAlarm

/* The RC95LDR native AMD64 configuration-tree serializer uses these wire
 * offsets independently of the compiler it was built with. */
#ifdef _M_AMD64
C_ASSERT(sizeof(CM_PARTIAL_RESOURCE_LIST) == 28);
C_ASSERT(FIELD_OFFSET(CM_PARTIAL_RESOURCE_LIST, PartialDescriptors) == 8);
C_ASSERT(FIELD_OFFSET(CM_PARTIAL_RESOURCE_DESCRIPTOR, u.DeviceSpecificData.DataSize) == 4);
C_ASSERT(FIELD_OFFSET(ACPI_BIOS_MULTI_NODE, E820Entry) == 16);
C_ASSERT(sizeof(ACPI_E820_ENTRY) == 24);
#endif

/* GLOBALS ********************************************************************/

LIST_ENTRY HalpAcpiTableCacheList;
FAST_MUTEX HalpAcpiTableCacheLock;
static BOOLEAN HalpAcpiTableCacheInitialized;

BOOLEAN HalpProcessedACPIPhase0;
BOOLEAN HalpPhysicalMemoryMayAppearAbove4GB;

FADT HalpFixedAcpiDescTable;
PDEBUG_PORT_TABLE HalpDebugPortTable;
PACPI_SRAT HalpAcpiSrat;
PBOOT_TABLE HalpSimpleBootFlagTable;

PHYSICAL_ADDRESS HalpMaxHotPlugMemoryAddress;
PHARDWARE_PTE HalpPteForFlush;
PVOID HalpVirtAddrForFlush;

PACPI_BIOS_MULTI_NODE HalpAcpiMultiNode;

LIST_ENTRY HalpAcpiTableMatchList;

ULONG HalpInvalidAcpiTable;

ULONG HalpPicVectorRedirect[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

/* This determines the HAL type */
BOOLEAN HalDisableFirmwareMapper = TRUE;
PWCHAR HalHardwareIdString = L"acpipic_up";
PWCHAR HalName = L"ACPI Compatible Eisa/Isa HAL";

/* PRIVATE FUNCTIONS **********************************************************/

PDESCRIPTION_HEADER
NTAPI
HalpAcpiGetCachedTable(IN ULONG Signature)
{
    PLIST_ENTRY ListHead, NextEntry;
    PACPI_CACHED_TABLE CachedTable;

    /* Loop cached tables */
    ListHead = &HalpAcpiTableCacheList;
    NextEntry = ListHead->Flink;
    while (NextEntry != ListHead)
    {
        /* Get the table */
        CachedTable = CONTAINING_RECORD(NextEntry, ACPI_CACHED_TABLE, Links);

        /* Compare signatures */
        if (CachedTable->Header.Signature == Signature) return &CachedTable->Header;

        /* Keep going */
        NextEntry = NextEntry->Flink;
    }

    /* Nothing found */
    return NULL;
}

VOID
NTAPI
HalpAcpiCacheTable(IN PDESCRIPTION_HEADER TableHeader)
{
    PACPI_CACHED_TABLE CachedTable;

    /* Get the cached table and link it */
    CachedTable = CONTAINING_RECORD(TableHeader, ACPI_CACHED_TABLE, Header);
    InsertTailList(&HalpAcpiTableCacheList, &CachedTable->Links);
}

/* A physical ACPI table need not start on a page boundary. Keep the
 * mapped page count and the byte length passed to Mm in agreement. */
#define HALP_ACPI_MAX_TABLE_LENGTH (16u * 1024u * 1024u)

static BOOLEAN
HalpAcpiValidLength(ULONG Length)
{
    return Length >= sizeof(DESCRIPTION_HEADER) &&
           Length <= HALP_ACPI_MAX_TABLE_LENGTH;
}

static PVOID
HalpAcpiMapPages(PLOADER_PARAMETER_BLOCK LoaderBlock,
                PHYSICAL_ADDRESS Address, PFN_COUNT PageCount)
{
    if (Address.QuadPart <= 0 || !PageCount ||
        (ULONG64)Address.QuadPart > 0x000fffffffffffffULL ||
        (ULONG64)PageCount - 1u >
        (0x000fffffffffffffULL >> PAGE_SHIFT) -
        ((ULONG64)Address.QuadPart >> PAGE_SHIFT)) return NULL;
    if (LoaderBlock)
        return HalpMapPhysicalMemory64(Address, PageCount);
    return MmMapIoSpace(Address, ((SIZE_T)PageCount << PAGE_SHIFT) -
                        BYTE_OFFSET(Address.LowPart), MmNonCached);
}

static VOID
HalpAcpiUnmapPages(PLOADER_PARAMETER_BLOCK LoaderBlock,
                  PVOID Address, PFN_COUNT PageCount)
{
    if (!Address || !PageCount) return;
    if (LoaderBlock)
        HalpUnmapVirtualAddress(Address, PageCount);
    else
        MmUnmapIoSpace(Address, ((SIZE_T)PageCount << PAGE_SHIFT) -
                        BYTE_OFFSET(Address));
}

PVOID
NTAPI
HalpAcpiCopyBiosTable(IN PLOADER_PARAMETER_BLOCK LoaderBlock,
                      IN PDESCRIPTION_HEADER TableHeader)
{
    ULONG Size;
    PFN_COUNT PageCount;
    PHYSICAL_ADDRESS PhysAddress;
    PACPI_CACHED_TABLE CachedTable;
    PDESCRIPTION_HEADER CopiedTable;

    /* Size we'll need for the cached table */
    if (!HalpAcpiValidLength(TableHeader->Length)) return NULL;
    Size = TableHeader->Length + FIELD_OFFSET(ACPI_CACHED_TABLE, Header);
    if (LoaderBlock)
    {
        /* Phase 0: Convert to pages and use the HAL heap */
        PageCount = BYTES_TO_PAGES(Size);
        PhysAddress.QuadPart = HalpAllocPhysicalMemory(LoaderBlock,
                                                       HALP_ACPI_CACHE_MAX_ADDRESS,
                                                       PageCount,
                                                       FALSE);
        if (PhysAddress.QuadPart)
        {
            /* Map it */
            CachedTable = HalpMapPhysicalMemory64(PhysAddress, PageCount);
        }
        else
        {
            /* No memory, so nothing to map */
            CachedTable = NULL;
        }
    }
    else
    {
        /* Use Mm pool */
        CachedTable = ExAllocatePoolWithTag(NonPagedPool, Size, TAG_HAL);
    }

    /* Do we have the cached table? */
    if (CachedTable)
    {
        /* Copy the data */
        CopiedTable = &CachedTable->Header;
        RtlCopyMemory(CopiedTable, TableHeader, TableHeader->Length);
    }
    else
    {
        /* Nothing to return */
        CopiedTable = NULL;
    }

    /* Return the table */
    return CopiedTable;
}

PVOID
NTAPI
HalpAcpiGetTableFromBios(IN PLOADER_PARAMETER_BLOCK LoaderBlock,
                         IN ULONG Signature)
{
    PHYSICAL_ADDRESS PhysicalAddress;
    PXSDT Xsdt;
    PRSDT Rsdt;
    PFADT Fadt;
    PDESCRIPTION_HEADER Header = NULL;
    ULONG TableLength, Offset, EntryCount, CurrentEntry;
    CHAR CheckSum = 0;
    PCHAR CurrentByte;
    PFN_COUNT PageCount;

    /* The root tables are cached separately. */
    if ((Signature == RSDT_SIGNATURE) || (Signature == XSDT_SIGNATURE))
        return NULL;

    if (Signature == DSDT_SIGNATURE)
    {
        Fadt = HalpAcpiGetTable(LoaderBlock, FADT_SIGNATURE);
        if (!Fadt || Fadt->Header.Length <
            FIELD_OFFSET(FADT, dsdt) + sizeof(Fadt->dsdt))
            return NULL;
        /* ACPI 2.0+ may locate the DSDT above 4 GB. Prefer the
         * extended pointer when the FADT actually contains it. */
        PhysicalAddress.QuadPart = Fadt->dsdt;
        if (Fadt->Header.Length >= FIELD_OFFSET(FADT, x_dsdt) + sizeof(Fadt->x_dsdt) &&
            Fadt->x_dsdt.QuadPart != 0)
            PhysicalAddress = Fadt->x_dsdt;

        Header = HalpAcpiMapPages(LoaderBlock, PhysicalAddress, 2);
        if ((!Header || Header->Signature != Signature) &&
            Fadt->dsdt && PhysicalAddress.QuadPart != Fadt->dsdt)
        {
            HalpAcpiUnmapPages(LoaderBlock, Header, 2);
            PhysicalAddress.QuadPart = Fadt->dsdt;
            Header = HalpAcpiMapPages(LoaderBlock, PhysicalAddress, 2);
        }
        if (!Header || Header->Signature != Signature)
        {
            HalpAcpiUnmapPages(LoaderBlock, Header, 2);
            return NULL;
        }
    }
    else
    {
        Rsdt = HalpAcpiGetTable(LoaderBlock, RSDT_SIGNATURE);
        Xsdt = Rsdt ? NULL : HalpAcpiGetTable(LoaderBlock, XSDT_SIGNATURE);
        if (!Rsdt && !Xsdt) return NULL;

        Offset = FIELD_OFFSET(RSDT, Tables);
        TableLength = Rsdt ? Rsdt->Header.Length : Xsdt->Header.Length;
        if (!HalpAcpiValidLength(TableLength) || TableLength < Offset)
            return NULL;
        EntryCount = (TableLength - Offset) /
            (Rsdt ? sizeof(ULONG) : sizeof(PHYSICAL_ADDRESS));

        for (CurrentEntry = 0; CurrentEntry < EntryCount; CurrentEntry++)
        {
            if (Rsdt)
                PhysicalAddress.QuadPart = Rsdt->Tables[CurrentEntry];
            else
                PhysicalAddress = Xsdt->Tables[CurrentEntry];

            /* Null entries are not firmware tables. Inspect only a bounded
             * header before trusting the table's own length. */
            if (!PhysicalAddress.QuadPart) continue;
            Header = HalpAcpiMapPages(LoaderBlock, PhysicalAddress, 2);
            if (!Header) continue;
            if (Header->Signature == Signature) break;
            HalpAcpiUnmapPages(LoaderBlock, Header, 2);
            Header = NULL;
        }
        if (!Header) return NULL;
    }

    TableLength = Header->Length;
    if (!HalpAcpiValidLength(TableLength))
    {
        HalpAcpiUnmapPages(LoaderBlock, Header, 2);
        return NULL;
    }
    /* BYTES_TO_PAGES(Length) alone loses a page for a table that crosses
     * an unaligned physical boundary (including a small FADT or MADT). */
    PageCount = ADDRESS_AND_SIZE_TO_SPAN_PAGES(PhysicalAddress.LowPart,
                                              TableLength);
    if (PageCount != 2)
    {
        HalpAcpiUnmapPages(LoaderBlock, Header, 2);
        Header = HalpAcpiMapPages(LoaderBlock, PhysicalAddress, PageCount);
        if (!Header) return NULL;
        if (Header->Signature != Signature || Header->Length != TableLength)
        {
            HalpAcpiUnmapPages(LoaderBlock, Header, PageCount);
            return NULL;
        }
    }

    /* All tables other than older FADTs should have a valid checksum.
     * Keep the existing diagnostic policy for firmware compatibility. */
    if ((Header->Signature != FADT_SIGNATURE) || (Header->Revision > 2))
    {
        CurrentByte = (PCHAR)Header + TableLength;
        while (CurrentByte != (PCHAR)Header)
            CheckSum += *--CurrentByte;

        if (CheckSum)
        {
            HalpInvalidAcpiTable = Header->Signature;
            DPRINT1("Checksum failed on ACPI table %c%c%c%c\n",
                    (Signature & 0xFF),
                    (Signature & 0xFF00) >> 8,
                    (Signature & 0xFF0000) >> 16,
                    (Signature & 0xFF000000) >> 24);
        }
    }
    return Header;
}

PVOID
NTAPI
HalpAcpiGetTable(IN PLOADER_PARAMETER_BLOCK LoaderBlock,
                 IN ULONG Signature)
{
    PFN_COUNT PageCount;
    PDESCRIPTION_HEADER TableAddress, BiosCopy;

    /* See if we have a cached table? */
    TableAddress = HalpAcpiGetCachedTable(Signature);
    if (!TableAddress)
    {
        /* No cache, search the BIOS */
        TableAddress = HalpAcpiGetTableFromBios(LoaderBlock, Signature);
        if (TableAddress)
        {
            /* Found it, copy it into our own memory */
            BiosCopy = HalpAcpiCopyBiosTable(LoaderBlock, TableAddress);

            /* Get the pages, and unmap the BIOS copy */
            PageCount = ADDRESS_AND_SIZE_TO_SPAN_PAGES(TableAddress,
                                                       TableAddress->Length);
            HalpAcpiUnmapPages(LoaderBlock, TableAddress, PageCount);

            /* Cache the bios copy */
            TableAddress = BiosCopy;
            if (BiosCopy) HalpAcpiCacheTable(BiosCopy);
        }
    }

    /* Return the table */
    return TableAddress;
}

PVOID
NTAPI
HalAcpiGetTable(IN PLOADER_PARAMETER_BLOCK LoaderBlock,
                IN ULONG Signature)
{
    PDESCRIPTION_HEADER TableHeader;

    /* Is this phase0 */
    if (LoaderBlock)
    {
        /* Initialize the cache first */
        if (!NT_SUCCESS(HalpAcpiTableCacheInit(LoaderBlock))) return NULL;
    }
    else
    {
        /* Lock the cache */
        ExAcquireFastMutex(&HalpAcpiTableCacheLock);
    }

    /* Get the table */
    TableHeader = HalpAcpiGetTable(LoaderBlock, Signature);

    /* Release the lock in phase 1 */
    if (!LoaderBlock) ExReleaseFastMutex(&HalpAcpiTableCacheLock);

    /* Return the table */
    return TableHeader;
}

VOID
NTAPI
HalpNumaInitializeStaticConfiguration(IN PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    PACPI_SRAT SratTable;

    /* Get the SRAT, bail out if it doesn't exist */
    SratTable = HalAcpiGetTable(LoaderBlock, SRAT_SIGNATURE);
    HalpAcpiSrat = SratTable;
    if (!SratTable) return;
}

VOID
NTAPI
HalpGetHotPlugMemoryInfo(IN PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    PACPI_SRAT SratTable;

    /* Get the SRAT, bail out if it doesn't exist */
    SratTable = HalAcpiGetTable(LoaderBlock, SRAT_SIGNATURE);
    HalpAcpiSrat = SratTable;
    if (!SratTable) return;
}

VOID
NTAPI
HalpDynamicSystemResourceConfiguration(IN PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    /* For this HAL, it means to get hot plug memory information */
    HalpGetHotPlugMemoryInfo(LoaderBlock);
}

VOID
NTAPI
HalpAcpiDetectMachineSpecificActions(IN PLOADER_PARAMETER_BLOCK LoaderBlock,
                                     IN PFADT DescriptionTable)
{
    /* Does this HAL specify something? */
    if (HalpAcpiTableMatchList.Flink)
    {
        /* Great, but we don't support it */
        DPRINT1("WARNING: Your HAL has specific ACPI hacks to apply!\n");
    }
}

VOID
NTAPI
HalpInitBootTable(IN PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    PBOOT_TABLE BootTable;

    /* Get the boot table */
    BootTable = HalAcpiGetTable(LoaderBlock, BOOT_SIGNATURE);
    HalpSimpleBootFlagTable = BootTable;

    /* Validate it */
    if ((BootTable) &&
        (BootTable->Header.Length >= sizeof(BOOT_TABLE)) &&
        (BootTable->CMOSIndex >= 9))
    {
        DPRINT1("ACPI Boot table found, but not supported!\n");
    }
    else
    {
        /* Invalid or doesn't exist, ignore it */
        HalpSimpleBootFlagTable = 0;
    }

    /* Install the end of boot handler */
//    HalEndOfBoot = HalpEndOfBoot;
}

NTSTATUS
NTAPI
HalpAcpiFindRsdtPhase0(IN PLOADER_PARAMETER_BLOCK LoaderBlock,
                       OUT PACPI_BIOS_MULTI_NODE* AcpiMultiNode)
{
    PCONFIGURATION_COMPONENT_DATA ComponentEntry;
    PCONFIGURATION_COMPONENT_DATA Next = NULL;
    PCM_PARTIAL_RESOURCE_LIST ResourceList;
    PACPI_BIOS_MULTI_NODE NodeData;
    SIZE_T NodeLength;
    PFN_COUNT PageCount;
    PVOID MappedAddress;
    PHYSICAL_ADDRESS PhysicalAddress;

    /* Did we already do this once? */
    if (HalpAcpiMultiNode)
    {
        /* Return what we know */
        *AcpiMultiNode = HalpAcpiMultiNode;
        return STATUS_SUCCESS;
    }

    /* Assume failure */
    *AcpiMultiNode = NULL;

    /* Find the multi function adapter key */
    ComponentEntry = KeFindConfigurationNextEntry(LoaderBlock->ConfigurationRoot,
                                                  AdapterClass,
                                                  MultiFunctionAdapter,
                                                  0,
                                                  &Next);
    while (ComponentEntry)
    {
        /* Find the ACPI BIOS key */
        if (ComponentEntry->ComponentEntry.Identifier &&
            !_stricmp(ComponentEntry->ComponentEntry.Identifier, "ACPI BIOS"))
        {
            /* Found it */
            break;
        }

        /* Keep searching */
        Next = ComponentEntry;
        ComponentEntry = KeFindConfigurationNextEntry(LoaderBlock->ConfigurationRoot,
                                                      AdapterClass,
                                                      MultiFunctionAdapter,
                                                      NULL,
                                                      &Next);
    }

    /* Make sure we found it */
    if (!ComponentEntry)
    {
        DPRINT1("**** HalpAcpiFindRsdtPhase0: did NOT find RSDT\n");
        return STATUS_NOT_FOUND;
    }

    /* Validate the loader resource list before dereferencing the BIOS node. */
    ResourceList = ComponentEntry->ConfigurationData;
    if (!ResourceList ||
        (ComponentEntry->ComponentEntry.ConfigurationDataLength <
         sizeof(CM_PARTIAL_RESOURCE_LIST) +
         FIELD_OFFSET(ACPI_BIOS_MULTI_NODE, E820Entry)) ||
        (ResourceList->Count != 1) ||
        (ResourceList->PartialDescriptors[0].Type != CmResourceTypeDeviceSpecific) ||
        (ResourceList->PartialDescriptors[0].u.DeviceSpecificData.DataSize <
         FIELD_OFFSET(ACPI_BIOS_MULTI_NODE, E820Entry)) ||
        (ResourceList->PartialDescriptors[0].u.DeviceSpecificData.DataSize >
         ComponentEntry->ComponentEntry.ConfigurationDataLength -
             sizeof(CM_PARTIAL_RESOURCE_LIST)))
    {
        DPRINT1("HAL: Invalid ACPI BIOS loader configuration data\n");
        return STATUS_INVALID_PARAMETER;
    }

    NodeData = (PACPI_BIOS_MULTI_NODE)(ResourceList + 1);

    /* Count may be zero; validate the variable-length array and its bounds. */
    if (NodeData->Count >
         (ResourceList->PartialDescriptors[0].u.DeviceSpecificData.DataSize -
          FIELD_OFFSET(ACPI_BIOS_MULTI_NODE, E820Entry)) /
             sizeof(ACPI_E820_ENTRY))
    {
        DPRINT1("HAL: Invalid ACPI BIOS E820 entry count\n");
        return STATUS_INVALID_PARAMETER;
    }

    NodeLength = FIELD_OFFSET(ACPI_BIOS_MULTI_NODE, E820Entry) +
                 (SIZE_T)NodeData->Count * sizeof(ACPI_E820_ENTRY);

    /* Convert to pages */
    PageCount = (PFN_COUNT)BYTES_TO_PAGES(NodeLength);

    /* Allocate the memory */
    PhysicalAddress.QuadPart = HalpAllocPhysicalMemory(LoaderBlock,
                                                       HALP_ACPI_CACHE_MAX_ADDRESS,
                                                       PageCount,
                                                       FALSE);
    if (PhysicalAddress.QuadPart)
    {
        /* Map it if the allocation worked */
        MappedAddress = HalpMapPhysicalMemory64(PhysicalAddress, PageCount);
    }
    else
    {
        /* Otherwise we'll have to fail */
        MappedAddress = NULL;
    }

    /* Save the multi node, bail out if we didn't find it */
    HalpAcpiMultiNode = MappedAddress;
    if (!MappedAddress) return STATUS_INSUFFICIENT_RESOURCES;

    /* Copy the multi-node data */
    RtlCopyMemory(MappedAddress, NodeData, NodeLength);

    /* Return the data */
    *AcpiMultiNode = HalpAcpiMultiNode;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
HalpAcpiTableCacheInit(IN PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    PACPI_BIOS_MULTI_NODE AcpiMultiNode;
    NTSTATUS Status = STATUS_SUCCESS;
    PHYSICAL_ADDRESS PhysicalAddress;
    PVOID MappedAddress;
    ULONG TableLength, RootLength, RootSignature;
    PRSDT Rsdt;
    PLOADER_PARAMETER_EXTENSION LoaderExtension;
    BOOLEAN SnapshotUsed = FALSE;

    /* An initialized list head is not evidence of a cached root table.
       A failed phase-zero discovery must not be reported as success. */
    if (HalpAcpiTableCacheInitialized) return Status;
    if (!LoaderBlock) return STATUS_NOT_FOUND;

    /* Setup the lock and table */
    ExInitializeFastMutex(&HalpAcpiTableCacheLock);
    InitializeListHead(&HalpAcpiTableCacheList);

    /* Find the RSDT */
    Status = HalpAcpiFindRsdtPhase0(LoaderBlock, &AcpiMultiNode);
    if (!NT_SUCCESS(Status)) return Status;

    PhysicalAddress.QuadPart = AcpiMultiNode->RsdtAddress.QuadPart;

    /* Map the root header; require a valid bounded root before copying it. */
    MappedAddress = HalpAcpiMapPages(LoaderBlock, PhysicalAddress, 2);
    if (!MappedAddress) return STATUS_INSUFFICIENT_RESOURCES;
    Rsdt = MappedAddress;
    RootLength = Rsdt->Header.Length;
    RootSignature = Rsdt->Header.Signature;
    if ((RootSignature != RSDT_SIGNATURE && RootSignature != XSDT_SIGNATURE) ||
        !HalpAcpiValidLength(RootLength) ||
        ((RootLength - sizeof(DESCRIPTION_HEADER)) %
         (RootSignature == XSDT_SIGNATURE ? sizeof(PHYSICAL_ADDRESS) : sizeof(ULONG))) != 0)
    {
        HalpAcpiUnmapPages(LoaderBlock, MappedAddress, 2);
        return STATUS_INVALID_PARAMETER;
    }

    TableLength = ADDRESS_AND_SIZE_TO_SPAN_PAGES(PhysicalAddress.LowPart,
                                                RootLength);
    if (TableLength != 2)
    {
        HalpAcpiUnmapPages(LoaderBlock, MappedAddress, 2);
        MappedAddress = HalpAcpiMapPages(LoaderBlock, PhysicalAddress, TableLength);
        if (!MappedAddress) return STATUS_INSUFFICIENT_RESOURCES;
        Rsdt = MappedAddress;
        if (Rsdt->Header.Signature != RootSignature || Rsdt->Header.Length != RootLength)
        {
            HalpAcpiUnmapPages(LoaderBlock, MappedAddress, TableLength);
            return STATUS_INVALID_PARAMETER;
        }
    }

    LoaderExtension = LoaderBlock->Extension;
#if OSVER(RC95_ARC_LOADER_NTDDI) == NTDDI_LONGHORN
    /* RC95LDR publishes a snapshot of the firmware root, not an ACPI
       override. Accept it only when it matches the discovered root. */
    if (LoaderExtension &&
        LoaderExtension->Size >= RTL_SIZEOF_THROUGH_FIELD(LOADER_PARAMETER_EXTENSION, AcpiTableSize) &&
        LoaderExtension->AcpiTable && LoaderExtension->AcpiTableSize == RootLength &&
        RtlCompareMemory(LoaderExtension->AcpiTable, Rsdt, RootLength) == RootLength)
    {
        Rsdt = HalpAcpiCopyBiosTable(LoaderBlock, LoaderExtension->AcpiTable);
        SnapshotUsed = TRUE;
    }
    else
#endif
        Rsdt = HalpAcpiCopyBiosTable(LoaderBlock, &Rsdt->Header);
    HalpAcpiUnmapPages(LoaderBlock, MappedAddress, TableLength);
    if (!Rsdt) return STATUS_INSUFFICIENT_RESOURCES;

    /* Cache the RSDT */
    HalpAcpiCacheTable(&Rsdt->Header);
    HalpAcpiTableCacheInitialized = TRUE;

    /* Check for compatible loader block extension */
    if (LoaderExtension && LoaderExtension->Size >=
        RTL_SIZEOF_THROUGH_FIELD(LOADER_PARAMETER_EXTENSION, AcpiTableSize))
    {
        /* Compatible loader: did it provide an ACPI table override? */
        if (LoaderExtension->AcpiTable && LoaderExtension->AcpiTableSize && !SnapshotUsed)
        {
            /* Great, because we don't support it! */
            DPRINT1("ACPI Table Overrides Not Supported!\n");
        }
    }

    /* Done */
    return Status;
}

VOID
NTAPI
HaliAcpiTimerInit(IN ULONG TimerPort,
                  IN ULONG TimerValExt)
{
    PAGED_CODE();

    /* Is this in the init phase? */
    if (!TimerPort)
    {
        /* Get the data from the FADT */
        TimerPort = HalpFixedAcpiDescTable.pm_tmr_blk_io_port;
        TimerValExt = HalpFixedAcpiDescTable.flags & ACPI_TMR_VAL_EXT;
        DPRINT1("ACPI Timer at: %lXh (EXT: %lu)\n", TimerPort, TimerValExt);
    }

    /* FIXME: Now proceed to the timer initialization */
    //HalaAcpiTimerInit(TimerPort, TimerValExt);
}

CODE_SEG("INIT")
NTSTATUS
NTAPI
HalpSetupAcpiPhase0(IN PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    NTSTATUS Status;
    PFADT Fadt;
    ULONG TableLength;
    PHYSICAL_ADDRESS PhysicalAddress;

    /* Only do this once */
    if (HalpProcessedACPIPhase0) return STATUS_SUCCESS;

    /* Setup the ACPI table cache */
    Status = HalpAcpiTableCacheInit(LoaderBlock);
    if (!NT_SUCCESS(Status)) return Status;

    /* Grab the FADT */
    Fadt = HalAcpiGetTable(LoaderBlock, FADT_SIGNATURE);
    if (!Fadt || Fadt->Header.Length < FIELD_OFFSET(FADT, flags) + sizeof(Fadt->flags))
    {
        /* Fail */
        DPRINT1("HAL: Didn't find the FACP\n");
        return STATUS_NOT_FOUND;
    }

    /* Assume typical size, otherwise whatever the descriptor table says */
    TableLength = sizeof(FADT);
    if (Fadt->Header.Length < sizeof(FADT)) TableLength = Fadt->Header.Length;

    /* Copy it in the HAL static buffer */
    RtlCopyMemory(&HalpFixedAcpiDescTable, Fadt, TableLength);
#ifdef RC95_HAL_NATIVE_EFI
    if (HalpNativeEfiBoot)
    {
        /* ACPI IA-PC boot architecture bit 5 means no CMOS RTC. The FADT
         * extent above already covers boot_arch. Never assume a CMOS
         * fallback just because the EFI runtime table is unavailable. */
        HalpEfiCmosAvailable = !(Fadt->boot_arch & (1u << 5));
        if (Fadt->century_alarm_index > RTC_REGISTER_D &&
            Fadt->century_alarm_index < 0x80)
            HalpEfiCmosCenturyRegister = Fadt->century_alarm_index;
        HalpConfigureEfiReset(&HalpFixedAcpiDescTable);
    }
#endif

    HALPRIVATEDISPATCH->HalSetWakeEnable = HalpSetWakeEnable;
    HALPRIVATEDISPATCH->HalSetWakeAlarm = HalpSetWakeAlarm;

    /* Anything special this HAL needs to do? */
    HalpAcpiDetectMachineSpecificActions(LoaderBlock, &HalpFixedAcpiDescTable);

    /* Get the debug table for KD */
    HalpDebugPortTable = HalAcpiGetTable(LoaderBlock, DBGP_SIGNATURE);

    /* Initialize NUMA through the SRAT */
    HalpNumaInitializeStaticConfiguration(LoaderBlock);

    /* Initialize hotplug through the SRAT */
    HalpDynamicSystemResourceConfiguration(LoaderBlock);
    if (HalpAcpiSrat)
    {
        DPRINT1("Your machine has a SRAT, but NUMA/HotPlug are not supported!\n");
    }

    /* Can there be memory higher than 4GB? */
    if (HalpMaxHotPlugMemoryAddress.HighPart >= 1)
    {
        /* We'll need this for DMA later */
        HalpPhysicalMemoryMayAppearAbove4GB = TRUE;
    }

    /* Setup the ACPI timer */
    HaliAcpiTimerInit(0, 0);

    /* Grab a page for flushes */
    PhysicalAddress.QuadPart = 0x100000;
    HalpVirtAddrForFlush = HalpMapPhysicalMemory64(PhysicalAddress, 1);
    if (!HalpVirtAddrForFlush) return STATUS_INSUFFICIENT_RESOURCES;
    HalpPteForFlush = HalAddressToPte(HalpVirtAddrForFlush);

    /* Don't do this again */
    HalpProcessedACPIPhase0 = TRUE;

    /* Setup the boot table */
    HalpInitBootTable(LoaderBlock);

    /* Log some ACPI data */
    {
        PLIST_ENTRY NextEntry;
        PCSTR AcpiVersion = NULL;

        /* Find the ACPI version (range) out */
        // v1.0+: Revision is major version.
        // v5.1+: minor_revision is minor version.
        // v6.4+: errata bits are errata version.
        switch (Fadt->Header.Revision)
        {
            case 0: // Should not happen.
                AcpiVersion = "Unknown_0";
                break;
            case 1:
                AcpiVersion = "1.0-1.0b";
                break;
            case 2: // Should not happen.
                AcpiVersion = "Unknown_2";
                break;
            case 3:
                AcpiVersion = "1.5-2.0_C";
                break;
            case 4:
                AcpiVersion = "3.0-4.0_A";
                break;
            case 5:
                if (Fadt->minor_revision == 0)
                    AcpiVersion = "5.0-5.0_B";
                else if (Fadt->minor_revision == 1)
                    AcpiVersion = "5.1-5.1_B";
                break;
            case 6:
                if (Fadt->minor_revision == 0)
                    AcpiVersion = "6.0-6.0_A";
                else if (Fadt->minor_revision == 1)
                    AcpiVersion = "6.1-6.1_A";
                else if (Fadt->minor_revision == 2)
                    AcpiVersion = "6.2-6.2_B";
                else if (Fadt->minor_revision == 3)
                    AcpiVersion = "6.3-6.3_A";
                else if ((Fadt->minor_revision & 0x0F) == 0x04)
                {
                    if ((Fadt->minor_revision & 0xF0) == 0x00)
                        AcpiVersion = "6.4";
                    else if ((Fadt->minor_revision & 0xF0) == 0x10)
                        AcpiVersion = "6.4_A";
                }
                else if (Fadt->minor_revision == 5) // v6.5_A too is documented as errata=0.
                    AcpiVersion = "6.5-6.6";
                break;
        }

        /* Print the ACPI version */
        DPRINT1("ACPI v");
        if (AcpiVersion == NULL)
        {
            // Unknown past values, or newer than v6.6 (documented as 6.5).
            DbgPrint("Unknown_%u_%u", Fadt->Header.Revision, Fadt->minor_revision);
        }
        else
        {
            DbgPrint("%s", AcpiVersion);
        }
        DbgPrint(" detected. Tables:");

        /* List cached tables */
        for (NextEntry = HalpAcpiTableCacheList.Flink;
             NextEntry != &HalpAcpiTableCacheList;
             NextEntry = NextEntry->Flink)
        {
            PACPI_CACHED_TABLE CachedTable = CONTAINING_RECORD(NextEntry, ACPI_CACHED_TABLE, Links);

            /* Print the table signature */
            DbgPrint(" [%c%c%c%c]",
                      CachedTable->Header.Signature & 0x000000FF,
                     (CachedTable->Header.Signature & 0x0000FF00) >>  8,
                     (CachedTable->Header.Signature & 0x00FF0000) >> 16,
                     (CachedTable->Header.Signature & 0xFF000000) >> 24);
        }
        DbgPrint("\n");
    }

    /* Return success */
    return STATUS_SUCCESS;
}

CODE_SEG("INIT")
VOID
NTAPI
HalpInitializePciBus(VOID)
{
    /* Setup the PCI stub support */
    HalpInitializePciStubs();

    /* Set the NMI crash flag */
    HalpGetNMICrashFlag();
}

VOID
NTAPI
HalpInitNonBusHandler(VOID)
{
    /* These should be written by the PCI driver later, but we give defaults */
    HalPciTranslateBusAddress = HalpTranslateBusAddress;
    HalPciAssignSlotResources = HalpAssignSlotResources;
    HalFindBusAddressTranslation = HalpFindBusAddressTranslation;
}

CODE_SEG("INIT")
VOID
NTAPI
HalpInitBusHandlers(VOID)
{
    /* On ACPI, we only have a fake PCI bus to worry about */
    HalpInitNonBusHandler();
}

CODE_SEG("INIT")
VOID
NTAPI
HalpBuildAddressMap(VOID)
{
    /* ACPI is magic baby */
}

CODE_SEG("INIT")
BOOLEAN
NTAPI
HalpGetDebugPortTable(VOID)
{
    return ((HalpDebugPortTable) &&
            (HalpDebugPortTable->BaseAddress.AddressSpaceID == 1));
}

CODE_SEG("INIT")
ULONG
NTAPI
HalpIs16BitPortDecodeSupported(VOID)
{
    /* All ACPI systems are at least "EISA" so they support this */
    return CM_RESOURCE_PORT_16_BIT_DECODE;
}

VOID
NTAPI
HalpAcpiDetectResourceListSize(OUT PULONG ListSize)
{
    PAGED_CODE();

    /* One element if there is a SCI */
    *ListSize = HalpFixedAcpiDescTable.sci_int_vector ? 1: 0;
}

NTSTATUS
NTAPI
HalpBuildAcpiResourceList(IN PIO_RESOURCE_REQUIREMENTS_LIST ResourceList)
{
    ULONG Interrupt;
    PAGED_CODE();
    ASSERT(ResourceList != NULL);

    /* Initialize the list */
    ResourceList->BusNumber = -1;
    ResourceList->AlternativeLists = 1;
    ResourceList->InterfaceType = PNPBus;
    ResourceList->List[0].Version = 1;
    ResourceList->List[0].Revision = 1;
    ResourceList->List[0].Count = 0;

    /* Is there a SCI? */
    if (HalpFixedAcpiDescTable.sci_int_vector)
    {
        /* Fill out the entry for it */
        ResourceList->List[0].Descriptors[0].Flags = CM_RESOURCE_INTERRUPT_LEVEL_SENSITIVE;
        ResourceList->List[0].Descriptors[0].Type = CmResourceTypeInterrupt;
        ResourceList->List[0].Descriptors[0].ShareDisposition = CmResourceShareShared;

        /* Get the interrupt number */
        Interrupt = HalpFixedAcpiDescTable.sci_int_vector;
        if (Interrupt < RTL_NUMBER_OF(HalpPicVectorRedirect))
            Interrupt = HalpPicVectorRedirect[Interrupt];
        ResourceList->List[0].Descriptors[0].u.Interrupt.MinimumVector = Interrupt;
        ResourceList->List[0].Descriptors[0].u.Interrupt.MaximumVector = Interrupt;

        /* One more */
        ++ResourceList->List[0].Count;
    }

    /* All good */
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
HalpQueryAcpiResourceRequirements(OUT PIO_RESOURCE_REQUIREMENTS_LIST *Requirements)
{
    PIO_RESOURCE_REQUIREMENTS_LIST RequirementsList;
    ULONG Count, ListSize;
    NTSTATUS Status;

    PAGED_CODE();

    /* Get ACPI resources */
    HalpAcpiDetectResourceListSize(&Count);
    DPRINT("Resource count: %lu\n", Count);

    /* Compute size of the list and allocate it */
    ListSize = FIELD_OFFSET(IO_RESOURCE_REQUIREMENTS_LIST, List[0].Descriptors) +
               (Count * sizeof(IO_RESOURCE_DESCRIPTOR));
    DPRINT("Resource list size: %lu\n", ListSize);
    RequirementsList = ExAllocatePoolWithTag(PagedPool, ListSize, TAG_HAL);
    if (RequirementsList)
    {
        /* Initialize it */
        RtlZeroMemory(RequirementsList, ListSize);
        RequirementsList->ListSize = ListSize;

        /* Build it */
        Status = HalpBuildAcpiResourceList(RequirementsList);
        if (NT_SUCCESS(Status))
        {
            /* It worked, return it */
            *Requirements = RequirementsList;

            /* Validate the list */
            ASSERT(RequirementsList->List[0].Count == Count);
        }
        else
        {
            /* Fail */
            ExFreePoolWithTag(RequirementsList, TAG_HAL);
            Status = STATUS_NO_SUCH_DEVICE;
        }
    }
    else
    {
        /* Not enough memory */
        Status = STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Return the status */
    return Status;
}

/*
 * @implemented
 */
CODE_SEG("INIT")
VOID
NTAPI
HalReportResourceUsage(VOID)
{
    INTERFACE_TYPE InterfaceType;
    UNICODE_STRING HalString;

    /* FIXME: Initialize DMA 64-bit support */

    /* FIXME: Initialize MCA bus */

    /* Initialize PCI bus. */
    HalpInitializePciBus();

    /* What kind of bus is this? */
    switch (HalpBusType)
    {
        /* ISA Machine */
        case MACHINE_TYPE_ISA:
            InterfaceType = Isa;
            break;

        /* EISA Machine */
        case MACHINE_TYPE_EISA:
            InterfaceType = Eisa;
            break;

        /* MCA Machine */
        case MACHINE_TYPE_MCA:
            InterfaceType = MicroChannel;
            break;

        /* Unknown */
        default:
            InterfaceType = Internal;
            break;
    }

    /* Build HAL usage */
    RtlInitUnicodeString(&HalString, HalName);
    HalpReportResourceUsage(&HalString, InterfaceType);

    /* Setup PCI debugging and Hibernation */
    HalpRegisterPciDebuggingDeviceInfo();
}

/* EOF */



