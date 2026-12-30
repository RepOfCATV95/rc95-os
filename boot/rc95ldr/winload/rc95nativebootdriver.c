#include "include/rc95ldrrc95nativeprovider.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define RC95_NATIVE_DRIVER_PATH_CHARS 320u

static int
DriverAsciiEqualInsensitive(const char *A, const char *B, size_t Length)
{
    size_t I;
    for (I = 0; I < Length; ++I) {
        unsigned char X = (unsigned char)A[I];
        unsigned char Y = (unsigned char)B[I];
        if (X >= 'A' && X <= 'Z') X = (unsigned char)(X + ('a' - 'A'));
        if (Y >= 'A' && Y <= 'Z') Y = (unsigned char)(Y + ('a' - 'A'));
        if (X != Y) return 0;
    }
    return 1;
}

static int
DriverAppend(char *Destination, size_t Capacity, size_t *Length,
             const char *Source, size_t SourceLength)
{
    if (!Destination || !Length || (!Source && SourceLength) ||
        *Length >= Capacity || SourceLength >= Capacity - *Length)
        return 0;
    memcpy(Destination + *Length, Source, SourceLength);
    *Length += SourceLength;
    Destination[*Length] = '\0';
    return 1;
}

static int
DriverBuildPaths(const RC95LDR_WINDOWS_INSTALLATION *Installation,
                 const RC95LDR_HIVE_BOOT_DRIVER *Driver,
                 char *ProviderPath, size_t ProviderCapacity,
                 uint16_t *PePath, size_t PeCapacity,
                 char *StablePath, size_t StableCapacity)
{
    char Root[RC95LDR_MAX_SYSTEM_ROOT_CHARS + 1u];
    char Image[RC95LDR_HIVE_MAX_NAME_CHARS + 1u];
    size_t RootLength = 0, ImageLength = 0, I, OutLength = 0;
    size_t SuffixOffset = 0;
    static const char SystemRootPrefix[] = "\\SystemRoot\\";
    static const char PercentRootPrefix[] = "%SystemRoot%\\";
    static const char StablePrefix[] = "\\SystemRoot";

    if (!Installation || !Driver || !ProviderPath || !PePath ||
        !StablePath || !ProviderCapacity || !PeCapacity || !StableCapacity ||
        !Installation->SystemRootUtf16[0])
        return 0;

    while (RootLength < RC95LDR_MAX_SYSTEM_ROOT_CHARS &&
           Installation->SystemRootUtf16[RootLength]) {
        uint16_t Ch = Installation->SystemRootUtf16[RootLength];
        if (Ch > 0x7fu || Ch < 0x20u || Ch == ':' || Ch == '/' ||
            Ch == '%' || Ch == '*' || Ch == '?')
            return 0;
        Root[RootLength] = (char)Ch;
        ++RootLength;
    }
    if (!RootLength || RootLength >= RC95LDR_MAX_SYSTEM_ROOT_CHARS ||
        Root[0] != '\\')
        return 0;
    Root[RootLength] = '\0';
    while (RootLength > 1u && Root[RootLength - 1u] == '\\')
        Root[--RootLength] = '\0';

    while (ImageLength < RC95LDR_HIVE_MAX_NAME_CHARS &&
           Driver->ImagePath[ImageLength]) {
        unsigned char Ch = (unsigned char)Driver->ImagePath[ImageLength];
        if (Ch < 0x20u || Ch >= 0x7fu || Ch == ':' || Ch == '/' || Ch == '*' || Ch == '?' ||
            Ch == '"' || Ch == '<' || Ch == '>' || Ch == '|')
            return 0;
        Image[ImageLength] = (char)Ch;
        ++ImageLength;
    }
    if (!ImageLength || ImageLength >= RC95LDR_HIVE_MAX_NAME_CHARS)
        return 0;
    Image[ImageLength] = '\0';

    if (ImageLength >= sizeof(SystemRootPrefix) - 1u &&
        DriverAsciiEqualInsensitive(Image, SystemRootPrefix,
                                    sizeof(SystemRootPrefix) - 1u)) {
        SuffixOffset = sizeof(SystemRootPrefix) - 1u;
    } else if (ImageLength >= sizeof(PercentRootPrefix) - 1u &&
        DriverAsciiEqualInsensitive(Image, PercentRootPrefix,
                                    sizeof(PercentRootPrefix) - 1u)) {
        SuffixOffset = sizeof(PercentRootPrefix) - 1u;
    } else if (Image[0] == '\\') {
        if (ImageLength <= RootLength ||
            !DriverAsciiEqualInsensitive(Image, Root, RootLength) ||
            Image[RootLength] != '\\')
            return 0;
        SuffixOffset = RootLength + 1u;
    }

    if (strchr(Image+SuffixOffset,'%'))return 0;
    ProviderPath[0] = '\0';
    if (!DriverAppend(ProviderPath, ProviderCapacity, &OutLength,
                      Root, RootLength))
        return 0;
    if (SuffixOffset) {
        if (SuffixOffset >= ImageLength)
            return 0;
        if (Image[SuffixOffset] == '\\') ++SuffixOffset;
        if (!DriverAppend(ProviderPath, ProviderCapacity, &OutLength,
                          "\\", 1u) ||
            !DriverAppend(ProviderPath, ProviderCapacity, &OutLength,
                          Image + SuffixOffset, ImageLength - SuffixOffset))
            return 0;
    } else {
        if (Image[0] == '\\') return 0;
        if (!DriverAppend(ProviderPath, ProviderCapacity, &OutLength,
                          "\\", 1u) ||
            !DriverAppend(ProviderPath, ProviderCapacity, &OutLength,
                          Image, ImageLength))
            return 0;
    }

    /* Reject traversal and empty path components before opening the file. */
    for (I = 0; I < OutLength; ) {
        size_t Start;
        while (I < OutLength && ProviderPath[I] == '\\') ++I;
        Start = I;
        while (I < OutLength && ProviderPath[I] != '\\') ++I;
        if (I - Start == 2u && ProviderPath[Start] == '.' &&
            ProviderPath[Start + 1u] == '.')
            return 0;
        if (I - Start == 1u && ProviderPath[Start] == '.')
            return 0;
    }

    if (OutLength + 1u > PeCapacity) return 0;
    for (I = 0; I <= OutLength; ++I)
        PePath[I] = (uint16_t)(unsigned char)ProviderPath[I];

    OutLength = 0;
    StablePath[0] = '\0';
    if (!DriverAppend(StablePath, StableCapacity, &OutLength,
                      StablePrefix, sizeof(StablePrefix) - 1u))
        return 0;
    if (ProviderPath[RootLength] &&
        !DriverAppend(StablePath, StableCapacity, &OutLength,
                      ProviderPath + RootLength,
                      strlen(ProviderPath + RootLength)))
        return 0;
    return 1;
}

static RC95LDR_STATUS
DriverOpenFile(void *Opaque, const uint16_t *Path, RC95LDR_WINLOAD_FILE *File)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result =
        (RC95LDR_RC95_NATIVE_PROVIDER_RESULT *)Opaque;
    char Narrow[RC95_NATIVE_DRIVER_PATH_CHARS];
    size_t I = 0;
    void *Handle = NULL;
    RC95LDR_FILE_INFORMATION Information;
    RC95LDR_STATUS Status;

    if (!Result || !Result->BootFileProvider || !Path || !File ||
        !Result->BootFileProvider->Open ||
        !Result->BootFileProvider->GetFileInformation)
        return Rc95LdrInvalidParameter;
    while (I + 1u < sizeof(Narrow) && Path[I]) {
        if (Path[I] > 0x7fu || Path[I] < 0x20u)
            return Rc95LdrUnsupported;
        Narrow[I] = (char)Path[I];
        ++I;
    }
    if (!I || I + 1u >= sizeof(Narrow) || Path[I])
        return Rc95LdrOutOfBounds;
    Narrow[I] = '\0';
    Status = Result->BootFileProvider->Open(
        Result->BootFileProvider->VolumeContext, Narrow, &Handle);
    if (Status != Rc95LdrSuccess) return Status;
    if (!Handle) return Rc95LdrInvalidImage;
    memset(&Information, 0, sizeof(Information));
    Status = Result->BootFileProvider->GetFileInformation(
        Result->BootFileProvider->VolumeContext, Handle, &Information);
    if (Status != Rc95LdrSuccess || !Information.Size) {
        Result->BootFileProvider->Close(
            Result->BootFileProvider->VolumeContext, Handle);
        return Status == Rc95LdrSuccess ? Rc95LdrInvalidImage : Status;
    }
    File->FileContext = Handle;
    File->FileSize = Information.Size;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
DriverReadFileAt(void *Opaque, const RC95LDR_WINLOAD_FILE *File,
                 uint64_t Offset, void *Buffer, size_t Length)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result =
        (RC95LDR_RC95_NATIVE_PROVIDER_RESULT *)Opaque;
    size_t Remaining = Length;
    RC95LDR_STATUS Status;
    if (!Result || !Result->BootFileProvider || !File ||
        !File->FileContext || (!Buffer && Length) ||
        !Result->BootFileProvider->Seek || !Result->BootFileProvider->Read ||
        Offset > File->FileSize || (uint64_t)Length > File->FileSize - Offset)
        return Rc95LdrInvalidParameter;
    Status = Result->BootFileProvider->Seek(
        Result->BootFileProvider->VolumeContext, File->FileContext, Offset);
    if (Status != Rc95LdrSuccess) return Status;
    while (Remaining) {
        size_t BytesRead = 0;
        size_t Chunk = Remaining;
        if (Result->BootGraphicsProgress && Chunk > 256u * 1024u)
            Chunk = 256u * 1024u;
        Status = Result->BootFileProvider->Read(
            Result->BootFileProvider->VolumeContext, File->FileContext,
            (uint8_t *)Buffer + (Length - Remaining), Chunk, &BytesRead);
        if (Status != Rc95LdrSuccess) return Status;
        if (!BytesRead || BytesRead > Chunk)
            return Rc95LdrCorruptData;
        Remaining -= BytesRead;
        if (Result->BootGraphicsProgress)
            Result->BootGraphicsProgress(Result->BootGraphicsProgressContext);
    }
    return Rc95LdrSuccess;
}

