/*
 * PROJECT:         ReactOS HAL
 * LICENSE:         GPL, See COPYING in the top level directory
 * FILE:            hal/halx86/amd64/x86bios.c
 * PURPOSE:
 * PROGRAMMERS:     Timo Kreuzer (timo.kreuzer@reactos.org)
 */

/* INCLUDES ******************************************************************/

#include <hal.h>
#define NDEBUG
#include <debug.h>

#include <fast486.h>

/* GLOBALS *******************************************************************/

/* This page serves as fallback for pages used by Mm */
PFN_NUMBER x86BiosFallbackPfn;

BOOLEAN x86BiosIsInitialized;
LONG x86BiosBufferIsAllocated = 0;
static LONG x86BiosCallInProgress;
PUCHAR x86BiosMemoryMapping;

/* The emulator's segment:offset is independent of its RAM backing PFN. */
ULONG64 x86BiosBufferPhysical;
static ULONG x86BiosBufferGuestAddress;

#ifdef _M_AMD64
#define BIOS_GUEST_SIZE  0x100000u
#define BIOS_VIDEO_START 0xA0000u
#define BIOS_ROM_START   0xC0000u
#define BIOS_GUEST_PAGES (BIOS_GUEST_SIZE / PAGE_SIZE)

static ULONG64 x86BiosBackingPhysical;
static ULONG x86BiosStackPage;
static PUCHAR x86BiosVideoMapping;

/* DOS/BIOS pointers live in a private one-megabyte address space. The
 * workspace and stack must be distinct conventional-memory guest pages. */
static ULONG
HalpChooseBiosGuestScratch(PLOADER_PARAMETER_BLOCK LoaderBlock,
                          ULONG Excluded, ULONG Limit)
{
    PLIST_ENTRY Entry;
    ULONG Pfn;

    for (Pfn = 0x20; Pfn < Limit / PAGE_SIZE; ++Pfn)
    {
        if (Pfn * PAGE_SIZE == Excluded)
            continue;
        for (Entry = LoaderBlock->MemoryDescriptorListHead.Flink;
             Entry != &LoaderBlock->MemoryDescriptorListHead;
             Entry = Entry->Flink)
        {
            PMEMORY_ALLOCATION_DESCRIPTOR Descriptor =
                CONTAINING_RECORD(Entry, MEMORY_ALLOCATION_DESCRIPTOR, ListEntry);
            if (Pfn >= Descriptor->BasePage &&
                Pfn - Descriptor->BasePage < Descriptor->PageCount)
            {
                if (Descriptor->MemoryType != LoaderFirmwarePermanent &&
                    Descriptor->MemoryType != LoaderSpecialMemory &&
                    Descriptor->MemoryType != LoaderBad &&
                    Descriptor->MemoryType != LoaderFirmwareTemporary)
                    return Pfn * PAGE_SIZE;
                break;
            }
        }
    }
    return 0;
}

/* Some native loaders classify the whole low-memory range as reserved.
 * A zero page in the private snapshot is still usable; never overwrite
 * nonzero firmware state merely because an E820 range was missing. */
static ULONG
HalpFindEmptyBiosGuestPage(ULONG Excluded, ULONG Limit)
{
    ULONG Guest, Index;
    PHYSICAL_ADDRESS Address;
    PULONG Mapping;
    for (Guest = 0x20000; Guest + PAGE_SIZE <= Limit; Guest += PAGE_SIZE)
    {
        if (Guest == Excluded)
            continue;
        Address.QuadPart = x86BiosBackingPhysical + Guest;
        Mapping = HalpMapPhysicalMemory64(Address, 1);
        if (!Mapping)
            return 0;
        for (Index = 0; Index < PAGE_SIZE / sizeof(ULONG); ++Index)
        {
            if (Mapping[Index])
                break;
        }
        HalpUnmapVirtualAddress(Mapping, 1);
        if (Index == PAGE_SIZE / sizeof(ULONG))
            return Guest;
    }
    return 0;
}

