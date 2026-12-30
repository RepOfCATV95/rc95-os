/*
 * PROJECT:    RC95-OS loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Validate and translate native loader blocks
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include <reactos/rc95ldr/loaderblock.h>
#include <reactos/rc95ldr/firmwaretables.h>
#include <reactos/rc95ldr/vistaaux.h>
#include <reactos/rc95ldr/efiruntime.h>
#include <limits.h>
#include <string.h>

#define RC95LDR_PAGE_SHIFT 12u
#define RC95LDR_PAGE_SIZE (1u << RC95LDR_PAGE_SHIFT)

static uint32_t Rc95SeenConfigurationCount;
static uintptr_t Rc95SeenConfigurationNodes[RC95LDR_RC95_CONFIG_COMPONENT_MAX];
static uintptr_t Rc95PendingConfigurationNodes[RC95LDR_RC95_CONFIG_COMPONENT_MAX];
static uintptr_t Rc95OuterModules[RC95LDR_RC95_MODULE_MAX];
static uintptr_t Rc95OuterMemoryRanges[RC95LDR_RC95_MEMORY_MAX_RANGES];
static uintptr_t Rc95OuterBootDrivers[RC95LDR_RC95_BOOT_DRIVER_MAX];
static uintptr_t Rc95KernelModules[RC95LDR_RC95_MODULE_MAX];
static uintptr_t Rc95KernelMemoryRanges[RC95LDR_RC95_MEMORY_MAX_RANGES];
static uintptr_t Rc95KernelBootDrivers[RC95LDR_RC95_BOOT_DRIVER_MAX];

static int
Rc95RangeContains(uintptr_t Base, size_t Size, uintptr_t Address, size_t Length)
{
    uintptr_t End;

    if (!Size || Base > UINTPTR_MAX - Size)
        return 0;
    End = Base + Size;
    return Address >= Base && Address <= End && Length <= End - Address;
}

static int
Rc95UnicodeStringValid(uintptr_t Base, size_t Size,
                       const RC95LDR_RC95_UNICODE_STRING *String,
                       int RequireContent)
{
    const uint16_t *Buffer;

    if ((String->Length & 1u) || (String->MaximumLength & 1u) ||
        String->Length > String->MaximumLength ||
        String->MaximumLength < String->Length + sizeof(uint16_t) ||
        !String->Buffer ||
        !Rc95RangeContains(Base, Size, String->Buffer, String->MaximumLength))
        return 0;
    Buffer = (const uint16_t *)(uintptr_t)String->Buffer;
    return (!RequireContent || String->Length != 0) &&
           Buffer[String->Length / sizeof(uint16_t)] == 0;
}

static int
Rc95AnsiStringValid(uintptr_t Base, size_t Size, uintptr_t String)
{
    const char *Buffer;
    size_t Remaining, i;

    if (!String || !Rc95RangeContains(Base, Size, String, 1))
        return 0;
    Buffer = (const char *)String;
    Remaining = (Base + Size) - String;
    if (Remaining > 32768u)
        Remaining = 32768u;
    for (i = 0; i < Remaining; ++i)
        if (!Buffer[i])
            return 1;
    return 0;
}

static int
Rc95Utf16StringValid(uintptr_t Base, size_t Size, uintptr_t String)
{
    const uint16_t *Buffer;
    size_t Remaining, i;

    if (!String || !Rc95RangeContains(Base, Size, String, sizeof(uint16_t)))
        return 0;
    Buffer = (const uint16_t *)String;
    Remaining = ((Base + Size) - String) / sizeof(uint16_t);
    if (Remaining > 32768u)
        Remaining = 32768u;
    for (i = 0; i < Remaining; ++i)
        if (!Buffer[i])
            return 1;
    return 0;
}

static int
Rc95ListNodes(uintptr_t Base, size_t Size,
              const RC95LDR_RC95_LIST_ENTRY *Head,
              size_t NodeSize, size_t LinkOffset,
              uint32_t ExpectedCount, uint32_t MaximumCount,
              uintptr_t *Nodes)
{
    uintptr_t HeadAddress = (uintptr_t)Head;
    uintptr_t Previous = HeadAddress;
    uintptr_t Current;
    uint32_t Index;

    if (ExpectedCount > MaximumCount ||
        !Rc95RangeContains(Base, Size, HeadAddress, sizeof(*Head)))
        return 0;
    Current = Head->Flink;
    for (Index = 0; Index < ExpectedCount; ++Index)
    {
        const RC95LDR_RC95_LIST_ENTRY *Link;
        uintptr_t NodeAddress;

        if (Current == HeadAddress || Current < LinkOffset)
            return 0;
        NodeAddress = Current - LinkOffset;
        if (!Rc95RangeContains(Base, Size, NodeAddress, NodeSize) ||
            Current != NodeAddress + LinkOffset)
            return 0;
        Link = (const RC95LDR_RC95_LIST_ENTRY *)Current;
        if (Link->Blink != Previous)
            return 0;
        if (Previous != HeadAddress &&
            ((const RC95LDR_RC95_LIST_ENTRY *)Previous)->Flink != Current)
            return 0;
        Nodes[Index] = NodeAddress;
        Previous = Current;
        Current = Link->Flink;
    }
    if (Current != HeadAddress || Head->Blink != Previous)
        return 0;
    if (ExpectedCount &&
        ((const RC95LDR_RC95_LIST_ENTRY *)Previous)->Flink != HeadAddress)
        return 0;
    if (!ExpectedCount && Head->Blink != HeadAddress)
        return 0;
    return 1;
}

static int
Rc95PhysicalRangeMapped(const uintptr_t *RangeNodes, uint32_t RangeCount,
                        uint64_t Base, uint64_t Size, uint32_t RequiredType)
{
    uint64_t End, PageBase, PageEnd;
    uint32_t i;

    if (!Base || !Size || Base > UINT64_MAX - Size)
        return 0;
    End = Base + Size;
    PageBase = Base >> RC95LDR_PAGE_SHIFT;
    if (End > UINT64_MAX - (RC95LDR_PAGE_SIZE - 1u))
        return 0;
    PageEnd = (End + RC95LDR_PAGE_SIZE - 1u) >> RC95LDR_PAGE_SHIFT;
    for (i = 0; i < RangeCount; ++i)
    {
        const RC95LDR_RC95_MEMORY_DESCRIPTOR *Range =
            (const RC95LDR_RC95_MEMORY_DESCRIPTOR *)RangeNodes[i];
        uint64_t RangeEnd;

        if (RequiredType && Range->MemoryType != RequiredType)
            continue;
        if (!RequiredType &&
            (Range->MemoryType == RC95LDR_RC95_MEMORY_FREE ||
             Range->MemoryType == RC95LDR_RC95_MEMORY_BAD))
            continue;
        if (Range->BasePage > UINT64_MAX - Range->PageCount)
            continue;
        RangeEnd = (uint64_t)Range->BasePage + (uint64_t)Range->PageCount;
        if (Range->BasePage <= PageBase && RangeEnd >= PageEnd)
            return 1;
    }
    return 0;
}

int
Rc95LdrRc95OwnedPhysicalRange(const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block,
                             uint64_t Base, uint64_t Size, uint32_t MemoryType)
{
    uintptr_t Link;
    uint32_t i;

    if (!Block || !MemoryType || Block->MemoryRangeCount > RC95LDR_RC95_MEMORY_MAX_RANGES)
        return 0;
    Link = Block->MemoryDescriptorListHead.Flink;
    for (i = 0; i < Block->MemoryRangeCount; ++i)
    {
        const RC95LDR_RC95_MEMORY_DESCRIPTOR *Range = (const void *)Link;
        if (Rc95PhysicalRangeMapped(&Link, 1, Base, Size, MemoryType))
            return 1;
        Link = Range->ListEntry.Flink;
    }
    return 0;
}

static int
Rc95ValidateConfigurationTree(const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block)
{
    uintptr_t Base = Block->ConfigurationRootBase;
    size_t Size = (size_t)Block->ConfigurationRootSize;
    uint32_t SeenCount = 0, StackCount = 0;

    if (!Size || Block->ConfigurationRootSize > SIZE_MAX ||
        !Rc95RangeContains(Base, Size, Block->ConfigurationRoot,
                          sizeof(RC95LDR_RC95_CONFIG_NODE)))
        return 0;
    Rc95PendingConfigurationNodes[StackCount++] = Block->ConfigurationRoot;
    while (StackCount)
    {
        const RC95LDR_RC95_CONFIG_NODE *Node;
        uintptr_t NodeAddress =
            Rc95PendingConfigurationNodes[--StackCount];
        uintptr_t ChildAddress;
        uint32_t i;

        for (i = 0; i < SeenCount; ++i)
            if (Rc95SeenConfigurationNodes[i] == NodeAddress)
                return 0;
        if (SeenCount == RC95LDR_RC95_CONFIG_COMPONENT_MAX ||
            !Rc95RangeContains(Base, Size, NodeAddress, sizeof(*Node)))
            return 0;
        Rc95SeenConfigurationNodes[SeenCount++] = NodeAddress;
        Node = (const RC95LDR_RC95_CONFIG_NODE *)NodeAddress;
        if (!Node->IdentifierLength || Node->IdentifierLength > 255u ||
            !Node->Identifier ||
            !Rc95RangeContains(Base, Size, Node->Identifier,
                               (size_t)Node->IdentifierLength + 1u) ||
            ((const char *)(uintptr_t)Node->Identifier)[Node->IdentifierLength] != 0 ||
            Node->DataLength > 65536u ||
            (Node->DataLength &&
             (!Node->ConfigurationData ||
              !Rc95RangeContains(Base, Size, Node->ConfigurationData,
                                 Node->DataLength))) ||
            (NodeAddress == Block->ConfigurationRoot &&
             (Node->Parent || Node->NextSibling)))
            return 0;
        ChildAddress = Node->FirstChild;
        while (ChildAddress)
        {
            const RC95LDR_RC95_CONFIG_NODE *Child;

            if (StackCount == RC95LDR_RC95_CONFIG_COMPONENT_MAX ||
                !Rc95RangeContains(Base, Size, ChildAddress, sizeof(*Child)))
                return 0;
            Child = (const RC95LDR_RC95_CONFIG_NODE *)ChildAddress;
            if (Child->Parent != NodeAddress)
                return 0;
            Rc95PendingConfigurationNodes[StackCount++] = ChildAddress;
            ChildAddress = Child->NextSibling;
        }
    }
    Rc95SeenConfigurationCount = SeenCount;
    return SeenCount != 0;
}

/* The native IA-32 HAL discovers ACPI through the ARC adapter node.
 * Check it after the bounds/cycle validation, before translating pointers. */