static void
DriverCloseFile(void *Opaque, RC95LDR_WINLOAD_FILE *File)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result =
        (RC95LDR_RC95_NATIVE_PROVIDER_RESULT *)Opaque;
    if (Result && Result->BootFileProvider && File && File->FileContext &&
        Result->BootFileProvider->Close)
        Result->BootFileProvider->Close(
            Result->BootFileProvider->VolumeContext, File->FileContext);
    if (File) memset(File, 0, sizeof(*File));
}

static RC95LDR_STATUS
DriverAllocatePages(void *Opaque, uint64_t Bytes, uint64_t Alignment,
                    uint64_t *PhysicalAddress)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result = Opaque;
    const RC95LDR_WINLOAD_PLATFORM *Platform =
        Result ? Result->WinloadPlatform : NULL;
    if (!Platform || !Platform->AllocatePages) return Rc95LdrUnsupported;
    return Platform->AllocatePages(Platform->Context, Bytes, Alignment,
                                    PhysicalAddress);
}

static void
DriverFreePages(void *Opaque, uint64_t PhysicalAddress, uint64_t Bytes)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result = Opaque;
    const RC95LDR_WINLOAD_PLATFORM *Platform =
        Result ? Result->WinloadPlatform : NULL;
    if (Platform && Platform->FreePages)
        Platform->FreePages(Platform->Context, PhysicalAddress, Bytes);
}

static RC95LDR_STATUS
DriverValidateAllocation(void *Opaque, uint64_t VirtualBase,
                         uint64_t PhysicalBase, uint64_t ImageSize,
                         uint64_t AllocationSize)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result = Opaque;
    const RC95LDR_WINLOAD_PLATFORM *Platform =
        Result ? Result->WinloadPlatform : NULL;
    if (!Platform || !Platform->ValidateAllocationExtent)
        return Rc95LdrUnsupported;
    return Platform->ValidateAllocationExtent(Platform->Context, VirtualBase,
        PhysicalBase, ImageSize, AllocationSize);
}

/* Import names are DLL basenames, never file-provider paths. */
static int
DriverModuleMatches(const RC95LDR_LOADED_MODULE *Module, const char *Name)
{
    const char *Base, *P;
    size_t Length;
    if (!Module->Path || !Name || !Name[0]) return 0;
    for (P = Name; *P; ++P)
        if (*P == '\\' || *P == '/' || *P == ':') return 0;
    Length = (size_t)(P - Name);
    Base = Module->Path;
    for (P = Base; *P; ++P)
        if (*P == '\\' || *P == '/') Base = P + 1;
    if (strlen(Base) == Length &&
        DriverAsciiEqualInsensitive(Base, Name, Length)) return 1;
    /* Forwarders may name an admitted image without its extension. */
    if (!strchr(Name, '.')) {
        const char *Extension = strrchr(Base, '.');
        if (Extension && (size_t)(Extension - Base) == Length &&
            DriverAsciiEqualInsensitive(Base, Name, Length)) return 1;
    }
    if ((Module->Flags & RC95LDR_MODULE_KERNEL) &&
        Length == sizeof("ntoskrnl.exe") - 1u &&
        DriverAsciiEqualInsensitive(Name, "ntoskrnl.exe", Length)) return 1;
    if ((Module->Flags & RC95LDR_MODULE_HAL) &&
        Length == sizeof("hal.dll") - 1u &&
        DriverAsciiEqualInsensitive(Name, "hal.dll", Length)) return 1;
    return 0;
}

/* Native kernel/HAL aliases also cover IA-32 UP/MP/PAE variants. */
static int DriverModuleMatchesNative(const RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result,
    const RC95LDR_LOADED_MODULE *Module, const char *Name)
{
    static const char *const KernelNames[]={
        "ntoskrnl", "ntoskrnl.exe", "ntkrnlmp", "ntkrnlmp.exe",
        "ntkrnlpa", "ntkrnlpa.exe", "ntkrpamp", "ntkrpamp.exe"
    };
    size_t I, Length;
    if (DriverModuleMatches(Module,Name)) return 1;
    if (!Module->Path || !Name) return 0;
    Length=strlen(Name);
    if ((Module->Flags & RC95LDR_MODULE_HAL) && Length==3 &&
        DriverAsciiEqualInsensitive(Name,"hal",3)) return 1;
    if (Module->Flags & RC95LDR_MODULE_KERNEL)
        for (I=0;I<RC95LDR_ARRAY_COUNT(KernelNames);++I)
            if ((Result->BaseInput.Architecture==Rc95LdrNtArchI386 ||
                 I<4) && Length==strlen(KernelNames[I]) &&
                DriverAsciiEqualInsensitive(Name,KernelNames[I],Length)) return 1;
    return 0;
}

static RC95LDR_STATUS DriverResolveImportDepth(void *Opaque,
    const char *ModuleName, const char *SymbolName, uint16_t Ordinal,
    int ByOrdinal, uint64_t *ResolvedAddress, unsigned Depth);

static RC95LDR_STATUS
DriverResolveModuleExport(RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result,
    const RC95LDR_LOADED_MODULE *Module, const char *Name,
    uint16_t Ordinal, int ByOrdinal, uint64_t *Address, unsigned Depth)
{
    RC95LDR_STATUS Status;
    const char *Forwarder = NULL;
    uint32_t I;
    uint64_t Rva;
    if (!Module->PhysicalBase ||
        !Module->ImageSize || Module->ImageSize > SIZE_MAX ||
        Module->PhysicalBase > UINTPTR_MAX ||
        Module->ImageSize - 1u > UINTPTR_MAX - Module->PhysicalBase ||
        !Module->PeSections || !Module->PeSectionCount ||
        Module->PeSectionCount > RC95LDR_PE_MAX_SECTIONS)
        return Rc95LdrInvalidImage;
    Status = DriverValidateAllocation(Result, Module->ImageBase,
        Module->PhysicalBase, Module->ImageSize, Module->PhysicalSize);
    if (Status != Rc95LdrSuccess) return Status;
    if (Rc95LdrWinloadRequiresBootContract(Result->WinloadPlatform)) {
        Status = Rc95LdrPeCheckMappedNativeImage(
            (const void *)(uintptr_t)Module->PhysicalBase, (size_t)Module->ImageSize,
            Result->BaseInput.Architecture == Rc95LdrNtArchI386 ?
                RC95LDR_PE_MACHINE_I386 : RC95LDR_PE_MACHINE_AMD64,
#ifdef REACTOS_TARGET_NTDDI
            REACTOS_TARGET_NTDDI
#else
            0
#endif
            );
        if (Status != Rc95LdrSuccess) return Status;
    }
    Status = Rc95LdrPeFindMappedExportEx((const void *)(uintptr_t)Module->PhysicalBase,
        (size_t)Module->ImageSize, Module->ImageBase, Name, Ordinal,
        ByOrdinal, Address, &Forwarder);
    if (Status != Rc95LdrSuccess) return Status;
    if (Forwarder) {
        char TargetModule[128];
        const char *Dot = strrchr(Forwarder, '.');
        const char *Symbol;
        size_t Length;
        uint32_t TargetOrdinal = 0;
        if (!Dot || Dot == Forwarder || !Dot[1] ||
            (Length=(size_t)(Dot-Forwarder)) >= sizeof(TargetModule))
            return Rc95LdrInvalidImage;
        memcpy(TargetModule, Forwarder, Length);
        TargetModule[Length]=0;
        Symbol=Dot+1;
        if (*Symbol=='#') {
            const char *P=Symbol+1;
            if (!*P) return Rc95LdrInvalidImage;
            for (;*P;++P) {
                if (*P<'0'||*P>'9'||TargetOrdinal>(65535u-(unsigned)(*P-'0'))/10u)
                    return Rc95LdrInvalidImage;
                TargetOrdinal=TargetOrdinal*10u+(unsigned)(*P-'0');
            }
        }
        return DriverResolveImportDepth(Result, TargetModule,
            *Symbol=='#'?NULL:Symbol,(uint16_t)TargetOrdinal,*Symbol=='#',Address,Depth+1u);
    }
    Rva = *Address - Module->ImageBase;
    for (I = 0; I < Module->PeSectionCount; ++I) {
        const RC95LDR_PE_SECTION_INFO *Section = &Module->PeSections[I];
        if (Rva >= Section->VirtualAddress &&
            Rva - Section->VirtualAddress < Section->MappedSize &&
            (Section->Characteristics & (RC95LDR_PE_SCN_MEM_READ |
                RC95LDR_PE_SCN_MEM_EXECUTE | RC95LDR_PE_SCN_MEM_WRITE)))
            return Rc95LdrSuccess;
    }
    *Address = 0;
    return Rc95LdrInvalidImage;
}