/* Preserve the physical IVT/BDA and video/system ROMs even when the native
 * E820 map reports page zero as available or omits the legacy ROM hole.
 * Copy firmware data rather than allowing the emulator to modify kernel
 * RAM or firmware tables through aliased guest pages. */
static BOOLEAN
HalpSnapshotBiosMemory(PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    ULONG Page, Limit = 0x80000, Ebda = 0;
    PHYSICAL_ADDRESS Address;
    PUCHAR Destination, Source;
    USHORT Segment, ConventionalKb;
    PLIST_ENTRY Entry;
    BOOLEAN Copy;

    for (Page = 0; Page < BIOS_GUEST_PAGES; ++Page)
    {
        Address.QuadPart = x86BiosBackingPhysical + (ULONG64)Page * PAGE_SIZE;
        Destination = HalpMapPhysicalMemory64(Address, 1);
        if (!Destination)
            return FALSE;
        RtlZeroMemory(Destination, PAGE_SIZE);

        Copy = (Page == 0 || Page >= BIOS_ROM_START / PAGE_SIZE);
        if (!Copy && Page < BIOS_VIDEO_START / PAGE_SIZE)
        {
            if (Ebda && Page >= Ebda / PAGE_SIZE)
                Copy = TRUE;
            for (Entry = LoaderBlock->MemoryDescriptorListHead.Flink;
                 !Copy && Entry != &LoaderBlock->MemoryDescriptorListHead;
                 Entry = Entry->Flink)
            {
                PMEMORY_ALLOCATION_DESCRIPTOR Descriptor =
                    CONTAINING_RECORD(Entry, MEMORY_ALLOCATION_DESCRIPTOR, ListEntry);
                if (Page >= Descriptor->BasePage &&
                    Page - Descriptor->BasePage < Descriptor->PageCount &&
                    (Descriptor->MemoryType == LoaderFirmwarePermanent ||
                     Descriptor->MemoryType == LoaderSpecialMemory))
                    Copy = TRUE;
            }
        }

        if (Copy)
        {
            Address.QuadPart = (ULONG64)Page * PAGE_SIZE;
            Source = HalpMapPhysicalMemory64(Address, 1);
            if (!Source)
            {
                HalpUnmapVirtualAddress(Destination, 1);
                return FALSE;
            }
            RtlCopyMemory(Destination, Source, PAGE_SIZE);
            HalpUnmapVirtualAddress(Source, 1);

            if (Page == 0)
            {
                RtlCopyMemory(&Segment, Destination + 0x40E, sizeof(Segment));
                RtlCopyMemory(&ConventionalKb, Destination + 0x413, sizeof(ConventionalKb));
                Ebda = (ULONG)Segment << 4;
                if (Ebda < 0x10000 || Ebda >= BIOS_VIDEO_START)
                    Ebda = 0;
                if (ConventionalKb && ConventionalKb <= 640)
                    Limit = min(Limit, (ULONG)ConventionalKb * 1024);
                if (Ebda)
                    Limit = min(Limit, Ebda);
            }
        }
        HalpUnmapVirtualAddress(Destination, 1);
    }

    x86BiosBufferGuestAddress = HalpChooseBiosGuestScratch(LoaderBlock, 0, Limit);
    if (!x86BiosBufferGuestAddress)
        x86BiosBufferGuestAddress = HalpFindEmptyBiosGuestPage(0, Limit);
    x86BiosStackPage = HalpChooseBiosGuestScratch(LoaderBlock,
                                                x86BiosBufferGuestAddress, Limit);
    if (!x86BiosStackPage)
        x86BiosStackPage = HalpFindEmptyBiosGuestPage(x86BiosBufferGuestAddress, Limit);
    if (!x86BiosBufferGuestAddress || !x86BiosStackPage)
        return FALSE;
    x86BiosBufferPhysical = x86BiosBackingPhysical + x86BiosBufferGuestAddress;
    return TRUE;
}

