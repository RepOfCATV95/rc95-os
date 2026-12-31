/*
 * PROJECT: ReactOS Kernel
 * LICENSE: GPL-2.0-or-later
 * PURPOSE: Intel MultiProcessor Specification discovery for HALMP.
 */
#include <hal.h>
#include <smp.h>
#define NDEBUG
#include <debug.h>
#include <pshpack1.h>

typedef struct _HALP_MPS_FP {
    CHAR Signature[4];
    ULONG TableAddress;
    UCHAR Length, Revision, Checksum, Feature[5];
} HALP_MPS_FP, *PHALP_MPS_FP;

typedef struct _HALP_MPS_HEADER {
    CHAR Signature[4];
    USHORT Length;
    UCHAR Revision, Checksum;
    CHAR OemId[8], ProductId[12];
    ULONG OemTable;
    USHORT OemLength, EntryCount;
    ULONG LocalApicAddress;
    USHORT ExtendedLength;
    UCHAR ExtendedChecksum, Reserved;
} HALP_MPS_HEADER, *PHALP_MPS_HEADER;

typedef struct _HALP_MPS_CPU {
    UCHAR Type, ApicId, ApicVersion, Flags;
    ULONG Signature, Features, Reserved[2];
} HALP_MPS_CPU, *PHALP_MPS_CPU;

typedef struct _HALP_MPS_IOAPIC {
    UCHAR Type, ApicId, Version, Flags;
    ULONG Address;
} HALP_MPS_IOAPIC, *PHALP_MPS_IOAPIC;
typedef struct _HALP_MPS_EXT_ADDRESS {
    UCHAR Type, EntryLength, BusId, AddressType;
    ULONGLONG Base, Length;
} HALP_MPS_EXT_ADDRESS, *PHALP_MPS_EXT_ADDRESS;
typedef struct _HALP_MPS_EXT_HIERARCHY {
    UCHAR Type, EntryLength, BusId, BusInfo, ParentBus, Reserved[3];
} HALP_MPS_EXT_HIERARCHY, *PHALP_MPS_EXT_HIERARCHY;
typedef struct _HALP_MPS_EXT_COMPAT {
    UCHAR Type, EntryLength, BusId, Modifier;
    ULONG RangeList;
} HALP_MPS_EXT_COMPAT, *PHALP_MPS_EXT_COMPAT;

#include <poppack.h>

C_ASSERT(sizeof(HALP_MPS_FP) == 16);
C_ASSERT(sizeof(HALP_MPS_HEADER) == 44);
C_ASSERT(sizeof(HALP_MPS_CPU) == 20);
C_ASSERT(sizeof(HALP_MPS_IOAPIC) == 8);
C_ASSERT(sizeof(HALP_MPS_EXT_ADDRESS) == 20);
C_ASSERT(sizeof(HALP_MPS_EXT_HIERARCHY) == 8);
C_ASSERT(sizeof(HALP_MPS_EXT_COMPAT) == 8);

extern HALP_APIC_INFO_TABLE HalpApicInfoTable;

#define MPS_CPU 0
#define MPS_BUS 1
#define MPS_IOAPIC 2
#define MPS_INTSRC 3
#define MPS_LINTSRC 4
#define MPS_EXT_ADDRESS 128
#define MPS_EXT_HIERARCHY 129
#define MPS_EXT_COMPAT 130

static BOOLEAN
HalpMpsChecksum(_In_reads_bytes_(Length) const UCHAR *Data, _In_ ULONG Length)
{
    UCHAR Sum = 0;
    ULONG i;
    for (i = 0; i < Length; ++i) Sum = (UCHAR)(Sum + Data[i]);
    return Sum == 0;
}

/*
 * Firmware memory below 1 MiB (BIOS data area, EBDA, option ROM window) and the
 * MP configuration table are not covered by the loader's page tables, so they
 * must be mapped through the HAL heap before they can be read. Dereferencing
 * the physical addresses directly faults on machines where the loader did not
 * map them, and that fault happens too early in boot to be reported.
 */