static RC95LDR_STATUS
DriverResolveImportDepth(void *Opaque, const char *ModuleName,
                    const char *SymbolName, uint16_t Ordinal,
                    int ByOrdinal, uint64_t *ResolvedAddress, unsigned Depth)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result = Opaque;
    const RC95LDR_WINLOAD_PLATFORM *Platform =
        Result ? Result->WinloadPlatform : NULL;
    const RC95LDR_LOADED_MODULE *Match = NULL;
    uint32_t I;
    if (!Platform || !ResolvedAddress) return Rc95LdrInvalidParameter;
    *ResolvedAddress = 0;
    if (Depth >= 8u) return Rc95LdrCorruptData;
    if (Rc95LdrWinloadRequiresBootContract(Platform) && !ByOrdinal &&
        SymbolName && (!strcmp(SymbolName, "Rc95LdrKernelBootContract") ||
                       !strcmp(SymbolName, "Rc95LdrHalBootContract")))
        return Rc95LdrUnsupported;
    if (Result->BaseInput.Architecture != Rc95LdrNtArchAmd64 &&
        Result->BaseInput.Architecture != Rc95LdrNtArchI386) {
        if (Platform->StructureSize>=offsetof(RC95LDR_WINLOAD_PLATFORM,ResolveKernelImport)+
            sizeof(Platform->ResolveKernelImport) && Platform->ResolveKernelImport)
            return Platform->ResolveKernelImport(Platform->Context, ModuleName,
                SymbolName, Ordinal, ByOrdinal, ResolvedAddress);
        return Rc95LdrUnsupported;
    }
    /* Native admitted images take precedence over an optional platform resolver. */
    if (Result->BaseInput.ModuleCount > RC95LDR_MODULE_MAX ||
        (Result->BaseInput.ModuleCount && !Result->BaseInput.Modules) ||
        Result->BootDriverCount > RC95LDR_MODULE_MAX)
        return Rc95LdrUnsupported;
    for (I = 0; I < Result->BaseInput.ModuleCount; ++I) {
        const RC95LDR_LOADED_MODULE *Module = &Result->BaseInput.Modules[I];
        if (DriverModuleMatchesNative(Result, Module, ModuleName)) {
            if (Match) return Rc95LdrInvalidImage;
            Match = Module;
        }
    }
    for (I = 0; I < Result->BootDriverCount; ++I) {
        const RC95LDR_LOADED_MODULE *Module = &Result->BootDriverModules[I];
        if (DriverModuleMatchesNative(Result, Module, ModuleName)) {
            if (Match && Match->ImageBase != Module->ImageBase)
                return Rc95LdrInvalidImage;
            Match = Module;
        }
    }
    if (!Match) {
        /* The native Vista boot graph must own every dependency target. */
        if (Rc95LdrWinloadRequiresBootContract(Platform)) return Rc95LdrNotFound;
        if (Platform->StructureSize>=offsetof(RC95LDR_WINLOAD_PLATFORM,ResolveKernelImport)+
                sizeof(Platform->ResolveKernelImport) && Platform->ResolveKernelImport)
            return Platform->ResolveKernelImport(Platform->Context,ModuleName,
                SymbolName,Ordinal,ByOrdinal,ResolvedAddress);
        return Rc95LdrNotFound;
    }
    return DriverResolveModuleExport(Result, Match, SymbolName, Ordinal,
        ByOrdinal, ResolvedAddress, Depth);
}

static RC95LDR_STATUS DriverResolveImport(void *Opaque, const char *ModuleName,
    const char *SymbolName, uint16_t Ordinal, int ByOrdinal, uint64_t *ResolvedAddress)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result=Opaque;
    RC95LDR_STATUS Status=DriverResolveImportDepth(Opaque,ModuleName,SymbolName,Ordinal,
        ByOrdinal,ResolvedAddress,0);
    if (Status!=Rc95LdrSuccess && Result) {
        size_t Length=0, N=strlen(ModuleName);
        char *Out=Result->ImportFailure;
        char Number[6];
        Out[0]=0;
        if (N>60) N=60;
        DriverAppend(Out,sizeof(Result->ImportFailure),&Length,ModuleName,N);
        DriverAppend(Out,sizeof(Result->ImportFailure),&Length,"!",1);
        if (ByOrdinal) {
            static const char Hex[]="0123456789abcdef";
            unsigned I;
            Number[0]='#';
            for (I=0;I<4;++I) Number[I+1]=Hex[(Ordinal>>(12-I*4))&15u];
            Number[5]=0;
            SymbolName=Number;
        }
        if (SymbolName) {
            N=strlen(SymbolName);
            if (N>=sizeof(Result->ImportFailure)-Length)
                N=sizeof(Result->ImportFailure)-Length-1;
            DriverAppend(Out,sizeof(Result->ImportFailure),&Length,SymbolName,N);
        }
    }
    return Status;
}

RC95LDR_STATUS
Rc95LdrRc95NativeBindKernelImports(
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result,
    uint64_t ImageBase, uint64_t ImageSize)
{
    const RC95LDR_LOADED_MODULE *Kernel = NULL;
    RC95LDR_STATUS Status;
    uint32_t I;
    if (!Result || !Result->WinloadPlatform || !ImageBase || !ImageSize ||
        ImageBase > UINTPTR_MAX || ImageSize > SIZE_MAX ||
        ImageSize - 1u > UINTPTR_MAX - ImageBase ||
        (Result->BaseInput.Architecture != Rc95LdrNtArchAmd64 &&
         Result->BaseInput.Architecture != Rc95LdrNtArchI386) ||
        !Result->BaseInput.Modules ||
        Result->BaseInput.ModuleCount > RC95LDR_MODULE_MAX)
        return Rc95LdrInvalidParameter;
    for (I = 0; I < Result->BaseInput.ModuleCount; ++I) {
        const RC95LDR_LOADED_MODULE *M = &Result->BaseInput.Modules[I];
        if (M->Flags & RC95LDR_MODULE_KERNEL) {
            if (Kernel) return Rc95LdrInvalidImage;
            Kernel = M;
        }
    }
    if (!Kernel || Kernel->ImageBase != ImageBase ||
        !Kernel->PhysicalBase || Kernel->ImageSize != ImageSize)
        return Rc95LdrInvalidImage;
    Status = DriverValidateAllocation(Result, Kernel->ImageBase,
        Kernel->PhysicalBase, Kernel->ImageSize, Kernel->PhysicalSize);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95LdrPePreflightMappedImports((void *)(uintptr_t)Kernel->PhysicalBase,
        (size_t)ImageSize, DriverResolveImport, Result);
    if (Status != Rc95LdrSuccess) return Status;
    return Rc95LdrPeResolveMappedImports((void *)(uintptr_t)Kernel->PhysicalBase,
        (size_t)ImageSize, DriverResolveImport, Result);
}

static RC95LDR_STATUS
DriverSetAllocationTransaction(void *Opaque, uint64_t Id)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result = Opaque;
    const RC95LDR_WINLOAD_PLATFORM *Platform = Result ? Result->WinloadPlatform : NULL;
    if (!Platform || Platform->StructureSize < sizeof(*Platform) ||
        Platform->Version != RC95LDR_WINLOAD_ABI_VERSION ||
        !Platform->SetAllocationTransaction)
        return Rc95LdrUnsupported;
    return Platform->SetAllocationTransaction(Platform->Context, Id);
}

static RC95LDR_STATUS
DriverAttestAllocationTransaction(void *Opaque, uint64_t Id,
    uint64_t Base, uint64_t Size)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result = Opaque;
    const RC95LDR_WINLOAD_PLATFORM *Platform = Result ? Result->WinloadPlatform : NULL;
    if (!Platform || Platform->StructureSize < sizeof(*Platform) ||
        Platform->Version != RC95LDR_WINLOAD_ABI_VERSION ||
        !Platform->AttestAllocationTransaction)
        return Rc95LdrUnsupported;
    return Platform->AttestAllocationTransaction(Platform->Context, Id, Base, Size);
}

static RC95LDR_STATUS
DriverQueryAllocationGeneration(void *Opaque, uint64_t Id, uint64_t Base,
    uint64_t Size, uint64_t *Generation)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result = Opaque;
    const RC95LDR_WINLOAD_PLATFORM *Platform = Result ? Result->WinloadPlatform : NULL;
    if (!Generation) return Rc95LdrInvalidParameter;
    *Generation = 0;
    if (!Platform || Platform->StructureSize < sizeof(*Platform) ||
        Platform->Version != RC95LDR_WINLOAD_ABI_VERSION ||
        !Platform->QueryAllocationGeneration)
        return Rc95LdrUnsupported;
    return Platform->QueryAllocationGeneration(Platform->Context, Id, Base, Size, Generation);
}

static RC95LDR_STATUS
DriverReleaseAllocationGeneration(void *Opaque, uint64_t Id, uint64_t Base,
    uint64_t Size, uint64_t Generation)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result = Opaque;
    const RC95LDR_WINLOAD_PLATFORM *Platform = Result ? Result->WinloadPlatform : NULL;
    if (!Platform || Platform->StructureSize < sizeof(*Platform) ||
        Platform->Version != RC95LDR_WINLOAD_ABI_VERSION ||
        !Platform->ReleaseAllocationGeneration)
        return Rc95LdrUnsupported;
    if (!Id || !Size || !Generation)
        return Rc95LdrInvalidParameter;
    return Platform->ReleaseAllocationGeneration(Platform->Context,
        Id, Base, Size, Generation);
}

