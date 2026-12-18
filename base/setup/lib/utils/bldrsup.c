/*
 * PROJECT:     CATV 95 Setup Library
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Boot Stores Management functionality, with support for
 *              NT 5.x family (MS Windows <= 2003, and ReactOS) bootloaders.
 * COPYRIGHT:   Copyright 2017-2018 Hermes Belusca-Maito
 *              Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

/* NT 6.x Boot Manager stores use the binary BCD registry hive. */

/* INCLUDES *****************************************************************/

#include "precomp.h"

#include "bldrsup.h"
#include "filesup.h"
#include "inicache.h"
#include "rc95bcd.h"
#include "rc95bcddevice.h"

#include <string.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS ******************************************************************/

typedef NTSTATUS
(*POPEN_BOOT_STORE)(
    _Out_ PVOID* Handle,
    _In_ HANDLE PartitionDirectoryHandle, // _In_opt_
    _In_ BOOT_STORE_TYPE Type,
    _In_ BOOT_STORE_OPENMODE OpenMode,
    _In_ BOOT_STORE_ACCESS Access);

typedef NTSTATUS
(*PCLOSE_BOOT_STORE)(
    _In_ PVOID Handle);

typedef NTSTATUS
(*PENUM_BOOT_STORE_ENTRIES)(
    IN PVOID Handle,
//  IN ULONG Flags, // Determine which data to retrieve
    IN PENUM_BOOT_ENTRIES_ROUTINE EnumBootEntriesRoutine,
    IN PVOID Parameter OPTIONAL);

typedef struct _NTOS_BOOT_LOADER_FILES
{
    BOOT_STORE_TYPE Type;
    PCZZWSTR LoaderExecutables;
    PCWSTR LoaderConfigurationFile;
    POPEN_BOOT_STORE OpenBootStore;
    PCLOSE_BOOT_STORE CloseBootStore;
    PENUM_BOOT_STORE_ENTRIES EnumBootStoreEntries;
} NTOS_BOOT_LOADER_FILES, *PNTOS_BOOT_LOADER_FILES;


/*
 * Header for particular store contexts
 */
typedef struct _BOOT_STORE_CONTEXT
{
    BOOT_STORE_TYPE Type;
    BOOLEAN ReadOnly;
//  PNTOS_BOOT_LOADER_FILES ??
/*
    PVOID PrivateData;
*/
} BOOT_STORE_CONTEXT, *PBOOT_STORE_CONTEXT;

typedef struct _BOOT_STORE_INI_CONTEXT
{
    BOOT_STORE_CONTEXT Header;

    /*
     * If all these members are NULL, we know that the store is freshly created
     * and is cached in memory only. At file closure we will therefore need to
     * create the file proper and save its contents.
     */
    HANDLE FileHandle;
    HANDLE SectionHandle;
    // SIZE_T ViewSize;
    ULONG FileSize;
    PVOID ViewBase;

    PINICACHE IniCache;
    PINI_SECTION OptionsIniSection;
    PINI_SECTION OsIniSection;
} BOOT_STORE_INI_CONTEXT, *PBOOT_STORE_INI_CONTEXT;

// TODO!
typedef struct _BOOT_STORE_BCDREG_CONTEXT
{
    BOOT_STORE_CONTEXT Header;
    HANDLE PartitionDirectoryHandle;
    CHAR StorePath[MAX_PATH];
    WCHAR DefaultGuid[39];
    PUCHAR Image;
    PUCHAR Scratch;
    PUCHAR VerifyBuffer;
    SIZE_T ImageSize;
    SIZE_T BufferCapacity;
    RC95BCD_HIVE Hive;
    RC95LDR_FILESYSTEM FileSystem;
    RC95LDR_VOLUME Volume;
    BOOLEAN Dirty;
    BOOLEAN NewStore;
} BOOT_STORE_BCDREG_CONTEXT, *PBOOT_STORE_BCDREG_CONTEXT;


static NTSTATUS
OpenBcdBootLoaderStore(
    _Out_ PVOID* Handle,
    _In_ HANDLE PartitionDirectoryHandle,
    _In_ BOOT_STORE_TYPE Type,
    _In_ BOOT_STORE_OPENMODE OpenMode,
    _In_ BOOT_STORE_ACCESS Access);
static NTSTATUS CloseBcdBootLoaderStore(_In_ PVOID Handle);
static NTSTATUS BcdEnumerateBootEntries(
    IN PVOID Handle,
    IN PENUM_BOOT_ENTRIES_ROUTINE EnumBootEntriesRoutine,
    IN PVOID Parameter OPTIONAL);

static NTSTATUS
OpenIniBootLoaderStore(
    _Out_ PVOID* Handle,
    _In_ HANDLE PartitionDirectoryHandle, // _In_opt_
    _In_ BOOT_STORE_TYPE Type,
    _In_ BOOT_STORE_OPENMODE OpenMode,
    _In_ BOOT_STORE_ACCESS Access);

static NTSTATUS
CloseIniBootLoaderStore(
    _In_ PVOID Handle);

static NTSTATUS
FreeLdrEnumerateBootEntries(
    IN PBOOT_STORE_INI_CONTEXT BootStore,
//  IN ULONG Flags, // Determine which data to retrieve
    IN PENUM_BOOT_ENTRIES_ROUTINE EnumBootEntriesRoutine,
    IN PVOID Parameter OPTIONAL);

static NTSTATUS
NtLdrEnumerateBootEntries(
    IN PBOOT_STORE_INI_CONTEXT BootStore,
//  IN ULONG Flags, // Determine which data to retrieve
    IN PENUM_BOOT_ENTRIES_ROUTINE EnumBootEntriesRoutine,
    IN PVOID Parameter OPTIONAL);


// Question 1: What if config file is optional?
// Question 2: What if many config files are possible?
NTOS_BOOT_LOADER_FILES NtosBootLoaders[] =
{
    {FreeLdr, L"freeldr.sys\0" L"rosload.exe\0", L"freeldr.ini",
        OpenIniBootLoaderStore, CloseIniBootLoaderStore, (PENUM_BOOT_STORE_ENTRIES)FreeLdrEnumerateBootEntries},
    {NtLdr, L"ntldr\0" L"osloader.exe\0", L"boot.ini",
        OpenIniBootLoaderStore, CloseIniBootLoaderStore, (PENUM_BOOT_STORE_ENTRIES)NtLdrEnumerateBootEntries},
    {BootMgr, L"rc95ldr.sys\0" L"EFI\\catv95\\Boot\\bootmgfw.efi\0" L"bootmgr\0" L"EFI\\Microsoft\\Boot\\bootmgfw.efi\0", L"BCD",
        OpenBcdBootLoaderStore, CloseBcdBootLoaderStore, BcdEnumerateBootEntries}
};
C_ASSERT(_countof(NtosBootLoaders) == BldrTypeMax);

enum BOOT_OPTION
{
    BO_TimeOut,
    BO_DefaultOS,
};
static const PCWSTR BootOptionNames[][2] =
{
    {L"TimeOut", L"DefaultOS"}, // FreeLdr
    {L"timeout", L"default"  }, // NtLdr
    {L"timeout", L"default"  }  // BootMgr
};


/* FUNCTIONS ****************************************************************/

NTSTATUS
FindBootStore( // By handle
    IN HANDLE PartitionDirectoryHandle, // OPTIONAL
    IN BOOT_STORE_TYPE Type,
    OUT PULONG VersionNumber OPTIONAL)
// OUT PHANDLE ConfigFileHande OPTIONAL ????
{
    PCWSTR LoaderExecutable;
    // UINT i;

    if (Type >= BldrTypeMax)
        return STATUS_INVALID_PARAMETER;

    if (Type == BootMgr)
    {
        BOOLEAN HasLoader =
            DoesFileExist(PartitionDirectoryHandle, L"rc95ldr.sys") ||
            DoesFileExist(PartitionDirectoryHandle, L"EFI\\catv95\\Boot\\bootmgfw.efi") ||
            DoesFileExist(PartitionDirectoryHandle, L"EFI\\rc95ldr\\rc95ldr.efi") ||
            DoesFileExist(PartitionDirectoryHandle, L"bootmgr") ||
            DoesFileExist(PartitionDirectoryHandle, L"EFI\\Microsoft\\Boot\\bootmgfw.efi");
        PVOID BootStoreHandle = NULL;
        BOOT_STORE_OPTIONS BootOptions;
        NTSTATUS Status, CloseStatus;

        /* A BCD filename alone is not a usable Boot Manager store. Open the
           actual hive, validate its REGF structure, and require a readable
           Boot Manager object before reporting that this partition is bootable. */
        if (!HasLoader)
            return STATUS_NOT_FOUND;

        Status = OpenBcdBootLoaderStore(&BootStoreHandle,
                                        PartitionDirectoryHandle,
                                        BootMgr,
                                        BS_OpenExisting,
                                        BS_ReadAccess);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = QueryBootStoreOptions(BootStoreHandle, &BootOptions);
        CloseStatus = CloseBcdBootLoaderStore(BootStoreHandle);
        if (!NT_SUCCESS(Status))
            return Status;
        if (!NT_SUCCESS(CloseStatus))
            return CloseStatus;

        if (VersionNumber) *VersionNumber = 0;
        return STATUS_SUCCESS;
    }


    if (VersionNumber)
        *VersionNumber = 0;

    /* Check whether any of the loader executables exist */
    LoaderExecutable = NtosBootLoaders[Type].LoaderExecutables;
    while (*LoaderExecutable)
    {
        if (DoesFileExist(PartitionDirectoryHandle, LoaderExecutable))
        {
            /* A loader was found, stop there */
            DPRINT("Found loader executable '%S'\n", LoaderExecutable);
            break;
        }

        /* The loader does not exist, continue with another one */
        DPRINT("Loader executable '%S' does not exist, continue with another one...\n", LoaderExecutable);
        LoaderExecutable += wcslen(LoaderExecutable) + 1;
    }
    if (!*LoaderExecutable)
    {
        /* No loader was found */
        DPRINT("No loader executable was found\n");
        return STATUS_NOT_FOUND;
    }

    /* Check for loader version if needed */
    if (VersionNumber)
    {
        *VersionNumber = 0;
        // TODO: Check for BLDR version!
    }

    /* Check whether the loader configuration file exists */
#if 0
    Status = OpenAndMapFile(PartitionDirectoryHandle, NtosBootLoaders[Type].LoaderConfigurationFile,
                            &FileHandle, &FileSize, &SectionHandle, &ViewBase, FALSE);
    if (!NT_SUCCESS(Status))
#else
    if (!DoesFileExist(PartitionDirectoryHandle, NtosBootLoaders[Type].LoaderConfigurationFile))
#endif
    {
        /* The loader does not exist, continue with another one */
        // FIXME: Consider it might be optional??
        DPRINT1("Loader configuration file '%S' does not exist\n", NtosBootLoaders[Type].LoaderConfigurationFile);
        return STATUS_NOT_FOUND;
    }

    return STATUS_SUCCESS;
}


//
// TEMPORARY functions to migrate the DEPRECATED BootDrive and BootPartition
// values of BootSector boot entries in FREELDR.INI to the newer BootPath value.
//
// REMOVE THEM once they won't be necessary anymore,
// after the removal of their support in FreeLoader!
//
static VOID
FreeLdrMigrateBootDrivePartWorker(
    _In_ PINI_SECTION OsIniSection)
{
    PCWSTR KeyData;
    PINI_KEYWORD OldKey;

    /*
     * Check whether we have a "BootPath" value (takes precedence
     * over both "BootDrive" and "BootPartition").
     */
    if (IniGetKey(OsIniSection, L"BootPath", &KeyData) && KeyData && *KeyData)
    {
        /* We already have a BootPath value, do nothing more */
        return;
    }

    /* We don't have one: retrieve the BIOS drive and
     * partition and convert them to a valid ARC path */

    /* Retrieve the boot drive */
    OldKey = IniGetKey(OsIniSection, L"BootDrive", &KeyData);
    if (OldKey)
    {
        PCWSTR OldDrive = KeyData;
        ULONG DriveNumber = 0;
        ULONG PartitionNumber = 0;
        UCHAR DriveType = 0;
        WCHAR BufferBootPath[80]; // 80 chars is enough for "multi(0)disk(0)rdisk(x)partition(y)", with (x,y) == MAXULONG

        /* If a number string is given, then just
         * convert it to decimal (BIOS HW only) */
        PCWCH p = KeyData;
        if (p[0] >= L'0' && p[0] <= L'9')
        {
            DriveNumber = wcstoul(p, (PWCHAR*)&p, 0);
            if (DriveNumber >= 0x80)
            {
                /* It's quite probably a hard disk */
                DriveNumber -= 0x80;
                DriveType = L'h';
            }
            else
            {
                /* It's quite probably a floppy */
                DriveType = L'f';
            }
        }
        else if (p[0] && towlower(p[1]) == L'd')
        {
            /* Convert the drive number string into a number: 'hd1' = 1 */
            DriveType = tolower(p[0]);
            DriveNumber = _wtoi(&p[2]);
        }

        /* Retrieve the boot partition (optional, fall back to zero otherwise) */
        if (IniGetKey(OsIniSection, L"BootPartition", &KeyData))
            PartitionNumber = _wtoi(KeyData);

        if (DriveType == L'f')
        {
            /* Floppy disk path: multi(0)disk(0)fdisk(x) */
            RtlStringCchPrintfW(BufferBootPath, _countof(BufferBootPath),
                                L"multi(0)disk(0)fdisk(%lu)", DriveNumber);
        }
        else if (DriveType == L'h')
        {
            /* Hard disk path: multi(0)disk(0)rdisk(x)partition(y) */
            RtlStringCchPrintfW(BufferBootPath, _countof(BufferBootPath),
                                L"multi(0)disk(0)rdisk(%lu)partition(%lu)",
                                DriveNumber, PartitionNumber);
        }
        else if (DriveType == L'c')
        {
            /* CD-ROM disk path: multi(0)disk(0)cdrom(x) */
            RtlStringCchPrintfW(BufferBootPath, _countof(BufferBootPath),
                                L"multi(0)disk(0)cdrom(%lu)", DriveNumber);
        }
        else
        {
            /* This case should rarely happen, if ever */
            DPRINT1("Unrecognized BootDrive type '%C'\n", DriveType ? DriveType : L'?');

            /* Build the boot path in the form: hdX,Y */
            RtlStringCchCopyW(BufferBootPath, _countof(BufferBootPath), OldDrive);
            if (KeyData && *KeyData)
            {
                RtlStringCchCatW(BufferBootPath, _countof(BufferBootPath), L",");
                RtlStringCchCatW(BufferBootPath, _countof(BufferBootPath), KeyData);
            }
        }

        /* Add the new BootPath value */
        IniInsertKey(OsIniSection, OldKey, INSERT_BEFORE, L"BootPath", BufferBootPath);
    }

    /* Delete the deprecated BootDrive and BootPartition values */
    IniRemoveKeyByName(OsIniSection, L"BootDrive");
    IniRemoveKeyByName(OsIniSection, L"BootPartition");
}

static VOID
FreeLdrMigrateBootDrivePart(
    _In_ PBOOT_STORE_INI_CONTEXT BootStore)
{
    PINICACHEITERATOR Iterator;
    PINI_SECTION OsIniSection;
    PCWSTR SectionName, KeyData;

    /* Enumerate all the valid entries in the "Operating Systems" section */
    Iterator = IniFindFirstValue(BootStore->OsIniSection, &SectionName, &KeyData);
    if (!Iterator) return;
    do
    {
        /* Search for an existing boot entry section */
        OsIniSection = IniGetSection(BootStore->IniCache, SectionName);
        if (!OsIniSection)
            continue;

        /* Check for boot type to migrate */
        if (!IniGetKey(OsIniSection, L"BootType", &KeyData) || !KeyData)
        {
            /* Certainly not a ReactOS installation */
            DPRINT1("No BootType value present\n");
            continue;
        }
        if ((_wcsicmp(KeyData, L"Drive")     == 0) ||
            (_wcsicmp(KeyData, L"\"Drive\"") == 0) ||
            (_wcsicmp(KeyData, L"Partition")     == 0) ||
            (_wcsicmp(KeyData, L"\"Partition\"") == 0))
        {
            /* Modify the BootPath value */
            IniAddKey(OsIniSection, L"BootType", L"BootSector");
            goto migrate_drivepart;
        }
        if ((_wcsicmp(KeyData, L"BootSector")     == 0) ||
            (_wcsicmp(KeyData, L"\"BootSector\"") == 0))
        {
migrate_drivepart:
            DPRINT("This is a '%S' boot entry\n", KeyData);
            FreeLdrMigrateBootDrivePartWorker(OsIniSection);
        }
    }
    while (IniFindNextValue(Iterator, &SectionName, &KeyData));

    IniFindClose(Iterator);
}
//////////////


