/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Initialize RC95's existing explicit-width PEB/TEB declarations
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_ENV_H
#define RC95_WOW64_ENV_H

#include <reactos/rc95wow64.h>

/* Consumes the existing RC95 NDK PEB32/TEB32 declarations. No new
 * Windows-private offsets are asserted here. Native pointer-bearing
 * structures (loader lists, TLS, heap, process parameters) are not aliased. */
#ifdef _M_AMD64
static __inline ULONG
Rc95Wow64LowAddress(ULONG_PTR Value)
{
    return Value <= RC95_WOW64_USER_LIMIT ? (ULONG)Value : 0;
}

static __inline ULONG
Rc95Wow64BoundedSize(ULONG_PTR Value)
{
    return Value <= MAXULONG ? (ULONG)Value : MAXULONG;
}

static __inline VOID
Rc95Wow64InitializePeb32(PPEB32 Guest, const PEB *Native, ULONG ImageBase)
{
    ULONG Base = PtrToUlong(Guest);
    PULONG Bitmaps = (PULONG)((PUCHAR)Guest + sizeof(*Guest));
    C_ASSERT(sizeof(PEB32) + 6 * sizeof(ULONG) < PAGE_SIZE);
    RtlZeroMemory(Guest, PAGE_SIZE);
    Guest->InheritedAddressSpace = Native->InheritedAddressSpace;
    Guest->BeingDebugged = Native->BeingDebugged;
    Guest->ImageBaseAddress = ImageBase;
    /* The initial mutant is an invalid-handle sentinel, not a pointer. */
    Guest->Mutant = MAXULONG;
    Guest->AnsiCodePageData = Rc95Wow64LowAddress((ULONG_PTR)Native->AnsiCodePageData);
    Guest->OemCodePageData = Rc95Wow64LowAddress((ULONG_PTR)Native->OemCodePageData);
    Guest->UnicodeCaseTableData = Rc95Wow64LowAddress((ULONG_PTR)Native->UnicodeCaseTableData);
    Guest->NumberOfProcessors = min(Native->NumberOfProcessors, 32u);
    Guest->NtGlobalFlag = Native->NtGlobalFlag;
    Guest->CriticalSectionTimeout = Native->CriticalSectionTimeout;
    Guest->HeapSegmentReserve = Rc95Wow64BoundedSize(Native->HeapSegmentReserve);
    Guest->HeapSegmentCommit = Rc95Wow64BoundedSize(Native->HeapSegmentCommit);
    Guest->HeapDeCommitTotalFreeThreshold = Rc95Wow64BoundedSize(Native->HeapDeCommitTotalFreeThreshold);
    Guest->HeapDeCommitFreeBlockThreshold = Rc95Wow64BoundedSize(Native->HeapDeCommitFreeBlockThreshold);
    /* Explicit two-ULONG RTL bitmap descriptors, with guest pointers into
     * this PEB's own storage; reserve TLS slot zero as the native RTL does. */
    Bitmaps[0] = 64;
    Bitmaps[1] = Base + FIELD_OFFSET(PEB32, TlsBitmapBits);
    Bitmaps[2] = 1024;
    Bitmaps[3] = Base + FIELD_OFFSET(PEB32, TlsExpansionBitmapBits);
    Guest->TlsBitmap = PtrToUlong(Bitmaps);
    Guest->TlsExpansionBitmap = PtrToUlong(Bitmaps + 2);
    Guest->TlsBitmapBits[0] = 1;
    /* Expansion index 64 is available; only inline zero is reserved. */
#if (NTDDI_VERSION >= NTDDI_WS03)
    Bitmaps[4] = 128;
    Bitmaps[5] = Base + FIELD_OFFSET(PEB32, FlsBitmapBits);
    Guest->FlsBitmap = PtrToUlong(Bitmaps + 4);
    Guest->FlsBitmapBits[0] = 1;
#endif
    Guest->ProcessHeaps = PtrToUlong(Bitmaps + 6);
    Guest->MaximumNumberOfHeaps = (ULONG)((PAGE_SIZE - sizeof(*Guest)) / sizeof(ULONG)) - 6;
    Guest->OSMajorVersion = Native->OSMajorVersion;
    Guest->OSMinorVersion = Native->OSMinorVersion;
    Guest->OSBuildNumber = Native->OSBuildNumber;
    Guest->OSCSDVersion = Native->OSCSDVersion;
    Guest->OSPlatformId = Native->OSPlatformId;
    Guest->ImageSubsystem = Native->ImageSubsystem;
    Guest->ImageSubsystemMajorVersion = Native->ImageSubsystemMajorVersion;
    Guest->ImageSubsystemMinorVersion = Native->ImageSubsystemMinorVersion;
    Guest->ImageProcessAffinityMask = (ULONG)Native->ImageProcessAffinityMask;
    Guest->SessionId = Native->SessionId;
#if (NTDDI_VERSION >= NTDDI_WINXP)
    Guest->MinimumStackCommit = Rc95Wow64BoundedSize(Native->MinimumStackCommit);
#endif
#if (NTDDI_VERSION >= NTDDI_WS03)
    Guest->FlsListHead.Flink = Guest->FlsListHead.Blink =
        Base + FIELD_OFFSET(PEB32, FlsListHead);
#endif
}

static __inline VOID
Rc95Wow64InitializeTeb32(PTEB32 Guest, const TEB *Native, PPEB32 Peb,
                          ULONG StackBase, ULONG StackLimit, ULONG Deallocation)
{
    ULONG Base = PtrToUlong(Guest);
    RtlZeroMemory(Guest, sizeof(*Guest));
    Guest->NtTib.ExceptionList = MAXULONG;
    Guest->NtTib.Self = Base;
    Guest->NtTib.Version = Native->NtTib.Version;
    Guest->NtTib.StackBase = StackBase;
    Guest->NtTib.StackLimit = StackLimit;
    Guest->DeallocationStack = Deallocation;
    Guest->ClientId.UniqueProcess = (ULONG)(ULONG_PTR)Native->ClientId.UniqueProcess;
    Guest->ClientId.UniqueThread = (ULONG)(ULONG_PTR)Native->ClientId.UniqueThread;
    Guest->RealClientId = Guest->ClientId;
    Guest->ProcessEnvironmentBlock = PtrToUlong(Peb);
    Guest->CurrentLocale = Native->CurrentLocale;
    Guest->StaticUnicodeString.MaximumLength = (USHORT)sizeof(Guest->StaticUnicodeBuffer);
    Guest->StaticUnicodeString.Buffer = Base + FIELD_OFFSET(TEB32, StaticUnicodeBuffer);
    Guest->TlsLinks.Flink = Guest->TlsLinks.Blink = Base + FIELD_OFFSET(TEB32, TlsLinks);
}
#endif
#endif