static PVOID
HalpMpsMap(
    _In_ ULONG PhysicalAddress,
    _In_ ULONG Length,
    _Out_ PULONG PageCount)
{
    PHYSICAL_ADDRESS Address;
    PVOID Mapping;

    *PageCount = 0;
    if (Length == 0 || PhysicalAddress + Length < PhysicalAddress)
        return NULL;

    Address.QuadPart = PhysicalAddress;
    *PageCount = (ULONG)ADDRESS_AND_SIZE_TO_SPAN_PAGES(PhysicalAddress, Length);
    Mapping = HalpMapPhysicalMemory64(Address, *PageCount);
    if (!Mapping)
        *PageCount = 0;
    return Mapping;
}

static BOOLEAN
HalpMpsScan(
    _In_ ULONG Base,
    _In_ ULONG Length,
    _Out_ PHALP_MPS_FP Found)
{
    ULONG Offset, PageCount;
    PUCHAR Mapping;
    BOOLEAN Result = FALSE;

    Mapping = HalpMpsMap(Base, Length, &PageCount);
    if (!Mapping)
        return FALSE;

    for (Offset = 0; Offset + 16 <= Length; Offset += 16)
    {
        PHALP_MPS_FP Fp = (PHALP_MPS_FP)(Mapping + Offset);

        if (RtlCompareMemory(Fp->Signature, "_MP_", 4) == 4 &&
            Fp->Length == 1 && (Fp->Revision == 1 || Fp->Revision == 4) &&
            HalpMpsChecksum((const UCHAR *)Fp, 16))
        {
            /* Keep a copy, the mapping goes away below */
            RtlCopyMemory(Found, Fp, sizeof(*Found));
            Result = TRUE;
            break;
        }
    }

    HalpUnmapVirtualAddress(Mapping, PageCount);
    return Result;
}

static BOOLEAN
HalpMpsFindFloatingPointer(_Out_ PHALP_MPS_FP Found)
{
    volatile const UCHAR *Bda;
    USHORT ConventionalKb, EbdaSegment;
    ULONG EbdaBase, PageCount;

    /*
     * The mapping starts at physical 0x400, the start of the BIOS data area.
     * It holds the EBDA segment at 0x40E and the base memory size in KiB at 0x413.
     */
    Bda = HalpMpsMap(0x400, 0x20, &PageCount);
    if (!Bda)
        return HalpMpsScan(0xF0000, 0x10000, Found);
    EbdaSegment = (USHORT)(Bda[0x0E] | (Bda[0x0F] << 8));
    ConventionalKb = (USHORT)(Bda[0x13] | (Bda[0x14] << 8));
    HalpUnmapVirtualAddress((PVOID)Bda, PageCount);

    /*
     * MPS 1.4 discovery order is EBDA, the last KiB of conventional
     * memory, then the BIOS ROM window. Do not prefer arbitrary data in
     * the first 1 KiB of base memory over the firmware-defined locations.
     */
    EbdaBase = (ULONG)EbdaSegment << 4;
    if (EbdaSegment != 0 && EbdaBase >= 0x80000 && EbdaBase <= 0xA0000 - 0x400)
    {
        if (HalpMpsScan(EbdaBase, 0x400, Found))
            return TRUE;
    }

    if (ConventionalKb != 0 && ConventionalKb <= 640)
    {
        ULONG ConventionalBytes = (ULONG)ConventionalKb * 1024;
        if (ConventionalBytes >= 0x400)
        {
            if (HalpMpsScan(ConventionalBytes - 0x400, 0x400, Found))
                return TRUE;
        }
    }

    return HalpMpsScan(0xF0000, 0x10000, Found);
}

