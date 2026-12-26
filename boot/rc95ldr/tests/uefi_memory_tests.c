#include "rc95ldruefimemory.h"
#include <string.h>
#include <stdio.h>

static UINTN GetMapCalls;
static UINTN ExitCalls;
static UINTN LastExitKey;
static UINTN InvalidExitCount;
static EFI_STATUS ExitFailure;
static unsigned Exited, CallsAfterExit;

static EFI_STATUS EFIAPI
TestGetMemoryMap(UINTN *MemoryMapSize,
                 EFI_MEMORY_DESCRIPTOR *MemoryMap,
                 UINTN *MapKey,
                 UINTN *DescriptorSize,
                 UINT32 *DescriptorVersion)
{
    UINTN Required = sizeof(EFI_MEMORY_DESCRIPTOR);

    if (Exited) ++CallsAfterExit;
    ++GetMapCalls;
    if (!MemoryMapSize || !MapKey || !DescriptorSize ||
        !DescriptorVersion)
        return EFI_INVALID_PARAMETER;
    if (*MemoryMapSize < Required)
    {
        *MemoryMapSize = Required;
        return EFI_BUFFER_TOO_SMALL;
    }
    if (!MemoryMap)
        return EFI_INVALID_PARAMETER;

    memset(MemoryMap, 0, sizeof(*MemoryMap));
    MemoryMap->Type = 7u; /* EfiConventionalMemory. */
    MemoryMap->PhysicalStart = 0x100000;
    MemoryMap->NumberOfPages = 256;
    *MemoryMapSize = Required;
    *MapKey = GetMapCalls;
    *DescriptorSize = sizeof(EFI_MEMORY_DESCRIPTOR);
    *DescriptorVersion = EFI_MEMORY_DESCRIPTOR_VERSION;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI
TestExitBootServices(EFI_HANDLE ImageHandle, UINTN MapKey)
{
    (void)ImageHandle;
    if (Exited) ++CallsAfterExit;
    ++ExitCalls;
    if (ExitFailure != EFI_SUCCESS)
        return ExitFailure;
    if (InvalidExitCount)
    {
        --InvalidExitCount;
        return EFI_INVALID_PARAMETER;
    }
    LastExitKey = MapKey;
    Exited = 1;
    return EFI_SUCCESS;
}

static void
InitializeTables(EFI_SYSTEM_TABLE *SystemTable,
                 EFI_BOOT_SERVICES *BootServices)
{
    memset(SystemTable, 0, sizeof(*SystemTable));
    memset(BootServices, 0, sizeof(*BootServices));
    SystemTable->Hdr.Signature = EFI_SYSTEM_TABLE_SIGNATURE;
    SystemTable->Hdr.HeaderSize = sizeof(*SystemTable);
    SystemTable->BootServices = BootServices;
    BootServices->Hdr.Signature = EFI_BOOT_SERVICES_SIGNATURE;
    BootServices->Hdr.HeaderSize = sizeof(*BootServices);
    BootServices->GetMemoryMap = TestGetMemoryMap;
    BootServices->ExitBootServices = TestExitBootServices;
    Exited = CallsAfterExit = 0;
    GetMapCalls = 0;
    ExitCalls = 0;
    LastExitKey = 0;
    InvalidExitCount = 0;
    ExitFailure = EFI_SUCCESS;
}

static int
TestStaleMapKeyRetry(void)
{
    EFI_SYSTEM_TABLE SystemTable;
    EFI_BOOT_SERVICES BootServices;
    EFI_MEMORY_DESCRIPTOR MemoryMap[2];
    UINTN MapSize = 0, DescriptorSize = 0, MapKey = 0;
    UINT32 DescriptorVersion = 0;
    EFI_STATUS Status;

    InitializeTables(&SystemTable, &BootServices);
    InvalidExitCount = 1;
    Status = Rc95LdrUefiExitBootServices(&SystemTable,
        (EFI_HANDLE)(UINTN)1, MemoryMap, sizeof(MemoryMap),
        &MapSize, &DescriptorSize, &DescriptorVersion, &MapKey);

    return Status == EFI_SUCCESS &&
        Exited && !CallsAfterExit &&
        GetMapCalls == 2 && ExitCalls == 2 &&
        LastExitKey == 2 && MapKey == 2 &&
        MapSize == sizeof(EFI_MEMORY_DESCRIPTOR) &&
        DescriptorSize == sizeof(EFI_MEMORY_DESCRIPTOR) &&
        DescriptorVersion == EFI_MEMORY_DESCRIPTOR_VERSION &&
        MemoryMap[0].PhysicalStart == 0x100000;
}

static int
TestBufferTooSmallDoesNotExit(void)
{
    EFI_SYSTEM_TABLE SystemTable;
    EFI_BOOT_SERVICES BootServices;
    EFI_MEMORY_DESCRIPTOR MemoryMap;
    UINTN MapSize = 99, DescriptorSize = 99, MapKey = 99;
    UINT32 DescriptorVersion = 99;
    EFI_STATUS Status;
    int ExitAttempted = 1;

    InitializeTables(&SystemTable, &BootServices);
    Status = Rc95LdrUefiExitBootServicesEx(&SystemTable,
        (EFI_HANDLE)(UINTN)1, &MemoryMap, sizeof(MemoryMap) - 1u,
        &MapSize, &DescriptorSize, &DescriptorVersion, &MapKey, &ExitAttempted);

    return !ExitAttempted && Status == EFI_BUFFER_TOO_SMALL &&
        GetMapCalls == 1 && ExitCalls == 0 &&
        MapSize == sizeof(EFI_MEMORY_DESCRIPTOR) &&
        DescriptorSize == 0 && DescriptorVersion == 0 && MapKey == 0;
}

static int
TestRetryLimit(void)
{
    EFI_SYSTEM_TABLE SystemTable;
    EFI_BOOT_SERVICES BootServices;
    EFI_MEMORY_DESCRIPTOR MemoryMap[2];
    UINTN MapSize, DescriptorSize, MapKey;
    UINT32 DescriptorVersion;
    EFI_STATUS Status;

    InitializeTables(&SystemTable, &BootServices);
    InvalidExitCount = 32;
    Status = Rc95LdrUefiExitBootServices(&SystemTable,
        (EFI_HANDLE)(UINTN)1, MemoryMap, sizeof(MemoryMap),
        &MapSize, &DescriptorSize, &DescriptorVersion, &MapKey);

    return Status == EFI_ABORTED && GetMapCalls == 8 && ExitCalls == 8;
}

static int
TestNonKeyFailureIsNotRetried(void)
{
    EFI_SYSTEM_TABLE SystemTable;
    EFI_BOOT_SERVICES BootServices;
    EFI_MEMORY_DESCRIPTOR MemoryMap[2];
    UINTN MapSize, DescriptorSize, MapKey;
    UINT32 DescriptorVersion;
    EFI_STATUS Status;
    int ExitAttempted = 0;

    InitializeTables(&SystemTable, &BootServices);
    ExitFailure = EFI_DEVICE_ERROR;
    Status = Rc95LdrUefiExitBootServicesEx(&SystemTable,
        (EFI_HANDLE)(UINTN)1, MemoryMap, sizeof(MemoryMap),
        &MapSize, &DescriptorSize, &DescriptorVersion, &MapKey, &ExitAttempted);

    return Status == EFI_DEVICE_ERROR && GetMapCalls == 1 && ExitCalls == 1 && ExitAttempted;
}


/*
 * Problem: malformed firmware memory descriptors can otherwise reach the
 * irreversible ExitBootServices operation.
 * Why: a successful GetMemoryMap call does not guarantee valid metadata.
 * How: inject malformed descriptor information and assert no exit occurs.
 */
static unsigned InvalidDescriptorMode;
static EFI_STATUS GetMapFailure;
static EFI_STATUS EFIAPI
TestGetMalformedMemoryMap(UINTN *MemoryMapSize,
                          EFI_MEMORY_DESCRIPTOR *MemoryMap,
                          UINTN *MapKey,
                          UINTN *DescriptorSize,
                          UINT32 *DescriptorVersion)
{
    EFI_STATUS Status = TestGetMemoryMap(MemoryMapSize, MemoryMap, MapKey,
                                        DescriptorSize, DescriptorVersion);
    if (GetMapFailure != EFI_SUCCESS)
        return GetMapFailure;
    if (Status != EFI_SUCCESS)
        return Status;
    switch (InvalidDescriptorMode)
    {
        case 1: *DescriptorSize = 0; break;
        case 2: *DescriptorSize = sizeof(EFI_MEMORY_DESCRIPTOR) - 1u; break;
        case 3: *DescriptorSize = sizeof(EFI_MEMORY_DESCRIPTOR) + 8u; break;
        case 4: *DescriptorVersion = EFI_MEMORY_DESCRIPTOR_VERSION + 1u; break;
        case 5:
            memset(MemoryMap+1,0,sizeof(*MemoryMap));
            MemoryMap[1].Type = 7u;
            MemoryMap[1].PhysicalStart = 0x200000u;
            /* A zero-page descriptor must not be accepted. */
            *MemoryMapSize = 2u * sizeof(EFI_MEMORY_DESCRIPTOR);
            break;
        case 6: MemoryMap->PhysicalStart = 0x100001u; break;
        case 7: MemoryMap->NumberOfPages = 0; break;
        case 8: MemoryMap->PhysicalStart = UINT64_MAX & ~(UINT64)4095u;
                MemoryMap->NumberOfPages = 2u; break;
        case 9: MemoryMap->Type = 100u; break;
        default: break;
    }
    return EFI_SUCCESS;
}

static int
TestMalformedMemoryMap(void)
{
    EFI_SYSTEM_TABLE SystemTable;
    EFI_BOOT_SERVICES BootServices;
    EFI_MEMORY_DESCRIPTOR MemoryMap[2];
    UINTN MapSize, DescriptorSize, MapKey;
    UINT32 DescriptorVersion;
    EFI_STATUS Status;
    unsigned Mode;
    for (Mode = 1; Mode <= 9; ++Mode)
    {
        InitializeTables(&SystemTable, &BootServices);
        InvalidDescriptorMode = Mode;
        GetMapFailure = EFI_SUCCESS;
        BootServices.GetMemoryMap = TestGetMalformedMemoryMap;
        Status = Rc95LdrUefiExitBootServices(&SystemTable,
            (EFI_HANDLE)(UINTN)1, MemoryMap, sizeof(MemoryMap),
            &MapSize, &DescriptorSize, &DescriptorVersion, &MapKey);
        if (Status != (Mode == 4 ? EFI_UNSUPPORTED : EFI_COMPROMISED_DATA) ||
            ExitCalls != 0 || Exited || CallsAfterExit)
            return 0;
    }
    InitializeTables(&SystemTable, &BootServices);
    GetMapFailure = EFI_DEVICE_ERROR;
    BootServices.GetMemoryMap = TestGetMalformedMemoryMap;
    Status = Rc95LdrUefiExitBootServices(&SystemTable,
        (EFI_HANDLE)(UINTN)1, MemoryMap, sizeof(MemoryMap),
        &MapSize, &DescriptorSize, &DescriptorVersion, &MapKey);
    GetMapFailure = EFI_SUCCESS;
    InvalidDescriptorMode = 0;
    return Status == EFI_DEVICE_ERROR && GetMapCalls == 1 &&
        ExitCalls == 0 && !Exited && !CallsAfterExit;
}

static int
TestRejectInvalidFirmwareTables(void)
{
    EFI_SYSTEM_TABLE SystemTable;
    EFI_BOOT_SERVICES BootServices;
    EFI_MEMORY_DESCRIPTOR MemoryMap[2];
    UINTN MapSize, DescriptorSize, MapKey;
    UINT32 DescriptorVersion;
    EFI_STATUS Status;
    InitializeTables(&SystemTable, &BootServices);
    SystemTable.Hdr.Signature = 0;
    Status = Rc95LdrUefiExitBootServices(&SystemTable,
        (EFI_HANDLE)(UINTN)1, MemoryMap, sizeof(MemoryMap),
        &MapSize, &DescriptorSize, &DescriptorVersion, &MapKey);
    if (Status != EFI_INVALID_PARAMETER || GetMapCalls || ExitCalls)
        return 0;
    InitializeTables(&SystemTable, &BootServices);
    BootServices.ExitBootServices = NULL;
    Status = Rc95LdrUefiExitBootServices(&SystemTable,
        (EFI_HANDLE)(UINTN)1, MemoryMap, sizeof(MemoryMap),
        &MapSize, &DescriptorSize, &DescriptorVersion, &MapKey);
    if (Status != EFI_UNSUPPORTED || GetMapCalls || ExitCalls)
        return 0;
    InitializeTables(&SystemTable, &BootServices);
    Status = Rc95LdrUefiExitBootServices(&SystemTable,
        (EFI_HANDLE)(UINTN)1, (VOID *)((unsigned char *)MemoryMap + 1u),
        sizeof(MemoryMap) - 1u, &MapSize, &DescriptorSize,
        &DescriptorVersion, &MapKey);
    return Status == EFI_INVALID_PARAMETER && !GetMapCalls && !ExitCalls;
}

int main(void)
{
    if (!TestStaleMapKeyRetry())
    {
        puts("UEFI ExitBootServices stale-key retry failed");
        return 1;
    }
    if (!TestBufferTooSmallDoesNotExit())
    {
        puts("UEFI ExitBootServices buffer-size handling failed");
        return 1;
    }
    if (!TestRetryLimit())
    {
        puts("UEFI ExitBootServices retry limit failed");
        return 1;
    }
    if (!TestNonKeyFailureIsNotRetried())
    {
        puts("UEFI ExitBootServices non-key error handling failed");
        return 1;
    }
    if (!TestMalformedMemoryMap())
    {
        puts("UEFI malformed descriptor rejection failed");
        return 1;
    }
    if (!TestRejectInvalidFirmwareTables())
    {
        puts("UEFI invalid firmware-table rejection failed");
        return 1;
    }
    puts("RC95LDR UEFI ExitBootServices tests passed");
    return 0;
}