static void
DriverBuildAdapterPlatform(RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result,
                           RC95LDR_WINLOAD_PLATFORM *Adapter)
{
    size_t Bytes = Result->WinloadPlatform->StructureSize;
    memset(Adapter, 0, sizeof(*Adapter));
    if (Bytes > sizeof(*Adapter)) Bytes = sizeof(*Adapter);
    memcpy(Adapter, Result->WinloadPlatform, Bytes);
    Adapter->Context = Result;
    Adapter->OpenFile = DriverOpenFile;
    Adapter->ReadFileAt = DriverReadFileAt;
    Adapter->CloseFile = DriverCloseFile;
    Adapter->AllocatePages = DriverAllocatePages;
    Adapter->FreePages = DriverFreePages;
    Adapter->ValidateAllocationExtent = DriverValidateAllocation;
    Adapter->SetAllocationTransaction = DriverSetAllocationTransaction;
    Adapter->AttestAllocationTransaction = DriverAttestAllocationTransaction;
    Adapter->QueryAllocationGeneration = DriverQueryAllocationGeneration;
    Adapter->ReleaseAllocationGeneration = DriverReleaseAllocationGeneration;
    if (Result->BaseInput.Architecture == Rc95LdrNtArchAmd64 ||
        Result->BaseInput.Architecture == Rc95LdrNtArchI386 ||
        (Result->WinloadPlatform->StructureSize >=
            offsetof(RC95LDR_WINLOAD_PLATFORM, ResolveKernelImport) +
            sizeof(Result->WinloadPlatform->ResolveKernelImport) &&
         Result->WinloadPlatform->ResolveKernelImport))
        Adapter->ResolveKernelImport = DriverResolveImport;
    else
        Adapter->ResolveKernelImport = NULL;
}

RC95LDR_STATUS
Rc95LdrRc95NativeLoadBootDriver(
    void *Opaque, const RC95LDR_HIVE_BOOT_DRIVER *Driver,
    RC95LDR_LOADED_MODULE *LoadedModule)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result = Opaque;
    RC95LDR_WINLOAD_PLATFORM Adapter;
    uint16_t Path[RC95_NATIVE_DRIVER_PATH_CHARS];
    char ProviderPath[RC95_NATIVE_DRIVER_PATH_CHARS];
    char *StablePath;
    uint16_t ExpectedMachine;
    RC95LDR_LOADED_MODULE *Module;
    RC95LDR_STATUS Status, EndStatus;
    size_t Slot;

    if (!Result || !Driver || !LoadedModule ||
        !Result->BootFileProvider || !Result->WinloadPlatform ||
        !Result->WinloadPlatform->AllocatePages ||
        !Result->WinloadPlatform->FreePages ||
        !Result->WinloadPlatform->ValidateAllocationExtent ||
        !Result->BootFileProvider->Open ||
        !Result->BootFileProvider->GetFileInformation ||
        !Result->BootFileProvider->Read ||
        !Result->BootFileProvider->Seek ||
        !Result->BootFileProvider->Close ||
        Result->BootDriverCount >= RC95LDR_MODULE_MAX)
        return Rc95LdrInvalidParameter;

    if (Result->BaseInput.Architecture == Rc95LdrNtArchI386) {
        ExpectedMachine = RC95LDR_PE_MACHINE_I386;
        if (Result->BaseInput.MachineType &&
            Result->BaseInput.MachineType != ExpectedMachine)
            return Rc95LdrInvalidImage;
    } else if (Result->BaseInput.Architecture == Rc95LdrNtArchAmd64) {
        ExpectedMachine = RC95LDR_PE_MACHINE_AMD64;
        if (Result->BaseInput.MachineType &&
            Result->BaseInput.MachineType != ExpectedMachine)
            return Rc95LdrInvalidImage;
    } else {
        return Rc95LdrUnsupported;
    }

    Slot = Result->BootDriverCount;
    StablePath = Result->BootDriverPaths[Slot];
    if (!DriverBuildPaths(Result->InputInstallation, Driver, ProviderPath,
            sizeof(ProviderPath), Path, sizeof(Path) / sizeof(Path[0]),
            StablePath, RC95_NATIVE_DRIVER_PATH_CHARS))
        return Rc95LdrInvalidImage;

    DriverBuildAdapterPlatform(Result, &Adapter);
    Module = &Result->BootDriverModules[Slot];
    memset(Module, 0, sizeof(*Module));
    if (!Result->DriverTransactionId ||
        Result->WinloadPlatform->Version != RC95LDR_WINLOAD_ABI_VERSION ||
        Result->WinloadPlatform->StructureSize < sizeof(RC95LDR_WINLOAD_PLATFORM) ||
        !Result->WinloadPlatform->SetAllocationTransaction ||
        !Result->WinloadPlatform->AttestAllocationTransaction ||
        !Result->WinloadPlatform->QueryAllocationGeneration ||
        !Result->WinloadPlatform->ReleaseAllocationGeneration)
        return Rc95LdrInvalidParameter;
    Status = Result->WinloadPlatform->SetAllocationTransaction(
        Result->WinloadPlatform->Context, Result->DriverTransactionId);
    if (Status != Rc95LdrSuccess) return Status;
    if (Result->NativeRequest.BindBootDriverImports)
        Status = Rc95LdrWinloadProbeBootDriverForMachine(&Adapter, Path,
            StablePath, ExpectedMachine, Module);
    else
        Status = Rc95LdrWinloadLoadPeModule(&Adapter, Path, ExpectedMachine,
            RC95LDR_MODULE_BOOT_DRIVER, StablePath,
            Adapter.ResolveKernelImport ? DriverResolveImport : NULL,
            Result, Module);
    EndStatus = Result->WinloadPlatform->SetAllocationTransaction(
        Result->WinloadPlatform->Context, 0);
    if (Status == Rc95LdrSuccess && EndStatus != Rc95LdrSuccess) {
        Rc95LdrWinloadReleasePeModule(&Adapter, Module);
        Status = EndStatus;
    }
    if (Status != Rc95LdrSuccess) {
        memset(StablePath, 0, RC95_NATIVE_DRIVER_PATH_CHARS);
        return Status;
    }
    Status = Result->WinloadPlatform->QueryAllocationGeneration(
        Result->WinloadPlatform->Context, Result->DriverTransactionId,
        Module->PhysicalBase, Module->PhysicalSize, &Result->BootDriverGenerations[Slot]);
    if (Status != Rc95LdrSuccess || !Result->BootDriverGenerations[Slot]) {
        Rc95LdrWinloadReleasePeModule(&Adapter, Module);
        return Status != Rc95LdrSuccess ? Status : Rc95LdrInvalidImage;
    }
    ++Result->BootDriverCount;
    *LoadedModule = *Module;
    return Rc95LdrSuccess;
}


/*
 * WINLOAD's request names a real path on the selected OS volume, whereas
 * the load-order entry uses the NT \\SystemRoot alias. Resolve either input
 * spelling against the selected installation and never open the alias as
 * an on-disk directory.
 */
static int
DriverBuildStableHalPath(const RC95LDR_WINDOWS_INSTALLATION *Installation,
    const uint16_t *Path, uint16_t *ProviderPath, char *StablePath,
    size_t Capacity)
{
    static const char Prefix[] = "\\SystemRoot";
    const uint16_t *Root;
    size_t RootLength = 0, PathLength = 0, Suffix, I, Length, Component = 0;
    int RootMatch = 1, AliasMatch = 1;
    if (!Installation || !Path || !ProviderPath || !StablePath ||
        Capacity <= sizeof(Prefix))
        return 0;
    Root = Installation->SystemRootUtf16;
    while (RootLength < RC95LDR_MAX_SYSTEM_ROOT_CHARS && Root[RootLength])
        ++RootLength;
    if (!RootLength || RootLength >= RC95LDR_MAX_SYSTEM_ROOT_CHARS ||
        Root[0] != '\\')
        return 0;
    while (RootLength > 1u && Root[RootLength-1u] == '\\') --RootLength;
    while (PathLength < Capacity && Path[PathLength]) ++PathLength;
    if (PathLength >= Capacity || !PathLength || Path[0] != '\\')
        return 0;
    for (I = 0; I < RootLength; ++I) {
        uint16_t X = Root[I], Y;
        if (I >= PathLength) { RootMatch = 0; break; }
        Y = Path[I];
        if (X >= 'A' && X <= 'Z') X += 'a'-'A';
        if (Y >= 'A' && Y <= 'Z') Y += 'a'-'A';
        if (X != Y) RootMatch = 0;
    }
    for (I = 0; I < sizeof(Prefix)-1u; ++I) {
        uint16_t X, Y;
        if (I >= PathLength) { AliasMatch = 0; break; }
        X = Path[I]; Y = (uint8_t)Prefix[I];
        if (X >= 'A' && X <= 'Z') X += 'a'-'A';
        if (Y >= 'A' && Y <= 'Z') Y += 'a'-'A';
        if (X != Y) AliasMatch = 0;
    }
    if (RootMatch && Path[RootLength] == '\\')
        Suffix = RootLength;
    else if (AliasMatch && PathLength > sizeof(Prefix)-1u &&
             Path[sizeof(Prefix)-1u] == '\\')
        Suffix = sizeof(Prefix)-1u;
    else return 0;
    Length = RootLength + PathLength - Suffix;
    if (Length >= Capacity ||
        sizeof(Prefix)-1u + PathLength-Suffix >= Capacity)
        return 0;
    for (I=0; I<RootLength; ++I) ProviderPath[I]=Root[I];
    for (I=Suffix; I<PathLength; ++I)
        ProviderPath[RootLength+I-Suffix]=Path[I];
    ProviderPath[Length]=0;
    /* Reject traversal and unsupported characters in the real path,
       including the selected root. */
    for (I=0; I<Length; ++I) {
        uint16_t Ch=ProviderPath[I];
        if (Ch<0x20u || Ch>0x7eu || Ch==':' || Ch=='/' ||
            Ch=='*' || Ch=='?' || Ch=='"' || Ch=='<' || Ch=='>' || Ch=='|')
            return 0;
        if (Ch=='\\') {
            if (I != 0u && Component == 0u) return 0;
            if ((Component == 1u && ProviderPath[I-1u]=='.') ||
                (Component == 2u && ProviderPath[I-1u]=='.' &&
                 ProviderPath[I-2u]=='.'))
                return 0;
            Component=0;
        } else ++Component;
    }
    if (Component == 0u ||
        (Component == 1u && ProviderPath[Length-1u]=='.') ||
        (Component == 2u && ProviderPath[Length-1u]=='.' &&
         ProviderPath[Length-2u]=='.'))
        return 0;
    memcpy(StablePath,Prefix,sizeof(Prefix)-1u);
    for (I=Suffix; I<PathLength; ++I)
        StablePath[sizeof(Prefix)-1u+I-Suffix]=(char)Path[I];
    StablePath[sizeof(Prefix)-1u+PathLength-Suffix]=0;
    return 1;
}