static VOID
CreateCommonFreeLdrSections(
    IN OUT PBOOT_STORE_INI_CONTEXT BootStore)
{
    PINI_SECTION IniSection;

    /*
     * Cache the "FREELOADER" section for our future usage.
     */

    /* Create the "FREELOADER" section */
    IniSection = IniAddSection(BootStore->IniCache, L"FREELOADER");
    if (!IniSection)
        DPRINT1("CreateCommonFreeLdrSections: Failed to create 'FREELOADER' section!\n");

    BootStore->OptionsIniSection = IniSection;

    /* TimeOut */
    IniAddKey(BootStore->OptionsIniSection, L"TimeOut", L"0");

    /* Create "Display" section */
    IniSection = IniAddSection(BootStore->IniCache, L"Display");

    /* TitleText and MinimalUI */
    IniAddKey(IniSection, L"TitleText", L"Republic of CATV 95 Boot Manager");
    IniAddKey(IniSection, L"MinimalUI", L"Yes");

    /*
     * Cache the "Operating Systems" section for our future usage.
     */

    /* Create the "Operating Systems" section */
    IniSection = IniAddSection(BootStore->IniCache, L"Operating Systems");
    if (!IniSection)
        DPRINT1("CreateCommonFreeLdrSections: Failed to create 'Operating Systems' section!\n");

    BootStore->OsIniSection = IniSection;
}

static NTSTATUS
OpenIniBootLoaderStore(
    _Out_ PVOID* Handle,
    _In_ HANDLE PartitionDirectoryHandle, // _In_opt_
    _In_ BOOT_STORE_TYPE Type,
    _In_ BOOT_STORE_OPENMODE OpenMode,
    _In_ BOOT_STORE_ACCESS Access)
{
    NTSTATUS Status;
    PBOOT_STORE_INI_CONTEXT BootStore;
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    ACCESS_MASK DesiredAccess;
    ULONG CreateDisposition;

    //
    // WARNING! We support the INI creation *ONLY* for FreeLdr, and not for NTLDR
    //
    if ((Type == NtLdr) && (OpenMode == BS_CreateNew || OpenMode == BS_CreateAlways || OpenMode == BS_RecreateExisting))
    {
        DPRINT1("OpenIniBootLoaderStore() unsupported for NTLDR\n");
        return STATUS_NOT_SUPPORTED;
    }

    /* Create a boot store structure */
    BootStore = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY, sizeof(*BootStore));
    if (!BootStore)
        return STATUS_INSUFFICIENT_RESOURCES;

    BootStore->Header.Type = Type;

    /*
     * So far, we only use the INI cache. The file itself is not created or
     * opened yet, therefore FileHandle, SectionHandle, ViewBase and FileSize
     * are all NULL. We will use this fact to know that the INI file was indeed
     * created, and not just opened as an existing file.
     */
    // BootStore->FileHandle = NULL;
    BootStore->SectionHandle = NULL;
    BootStore->ViewBase = NULL;
    BootStore->FileSize = 0;

    /*
     * Create or open the loader configuration INI file as necessary.
     */
    RtlInitUnicodeString(&Name, NtosBootLoaders[Type].LoaderConfigurationFile);
    InitializeObjectAttributes(&ObjectAttributes,
                               &Name,
                               OBJ_CASE_INSENSITIVE,
                               PartitionDirectoryHandle,
                               NULL);

    DesiredAccess =
        ((Access & BS_ReadAccess ) ? FILE_GENERIC_READ  : 0) |
        ((Access & BS_WriteAccess) ? FILE_GENERIC_WRITE : 0);

    CreateDisposition = FILE_OPEN;
    switch (OpenMode)
    {
        case BS_CreateNew:
            CreateDisposition = FILE_CREATE;
            break;
        case BS_CheckExisting:
        case BS_OpenExisting:
            CreateDisposition = FILE_OPEN;
            break;
        case BS_OpenAlways:
            CreateDisposition = FILE_OPEN_IF;
            break;
        case BS_RecreateExisting:
            CreateDisposition = FILE_OVERWRITE;
            break;
        case BS_CreateAlways:
            CreateDisposition = FILE_OVERWRITE_IF;
            break;
        default:
            ASSERT(FALSE);
    }

    IoStatusBlock.Information = 0;
    Status = NtCreateFile(&BootStore->FileHandle,
                          DesiredAccess | SYNCHRONIZE,
                          &ObjectAttributes,
                          &IoStatusBlock,
                          NULL,
                          FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ,
                          CreateDisposition,
                          FILE_SYNCHRONOUS_IO_NONALERT | FILE_SEQUENTIAL_ONLY | FILE_NON_DIRECTORY_FILE,
                          NULL,
                          0);

    if (OpenMode == BS_CheckExisting)
    {
        /* We just want to check for file existence. If we either succeeded
         * opening the file, or we failed because it exists but we do not
         * currently have access to it, return success in either case. */
        BOOLEAN Success = (NT_SUCCESS(Status) || (Status == STATUS_ACCESS_DENIED));
        if (!Success)
        {
            DPRINT1("Couldn't find Loader configuration file '%S'\n",
                    NtosBootLoaders[Type].LoaderConfigurationFile);
        }
        if (BootStore->FileHandle)
            NtClose(BootStore->FileHandle);
        RtlFreeHeap(ProcessHeap, 0, BootStore);
        return (Success ? STATUS_SUCCESS : Status);
    }

    /*
     * If create/open failed because the file is in read-only mode,
     * change its attributes and re-attempt opening it.
     */
    if (Status == STATUS_ACCESS_DENIED) do
    {
        FILE_BASIC_INFORMATION FileInfo = {0};

        /* Reattempt to open it with limited access */
        Status = NtCreateFile(&BootStore->FileHandle,
                              FILE_WRITE_ATTRIBUTES | SYNCHRONIZE,
                              &ObjectAttributes,
                              &IoStatusBlock,
                              NULL,
                              FILE_ATTRIBUTE_NORMAL,
                              FILE_SHARE_READ,
                              FILE_OPEN,
                              FILE_NO_INTERMEDIATE_BUFFERING |
                              FILE_SYNCHRONOUS_IO_NONALERT | FILE_SEQUENTIAL_ONLY | FILE_NON_DIRECTORY_FILE,
                              NULL,
                              0);
        /* Fail for real if we cannot open it that way */
        if (!NT_SUCCESS(Status))
            break;

        /* Reset attributes to normal, no read-only */
        FileInfo.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        /*
         * We basically don't care about whether it succeeds:
         * if it didn't, later open will fail.
         */
        NtSetInformationFile(BootStore->FileHandle, &IoStatusBlock,
                             &FileInfo, sizeof(FileInfo),
                             FileBasicInformation);

        /* Close file */
        NtClose(BootStore->FileHandle);

        /* And re-attempt create/open */
        Status = NtCreateFile(&BootStore->FileHandle,
                              DesiredAccess | SYNCHRONIZE,
                              &ObjectAttributes,
                              &IoStatusBlock,
                              NULL,
                              FILE_ATTRIBUTE_NORMAL,
                              FILE_SHARE_READ,
                              CreateDisposition,
                              FILE_SYNCHRONOUS_IO_NONALERT | FILE_SEQUENTIAL_ONLY | FILE_NON_DIRECTORY_FILE,
                              NULL,
                              0);
    } while (0);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Couldn't open Loader configuration file '%S' (Status 0x%08lx)\n",
                NtosBootLoaders[Type].LoaderConfigurationFile, Status);
        RtlFreeHeap(ProcessHeap, 0, BootStore);
        return Status;
    }

    BootStore->Header.ReadOnly = !(Access & BS_WriteAccess);

    if (IoStatusBlock.Information == FILE_CREATED     || // with: FILE_CREATE, FILE_OVERWRITE_IF, FILE_OPEN_IF, FILE_SUPERSEDE
        IoStatusBlock.Information == FILE_OVERWRITTEN || // with: FILE_OVERWRITE, FILE_OVERWRITE_IF
        IoStatusBlock.Information == FILE_SUPERSEDED)    // with: FILE_SUPERSEDE
    {
        /*
         * The loader configuration INI file is (re)created
         * fresh new, initialize its cache and its contents.
         */
        BootStore->IniCache = IniCacheCreate();
        if (!BootStore->IniCache)
        {
            DPRINT1("IniCacheCreate() failed\n");
            NtClose(BootStore->FileHandle);
            RtlFreeHeap(ProcessHeap, 0, BootStore);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        if (Type == FreeLdr)
            CreateCommonFreeLdrSections(BootStore);
    }
    else // if (IoStatusBlock.Information == FILE_OPENED) // with: FILE_OPEN, FILE_OPEN_IF
    {
        PINI_SECTION IniSection;

        /*
         * The loader configuration INI file exists and is opened,
         * map its file contents into memory.
         */
#if 0
        // FIXME: &BootStore->FileSize
        Status = MapFile(BootStore->FileHandle,
                         &BootStore->SectionHandle,
                         &BootStore->ViewBase,
                         (Access & BS_WriteAccess));
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Failed to map Loader configuration file '%S' (Status 0x%08lx)\n",
                    NtosBootLoaders[Type].LoaderConfigurationFile, Status);
            NtClose(BootStore->FileHandle);
            RtlFreeHeap(ProcessHeap, 0, BootStore);
            return Status;
        }
#else
        BootStore->SectionHandle = UlongToPtr(1); // Workaround for CloseIniBootLoaderStore
#endif

        /* Open an *existing* INI configuration file */
#if 0
        Status = IniCacheLoadFromMemory(&BootStore->IniCache,
                                        BootStore->ViewBase,
                                        BootStore->FileSize,
                                        FALSE);
#else
        Status = IniCacheLoadByHandle(&BootStore->IniCache, BootStore->FileHandle, FALSE);
#endif
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("IniCacheLoadFromMemory() failed (Status 0x%08lx)\n", Status);
#if 0
            /* Finally, unmap and close the file */
            UnMapAndCloseFile(BootStore->FileHandle,
                              BootStore->SectionHandle,
                              BootStore->ViewBase);
#else
            NtClose(BootStore->FileHandle);
#endif
            RtlFreeHeap(ProcessHeap, 0, BootStore);
            return Status;
        }

        if (Type == FreeLdr)
        {
            /*
             * Cache the "FREELOADER" section for our future usage.
             */

            /* Get or create the "FREELOADER" section */
            IniSection = IniAddSection(BootStore->IniCache, L"FREELOADER");
            if (!IniSection)
                DPRINT1("OpenIniBootLoaderStore: Failed to retrieve 'FREELOADER' section!\n");

            BootStore->OptionsIniSection = IniSection;

            /*
             * Cache the "Operating Systems" section for our future usage.
             */

            /* Get or create the "Operating Systems" section */
            IniSection = IniAddSection(BootStore->IniCache, L"Operating Systems");
            if (!IniSection)
                DPRINT1("OpenIniBootLoaderStore: Failed to retrieve 'Operating Systems' section!\n");

            BootStore->OsIniSection = IniSection;

            //
            // TEMPORARY: Migrate the DEPRECATED BootDrive and BootPartition
            // values of BootSector boot entries to the newer BootPath value.
            //
            FreeLdrMigrateBootDrivePart(BootStore);
        }
        else
        if (Type == NtLdr)
        {
            /*
             * Cache the "boot loader" section for our future usage.
             */
            /*
             * HISTORICAL NOTE:
             *
             * While the "operating systems" section acquired its definitive
             * name already when Windows NT was at its very early beta stage
             * (NT 3.1 October 1991 Beta, 10-16-1991), this was not the case
             * for its general settings section "boot loader".
             *
             * The following section names were successively introduced:
             *
             * - In NT 3.1 October 1991 Beta, 10-16-1991, using OS Loader V1.5,
             *   the section was named "multiboot".
             *
             * - In the next public beta version NT 3.10.340 Beta, 10-12-1992,
             *   using OS Loader V2.10, a new name was introduced: "flexboot".
             *   This is around this time that the NT OS Loader was also
             *   introduced as the "Windows NT FlexBoot" loader, as shown by
             *   the Windows NT FAQs that circulated around this time:
             *   http://cd.textfiles.com/cica9308/CIS_LIBS/WINNT/1/NTFAQ.TXT
             *   http://cd.textfiles.com/cica/cica9308/UNZIPPED/NT/NTFAQ/FTP/NEWS/NTFAQ1.TXT
             *   I can only hypothesize that the "FlexBoot" name was chosen
             *   as a marketing coup, possibly to emphasise its "flexibility"
             *   as a simple multiboot-aware boot manager.
             *
             * - A bit later, with NT 3.10.404 Beta, 3-7-1993, using an updated
             *   version of OS Loader V2.10, the final section name "boot loader"
             *   was introduced, and was kept since then.
             *
             * Due to the necessity to be able to boot and / or upgrade any
             * Windows NT version at any time, including its NT Loader and the
             * associated boot.ini file, all versions of NTLDR and the NT installer
             * understand and parse these three section names, the default one
             * being "boot loader", and if not present, they successively fall
             * back to "flexboot" and then to "multiboot".
             */

            /* Get the "boot loader" section */
            IniSection = IniGetSection(BootStore->IniCache, L"boot loader");
            if (!IniSection)
            {
                /* Fall back to "flexboot" */
                IniSection = IniGetSection(BootStore->IniCache, L"flexboot");
                if (!IniSection)
                {
                    /* Fall back to "multiboot" */
                    IniSection = IniGetSection(BootStore->IniCache, L"multiboot");
                }
            }
#if 0
            if (!IniSection)
            {
                /* It does not exist yet, so create it */
                IniSection = IniAddSection(BootStore->IniCache, L"boot loader");
            }
#endif
            if (!IniSection)
                DPRINT1("OpenIniBootLoaderStore: Failed to retrieve 'boot loader' section!\n");

            BootStore->OptionsIniSection = IniSection;

            /*
             * Cache the "Operating Systems" section for our future usage.
             */

            /* Get or create the "Operating Systems" section */
            IniSection = IniAddSection(BootStore->IniCache, L"operating systems");
            if (!IniSection)
                DPRINT1("OpenIniBootLoaderStore: Failed to retrieve 'operating systems' section!\n");

            BootStore->OsIniSection = IniSection;
        }
    }

    *Handle = BootStore;
    return STATUS_SUCCESS;
}

static RC95LDR_STATUS
BcdStatusFromNtStatus(NTSTATUS Status)
{
    if (NT_SUCCESS(Status)) return Rc95LdrSuccess;
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND ||
        Status == STATUS_OBJECT_PATH_NOT_FOUND)
        return Rc95LdrNotFound;
    if (Status == STATUS_NO_MEMORY || Status == STATUS_INSUFFICIENT_RESOURCES)
        return Rc95LdrOutOfMemory;
    if (Status == STATUS_BUFFER_TOO_SMALL || Status == STATUS_BUFFER_OVERFLOW)
        return Rc95LdrBufferTooSmall;
    return Rc95LdrIoError;
}

static NTSTATUS
BcdNtStatusFromRc95(RC95LDR_STATUS Status)
{
    switch (Status)
    {
        case Rc95LdrSuccess: return STATUS_SUCCESS;
        case Rc95LdrNotFound: return STATUS_OBJECT_NAME_NOT_FOUND;
        case Rc95LdrOutOfMemory: return STATUS_INSUFFICIENT_RESOURCES;
        case Rc95LdrBufferTooSmall: return STATUS_BUFFER_TOO_SMALL;
        case Rc95LdrInvalidParameter: return STATUS_INVALID_PARAMETER;
        case Rc95LdrCorruptData:
        case Rc95LdrInvalidImage: return STATUS_REGISTRY_CORRUPT;
        case Rc95LdrUnsupported: return STATUS_NOT_SUPPORTED;
        default: return STATUS_IO_DEVICE_ERROR;
    }
}