static VOID
HalpMpsUseBspOnly(VOID)
{
    RtlZeroMemory(HalpProcessorIdentity, sizeof(HalpProcessorIdentity));
    HalpProcessorIdentity[0].LapicId =
        (UCHAR)KeGetCurrentPrcb()->InitialApicId;
    HalpProcessorIdentity[0].ProcessorId = 0;
    HalpProcessorIdentity[0].BSPCheck = TRUE;
    HalpApicInfoTable.ProcessorCount = 1;
}


static BOOLEAN
HalpMpsParseExtendedTable(PUCHAR Data, USHORT Length, UCHAR Checksum,
                           const BOOLEAN *BusSeen)
{
    PUCHAR Entry = Data, End = Data + Length;
    UCHAR Sum = Checksum;
    ULONG i;
    for (i = 0; i < Length; ++i) Sum = (UCHAR)(Sum + Data[i]);
    if (Length == 0) return (Checksum == 0);
    if (Sum != 0) return FALSE;

    while (Entry < End) {
        ULONG Size;
        /* Unlike base entries, every MPS 1.4 extended entry includes its
         * length in byte 1. Unknown entries can be skipped safely. */
        if (End - Entry < 2) return FALSE;
        Size = Entry[1];
        if (Size < 2 || (ULONG)(End - Entry) < Size) return FALSE;
        switch (Entry[0]) {
        case MPS_EXT_ADDRESS:
            if (Size != sizeof(HALP_MPS_EXT_ADDRESS)) return FALSE;
            break;
        case MPS_EXT_HIERARCHY:
            if (Size != sizeof(HALP_MPS_EXT_HIERARCHY)) return FALSE;
            break;
        case MPS_EXT_COMPAT:
            if (Size != sizeof(HALP_MPS_EXT_COMPAT)) return FALSE;
            break;
        default:
            Entry += Size;
            continue;
        }
        if (!BusSeen[Entry[2]]) return FALSE;
        if (Entry[0] == MPS_EXT_ADDRESS) {
            PHALP_MPS_EXT_ADDRESS E = (PHALP_MPS_EXT_ADDRESS)Entry;
            ULONG n = HalpApicInfoTable.MpsExtendedAddressRangeCount;
            if (n >= HALP_MPS_MAX_EXT_ADDRESS_RANGES || E->AddressType > 2 ||
                E->Length == 0 || E->Length - 1 > MAXULONGLONG - E->Base) return FALSE;
            HalpApicInfoTable.MpsExtendedAddressRanges[n].BusId = E->BusId;
            HalpApicInfoTable.MpsExtendedAddressRanges[n].AddressType = E->AddressType;
            HalpApicInfoTable.MpsExtendedAddressRanges[n].BaseAddress = E->Base;
            HalpApicInfoTable.MpsExtendedAddressRanges[n].AddressLength = E->Length;
            ++HalpApicInfoTable.MpsExtendedAddressRangeCount;
        } else if (Entry[0] == MPS_EXT_HIERARCHY) {
            PHALP_MPS_EXT_HIERARCHY E = (PHALP_MPS_EXT_HIERARCHY)Entry;
            ULONG n = HalpApicInfoTable.MpsBusHierarchyCount;
            if (n >= HALP_MPS_MAX_BUS_HIERARCHIES || E->BusId == E->ParentBus ||
                !BusSeen[E->ParentBus] || (E->BusInfo & ~1) || E->Reserved[0] || E->Reserved[1] || E->Reserved[2]) return FALSE;
            HalpApicInfoTable.MpsBusHierarchies[n].BusId = E->BusId;
            HalpApicInfoTable.MpsBusHierarchies[n].BusInfo = E->BusInfo;
            HalpApicInfoTable.MpsBusHierarchies[n].ParentBus = E->ParentBus;
            ++HalpApicInfoTable.MpsBusHierarchyCount;
        } else {
            PHALP_MPS_EXT_COMPAT E = (PHALP_MPS_EXT_COMPAT)Entry;
            ULONG n = HalpApicInfoTable.MpsCompatibilityRangeCount;
            if (n >= HALP_MPS_MAX_COMPATIBILITY_RANGES || E->Modifier > 1 || E->RangeList > 1) return FALSE;
            HalpApicInfoTable.MpsCompatibilityRanges[n].BusId = E->BusId;
            HalpApicInfoTable.MpsCompatibilityRanges[n].Modifier = E->Modifier;
            HalpApicInfoTable.MpsCompatibilityRanges[n].Address = E->RangeList;
            ++HalpApicInfoTable.MpsCompatibilityRangeCount;
        }
        Entry += Size;
    }
    return Entry == End;
}