static int
Rc95ValidateI386UefiAcpi(const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block)
{
    uint32_t i, Found = 0;
    for (i = 0; i < Rc95SeenConfigurationCount; ++i)
    {
        const RC95LDR_RC95_CONFIG_NODE *Node =
            (const void *)Rc95SeenConfigurationNodes[i];
        const char *Id = (const void *)(uintptr_t)Node->Identifier;
        const uint8_t *Data = (const void *)(uintptr_t)Node->ConfigurationData;
        uint64_t RootAddress, Count;
        uint32_t PayloadSize;
        /* ARC AdapterClass / MultiFunctionAdapter (ABI values 3 / 12). */
        if (Node->Class != 3u || Node->Type != 12u)
            continue;
        if (Node->IdentifierLength == 3u && !memcmp(Id, "APM", 3))
            return 0;
        if (Node->IdentifierLength != 9u || memcmp(Id, "ACPI BIOS", 9))
            continue;
        if (Found || Node->Parent != Block->ConfigurationRoot ||
            Node->DataLength < 64u || Data[8] != 5u)
            return 0;
        /* IA-32 CM_PARTIAL_RESOURCE_LIST (24 bytes), ACPI header (16),
         * then one or more 24-byte firmware memory descriptors. */
        memcpy(&PayloadSize, Data + 12, sizeof(PayloadSize));
        memcpy(&RootAddress, Data + 24, sizeof(RootAddress));
        memcpy(&Count, Data + 32, sizeof(Count));
        if (!RootAddress || !Count || PayloadSize != Node->DataLength - 24u ||
            (PayloadSize - 16u) % 24u ||
            Count != (PayloadSize - 16u) / 24u)
            return 0;
        Found = 1;
    }
    return Found != 0;
}

static int
Rc95ValidateNls(const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block)
{
    uintptr_t Base = Block->NlsData;
    size_t Size = (size_t)Block->NlsDataSize;
    const RC95LDR_RC95_NLS_DATA_BLOCK *Nls;
    uintptr_t Data[3];
    uint32_t DataSize[3];
    size_t i;

    if (!Size || Block->NlsDataSize > SIZE_MAX ||
        !Rc95RangeContains(Base, Size, Base, sizeof(*Nls)))
        return 0;
    Nls = (const RC95LDR_RC95_NLS_DATA_BLOCK *)Base;
    Data[0] = Nls->AnsiCodePageData;
    Data[1] = Nls->OemCodePageData;
    Data[2] = Nls->UnicodeCodePageData;
    DataSize[0] = Block->NlsAnsiDataSize;
    DataSize[1] = Block->NlsOemDataSize;
    DataSize[2] = Block->NlsUnicodeDataSize;
    for (i = 0; i < 3; ++i)
        if (!DataSize[i] || Data[i] < Base + sizeof(*Nls) ||
            !Rc95RangeContains(Base, Size, Data[i], DataSize[i]))
            return 0;
    if (Data[0] + DataSize[0] > Data[1] ||
        Data[1] + DataSize[1] > Data[2])
        return 0;
    return 1;
}

static int
Rc95ValidateArcDiskInformation(const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block)
{
    uintptr_t Base = Block->ArcDiskInformation;
    size_t Size = (size_t)Block->ArcDiskInformationSize;
    const RC95LDR_RC95_ARC_DISK_INFORMATION *Information;
    uint32_t Count = 0;
    uintptr_t HeadAddress, Current, Previous;

    if (!Size || Block->ArcDiskInformationSize > SIZE_MAX ||
        !Rc95RangeContains(Base, Size, Base, sizeof(*Information)))
        return 0;
    Information = (const RC95LDR_RC95_ARC_DISK_INFORMATION *)Base;
    HeadAddress = (uintptr_t)&Information->DiskSignatureListHead;
    Current = Information->DiskSignatureListHead.Flink;
    Previous = HeadAddress;
    while (Current != HeadAddress)
    {
        const RC95LDR_RC95_ARC_DISK_SIGNATURE *Disk;
        uintptr_t NodeAddress;
        uintptr_t Name;
        size_t NameSize;

        if (Count == RC95LDR_RC95_ARC_DISK_MAX ||
            Current < offsetof(RC95LDR_RC95_ARC_DISK_SIGNATURE, ListEntry) ||
            Current < Base)
            return 0;
        NodeAddress = Current -
            offsetof(RC95LDR_RC95_ARC_DISK_SIGNATURE, ListEntry);
        if (!Rc95RangeContains(Base, Size, NodeAddress, sizeof(*Disk)))
            return 0;
        Disk = (const RC95LDR_RC95_ARC_DISK_SIGNATURE *)NodeAddress;
        if (Disk->ListEntry.Blink != Previous)
            return 0;
        if (Previous != HeadAddress &&
            ((const RC95LDR_RC95_LIST_ENTRY *)Previous)->Flink != Current)
            return 0;
        Name = Disk->ArcName;
        if (!Name || !Rc95RangeContains(Base, Size, Name, 1))
            return 0;
        NameSize = (Base + Size) - Name;
        if (NameSize > 32768u)
            NameSize = 32768u;
        if (!memchr((const void *)Name, 0, NameSize))
            return 0;
        ++Count;
        Previous = Current;
        Current = Disk->ListEntry.Flink;
    }
    if (Information->DiskSignatureListHead.Blink != Previous)
        return 0;
    if (Count &&
        ((const RC95LDR_RC95_LIST_ENTRY *)Previous)->Flink != HeadAddress)
        return 0;
    if (!Count && Information->DiskSignatureListHead.Blink != HeadAddress)
        return 0;
    return 1;
}