static NTSTATUS
BcdPathToUnicode(_In_ PCSTR Path, _Out_writes_(MAX_PATH) PWSTR Buffer)
{
    SIZE_T Index, Length;
    if (Path == NULL || Buffer == NULL)
        return STATUS_INVALID_PARAMETER;
    Length = strlen(Path);
    if (Length == 0 || Length >= MAX_PATH)
        return STATUS_NAME_TOO_LONG;
    for (Index = 0; Index <= Length; ++Index)
    {
        if ((UCHAR)Path[Index] > 0x7f)
            return STATUS_OBJECT_NAME_INVALID;
        Buffer[Index] = (WCHAR)(UCHAR)Path[Index];
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
BcdOpenRelativeFile(
    _In_ PBOOT_STORE_BCDREG_CONTEXT Store,
    _In_ PCSTR Path,
    _In_ ACCESS_MASK Access,
    _In_ ULONG Disposition,
    _Out_ PHANDLE FileHandle)
{
    WCHAR PathBuffer[MAX_PATH];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    NTSTATUS Status = BcdPathToUnicode(Path, PathBuffer);
    if (!NT_SUCCESS(Status)) return Status;
    RtlInitUnicodeString(&Name, PathBuffer);
    InitializeObjectAttributes(&ObjectAttributes, &Name,
        OBJ_CASE_INSENSITIVE, Store->PartitionDirectoryHandle, NULL);
    Status = NtCreateFile(FileHandle, Access | SYNCHRONIZE,
        &ObjectAttributes, &IoStatusBlock, NULL, FILE_ATTRIBUTE_NORMAL,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        Disposition, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
        NULL, 0);
    return Status;
}

static RC95LDR_STATUS
BcdFsOpenRead(_In_ PVOID Context, _In_ const char* Path,
              _Out_ PVOID* Handle, _Out_ uint64_t* Size)
{
    PBOOT_STORE_BCDREG_CONTEXT Store = (PBOOT_STORE_BCDREG_CONTEXT)Context;
    HANDLE FileHandle = NULL;
    IO_STATUS_BLOCK IoStatusBlock;
    FILE_STANDARD_INFORMATION FileInfo;
    NTSTATUS Status;
    if (Store == NULL || Handle == NULL || Size == NULL)
        return Rc95LdrInvalidParameter;
    *Handle = NULL; *Size = 0;
    Status = BcdOpenRelativeFile(Store, Path,
        FILE_READ_DATA | FILE_READ_ATTRIBUTES, FILE_OPEN, &FileHandle);
    if (!NT_SUCCESS(Status)) return BcdStatusFromNtStatus(Status);
    Status = NtQueryInformationFile(FileHandle, &IoStatusBlock,
        &FileInfo, sizeof(FileInfo), FileStandardInformation);
    if (!NT_SUCCESS(Status) || FileInfo.EndOfFile.QuadPart < 0)
    {
        NtClose(FileHandle);
        return BcdStatusFromNtStatus(NT_SUCCESS(Status) ?
            STATUS_UNSUCCESSFUL : Status);
    }
    *Size = (uint64_t)FileInfo.EndOfFile.QuadPart;
    *Handle = FileHandle;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
BcdFsOpenWrite(_In_ PVOID Context, _In_ const char* Path, int Create,
               _Out_ PVOID* Handle, _Out_ uint64_t* Size)
{
    PBOOT_STORE_BCDREG_CONTEXT Store = (PBOOT_STORE_BCDREG_CONTEXT)Context;
    HANDLE FileHandle = NULL;
    IO_STATUS_BLOCK IoStatusBlock;
    FILE_STANDARD_INFORMATION FileInfo;
    NTSTATUS Status;
    if (Store == NULL || Handle == NULL || Size == NULL)
        return Rc95LdrInvalidParameter;
    *Handle = NULL; *Size = 0;
    Status = BcdOpenRelativeFile(Store, Path,
        FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES |
        FILE_WRITE_ATTRIBUTES, Create ? FILE_OPEN_IF : FILE_OPEN, &FileHandle);
    if (!NT_SUCCESS(Status)) return BcdStatusFromNtStatus(Status);
    Status = NtQueryInformationFile(FileHandle, &IoStatusBlock,
        &FileInfo, sizeof(FileInfo), FileStandardInformation);
    if (!NT_SUCCESS(Status) || FileInfo.EndOfFile.QuadPart < 0)
    {
        NtClose(FileHandle);
        return BcdStatusFromNtStatus(NT_SUCCESS(Status) ?
            STATUS_FILE_CORRUPT_ERROR : Status);
    }
    *Size = (uint64_t)FileInfo.EndOfFile.QuadPart;
    *Handle = FileHandle;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
BcdFsReadAt(_In_ PVOID Context, _In_ PVOID Handle, uint64_t Offset,
            _Out_writes_bytes_(Length) void* Buffer, size_t Length)
{
    IO_STATUS_BLOCK IoStatusBlock;
    LARGE_INTEGER ByteOffset;
    NTSTATUS Status;
    UNREFERENCED_PARAMETER(Context);
    if (Handle == NULL || (Buffer == NULL && Length != 0) ||
        Offset > MAXLONGLONG || Length > MAXULONG ||
        Offset > (uint64_t)MAXLONGLONG - Length)
        return Rc95LdrInvalidParameter;
    ByteOffset.QuadPart = (LONGLONG)Offset;
    Status = NtReadFile((HANDLE)Handle, NULL, NULL, NULL, &IoStatusBlock,
                        Buffer, (ULONG)Length, &ByteOffset, NULL);
    if (!NT_SUCCESS(Status)) return BcdStatusFromNtStatus(Status);
    return (IoStatusBlock.Information == Length) ?
        Rc95LdrSuccess : Rc95LdrIoError;
}

static RC95LDR_STATUS BcdFsResize(PVOID Context, PVOID Handle, uint64_t Size);

static RC95LDR_STATUS
BcdFsWriteAt(_In_ PVOID Context, _In_ PVOID Handle, uint64_t Offset,
             _In_reads_bytes_(Length) const void* Buffer, size_t Length)
{
    IO_STATUS_BLOCK IoStatusBlock;
    LARGE_INTEGER ByteOffset;
    FILE_STANDARD_INFORMATION FileInfo;
    NTSTATUS Status;
    RC95LDR_STATUS BcdStatus;
    UNREFERENCED_PARAMETER(Context);
    if (Handle == NULL || (Buffer == NULL && Length != 0) ||
        Offset > MAXLONGLONG || Length > MAXULONG ||
        Offset > (uint64_t)MAXLONGLONG - Length)
        return Rc95LdrInvalidParameter;

    Status = NtQueryInformationFile((HANDLE)Handle, &IoStatusBlock,
        &FileInfo, sizeof(FileInfo), FileStandardInformation);
    if (!NT_SUCCESS(Status) || FileInfo.EndOfFile.QuadPart < 0)
        return BcdStatusFromNtStatus(Status);
    if (Offset > (uint64_t)FileInfo.EndOfFile.QuadPart)
    {
        BcdStatus = BcdFsResize(Context, Handle, Offset);
        if (BcdStatus != Rc95LdrSuccess)
            return BcdStatus;
    }

    ByteOffset.QuadPart = (LONGLONG)Offset;
    Status = NtWriteFile((HANDLE)Handle, NULL, NULL, NULL, &IoStatusBlock,
                         (PVOID)Buffer, (ULONG)Length, &ByteOffset, NULL);
    if (!NT_SUCCESS(Status)) return BcdStatusFromNtStatus(Status);
    return (IoStatusBlock.Information == Length) ?
        Rc95LdrSuccess : Rc95LdrIoError;
}

static RC95LDR_STATUS
BcdFsResize(_In_ PVOID Context, _In_ PVOID Handle, uint64_t Size)
{
    IO_STATUS_BLOCK IoStatusBlock;
    FILE_STANDARD_INFORMATION FileInfo;
    FILE_END_OF_FILE_INFORMATION EndOfFile;
    UCHAR ZeroBuffer[4096];
    uint64_t Offset;
    NTSTATUS Status;
    UNREFERENCED_PARAMETER(Context);
    if (Handle == NULL || Size > MAXLONGLONG)
        return Rc95LdrInvalidParameter;

    Status = NtQueryInformationFile((HANDLE)Handle, &IoStatusBlock,
        &FileInfo, sizeof(FileInfo), FileStandardInformation);
    if (!NT_SUCCESS(Status))
        return BcdStatusFromNtStatus(Status);
    if (FileInfo.EndOfFile.QuadPart < 0)
        return Rc95LdrCorruptData;

    /* The RC95LDR filesystem contract requires explicit zero-fill on growth;
       do not rely on filesystem-specific sparse/EOF extension semantics. */
    Offset = (uint64_t)FileInfo.EndOfFile.QuadPart;
    RtlZeroMemory(ZeroBuffer, sizeof(ZeroBuffer));
    while (Offset < Size)
    {
        ULONG Chunk = (ULONG)((Size - Offset) > sizeof(ZeroBuffer) ?
                              sizeof(ZeroBuffer) : (Size - Offset));
        LARGE_INTEGER ByteOffset;
        ByteOffset.QuadPart = (LONGLONG)Offset;
        Status = NtWriteFile((HANDLE)Handle, NULL, NULL, NULL, &IoStatusBlock,
                             ZeroBuffer, Chunk, &ByteOffset, NULL);
        if (!NT_SUCCESS(Status))
            return BcdStatusFromNtStatus(Status);
        if (IoStatusBlock.Information != Chunk)
            return Rc95LdrIoError;
        Offset += Chunk;
    }

    EndOfFile.EndOfFile.QuadPart = (LONGLONG)Size;
    Status = NtSetInformationFile((HANDLE)Handle, &IoStatusBlock,
        &EndOfFile, sizeof(EndOfFile), FileEndOfFileInformation);
    return BcdStatusFromNtStatus(Status);
}


static RC95LDR_STATUS
BcdFsFlush(_In_ PVOID Context, _In_ PVOID Handle)
{
    IO_STATUS_BLOCK IoStatusBlock;
    UNREFERENCED_PARAMETER(Context);
    return BcdStatusFromNtStatus(NtFlushBuffersFile((HANDLE)Handle,
                                                    &IoStatusBlock));
}

static void
BcdFsClose(_In_ PVOID Context, _In_ PVOID Handle)
{
    UNREFERENCED_PARAMETER(Context);
    if (Handle) NtClose((HANDLE)Handle);
}

static RC95LDR_STATUS
BcdFsDeleteFile(_In_ PVOID Context, _In_ const char* Path)
{
    PBOOT_STORE_BCDREG_CONTEXT Store = (PBOOT_STORE_BCDREG_CONTEXT)Context;
    HANDLE FileHandle = NULL;
    IO_STATUS_BLOCK IoStatusBlock;
    FILE_DISPOSITION_INFORMATION Disposition;
    NTSTATUS Status;
    Status = BcdOpenRelativeFile(Store, Path, DELETE, FILE_OPEN, &FileHandle);
    if (!NT_SUCCESS(Status)) return BcdStatusFromNtStatus(Status);
    Disposition.DeleteFile = TRUE;
    Status = NtSetInformationFile(FileHandle, &IoStatusBlock,
        &Disposition, sizeof(Disposition), FileDispositionInformation);
    NtClose(FileHandle);
    return BcdStatusFromNtStatus(Status);
}

static RC95LDR_STATUS
BcdFsRenameReplace(_In_ PVOID Context, _In_ const char* Source,
                   _In_ const char* Destination)
{
    PBOOT_STORE_BCDREG_CONTEXT Store = (PBOOT_STORE_BCDREG_CONTEXT)Context;
    WCHAR DestinationBuffer[MAX_PATH];
    UNICODE_STRING DestinationName;
    HANDLE SourceHandle = NULL;
    PFILE_RENAME_INFORMATION RenameInfo;
    IO_STATUS_BLOCK IoStatusBlock;
    SIZE_T Bytes;
    NTSTATUS Status;
    Status = BcdPathToUnicode(Destination, DestinationBuffer);
    if (!NT_SUCCESS(Status)) return BcdStatusFromNtStatus(Status);
    RtlInitUnicodeString(&DestinationName, DestinationBuffer);
    Bytes = FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) +
            DestinationName.Length;
    RenameInfo = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY, Bytes);
    if (RenameInfo == NULL) return Rc95LdrOutOfMemory;
    Status = BcdOpenRelativeFile(Store, Source,
        DELETE | FILE_READ_ATTRIBUTES, FILE_OPEN, &SourceHandle);
    if (NT_SUCCESS(Status))
    {
        RenameInfo->ReplaceIfExists = !Store->NewStore;
        RenameInfo->RootDirectory = Store->PartitionDirectoryHandle;
        RenameInfo->FileNameLength = DestinationName.Length;
        RtlCopyMemory(RenameInfo->FileName, DestinationName.Buffer,
                      DestinationName.Length);
        Status = NtSetInformationFile(SourceHandle, &IoStatusBlock,
            RenameInfo, (ULONG)Bytes, FileRenameInformation);
        NtClose(SourceHandle);
    }
    RtlFreeHeap(ProcessHeap, 0, RenameInfo);
    return BcdStatusFromNtStatus(Status);
}

/* Construct a minimal REGF/HBIN seed, then use the common hive editor
 * to build the Boot Manager object. No external template is required. */
static NTSTATUS
BcdInitializeNewHive(PBOOT_STORE_BCDREG_CONTEXT Store)
{
    PUCHAR H = Store->Image, Bin = H + 4096, Key = Bin + 36;
    ULONG Checksum = 0, Index, Type = 0x10100002;
    uint32_t Objects, Manager, Description, Elements, Value, Data;
    RC95LDR_STATUS Result;
    *(PULONG)(H + 0) = 0x66676572;
    *(PULONG)(H + 4) = *(PULONG)(H + 8) = 1;
    *(PULONG)(H + 0x14) = 1;
    *(PULONG)(H + 0x18) = 5;
    *(PULONG)(H + 0x20) = 1;
    *(PULONG)(H + 0x24) = 32;
    *(PULONG)(H + 0x28) = 4096;
    *(PULONG)(H + 0x2c) = 1;
    *(PULONG)Bin = 0x6e696268;
    *(PULONG)(Bin + 8) = 4096;
    *(PLONG)(Bin + 32) = -88;
    *(PUSHORT)Key = 0x6b6e;
    *(PUSHORT)(Key + 2) = 0x2c;
    *(PULONG)(Key + 16) = MAXULONG;
    *(PULONG)(Key + 28) = *(PULONG)(Key + 32) = MAXULONG;
    *(PULONG)(Key + 40) = *(PULONG)(Key + 44) = *(PULONG)(Key + 48) = MAXULONG;
    *(PUSHORT)(Key + 72) = 4;
    RtlCopyMemory(Key + 76, "ROOT", 4);
    /* Shared SK cell: SYSTEM owner/group, protected DACL granting
       KEY_ALL_ACCESS to SYSTEM and built-in Administrators. */
    {
        PUCHAR Sk = Bin + 124, Sd = Sk + 20, Acl = Sd + 44;
        static const UCHAR SystemSid[12] = {1,1,0,0,0,0,0,5,18,0,0,0};
        static const UCHAR AdminSid[16] = {1,2,0,0,0,0,0,5,32,0,0,0,32,2,0,0};
        *(PLONG)(Bin + 120) = -120;
        *(PUSHORT)Sk = 0x6b73;
        *(PULONG)(Sk + 4) = *(PULONG)(Sk + 8) = 120;
        *(PULONG)(Sk + 12) = 1;
        *(PULONG)(Sk + 16) = 96;
        Sd[0] = 1;
        *(PUSHORT)(Sd + 2) = SE_SELF_RELATIVE | SE_DACL_PRESENT | SE_DACL_PROTECTED;
        *(PULONG)(Sd + 4) = 20;
        *(PULONG)(Sd + 8) = 32;
        *(PULONG)(Sd + 16) = 44;
        RtlCopyMemory(Sd + 20, SystemSid, sizeof(SystemSid));
        RtlCopyMemory(Sd + 32, SystemSid, sizeof(SystemSid));
        Acl[0] = ACL_REVISION;
        *(PUSHORT)(Acl + 2) = 52;
        *(PUSHORT)(Acl + 4) = 2;
        Acl[9] = CONTAINER_INHERIT_ACE;
        *(PUSHORT)(Acl + 10) = 20;
        *(PULONG)(Acl + 12) = KEY_ALL_ACCESS;
        RtlCopyMemory(Acl + 16, SystemSid, sizeof(SystemSid));
        Acl[29] = CONTAINER_INHERIT_ACE;
        *(PUSHORT)(Acl + 30) = 24;
        *(PULONG)(Acl + 32) = KEY_ALL_ACCESS;
        RtlCopyMemory(Acl + 36, AdminSid, sizeof(AdminSid));
        *(PULONG)(Key + 44) = 120;
        /* 4-byte cell header + 20-byte SK + 96-byte SD = 120. */
        *(PULONG)(Bin + 240) = 4096 - 240;
    }
    for (Index = 0; Index < 0x1fc; Index += 4) Checksum ^= *(PULONG)(H + Index);
    *(PULONG)(H + 0x1fc) = Checksum == MAXULONG ? MAXULONG - 1 : (Checksum ? Checksum : 1);
    Result = Rc95BcdCreateKeyCell(H, Store->ImageSize, Store->Scratch, Store->BufferCapacity,
                                 32, "Objects", &Objects);
    if (Result == Rc95LdrSuccess)
        Result = Rc95BcdCreateKeyCell(H, Store->ImageSize, Store->Scratch, Store->BufferCapacity,
                                     Objects, "{9dea862c-5cdd-4e70-acc1-f32b344d4795}", &Manager);
    if (Result == Rc95LdrSuccess)
        Result = Rc95BcdCreateKeyCell(H, Store->ImageSize, Store->Scratch, Store->BufferCapacity,
                                     Manager, "Description", &Description);
    if (Result == Rc95LdrSuccess)
        Result = Rc95BcdCreateValueCell(H, Store->ImageSize, Store->Scratch, Store->BufferCapacity,
                                       Description, "Type", 4, &Type, sizeof(Type), &Value, &Data);
    if (Result == Rc95LdrSuccess)
        Result = Rc95BcdCreateKeyCell(H, Store->ImageSize, Store->Scratch, Store->BufferCapacity,
                                     Manager, "Elements", &Elements);
    if (Result == Rc95LdrSuccess)
        Result = Rc95BcdValidateHiveBins(H, Store->ImageSize);
    return BcdNtStatusFromRc95(Result);
}

static NTSTATUS
OpenBcdBootLoaderStore(
    _Out_ PVOID* Handle,
    _In_ HANDLE PartitionDirectoryHandle,
    _In_ BOOT_STORE_TYPE Type,
    _In_ BOOT_STORE_OPENMODE OpenMode,
    _In_ BOOT_STORE_ACCESS Access)
{
    static const CHAR Paths[][MAX_PATH] =
    {
        "Boot\\BCD",
        "EFI\\catv95\\Boot\\BCD",
        "EFI\\Microsoft\\Boot\\BCD",
        "EFI\\Boot\\BCD"
    };
    PBOOT_STORE_BCDREG_CONTEXT Store;
    HANDLE FileHandle = NULL;
    uint64_t FileSize = 0;
    ULONG Index;
    BOOLEAN Efi = (OpenMode == BS_OpenAlwaysEfi);
    NTSTATUS Status = STATUS_OBJECT_NAME_NOT_FOUND;
    RC95LDR_STATUS BcdStatus;

    if (Handle == NULL || PartitionDirectoryHandle == NULL || Type != BootMgr)
        return STATUS_INVALID_PARAMETER;
    *Handle = NULL;
    if (OpenMode != BS_CheckExisting && OpenMode != BS_OpenExisting &&
        OpenMode != BS_OpenAlways && !Efi)
        return STATUS_NOT_SUPPORTED;

    Store = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY, sizeof(*Store));
    if (Store == NULL) return STATUS_INSUFFICIENT_RESOURCES;
    Status = NtDuplicateObject(NtCurrentProcess(), PartitionDirectoryHandle,
        NtCurrentProcess(), &Store->PartitionDirectoryHandle, 0, 0,
        DUPLICATE_SAME_ACCESS);
    if (!NT_SUCCESS(Status)) goto Failure;

    Store->Header.Type = BootMgr;
    Store->Header.ReadOnly = !(Access & BS_WriteAccess);
    Store->FileSystem.FileSystemContext = Store;
    Store->FileSystem.OpenRead = BcdFsOpenRead;
    Store->FileSystem.ReadAt = BcdFsReadAt;
    Store->FileSystem.Close = BcdFsClose;
    Store->FileSystem.DeleteFile = BcdFsDeleteFile;
    Store->FileSystem.OpenWrite = BcdFsOpenWrite;
    Store->FileSystem.WriteAt = BcdFsWriteAt;
    Store->FileSystem.Resize = BcdFsResize;
    Store->FileSystem.Flush = BcdFsFlush;
    Store->FileSystem.RenameReplace = BcdFsRenameReplace;
    Store->Volume.BlockDevice = NULL;
    Store->Volume.FileSystem = &Store->FileSystem;

    /* Write only the selected firmware's authoritative store. Discovery may
     * probe the existing BIOS, CATV EFI and third-party EFI stores. */
    for (Index = Efi ? 1 : 0;
         Index < ((OpenMode == BS_OpenAlways || Efi) ? (Efi ? 2u : 1u) : RTL_NUMBER_OF(Paths));
         ++Index)
    {
        BcdStatus = BcdFsOpenRead(Store, Paths[Index], &FileHandle, &FileSize);
        if (BcdStatus == Rc95LdrSuccess)
        {
            RtlStringCchCopyA(Store->StorePath, RTL_NUMBER_OF(Store->StorePath),
                              Paths[Index]);
            break;
        }
        if (BcdStatus != Rc95LdrNotFound)
        {
            Status = BcdNtStatusFromRc95(BcdStatus);
            goto Failure;
        }
    }
    if (FileHandle == NULL)
    {
        if ((OpenMode != BS_OpenAlways && !Efi) || Store->Header.ReadOnly)
        {
            Status = STATUS_OBJECT_NAME_NOT_FOUND;
            goto Failure;
        }
        Store->NewStore = TRUE;
        FileSize = 8192;
        RtlStringCchCopyA(Store->StorePath, RTL_NUMBER_OF(Store->StorePath), Paths[Efi ? 1 : 0]);
        {
            UNICODE_STRING Name;
            OBJECT_ATTRIBUTES Attr;
            IO_STATUS_BLOCK Io;
            HANDLE Directory;
            static const PCWSTR EfiDirectories[] =
            {
                L"EFI", L"EFI\\catv95", L"EFI\\catv95\\Boot",
                L"EFI\\Microsoft", L"EFI\\Microsoft\\Boot"
            };
            static const PCWSTR BiosDirectories[] = {L"Boot"};
            const PCWSTR *Directories = Efi ? EfiDirectories : BiosDirectories;
            ULONG DirectoryCount = Efi ? RTL_NUMBER_OF(EfiDirectories)
                                       : RTL_NUMBER_OF(BiosDirectories);
            ULONG DirIndex;
            for (DirIndex = 0; DirIndex < DirectoryCount; ++DirIndex)
            {
            RtlInitUnicodeString(&Name, Directories[DirIndex]);
            InitializeObjectAttributes(&Attr, &Name, OBJ_CASE_INSENSITIVE,
                                       Store->PartitionDirectoryHandle, NULL);
            Status = NtCreateFile(&Directory, FILE_LIST_DIRECTORY | SYNCHRONIZE,
                                  &Attr, &Io, NULL, FILE_ATTRIBUTE_DIRECTORY,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF,
                                  FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
            if (!NT_SUCCESS(Status)) goto Failure;
            NtClose(Directory);
            }
        }
    }
    if (FileSize < RC95BCD_HIVE_HEADER_SIZE ||
        FileSize > 16u * 1024u * 1024u ||
        FileSize > (uint64_t)((SIZE_T)-1 - 0x100000u))
    {
        Status = STATUS_BUFFER_TOO_SMALL;
        goto Failure;
    }
    Store->ImageSize = (SIZE_T)FileSize;
    Store->BufferCapacity = Store->ImageSize + 0x100000u;
    Store->Image = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY,
                                   Store->BufferCapacity);
    Store->Scratch = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY,
                                     Store->BufferCapacity);
    Store->VerifyBuffer = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY,
                                          Store->BufferCapacity);
    if (!Store->Image || !Store->Scratch || !Store->VerifyBuffer)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Failure;
    }
    if (Store->NewStore)
    {
        Status = BcdInitializeNewHive(Store);
        if (!NT_SUCCESS(Status)) goto Failure;
    }
    else
    {
    BcdStatus = BcdFsReadAt(Store, FileHandle, 0, Store->Image,
                            Store->ImageSize);
    BcdFsClose(Store, FileHandle);
    FileHandle = NULL;
    if (BcdStatus != Rc95LdrSuccess)
    {
        Status = BcdNtStatusFromRc95(BcdStatus);
        goto Failure;
    }
    }
    BcdStatus = Rc95BcdOpenHive(Store->Image, Store->ImageSize, &Store->Hive);
    if (BcdStatus == Rc95LdrSuccess)
        BcdStatus = Rc95BcdValidateHiveBins(Store->Image, Store->ImageSize);
    if (BcdStatus != Rc95LdrSuccess)
    {
        Status = BcdNtStatusFromRc95(BcdStatus);
        goto Failure;
    }
    *Handle = Store;
    return STATUS_SUCCESS;