RC95LDR_STATUS
Rc95LdrRc95NativeLoadHalModule(
    void *Opaque, const uint16_t *HalPath,
    RC95LDR_LOADED_MODULE *LoadedModule)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result =
        (RC95LDR_RC95_NATIVE_PROVIDER_RESULT *)Opaque;
    RC95LDR_WINLOAD_PLATFORM Adapter;
    uint16_t ExpectedMachine, ProviderPath[RC95_NATIVE_DRIVER_PATH_CHARS];
    RC95LDR_STATUS Status;

    if (!Result || !HalPath || !LoadedModule ||
        !Result->BootFileProvider || !Result->WinloadPlatform ||
        !Result->WinloadPlatform->AllocatePages ||
        !Result->WinloadPlatform->FreePages ||
        !Result->WinloadPlatform->ValidateAllocationExtent ||
        !Result->BootFileProvider->Open ||
        !Result->BootFileProvider->GetFileInformation ||
        !Result->BootFileProvider->Read ||
        !Result->BootFileProvider->Seek ||
        !Result->BootFileProvider->Close ||
        Result->HalModuleLoaded)
        return Rc95LdrInvalidParameter;

    if (Result->BaseInput.Architecture == Rc95LdrNtArchI386) {
        ExpectedMachine = RC95LDR_PE_MACHINE_I386;
        if (Result->BaseInput.MachineType &&
            Result->BaseInput.MachineType != ExpectedMachine)
            return Rc95LdrInvalidImage;
    } else if (Result->BaseInput.Architecture == Rc95LdrNtArchAmd64) {
        ExpectedMachine = RC95LDR_PE_MACHINE_AMD64;
        if (Result->BaseInput.MachineType &&
            Result->BaseInput.MachineType != ExpectedMachine)
            return Rc95LdrInvalidImage;
    } else {
        return Rc95LdrUnsupported;
    }

    if (!DriverBuildStableHalPath(Result->InputInstallation, HalPath,
            ProviderPath, Result->HalModulePath, sizeof(Result->HalModulePath)))
        return Rc95LdrInvalidImage;

    DriverBuildAdapterPlatform(Result, &Adapter);
    memset(&Result->HalModule, 0, sizeof(Result->HalModule));
    Status = Rc95LdrWinloadLoadPeModule(&Adapter, ProviderPath, ExpectedMachine,
        RC95LDR_MODULE_HAL, Result->HalModulePath,
        Adapter.ResolveKernelImport ? DriverResolveImport : NULL,
        Result, &Result->HalModule);
    if (Status != Rc95LdrSuccess) {
        memset(Result->HalModulePath, 0, sizeof(Result->HalModulePath));
        return Status;
    }

    Result->HalModuleLoaded = 1u;
    *LoadedModule = Result->HalModule;
    return Rc95LdrSuccess;
}

/*
 * These are the two additional link dependencies declared by the RC95
 * kernel target. Do not turn arbitrary image import strings into paths.
 * Both libraries import from ntoskrnl and HAL, which are already mapped.
 */
RC95LDR_STATUS
Rc95LdrRc95NativeLoadKernelSupport(
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result,
    RC95LDR_LOADED_MODULE *Modules, uint32_t *Count,
    uint64_t KernelBase, uint64_t KernelSize, int LinearBootVideo)
{
    static const char *const Names[] = {"kdcom.dll", "bootvid.dll"};
    static const char *const Paths[] = {
        "\\SystemRoot\\system32\\kdcom.dll",
        "\\SystemRoot\\system32\\bootvid.dll"
    };
    RC95LDR_WINLOAD_PLATFORM Adapter;
    uint32_t I, J;
    if (!Result || !Result->WinloadPlatform || !Result->BootFileProvider ||
        !Modules || !Count || *Count > RC95LDR_MODULE_MAX ||
        Result->SupportModuleCount || !KernelBase || !KernelSize ||
        KernelBase > UINTPTR_MAX || KernelSize > SIZE_MAX ||
        KernelSize - 1u > UINTPTR_MAX - KernelBase)
        return Rc95LdrInvalidParameter;
    DriverBuildAdapterPlatform(Result, &Adapter);
    for (I = 0; I < RC95LDR_ARRAY_COUNT(Names); ++I) {
        RC95LDR_STATUS Status;
        RC95LDR_LOADED_MODULE *Module;
        uint16_t Path[RC95_NATIVE_DRIVER_PATH_CHARS];
        uint16_t ProviderPath[RC95_NATIVE_DRIVER_PATH_CHARS];
        char StablePath[RC95_NATIVE_DRIVER_PATH_CHARS];
        int Present;
        Status = Rc95LdrPeMappedImportsModule(
            (const void *)(uintptr_t)KernelBase, (size_t)KernelSize,
            Names[I], &Present);
        if (Status != Rc95LdrSuccess) return Status;
        if (!Present) continue;
        for (J = 0; J < *Count; ++J)
            if (DriverModuleMatches(&Modules[J], Names[I])) break;
        if (J < *Count) continue;
        if (*Count == RC95LDR_MODULE_MAX)
            return Rc95LdrBufferTooSmall;
        {
            /* The import name remains bootvid.dll. Use the linear backend
             * for GOP and VBE: programming legacy VGA would invalidate the
             * firmware aperture exposed to repfb. Text BIOS retains VGA. */
            const char *Source = I == 1 && LinearBootVideo ?
                "\\SystemRoot\\system32\\lfbbvid.dll" : Paths[I];
            for (J = 0; Source[J]; ++J) Path[J] = (uint8_t)Source[J];
            Path[J] = 0;
        }
        if (!DriverBuildStableHalPath(Result->InputInstallation, Path,
                ProviderPath, StablePath, sizeof(StablePath)))
            return Rc95LdrInvalidImage;
        Module = &Result->SupportModules[Result->SupportModuleCount];
        Status = Rc95LdrWinloadLoadPeModule(&Adapter, ProviderPath,
            (Result->BaseInput.Architecture == Rc95LdrNtArchI386 ?
                RC95LDR_PE_MACHINE_I386 : RC95LDR_PE_MACHINE_AMD64),
            RC95LDR_MODULE_DEPENDENCY, Paths[I],
            DriverResolveImport, Result, Module);
        if (Status != Rc95LdrSuccess) return Status;
        ++Result->SupportModuleCount;
        Modules[(*Count)++] = *Module;
        Result->BaseInput.ModuleCount = *Count;
    }
    return Rc95LdrSuccess;
}

typedef struct _BOOT_SUPPORT_SCAN {
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result;
    RC95LDR_LOADED_MODULE *Modules;
    uint32_t *Count;
    const RC95LDR_HIVE_BOOT_DRIVER_WORKSPACE *Workspace;
} BOOT_SUPPORT_SCAN;

static void
DriverRememberSupportPath(RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result,
    const char *Path)
{
    size_t Length;
    Length = strlen(Path);
    if (Length >= sizeof(Result->SupportFailurePath))
        Length = sizeof(Result->SupportFailurePath) - 1u;
    memcpy(Result->SupportFailurePath, Path, Length);
    Result->SupportFailurePath[Length] = 0;
}

/* A boot-start service might itself export a library's symbols. The
   native map-then-bind pass admits it exactly once as a driver, not again
   as a dependency image. */
static int BootSupportIsBootDriver(const BOOT_SUPPORT_SCAN *Scan,const char *Name)
{
    uint32_t i;
    if(!Scan->Workspace)return 0;
    for(i=0;i<Scan->Workspace->Count;i++) {
        RC95LDR_LOADED_MODULE candidate;
        memset(&candidate,0,sizeof(candidate));
        candidate.Path=Scan->Workspace->Drivers[i].ImagePath;
        if(DriverModuleMatches(&candidate,Name))return 1;
    }
    return 0;
}

/* Admit only a basename on the selected installation, never an import-supplied
 * directory or device. Service candidates are admitted by the driver pass. */
