/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    PE32 image-section loader for controlled compatibility-mode entry
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#include <ntdll.h>
#include <reactos/rc95wow64.h>
#include "reloc.h"
#include "imports.h"

BOOLEAN WowImageRetained(ULONG);
NTSTATUS NTAPI Rc95Wow64RunGuestImage(ULONG, ULONG, ULONG, const UNICODE_STRING *, const UNICODE_STRING *, RC95_WOW64_RUN_RESULT *);

/* Use the kernel SEC_IMAGE mapper for image layout and page protections.
 * The private entry ABI is not a normal executable/DLL initialization ABI.
 * Resolve explicitly supported import veneers; the provider validates static TLS after relocation. */
static NTSTATUS
WowValidatePe32(PVOID Base, SIZE_T Size, PULONG Entry, PIMAGE_NT_HEADERS32 *Headers)
{
    PIMAGE_NT_HEADERS Nt;
    PIMAGE_NT_HEADERS32 Pe;
    PIMAGE_SECTION_HEADER Section;
    ULONG i, Rva, Count;
    SIZE_T Offset;
    NTSTATUS Status;

    Status = RtlImageNtHeaderEx(0, Base, Size, &Nt);
    if (!NT_SUCCESS(Status)) return Status;
    Pe = (PIMAGE_NT_HEADERS32)Nt;
    Offset = (PBYTE)Pe - (PBYTE)Base;
    if (Offset > Size || Size - Offset < sizeof(*Pe) ||
        Pe->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
        Pe->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC ||
        Pe->FileHeader.SizeOfOptionalHeader != sizeof(IMAGE_OPTIONAL_HEADER32) ||
        !(Pe->FileHeader.Characteristics & IMAGE_FILE_EXECUTABLE_IMAGE) ||
        (Pe->FileHeader.Characteristics & IMAGE_FILE_DLL) ||
        Pe->OptionalHeader.SizeOfImage > Size ||
        Pe->OptionalHeader.SizeOfHeaders > Pe->OptionalHeader.SizeOfImage)
        return STATUS_INVALID_IMAGE_FORMAT;

    Count = Pe->OptionalHeader.NumberOfRvaAndSizes;
    if (Count > IMAGE_NUMBEROF_DIRECTORY_ENTRIES) return STATUS_INVALID_IMAGE_FORMAT;
    for (i = 0; i < Count; ++i)
    {
        if (i == IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT || i == IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR ||
            i == IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG)
        {
            if (Pe->OptionalHeader.DataDirectory[i].VirtualAddress ||
                Pe->OptionalHeader.DataDirectory[i].Size)
                return STATUS_NOT_SUPPORTED;
        }
    }
    Rva = Pe->OptionalHeader.AddressOfEntryPoint;
    if (!Rva || Rva >= Pe->OptionalHeader.SizeOfImage) return STATUS_INVALID_IMAGE_FORMAT;
    Section = IMAGE_FIRST_SECTION(Pe);
    Offset = (PBYTE)Section - (PBYTE)Base;
    if (Offset > Size || Pe->FileHeader.NumberOfSections > (Size - Offset) / sizeof(*Section))
        return STATUS_INVALID_IMAGE_FORMAT;
    for (i = 0; i < Pe->FileHeader.NumberOfSections; ++i, ++Section)
    {
        if (Section->Characteristics & IMAGE_SCN_MEM_SHARED)
            return STATUS_NOT_SUPPORTED;
        if ((Section->Characteristics & (IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_WRITE)) ==
            (IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_WRITE))
            return STATUS_NOT_SUPPORTED;
    }
    Section = IMAGE_FIRST_SECTION(Pe);
    for (i = 0; i < Pe->FileHeader.NumberOfSections; ++i, ++Section)
    {
        if ((Section->Characteristics & IMAGE_SCN_MEM_EXECUTE) &&
            Rva >= Section->VirtualAddress &&
            Rva - Section->VirtualAddress < Section->Misc.VirtualSize)
        {
            *Entry = PtrToUlong(Base) + Rva;
            *Headers = Pe;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_INVALID_IMAGE_FORMAT;
}

typedef struct _WOW_RELOC_CONTEXT
{
    PBYTE Base;
    ULONG Delta;
    NTSTATUS Status;
} WOW_RELOC_CONTEXT;

/* Temporarily remove execute permission while patching one page; restore
 * the exact protection instead of guessing it from section flags. */
static int
WowPatchRelocation(void *Context, uint32_t Rva)
{
    WOW_RELOC_CONTEXT *Reloc = Context;
    PVOID Protect = Reloc->Base + Rva;
    SIZE_T Length = sizeof(ULONG);
    ULONG Old, Ignored, Value;

    Reloc->Status = NtProtectVirtualMemory(NtCurrentProcess(), &Protect, &Length,
                                          PAGE_READWRITE, &Old);
    if (!NT_SUCCESS(Reloc->Status)) return 0;
    RtlCopyMemory(&Value, Reloc->Base + Rva, sizeof(Value));
    Value += Reloc->Delta;
    RtlCopyMemory(Reloc->Base + Rva, &Value, sizeof(Value));
    Reloc->Status = NtProtectVirtualMemory(NtCurrentProcess(), &Protect, &Length,
                                          Old, &Ignored);
    return NT_SUCCESS(Reloc->Status);
}

static NTSTATUS
WowRelocatePe32(PVOID Base, PIMAGE_NT_HEADERS32 Pe)
{
    PIMAGE_DATA_DIRECTORY Directory;
    WOW_RELOC_CONTEXT Reloc;
    if (Pe->OptionalHeader.ImageBase == PtrToUlong(Base)) return STATUS_SUCCESS;
    if ((Pe->FileHeader.Characteristics & IMAGE_FILE_RELOCS_STRIPPED) ||
        Pe->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_BASERELOC)
        return STATUS_CONFLICTING_ADDRESSES;
    Directory = &Pe->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    Reloc.Base = Base;
    Reloc.Delta = PtrToUlong(Base) - Pe->OptionalHeader.ImageBase;
    Reloc.Status = STATUS_SUCCESS;
    if (!WowRelocWalk(Base, Pe->OptionalHeader.SizeOfImage, Pe->OptionalHeader.SizeOfHeaders,
                      Directory->VirtualAddress, Directory->Size, NULL, NULL))
        return STATUS_INVALID_IMAGE_FORMAT;
    if (!WowRelocWalk(Base, Pe->OptionalHeader.SizeOfImage, Pe->OptionalHeader.SizeOfHeaders,
                      Directory->VirtualAddress, Directory->Size, WowPatchRelocation, &Reloc))
        return NT_SUCCESS(Reloc.Status) ? STATUS_INVALID_IMAGE_FORMAT : Reloc.Status;
    return NtFlushInstructionCache(NtCurrentProcess(), Base, Pe->OptionalHeader.SizeOfImage);
}

/* Resolve only names with a verified matching private gateway slot shape.
 * This is not a general DLL loader: no ordinals, forwarders, bound native
 * addresses or arbitrary dependencies are accepted. */
static BOOLEAN
WowImportRange(ULONG Size, ULONG Rva, ULONG Count)
{
    return Rva && Rva < Size && Count <= Size - Rva;
}

static BOOLEAN
WowImportName(PBYTE Base, ULONG Size, ULONG Rva, const char *Name, BOOLEAN Module)
{
    ULONG i;
    if (!WowImportRange(Size, Rva, 1)) return FALSE;
    for (i = 0; Rva + i < Size && Name[i]; ++i)
    {
        UCHAR A = Base[Rva + i], B = Name[i];
        if (Module)
        {
            if (A >= 'A' && A <= 'Z') A += 'a' - 'A';
            if (B >= 'A' && B <= 'Z') B += 'a' - 'A';
        }
        if (A != B) return FALSE;
    }
    return Rva + i < Size && !Name[i] && !Base[Rva + i];
}

NTSTATUS
WowBindImports(ULONG ImageBase, PBYTE Gate)
{
    PBYTE Base = UlongToPtr(ImageBase);
    PIMAGE_NT_HEADERS32 Pe;
    PIMAGE_DATA_DIRECTORY Directory;
    IMAGE_IMPORT_DESCRIPTOR Desc;
    ULONG Size, Headers, DirRva, DirSize, Pos, Index, Lookup, Target, Name, Value, Old, Ignored, i, Entries = 0;
    PVOID Protect;
    SIZE_T Length;
    NTSTATUS Status = STATUS_INVALID_IMAGE_FORMAT;
    C_ASSERT(WOW_GATE_SIZE + WOW_IMPORT_COUNT * WOW_IMPORT_SMALL_SIZE + WOW_IMPORT_EXTRA_BYTES + WOW_IMPORT_LONG_EXTRA <= WOW_GATE_CODE_SIZE);
    _SEH2_TRY
    {
        Pe = (PIMAGE_NT_HEADERS32)RtlImageNtHeader(Base);
        Size = Pe->OptionalHeader.SizeOfImage;
        Directory = &Pe->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (Pe->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_IMPORT ||
            (!Directory->Size && !Directory->VirtualAddress))
            _SEH2_YIELD(return STATUS_SUCCESS);
        if (!WowImportRange(Size, Directory->VirtualAddress, Directory->Size) ||
            Directory->Size < sizeof(Desc)) _SEH2_YIELD(return STATUS_INVALID_IMAGE_FORMAT);
        DirRva = Directory->VirtualAddress; DirSize = Directory->Size;
        Headers = Pe->OptionalHeader.SizeOfHeaders;
        for (i = 0; i < WOW_IMPORT_COUNT; ++i)
            WowImportStubAt(Gate + WowImportOffset(i),
                            FIELD_OFFSET(TEB32, WOW32Reserved), WowImports[i].Operation, TRUE, Gate);
        for (Pos = 0; Pos <= DirSize - sizeof(Desc); Pos += sizeof(Desc))
        {
            RtlCopyMemory(&Desc, Base + DirRva + Pos, sizeof(Desc));
            if (!Desc.Name && !Desc.FirstThunk && !Desc.OriginalFirstThunk && !Desc.TimeDateStamp && !Desc.ForwarderChain)
            { Status = STATUS_SUCCESS; break; }
            if (!Desc.Name || !Desc.FirstThunk || Desc.TimeDateStamp || Desc.ForwarderChain)
                _SEH2_YIELD(return STATUS_NOT_SUPPORTED);
            for (Index = 0; Index < WOW_IMPORT_COUNT; ++Index)
                if (WowImportName(Base, Size, Desc.Name, WowImports[Index].Module, TRUE)) break;
            if (Index == WOW_IMPORT_COUNT) _SEH2_YIELD(return STATUS_NOT_SUPPORTED);
            Lookup = Desc.OriginalFirstThunk ? Desc.OriginalFirstThunk : Desc.FirstThunk;
            Target = Desc.FirstThunk;
            for (;; Lookup += sizeof(ULONG), Target += sizeof(ULONG))
            {
                if (!WowImportRange(Size, Lookup, sizeof(ULONG)) ||
                    !WowImportRange(Size, Target, sizeof(ULONG)) || Target < Headers || (Target & 3))
                    _SEH2_YIELD(return STATUS_INVALID_IMAGE_FORMAT);
                RtlCopyMemory(&Name, Base + Lookup, sizeof(Name));
                if (!Name) break;
                if (++Entries > 4096 || (Name & IMAGE_ORDINAL_FLAG32) ||
                    !WowImportRange(Size, Name, sizeof(USHORT) + 1))
                    _SEH2_YIELD(return STATUS_NOT_SUPPORTED);
                for (Index = 0; Index < WOW_IMPORT_COUNT; ++Index)
                    if (WowImportName(Base, Size, Desc.Name, WowImports[Index].Module, TRUE) &&
                        WowImportName(Base, Size, Name + sizeof(USHORT), WowImports[Index].Name, FALSE)) break;
                if (Index == WOW_IMPORT_COUNT) _SEH2_YIELD(return STATUS_NOT_SUPPORTED);
                Value = PtrToUlong(Gate) + WowImportOffset(Index);
                Protect = Base + Target; Length = sizeof(ULONG);
                Status = NtProtectVirtualMemory(NtCurrentProcess(), &Protect, &Length, PAGE_READWRITE, &Old);
                if (!NT_SUCCESS(Status)) _SEH2_YIELD(return Status);
                RtlCopyMemory(Base + Target, &Value, sizeof(Value));
                Status = NtProtectVirtualMemory(NtCurrentProcess(), &Protect, &Length, Old, &Ignored);
                if (!NT_SUCCESS(Status)) _SEH2_YIELD(return Status);
                Status = STATUS_INVALID_IMAGE_FORMAT;
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
    _SEH2_END;
    return Status;
}

NTSTATUS NTAPI
Rc95Wow64RunPe32Ex(HANDLE File, ULONG Parameter, const UNICODE_STRING *CommandLine, RC95_WOW64_RUN_RESULT *Result)
{
    HANDLE Image;
    PVOID Base = NULL;
    SIZE_T Size = 0;
    ULONG Entry = 0;
    PIMAGE_NT_HEADERS32 Pe = NULL;
    NTSTATUS Status;

    UNICODE_STRING CapturedCommand;
    if (!File || !Result) return STATUS_INVALID_PARAMETER;
    if (CommandLine)
    {
        _SEH2_TRY { CapturedCommand = *CommandLine; }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { _SEH2_YIELD(return _SEH2_GetExceptionCode()); }
        _SEH2_END;
        if ((CapturedCommand.Length | CapturedCommand.MaximumLength) & 1 ||
            CapturedCommand.Length > CapturedCommand.MaximumLength ||
            (CapturedCommand.Length && !CapturedCommand.Buffer))
            return STATUS_INVALID_PARAMETER;
        CommandLine = &CapturedCommand;
    }
    Status = NtCreateSection(&Image, SECTION_MAP_READ | SECTION_MAP_EXECUTE | SECTION_QUERY,
                             NULL, NULL, PAGE_EXECUTE_READ, SEC_IMAGE, File);
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtMapViewOfSection(Image, NtCurrentProcess(), &Base, 33, 0, NULL,
                                &Size, ViewUnmap, 0, PAGE_EXECUTE_READ);
    if (!NT_SUCCESS(Status))
    {
        NtClose(Image);
        return Status;
    }
    /* The legacy SEC_IMAGE mapper may choose a high fallback despite
     * ZeroBits. Retry using a low reservation as an address hint. The
     * reserve/release/map race is detected by the fixed-base map call. */
    if ((ULONG_PTR)Base > RC95_WOW64_USER_LIMIT ||
        !Rc95Wow64GuestRange(PtrToUlong(Base), Size))
    {
        PVOID Candidate = NULL;
        SIZE_T ReserveSize = Size, ReleaseSize = 0;
        Status = NtUnmapViewOfSection(NtCurrentProcess(), Base);
        if (!NT_SUCCESS(Status))
        {
            NtClose(Image);
            return Status;
        }
        Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Candidate, 33,
                                         &ReserveSize, MEM_RESERVE, PAGE_NOACCESS);
        if (NT_SUCCESS(Status))
        {
            PVOID Hint = Candidate;
            Status = NtFreeVirtualMemory(NtCurrentProcess(), &Candidate, &ReleaseSize, MEM_RELEASE);
            if (!NT_SUCCESS(Status))
            {
                NtClose(Image);
                return Status;
            }
            Candidate = Hint;
            if ((ULONG_PTR)Candidate > RC95_WOW64_USER_LIMIT ||
                !Rc95Wow64GuestRange(PtrToUlong(Candidate), ReserveSize))
                Status = STATUS_CONFLICTING_ADDRESSES;
            else
            {
                Base = Candidate;
                Size = 0;
                Status = NtMapViewOfSection(Image, NtCurrentProcess(), &Base, 33,
                                            0, NULL, &Size, ViewUnmap, 0, PAGE_EXECUTE_READ);
            }
        }
        if (!NT_SUCCESS(Status))
        {
            NtClose(Image);
            return Status;
        }
    }
    NtClose(Image);
    if ((ULONG_PTR)Base > RC95_WOW64_USER_LIMIT ||
        !Rc95Wow64GuestRange(PtrToUlong(Base), Size))
    {
        Status = STATUS_CONFLICTING_ADDRESSES;
        goto Unmap;
    }
    _SEH2_TRY
    {
        Status = WowValidatePe32(Base, Size, &Entry, &Pe);
        if (NT_SUCCESS(Status)) Status = WowRelocatePe32(Base, Pe);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (NT_SUCCESS(Status))
    {
        /* Capture the file object's NT path rather than reporting the native
         * host executable as the PE32 image. No guest pointer aliases it. */
        POBJECT_NAME_INFORMATION Name = RtlAllocateHeap(RtlGetProcessHeap(), 0, 0x10000);
        PUNICODE_STRING ImageName = NULL;
        if (Name && NT_SUCCESS(NtQueryObject(File, ObjectNameInformation, Name, 0x10000, NULL)))
            ImageName = &Name->Name;
        Status = Rc95Wow64RunGuestImage(Entry, Parameter, PtrToUlong(Base), ImageName, CommandLine, Result);
        if (Name) RtlFreeHeap(RtlGetProcessHeap(), 0, Name);
    }

Unmap:
    /* A force-terminated descendant may still retain image-backed I/O
     * buffers. Keep the view until process exit rather than recycling
     * its address. Normal runs still unmap immediately. */
    if ((ULONG_PTR)Base > MAXULONG || !WowImageRetained(PtrToUlong(Base)))
        NtUnmapViewOfSection(NtCurrentProcess(), Base);
    return Status;
}

NTSTATUS NTAPI
Rc95Wow64RunPe32(HANDLE File, ULONG Parameter, RC95_WOW64_RUN_RESULT *Result)
{
    return Rc95Wow64RunPe32Ex(File, Parameter, NULL, Result);
}