Failure:
    if (FileHandle) BcdFsClose(Store, FileHandle);
    if (Store->Image) RtlFreeHeap(ProcessHeap, 0, Store->Image);
    if (Store->Scratch) RtlFreeHeap(ProcessHeap, 0, Store->Scratch);
    if (Store->VerifyBuffer) RtlFreeHeap(ProcessHeap, 0, Store->VerifyBuffer);
    if (Store->PartitionDirectoryHandle)
        NtClose(Store->PartitionDirectoryHandle);
    RtlFreeHeap(ProcessHeap, 0, Store);
    return Status;
}

static NTSTATUS
CloseBcdBootLoaderStore(_In_ PVOID Handle)
{
    PBOOT_STORE_BCDREG_CONTEXT Store = (PBOOT_STORE_BCDREG_CONTEXT)Handle;
    NTSTATUS Status = STATUS_SUCCESS;
    RC95LDR_STATUS BcdStatus;

    if (Store == NULL) return STATUS_INVALID_PARAMETER;
    if (Store->Dirty && !Store->Header.ReadOnly)
    {
        BcdStatus = Rc95BcdCommitToVolume(&Store->Volume, Store->StorePath,
            Store->Image, Store->ImageSize, Store->VerifyBuffer,
            Store->BufferCapacity);
        Status = BcdNtStatusFromRc95(BcdStatus);
    }
    if (Store->PartitionDirectoryHandle)
        NtClose(Store->PartitionDirectoryHandle);
    if (Store->Image) RtlFreeHeap(ProcessHeap, 0, Store->Image);
    if (Store->Scratch) RtlFreeHeap(ProcessHeap, 0, Store->Scratch);
    if (Store->VerifyBuffer) RtlFreeHeap(ProcessHeap, 0, Store->VerifyBuffer);
    RtlFreeHeap(ProcessHeap, 0, Store);
    return Status;
}


static NTSTATUS
BcdGetStringElement(
    _In_ const RC95BCD_HIVE* Hive,
    _In_ ULONG ObjectCell,
    _In_ ULONG ElementId,
    _Out_writes_(Capacity) PWSTR Buffer,
    _In_ SIZE_T Capacity,
    _Out_ PCWSTR* StringValue,
    _In_ BOOLEAN Required)
{
    RC95BCD_VALUE Value;
    RC95BCD_ELEMENT_VIEW Element;
    RC95LDR_STATUS Status;

    *StringValue = NULL;
    Status = Rc95BcdFindElement(Hive, ObjectCell, ElementId, &Value);
    if (Status == Rc95LdrNotFound && !Required)
        return STATUS_SUCCESS;
    if (Status != Rc95LdrSuccess)
        return STATUS_REGISTRY_CORRUPT;
    Status = Rc95BcdDecodeElement(ElementId, &Value, &Element);
    if (Status != Rc95LdrSuccess || Element.Kind != Rc95BcdElementString)
        return STATUS_REGISTRY_CORRUPT;
    /* The shared parser returns counted UTF-16, which may not end in NUL.
     * Never hand an unchecked pointer into a hive cell to a Win32 consumer. */
    if (Element.StringCharacters >= Capacity)
        return STATUS_NAME_TOO_LONG;
    {
        SIZE_T Index;
        for (Index = 0; Index < Element.StringCharacters; ++Index)
        {
            Buffer[Index] = Rc95LdrReadU16(Element.StringData + Index * 2);
            if (!Buffer[Index])
                return STATUS_REGISTRY_CORRUPT;
        }
        Buffer[Index] = UNICODE_NULL;
    }
    *StringValue = Buffer;
    return STATUS_SUCCESS;
}

static NTSTATUS
BcdFormatGuid(
    _In_reads_bytes_(16) const UCHAR GuidBytes[16],
    _Out_writes_(39) CHAR GuidText[39],
    _Out_writes_(39) WCHAR GuidWide[39])
{
    RC95BCD_GUID Guid;
    ULONG Index;
    RC95LDR_STATUS Status = Rc95BcdReadGuid(GuidBytes, 16, &Guid);
    if (Status != Rc95LdrSuccess)
        return STATUS_REGISTRY_CORRUPT;
    Status = (NTSTATUS)RtlStringCchPrintfA(
        GuidText, 39, "{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
        (ULONG)Guid.Data1, (UINT)Guid.Data2, (UINT)Guid.Data3,
        Guid.Data4[0], Guid.Data4[1], Guid.Data4[2], Guid.Data4[3],
        Guid.Data4[4], Guid.Data4[5], Guid.Data4[6], Guid.Data4[7]);
    if (!NT_SUCCESS(Status))
        return Status;
    for (Index = 0; Index < 39; ++Index)
        GuidWide[Index] = (WCHAR)(UCHAR)GuidText[Index];
    return STATUS_SUCCESS;
}