static VOID
HalpInitializeAmd64Bios(ULONG Phase, PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    PHYSICAL_ADDRESS Address;
    PMDL Mdl;
    PPFN_NUMBER Pfns;
    ULONG Page;

    if (Phase == 0)
    {
        /* One distinct backing PFN per guest page, above conventional
         * memory. Firmware-visible addresses need not be physical PFNs. */
        x86BiosBackingPhysical = HalpAllocPhysicalMemory(LoaderBlock,
                                                        0x100000000ULL,
                                                        BIOS_GUEST_PAGES,
                                                        FALSE);
        if (!x86BiosBackingPhysical || !HalpSnapshotBiosMemory(LoaderBlock))
        {
            x86BiosBackingPhysical = 0;
            x86BiosBufferPhysical = 0;
            x86BiosBufferGuestAddress = 0;
            x86BiosStackPage = 0;
            DPRINT1("HAL: BIOS emulator shadow initialization failed\\n");
        }
        return;
    }

    if (!x86BiosBackingPhysical || !x86BiosStackPage)
        return;

    Mdl = IoAllocateMdl(NULL, BIOS_GUEST_SIZE, FALSE, FALSE, NULL);
    if (!Mdl)
        return;
    Pfns = MmGetMdlPfnArray(Mdl);
    for (Page = 0; Page < BIOS_GUEST_PAGES; ++Page)
        Pfns[Page] = (PFN_NUMBER)(x86BiosBackingPhysical / PAGE_SIZE) + Page;
    Mdl->MdlFlags = MDL_PAGES_LOCKED;
    x86BiosMemoryMapping = MmGetSystemAddressForMdlSafe(Mdl, HighPagePriority);
    if (!x86BiosMemoryMapping)
    {
        IoFreeMdl(Mdl);
        return;
    }

    /* VGA memory is actual device memory, not a RAM/ROM shadow. */
    Address.QuadPart = BIOS_VIDEO_START;
    x86BiosVideoMapping = MmMapIoSpace(Address, BIOS_ROM_START - BIOS_VIDEO_START,
                                     MmNonCached);
    if (!x86BiosVideoMapping)
    {
        MmUnmapLockedPages(x86BiosMemoryMapping, Mdl);
        IoFreeMdl(Mdl);
        x86BiosMemoryMapping = NULL;
        return;
    }

    if (!*(PULONG)(x86BiosMemoryMapping + 0x10 * 4))
    {
        MmUnmapIoSpace(x86BiosVideoMapping, BIOS_ROM_START - BIOS_VIDEO_START);
        MmUnmapLockedPages(x86BiosMemoryMapping, Mdl);
        IoFreeMdl(Mdl);
        x86BiosMemoryMapping = NULL;
        x86BiosVideoMapping = NULL;
        DPRINT1("HAL: BIOS emulator has no INT 10h vector\\n");
        return;
    }
    x86BiosIsInitialized = TRUE;
}
#endif

#ifndef _M_AMD64
static BOOLEAN
HalpZeroBiosScratch(ULONG64 Address)
{
    PHYSICAL_ADDRESS PhysicalAddress;
    PVOID Mapping;
    PhysicalAddress.QuadPart = Address;
    Mapping = HalpMapPhysicalMemory64(PhysicalAddress, 1);
    if (!Mapping) return FALSE;
    RtlZeroMemory(Mapping, PAGE_SIZE);
    HalpUnmapVirtualAddress(Mapping, 1);
    return TRUE;
}

#endif

VOID
NTAPI
DbgDumpPage(PUCHAR MemBuffer, USHORT Segment)
{
    ULONG x, y, Offset;

    for (y = 0; y < 0x100; y++)
    {
        for (x = 0; x < 0x10; x++)
        {
            Offset = Segment * 16 + y * 16 + x;
            DbgPrint("%02x ", MemBuffer[Offset]);
        }
        DbgPrint("\n");
    }
}