static BOOLEAN
HalpMpsParseTable(_In_ PHALP_MPS_HEADER Table, _In_ ULONG MappedLength)
{
    PUCHAR Entry, End, Scan;
    ULONG i, ScanIndex, CpuCount = 0, IoCount = 0;
    UCHAR BootId = (UCHAR)KeGetCurrentPrcb()->InitialApicId;
    BOOLEAN BootFound = FALSE;
    BOOLEAN BootFlagFound = FALSE;
    BOOLEAN BusSeen[256] = {FALSE};
    ULONG BusTypes[256] = {0};

    if (MappedLength < sizeof(*Table) ||
        (ULONG)Table->Length + Table->ExtendedLength > MappedLength ||
        (Table->Revision == 1 && Table->ExtendedLength) ||
        (ULONG_PTR)Table + Table->Length + Table->ExtendedLength < (ULONG_PTR)Table ||
        RtlCompareMemory(Table->Signature, "PCMP", 4) != 4 ||
        Table->Length < sizeof(*Table) ||
        Table->LocalApicAddress == 0 ||
        (Table->LocalApicAddress & (PAGE_SIZE - 1)) != 0 ||
        (Table->Revision != 1 && Table->Revision != 4) ||
        !HalpMpsChecksum((const UCHAR *)Table, Table->Length))
        return FALSE;

    RtlZeroMemory(&HalpApicInfoTable, sizeof(HalpApicInfoTable));
    RtlZeroMemory(HalpProcessorIdentity, sizeof(HalpProcessorIdentity));
    HalpApicInfoTable.ApicMode = HALP_APIC_MODE_LEGACY;
    HalpApicInfoTable.LocalApicPA = Table->LocalApicAddress;
    Entry = (PUCHAR)(Table + 1);
    End = (PUCHAR)Table + Table->Length;

    /* Bus descriptors may appear anywhere in the base entry list. Resolve
     * their classes before interpreting any interrupt source entries. */
    Scan = Entry;
    for (ScanIndex = 0; ScanIndex < Table->EntryCount; ++ScanIndex)
    {
        ULONG ScanSize;
        if (Scan >= End) return FALSE;
        switch (Scan[0])
        {
        case MPS_CPU: ScanSize = sizeof(HALP_MPS_CPU); break;
        case MPS_BUS: ScanSize = 8; break;
        case MPS_IOAPIC: ScanSize = sizeof(HALP_MPS_IOAPIC); break;
        case MPS_INTSRC:
        case MPS_LINTSRC: ScanSize = 8; break;
        default: return FALSE;
        }
        if ((ULONG)(End - Scan) < ScanSize) return FALSE;
        if (Scan[0] == MPS_BUS)
        {
            if (BusSeen[Scan[1]]) return FALSE;
            BusSeen[Scan[1]] = TRUE;
            if (RtlCompareMemory(Scan + 2, "ISA   ", 6) == 6) BusTypes[Scan[1]] = 1;
            else if (RtlCompareMemory(Scan + 2, "EISA  ", 6) == 6) BusTypes[Scan[1]] = 2;
            else if (RtlCompareMemory(Scan + 2, "PCI   ", 6) == 6) BusTypes[Scan[1]] = 3;
            else if (RtlCompareMemory(Scan + 2, "MCA   ", 6) == 6) BusTypes[Scan[1]] = 4;
        }
        Scan += ScanSize;
    }
    if (Scan != End) return FALSE;

    for (i = 0; i < Table->EntryCount; ++i) {
        ULONG Size;
        if (Entry >= End) return FALSE;
        switch (Entry[0]) {
        case MPS_CPU: Size = sizeof(HALP_MPS_CPU); break;
        case MPS_BUS: Size = 8; break;
        case MPS_IOAPIC: Size = sizeof(HALP_MPS_IOAPIC); break;
        case MPS_INTSRC:
        case MPS_LINTSRC: Size = 8; break;
        default: return FALSE;
        }
        if ((ULONG)(End - Entry) < Size) return FALSE;

        if (Entry[0] == MPS_CPU) {
            PHALP_MPS_CPU Cpu = (PHALP_MPS_CPU)Entry;
            if (Cpu->Flags & 1)
            {
                ULONG Previous;

                if ((Cpu->Flags & ~3) != 0 ||
                    Cpu->ApicId == 0xFF ||
                    CpuCount >= MAXIMUM_PROCESSORS)
                    return FALSE;

                for (Previous = 0; Previous < CpuCount; ++Previous)
                {
                    if (HalpProcessorIdentity[Previous].LapicId == Cpu->ApicId)
                        return FALSE;
                }

                if (Cpu->ApicId == BootId)
                {
                    BootFound = TRUE;
                    if (Cpu->Flags & 2) BootFlagFound = TRUE;
                }
                else if (Cpu->Flags & 2)
                {
                    /* The firmware must not identify a different BSP. */
                    return FALSE;
                }

                HalpProcessorIdentity[CpuCount].ProcessorId = Cpu->ApicId;
                HalpProcessorIdentity[CpuCount].LapicId = Cpu->ApicId;
                HalpProcessorIdentity[CpuCount].BSPCheck = (Cpu->Flags & 2) != 0;
                ++CpuCount;
            }
        } else if (Entry[0] == MPS_IOAPIC) {
            PHALP_MPS_IOAPIC Io = (PHALP_MPS_IOAPIC)Entry;
            if (Io->Flags & 1)
            {
                ULONG Previous;
                if ((Io->Flags & ~1) != 0 ||
                    Io->ApicId == 0xFF || Io->Address == Table->LocalApicAddress ||
                    Io->Address == 0 ||
                    (Io->Address & (PAGE_SIZE - 1)) != 0 ||
                    IoCount >= HALP_APIC_INFO_TABLE_IOAPIC_NUMBER)
                    return FALSE;
                for (Previous = 0; Previous < IoCount; ++Previous)
                    if (HalpApicInfoTable.IoApicId[Previous] == Io->ApicId ||
                        HalpApicInfoTable.IoApicPA[Previous] == Io->Address)
                        return FALSE;
                HalpApicInfoTable.IoApicPA[IoCount] = Io->Address;
                HalpApicInfoTable.IoApicId[IoCount] = Io->ApicId;
                ++IoCount;
            }
        } else if (Entry[0] == MPS_INTSRC) {
            HALP_MPS_INTERRUPT_ROUTE *Route;
            ULONG n = HalpApicInfoTable.MpsInterruptRouteCount;
            if (n >= HALP_MPS_MAX_INTERRUPT_ROUTES) return FALSE;
            Route = &HalpApicInfoTable.MpsInterruptRoutes[n];
            Route->InterruptType = Entry[1];
            RtlCopyMemory(&Route->Flags, Entry + 2, sizeof(Route->Flags));
            if (Route->InterruptType > 3 ||
                (Route->Flags & 0xFFF0) ||
                ((Route->Flags & 3) == 2) || (((Route->Flags >> 2) & 3) == 2) ||
                !BusSeen[Entry[4]])
                return FALSE;
            Route->SourceBus = Entry[4];
            Route->SourceBusType = (UCHAR)BusTypes[Entry[4]];
            Route->SourceBusIrq = Entry[5];
            Route->DestinationApic = Entry[6];
            Route->DestinationInt = Entry[7];
            Route->GlobalSystemInterrupt = MAXULONG;
            ++HalpApicInfoTable.MpsInterruptRouteCount;
        } else if (Entry[0] == MPS_LINTSRC) {
            USHORT Flags;
            RtlCopyMemory(&Flags, Entry + 2, sizeof(Flags));
            if (Entry[1] > 3 || Entry[7] > 1 || (Flags & 0xFFF0) ||
                (Flags & 3) == 2 || ((Flags >> 2) & 3) == 2 || !BusSeen[Entry[4]])
                return FALSE;

            /* MPS type 1 is NMI. ExtINT stays masked with the legacy PIC;
             * fixed LINT sources need a separate vector allocation. */
            if (Entry[1] == 1)
            {
                HALP_LOCAL_NMI_ROUTE *Route;
                ULONG n = HalpApicInfoTable.LocalNmiRouteCount;
                if (n >= HALP_MAX_LOCAL_NMI_ROUTES) return FALSE;
                Route = &HalpApicInfoTable.LocalNmiRoutes[n];
                Route->ProcessorId = Entry[6];
                Route->AllProcessors = Entry[6] == 0xFF;
                Route->MatchApicId = TRUE;
                Route->Flags = Flags;
                Route->Lint = Entry[7];
                ++HalpApicInfoTable.LocalNmiRouteCount;
            }
        }
        Entry += Size;
    }

    if (Entry != End || CpuCount == 0 || !BootFound || !BootFlagFound)
        return FALSE;

    /* Every interrupt source must name an IOAPIC present in the table. */
    for (i = 0; i < HalpApicInfoTable.MpsInterruptRouteCount; ++i)
    {
        ULONG IoIndex;
        BOOLEAN DestinationFound = FALSE;
        HALP_MPS_INTERRUPT_ROUTE *Route =
            &HalpApicInfoTable.MpsInterruptRoutes[i];

        for (IoIndex = 0; IoIndex < IoCount; ++IoIndex)
        {
            if (HalpApicInfoTable.IoApicId[IoIndex] == Route->DestinationApic)
            {
                DestinationFound = TRUE;
                break;
            }
        }

        /* MPS permits a broadcast destination. A single controller gives
         * it an unambiguous GSI; otherwise keep the route unresolved rather
         * than rejecting the entire processor topology. */
        if (Route->DestinationApic == 0xFF)
        {
            if (IoCount == 1)
                Route->DestinationApic = (UCHAR)HalpApicInfoTable.IoApicId[0];
            continue;
        }
        if (!DestinationFound)
            return FALSE;
    }
    for (i = 0; i < CpuCount; ++i)
        if (HalpProcessorIdentity[i].LapicId == BootId) break;
    if (i == CpuCount) return FALSE;
    if (i) {
        PROCESSOR_IDENTITY Bsp = HalpProcessorIdentity[i];
        RtlMoveMemory(&HalpProcessorIdentity[1], &HalpProcessorIdentity[0],
                      i * sizeof(PROCESSOR_IDENTITY));
        HalpProcessorIdentity[0] = Bsp;
    }
    HalpProcessorIdentity[0].BSPCheck = TRUE;
    HalpApicInfoTable.ProcessorCount = CpuCount;
    HalpApicInfoTable.IOAPICCount = IoCount;
    return HalpMpsParseExtendedTable((PUCHAR)Table + Table->Length,
                                     Table->ExtendedLength,
                                     Table->ExtendedChecksum, BusSeen);
}