static NTSTATUS
BcdEnumerateOneEntry(
    _In_ PBOOT_STORE_BCDREG_CONTEXT BootStore,
    _In_reads_bytes_(16) const UCHAR GuidBytes[16],
    _In_ PENUM_BOOT_ENTRIES_ROUTINE EnumBootEntriesRoutine,
    _In_opt_ PVOID Parameter)
{
    union
    {
        ULONGLONG Alignment;
        UCHAR Buffer[FIELD_OFFSET(BOOT_STORE_ENTRY, OsOptions) +
                     sizeof(BCD_NTOS_OPTIONS)];
    } EntryStorage;
    PBOOT_STORE_ENTRY Entry = (PBOOT_STORE_ENTRY)EntryStorage.Buffer;
    PBCD_NTOS_OPTIONS Options = (PBCD_NTOS_OPTIONS)Entry->OsOptions;
    CHAR GuidText[39];
    WCHAR GuidWide[39];
    PCWSTR FriendlyName, ApplicationPath, SystemRoot, LoadOptions;
    WCHAR FriendlyBuffer[MAX_PATH], ApplicationBuffer[MAX_PATH], RootBuffer[MAX_PATH];
    WCHAR OptionsBuffer[2048];
    RC95BCD_VALUE TypeValue, ApplicationDevice, OsDevice;
    RC95BCD_ELEMENT_VIEW DeviceElement;
    uint32_t ObjectCell, DescriptionCell;
    ULONG TypeCode;
    NTSTATUS Status;
    RC95LDR_STATUS BcdStatus;

    Status = BcdFormatGuid(GuidBytes, GuidText, GuidWide);
    if (!NT_SUCCESS(Status))
        return Status;
    BcdStatus = Rc95BcdFindObject(&BootStore->Hive, GuidText, &ObjectCell);
    if (BcdStatus != Rc95LdrSuccess)
        return STATUS_REGISTRY_CORRUPT;
    BcdStatus = Rc95BcdFindSubKey(&BootStore->Hive, ObjectCell,
                                  "Description", &DescriptionCell);
    if (BcdStatus == Rc95LdrSuccess)
        BcdStatus = Rc95BcdFindValue(&BootStore->Hive, DescriptionCell,
                                     "Type", &TypeValue);
    if (BcdStatus != Rc95LdrSuccess || TypeValue.Type != 4u ||
        TypeValue.Length != sizeof(ULONG))
        return STATUS_REGISTRY_CORRUPT;
    TypeCode = Rc95LdrReadU32(TypeValue.Data);
    if (TypeCode != 0x10200003u)
        return STATUS_SUCCESS; /* Other BCD application types are not OS entries. */

    BcdStatus = Rc95BcdFindElement(&BootStore->Hive, ObjectCell,
                                   0x11000001u, &ApplicationDevice);
    if (BcdStatus == Rc95LdrSuccess)
        BcdStatus = Rc95BcdFindElement(&BootStore->Hive, ObjectCell,
                                       0x21000001u, &OsDevice);
    if (BcdStatus != Rc95LdrSuccess)
        return STATUS_REGISTRY_CORRUPT;
    BcdStatus = Rc95BcdDecodeElement(0x11000001u, &ApplicationDevice,
                                     &DeviceElement);
    if (BcdStatus != Rc95LdrSuccess ||
        DeviceElement.Kind != Rc95BcdElementDevice)
        return STATUS_REGISTRY_CORRUPT;
    BcdStatus = Rc95BcdDecodeElement(0x21000001u, &OsDevice,
                                     &DeviceElement);
    if (BcdStatus != Rc95LdrSuccess ||
        DeviceElement.Kind != Rc95BcdElementDevice)
        return STATUS_REGISTRY_CORRUPT;

    Status = BcdGetStringElement(&BootStore->Hive, ObjectCell,
                                 0x12000004u, FriendlyBuffer, ARRAYSIZE(FriendlyBuffer), &FriendlyName, FALSE);
    if (!NT_SUCCESS(Status)) return Status;
    Status = BcdGetStringElement(&BootStore->Hive, ObjectCell,
                                 0x12000002u, ApplicationBuffer, ARRAYSIZE(ApplicationBuffer), &ApplicationPath, TRUE);
    if (!NT_SUCCESS(Status)) return Status;
    Status = BcdGetStringElement(&BootStore->Hive, ObjectCell,
                                 0x22000002u, RootBuffer, ARRAYSIZE(RootBuffer), &SystemRoot, TRUE);
    if (!NT_SUCCESS(Status)) return Status;
    Status = BcdGetStringElement(&BootStore->Hive, ObjectCell,
                                 0x12000030u, OptionsBuffer, ARRAYSIZE(OptionsBuffer), &LoadOptions, FALSE);
    if (!NT_SUCCESS(Status)) return Status;

    RtlZeroMemory(&EntryStorage, sizeof(EntryStorage));
    Entry->Version = BootMgr;
    Entry->BootEntryKey = MAKESTRKEY(GuidWide);
    Entry->FriendlyName = FriendlyName ? FriendlyName : L"Windows";
    Entry->BootFilePath = ApplicationPath;
    Entry->OsOptionsLength = sizeof(*Options);
    RtlCopyMemory(Options->Signature, BCD_NTOS_OPTIONS_SIGNATURE,
                  sizeof(Options->Signature));
    RtlCopyMemory(Options->ObjectGuid, GuidText, sizeof(Options->ObjectGuid));
    Options->ApplicationDevice = ApplicationDevice.Data;
    Options->ApplicationDeviceLength = ApplicationDevice.Length;
    Options->OsDevice = OsDevice.Data;
    Options->OsDeviceLength = OsDevice.Length;
    Options->ApplicationPath = ApplicationPath;
    Options->SystemRoot = SystemRoot;
    Options->OsLoadOptions = LoadOptions;

    return EnumBootEntriesRoutine(BootMgr, Entry, Parameter);
}

static NTSTATUS
BcdEnumerateBootEntries(
    IN PVOID Handle,
    IN PENUM_BOOT_ENTRIES_ROUTINE EnumBootEntriesRoutine,
    IN PVOID Parameter OPTIONAL)
{
    PBOOT_STORE_BCDREG_CONTEXT BootStore =
        (PBOOT_STORE_BCDREG_CONTEXT)Handle;
    static const CHAR BootManagerGuid[] =
        "{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
    RC95BCD_VALUE DefaultValue, OrderValue;
    RC95BCD_ELEMENT_VIEW DefaultElement, OrderElement;
    uint32_t BootManagerCell;
    ULONG Index, Prior;
    NTSTATUS Status;
    RC95LDR_STATUS BcdStatus;
    BOOLEAN HasDefault = FALSE;

    if (BootStore == NULL || EnumBootEntriesRoutine == NULL)
        return STATUS_INVALID_PARAMETER;
    BcdStatus = Rc95BcdFindObject(&BootStore->Hive, BootManagerGuid,
                                 &BootManagerCell);
    if (BcdStatus != Rc95LdrSuccess)
        return STATUS_REGISTRY_CORRUPT;

    BcdStatus = Rc95BcdFindElement(&BootStore->Hive, BootManagerCell,
                                   0x23000003u, &DefaultValue);
    if (BcdStatus == Rc95LdrSuccess)
    {
        BcdStatus = Rc95BcdDecodeElement(0x23000003u, &DefaultValue,
                                         &DefaultElement);
        if (BcdStatus != Rc95LdrSuccess ||
            DefaultElement.Kind != Rc95BcdElementObject)
            return STATUS_REGISTRY_CORRUPT;
        HasDefault = TRUE;
    }
    else if (BcdStatus != Rc95LdrNotFound)
        return STATUS_REGISTRY_CORRUPT;

    BcdStatus = Rc95BcdFindElement(&BootStore->Hive, BootManagerCell,
                                   0x24000001u, &OrderValue);
    if (BcdStatus == Rc95LdrSuccess)
    {
        BcdStatus = Rc95BcdDecodeElement(0x24000001u, &OrderValue,
                                         &OrderElement);
        if (BcdStatus != Rc95LdrSuccess ||
            OrderElement.Kind != Rc95BcdElementObjectList)
            return STATUS_REGISTRY_CORRUPT;
        for (Index = 0; Index < OrderElement.ItemCount; ++Index)
        {
            const UCHAR *Guid = OrderElement.Items + Index * 16u;
            for (Prior = 0; Prior < Index; ++Prior)
                if (RtlCompareMemory(OrderElement.Items + Prior * 16u,
                                    Guid, 16u) == 16u)
                    return STATUS_REGISTRY_CORRUPT;
            Status = BcdEnumerateOneEntry(BootStore, Guid,
                                          EnumBootEntriesRoutine, Parameter);
            if (!NT_SUCCESS(Status))
                return Status;
        }
        if (HasDefault)
        {
            for (Index = 0; Index < OrderElement.ItemCount; ++Index)
                if (RtlCompareMemory(OrderElement.Items + Index * 16u,
                                     DefaultElement.Data, 16u) == 16u)
                    return STATUS_SUCCESS;
            return BcdEnumerateOneEntry(BootStore, DefaultElement.Data,
                                        EnumBootEntriesRoutine, Parameter);
        }
        return STATUS_SUCCESS;
    }
    if (BcdStatus != Rc95LdrNotFound)
        return STATUS_REGISTRY_CORRUPT;
    if (HasDefault)
        return BcdEnumerateOneEntry(BootStore, DefaultElement.Data,
                                    EnumBootEntriesRoutine, Parameter);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Selectively changes the attributes of a file.
 *
 * @param[in]   FileHandle
 * Handle to an opened file for which to change its attributes.
 *
 * @param[in]   MaskAttributes
 * A mask specifying which attributes to change; any other attributes
 * will be maintained as they are. If this parameter is zero, all of
 * the attributes in *Attributes will be changed.
 *
 * @param[in,out]   Attributes
 * In input, specifies the new attributes to set. Attributes that
 * are not set, but are specified in MaskAttributes, are removed.
 * In output, receives the original attributes of the file.
 *
 * @return
 * STATUS_SUCCESS if the attributes were successfully changed,
 * or a failure code if an error happened.
 **/
static NTSTATUS
ProtectFile(
    _In_ HANDLE FileHandle,
    _In_ ULONG MaskAttributes,
    _Inout_ PULONG Attributes)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK IoStatusBlock;
    FILE_BASIC_INFORMATION FileInfo;
    ULONG OldAttributes;

    /* Retrieve the original file attributes */
    Status = NtQueryInformationFile(FileHandle,
                                    &IoStatusBlock,
                                    &FileInfo,
                                    sizeof(FileInfo),
                                    FileBasicInformation);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtQueryInformationFile() failed (Status 0x%08lx)\n", Status);
        return Status;
    }
    OldAttributes = FileInfo.FileAttributes;

    /* Modify the attributes and return the old ones */
    if (MaskAttributes)
        FileInfo.FileAttributes = (OldAttributes & ~MaskAttributes) | (*Attributes & MaskAttributes);
    else
        FileInfo.FileAttributes = *Attributes;

    *Attributes = OldAttributes;

    /* Set the new file attributes */
    Status = NtSetInformationFile(FileHandle,
                                  &IoStatusBlock,
                                  &FileInfo,
                                  sizeof(FileInfo),
                                  FileBasicInformation);
    if (!NT_SUCCESS(Status))
        DPRINT1("NtSetInformationFile() failed (Status 0x%08lx)\n", Status);

    return Status;
}

static NTSTATUS
CloseIniBootLoaderStore(
    _In_ PVOID Handle)
{
    /* Set or remove SYSTEM, HIDDEN and READONLY attributes */
    static const ULONG ProtectAttribs =
        (FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY);

    PBOOT_STORE_INI_CONTEXT BootStore = (PBOOT_STORE_INI_CONTEXT)Handle;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG FileAttribs;

    ASSERT(BootStore);

    /* If the INI file was opened in read-only mode, skip saving */
    if (BootStore->Header.ReadOnly)
        goto Quit;

    /* If the INI file was already opened because it already existed, unprotect it */
    if (BootStore->SectionHandle)
    {
        FileAttribs = 0;
        Status = ProtectFile(BootStore->FileHandle, ProtectAttribs, &FileAttribs);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Could not unprotect INI boot store (Status 0x%08lx)\n", Status);
            goto Quit;
        }
    }

    IniCacheSaveByHandle(BootStore->IniCache, BootStore->FileHandle);

    /* Re-protect the INI file */
    FileAttribs = ProtectAttribs;
    if (BootStore->Header.Type == FreeLdr)
    {
        // NOTE: CORE-19575: For the time being, don't add READONLY for ease
        // of testing and modifying files, but it won't always stay this way.
	FileAttribs &= ~FILE_ATTRIBUTE_READONLY;
    }
    /*Status =*/ ProtectFile(BootStore->FileHandle, FileAttribs, &FileAttribs);
    Status = STATUS_SUCCESS; // Ignore the status and just succeed.

Quit:
    IniCacheDestroy(BootStore->IniCache);

#if 0
    if (BootStore->SectionHandle)
    {
        /* Finally, unmap and close the file */
        UnMapAndCloseFile(BootStore->FileHandle,
                          BootStore->SectionHandle,
                          BootStore->ViewBase);
    }
    else // if (BootStore->FileHandle)
#endif
    {
        /* Just close the file we have opened for creation */
        NtClose(BootStore->FileHandle);
    }

    /* Finally, free the boot store structure */
    RtlFreeHeap(ProcessHeap, 0, BootStore);
    return Status;
}


NTSTATUS
OpenBootStoreByHandle(
    _Out_ PVOID* Handle,
    _In_ HANDLE PartitionDirectoryHandle, // _In_opt_
    _In_ BOOT_STORE_TYPE Type,
    _In_ BOOT_STORE_OPENMODE OpenMode,
    _In_ BOOT_STORE_ACCESS Access)
{
    /* The BCD backend opens and validates the binary hive separately. */

    if (Type >= BldrTypeMax)
        return STATUS_INVALID_PARAMETER;
    if (Type == BootMgr)
    {
        if ((OpenMode == BS_CreateNew || OpenMode == BS_CreateAlways ||
             OpenMode == BS_RecreateExisting) && !(Access & BS_WriteAccess))
            return STATUS_ACCESS_DENIED;
        if (OpenMode != BS_CheckExisting && !(Access & BS_ReadAccess))
            return STATUS_ACCESS_DENIED;
        return OpenBcdBootLoaderStore(Handle, PartitionDirectoryHandle,
                                      Type, OpenMode, Access);
    }
    if (NtosBootLoaders[Type].Type >= BldrTypeMax)
        return STATUS_NOT_SUPPORTED;

    /*
     * Verify the access modes to perform the open actions.
     * The operating system may allow e.g. file creation even with
     * read-only access, but we do not allow this because we want
     * to protect any existing boot store file in case the caller
     * specified such an open mode.
     */
    // if ((OpenMode == BS_CheckExisting) && !(Access & BS_ReadAccess))
    //     return STATUS_ACCESS_DENIED;
    if ((OpenMode == BS_CreateNew || OpenMode == BS_CreateAlways || OpenMode == BS_RecreateExisting) && !(Access & BS_WriteAccess))
        return STATUS_ACCESS_DENIED;
    if ((OpenMode == BS_OpenExisting || OpenMode == BS_OpenAlways) && !(Access & BS_ReadWriteAccess))
        return STATUS_ACCESS_DENIED;

    return NtosBootLoaders[Type].OpenBootStore(Handle,
                                               PartitionDirectoryHandle,
                                               Type,
                                               OpenMode,
                                               Access);
}

NTSTATUS
OpenBootStore_UStr(
    _Out_ PVOID* Handle,
    _In_ PUNICODE_STRING SystemPartitionPath,
    _In_ BOOT_STORE_TYPE Type,
    _In_ BOOT_STORE_OPENMODE OpenMode,
    _In_ BOOT_STORE_ACCESS Access)
{
    NTSTATUS Status;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE PartitionDirectoryHandle;
    WCHAR RootPath[MAX_PATH];
    UNICODE_STRING Name;
    ACCESS_MASK DirectoryAccess = FILE_LIST_DIRECTORY | FILE_TRAVERSE | SYNCHRONIZE;

    /* The BCD backend opens and validates the binary hive separately. */

    if (Type >= BldrTypeMax || NtosBootLoaders[Type].Type >= BldrTypeMax)
    {
        DPRINT1("Loader type %d is currently unsupported!\n", Type);
        return STATUS_NOT_SUPPORTED;
    }

    /* A bare native volume name opens the volume device, not its root
     * directory. BCD child paths are relative to a filesystem directory. */
    if (Type == BootMgr)
    {
        SIZE_T Count = SystemPartitionPath->Length / sizeof(WCHAR);
        if (!Count || Count >= ARRAYSIZE(RootPath) - 1)
            return STATUS_NAME_TOO_LONG;
        RtlCopyMemory(RootPath, SystemPartitionPath->Buffer, SystemPartitionPath->Length);
        if (RootPath[Count - 1] != L'\\') RootPath[Count++] = L'\\';
        RootPath[Count] = UNICODE_NULL;
        RtlInitUnicodeString(&Name, RootPath);
        SystemPartitionPath = &Name;
    }
    if (Access & BS_WriteAccess)
        DirectoryAccess |= FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY;
    /* Open SystemPartition */
    InitializeObjectAttributes(&ObjectAttributes,
                               SystemPartitionPath,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);
    Status = NtOpenFile(&PartitionDirectoryHandle,
                        DirectoryAccess,
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_DIRECTORY_FILE /* | FILE_OPEN_FOR_BACKUP_INTENT */);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to open SystemPartition '%wZ' (Status 0x%08lx)\n",
                SystemPartitionPath, Status);
        return Status;
    }

    Status = OpenBootStoreByHandle(Handle,
                                   PartitionDirectoryHandle,
                                   Type,
                                   OpenMode,
                                   Access);

    /* Done! */
    NtClose(PartitionDirectoryHandle);
    return Status;
}

NTSTATUS
OpenBootStore(
    _Out_ PVOID* Handle,
    _In_ PCWSTR SystemPartition,
    _In_ BOOT_STORE_TYPE Type,
    _In_ BOOT_STORE_OPENMODE OpenMode,
    _In_ BOOT_STORE_ACCESS Access)
{
    UNICODE_STRING SystemPartitionPath;
    RtlInitUnicodeString(&SystemPartitionPath, SystemPartition);
    return OpenBootStore_UStr(Handle,
                              &SystemPartitionPath,
                              Type,
                              OpenMode,
                              Access);
}

NTSTATUS
CloseBootStore(
    _In_ PVOID Handle)
{
    PBOOT_STORE_CONTEXT BootStore = (PBOOT_STORE_CONTEXT)Handle;

    if (!BootStore)
        return STATUS_INVALID_PARAMETER;

    /* The BCD backend opens and validates the binary hive separately. */

    if (BootStore->Type >= BldrTypeMax)
        return STATUS_INVALID_PARAMETER;
    if (BootStore->Type == BootMgr)
        return CloseBcdBootLoaderStore(Handle);
    if (NtosBootLoaders[BootStore->Type].Type >= BldrTypeMax)
        return STATUS_NOT_SUPPORTED;

    return NtosBootLoaders[BootStore->Type].CloseBootStore(Handle /* BootStore */);
}