VOID
NTAPI
HalInitializeBios(
    _In_ ULONG Phase,
    _In_ PLOADER_PARAMETER_BLOCK LoaderBlock)
{
#ifdef _M_AMD64
    if (!HalBootViaEfi)
        HalpInitializeAmd64Bios(Phase, LoaderBlock);
#else
    PPFN_NUMBER PfnArray;
    PFN_NUMBER Pfn, Last;
    PMEMORY_ALLOCATION_DESCRIPTOR Descriptor;
    PLIST_ENTRY ListEntry;
    PMDL Mdl;
    ULONG64 PhysicalAddress;

    if (HalBootViaEfi)
        return;

    if (Phase == 0)
    {
        /* The fallback is mapped into the emulator's 1 MiB window; its
         * physical page need not itself be conventional memory on AMD64. */
        PhysicalAddress = HalpAllocPhysicalMemory(LoaderBlock,
                                                  0x100000,
                                                  1,
                                                  FALSE);
        if (!PhysicalAddress || !HalpZeroBiosScratch(PhysicalAddress))
        {
            DPRINT1("HAL: no BIOS emulator fallback page\n");
            return;
        }
        x86BiosFallbackPfn = PhysicalAddress / PAGE_SIZE;

        /* Prefer a genuine conventional-memory buffer, but BIOS native
         * loader reservations may consume every low free page. */
        x86BiosBufferPhysical = HalpAllocPhysicalMemory(LoaderBlock,
                                                        0x100000, 1, FALSE);
        x86BiosBufferGuestAddress = (ULONG)x86BiosBufferPhysical;
        if (!x86BiosBufferPhysical ||
            !HalpZeroBiosScratch(x86BiosBufferPhysical))
        {
            x86BiosBufferPhysical = 0;
            x86BiosBufferGuestAddress = 0;
            DPRINT1("HAL: BIOS emulation disabled; no scratch buffer\n");
        }
    }
    else
    {

        /* Phase zero can fail safely on memory-constrained firmware.
         * Never map PFN zero as a writable scratch page or dereference a
         * failed MDL allocation. BIOS emulation is optional. */
        if (!x86BiosFallbackPfn || !x86BiosBufferPhysical ||
            !x86BiosBufferGuestAddress)
            return;
        Mdl = IoAllocateMdl(NULL, 0x100000, FALSE, FALSE, NULL);
        if (!Mdl) return;

        /* Get pointer to the pfn array */
        PfnArray = MmGetMdlPfnArray(Mdl);

        /* Fill the array with the fallback page */
        for (Pfn = 0; Pfn < 0x100; Pfn++)
        {
            PfnArray[Pfn] = x86BiosFallbackPfn;
        }

        /* Loop the memory descriptors */
        for (ListEntry = LoaderBlock->MemoryDescriptorListHead.Flink;
             ListEntry != &LoaderBlock->MemoryDescriptorListHead;
             ListEntry = ListEntry->Flink)
        {
            /* Get the memory descriptor */
            Descriptor = CONTAINING_RECORD(ListEntry,
                                           MEMORY_ALLOCATION_DESCRIPTOR,
                                           ListEntry);

            /* Check if the memory is in the low 1 MB range */
            if (Descriptor->BasePage < 0x100)
            {
                /* Check if the memory type is firmware */
                if ((Descriptor->MemoryType == LoaderFirmwarePermanent) ||
                    (Descriptor->MemoryType == LoaderSpecialMemory))
                {
                    /* It's firmware, so map it! */
                    Last = min(Descriptor->BasePage + Descriptor->PageCount, 0x100);
                    for (Pfn = Descriptor->BasePage; Pfn < Last; Pfn++)
                    {
                        /* Set each physical page in the MDL */
                        PfnArray[Pfn] = Pfn;
                    }
                }
            }
        }

        /* Map this page proper, too */
        Pfn = x86BiosBufferGuestAddress / PAGE_SIZE;
        PfnArray[Pfn] = x86BiosBufferPhysical / PAGE_SIZE;

        Mdl->MdlFlags = MDL_PAGES_LOCKED;

        /* Map the MDL to system space */
        x86BiosMemoryMapping = MmGetSystemAddressForMdlSafe(Mdl, HighPagePriority);
        if (!x86BiosMemoryMapping)
        {
            IoFreeMdl(Mdl);
            return;
        }

        DPRINT1("*x86BiosMemoryMapping: %p, %p\n",
                *(PVOID*)x86BiosMemoryMapping, *(PVOID*)(x86BiosMemoryMapping + 8));
        //DbgDumpPage(x86BiosMemoryMapping, 0xc351);

        x86BiosIsInitialized = TRUE;
    }
#endif
}