/* Maps the configuration table (base and extended part) and parses it */
static BOOLEAN
HalpMpsParseTablePhysical(_In_ ULONG TableAddress)
{
    PHALP_MPS_HEADER Header;
    ULONG PageCount, TotalLength;
    BOOLEAN Result;

    /* Map just the header first, the sizes in it are not trusted yet */
    Header = HalpMpsMap(TableAddress, sizeof(*Header), &PageCount);
    if (!Header)
        return FALSE;

    if (RtlCompareMemory(Header->Signature, "PCMP", 4) != 4 ||
        Header->Length < sizeof(*Header))
    {
        HalpUnmapVirtualAddress(Header, PageCount);
        return FALSE;
    }
    TotalLength = (ULONG)Header->Length + Header->ExtendedLength;
    HalpUnmapVirtualAddress(Header, PageCount);

    /* Now map everything the table claims to occupy */
    Header = HalpMpsMap(TableAddress, TotalLength, &PageCount);
    if (!Header)
        return FALSE;
    Result = HalpMpsParseTable(Header, TotalLength);
    HalpUnmapVirtualAddress(Header, PageCount);
    return Result;
}

VOID
HalpParseApicTables(_In_ PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    HALP_MPS_FP Fp;
    UNREFERENCED_PARAMETER(LoaderBlock);

    if (!HalpMpsFindFloatingPointer(&Fp) || Fp.Feature[0] != 0 ||
        Fp.TableAddress == 0 || (Fp.TableAddress & 0x0F) != 0 ||
        !HalpMpsParseTablePhysical(Fp.TableAddress)) {
        DPRINT1("HALMP: No usable Intel MPS configuration; continuing with BSP only\n");
        RtlZeroMemory(&HalpApicInfoTable, sizeof(HalpApicInfoTable));
        HalpMpsUseBspOnly();
    } else {
        HalpApicInfoTable.MpsImcrPresent = ((Fp.Feature[1] & 0x80) != 0);
    }
}