static
NTSTATUS
CreateNTOSEntry(
    IN PBOOT_STORE_INI_CONTEXT BootStore,
    IN ULONG_PTR BootEntryKey,
    IN PBOOT_STORE_ENTRY BootEntry)
{
    PINI_SECTION IniSection;
    PCWSTR Section = (PCWSTR)BootEntryKey;

    /* Insert the entry into the "Operating Systems" section */
    IniAddKey(BootStore->OsIniSection, Section, BootEntry->FriendlyName);

    /* Create a new section */
    IniSection = IniAddSection(BootStore->IniCache, Section);

    if (BootEntry->OsOptionsLength >= sizeof(NTOS_OPTIONS) &&
        RtlCompareMemory(&BootEntry->OsOptions /* Signature */,
                         NTOS_OPTIONS_SIGNATURE,
                         RTL_FIELD_SIZE(NTOS_OPTIONS, Signature)) ==
                         RTL_FIELD_SIZE(NTOS_OPTIONS, Signature))
    {
        PNTOS_OPTIONS Options = (PNTOS_OPTIONS)&BootEntry->OsOptions;

        /* BootType, SystemPath and Options */
        IniAddKey(IniSection, L"BootType", L"Windows");
        IniAddKey(IniSection, L"SystemPath", Options->OsLoadPath);
        IniAddKey(IniSection, L"Options", Options->OsLoadOptions);
    }
    else
    if (BootEntry->OsOptionsLength >= sizeof(BOOTSECTOR_OPTIONS) &&
        RtlCompareMemory(&BootEntry->OsOptions /* Signature */,
                         BOOTSECTOR_OPTIONS_SIGNATURE,
                         RTL_FIELD_SIZE(BOOTSECTOR_OPTIONS, Signature)) ==
                         RTL_FIELD_SIZE(BOOTSECTOR_OPTIONS, Signature))
    {
        PBOOTSECTOR_OPTIONS Options = (PBOOTSECTOR_OPTIONS)&BootEntry->OsOptions;

        /* BootType, BootPath and BootSector */
        IniAddKey(IniSection, L"BootType", L"BootSector");
        IniAddKey(IniSection, L"BootPath", Options->BootPath);
        IniAddKey(IniSection, L"BootSectorFile", Options->FileName);
    }
    else
    {
        // DPRINT1("Unsupported BootType %lu/'%*.s'\n",
                // BootEntry->OsOptionsLength, 8, &BootEntry->OsOptions);
        DPRINT1("Unsupported BootType %lu\n", BootEntry->OsOptionsLength);
    }

    return STATUS_SUCCESS;
}

static int
BcdGuidHexValue(CHAR Character)
{
    if (Character >= '0' && Character <= '9') return Character - '0';
    if (Character >= 'a' && Character <= 'f') return Character - 'a' + 10;
    if (Character >= 'A' && Character <= 'F') return Character - 'A' + 10;
    return -1;
}

static NTSTATUS
BcdParseGuidText(
    _In_reads_(39) const CHAR GuidText[39],
    _Out_writes_bytes_(16) UCHAR GuidBytes[16])
{
    UCHAR TextBytes[16];
    ULONG Count = 0, Index;
    int HighNibble = -1;

    if (GuidText == NULL || GuidBytes == NULL ||
        GuidText[0] != '{' || GuidText[37] != '}' ||
        GuidText[38] != '\0')
        return STATUS_INVALID_PARAMETER;

    for (Index = 1; Index < 37; ++Index)
    {
        int Value;
        if (Index == 9 || Index == 14 || Index == 19 || Index == 24)
        {
            if (GuidText[Index] != '-' || HighNibble != -1)
                return STATUS_INVALID_PARAMETER;
            continue;
        }
        Value = BcdGuidHexValue(GuidText[Index]);
        if (Value < 0)
            return STATUS_INVALID_PARAMETER;
        if (HighNibble < 0)
            HighNibble = Value;
        else
        {
            if (Count >= RTL_NUMBER_OF(TextBytes))
                return STATUS_INVALID_PARAMETER;
            TextBytes[Count++] = (UCHAR)((HighNibble << 4) | Value);
            HighNibble = -1;
        }
    }
    if (Count != RTL_NUMBER_OF(TextBytes) || HighNibble != -1)
        return STATUS_INVALID_PARAMETER;

    GuidBytes[0] = TextBytes[3];
    GuidBytes[1] = TextBytes[2];
    GuidBytes[2] = TextBytes[1];
    GuidBytes[3] = TextBytes[0];
    GuidBytes[4] = TextBytes[5];
    GuidBytes[5] = TextBytes[4];
    GuidBytes[6] = TextBytes[7];
    GuidBytes[7] = TextBytes[6];
    RtlCopyMemory(GuidBytes + 8, TextBytes + 8, 8);
    return STATUS_SUCCESS;
}

static NTSTATUS
BcdGetUtf16Length(
    _In_ PCWSTR String,
    _In_ size_t MaximumCharacters,
    _Out_ size_t *ByteLength)
{
    size_t Characters;
    NTSTATUS Status;
    if (String == NULL || ByteLength == NULL)
        return STATUS_INVALID_PARAMETER;
    Status = RtlStringCchLengthW(String, MaximumCharacters, &Characters);
    if (!NT_SUCCESS(Status))
        return STATUS_NAME_TOO_LONG;
    if (Characters >= MAXULONG / sizeof(WCHAR))
        return STATUS_NAME_TOO_LONG;
    *ByteLength = (Characters + 1u) * sizeof(WCHAR);
    return STATUS_SUCCESS;
}

static NTSTATUS
BcdValidateElementPayload(
    _In_ ULONG ElementId,
    _In_ ULONG RegistryType,
    _In_reads_bytes_(Length) const void* Data,
    _In_ ULONG Length)
{
    RC95BCD_VALUE Value;
    RC95BCD_ELEMENT_VIEW Element;
    RC95LDR_STATUS Status;
    Value.Data = (const uint8_t*)Data;
    Value.Length = Length;
    Value.Type = RegistryType;
    Value.KeyCell = 0;
    Value.ValueCell = 0;
    Status = Rc95BcdDecodeElement(ElementId, &Value, &Element);
    return BcdNtStatusFromRc95(Status);
}

static NTSTATUS
BcdValidatePartitionDevicePayload(
    _In_ ULONG ElementId,
    _In_reads_bytes_(Length) const UCHAR* Data,
    _In_ ULONG Length)
{
    RC95BCD_VALUE Value;
    RC95BCD_ELEMENT_VIEW Element;
    RC95BCD_PARTITION_DEVICE Device;
    RC95LDR_STATUS BcdStatus;
    Value.Data = Data;
    Value.Length = Length;
    Value.Type = 3u;
    Value.KeyCell = 0;
    Value.ValueCell = 0;
    BcdStatus = Rc95BcdDecodeElement(ElementId, &Value, &Element);
    if (BcdStatus == Rc95LdrSuccess)
        BcdStatus = Rc95BcdDecodePartitionDevice(&Element, &Device);
    return BcdNtStatusFromRc95(BcdStatus);
}

static NTSTATUS
BcdAddBootStoreEntry(
    _Inout_ PBOOT_STORE_BCDREG_CONTEXT Store,
    _In_ PBOOT_STORE_ENTRY BootEntry)
{
    static const CHAR BootManagerGuid[] =
        "{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
    PBCD_NTOS_OPTIONS Options;
    RC95BCD_HIVE Hive;
    RC95BCD_KEY_INFO Root;
    RC95BCD_VALUE TypeValue;
    RC95LDR_STATUS BcdStatus;
    NTSTATUS Status;
    uint32_t ObjectsCell, ObjectCell, DescriptionCell, BootManagerCell;
    size_t OriginalSize, NewSize;
    size_t FriendlyNameLength, ApplicationPathLength;
    size_t SystemRootLength, LoadOptionsLength;
    PCWSTR EffectiveLoadOptions;
    ULONG TypeCode;
    BOOLEAN ExistingObject = FALSE;
    UCHAR ObjectGuidBytes[16];

    if (Store == NULL || BootEntry == NULL ||
        BootEntry->Version != BootMgr ||
        BootEntry->OsOptionsLength < sizeof(BCD_NTOS_OPTIONS) ||
        BootEntry->FriendlyName == NULL)
        return STATUS_INVALID_PARAMETER;
    if (Store->Header.ReadOnly)
        return STATUS_ACCESS_DENIED;

    Options = (PBCD_NTOS_OPTIONS)BootEntry->OsOptions;
    if (RtlCompareMemory(Options->Signature, BCD_NTOS_OPTIONS_SIGNATURE,
                         sizeof(Options->Signature)) != sizeof(Options->Signature) ||
        Options->ObjectGuid[38] != '\0' ||
        Options->ApplicationDevice == NULL ||
        Options->OsDevice == NULL ||
        Options->ApplicationPath == NULL ||
        Options->SystemRoot == NULL)
        return STATUS_INVALID_PARAMETER;
    Status = BcdParseGuidText(Options->ObjectGuid, ObjectGuidBytes);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = BcdGetUtf16Length(BootEntry->FriendlyName, MAX_PATH,
                                &FriendlyNameLength);
    if (!NT_SUCCESS(Status)) return Status;
    Status = BcdGetUtf16Length(Options->ApplicationPath, MAX_PATH,
                               &ApplicationPathLength);
    if (!NT_SUCCESS(Status)) return Status;
    Status = BcdGetUtf16Length(Options->SystemRoot, MAX_PATH,
                               &SystemRootLength);
    if (!NT_SUCCESS(Status)) return Status;
    EffectiveLoadOptions = Options->OsLoadOptions ?
                            Options->OsLoadOptions : L"";
    Status = BcdGetUtf16Length(EffectiveLoadOptions, 2048,
                               &LoadOptionsLength);
    if (!NT_SUCCESS(Status)) return Status;

    Status = BcdValidatePartitionDevicePayload(0x11000001u,
        Options->ApplicationDevice, Options->ApplicationDeviceLength);
    if (!NT_SUCCESS(Status)) return Status;
    Status = BcdValidatePartitionDevicePayload(0x21000001u,
        Options->OsDevice, Options->OsDeviceLength);
    if (!NT_SUCCESS(Status)) return Status;
    Status = BcdValidateElementPayload(0x12000002u, 3u,
        Options->ApplicationPath, (ULONG)ApplicationPathLength);
    if (!NT_SUCCESS(Status)) return Status;
    Status = BcdValidateElementPayload(0x22000002u, 3u,
        Options->SystemRoot, (ULONG)SystemRootLength);
    if (!NT_SUCCESS(Status)) return Status;
    Status = BcdValidateElementPayload(0x12000030u, 3u,
        EffectiveLoadOptions, (ULONG)LoadOptionsLength);
    if (!NT_SUCCESS(Status)) return Status;
    Status = BcdValidateElementPayload(0x12000004u, 3u,
        BootEntry->FriendlyName, (ULONG)FriendlyNameLength);
    if (!NT_SUCCESS(Status)) return Status;

    OriginalSize = Store->ImageSize;
    RtlCopyMemory(Store->VerifyBuffer, Store->Image, OriginalSize);

    /* Reserve one additional HBIN in the candidate image before creating
       keys and values. Every subsequent mutation still uses its own
       transactional scratch copy. */
    BcdStatus = Rc95BcdGrowHiveBins(Store->Image, Store->BufferCapacity,
        Store->Scratch, Store->BufferCapacity, 0x10000u, &NewSize);
    if (BcdStatus != Rc95LdrSuccess)
    {
        Status = BcdNtStatusFromRc95(BcdStatus);
        goto Rollback;
    }
    Store->ImageSize = NewSize;
    BcdStatus = Rc95BcdOpenHive(Store->Image, Store->ImageSize, &Hive);
    if (BcdStatus != Rc95LdrSuccess)
    {
        Status = BcdNtStatusFromRc95(BcdStatus);
        goto Rollback;
    }
    BcdStatus = Rc95BcdGetRootKey(&Hive, &Root);
    if (BcdStatus != Rc95LdrSuccess)
    {
        Status = STATUS_REGISTRY_CORRUPT;
        goto Rollback;
    }
    BcdStatus = Rc95BcdFindSubKey(&Hive, Root.Cell, "Objects", &ObjectsCell);
    if (BcdStatus != Rc95LdrSuccess)
    {
        Status = STATUS_REGISTRY_CORRUPT;
        goto Rollback;
    }

    BcdStatus = Rc95BcdFindObject(&Hive, Options->ObjectGuid, &ObjectCell);
    if (BcdStatus == Rc95LdrNotFound)
    {
        if (Options->PreserveExistingSettings && !Store->NewStore)
        {
            Status = STATUS_OBJECT_NAME_NOT_FOUND;
            goto Rollback;
        }
        BcdStatus = Rc95BcdCreateWindowsLoaderObject(
            Store->Image, Store->ImageSize, Store->Scratch,
            Store->BufferCapacity, ObjectsCell, Options->ObjectGuid,
            Options->ApplicationDevice, Options->ApplicationDeviceLength,
            Options->OsDevice, Options->OsDeviceLength,
            Options->ApplicationPath, (ULONG)ApplicationPathLength,
            Options->SystemRoot, (ULONG)SystemRootLength,
            EffectiveLoadOptions, (ULONG)LoadOptionsLength, &ObjectCell);
        if (BcdStatus != Rc95LdrSuccess)
        {
            Status = BcdNtStatusFromRc95(BcdStatus);
            goto Rollback;
        }
    }
    else if (BcdStatus == Rc95LdrSuccess)
    {
        ExistingObject = TRUE;
        BcdStatus = Rc95BcdOpenHive(Store->Image, Store->ImageSize, &Hive);
        if (BcdStatus != Rc95LdrSuccess)
        {
            Status = BcdNtStatusFromRc95(BcdStatus);
            goto Rollback;
        }
        BcdStatus = Rc95BcdFindSubKey(&Hive, ObjectCell, "Description",
                                      &DescriptionCell);
        if (BcdStatus == Rc95LdrSuccess)
            BcdStatus = Rc95BcdFindValue(&Hive, DescriptionCell, "Type",
                                         &TypeValue);
        if (BcdStatus != Rc95LdrSuccess || TypeValue.Type != 4u ||
            TypeValue.Length != sizeof(ULONG))
        {
            Status = STATUS_OBJECT_TYPE_MISMATCH;
            goto Rollback;
        }
        TypeCode = Rc95LdrReadU32(TypeValue.Data);
        if (TypeCode != 0x10200003u)
        {
            Status = STATUS_OBJECT_TYPE_MISMATCH;
            goto Rollback;
        }

        BcdStatus = Rc95BcdUpsertElement(Store->Image, Store->ImageSize,
            Store->Scratch, Store->BufferCapacity, ObjectCell, 0x11000001u,
            Options->ApplicationDevice, Options->ApplicationDeviceLength);
        if (BcdStatus == Rc95LdrSuccess)
            BcdStatus = Rc95BcdUpsertElement(Store->Image, Store->ImageSize,
                Store->Scratch, Store->BufferCapacity, ObjectCell, 0x21000001u,
                Options->OsDevice, Options->OsDeviceLength);
        if (BcdStatus == Rc95LdrSuccess)
            BcdStatus = Rc95BcdUpsertElement(Store->Image, Store->ImageSize,
                Store->Scratch, Store->BufferCapacity, ObjectCell, 0x12000002u,
                Options->ApplicationPath, (ULONG)ApplicationPathLength);
        if (BcdStatus == Rc95LdrSuccess)
            BcdStatus = Rc95BcdUpsertElement(Store->Image, Store->ImageSize,
                Store->Scratch, Store->BufferCapacity, ObjectCell, 0x22000002u,
                Options->SystemRoot, (ULONG)SystemRootLength);
        if (BcdStatus == Rc95LdrSuccess && !Options->PreserveExistingSettings)
            BcdStatus = Rc95BcdUpsertElement(Store->Image, Store->ImageSize,
                Store->Scratch, Store->BufferCapacity, ObjectCell, 0x12000030u,
                EffectiveLoadOptions, (ULONG)LoadOptionsLength);
        if (BcdStatus != Rc95LdrSuccess)
        {
            Status = BcdNtStatusFromRc95(BcdStatus);
            goto Rollback;
        }
    }
    else
    {
        Status = BcdNtStatusFromRc95(BcdStatus);
        goto Rollback;
    }

    /* The canonical seed describes Setup/WinPE. An installed disk entry
       must not retain that flag when its loadoptions are personalized. */
    if (!Options->PreserveExistingSettings)
    {
        const ULONG WinPe = 0;
        BcdStatus = Rc95BcdUpsertElement(Store->Image, Store->ImageSize,
            Store->Scratch, Store->BufferCapacity, ObjectCell, 0x26000022u,
            &WinPe, sizeof(WinPe));
        if (BcdStatus != Rc95LdrSuccess)
        {
            Status = BcdNtStatusFromRc95(BcdStatus);
            goto Rollback;
        }
    }

    if (!ExistingObject || !Options->PreserveExistingSettings)
        BcdStatus = Rc95BcdUpsertElement(Store->Image, Store->ImageSize,
        Store->Scratch, Store->BufferCapacity, ObjectCell, 0x12000004u,
        BootEntry->FriendlyName, (ULONG)FriendlyNameLength);
    if (BcdStatus != Rc95LdrSuccess)
    {
        Status = BcdNtStatusFromRc95(BcdStatus);
        goto Rollback;
    }

    BcdStatus = Rc95BcdOpenHive(Store->Image, Store->ImageSize, &Hive);
    if (BcdStatus == Rc95LdrSuccess)
        BcdStatus = Rc95BcdFindObject(&Hive, BootManagerGuid, &BootManagerCell);
    if (BcdStatus == Rc95LdrSuccess && (!Options->PreserveExistingSettings || Store->NewStore))
        BcdStatus = Rc95BcdSetBootManagerSelection(Store->Image,
            Store->ImageSize, Store->Scratch, Store->BufferCapacity,
            BootManagerCell, ObjectGuidBytes);
    if (BcdStatus == Rc95LdrSuccess)
        BcdStatus = Rc95BcdValidateHiveBins(Store->Image, Store->ImageSize);
    if (BcdStatus != Rc95LdrSuccess)
    {
        Status = BcdNtStatusFromRc95(BcdStatus);
        goto Rollback;
    }

    BcdStatus = Rc95BcdOpenHive(Store->Image, Store->ImageSize, &Store->Hive);
    if (BcdStatus != Rc95LdrSuccess)
    {
        Status = BcdNtStatusFromRc95(BcdStatus);
        goto Rollback;
    }
    Store->Dirty = TRUE;
    return STATUS_SUCCESS;

Rollback:
    RtlCopyMemory(Store->Image, Store->VerifyBuffer, OriginalSize);
    Store->ImageSize = OriginalSize;
    (void)Rc95BcdOpenHive(Store->Image, Store->ImageSize, &Store->Hive);
    return Status;
}