static uint64_t
Rc95BootBias(void)
{
    return sizeof(void *) == 4u ? RC95LDR_RC95_I386_BOOT_BASE :
                                  RC95LDR_RC95_AMD64_BOOT_BASE;
}

static uint64_t
Rc95BootLimit(void)
{
    return sizeof(void *) == 4u ? RC95LDR_RC95_I386_BOOT_LIMIT :
                                  RC95LDR_RC95_AMD64_BOOT_LIMIT;
}

static uint64_t
Rc95BlockPhysical(const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block, uintptr_t Address)
{
    if (Block->Flags & RC95LDR_RC95_LOADER_BLOCK_HIGH_HALF) {
        if (Address < Rc95BootBias() ||
            Address - Rc95BootBias() >= Rc95BootLimit())
            return 0;
        return Address - Rc95BootBias();
    }
    return (uint64_t)Address;
}

static int
Rc95ValidateModule(const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block,
                   uintptr_t NodeAddress)
{
    const RC95LDR_RC95_MODULE_ENTRY *Module =
        (const RC95LDR_RC95_MODULE_ENTRY *)NodeAddress;
    uint64_t ImageEnd;
    uint32_t KnownFlags = RC95LDR_RC95_MODULE_BOOT_DRIVER |
                          RC95LDR_RC95_MODULE_KERNEL |
                          RC95LDR_RC95_MODULE_HAL |
                          RC95LDR_RC95_MODULE_RESOURCE;

    if (!Module->ImageBase || !Module->ImageSize ||
        Module->ImageBase > UINTPTR_MAX - Module->ImageSize ||
        !Module->PhysicalBase || Module->PhysicalSize < Module->ImageSize ||
        Module->PhysicalBase > UINTPTR_MAX - Module->PhysicalSize ||
        (Module->Attributes & ~KnownFlags) ||
        (Module->EntryPoint &&
         (Module->EntryPoint < Module->ImageBase ||
          Module->EntryPoint >= Module->ImageBase + Module->ImageSize)) ||
        ((Module->Attributes & (RC95LDR_RC95_MODULE_KERNEL |
                               RC95LDR_RC95_MODULE_HAL)) &&
         !Module->EntryPoint) ||
        !Rc95UnicodeStringValid((uintptr_t)Block, Block->Size,
                                &Module->FullImagePath, 1) ||
        !Rc95UnicodeStringValid((uintptr_t)Block, Block->Size,
                                &Module->BaseImageName, 1))
        return 0;
    if ((Block->Flags & RC95LDR_RC95_LOADER_BLOCK_HIGH_HALF) &&
        (Module->PhysicalBase >= Rc95BootLimit() ||
         Module->PhysicalSize > Rc95BootLimit() - Module->PhysicalBase ||
         Module->ImageBase != Rc95BootBias() + Module->PhysicalBase))
        return 0;
    ImageEnd = (uint64_t)Module->PhysicalBase +
               (uint64_t)Module->PhysicalSize;
    return ImageEnd > Module->PhysicalBase;
}

/* The outer block retains physical firmware addresses; the Vista tail
 * exposes a virtual runtime pointer only when the runtime flag is set.
 * The caller has already validated the firmware-map ownership and extent. */
static int
Rc95ExpectedNt6Firmware(const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block,
                       RC95LDR_RC95_NT6_FIRMWARE_INFORMATION *Info)
{
    uint64_t Runtime;
    memset(Info, 0, sizeof(*Info));
    if (!Block->FirmwareIsUefi) return 1;
    Info->FirmwareFlags = 1;
    Info->Efi.FirmwareVersion = Block->FirmwareVersion;
    Info->Efi.SetVirtualAddressMapStatus = RC95LDR_RC95_NT6_RUNTIME_UNAVAILABLE;
    if (!(Block->Flags & (RC95LDR_RC95_LOADER_BLOCK_I386_EFI_RUNTIME |
                          RC95LDR_RC95_LOADER_BLOCK_AMD64_EFI_RUNTIME)))
        return 1;
    if (!Block->FirmwareMap || !Rc95EfiMapSizeValid(Block->FirmwareMapSize,
                                                  Block->FirmwareMapDescriptorSize))
        return 0;
    Runtime = Rc95EfiResolveRuntimeEx((const void *)(uintptr_t)
        (Block->FirmwareMap + ((Block->Flags & RC95LDR_RC95_LOADER_BLOCK_HIGH_HALF) ?
            Rc95BootBias() : 0)), Block->FirmwareMapSize, Block->FirmwareMapDescriptorSize,
        Block->FirmwareServices, Block->Architecture == 2u ?
        RC95_EFI_AMD64_RUNTIME_MIN_SIZE : RC95_EFI_RUNTIME_MIN_SIZE,
        0, 0, Block->Architecture == 2u);
    if (!Runtime || Runtime > UINTPTR_MAX) return 0;
    Info->Efi.VirtualEfiRuntimeServices = (uintptr_t)Runtime;
    Info->Efi.SetVirtualAddressMapStatus = 0;
    return 1;
}

int
Rc95LdrRc95UpdateNt6Firmware(RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block,
                             size_t AvailableSize)
{
    RC95LDR_RC95_NT6_LOADER_BLOCK *Vista;
    RC95LDR_RC95_NT6_FIRMWARE_INFORMATION Info;
    if (!Block || AvailableSize < sizeof(*Block) ||
        Block->Signature != RC95LDR_RC95_LOADER_BLOCK_SIGNATURE ||
        Block->AbiVersion != RC95LDR_RC95_LOADER_BLOCK_VERSION ||
        Block->Size > AvailableSize || Block->Size < sizeof(*Block) ||
        (Block->Flags & RC95LDR_RC95_LOADER_BLOCK_HIGH_HALF))
        return 0;
    if (!(Block->Flags & RC95LDR_RC95_LOADER_BLOCK_NT6_PAYLOAD)) return 1;
    if (Block->KernelLoaderBlockSize < sizeof(*Vista) ||
        !Rc95RangeContains((uintptr_t)Block, Block->Size, Block->KernelLoaderBlock,
                          Block->KernelLoaderBlockSize) ||
        !Rc95ExpectedNt6Firmware(Block, &Info))
        return 0;
    Vista = (void *)(uintptr_t)Block->KernelLoaderBlock;
    memcpy(&Vista->FirmwareInformation, &Info, sizeof(Info));
    return 1;
}