BOOLEAN
NTAPI
HalpMpsGetPciInterruptGsi(
    _In_ ULONG BusNumber,
    _In_ ULONG DeviceNumber,
    _In_ ULONG InterruptPin,
    _Out_ PULONG GlobalSystemInterrupt)
{
    ULONG Index, Gsi = MAXULONG;
    UCHAR SourceBusIrq;

    if (GlobalSystemInterrupt == NULL ||
        HalpApicInfoTable.ApicMode != HALP_APIC_MODE_LEGACY ||
        BusNumber > 0xFF || DeviceNumber > 31 ||
        InterruptPin < 1 || InterruptPin > 4)
        return FALSE;

    /* MPS encodes PCI INT[A..D] as device-number << 2 | pin[1:0]. */
    SourceBusIrq = (UCHAR)((DeviceNumber << 2) | (InterruptPin - 1));
    for (Index = 0; Index < HalpApicInfoTable.MpsInterruptRouteCount; ++Index)
    {
        PHALP_MPS_INTERRUPT_ROUTE Route =
            &HalpApicInfoTable.MpsInterruptRoutes[Index];
        if (Route->SourceBusType == 3 &&
            Route->SourceBus == (UCHAR)BusNumber &&
            Route->SourceBusIrq == SourceBusIrq &&
            Route->InterruptType == 0 &&
            Route->GlobalSystemInterrupt != MAXULONG)
        {
            /* A malformed table may assign the same PCI INTx source to
             * multiple pins. Never return an arbitrary one. */
            if (Gsi != MAXULONG && Gsi != Route->GlobalSystemInterrupt)
                return FALSE;
            Gsi = Route->GlobalSystemInterrupt;
        }
    }
    if (Gsi == MAXULONG)
        return FALSE;
    *GlobalSystemInterrupt = Gsi;
    return TRUE;
}

VOID
HalpPrintApicTables(VOID)
{
#if DBG
    ULONG i;
    DPRINT1("HALMP: Physical processor count: %lu\n",
            HalpApicInfoTable.ProcessorCount);
    for (i = 0; i < HalpApicInfoTable.ProcessorCount; ++i)
        DPRINT1(" CPU %lu: APIC ID %lu, BSP %u, Started %u, PRCB %p\n",
                i, HalpProcessorIdentity[i].LapicId,
                HalpProcessorIdentity[i].BSPCheck,
                HalpProcessorIdentity[i].ProcessorStarted,
                HalpProcessorIdentity[i].ProcessorPrcb);
#endif
}