NTSTATUS
NTAPI
x86BiosAllocateBuffer(
    _Inout_ ULONG *Size,
    _Out_ USHORT *Segment,
    _Out_ USHORT *Offset)
{
    /* Check if the system is initialized and the buffer is large enough */
    if (!x86BiosIsInitialized || (*Size > PAGE_SIZE))
    {
        /* Something was wrong, fail! */
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Check if the buffer is already allocated */
    if (InterlockedBitTestAndSet(&x86BiosBufferIsAllocated, 0))
    {
        /* Buffer was already allocated, fail */
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* The buffer is sufficient, return hardcoded address and size */
    *Size = PAGE_SIZE;
    *Segment = (USHORT)(x86BiosBufferGuestAddress / 16);
    *Offset = 0;

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
x86BiosFreeBuffer(
    _In_ USHORT Segment,
    _In_ USHORT Offset)
{
    /* Check if the system is initialized and if the address matches */
    if (!x86BiosIsInitialized || (Segment != x86BiosBufferGuestAddress / 16) || (Offset != 0))
    {
        /* Something was wrong, fail */
        return STATUS_INVALID_PARAMETER;
    }

    /* Check if the buffer was allocated */
    if (!InterlockedBitTestAndReset(&x86BiosBufferIsAllocated, 0))
    {
        /* It was not, fail */
        return STATUS_INVALID_PARAMETER;
    }

    /* Buffer is freed, nothing more to do */
    return STATUS_SUCCESS;
}

/* Route guest device-memory accesses to the real, uncached VGA aperture.
 * All other guest addresses refer to the independent firmware shadow. */
static VOID
HalpCopyBiosMemory(ULONG Address, PVOID Buffer, ULONG Size, BOOLEAN Write)
{
#ifdef _M_AMD64
    PUCHAR Bytes = Buffer;
    while (Size)
    {
        ULONG Count = Size;
        if (Address >= BIOS_VIDEO_START && Address < BIOS_ROM_START)
        {
            Count = min(Count, BIOS_ROM_START - Address);
            if (Write)
                WRITE_REGISTER_BUFFER_UCHAR(x86BiosVideoMapping + Address - BIOS_VIDEO_START,
                                            Bytes, Count);
            else
                READ_REGISTER_BUFFER_UCHAR(x86BiosVideoMapping + Address - BIOS_VIDEO_START,
                                           Bytes, Count);
        }
        else
        {
            if (Address < BIOS_VIDEO_START)
                Count = min(Count, BIOS_VIDEO_START - Address);
            if (Write)
                RtlCopyMemory(x86BiosMemoryMapping + Address, Bytes, Count);
            else
                RtlCopyMemory(Bytes, x86BiosMemoryMapping + Address, Count);
        }
        Address += Count;
        Bytes += Count;
        Size -= Count;
    }
#else
    if (Write)
        RtlCopyMemory(x86BiosMemoryMapping + Address, Buffer, Size);
    else
        RtlCopyMemory(Buffer, x86BiosMemoryMapping + Address, Size);
#endif
}

NTSTATUS
NTAPI
x86BiosReadMemory(
    _In_ USHORT Segment,
    _In_ USHORT Offset,
    _Out_writes_bytes_(Size) PVOID Buffer,
    _In_ ULONG Size)
{
    ULONG_PTR Address;

    /* Calculate the physical address */
    Address = (Segment << 4) + Offset;

    /* Check if it's valid */
    if (!x86BiosIsInitialized || Address > 0x100000 || Size > 0x100000 - Address)
    {
        /* Invalid */
        return STATUS_INVALID_PARAMETER;
    }

    /* Copy the memory to the buffer */
    HalpCopyBiosMemory((ULONG)Address, Buffer, Size, FALSE);

    /* Return success */
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
x86BiosWriteMemory(
    _In_ USHORT Segment,
    _In_ USHORT Offset,
    _In_reads_bytes_(Size) PVOID Buffer,
    _In_ ULONG Size)
{
    ULONG_PTR Address;

    /* Calculate the physical address */
    Address = (Segment << 4) + Offset;

    /* Check if it's valid */
    if (!x86BiosIsInitialized || Address > 0x100000 || Size > 0x100000 - Address)
    {
        /* Invalid */
        return STATUS_INVALID_PARAMETER;
    }

    /* Copy the memory from the buffer */
    HalpCopyBiosMemory((ULONG)Address, Buffer, Size, TRUE);

    /* Return success */
    return STATUS_SUCCESS;
}

static
VOID
FASTCALL
x86MemRead(
    PFAST486_STATE State,
    ULONG Address,
    PVOID Buffer,
    ULONG Size)
{
    /* Validate the address range */
    if (((ULONG64)Address + Size) <= 0x100000)
    {
        HalpCopyBiosMemory((ULONG)Address, Buffer, Size, FALSE);
    }
    else
    {
        RtlFillMemory(Buffer, Size, 0xCC);
        DPRINT("x86MemRead: invalid read at 0x%lx (size 0x%lx)\n", Address, Size);
    }
}

static
VOID
FASTCALL
x86MemWrite(
    PFAST486_STATE State,
    ULONG Address,
    PVOID Buffer,
    ULONG Size)
{
    /* Validate the address range */
    if (((ULONG64)Address + Size) <= 0x100000)
    {
        HalpCopyBiosMemory((ULONG)Address, Buffer, Size, TRUE);
    }
    else
    {
        DPRINT("x86MemWrite: invalid write at 0x%lx (size 0x%lx)\n", Address, Size);
    }
}

static
BOOLEAN
ValidatePort(
    USHORT Port,
    UCHAR Size,
    BOOLEAN IsWrite)
{
    switch (Port)
    {
        // VGA: https://wiki.osdev.org/VGA_Hardware#Port_0x3C0
        case 0x3C0: return (Size == 1) && IsWrite;
        case 0x3C1: return (Size == 1) && !IsWrite;
        case 0x3C2: return (Size == 1) && IsWrite;
        case 0x3C4: return IsWrite;
        case 0x3C5: return (Size <= 2);
        case 0x3C7: return (Size == 1) && IsWrite;
        case 0x3CC: return (Size == 1) && !IsWrite;
        case 0x3CE: return IsWrite;
        case 0x3CF: return (Size <= 2);
        case 0x3D4: return IsWrite;
        case 0x3D5: return (Size <= 2);
        case 0x3C6: return (Size == 1);
        case 0x3C8: return (Size == 1) && IsWrite;
        case 0x3C9: return (Size == 1);
        case 0x3DA: return (Size == 1) && !IsWrite;

        // OVMF debug messages used by VBox / QEMU
        // https://www.virtualbox.org/svn/vbox/trunk/src/VBox/Devices/EFI/Firmware/OvmfPkg/README
        case 0x402: return (Size == 1) && IsWrite;

        // BOCHS VBE: https://forum.osdev.org/viewtopic.php?f=1&t=14639
        case 0x1CE: return (Size == 1) && IsWrite;
        case 0x1CF: return (Size == 1);

        // CHECKME!
        case 0x3B6: return (Size <= 2);
    }

    /* Allow but report unknown ports, we trust the BIOS for now */
    DPRINT("Unknown port 0x%x, size %d, write %d\n", Port, Size, IsWrite);
    return TRUE;
}

static
VOID
FASTCALL
x86IoRead(
    PFAST486_STATE State,
    USHORT Port,
    PVOID Buffer,
    ULONG DataCount,
    UCHAR DataSize)
{
    /* Validate the port */
    if (!ValidatePort(Port, DataSize, FALSE))
    {
        DPRINT("Invalid IO port read access (port: 0x%x, count: 0x%x)\n", Port, DataSize);
    }

    switch (DataSize)
    {
        case 1: READ_PORT_BUFFER_UCHAR((PUCHAR)(ULONG_PTR)Port, Buffer, DataCount); return;
        case 2: READ_PORT_BUFFER_USHORT((PUSHORT)(ULONG_PTR)Port, Buffer, DataCount); return;
        case 4: READ_PORT_BUFFER_ULONG((PULONG)(ULONG_PTR)Port, Buffer, DataCount); return;
    }
}

static
VOID
FASTCALL
x86IoWrite(
    PFAST486_STATE State,
    USHORT Port,
    PVOID Buffer,
    ULONG DataCount,
    UCHAR DataSize)
{
    /* Validate the port */
    if (!ValidatePort(Port, DataSize, TRUE))
    {
        DPRINT("Invalid IO port write access (port: 0x%x, count: 0x%x)\n", Port, DataSize);
    }

    switch (DataSize)
    {
        case 1: WRITE_PORT_BUFFER_UCHAR((PUCHAR)(ULONG_PTR)Port, Buffer, DataCount); return;
        case 2: WRITE_PORT_BUFFER_USHORT((PUSHORT)(ULONG_PTR)Port, Buffer, DataCount); return;
        case 4: WRITE_PORT_BUFFER_ULONG((PULONG)(ULONG_PTR)Port, Buffer, DataCount); return;
    }
}

static
VOID
FASTCALL
x86BOP(
    PFAST486_STATE State,
    UCHAR BopCode)
{
    ASSERT(FALSE);
}

static
UCHAR
FASTCALL
x86IntAck (
    PFAST486_STATE State)
{
    ASSERT(FALSE);
    return 0;
}

BOOLEAN
NTAPI
x86BiosCall(
    _In_ ULONG InterruptNumber,
    _Inout_ PX86_BIOS_REGISTERS Registers)
{
#ifdef _M_AMD64
    const ULONG StackBase = x86BiosStackPage + PAGE_SIZE;
    const USHORT StackSegment = (USHORT)(x86BiosStackPage >> 4);
    const ULONG StackOffset = PAGE_SIZE;
#else
    const ULONG StackBase = 0x2000;
    const USHORT StackSegment = 0;
    const ULONG StackOffset = StackBase;
#endif
    FAST486_STATE EmulatorContext;
    ULONG FlatIp, Vector;
    ULONG Budget = 1000000;
    PUCHAR InstructionPointer;

    if (!x86BiosIsInitialized || (x86BiosMemoryMapping == NULL) ||
        !Registers || InterruptNumber > 0xff)
        return FALSE;

    /* A missing IVT is common when firmware memory was not retained.
     * Do not execute a zero interrupt vector on a shared fallback page. */
    RtlCopyMemory(&Vector, x86BiosMemoryMapping + InterruptNumber * 4, sizeof(Vector));
    if (!Vector || ((Vector >> 16) << 4) + (Vector & 0xffff) >= 0x100000u)
        return FALSE;

    /* VideoPort serializes its calls, but the HAL display reset can enter
     * independently (even at elevated IRQL). Never share the guest stack. */
    if (InterlockedCompareExchange(&x86BiosCallInProgress, 1, 0) != 0)
        return FALSE;

    /* Initialize the emulator context */
    Fast486Initialize(&EmulatorContext,
                      x86MemRead,
                      x86MemWrite,
                      x86IoRead,
                      x86IoWrite,
                      x86BOP,
                      x86IntAck,
                      NULL,  // FpuCallback,
                      NULL); // Tlb

    /* Copy the GP registers */
    EmulatorContext.GeneralRegs[FAST486_REG_EAX].Long = Registers->Eax;
    EmulatorContext.GeneralRegs[FAST486_REG_EBX].Long = Registers->Ebx;
    EmulatorContext.GeneralRegs[FAST486_REG_ECX].Long = Registers->Ecx;
    EmulatorContext.GeneralRegs[FAST486_REG_EDX].Long = Registers->Edx;
    EmulatorContext.GeneralRegs[FAST486_REG_ESI].Long = Registers->Esi;
    EmulatorContext.GeneralRegs[FAST486_REG_EDI].Long = Registers->Edi;
    EmulatorContext.GeneralRegs[FAST486_REG_EBP].Long = Registers->Ebp;

    /* Initialize segment registers */
    Fast486SetSegment(&EmulatorContext, FAST486_REG_DS, Registers->SegDs);
    Fast486SetSegment(&EmulatorContext, FAST486_REG_ES, Registers->SegEs);

    /* Set Eflags */
    EmulatorContext.Flags.Long = 0;
    EmulatorContext.Flags.AlwaysSet = 1;
    EmulatorContext.Flags.If = 1;

    /* Set up the INT stub */
    FlatIp = StackBase - 4;
    InstructionPointer = x86BiosMemoryMapping + FlatIp;
    InstructionPointer[0] = 0xCD; // INT instruction
    InstructionPointer[1] = (UCHAR)InterruptNumber;
    InstructionPointer[2] = 0x90; // NOP. We will stop at this address.

    /* Set the stack pointer */
    Fast486SetStack(&EmulatorContext, StackSegment, StackOffset - 8);

    /* Start execution at the INT stub */
    Fast486ExecuteAt(&EmulatorContext, StackSegment, StackOffset - 4);

    for (;;)
    {
        /* Get the current flat IP */
        if (EmulatorContext.InstPtr.Long >= 0x100000) goto Failure;
        FlatIp = (EmulatorContext.SegmentRegs[FAST486_REG_CS].Selector << 4) +
                 EmulatorContext.InstPtr.Long;

        /* Make sure we haven't left the allowed memory range */
        if (FlatIp >= 0x100000)
        {
            DPRINT1("x86BiosCall: invalid IP (0x%lx) during BIOS execution\n", FlatIp);
            goto Failure;
        }

        /* Check if we returned from our int stub */
        if (FlatIp == (StackBase - 2))
        {
            /* We are done! */
            break;
        }

        if (!Budget)
        {
            DPRINT1("x86BiosCall: interrupt 0x%lx exceeded instruction budget\n",
                    InterruptNumber);
            goto Failure;
        }

        /* Emulate one instruction */
        --Budget;
        Fast486StepInto(&EmulatorContext);
    }

    /* Copy the registers back */
    Registers->Eax = EmulatorContext.GeneralRegs[FAST486_REG_EAX].Long;
    Registers->Ebx = EmulatorContext.GeneralRegs[FAST486_REG_EBX].Long;
    Registers->Ecx = EmulatorContext.GeneralRegs[FAST486_REG_ECX].Long;
    Registers->Edx = EmulatorContext.GeneralRegs[FAST486_REG_EDX].Long;
    Registers->Esi = EmulatorContext.GeneralRegs[FAST486_REG_ESI].Long;
    Registers->Edi = EmulatorContext.GeneralRegs[FAST486_REG_EDI].Long;
    Registers->Ebp = EmulatorContext.GeneralRegs[FAST486_REG_EBP].Long;
    Registers->SegDs = EmulatorContext.SegmentRegs[FAST486_REG_DS].Selector;
    Registers->SegEs = EmulatorContext.SegmentRegs[FAST486_REG_ES].Selector;

    InterlockedExchange(&x86BiosCallInProgress, 0);
    return TRUE;

Failure:
    InterlockedExchange(&x86BiosCallInProgress, 0);
    return FALSE;
}

#ifdef _M_AMD64
BOOLEAN
NTAPI
HalpBiosDisplayReset(VOID)
{
    X86_BIOS_REGISTERS Registers;
    ULONG_PTR OldEflags;
    BOOLEAN Success;

    /* Save flags and disable interrupts */
    OldEflags = __readeflags();
    _disable();

    /* Never feed uninitialized segment or general registers to firmware. */
    RtlZeroMemory(&Registers, sizeof(Registers));
    /* Call INT 0x10, AH = 0 (Set video mode), AL = 0x12 (640x480x16 VGA) */
    Registers.Eax = 0x0012;
    Success = x86BiosCall(0x10, &Registers);

    /* Restore previous flags */
    __writeeflags(OldEflags);
    return Success;
}
#endif // _M_AMD64