static RC95LDR_STATUS EnsureBootSupport(BOOT_SUPPORT_SCAN *Scan,
    const char *Name, const RC95LDR_LOADED_MODULE **Found)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result=Scan->Result;
    RC95LDR_WINLOAD_PLATFORM Adapter;
    RC95LDR_LOADED_MODULE *Module;
    uint16_t Alias[RC95_NATIVE_DRIVER_PATH_CHARS], Path[RC95_NATIVE_DRIVER_PATH_CHARS];
    char StablePath[RC95_NATIVE_DRIVER_PATH_CHARS];
    char FileName[128];
    char *SavedPath;
    const char *Dot, *P;
    uint32_t I, Attempt;
    uint16_t Machine=Result->BaseInput.Architecture==Rc95LdrNtArchI386?
        RC95LDR_PE_MACHINE_I386:RC95LDR_PE_MACHINE_AMD64;
    size_t Length, NameLength=strlen(Name);
    int IsSys, Extensionless;
    RC95LDR_STATUS Status=Rc95LdrNotFound;
    *Found=NULL;
    for (I=0;I<*Scan->Count;++I)
        if (DriverModuleMatchesNative(Result,&Scan->Modules[I],Name)) {
            *Found=&Scan->Modules[I];
            return Rc95LdrSuccess;
        }
    if (BootSupportIsBootDriver(Scan,Name)) return Rc95LdrSuccess;
    Dot=strrchr(Name,'.');
    Extensionless=Dot==NULL;
    if (!NameLength || NameLength>=sizeof(FileName)-4u ||
        (!Extensionless && (Dot==Name || strlen(Dot)!=4 ||
         (!DriverAsciiEqualInsensitive(Dot,".sys",4) &&
          !DriverAsciiEqualInsensitive(Dot,".dll",4)))))
        return Rc95LdrInvalidImage;
    for (P=Name;*P && P!=Dot;++P)
        if (!((*P>='a'&&*P<='z') || (*P>='A'&&*P<='Z') ||
              (*P>='0'&&*P<='9') || *P=='_' || *P=='-'))
            return Rc95LdrInvalidImage;
    if (*Scan->Count>=RC95LDR_MODULE_MAX ||
        (Scan->Workspace && Scan->Workspace->Count>=RC95LDR_MODULE_MAX-*Scan->Count) ||
        Result->SupportModuleCount>=RC95LDR_ARRAY_COUNT(Result->SupportModules))
        return Rc95LdrBufferTooSmall;
    DriverBuildAdapterPlatform(Result,&Adapter);
    Module=&Result->SupportModules[Result->SupportModuleCount];
    SavedPath=Result->SupportModulePaths[Result->SupportModuleCount];
    memcpy(FileName,Name,NameLength+1);
    for (Attempt=0;Attempt<(Extensionless?4u:2u);++Attempt) {
        const char *Directory;
        if (Extensionless) memcpy(FileName+NameLength,Attempt<2?".dll":".sys",5);
        IsSys=DriverAsciiEqualInsensitive(FileName+strlen(FileName)-4,".sys",4);
        Directory=(IsSys != ((Attempt&1u)!=0)) ?
            "\\SystemRoot\\system32\\drivers\\" : "\\SystemRoot\\system32\\";
        Length=0;
        if (!DriverAppend(SavedPath,RC95_NATIVE_DRIVER_PATH_CHARS,&Length,
                Directory,strlen(Directory)) ||
            !DriverAppend(SavedPath,RC95_NATIVE_DRIVER_PATH_CHARS,&Length,
                FileName,strlen(FileName))) return Rc95LdrInvalidImage;
        DriverRememberSupportPath(Result,SavedPath);
        for (I=0;I<=Length;++I) Alias[I]=(uint8_t)SavedPath[I];
        if (!DriverBuildStableHalPath(Result->InputInstallation,Alias,Path,
                StablePath,sizeof(StablePath))) return Rc95LdrInvalidImage;
        Status=Rc95LdrWinloadLoadDeferredLibrary(&Adapter,Path,
            Machine,SavedPath,Module);
        if (Status!=Rc95LdrNotFound) break;
    }
    if (Status!=Rc95LdrSuccess) return Status;
    Result->SupportImportsDeferred[Result->SupportModuleCount++]=1;
    Scan->Modules[(*Scan->Count)++]=*Module;
    Result->BaseInput.ModuleCount=*Scan->Count;
    *Found=Module;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS ScanBootReference(BOOT_SUPPORT_SCAN *Scan,
    const char *Name,const char *Symbol,uint16_t Ordinal,int ByOrdinal,unsigned Depth)
{
    const RC95LDR_LOADED_MODULE *Module;
    const char *Forwarder=NULL, *Dot;
    char Target[128];
    uint64_t Address;
    RC95LDR_STATUS Status;
    uint32_t TargetOrdinal=0;
    if (Depth>=8u) return Rc95LdrCorruptData;
    Status=EnsureBootSupport(Scan,Name,&Module);
    if (Status==Rc95LdrNotFound) {
        const RC95LDR_WINLOAD_PLATFORM *Platform=Scan->Result->WinloadPlatform;
        if (Platform && !Rc95LdrWinloadRequiresBootContract(Platform) &&
            Platform->StructureSize>=
            offsetof(RC95LDR_WINLOAD_PLATFORM,ResolveKernelImport)+
            sizeof(Platform->ResolveKernelImport) && Platform->ResolveKernelImport)
            return Rc95LdrSuccess; /* Final bind must still resolve the symbol. */
    }
    if (Status!=Rc95LdrSuccess || !Module) return Status;
    if (!Module->PhysicalBase || Module->PhysicalBase>UINTPTR_MAX ||
        !Module->ImageSize || Module->ImageSize>SIZE_MAX ||
        Module->ImageSize-1u>UINTPTR_MAX-Module->PhysicalBase)
        return Rc95LdrInvalidImage;
    Status=DriverValidateAllocation(Scan->Result,Module->ImageBase,
        Module->PhysicalBase,Module->ImageSize,Module->PhysicalSize);
    if (Status!=Rc95LdrSuccess) return Status;
    Status=Rc95LdrPeFindMappedExportEx((const void *)(uintptr_t)Module->PhysicalBase,
        (size_t)Module->ImageSize,Module->ImageBase,Symbol,Ordinal,ByOrdinal,
        &Address,&Forwarder);
    /* The final bind reports missing exports against the importing image. */
    if (Status==Rc95LdrNotFound) return Rc95LdrSuccess;
    if (Status!=Rc95LdrSuccess || !Forwarder) return Status;
    Dot=strrchr(Forwarder,'.');
    if (!Dot || Dot==Forwarder || !Dot[1] ||
        (size_t)(Dot-Forwarder)>=sizeof(Target)) return Rc95LdrInvalidImage;
    memcpy(Target,Forwarder,(size_t)(Dot-Forwarder));
    Target[Dot-Forwarder]=0;
    Symbol=Dot+1;
    if (*Symbol=='#') {
        const char *P=Symbol+1;
        if (!*P) return Rc95LdrInvalidImage;
        for (;*P;++P) {
            if (*P<'0'||*P>'9'||TargetOrdinal>(65535u-(unsigned)(*P-'0'))/10u)
                return Rc95LdrInvalidImage;
            TargetOrdinal=TargetOrdinal*10u+(unsigned)(*P-'0');
        }
    }
    return ScanBootReference(Scan,Target,*Symbol=='#'?NULL:Symbol,
        (uint16_t)TargetOrdinal,*Symbol=='#',Depth+1u);
}

static RC95LDR_STATUS VisitBootImport(void *Context,const char *Name,
    const char *Symbol,uint16_t Ordinal,int ByOrdinal,uint64_t *Unused)
{
    *Unused=0;
    return ScanBootReference(Context,Name,Symbol,Ordinal,ByOrdinal,0);
}

static RC95LDR_STATUS ScanMappedBootSupport(BOOT_SUPPORT_SCAN *Scan,
    const RC95LDR_LOADED_MODULE *Probe)
{
    return Rc95LdrPeVisitMappedImports((void *)(uintptr_t)Probe->PhysicalBase,
        (size_t)Probe->ImageSize,VisitBootImport,Scan);
}

static RC95LDR_STATUS ScanBootSupport(void *Opaque,
    const RC95LDR_HIVE_BOOT_DRIVER *Driver)
{
    BOOT_SUPPORT_SCAN *Scan=Opaque;
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result=Scan->Result;
    RC95LDR_WINLOAD_PLATFORM Adapter;
    RC95LDR_LOADED_MODULE Probe;
    uint16_t Path[RC95_NATIVE_DRIVER_PATH_CHARS];
    char ProviderPath[RC95_NATIVE_DRIVER_PATH_CHARS], StablePath[RC95_NATIVE_DRIVER_PATH_CHARS];
    uint16_t Machine=Result->BaseInput.Architecture==Rc95LdrNtArchI386?
        RC95LDR_PE_MACHINE_I386:RC95LDR_PE_MACHINE_AMD64;
    RC95LDR_STATUS Status;
    DriverRememberSupportPath(Result,Driver->ServiceName);
    if(!DriverBuildPaths(Result->InputInstallation,Driver,ProviderPath,
            sizeof(ProviderPath),Path,RC95LDR_ARRAY_COUNT(Path),
            StablePath,sizeof(StablePath)))return Rc95LdrInvalidImage;
    DriverBuildAdapterPlatform(Result,&Adapter);
    DriverRememberSupportPath(Result,StablePath);
    Status=Rc95LdrWinloadProbeBootDriverForMachine(&Adapter,Path,StablePath,Machine,&Probe);
    if(Status!=Rc95LdrSuccess)return Status;
    Status=ScanMappedBootSupport(Scan,&Probe);
    Rc95LdrWinloadReleasePeModule(&Adapter,&Probe);
    return Status;
}

/* Only boot support images were mapped deferred; kernel support DLLs were
   already bound prior to the SYSTEM scan. Resolve each exactly once after
   every driver is mapped, before any loader-block publication. */