NTSTATUS
AddBootStoreEntry(
    IN PVOID Handle,
    IN PBOOT_STORE_ENTRY BootEntry,
    IN ULONG_PTR BootEntryKey)
{
    PBOOT_STORE_CONTEXT BootStore = (PBOOT_STORE_CONTEXT)Handle;

    if (!BootStore || !BootEntry)
        return STATUS_INVALID_PARAMETER;

    /* The BCD backend opens and validates the binary hive separately. */

    //
    // FIXME!!
    //

    // if (BootStore->Type >= BldrTypeMax || NtosBootLoaders[BootStore->Type].Type >= BldrTypeMax)

    if (BootStore->Type == BootMgr)
        return BcdAddBootStoreEntry((PBOOT_STORE_BCDREG_CONTEXT)BootStore,
                                    BootEntry);
    if (BootStore->Type == FreeLdr)
    {
        if (BootEntry->Version != FreeLdr)
            return STATUS_INVALID_PARAMETER;

        return CreateNTOSEntry((PBOOT_STORE_INI_CONTEXT)BootStore,
                               BootEntryKey, BootEntry);
    }
    else
    if (BootStore->Type == NtLdr)
    {
        PNTOS_OPTIONS Options = (PNTOS_OPTIONS)&BootEntry->OsOptions;
        PWCHAR Buffer;
        ULONG BufferLength;
        PCWSTR InstallName, OsOptions;
        // ULONG InstallNameLength, OsOptionsLength;
        BOOLEAN IsNameNotQuoted;

        if (BootEntry->Version != NtLdr)
            return STATUS_INVALID_PARAMETER;

        if (BootEntry->OsOptionsLength < sizeof(NTOS_OPTIONS) ||
            RtlCompareMemory(&BootEntry->OsOptions /* Signature */,
                             NTOS_OPTIONS_SIGNATURE,
                             RTL_FIELD_SIZE(NTOS_OPTIONS, Signature)) !=
                             RTL_FIELD_SIZE(NTOS_OPTIONS, Signature))
        {
            // DPRINT1("Unsupported BootType '%S'\n", BootEntry->Version);
            DPRINT1("Unsupported BootType %lu\n", BootEntry->OsOptionsLength);
            return STATUS_SUCCESS; // STATUS_NOT_SUPPORTED;
        }

        InstallName = BootEntry->FriendlyName;
        OsOptions = Options->OsLoadOptions;

        // if (InstallNameLength == 0) InstallName = NULL;
        // if (OsOptionsLength == 0) OsOptions = NULL;

        IsNameNotQuoted = (InstallName[0] != L'\"' || InstallName[wcslen(InstallName)-1] != L'\"');

        BufferLength = (IsNameNotQuoted ? 2 /* Quotes for FriendlyName*/ : 0) + wcslen(InstallName);
        if (OsOptions)
            BufferLength += 1 /* Space between FriendlyName and options */ + wcslen(OsOptions);
        BufferLength++; /* NULL-termination */

        Buffer = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY, BufferLength * sizeof(WCHAR));
        if (!Buffer)
            return STATUS_INSUFFICIENT_RESOURCES;

        *Buffer = UNICODE_NULL;
        if (IsNameNotQuoted) RtlStringCchCatW(Buffer, BufferLength, L"\"");
        RtlStringCchCatW(Buffer, BufferLength, InstallName);
        if (IsNameNotQuoted) RtlStringCchCatW(Buffer, BufferLength, L"\"");
        if (OsOptions)
        {
            RtlStringCchCatW(Buffer, BufferLength, L" ");
            RtlStringCchCatW(Buffer, BufferLength, OsOptions);
        }

        /* Insert the entry into the "Operating Systems" section */
        IniAddKey(((PBOOT_STORE_INI_CONTEXT)BootStore)->OsIniSection,
                  Options->OsLoadPath, Buffer);

        RtlFreeHeap(ProcessHeap, 0, Buffer);
        return STATUS_SUCCESS;
    }
    else
    {
        DPRINT1("Loader type %d is currently unsupported!\n", BootStore->Type);
        return STATUS_NOT_SUPPORTED;
    }
}