static int
Rc95ValidateNt6Payload(const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block,
                       uintptr_t Base, size_t *Size)
{
    const RC95LDR_RC95_NT6_LOADER_BLOCK *Vista = (const void *)Base;
    RC95LDR_RC95_NT6_LOADER_EXTENSION Expected;
    RC95LDR_RC95_NT6_FIRMWARE_INFORMATION Firmware;
    uintptr_t Extension, Data;
    size_t AcpiSpan, SmbiosSpan, DbSpan, PerfSpan, HeadlessSpan;
    uintptr_t Aux;
    if (*Size < sizeof(*Vista) + sizeof(Expected)) return 0;
    Extension = Base + *Size - sizeof(Expected);
    if ((Extension & 7u) ||
        Vista->Prefix.Extension != Extension ||
        Extension < Base + sizeof(*Vista) ||
        !Rc95ExpectedNt6Firmware(Block, &Firmware) ||
        memcmp(&Vista->FirmwareInformation, &Firmware, sizeof(Firmware)))
        return 0;
    if (Block->Nt6AcpiTableSize > RC95LDR_NT6_ACPI_MAX ||
        Block->Nt6SmbiosTableSize > RC95LDR_NT6_SMBIOS_MAX ||
        Block->Nt6DriverDbSize > RC95LDR_NT6_DRIVER_DB_MAX ||
        (Block->Nt6AuxFlags & ~(RC95LDR_NT6_AUX_PERFORMANCE | RC95LDR_NT6_AUX_HEADLESS)) ||
        !Rc95BootIdentifierValid(Block->Nt6BootIdentifier))
        return 0;
    AcpiSpan = Rc95FirmwareAlign(Block->Nt6AcpiTableSize);
    SmbiosSpan = Block->Nt6SmbiosTableSize ?
        Rc95FirmwareAlign(RC95LDR_NT6_SMBIOS_TABLE_OFFSET + Block->Nt6SmbiosTableSize) : 0;
    DbSpan = Rc95FirmwareAlign(Block->Nt6DriverDbSize);
    PerfSpan = (Block->Nt6AuxFlags & RC95LDR_NT6_AUX_PERFORMANCE) ?
        Rc95FirmwareAlign(sizeof(RC95LDR_NT6_PERFORMANCE)) : 0;
    HeadlessSpan = (Block->Nt6AuxFlags & RC95LDR_NT6_AUX_HEADLESS) ?
        Rc95FirmwareAlign(sizeof(RC95LDR_NT6_HEADLESS)) : 0;
    if (AcpiSpan + SmbiosSpan + DbSpan + PerfSpan + HeadlessSpan >
        Extension - Base - sizeof(*Vista)) return 0;
    Data = Extension - AcpiSpan - SmbiosSpan - DbSpan - PerfSpan - HeadlessSpan;
    memset(&Expected, 0, sizeof(Expected));
    if (AcpiSpan) {
        if (!Rc95ValidAcpiRoot((const void *)Data, Block->Nt6AcpiTableSize)) return 0;
        Expected.AcpiTable = Data;
        Expected.AcpiTableSize = Block->Nt6AcpiTableSize;
    }
    if (SmbiosSpan) {
        const uint8_t *Eps = (const void *)(Data + AcpiSpan);
        const uint8_t *Table = Eps + RC95LDR_NT6_SMBIOS_TABLE_OFFSET;
        uint8_t Canonical[RC95LDR_NT6_SMBIOS_TABLE_OFFSET];
        if (!Rc95BuildSmbiosEps(Canonical, Table, Block->Nt6SmbiosTableSize,
                Rc95BlockPhysical(Block, (uintptr_t)Table), Eps[6], Eps[7]) ||
            memcmp(Eps, Canonical, sizeof(Canonical))) return 0;
        Expected.SMBiosEPSHeader = (uintptr_t)Eps;
    }
    Aux = Data + AcpiSpan + SmbiosSpan;
    if (DbSpan) {
        if (!Rc95DriverDatabaseValid((const void *)Aux, Block->Nt6DriverDbSize)) return 0;
        Expected.DrvDBImage = Aux;
        Expected.DrvDBSize = Block->Nt6DriverDbSize;
        Aux += DbSpan;
    }
    if (PerfSpan) {
        RC95LDR_NT6_PERFORMANCE Perf;
        memcpy(&Perf, (const void *)Aux, sizeof(Perf));
        if (!Rc95PerformanceValid(&Perf)) return 0;
        Expected.LoaderPerformanceData = Aux;
        Aux += PerfSpan;
    }
    if (HeadlessSpan) {
        RC95LDR_NT6_HEADLESS Headless;
        memcpy(&Headless, (const void *)Aux, sizeof(Headless));
        if (Block->FirmwareIsUefi || !Rc95HeadlessValid(&Headless)) return 0;
        Expected.HeadlessLoaderBlock = Aux;
    }
    memcpy(Expected.BootIdentifier, Block->Nt6BootIdentifier, 16);
    Expected.Size = sizeof(Expected);
    Expected.MajorVersion = 6;
    Expected.BootFlags = RC95LDR_RC95_NT6_BOOT_VIA_WINLOAD;
    Expected.FirmwareDescriptorListHead.Flink = Expected.FirmwareDescriptorListHead.Blink =
        Extension + offsetof(RC95LDR_RC95_NT6_LOADER_EXTENSION, FirmwareDescriptorListHead);
    Expected.BootApplicationPersistentData.Flink = Expected.BootApplicationPersistentData.Blink =
        Extension + offsetof(RC95LDR_RC95_NT6_LOADER_EXTENSION, BootApplicationPersistentData);
    if (memcmp((const void *)Extension, &Expected, sizeof(Expected))) return 0;
    /* List/string validation must not allow nodes within the extension. */
    *Size = Data - Base;
    return 1;
}

static int
Rc95ValidateKernelPayload(const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block,
                          const uintptr_t *Modules,
                          const uintptr_t *MemoryRanges,
                          const uintptr_t *BootDrivers)
{
    uintptr_t Base = Block->KernelLoaderBlock;
    size_t Size = Block->KernelLoaderBlockSize;
    const RC95LDR_RC95_KERNEL_LOADER_BLOCK *KernelBlock;
    uint32_t i;
    static const uint8_t ZeroId[16];

    if (!Size || Size > Block->Size ||
        !Rc95RangeContains((uintptr_t)Block, Block->Size, Base, Size) ||
        Size < sizeof(*KernelBlock))
        return 0;
    KernelBlock = (const RC95LDR_RC95_KERNEL_LOADER_BLOCK *)Base;
    if (KernelBlock->RegistryLength != Block->RegistryLength ||
        KernelBlock->RegistryBase != Block->SystemHive ||
        KernelBlock->ConfigurationRoot != Block->ConfigurationRoot ||
        KernelBlock->NlsData != Block->NlsData ||
        KernelBlock->ArcDiskInformation != Block->ArcDiskInformation ||
        ((Block->Flags & RC95LDR_RC95_LOADER_BLOCK_NT6_PAYLOAD) ?
         !Rc95ValidateNt6Payload(Block, Base, &Size) :
         (KernelBlock->Extension != 0 || Block->Nt6AcpiTableSize || Block->Nt6SmbiosTableSize ||
          Block->Nt6AuxFlags || Block->Nt6DriverDbSize ||
          memcmp(Block->Nt6BootIdentifier, ZeroId, 16))) ||
        !Rc95AnsiStringValid(Base, Size, KernelBlock->ArcBootDeviceName) ||
        !Rc95AnsiStringValid(Base, Size, KernelBlock->ArcHalDeviceName) ||
        !Rc95AnsiStringValid(Base, Size, KernelBlock->NtBootPathName) ||
        !Rc95AnsiStringValid(Base, Size, KernelBlock->NtHalPathName) ||
        !Rc95AnsiStringValid(Base, Size, KernelBlock->LoadOptions))
        return 0;
    if ((Block->Architecture == 1u &&
         KernelBlock->I386.MachineType != Block->MachineType) ||
        (Block->Architecture == 2u &&
         KernelBlock->I386.MachineType != 0u))
        return 0;
    if (!Rc95ListNodes(Base, Size, &KernelBlock->LoadOrderListHead,
                       sizeof(RC95LDR_RC95_KERNEL_LDR_ENTRY),
                       offsetof(RC95LDR_RC95_KERNEL_LDR_ENTRY,
                                InLoadOrderLinks),
                       Block->ModuleCount, RC95LDR_RC95_MODULE_MAX,
                       Rc95KernelModules) ||
        !Rc95ListNodes(Base, Size, &KernelBlock->MemoryDescriptorListHead,
                       sizeof(RC95LDR_RC95_MEMORY_DESCRIPTOR),
                       offsetof(RC95LDR_RC95_MEMORY_DESCRIPTOR, ListEntry),
                       Block->MemoryRangeCount,
                       RC95LDR_RC95_MEMORY_MAX_RANGES,
                       Rc95KernelMemoryRanges) ||
        !Rc95ListNodes(Base, Size, &KernelBlock->BootDriverListHead,
                       sizeof(RC95LDR_RC95_BOOT_DRIVER_ENTRY),
                       offsetof(RC95LDR_RC95_BOOT_DRIVER_ENTRY, Link),
                       Block->BootDriverCount, RC95LDR_RC95_BOOT_DRIVER_MAX,
                       Rc95KernelBootDrivers))
        return 0;

    for (i = 0; i < Block->ModuleCount; ++i)
    {
        const RC95LDR_RC95_MODULE_ENTRY *Module =
            (const RC95LDR_RC95_MODULE_ENTRY *)Modules[i];
        const RC95LDR_RC95_KERNEL_LDR_ENTRY *KernelModule =
            (const RC95LDR_RC95_KERNEL_LDR_ENTRY *)Rc95KernelModules[i];

        if (KernelModule->DllBase != Module->ImageBase ||
            KernelModule->EntryPoint != Module->EntryPoint ||
            KernelModule->SizeOfImage != Module->ImageSize ||
            !Rc95UnicodeStringValid(Base, Size, &KernelModule->FullDllName, 1) ||
            !Rc95UnicodeStringValid(Base, Size, &KernelModule->BaseDllName, 1))
            return 0;
    }
    for (i = 0; i < Block->MemoryRangeCount; ++i)
    {
        const RC95LDR_RC95_MEMORY_DESCRIPTOR *Range =
            (const RC95LDR_RC95_MEMORY_DESCRIPTOR *)MemoryRanges[i];
        const RC95LDR_RC95_MEMORY_DESCRIPTOR *KernelRange =
            (const RC95LDR_RC95_MEMORY_DESCRIPTOR *)Rc95KernelMemoryRanges[i];

        if (KernelRange->MemoryType != Range->MemoryType ||
            KernelRange->BasePage != Range->BasePage ||
            KernelRange->PageCount != Range->PageCount)
            return 0;
    }
    for (i = 0; i < Block->BootDriverCount; ++i)
    {
        const RC95LDR_RC95_BOOT_DRIVER_ENTRY *Driver =
            (const RC95LDR_RC95_BOOT_DRIVER_ENTRY *)BootDrivers[i];
        const RC95LDR_RC95_BOOT_DRIVER_ENTRY *KernelDriver =
            (const RC95LDR_RC95_BOOT_DRIVER_ENTRY *)Rc95KernelBootDrivers[i];
        uint32_t j;
        int Found = 0;

        if (!KernelDriver->ModuleEntry ||
            !Rc95UnicodeStringValid(Base, Size, &KernelDriver->FilePath, 1) ||
            !Rc95UnicodeStringValid(Base, Size, &KernelDriver->RegistryPath, 0) ||
            !Rc95UnicodeStringValid((uintptr_t)Block, Block->Size,
                                    &Driver->FilePath, 1) ||
            !Rc95UnicodeStringValid((uintptr_t)Block, Block->Size,
                                    &Driver->RegistryPath, 0))
            return 0;
        for (j = 0; j < Block->ModuleCount; ++j)
        {
            const RC95LDR_RC95_MODULE_ENTRY *Module =
                (const RC95LDR_RC95_MODULE_ENTRY *)Modules[j];
            if (Driver->ModuleEntry == Modules[j] &&
                (Module->Attributes & RC95LDR_RC95_MODULE_BOOT_DRIVER) &&
                KernelDriver->ModuleEntry == Rc95KernelModules[j])
            {
                Found = 1;
                break;
            }
        }
        if (!Found)
            return 0;
    }
    return 1;
}