RC95LDR_STATUS Rc95LdrRc95NativeBindBootDriverImports(void *Context,
    char *FailurePath,size_t FailurePathCapacity)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result=Context;
    uint32_t i, Pass;
    if(!Result || (Result->BaseInput.Architecture!=Rc95LdrNtArchI386 &&
       Result->BaseInput.Architecture!=Rc95LdrNtArchAmd64) ||
       Result->SupportModuleCount>RC95LDR_ARRAY_COUNT(Result->SupportModules) ||
       Result->BootDriverCount>RC95LDR_MODULE_MAX ||
       !FailurePath || !FailurePathCapacity)return Rc95LdrInvalidParameter;
    for (Pass = 0; Pass < 2; ++Pass)
    for(i=0;i<Result->SupportModuleCount+Result->BootDriverCount;i++) {
        RC95LDR_LOADED_MODULE *Module;
        RC95LDR_STATUS Status;
        size_t length;
        if(i<Result->SupportModuleCount) {
            Module=&Result->SupportModules[i];
            if(!Result->SupportImportsDeferred[i])continue;
        } else Module=&Result->BootDriverModules[i-Result->SupportModuleCount];
        if(!Module->Path || !Module->PhysicalBase || Module->PhysicalBase>UINTPTR_MAX ||
           !Module->ImageSize || Module->ImageSize>SIZE_MAX ||
           Module->ImageSize-1u>UINTPTR_MAX-Module->PhysicalBase)
            return Rc95LdrInvalidImage;
        length=strlen(Module->Path);
        if(length>=FailurePathCapacity)length=FailurePathCapacity-1u;
        memcpy(FailurePath,Module->Path,length);FailurePath[length]=0;
        Status=DriverValidateAllocation(Result,Module->ImageBase,
            Module->PhysicalBase,Module->ImageSize,Module->PhysicalSize);
        if(Status!=Rc95LdrSuccess)return Status;
        Result->ImportFailure[0]=0;
        if (Rc95LdrWinloadRequiresBootContract(Result->WinloadPlatform)) {
            Status=Rc95LdrPeCheckMappedNativeImage(
                (const void *)(uintptr_t)Module->PhysicalBase, (size_t)Module->ImageSize,
                Result->BaseInput.Architecture == Rc95LdrNtArchI386 ?
                    RC95LDR_PE_MACHINE_I386 : RC95LDR_PE_MACHINE_AMD64,
#ifdef REACTOS_TARGET_NTDDI
                REACTOS_TARGET_NTDDI
#else
                0
#endif
                );
            if (Status != Rc95LdrSuccess) return Status;
        }
        Status=Pass ? Rc95LdrPeResolveMappedImports((void *)(uintptr_t)Module->PhysicalBase,
            (size_t)Module->ImageSize,DriverResolveImport,Result) :
            Rc95LdrPePreflightMappedImports((void *)(uintptr_t)Module->PhysicalBase,
            (size_t)Module->ImageSize,DriverResolveImport,Result);
        if(Status!=Rc95LdrSuccess) {
            if (Result->ImportFailure[0]) {
                size_t N=strlen(Result->ImportFailure);
                if (length>FailurePathCapacity/3u) length=FailurePathCapacity/3u;
                FailurePath[length]=0;
                DriverAppend(FailurePath,FailurePathCapacity,&length," -> ",4);
                if (N>=FailurePathCapacity-length) N=FailurePathCapacity-length-1;
                DriverAppend(FailurePath,FailurePathCapacity,&length,Result->ImportFailure,N);
            }
            return Status;
        }
    }
    FailurePath[0]=0;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS Rc95LdrRc95NativeLoadBootSupport(
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result,
    RC95LDR_LOADED_MODULE *Modules, uint32_t *Count,
    const void *HiveBytes, size_t HiveSize)
{
    RC95LDR_SYSTEM_HIVE Hive;
    BOOT_SUPPORT_SCAN Scan;
    RC95LDR_STATUS Status;
    if (!Result || !Modules || !Count || *Count > RC95LDR_MODULE_MAX ||
        (Result->BaseInput.Architecture != Rc95LdrNtArchI386 &&
         Result->BaseInput.Architecture != Rc95LdrNtArchAmd64))
        return Rc95LdrInvalidParameter;
    Status=Rc95LdrOpenSystemHive(HiveBytes, HiveSize, &Hive);
    if (Status != Rc95LdrSuccess) return Status;
    Scan.Result=Result;Scan.Modules=Modules;Scan.Count=Count;Scan.Workspace=NULL;
    {
        const RC95LDR_WINLOAD_PLATFORM *Platform = Result->WinloadPlatform;
        uint64_t Address = 0;
        const uint64_t Bytes = (sizeof(RC95LDR_HIVE_BOOT_DRIVER_WORKSPACE) +
            (uint64_t)RC95LDR_PHYSMEM_PAGE_SIZE - 1u) &
            ~(uint64_t)(RC95LDR_PHYSMEM_PAGE_SIZE - 1u);
        if (!Platform || !Platform->AllocatePages || !Platform->FreePages ||
            !Platform->ValidateAllocationExtent)
            return Rc95LdrInvalidParameter;
        Status = Platform->AllocatePages(Platform->Context, Bytes,
            RC95LDR_PHYSMEM_PAGE_SIZE, &Address);
        if (Status != Rc95LdrSuccess) return Status;
        if (!Address || Address > UINTPTR_MAX ||
            Bytes - 1u > UINTPTR_MAX - Address ||
            (Address & (RC95LDR_PHYSMEM_PAGE_SIZE - 1u)) ||
            Platform->ValidateAllocationExtent(Platform->Context, Address,
                Address, Bytes, Bytes) != Rc95LdrSuccess)
            Status = Rc95LdrInvalidImage;
        else {
            uint32_t I=Result->SupportModuleCount;
            Scan.Workspace=(RC95LDR_HIVE_BOOT_DRIVER_WORKSPACE *)(uintptr_t)Address;
            Status=Rc95LdrHiveEnumerateBootDriversWithWorkspace(&Hive,
                ScanBootSupport,&Scan,(RC95LDR_HIVE_BOOT_DRIVER_WORKSPACE *)(uintptr_t)Address);
            /* Newly discovered dependencies can themselves import another
               scoped dependency. Continue until the bounded list is closed. */
            while(Status==Rc95LdrSuccess && I<Result->SupportModuleCount) {
                const RC95LDR_LOADED_MODULE *Module=&Result->SupportModules[I++];
                DriverRememberSupportPath(Result,Module->Path);
                Status=ScanMappedBootSupport(&Scan,Module);
            }
        }
        if (Address)
            Platform->FreePages(Platform->Context, Address, Bytes);
        return Status;
    }
}

void
Rc95LdrRc95NativeReleaseSupportModules(
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result)
{
    RC95LDR_WINLOAD_PLATFORM Adapter;
    if (!Result || !Result->WinloadPlatform ||
        Result->SupportModuleCount > RC95LDR_ARRAY_COUNT(Result->SupportModules))
        return;
    DriverBuildAdapterPlatform(Result, &Adapter);
    while (Result->SupportModuleCount) {
        --Result->SupportModuleCount;
        Result->SupportImportsDeferred[Result->SupportModuleCount]=0;
        Rc95LdrWinloadReleasePeModule(&Adapter,
            &Result->SupportModules[Result->SupportModuleCount]);
    }
}

void
Rc95LdrRc95NativeReleaseHalModule(
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result)
{
    RC95LDR_WINLOAD_PLATFORM Adapter;
    if (!Result || !Result->HalModuleLoaded || !Result->WinloadPlatform)
        return;
    DriverBuildAdapterPlatform(Result, &Adapter);
    Rc95LdrWinloadReleasePeModule(&Adapter, &Result->HalModule);
    Result->HalModuleLoaded = 0u;
    memset(Result->HalModulePath, 0, sizeof(Result->HalModulePath));
}

RC95LDR_STATUS
Rc95LdrRc95NativeReleaseBootDrivers(
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result)
{
    if (!Result || !Result->WinloadPlatform ||
        Result->BootDriverCount > RC95LDR_MODULE_MAX) return Rc95LdrInvalidParameter;
    while (Result->BootDriverCount) {
        uint32_t Index = Result->BootDriverCount - 1u;
        RC95LDR_LOADED_MODULE *Module = &Result->BootDriverModules[Index];
        RC95LDR_STATUS Status = DriverReleaseAllocationGeneration(Result,
            Result->DriverTransactionId, Module->PhysicalBase,
            Module->PhysicalSize, Result->BootDriverGenerations[Index]);
        /* Preserve the failed record and all earlier allocations for retry.
           Never fall back to address-only release. */
        if (Status != Rc95LdrSuccess) return Status;
        memset(Module, 0, sizeof(*Module));
        Result->BootDriverGenerations[Index] = 0;
        memset(Result->BootDriverPaths[Index], 0, sizeof(Result->BootDriverPaths[Index]));
        --Result->BootDriverCount;
    }
    Result->DriverTransactionId = 0;
    Rc95LdrRc95NativeReleaseSupportModules(Result);
    Rc95LdrRc95NativeReleaseHalModule(Result);
    return Rc95LdrSuccess;
}

