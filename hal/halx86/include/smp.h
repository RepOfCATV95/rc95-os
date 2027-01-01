/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Header File for SMP support
 * COPYRIGHT:   Copyright 2021 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

/* This table is filled for each physical processor on system */
typedef struct _PROCESSOR_IDENTITY
{
    ULONG ProcessorId;
    ULONG LapicId;
    volatile BOOLEAN ProcessorStarted;
    BOOLEAN BSPCheck;
    PKPRCB ProcessorPrcb;
} PROCESSOR_IDENTITY, *PPROCESSOR_IDENTITY;

extern PROCESSOR_IDENTITY HalpProcessorIdentity[MAXIMUM_PROCESSORS];

extern PHYSICAL_ADDRESS HalpLowStubPhysicalAddress;
extern PVOID HalpLowStub;

BOOLEAN
NTAPI
HalpInitializeLowStub(_In_ PLOADER_PARAMETER_BLOCK LoaderBlock);

/* Shared firmware topology consumed by the common APIC implementation. */
#define HALP_APIC_INFO_TABLE_IOAPIC_NUMBER 256
#define HALP_ISA_IRQ_COUNT 16
#define HALP_MPS_MAX_INTERRUPT_ROUTES 256
#define HALP_MPS_MAX_EXT_ADDRESS_RANGES 32
#define HALP_MPS_MAX_BUS_HIERARCHIES 32
#define HALP_MPS_MAX_COMPATIBILITY_RANGES 32
#define HALP_MAX_LOCAL_NMI_ROUTES (2 * MAXIMUM_PROCESSORS + 2)

typedef struct _HALP_LOCAL_NMI_ROUTE
{
    ULONG ProcessorId;
    USHORT Flags;
    UCHAR Lint;
    BOOLEAN AllProcessors;
    BOOLEAN MatchApicId;
} HALP_LOCAL_NMI_ROUTE;

typedef struct _HALP_MPS_INTERRUPT_ROUTE
{
    UCHAR InterruptType;
    USHORT Flags;
    UCHAR SourceBus;
    UCHAR SourceBusType;
    UCHAR SourceBusIrq;
    UCHAR DestinationApic;
    UCHAR DestinationInt;
    ULONG GlobalSystemInterrupt;
} HALP_MPS_INTERRUPT_ROUTE, *PHALP_MPS_INTERRUPT_ROUTE;

typedef struct _HALP_MPS_EXT_ADDRESS_RANGE
{
    UCHAR BusId;
    UCHAR AddressType;
    ULONGLONG BaseAddress;
    ULONGLONG AddressLength;
} HALP_MPS_EXT_ADDRESS_RANGE, *PHALP_MPS_EXT_ADDRESS_RANGE;

typedef struct _HALP_MPS_BUS_HIERARCHY
{
    UCHAR BusId;
    UCHAR BusInfo;
    UCHAR ParentBus;
} HALP_MPS_BUS_HIERARCHY, *PHALP_MPS_BUS_HIERARCHY;

typedef struct _HALP_MPS_COMPATIBILITY_RANGE
{
    UCHAR BusId;
    UCHAR Modifier;
    ULONG Address;
} HALP_MPS_COMPATIBILITY_RANGE, *PHALP_MPS_COMPATIBILITY_RANGE;

typedef struct _HALP_APIC_INFO_TABLE
{
    ULONG ApicMode;
    ULONG ProcessorCount;
    ULONG IOAPICCount;
    ULONG LocalApicPA;
    ULONG IoApicVA[HALP_APIC_INFO_TABLE_IOAPIC_NUMBER];
    ULONG IoApicPA[HALP_APIC_INFO_TABLE_IOAPIC_NUMBER];
    ULONG IoApicId[HALP_APIC_INFO_TABLE_IOAPIC_NUMBER];
    ULONG IoApicIrqBase[HALP_APIC_INFO_TABLE_IOAPIC_NUMBER];
    ULONG IsaIrqGsi[HALP_ISA_IRQ_COUNT];
    KINTERRUPT_POLARITY IsaIrqPolarity[HALP_ISA_IRQ_COUNT];
    KINTERRUPT_MODE IsaIrqTrigger[HALP_ISA_IRQ_COUNT];
    ULONG MpsInterruptRouteCount;
    HALP_MPS_INTERRUPT_ROUTE MpsInterruptRoutes[HALP_MPS_MAX_INTERRUPT_ROUTES];
    ULONG MpsExtendedAddressRangeCount;
    HALP_MPS_EXT_ADDRESS_RANGE MpsExtendedAddressRanges[HALP_MPS_MAX_EXT_ADDRESS_RANGES];
    ULONG MpsBusHierarchyCount;
    HALP_MPS_BUS_HIERARCHY MpsBusHierarchies[HALP_MPS_MAX_BUS_HIERARCHIES];
    ULONG MpsCompatibilityRangeCount;
    HALP_MPS_COMPATIBILITY_RANGE MpsCompatibilityRanges[HALP_MPS_MAX_COMPATIBILITY_RANGES];
    BOOLEAN MpsImcrPresent;
    ULONG LocalNmiRouteCount;
    HALP_LOCAL_NMI_ROUTE LocalNmiRoutes[HALP_MAX_LOCAL_NMI_ROUTES];
} HALP_APIC_INFO_TABLE, *PHALP_APIC_INFO_TABLE;

/* HALP_APIC_INFO_TABLE.ApicMode values */
// TODO: What are the other modes/values?
#define HALP_APIC_MODE_LEGACY 0x00000010

VOID
HalpParseApicTables(
    _In_ PLOADER_PARAMETER_BLOCK LoaderBlock);

VOID
HalpSetupProcessorsTable(
    _In_ UINT32 NTProcessorNumber);

BOOLEAN
NTAPI
HalpMpsGetPciInterruptGsi(
    _In_ ULONG BusNumber,
    _In_ ULONG DeviceNumber,
    _In_ ULONG InterruptPin,
    _Out_ PULONG GlobalSystemInterrupt);

VOID
HalpPrintApicTables(VOID);

VOID
FASTCALL
HalpBroadcastClockIpi(
    _In_ UCHAR Vector);

/* APIC specific functions inside apic/apicsmp.c */

VOID
ApicStopApplicationProcessor(
    _In_ ULONG NTProcessorNumber);

VOID
ApicStartApplicationProcessor(
    _In_ ULONG NTProcessorNumber,
    _In_ PHYSICAL_ADDRESS StartupLoc);

BOOLEAN ApicRestartApplicationProcessor(ULONG Number, ULONG ApicId,
                                        PHYSICAL_ADDRESS StartupLoc);
NTSTATUS NTAPI HalpRestartHiberProcessor(ULONG Number, ULONG ApicId,
    PKPROCESSOR_STATE State, volatile LONG *Phase, LONG Acknowledged);

VOID
NTAPI
HalpRequestIpi(
    _In_ KAFFINITY TargetProcessors);

VOID
NTAPI
HalpBroadcastIpiSpecifyVector(
    _In_ UCHAR Vector,
    _In_ BOOLEAN IncludeSelf);

VOID
NTAPI
HalRequestIpiSpecifyVector(
    _In_ KAFFINITY TargetSet,
    _In_ UCHAR Vector);

#ifdef _M_AMD64

NTHALAPI
VOID
NTAPI
HalpSendNMI(
    _In_ KAFFINITY TargetSet);

NTHALAPI
VOID
NTAPI
HalpSendSoftwareInterrupt(
    _In_ KAFFINITY TargetSet,
    _In_ KIRQL Irql);

#endif // _M_AMD64