uint32_t
Rc95LdrValidateRc95NativeLoaderBlockDetail(const void *Buffer,
                                     size_t AvailableSize,
                                     const void **KernelLoaderBlock)
{
    const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block =
        (const RC95LDR_RC95_NATIVE_LOADER_BLOCK *)Buffer;
    uint32_t i, KernelCount = 0, HalCount = 0;

    if (KernelLoaderBlock)
        *KernelLoaderBlock = NULL;
    if (!Buffer || !KernelLoaderBlock ||
        ((uintptr_t)Buffer & (sizeof(void *) - 1u)) ||
        AvailableSize < sizeof(*Block))
        return RC95LDR_RC95_VALIDATION_INPUT;
    if (Block->Signature != RC95LDR_RC95_LOADER_BLOCK_SIGNATURE ||
        Block->AbiVersion != RC95LDR_RC95_LOADER_BLOCK_VERSION ||
        (Block->Flags & ~(RC95LDR_RC95_LOADER_BLOCK_HIGH_HALF |
                          RC95LDR_RC95_LOADER_BLOCK_BIOS_TEXT_TRACE |
                          RC95LDR_RC95_LOADER_BLOCK_I386_PAE |
                          RC95LDR_RC95_LOADER_BLOCK_I386_EFI_RUNTIME |
                          RC95LDR_RC95_LOADER_BLOCK_AMD64_EFI_RUNTIME |
                          RC95LDR_RC95_LOADER_BLOCK_NT6_PAYLOAD)) ||
        ((Block->Flags & RC95LDR_RC95_LOADER_BLOCK_I386_EFI_RUNTIME) &&
         (Block->Architecture != 1u || !Block->FirmwareIsUefi)) ||
        ((Block->Flags & RC95LDR_RC95_LOADER_BLOCK_AMD64_EFI_RUNTIME) &&
         (Block->Architecture != 2u || !Block->FirmwareIsUefi)) ||
        ((Block->Flags & RC95LDR_RC95_LOADER_BLOCK_I386_PAE) &&
         Block->Architecture != 1u) ||
        ((Block->Flags & RC95LDR_RC95_LOADER_BLOCK_BIOS_TEXT_TRACE) &&
         (Block->Architecture != 2u || Block->FirmwareIsUefi)) ||
        Block->Reserved || Block->Reserved2 ||
        Block->Reserved3 ||
        Block->Size < sizeof(*Block) ||
        Block->Size > AvailableSize ||
        Block->Size > RC95LDR_RC95_LOADER_BLOCK_MAX_SIZE ||
        Block->ModuleCount == 0 ||
        Block->ModuleCount > RC95LDR_RC95_MODULE_MAX ||
        Block->MemoryRangeCount == 0 ||
        Block->MemoryRangeCount > RC95LDR_RC95_MEMORY_MAX_RANGES ||
        Block->BootDriverCount > RC95LDR_RC95_BOOT_DRIVER_MAX ||
        !Block->RegistryLength ||
        Block->SystemHiveAllocationSize < Block->RegistryLength ||
        Block->SystemHiveAllocationSize > SIZE_MAX ||
        !Block->SystemHive ||
        !Block->ConfigurationRootBase ||
        !Block->ConfigurationRootSize ||
        Block->ConfigurationRootSize > SIZE_MAX ||
        !Block->NlsData || !Block->NlsDataSize ||
        Block->NlsDataSize > SIZE_MAX ||
        !Block->NlsAnsiDataSize || !Block->NlsOemDataSize ||
        !Block->NlsUnicodeDataSize ||
        !Block->ArcDiskInformation || !Block->ArcDiskInformationSize ||
        Block->ArcDiskInformationSize > SIZE_MAX ||
        Block->Architecture < 1u || Block->Architecture > 2u ||
        (Block->Architecture == 1u && sizeof(void *) != 4u) ||
        (Block->Architecture == 2u && sizeof(void *) != 8u))
        return RC95LDR_RC95_VALIDATION_HEADER;
    if ((Block->Architecture == 1u && Block->MachineType != 0x014cu) ||
        (Block->Architecture == 2u && Block->MachineType != 0x8664u))
        return RC95LDR_RC95_VALIDATION_MACHINE;
    if ((Block->Flags & RC95LDR_RC95_LOADER_BLOCK_HIGH_HALF) &&
        (!Rc95BlockPhysical(Block, (uintptr_t)Block) ||
         Block->Size > Rc95BootLimit() -
                       Rc95BlockPhysical(Block, (uintptr_t)Block)))
        return RC95LDR_RC95_VALIDATION_ALIAS;
    if (Block->FirmwareIsUefi > 1u)
        return RC95LDR_RC95_VALIDATION_FIRMWARE;
    if (Block->FirmwareIsUefi)
    {
        if (!Block->FirmwareSystemTable || !Block->FirmwareServices ||
            !Block->FirmwareMap || !Block->FirmwareMapSize ||
            Block->FirmwareMapDescriptorSize < 40u ||
            Block->FirmwareMapSize % Block->FirmwareMapDescriptorSize ||
            Block->FirmwareMap > UINTPTR_MAX - Block->FirmwareMapSize)
            return RC95LDR_RC95_VALIDATION_FIRMWARE;
    }
    else if (Block->FirmwareSystemTable || Block->FirmwareServices ||
             Block->FirmwareMap || Block->FirmwareMapSize ||
             Block->FirmwareMapDescriptorSize)
        return RC95LDR_RC95_VALIDATION_FIRMWARE;
    if (Block->SystemHiveAllocationSize >
            UINTPTR_MAX - (uintptr_t)Block->SystemHive ||
        Block->ConfigurationRootSize >
            UINTPTR_MAX - (uintptr_t)Block->ConfigurationRootBase ||
        Block->ConfigurationRoot < Block->ConfigurationRootBase ||
        Block->ConfigurationRoot >= Block->ConfigurationRootBase +
                                    Block->ConfigurationRootSize ||
        Block->NlsDataSize > UINTPTR_MAX - (uintptr_t)Block->NlsData ||
        Block->ArcDiskInformationSize >
            UINTPTR_MAX - (uintptr_t)Block->ArcDiskInformation)
        return RC95LDR_RC95_VALIDATION_EXTENTS;

    if (!Rc95ListNodes((uintptr_t)Block, Block->Size,
                       &Block->LoadOrderListHead,
                       sizeof(RC95LDR_RC95_MODULE_ENTRY),
                       offsetof(RC95LDR_RC95_MODULE_ENTRY, LoadOrderLinks),
                       Block->ModuleCount, RC95LDR_RC95_MODULE_MAX,
                       Rc95OuterModules))
        return RC95LDR_RC95_VALIDATION_MODULE_LIST;
    if (!Rc95ListNodes((uintptr_t)Block, Block->Size,
                       &Block->MemoryDescriptorListHead,
                       sizeof(RC95LDR_RC95_MEMORY_DESCRIPTOR),
                       offsetof(RC95LDR_RC95_MEMORY_DESCRIPTOR, ListEntry),
                       Block->MemoryRangeCount,
                       RC95LDR_RC95_MEMORY_MAX_RANGES,
                       Rc95OuterMemoryRanges))
        return RC95LDR_RC95_VALIDATION_MEMORY_LIST;
    if (!Rc95ListNodes((uintptr_t)Block, Block->Size,
                       &Block->BootDriverListHead,
                       sizeof(RC95LDR_RC95_BOOT_DRIVER_ENTRY),
                       offsetof(RC95LDR_RC95_BOOT_DRIVER_ENTRY, Link),
                       Block->BootDriverCount, RC95LDR_RC95_BOOT_DRIVER_MAX,
                       Rc95OuterBootDrivers))
        return RC95LDR_RC95_VALIDATION_DRIVER_LIST;
    if (!Rc95Utf16StringValid((uintptr_t)Block, Block->Size, Block->BootDevice) ||
        !Rc95Utf16StringValid((uintptr_t)Block, Block->Size, Block->HalDevice) ||
        !Rc95Utf16StringValid((uintptr_t)Block, Block->Size, Block->SystemRoot) ||
        !Rc95Utf16StringValid((uintptr_t)Block, Block->Size, Block->LoadOptions) ||
        !Rc95Utf16StringValid((uintptr_t)Block, Block->Size, Block->NtHalPath))
        return RC95LDR_RC95_VALIDATION_PATHS;

    for (i = 0; i < Block->ModuleCount; ++i)
    {
        const RC95LDR_RC95_MODULE_ENTRY *Module =
            (const RC95LDR_RC95_MODULE_ENTRY *)Rc95OuterModules[i];

        if (!Rc95ValidateModule(Block, Rc95OuterModules[i]))
            return RC95LDR_RC95_VALIDATION_MODULE | ((i + 1u) << 16);
        if (Module->Attributes & RC95LDR_RC95_MODULE_KERNEL)
        {
            if (Block->KernelBase != Module->ImageBase ||
                Block->KernelEntry != Module->EntryPoint)
                return RC95LDR_RC95_VALIDATION_KERNEL_HAL | ((i + 1u) << 16);
            ++KernelCount;
        }
        if (Module->Attributes & RC95LDR_RC95_MODULE_HAL)
        {
            if (Block->HalBase != Module->ImageBase)
                return RC95LDR_RC95_VALIDATION_KERNEL_HAL | ((i + 1u) << 16);
            ++HalCount;
        }
    }
    if (KernelCount != 1u || HalCount != 1u)
        return RC95LDR_RC95_VALIDATION_KERNEL_HAL;

    for (i = 0; i < Block->MemoryRangeCount; ++i)
    {
        const RC95LDR_RC95_MEMORY_DESCRIPTOR *Range =
            (const RC95LDR_RC95_MEMORY_DESCRIPTOR *)Rc95OuterMemoryRanges[i];

        if (!Range->PageCount ||
            Range->MemoryType >= RC95LDR_RC95_MEMORY_MAX_TYPE ||
            Range->BasePage > UINTPTR_MAX - Range->PageCount ||
            ((Block->Flags & RC95LDR_RC95_LOADER_BLOCK_I386_PAE) &&
             (uint64_t)Range->BasePage + Range->PageCount >
                 (RC95LDR_RC95_I386_PAE_MEMORY_LIMIT >> RC95LDR_PAGE_SHIFT)))
            return RC95LDR_RC95_VALIDATION_MEMORY | ((i + 1u) << 16);
    }
    if (!Rc95PhysicalRangeMapped(
            Rc95OuterMemoryRanges, Block->MemoryRangeCount,
            Rc95BlockPhysical(Block, Block->SystemHive), Block->SystemHiveAllocationSize,
            RC95LDR_RC95_MEMORY_REGISTRY_DATA))
        return RC95LDR_RC95_VALIDATION_REGISTRY;
    if (!Rc95PhysicalRangeMapped(
            Rc95OuterMemoryRanges, Block->MemoryRangeCount,
            Rc95BlockPhysical(Block, Block->ConfigurationRootBase), Block->ConfigurationRootSize, 0))
        return RC95LDR_RC95_VALIDATION_CONFIG_MEMORY;
    if (!Rc95PhysicalRangeMapped(
            Rc95OuterMemoryRanges, Block->MemoryRangeCount,
            Rc95BlockPhysical(Block, Block->NlsData), Block->NlsDataSize, 0))
        return RC95LDR_RC95_VALIDATION_NLS_MEMORY;
    if (!Rc95PhysicalRangeMapped(
            Rc95OuterMemoryRanges, Block->MemoryRangeCount,
            Rc95BlockPhysical(Block, Block->ArcDiskInformation), Block->ArcDiskInformationSize, 0))
        return RC95LDR_RC95_VALIDATION_ARC_MEMORY;
    if (Block->FirmwareIsUefi &&
        (!Rc95PhysicalRangeMapped(
             Rc95OuterMemoryRanges, Block->MemoryRangeCount,
             Block->FirmwareSystemTable, 1, 0) ||
         !Rc95PhysicalRangeMapped(
             Rc95OuterMemoryRanges, Block->MemoryRangeCount,
             Block->FirmwareServices, 1, 0) ||
         !Rc95PhysicalRangeMapped(
             Rc95OuterMemoryRanges, Block->MemoryRangeCount,
             Block->FirmwareMap, Block->FirmwareMapSize, 0)))
        return RC95LDR_RC95_VALIDATION_EFI_MEMORY;
    if (Block->Flags & (RC95LDR_RC95_LOADER_BLOCK_I386_EFI_RUNTIME |
                        RC95LDR_RC95_LOADER_BLOCK_AMD64_EFI_RUNTIME))
    {
        const uint8_t *Map;
        size_t Offset;
        int Amd64 = Block->Architecture == 2u;
        uint64_t Limit = Amd64 ? RC95LDR_RC95_AMD64_BOOT_LIMIT : RC95LDR_RC95_I386_BOOT_LIMIT;
        if (Block->FirmwareMap >= Limit ||
            Block->FirmwareMapSize > Limit - Block->FirmwareMap ||
            !Rc95EfiMapSizeValid(Block->FirmwareMapSize, Block->FirmwareMapDescriptorSize) ||
            !Rc95PhysicalRangeMapped(Rc95OuterMemoryRanges, Block->MemoryRangeCount,
                Block->FirmwareMap, Block->FirmwareMapSize, RC95LDR_RC95_MEMORY_DATA))
            return RC95LDR_RC95_VALIDATION_EFI_MEMORY;
        Map = (const void *)(uintptr_t)(Block->FirmwareMap +
            ((Block->Flags & RC95LDR_RC95_LOADER_BLOCK_HIGH_HALF) ? Rc95BootBias() : 0));
        for (Offset = 0; Offset < Block->FirmwareMapSize;
             Offset += Block->FirmwareMapDescriptorSize)
        {
            RC95_EFI_DESCRIPTOR D;
            uint64_t Bytes;
            Rc95EfiReadDescriptor(Map + Offset, &D);
            if (!(D.Attribute & RC95_EFI_RUNTIME)) continue;
            if (!Rc95EfiRuntimeExtentEx(&D, &Bytes, Amd64) || !D.Virtual ||
                D.Virtual != Rc95EfiRuntimeAddressEx(Map, Block->FirmwareMapSize,
                    Block->FirmwareMapDescriptorSize, &D, Amd64) ||
                !Rc95PhysicalRangeMapped(Rc95OuterMemoryRanges, Block->MemoryRangeCount,
                    D.Physical, Bytes, RC95LDR_RC95_MEMORY_FIRMWARE_PERMANENT))
                return RC95LDR_RC95_VALIDATION_EFI_MEMORY;
        }
        if (!Rc95EfiResolveRuntimeEx(Map, Block->FirmwareMapSize,
                Block->FirmwareMapDescriptorSize, Block->FirmwareServices,
                Amd64 ? RC95_EFI_AMD64_RUNTIME_MIN_SIZE : RC95_EFI_RUNTIME_MIN_SIZE,
                0, 0, Amd64))
            return RC95LDR_RC95_VALIDATION_EFI_MEMORY;
    }
    for (i = 0; i < Block->ModuleCount; ++i)
    {
        const RC95LDR_RC95_MODULE_ENTRY *Module =
            (const RC95LDR_RC95_MODULE_ENTRY *)Rc95OuterModules[i];
        if (!Rc95PhysicalRangeMapped(
                Rc95OuterMemoryRanges, Block->MemoryRangeCount,
                Module->PhysicalBase, Module->PhysicalSize, 0))
            return RC95LDR_RC95_VALIDATION_MODULE_MEMORY | ((i + 1u) << 16);
    }
    if (!Rc95ValidateConfigurationTree(Block) ||
        (Block->Architecture == 1u && Block->FirmwareIsUefi &&
         !Rc95ValidateI386UefiAcpi(Block)))
        return RC95LDR_RC95_VALIDATION_CONFIG_TREE;
    if (!Rc95ValidateNls(Block))
        return RC95LDR_RC95_VALIDATION_NLS;
    if (!Rc95ValidateArcDiskInformation(Block))
        return RC95LDR_RC95_VALIDATION_ARC;

    for (i = 0; i < Block->BootDriverCount; ++i)
    {
        const RC95LDR_RC95_BOOT_DRIVER_ENTRY *Driver =
                (const RC95LDR_RC95_BOOT_DRIVER_ENTRY *)Rc95OuterBootDrivers[i];
        uint32_t j;
        int Found = 0;

        if (!Rc95UnicodeStringValid((uintptr_t)Block, Block->Size,
                                    &Driver->FilePath, 1) ||
            !Rc95UnicodeStringValid((uintptr_t)Block, Block->Size,
                                    &Driver->RegistryPath, 0))
            return RC95LDR_RC95_VALIDATION_DRIVER | ((i + 1u) << 16);
        for (j = 0; j < Block->ModuleCount; ++j)
        {
            const RC95LDR_RC95_MODULE_ENTRY *Module =
                (const RC95LDR_RC95_MODULE_ENTRY *)Rc95OuterModules[j];
            if (Driver->ModuleEntry == Rc95OuterModules[j] &&
                (Module->Attributes & RC95LDR_RC95_MODULE_BOOT_DRIVER))
            {
                Found = 1;
                break;
            }
        }
        if (!Found)
            return RC95LDR_RC95_VALIDATION_DRIVER | ((i + 1u) << 16);
    }
    if (!Rc95ValidateKernelPayload(Block, Rc95OuterModules,
                                   Rc95OuterMemoryRanges,
                                   Rc95OuterBootDrivers))
        return RC95LDR_RC95_VALIDATION_KERNEL_BLOCK;

    *KernelLoaderBlock = (const void *)(uintptr_t)Block->KernelLoaderBlock;
    return 0;
}