NTSTATUS
DeleteBootStoreEntry(
    IN PVOID Handle,
    IN ULONG_PTR BootEntryKey)
{
    PBOOT_STORE_CONTEXT BootStore = (PBOOT_STORE_CONTEXT)Handle;

    if (!BootStore)
        return STATUS_INVALID_PARAMETER;

    /* The BCD backend opens and validates the binary hive separately. */

    //
    // FIXME!!
    //

    // if (BootStore->Type >= BldrTypeMax || NtosBootLoaders[BootStore->Type].Type >= BldrTypeMax)
    if (BootStore->Type != FreeLdr)
    {
        DPRINT1("Loader type %d is currently unsupported!\n", BootStore->Type);
        return STATUS_NOT_SUPPORTED;
    }

    // FIXME! This function needs my INI library rewrite to be implemented!!
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
ModifyBootStoreEntry(
    IN PVOID Handle,
    IN PBOOT_STORE_ENTRY BootEntry)
{
    PBOOT_STORE_CONTEXT BootStore = (PBOOT_STORE_CONTEXT)Handle;

    if (!BootStore || !BootEntry)
        return STATUS_INVALID_PARAMETER;

    /* The BCD backend opens and validates the binary hive separately. */

    //
    // FIXME!!
    //

    // if (BootStore->Type >= BldrTypeMax || NtosBootLoaders[BootStore->Type].Type >= BldrTypeMax)
    if (BootStore->Type == BootMgr)
        return BcdAddBootStoreEntry((PBOOT_STORE_BCDREG_CONTEXT)BootStore,
                                    BootEntry);

    if (BootStore->Type != FreeLdr)
    {
        DPRINT1("Loader type %d is currently unsupported!\n", BootStore->Type);
        return STATUS_NOT_SUPPORTED;
    }

    // FIXME! This function needs my INI library rewrite to operate properly!!
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
QueryBootStoreEntry(
    IN PVOID Handle,
    IN ULONG_PTR BootEntryKey,
    OUT PBOOT_STORE_ENTRY BootEntry) // Technically this should be PBOOT_STORE_ENTRY*
{
    PBOOT_STORE_CONTEXT BootStore = (PBOOT_STORE_CONTEXT)Handle;

    if (!BootStore)
        return STATUS_INVALID_PARAMETER;

    /* The BCD backend opens and validates the binary hive separately. */

    //
    // FIXME!!
    //

    // if (BootStore->Type >= BldrTypeMax || NtosBootLoaders[BootStore->Type].Type >= BldrTypeMax)
    if (BootStore->Type != FreeLdr)
    {
        DPRINT1("Loader type %d is currently unsupported!\n", BootStore->Type);
        return STATUS_NOT_SUPPORTED;
    }

    // FIXME! This function needs my INI library rewrite to be implemented!!
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
QueryBootStoreOptions(
    IN PVOID Handle,
    IN OUT PBOOT_STORE_OPTIONS BootOptions
/* , IN PULONG BootOptionsLength */ )
{
    PBOOT_STORE_CONTEXT BootStore = (PBOOT_STORE_CONTEXT)Handle;
    if (BootStore == NULL || BootOptions == NULL)
        return STATUS_INVALID_PARAMETER;

    BootOptions->Timeout = 0;
    BootOptions->CurrentBootEntryKey = 0;
    BootOptions->NextBootEntryKey = 0;

    if (BootStore->Type == BootMgr)
    {
        PBOOT_STORE_BCDREG_CONTEXT BcdStore =
            (PBOOT_STORE_BCDREG_CONTEXT)BootStore;
        static const CHAR BootManagerGuid[] =
            "{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
        RC95BCD_VALUE Value;
        RC95BCD_ELEMENT_VIEW Element;
        uint32_t BootManagerCell;
        RC95LDR_STATUS BcdStatus;

        BcdStatus = Rc95BcdFindObject(&BcdStore->Hive, BootManagerGuid,
                                      &BootManagerCell);
        if (BcdStatus != Rc95LdrSuccess)
            return STATUS_REGISTRY_CORRUPT;

        BcdStatus = Rc95BcdFindElement(&BcdStore->Hive, BootManagerCell,
                                       0x25000004u, &Value);
        if (BcdStatus == Rc95LdrSuccess)
        {
            BcdStatus = Rc95BcdDecodeElement(0x25000004u, &Value, &Element);
            if (BcdStatus != Rc95LdrSuccess ||
                Element.Kind != Rc95BcdElementInteger ||
                Element.IntegerValue > MAXULONG)
                return STATUS_REGISTRY_CORRUPT;
            BootOptions->Timeout = (ULONG)Element.IntegerValue;
        }
        else if (BcdStatus != Rc95LdrNotFound)
            return STATUS_REGISTRY_CORRUPT;

        BcdStatus = Rc95BcdFindElement(&BcdStore->Hive, BootManagerCell,
                                       0x23000003u, &Value);
        if (BcdStatus == Rc95LdrSuccess)
        {
            BcdStatus = Rc95BcdDecodeElement(0x23000003u, &Value, &Element);
            if (BcdStatus != Rc95LdrSuccess ||
                Element.Kind != Rc95BcdElementObject)
                return STATUS_REGISTRY_CORRUPT;
            {
                CHAR GuidText[39];
                NTSTATUS Status = BcdFormatGuid(Value.Data, GuidText,
                                                BcdStore->DefaultGuid);
                if (!NT_SUCCESS(Status)) return Status;
            }
            BootOptions->NextBootEntryKey =
                MAKESTRKEY(BcdStore->DefaultGuid);
        }
        else if (BcdStatus != Rc95LdrNotFound)
            return STATUS_REGISTRY_CORRUPT;
        return STATUS_SUCCESS;
    }

    if (BootStore->Type != FreeLdr && BootStore->Type != NtLdr)
        return STATUS_NOT_SUPPORTED;

    {
        PCWSTR TimeoutStr;
        if (IniGetKey(((PBOOT_STORE_INI_CONTEXT)BootStore)->OptionsIniSection,
                      BootOptionNames[BootStore->Type][BO_TimeOut],
                      &TimeoutStr) && TimeoutStr)
            BootOptions->Timeout = _wtoi(TimeoutStr);
        IniGetKey(((PBOOT_STORE_INI_CONTEXT)BootStore)->OptionsIniSection,
                  BootOptionNames[BootStore->Type][BO_DefaultOS],
                  (PCWSTR*)&BootOptions->NextBootEntryKey);
    }
    return STATUS_SUCCESS;
}

NTSTATUS
SetBootStoreOptions(
    IN PVOID Handle,
    IN PBOOT_STORE_OPTIONS BootOptions,
    IN ULONG FieldsToChange)
{
    PBOOT_STORE_CONTEXT BootStore = (PBOOT_STORE_CONTEXT)Handle;
    if (BootStore == NULL || BootOptions == NULL)
        return STATUS_INVALID_PARAMETER;

    if (BootStore->Type == BootMgr)
    {
        PBOOT_STORE_BCDREG_CONTEXT BcdStore =
            (PBOOT_STORE_BCDREG_CONTEXT)BootStore;
        static const CHAR BootManagerGuid[] =
            "{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
        UCHAR GuidBytes[16];
        UCHAR TimeoutBytes[8];
        CHAR GuidText[39];
        PCWSTR GuidWide;
        size_t GuidCharacters;
        uint32_t BootManagerCell, LoaderCell, LoaderDescriptionCell;
        ULONG Index;
        RC95BCD_VALUE LoaderTypeValue;
        size_t OriginalSize, NewSize;
        RC95BCD_HIVE Hive;
        RC95LDR_STATUS BcdStatus;
        NTSTATUS Status = STATUS_SUCCESS;
        uint64_t TimeoutValue = BootOptions->Timeout;

        if (BcdStore->Header.ReadOnly)
            return STATUS_ACCESS_DENIED;
        if ((FieldsToChange & BOOT_OPTIONS_NEXT_BOOTENTRY_KEY) != 0)
        {
            GuidWide = (PCWSTR)BootOptions->NextBootEntryKey;
            if (GuidWide == NULL)
                return STATUS_INVALID_PARAMETER;
            Status = RtlStringCchLengthW(GuidWide, 39, &GuidCharacters);
            if (!NT_SUCCESS(Status) || GuidCharacters != 38)
                return STATUS_INVALID_PARAMETER;
            for (Index = 0; Index < 38; ++Index)
            {
                if (GuidWide[Index] > 0x7f)
                    return STATUS_INVALID_PARAMETER;
                GuidText[Index] = (CHAR)GuidWide[Index];
            }
            GuidText[38] = '\0';
            Status = BcdParseGuidText(GuidText, GuidBytes);
            if (!NT_SUCCESS(Status)) return Status;
        }

        if (FieldsToChange & ~(BOOT_OPTIONS_TIMEOUT |
                               BOOT_OPTIONS_NEXT_BOOTENTRY_KEY))
            return STATUS_INVALID_PARAMETER;
        OriginalSize = BcdStore->ImageSize;
        RtlCopyMemory(BcdStore->VerifyBuffer, BcdStore->Image, OriginalSize);
        if (FieldsToChange != 0)
        {
            BcdStatus = Rc95BcdGrowHiveBins(BcdStore->Image,
                BcdStore->BufferCapacity, BcdStore->Scratch,
                BcdStore->BufferCapacity, 0x10000u, &NewSize);
            if (BcdStatus == Rc95LdrSuccess)
                BcdStore->ImageSize = NewSize;
            else
                Status = BcdNtStatusFromRc95(BcdStatus);
        }
        if (NT_SUCCESS(Status) && (FieldsToChange & BOOT_OPTIONS_TIMEOUT))
        {
            for (Index = 0; Index < sizeof(TimeoutBytes); ++Index)
                TimeoutBytes[Index] = (UCHAR)(TimeoutValue >> (Index * 8));
            BcdStatus = Rc95BcdOpenHive(BcdStore->Image,
                BcdStore->ImageSize, &Hive);
            if (BcdStatus == Rc95LdrSuccess)
                BcdStatus = Rc95BcdFindObject(&Hive, BootManagerGuid,
                                               &BootManagerCell);
            if (BcdStatus == Rc95LdrSuccess)
                BcdStatus = Rc95BcdUpsertElement(BcdStore->Image,
                    BcdStore->ImageSize, BcdStore->Scratch,
                    BcdStore->BufferCapacity, BootManagerCell, 0x25000004u,
                    TimeoutBytes, sizeof(TimeoutBytes));
            if (BcdStatus != Rc95LdrSuccess)
                Status = BcdNtStatusFromRc95(BcdStatus);
        }
        if (NT_SUCCESS(Status) &&
            (FieldsToChange & BOOT_OPTIONS_NEXT_BOOTENTRY_KEY))
        {
            BcdStatus = Rc95BcdOpenHive(BcdStore->Image,
                BcdStore->ImageSize, &Hive);
            if (BcdStatus == Rc95LdrSuccess)
                BcdStatus = Rc95BcdFindObject(&Hive, BootManagerGuid,
                                               &BootManagerCell);
            if (BcdStatus == Rc95LdrSuccess)
                BcdStatus = Rc95BcdFindObject(&Hive, GuidText, &LoaderCell);
            if (BcdStatus == Rc95LdrSuccess)
                BcdStatus = Rc95BcdFindSubKey(&Hive, LoaderCell,
                    "Description", &LoaderDescriptionCell);
            if (BcdStatus == Rc95LdrSuccess)
                BcdStatus = Rc95BcdFindValue(&Hive, LoaderDescriptionCell,
                    "Type", &LoaderTypeValue);
            if (BcdStatus == Rc95LdrSuccess &&
                (LoaderTypeValue.Type != 4u ||
                 LoaderTypeValue.Length != sizeof(ULONG) ||
                 Rc95LdrReadU32(LoaderTypeValue.Data) != 0x10200003u))
                BcdStatus = Rc95LdrCorruptData;
            if (BcdStatus == Rc95LdrSuccess)
                BcdStatus = Rc95BcdSetBootManagerSelection(
                    BcdStore->Image, BcdStore->ImageSize,
                    BcdStore->Scratch, BcdStore->BufferCapacity,
                    BootManagerCell, GuidBytes);
            if (BcdStatus != Rc95LdrSuccess)
                Status = BcdNtStatusFromRc95(BcdStatus);
        }
        if (NT_SUCCESS(Status))
        {
            BcdStatus = Rc95BcdValidateHiveBins(BcdStore->Image,
                                                BcdStore->ImageSize);
            if (BcdStatus == Rc95LdrSuccess)
                BcdStatus = Rc95BcdOpenHive(BcdStore->Image,
                    BcdStore->ImageSize, &BcdStore->Hive);
            if (BcdStatus != Rc95LdrSuccess)
                Status = BcdNtStatusFromRc95(BcdStatus);
        }
        if (!NT_SUCCESS(Status))
        {
            RtlCopyMemory(BcdStore->Image, BcdStore->VerifyBuffer,
                          OriginalSize);
            BcdStore->ImageSize = OriginalSize;
            (void)Rc95BcdOpenHive(BcdStore->Image, OriginalSize,
                                  &BcdStore->Hive);
            return Status;
        }
        if (FieldsToChange != 0)
            BcdStore->Dirty = TRUE;
        return STATUS_SUCCESS;
    }

    if (BootStore->Type != FreeLdr && BootStore->Type != NtLdr)
        return STATUS_NOT_SUPPORTED;

    if (FieldsToChange & BOOT_OPTIONS_TIMEOUT)
    {
        WCHAR TimeoutStr[15];
        RtlStringCchPrintfW(TimeoutStr, ARRAYSIZE(TimeoutStr), L"%d",
                            BootOptions->Timeout);
        IniAddKey(((PBOOT_STORE_INI_CONTEXT)BootStore)->OptionsIniSection,
                  BootOptionNames[BootStore->Type][BO_TimeOut], TimeoutStr);
    }
    if (FieldsToChange & BOOT_OPTIONS_NEXT_BOOTENTRY_KEY)
    {
        IniAddKey(((PBOOT_STORE_INI_CONTEXT)BootStore)->OptionsIniSection,
                  BootOptionNames[BootStore->Type][BO_DefaultOS],
                  (PCWSTR)BootOptions->NextBootEntryKey);
    }
    return STATUS_SUCCESS;
}


static NTSTATUS
FreeLdrEnumerateBootEntries(
    IN PBOOT_STORE_INI_CONTEXT BootStore,
//  IN ULONG Flags, // Determine which data to retrieve
    IN PENUM_BOOT_ENTRIES_ROUTINE EnumBootEntriesRoutine,
    IN PVOID Parameter OPTIONAL)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PINICACHEITERATOR Iterator;
    PINI_SECTION OsIniSection;
    PCWSTR SectionName, KeyData;
    UCHAR xxBootEntry[FIELD_OFFSET(BOOT_STORE_ENTRY, OsOptions) +
                      max(sizeof(NTOS_OPTIONS), sizeof(BOOTSECTOR_OPTIONS))];
    PBOOT_STORE_ENTRY BootEntry = (PBOOT_STORE_ENTRY)&xxBootEntry;
    PWCHAR Buffer;

    /* Enumerate all the valid installations listed in the "Operating Systems" section */
    Iterator = IniFindFirstValue(BootStore->OsIniSection, &SectionName, &KeyData);
    if (!Iterator) return STATUS_SUCCESS;
    do
    {
        PCWSTR InstallName;
        ULONG InstallNameLength;

        /* Poor-man quotes removal (improvement over bootsup.c:UpdateFreeLoaderIni) */
        if (*KeyData == L'"')
        {
            /* Quoted name, copy up to the closing quote */
            PWCHAR End = wcschr(KeyData + 1, L'"');

            if (End)
            {
                /* Skip the first quote */
                InstallName = KeyData + 1;
                InstallNameLength = End - InstallName;
            }
            else // if (!End)
            {
                /* No corresponding closing quote, so we include the first one in the InstallName */
                InstallName = KeyData;
                InstallNameLength = wcslen(InstallName);
            }
            if (InstallNameLength == 0) InstallName = NULL;
        }
        else
        {
            /* Non-quoted name, copy everything */
            InstallName = KeyData;
            InstallNameLength = wcslen(InstallName);
            if (InstallNameLength == 0) InstallName = NULL;
        }

        /* Allocate the temporary buffer */
        Buffer = NULL;
        if (InstallNameLength)
            Buffer = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY, (InstallNameLength + 1) * sizeof(WCHAR));
        if (Buffer)
        {
            RtlCopyMemory(Buffer, InstallName, InstallNameLength * sizeof(WCHAR));
            Buffer[InstallNameLength] = UNICODE_NULL;
            InstallName = Buffer;
        }

        DPRINT("Boot entry '%S' in OS section '%S'\n", InstallName, SectionName);

        BootEntry->Version = FreeLdr;
        BootEntry->BootEntryKey = MAKESTRKEY(SectionName);
        BootEntry->FriendlyName = InstallName;
        BootEntry->BootFilePath = NULL;
        BootEntry->OsOptionsLength = 0;

        /* Search for an existing boot entry section */
        OsIniSection = IniGetSection(BootStore->IniCache, SectionName);
        if (!OsIniSection)
            goto DoEnum;

        /* Check for supported boot type */
        if (!IniGetKey(OsIniSection, L"BootType", &KeyData) || !KeyData)
        {
            /* Certainly not a ReactOS installation */
            DPRINT1("No BootType value present\n");
            goto DoEnum;
        }

        // TODO: What to do with "Windows" ; "WindowsNT40" ; "ReactOSSetup" ?
        if ((_wcsicmp(KeyData, L"Windows")     == 0) ||
            (_wcsicmp(KeyData, L"\"Windows\"") == 0))
        {
            /* BootType is Windows */
            PNTOS_OPTIONS Options = (PNTOS_OPTIONS)&BootEntry->OsOptions;

            DPRINT("This is a '%S' boot entry\n", KeyData);

            BootEntry->OsOptionsLength = sizeof(NTOS_OPTIONS);
            RtlCopyMemory(Options->Signature,
                          NTOS_OPTIONS_SIGNATURE,
                          RTL_FIELD_SIZE(NTOS_OPTIONS, Signature));

            // BootEntry->BootFilePath = NULL;

            /* Check its SystemPath */
            Options->OsLoadPath = NULL;
            if (IniGetKey(OsIniSection, L"SystemPath", &KeyData))
                Options->OsLoadPath = KeyData;
            // KeyData == SystemRoot;

            /* Check the optional Options */
            Options->OsLoadOptions = NULL;
            if (IniGetKey(OsIniSection, L"Options", &KeyData))
                Options->OsLoadOptions = KeyData;
        }
        else
        if ((_wcsicmp(KeyData, L"BootSector")     == 0) ||
            (_wcsicmp(KeyData, L"\"BootSector\"") == 0))
        {
            /* BootType is BootSector */
            PBOOTSECTOR_OPTIONS Options = (PBOOTSECTOR_OPTIONS)&BootEntry->OsOptions;

            DPRINT("This is a '%S' boot entry\n", KeyData);

            BootEntry->OsOptionsLength = sizeof(BOOTSECTOR_OPTIONS);
            RtlCopyMemory(Options->Signature,
                          BOOTSECTOR_OPTIONS_SIGNATURE,
                          RTL_FIELD_SIZE(BOOTSECTOR_OPTIONS, Signature));

            // BootEntry->BootFilePath = NULL;

            /* Check its BootPath */
            Options->BootPath = NULL;
            if (IniGetKey(OsIniSection, L"BootPath", &KeyData))
                Options->BootPath = KeyData;

            /* Check its BootSector */
            Options->FileName = NULL;
            if (IniGetKey(OsIniSection, L"BootSectorFile", &KeyData))
                Options->FileName = KeyData;
        }
        else
        {
            DPRINT1("Unrecognized BootType value '%S'\n", KeyData);
            // goto DoEnum;
        }

DoEnum:
        /* Call the user enumeration routine callback */
        Status = EnumBootEntriesRoutine(FreeLdr, BootEntry, Parameter);

        /* Free temporary buffers */
        if (Buffer)
            RtlFreeHeap(ProcessHeap, 0, Buffer);

        /* Stop the enumeration if needed */
        if (!NT_SUCCESS(Status))
            break;
    }
    while (IniFindNextValue(Iterator, &SectionName, &KeyData));

    IniFindClose(Iterator);
    return Status;
}

static NTSTATUS
NtLdrEnumerateBootEntries(
    IN PBOOT_STORE_INI_CONTEXT BootStore,
//  IN ULONG Flags, // Determine which data to retrieve
    IN PENUM_BOOT_ENTRIES_ROUTINE EnumBootEntriesRoutine,
    IN PVOID Parameter OPTIONAL)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PINICACHEITERATOR Iterator;
    PCWSTR SectionName, KeyData;
    UCHAR xxBootEntry[FIELD_OFFSET(BOOT_STORE_ENTRY, OsOptions) + sizeof(NTOS_OPTIONS)];
    PBOOT_STORE_ENTRY BootEntry = (PBOOT_STORE_ENTRY)&xxBootEntry;
    PNTOS_OPTIONS Options = (PNTOS_OPTIONS)&BootEntry->OsOptions;
    PWCHAR Buffer;
    ULONG BufferLength;

    /* Enumerate all the valid installations */
    Iterator = IniFindFirstValue(BootStore->OsIniSection, &SectionName, &KeyData);
    if (!Iterator) return STATUS_SUCCESS;
    do
    {
        PCWSTR InstallName, OsOptions;
        ULONG InstallNameLength, OsOptionsLength;

        /* Poor-man quotes removal (improvement over bootsup.c:UpdateFreeLoaderIni) */
        if (*KeyData == L'"')
        {
            /* Quoted name, copy up to the closing quote */
            OsOptions = wcschr(KeyData + 1, L'"');

            /* Retrieve the starting point of the installation name and the OS options */
            if (OsOptions)
            {
                /* Skip the first quote */
                InstallName = KeyData + 1;
                InstallNameLength = OsOptions - InstallName;
                if (InstallNameLength == 0) InstallName = NULL;

                /* Skip the ending quote (if found) */
                ++OsOptions;

                /* Skip any whitespace */
                while (iswspace(*OsOptions)) ++OsOptions;
                /* Get its final length */
                OsOptionsLength = wcslen(OsOptions);
                if (OsOptionsLength == 0) OsOptions = NULL;
            }
            else
            {
                /* No corresponding closing quote, so we include the first one in the InstallName */
                InstallName = KeyData;
                InstallNameLength = wcslen(InstallName);
                if (InstallNameLength == 0) InstallName = NULL;

                /* There are no OS options */
                // OsOptions = NULL;
                OsOptionsLength = 0;
            }
        }
        else
        {
            /* Non-quoted name, copy everything */

            /* Retrieve the starting point of the installation name */
            InstallName = KeyData;
            InstallNameLength = wcslen(InstallName);
            if (InstallNameLength == 0) InstallName = NULL;

            /* There are no OS options */
            OsOptions = NULL;
            OsOptionsLength = 0;
        }

        /* Allocate the temporary buffer */
        Buffer = NULL;
        BufferLength = (InstallNameLength + OsOptionsLength) * sizeof(WCHAR);
        if (BufferLength)
            Buffer = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY, BufferLength + 2*sizeof(UNICODE_NULL));
        if (Buffer)
        {
            PWCHAR ptr;

            /* Copy the installation name, and make InstallName point into the buffer */
            if (InstallName && InstallNameLength)
            {
                ptr = Buffer;
                RtlCopyMemory(ptr, InstallName, InstallNameLength * sizeof(WCHAR));
                ptr[InstallNameLength] = UNICODE_NULL;
                InstallName = ptr;
            }

            /* Copy the OS options, and make OsOptions point into the buffer */
            if (OsOptions && OsOptionsLength)
            {
                ptr = Buffer + InstallNameLength + 1;
                RtlCopyMemory(ptr, OsOptions, OsOptionsLength * sizeof(WCHAR));
                ptr[OsOptionsLength] = UNICODE_NULL;
                OsOptions = ptr;
            }
        }

        DPRINT1("Boot entry '%S' in OS section (path) '%S'\n", InstallName, SectionName);
        // SectionName == SystemRoot;

        BootEntry->Version = NtLdr;
        BootEntry->BootEntryKey = 0; // FIXME??
        BootEntry->FriendlyName = InstallName;
        BootEntry->BootFilePath = NULL;

        BootEntry->OsOptionsLength = sizeof(NTOS_OPTIONS);
        RtlCopyMemory(Options->Signature,
                      NTOS_OPTIONS_SIGNATURE,
                      RTL_FIELD_SIZE(NTOS_OPTIONS, Signature));

        Options->OsLoadPath    = SectionName;
        Options->OsLoadOptions = OsOptions;

        /* Call the user enumeration routine callback */
        Status = EnumBootEntriesRoutine(NtLdr, BootEntry, Parameter);

        /* Free temporary buffers */
        if (Buffer)
            RtlFreeHeap(ProcessHeap, 0, Buffer);

        /* Stop the enumeration if needed */
        if (!NT_SUCCESS(Status))
            break;
    }
    while (IniFindNextValue(Iterator, &SectionName, &KeyData));

    IniFindClose(Iterator);
    return Status;
}

NTSTATUS
EnumerateBootStoreEntries(
    IN PVOID Handle,
//  IN ULONG Flags, // Determine which data to retrieve
    IN PENUM_BOOT_ENTRIES_ROUTINE EnumBootEntriesRoutine,
    IN PVOID Parameter OPTIONAL)
{
    PBOOT_STORE_CONTEXT BootStore = (PBOOT_STORE_CONTEXT)Handle;

    if (!BootStore)
        return STATUS_INVALID_PARAMETER;

    if (BootStore->Type >= BldrTypeMax || NtosBootLoaders[BootStore->Type].Type >= BldrTypeMax)
    {
        DPRINT1("Loader type %d is currently unsupported!\n", BootStore->Type);
        return STATUS_NOT_SUPPORTED;
    }

    return NtosBootLoaders[BootStore->Type].EnumBootStoreEntries(
                (PBOOT_STORE_INI_CONTEXT)BootStore, // Flags,
                EnumBootEntriesRoutine, Parameter);
}

/* EOF */