/* Metadata files use the same scoped volume as the kernel and HAL. */
static RC95LDR_STATUS
AcquireBootMetadataFileProgress(
    const RC95LDR_FILE_PROVIDER *Provider, const RC95LDR_PHYSMEM_OPS *Memory,
    const char *Path, size_t MaximumSize,
    RC95LDR_PHYSMEM_ALLOCATION *Allocation, size_t *FileSize,
    void (*Progress)(void *), void *ProgressContext)
{
    RC95LDR_FILE_INFORMATION Info;
    RC95LDR_STATUS Status;
    void *Handle = NULL;
    size_t Offset = 0, Size;
    uint64_t Pages;

    if (FileSize) *FileSize = 0;
    if (!Provider || Provider->StructureSize < sizeof(*Provider) ||
        !Provider->Open || !Provider->GetFileInformation ||
        !Provider->Read || !Provider->Close || !Memory ||
        !Path || !Path[0] || !MaximumSize || !Allocation || !FileSize)
        return Rc95LdrInvalidParameter;
    memset(Allocation, 0, sizeof(*Allocation));
    Status = Provider->Open(Provider->VolumeContext, Path, &Handle);
    if (Status != Rc95LdrSuccess) return Status;
    if (!Handle) return Rc95LdrInvalidImage;
    memset(&Info, 0, sizeof(Info));
    Status = Provider->GetFileInformation(Provider->VolumeContext, Handle, &Info);
    if (Status != Rc95LdrSuccess) goto Done;
    if (!Info.Size || Info.Size > MaximumSize || Info.Size > SIZE_MAX) {
        Status = Rc95LdrOutOfBounds;
        goto Done;
    }
    Size = (size_t)Info.Size;
    Pages = (uint64_t)(Size / RC95LDR_PHYSMEM_PAGE_SIZE) +
        (Size % RC95LDR_PHYSMEM_PAGE_SIZE != 0);
    Status = Rc95LdrPhysMemAllocate(Memory, Pages, 1,
        RC95LDR_PHYSMEM_ALLOC_CONTIGUOUS | RC95LDR_PHYSMEM_ALLOC_ZERO,
        RC95LDR_PHYSMEM_MAP_WRITABLE, Allocation);
    if (Status != Rc95LdrSuccess) goto Done;
    if (Allocation->MappingLength < Size) {
        Status = Rc95LdrBufferTooSmall;
        goto FailedRead;
    }
    while (Offset < Size) {
        size_t Read = 0, Chunk = Size - Offset;
        if (Progress && Chunk > 256u * 1024u) Chunk = 256u * 1024u;
        Status = Provider->Read(Provider->VolumeContext, Handle,
            (uint8_t *)Allocation->WritableMapping + Offset, Chunk, &Read);
        if (Status != Rc95LdrSuccess) goto FailedRead;
        if (!Read || Read > Chunk) {
            Status = Rc95LdrCorruptData;
            goto FailedRead;
        }
        Offset += Read;
        if (Progress) Progress(ProgressContext);
    }
    *FileSize = Size;
    goto Done;
FailedRead:
    Rc95LdrPhysMemRelease(Memory, Allocation);
Done:
    Provider->Close(Provider->VolumeContext, Handle);
    return Status;
}

RC95LDR_STATUS
Rc95LdrAcquireBootMetadataFile(
    const RC95LDR_FILE_PROVIDER *Provider, const RC95LDR_PHYSMEM_OPS *Memory,
    const char *Path, size_t MaximumSize,
    RC95LDR_PHYSMEM_ALLOCATION *Allocation, size_t *FileSize)
{
    return AcquireBootMetadataFileProgress(Provider,Memory,Path,MaximumSize,
        Allocation,FileSize,NULL,NULL);
}

static RC95LDR_STATUS
MetadataString(const RC95LDR_SYSTEM_HIVE *Hive, const RC95LDR_HIVE_KEY *Key,
    const char *Name, char *Text, size_t Capacity)
{
    RC95LDR_HIVE_VALUE Value;
    uint8_t Data[512];
    size_t Size, I;
    RC95LDR_STATUS Status = Rc95LdrHiveGetValue(Hive, Key, Name, &Value);
    if (Status != Rc95LdrSuccess) return Status;
    if (Value.Type != 1u || Value.DataLength > sizeof(Data))
        return Rc95LdrInvalidImage;
    Status = Rc95LdrHiveReadValue(Hive, &Value, Data, sizeof(Data), &Size);
    if (Status != Rc95LdrSuccess) return Status;
    if (Size < 4u || Size % 2u || Size / 2u > Capacity ||
        Rc95LdrReadU16(Data + Size - 2u))
        return Rc95LdrInvalidImage;
    for (I = 0; I < Size / 2u - 1u; ++I) {
        uint16_t Ch = Rc95LdrReadU16(Data + I * 2u);
        if (!((Ch >= 'a' && Ch <= 'z') || (Ch >= 'A' && Ch <= 'Z') ||
              (Ch >= '0' && Ch <= '9') || Ch == '.' || Ch == '_' || Ch == '-'))
            return Rc95LdrInvalidImage;
        Text[I] = (char)Ch;
    }
    Text[I] = 0;
    if (!strcmp(Text, ".") || !strcmp(Text, ".."))
        return Rc95LdrInvalidImage;
    return Rc95LdrSuccess;
}

void
Rc95LdrReleaseAcquiredBootMetadata(const RC95LDR_PHYSMEM_OPS *Memory,
    RC95LDR_ACQUIRED_BOOT_METADATA *Storage)
{
    size_t I;
    if (!Memory || !Storage) return;
    for (I = 0; I < 4; ++I)
        if (Storage->Files[I].PageCount)
            Rc95LdrPhysMemRelease(Memory, &Storage->Files[I]);
    memset(Storage, 0, sizeof(*Storage));
}

RC95LDR_STATUS
Rc95LdrAcquireNativeBootMetadata(RC95LDR_RC95_NATIVE_PROVIDER_INPUT *Input,
    const uint16_t *SystemRoot, RC95LDR_ACQUIRED_BOOT_METADATA *Storage)
{
    RC95LDR_SYSTEM_HIVE Hive;
    RC95LDR_HIVE_KEY ControlSet, Control, Nls, CodePage, Language;
    RC95LDR_STATUS Status;
    char Path[512], Name[256], Code[32];
    size_t Root = 0, Prefix, I;
    static const char *const Values[] = {"ACP", "OEMCP", "Default"};
    if (!Input || !Input->PhysicalMemory || !Input->BootFileProvider ||
        !SystemRoot || SystemRoot[0] != '\\' || !Storage)
        return Rc95LdrInvalidParameter;
    memset(Storage, 0, sizeof(*Storage));
    while (Root < 240u && SystemRoot[Root]) {
        uint16_t Ch = SystemRoot[Root];
        if (Ch < 32u || Ch > 126u || Ch == ':' || Ch == '/' ||
            Ch == '*' || Ch == '?' || Ch == '.')
            return Rc95LdrInvalidImage;
        Path[Root++] = (char)Ch;
    }
    if (SystemRoot[Root]) return Rc95LdrOutOfBounds;
    while (Root && Path[Root-1] == '\\') --Root;
    memcpy(Path + Root, "\\System32\\Config\\SYSTEM", sizeof("\\System32\\Config\\SYSTEM"));
    Status = AcquireBootMetadataFileProgress(Input->BootFileProvider,
        Input->PhysicalMemory, Path, 128u * 1024u * 1024u,
        &Storage->Files[0], &Storage->Sizes[0],
        Input->BootGraphicsProgress, Input->BootGraphicsProgressContext);
    if (Status != Rc95LdrSuccess) goto Fail;
    Status = Rc95LdrOpenSystemHive(Storage->Files[0].WritableMapping,
        Storage->Sizes[0], &Hive);
    if (Status != Rc95LdrSuccess) goto Fail;
    Status = Rc95LdrHiveResolveCurrentControlSet(&Hive, &ControlSet);
    if (Status != Rc95LdrSuccess) goto Fail;
    Status = Rc95LdrHiveOpenKey(&Hive, ControlSet.Cell, "Control", &Control);
    if (Status != Rc95LdrSuccess) goto Fail;
    Status = Rc95LdrHiveOpenKey(&Hive, Control.Cell, "Nls", &Nls);
    if (Status != Rc95LdrSuccess) goto Fail;
    Status = Rc95LdrHiveOpenKey(&Hive, Nls.Cell, "CodePage", &CodePage);
    if (Status != Rc95LdrSuccess) goto Fail;
    Status = Rc95LdrHiveOpenKey(&Hive, Nls.Cell, "Language", &Language);
    if (Status != Rc95LdrSuccess) goto Fail;
    memcpy(Path + Root, "\\System32\\", sizeof("\\System32\\"));
    Prefix = Root + sizeof("\\System32\\") - 1u;
    for (I = 0; I < 3; ++I) {
        if (I < 2) {
            Status = MetadataString(&Hive, &CodePage, Values[I], Code, sizeof(Code));
            if (Status != Rc95LdrSuccess) goto Fail;
            Status = MetadataString(&Hive, &CodePage, Code, Name, sizeof(Name));
        } else {
            Status = MetadataString(&Hive, &Language, "Default", Code, sizeof(Code));
            if (Status != Rc95LdrSuccess) goto Fail;
            Status = MetadataString(&Hive, &Language, Code, Name, sizeof(Name));
        }
        if (Status != Rc95LdrSuccess) goto Fail;
        memcpy(Path + Prefix, Name, strlen(Name) + 1u);
        Status = AcquireBootMetadataFileProgress(Input->BootFileProvider,
            Input->PhysicalMemory, Path, 16u * 1024u * 1024u,
            &Storage->Files[I+1], &Storage->Sizes[I+1],
            Input->BootGraphicsProgress, Input->BootGraphicsProgressContext);
        if (Status != Rc95LdrSuccess) goto Fail;
    }
    Input->SystemHive = Storage->Files[0].WritableMapping;
    Input->SystemHiveSize = Storage->Sizes[0];
    Input->SystemHivePhysicalBase = Storage->Files[0].PhysicalBase;
    Input->SystemHiveAllocationSize = Storage->Files[0].PageCount * 4096u;
    Input->Metadata.Nls.AnsiData = Storage->Files[1].WritableMapping;
    Input->Metadata.Nls.AnsiSize = (uint32_t)Storage->Sizes[1];
    Input->Metadata.Nls.OemData = Storage->Files[2].WritableMapping;
    Input->Metadata.Nls.OemSize = (uint32_t)Storage->Sizes[2];
    Input->Metadata.Nls.UnicodeData = Storage->Files[3].WritableMapping;
    Input->Metadata.Nls.UnicodeSize = (uint32_t)Storage->Sizes[3];
    return Rc95LdrSuccess;
Fail:
    Rc95LdrReleaseAcquiredBootMetadata(Input->PhysicalMemory, Storage);
    return Status;
}