int
Rc95LdrValidateRc95NativeLoaderBlock(const void *Buffer,
                                    size_t AvailableSize,
                                    const void **KernelLoaderBlock)
{
    return Rc95LdrValidateRc95NativeLoaderBlockDetail(
        Buffer, AvailableSize, KernelLoaderBlock) == 0;
}

/* The ordinary validator above has already enumerated and bounded every
 * list and configuration node. Translate only named pointer fields; never
 * transform PFNs, physical extents, raw registry contents, or module VAs. */
static RC95LDR_RC95_PTR
Rc95HighPointer(uint64_t Address)
{
    return Address ? (RC95LDR_RC95_PTR)(Rc95BootBias() + Address) : 0;
}

static void
Rc95HighList(RC95LDR_RC95_LIST_ENTRY *List)
{
    List->Flink = Rc95HighPointer(List->Flink);
    List->Blink = Rc95HighPointer(List->Blink);
}

static int
Rc95LowExtent(uint64_t Base, uint64_t Size)
{
    return Base && Size && Base < Rc95BootLimit() &&
           Size <= Rc95BootLimit() - Base;
}

static int
Rc95TranslateNativeLoaderBlock(void *Buffer, size_t AvailableSize,
                            uint32_t Architecture, uint64_t *KernelAlias, int Translate)
{
    RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block = Buffer;
    const void *ValidatedKernel;
    RC95LDR_RC95_KERNEL_LOADER_BLOCK *Kernel;
    RC95LDR_RC95_NLS_DATA_BLOCK *Nls;
    RC95LDR_RC95_ARC_DISK_INFORMATION *Arc;
    uintptr_t Link, Head;
    uint32_t i;

    if (!KernelAlias) return 0;
    *KernelAlias = 0;
    if ((sizeof(void *) == 4u ? Architecture != 1u : Architecture != 2u) ||
        !Rc95LowExtent((uintptr_t)Buffer, AvailableSize) ||
        !Rc95LdrValidateRc95NativeLoaderBlock(Buffer, AvailableSize, &ValidatedKernel) ||
        (Block->Flags & ~(RC95LDR_RC95_LOADER_BLOCK_BIOS_TEXT_TRACE |
                          RC95LDR_RC95_LOADER_BLOCK_I386_PAE |
                          RC95LDR_RC95_LOADER_BLOCK_I386_EFI_RUNTIME |
                          RC95LDR_RC95_LOADER_BLOCK_AMD64_EFI_RUNTIME |
                          RC95LDR_RC95_LOADER_BLOCK_NT6_PAYLOAD)) ||
        Block->Architecture != Architecture ||
        !Rc95LowExtent(Block->SystemHive, Block->SystemHiveAllocationSize) ||
        !Rc95LowExtent(Block->ConfigurationRootBase, Block->ConfigurationRootSize) ||
        !Rc95LowExtent(Block->NlsData, Block->NlsDataSize) ||
        !Rc95LowExtent(Block->ArcDiskInformation, Block->ArcDiskInformationSize))
        return 0;
    Kernel = (RC95LDR_RC95_KERNEL_LOADER_BLOCK *)(uintptr_t)ValidatedKernel;

    /* Preflight the extra NT fields that are zero or self-linked in the
       native builder. All failures precede the first mutation. */
    if (Kernel->KernelStack || Kernel->Prcb || Kernel->Process || Kernel->Thread ||
        Kernel->OemFontFile || Kernel->SetupLdrBlock ||
        Kernel->I386.CommonDataArea)
        return 0;
    for (i = 0; i < Block->ModuleCount; ++i) {
        const RC95LDR_RC95_MODULE_ENTRY *M = (const void *)Rc95OuterModules[i];
        const RC95LDR_RC95_KERNEL_LDR_ENTRY *K = (const void *)Rc95KernelModules[i];
        if (!Rc95LowExtent(M->PhysicalBase, M->PhysicalSize) ||
            M->ImageBase != Rc95BootBias() + M->PhysicalBase ||
            K->InMemoryOrderLinks.Flink != (uintptr_t)&K->InMemoryOrderLinks ||
            K->InMemoryOrderLinks.Blink != (uintptr_t)&K->InMemoryOrderLinks ||
            K->InInitializationOrderLinks.Flink != (uintptr_t)&K->InInitializationOrderLinks ||
            K->InInitializationOrderLinks.Blink != (uintptr_t)&K->InInitializationOrderLinks ||
            K->u1.HashLinks.Flink || K->u1.HashLinks.Blink || K->u2.LoadedImports ||
            K->EntryPointActivationContext || K->PatchInformation)
            return 0;
    }
    for (i = 0; i < Rc95SeenConfigurationCount; ++i) {
        const RC95LDR_RC95_CONFIG_NODE *Node = (const void *)Rc95SeenConfigurationNodes[i];
        if (!Node->DataLength && Node->ConfigurationData) return 0;
    }

    /* The same checks can be performed before ExitBootServices without
       changing even a single pointer in the loader graph. */
    if (!Translate)
        return 1;

#define HIGH(Field) ((Field) = Rc95HighPointer(Field))
    for (i = 0; i < Block->ModuleCount; ++i) {
        RC95LDR_RC95_MODULE_ENTRY *M = (void *)Rc95OuterModules[i];
        RC95LDR_RC95_KERNEL_LDR_ENTRY *K = (void *)Rc95KernelModules[i];
        Rc95HighList(&M->LoadOrderLinks);
        HIGH(M->FullImagePath.Buffer); HIGH(M->BaseImageName.Buffer);
        Rc95HighList(&K->InLoadOrderLinks);
        Rc95HighList(&K->InMemoryOrderLinks);
        Rc95HighList(&K->InInitializationOrderLinks);
        HIGH(K->FullDllName.Buffer); HIGH(K->BaseDllName.Buffer);
    }
    for (i = 0; i < Block->MemoryRangeCount; ++i) {
        RC95LDR_RC95_MEMORY_DESCRIPTOR *M = (void *)Rc95OuterMemoryRanges[i];
        RC95LDR_RC95_MEMORY_DESCRIPTOR *K = (void *)Rc95KernelMemoryRanges[i];
        Rc95HighList(&M->ListEntry); Rc95HighList(&K->ListEntry);
    }
    for (i = 0; i < Block->BootDriverCount; ++i) {
        RC95LDR_RC95_BOOT_DRIVER_ENTRY *M = (void *)Rc95OuterBootDrivers[i];
        RC95LDR_RC95_BOOT_DRIVER_ENTRY *K = (void *)Rc95KernelBootDrivers[i];
        Rc95HighList(&M->Link); Rc95HighList(&K->Link);
        HIGH(M->FilePath.Buffer); HIGH(M->RegistryPath.Buffer); HIGH(M->ModuleEntry);
        HIGH(K->FilePath.Buffer); HIGH(K->RegistryPath.Buffer); HIGH(K->ModuleEntry);
    }
    for (i = 0; i < Rc95SeenConfigurationCount; ++i) {
        RC95LDR_RC95_CONFIG_NODE *Node = (void *)Rc95SeenConfigurationNodes[i];
        HIGH(Node->Parent); HIGH(Node->FirstChild); HIGH(Node->NextSibling);
        HIGH(Node->Identifier); HIGH(Node->ConfigurationData);
    }
    Nls = (void *)(uintptr_t)Block->NlsData;
    HIGH(Nls->AnsiCodePageData); HIGH(Nls->OemCodePageData);
    HIGH(Nls->UnicodeCodePageData);
    Arc = (void *)(uintptr_t)Block->ArcDiskInformation;
    Head = (uintptr_t)&Arc->DiskSignatureListHead;
    Link = Arc->DiskSignatureListHead.Flink;
    while (Link != Head) {
        RC95LDR_RC95_ARC_DISK_SIGNATURE *Disk = (void *)(Link -
            offsetof(RC95LDR_RC95_ARC_DISK_SIGNATURE, ListEntry));
        Link = Disk->ListEntry.Flink;
        Rc95HighList(&Disk->ListEntry);
        HIGH(Disk->ArcName);
    }
    Rc95HighList(&Arc->DiskSignatureListHead);

    Rc95HighList(&Kernel->LoadOrderListHead);
    Rc95HighList(&Kernel->MemoryDescriptorListHead);
    Rc95HighList(&Kernel->BootDriverListHead);
    HIGH(Kernel->RegistryBase); HIGH(Kernel->ConfigurationRoot);
    HIGH(Kernel->ArcBootDeviceName); HIGH(Kernel->ArcHalDeviceName);
    HIGH(Kernel->NtBootPathName); HIGH(Kernel->NtHalPathName);
    HIGH(Kernel->LoadOptions); HIGH(Kernel->NlsData); HIGH(Kernel->ArcDiskInformation);
    if (Block->Flags & RC95LDR_RC95_LOADER_BLOCK_NT6_PAYLOAD) {
        RC95LDR_RC95_NT6_LOADER_EXTENSION *Ext = (void *)(uintptr_t)Kernel->Extension;
        Rc95HighList(&Ext->FirmwareDescriptorListHead);
        Rc95HighList(&Ext->BootApplicationPersistentData);
        HIGH(Ext->AcpiTable); HIGH(Ext->SMBiosEPSHeader);
        HIGH(Ext->DrvDBImage); HIGH(Ext->LoaderPerformanceData); HIGH(Ext->HeadlessLoaderBlock);
        /* Headless.PortAddress is an I/O port, not a kernel virtual address. */
        HIGH(Kernel->Extension);
        /* The EFI runtime pointer already belongs to its separate aperture. */
    }

    Rc95HighList(&Block->LoadOrderListHead);
    Rc95HighList(&Block->MemoryDescriptorListHead);
    Rc95HighList(&Block->BootDriverListHead);
    HIGH(Block->SystemHive); HIGH(Block->ConfigurationRoot);
    HIGH(Block->ConfigurationRootBase); HIGH(Block->NlsData); HIGH(Block->ArcDiskInformation);
    HIGH(Block->BootDevice); HIGH(Block->HalDevice); HIGH(Block->SystemRoot);
    HIGH(Block->LoadOptions); HIGH(Block->NtHalPath); HIGH(Block->KernelLoaderBlock);
#undef HIGH
    Block->Flags |= RC95LDR_RC95_LOADER_BLOCK_HIGH_HALF;
    *KernelAlias = Rc95HighPointer((uintptr_t)Block);
    return 1;
}


int
Rc95LdrTranslateRc95I386LoaderBlock(void *Buffer, size_t AvailableSize,
                                  uint64_t *KernelAlias)
{
    return Rc95TranslateNativeLoaderBlock(Buffer, AvailableSize, 1u, KernelAlias, 1);
}

int
Rc95LdrCanTranslateRc95I386LoaderBlock(void *Buffer, size_t AvailableSize)
{
    uint64_t UnusedAlias;
    return Rc95TranslateNativeLoaderBlock(Buffer, AvailableSize, 1u,
                                         &UnusedAlias, 0);
}

int
Rc95LdrTranslateRc95Amd64LoaderBlock(void *Buffer, size_t AvailableSize,
                                   uint64_t *KernelAlias)
{
    return Rc95TranslateNativeLoaderBlock(Buffer, AvailableSize, 2u, KernelAlias, 1);
}

int
Rc95LdrCanTranslateRc95Amd64LoaderBlock(void *Buffer, size_t AvailableSize)
{
    uint64_t UnusedAlias;
    return Rc95TranslateNativeLoaderBlock(Buffer, AvailableSize, 2u,
                                         &UnusedAlias, 0);
}
