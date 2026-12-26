/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         BSD - See COPYING.ARM in the top level directory
 * FILE:            ntoskrnl/io/iomgr/ramdisk.c
 * PURPOSE:         Allows booting from RAM disk
 * PROGRAMMERS:     ReactOS Portable Systems Group
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#include <initguid.h>
#include <ntddrdsk.h>
#include <reactos/drivers/wimfs.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

extern KEVENT PiEnumerationFinished;

/* Parse an exact decimal boot option without accepting overflow or suffixes. */
static BOOLEAN
IopWimOption(PCSTR Options, PCSTR Name, PULONGLONG Value)
{
    SIZE_T Length = strlen(Name);
    BOOLEAN Found = FALSE;
    ULONGLONG Number;
    while (*Options)
    {
        while (*Options == ' ' || *Options == '\t') ++Options;
        if (*Options == '/') ++Options;
        if (!_strnicmp(Options, Name, Length) && Options[Length] == '=')
        {
            if (Found) return FALSE;
            Options += Length + 1;
            if (*Options < '0' || *Options > '9') return FALSE;
            Number = 0;
            while (*Options >= '0' && *Options <= '9')
            {
                ULONG Digit = *Options++ - '0';
                if (Number > ((ULONGLONG)-1 - Digit) / 10) return FALSE;
                Number = Number * 10 + Digit;
            }
            if (*Options && *Options != ' ' && *Options != '\t') return FALSE;
            *Value = Number;
            Found = TRUE;
        }
        while (*Options && *Options != ' ' && *Options != '\t') ++Options;
    }
    return Found;
}

/* Validate the physical backing against the reserved loader memory map.
 * Do not map arbitrary physical addresses supplied in boot options. */
static NTSTATUS
IopValidateWimBacking(PLOADER_PARAMETER_BLOCK LoaderBlock,
                      PULONGLONG Base, PULONGLONG Length, PULONG ImageIndex)
{
    ULONGLONG Index, Offset, FirstPage, Pages;
    PLIST_ENTRY Head, Entry;
    PMEMORY_ALLOCATION_DESCRIPTOR Descriptor;
    PCSTR Options = LoaderBlock->LoadOptions;
    if (!Options ||
        !IopWimOption(Options, "RC95WIMBASE", Base) ||
        !IopWimOption(Options, "RC95WIMINDEX", &Index) ||
        !IopWimOption(Options, "RDIMAGELENGTH", Length) ||
        !IopWimOption(Options, "RDIMAGEOFFSET", &Offset) ||
        Offset || !*Base || (*Base & (PAGE_SIZE - 1)) ||
        *Length < 208 || *Length > 1024ULL * 1024 * 1024 ||
        !Index || Index > MAXULONG || *Base > (ULONGLONG)-1 - *Length)
        return STATUS_INVALID_PARAMETER;
    FirstPage = *Base >> PAGE_SHIFT;
    Pages = (*Length + PAGE_SIZE - 1) >> PAGE_SHIFT;
    Head = &LoaderBlock->MemoryDescriptorListHead;
    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        Descriptor = CONTAINING_RECORD(Entry, MEMORY_ALLOCATION_DESCRIPTOR, ListEntry);
        if (Descriptor->MemoryType == LoaderXIPRom &&
            FirstPage >= Descriptor->BasePage &&
            FirstPage - Descriptor->BasePage < Descriptor->PageCount &&
            Pages <= Descriptor->PageCount - (FirstPage - Descriptor->BasePage))
        {
            *ImageIndex = (ULONG)Index;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_INVALID_PARAMETER;
}

/* FUNCTIONS ******************************************************************/

CODE_SEG("INIT")
NTSTATUS
NTAPI
IopStartRamdisk(IN PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    PMEMORY_ALLOCATION_DESCRIPTOR MemoryDescriptor;
    NTSTATUS Status;
    PCHAR CommandLine, Offset, OffsetValue, Length, LengthValue;
    HANDLE DriverHandle;
    RAMDISK_CREATE_INPUT RamdiskCreate;
    IO_STATUS_BLOCK IoStatusBlock;
    UNICODE_STRING GuidString, SymbolicLinkName, ObjectName, DeviceString;
    PLIST_ENTRY ListHead, NextEntry;
    OBJECT_ATTRIBUTES ObjectAttributes;
    WCHAR SourceString[54];

    ULONGLONG WimBase = 0, WimLength = 0;
    ULONG WimIndex = 0;
    if (LoaderBlock->LoadOptions &&
        (strstr(LoaderBlock->LoadOptions, "RC95WIMBASE=") ||
         strstr(LoaderBlock->LoadOptions, "RC95WIMINDEX=")))
    {
        Status = IopValidateWimBacking(LoaderBlock, &WimBase, &WimLength, &WimIndex);
        if (!NT_SUCCESS(Status)) return Status;
        if ((WimBase >> PAGE_SHIFT) > MAXULONG) return STATUS_NOT_SUPPORTED;
    }

    //
    // Scan memory descriptors
    //
    MemoryDescriptor = NULL;
    ListHead = &LoaderBlock->MemoryDescriptorListHead;
    NextEntry = ListHead->Flink;
    while (NextEntry != ListHead)
    {
        //
        // Get the descriptor
        //
        MemoryDescriptor = CONTAINING_RECORD(NextEntry,
                                             MEMORY_ALLOCATION_DESCRIPTOR,
                                             ListEntry);

        //
        // Needs to be a ROM/RAM descriptor
        //
        if (MemoryDescriptor->MemoryType == LoaderXIPRom) break;

        //
        // Keep trying
        //
        NextEntry = NextEntry->Flink;
    }

    //
    // Nothing found?
    //
    if (NextEntry == ListHead)
    {
        //
        // Bugcheck -- no data
        //
        KeBugCheckEx(RAMDISK_BOOT_INITIALIZATION_FAILED,
                     RD_NO_XIPROM_DESCRIPTOR,
                     STATUS_INVALID_PARAMETER,
                     0,
                     0);
    }

    //
    // Setup the input buffer
    //
    RtlZeroMemory(&RamdiskCreate, sizeof(RamdiskCreate));
    RamdiskCreate.Version = sizeof(RamdiskCreate);
    RamdiskCreate.DiskType = RAMDISK_BOOT_DISK;
    RamdiskCreate.BasePage = MemoryDescriptor->BasePage;
    RamdiskCreate.DiskOffset = 0;
    RamdiskCreate.DiskLength.QuadPart = MemoryDescriptor->PageCount << PAGE_SHIFT;
    RamdiskCreate.DiskGuid = RAMDISK_BOOTDISK_GUID;
    RamdiskCreate.DriveLetter = L'C';
    RamdiskCreate.Options.Fixed = TRUE;

    //
    // Check for commandline parameters
    //
    CommandLine = LoaderBlock->LoadOptions;
    if (CommandLine)
    {
        //
        // Make everything upper case
        //
        _strupr(CommandLine);

        //
        // Check for offset parameter
        //
        Offset = strstr(CommandLine, "RDIMAGEOFFSET");
        if (Offset)
        {
            //
            // Get to the actual value
            //
            OffsetValue = strstr(Offset, "=");
            if (OffsetValue)
            {
                //
                // Set the offset
                //
                RamdiskCreate.DiskOffset = atol(OffsetValue + 1);
            }
        }

        //
        // Reduce the disk length
        //
        RamdiskCreate.DiskLength.QuadPart -= RamdiskCreate.DiskOffset;

        //
        // Check for length parameter
        //
        Length = strstr(CommandLine, "RDIMAGELENGTH");
        if (Length)
        {
            //
            // Get to the actual value
            //
            LengthValue = strstr(Length, "=");
            if (LengthValue)
            {
                //
                // Set the offset
                //
                RamdiskCreate.DiskLength.QuadPart = _atoi64(LengthValue + 1);
            }
        }
    }

    if (WimIndex)
    {
        GUID Identity = WIMFS_RAMDISK_GUID_INIT;
        Identity.Data1 = WimIndex;
        RamdiskCreate.DiskGuid = Identity;
        RamdiskCreate.BasePage = (ULONG)(WimBase >> PAGE_SHIFT);
        RamdiskCreate.DiskOffset = 0;
        RamdiskCreate.DiskLength.QuadPart = (WimLength + 511) & ~511ULL;
        RamdiskCreate.Options.Readonly = TRUE;
    }

    //
    // Setup object attributes
    //
    RtlInitUnicodeString(&ObjectName, L"\\Device\\Ramdisk");
    InitializeObjectAttributes(&ObjectAttributes,
                               &ObjectName,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);

    //
    // Open a handle to the driver
    //
    Status = ZwOpenFile(&DriverHandle,
                        GENERIC_ALL | SYNCHRONIZE,
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (!(NT_SUCCESS(Status)) || !(NT_SUCCESS(IoStatusBlock.Status)))
    {
        //
        // Bugcheck -- no driver
        //
        KeBugCheckEx(RAMDISK_BOOT_INITIALIZATION_FAILED,
                     RD_NO_RAMDISK_DRIVER,
                     IoStatusBlock.Status,
                     0,
                     0);
    }

    //
    // Send create command
    //
    Status = ZwDeviceIoControlFile(DriverHandle,
                                   NULL,
                                   NULL,
                                   NULL,
                                   &IoStatusBlock,
                                   FSCTL_CREATE_RAM_DISK,
                                   &RamdiskCreate,
                                   sizeof(RamdiskCreate),
                                   NULL,
                                   0);
    ZwClose(DriverHandle);
    if (!(NT_SUCCESS(Status)) || !(NT_SUCCESS(IoStatusBlock.Status)))
    {
        //
        // Bugcheck -- driver failed
        //
        KeBugCheckEx(RAMDISK_BOOT_INITIALIZATION_FAILED,
                     RD_FSCTL_FAILED,
                     IoStatusBlock.Status,
                     0,
                     0);
    }

    //
    // Convert the GUID
    //
    Status = RtlStringFromGUID(&RamdiskCreate.DiskGuid, &GuidString);
    if (!NT_SUCCESS(Status))
    {
        //
        // Bugcheck -- GUID convert failed
        //
        KeBugCheckEx(RAMDISK_BOOT_INITIALIZATION_FAILED,
                     RD_GUID_CONVERT_FAILED,
                     Status,
                     0,
                     0);
    }

    //
    // Build the symbolic link name and target
    //
    _snwprintf(SourceString,
               sizeof(SourceString)/sizeof(WCHAR),
               L"\\Device\\Ramdisk%wZ",
               &GuidString);
    SymbolicLinkName.Length = 38;
    SymbolicLinkName.MaximumLength = 38 + sizeof(UNICODE_NULL);
    SymbolicLinkName.Buffer = L"\\ArcName\\ramdisk(0)";

    //
    // Create the symbolic link
    //
    RtlInitUnicodeString(&DeviceString, SourceString);
    /* Preserve advisory provenance before publishing the boot ARC link.
     * Missing or malformed hints do not change boot routing. */
    if (WimIndex && LoaderBlock->LoadOptions)
    {
        PCSTR Cursor = LoaderBlock->LoadOptions;
        WIMFS_SOURCE_HINT Hint;
        BOOLEAN Found = FALSE, Invalid = FALSE;
        RtlZeroMemory(&Hint, sizeof(Hint));
        Hint.Version = WIMFS_SOURCE_HINT_VERSION;
        Hint.Size = sizeof(Hint);
        while (*Cursor)
        {
            ULONG Count = 0;
            while (*Cursor == ' ' || *Cursor == '\t') ++Cursor;
            if (*Cursor == '/') ++Cursor;
            if (!_strnicmp(Cursor, "RC95WIMSOURCEHINT=", 18))
            {
                if (Found) { Invalid = TRUE; break; }
                Found = TRUE;
                Cursor += 18;
                while (*Cursor && *Cursor != ' ' && *Cursor != '\t')
                {
                    CHAR Ch = *Cursor++;
                    if (Count >= sizeof(Hint.ArcPath) - 1 ||
                        !((Ch >= 'a' && Ch <= 'z') || (Ch >= 'A' && Ch <= 'Z') ||
                          (Ch >= '0' && Ch <= '9') || Ch == '(' || Ch == ')'))
                    { Invalid = TRUE; break; }
                    Hint.ArcPath[Count++] = Ch;
                }
                if (!Count || Invalid) { Invalid = TRUE; break; }
            }
            while (*Cursor && *Cursor != ' ' && *Cursor != '\t') ++Cursor;
        }
        if (Found && !Invalid)
        {
            HANDLE HintHandle;
            OBJECT_ATTRIBUTES HintAttributes;
            InitializeObjectAttributes(&HintAttributes, &DeviceString,
                                       OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
            Status = ZwOpenFile(&HintHandle, FILE_WRITE_DATA | SYNCHRONIZE,
                                &HintAttributes, &IoStatusBlock,
                                FILE_SHARE_READ | FILE_SHARE_WRITE,
                                FILE_SYNCHRONOUS_IO_NONALERT);
            if (NT_SUCCESS(Status))
            {
                ZwDeviceIoControlFile(HintHandle, NULL, NULL, NULL, &IoStatusBlock,
                                      IOCTL_WIMFS_SET_SOURCE_HINT,
                                      &Hint, sizeof(Hint), NULL, 0);
                ZwClose(HintHandle);
            }
        }
    }
    Status = IoCreateSymbolicLink(&SymbolicLinkName, &DeviceString);
    RtlFreeUnicodeString(&GuidString);
    if (!NT_SUCCESS(Status))
    {
        //
        // Bugcheck -- symlink create failed
        //
        KeBugCheckEx(RAMDISK_BOOT_INITIALIZATION_FAILED,
                     RD_SYMLINK_CREATE_FAILED,
                     Status,
                     0,
                     0);
    }

    //
    // ReactOS hack (drive letter should not be hardcoded, and maybe set by mountmgr.sys)
    //
    {
        ANSI_STRING AnsiPath;
        CHAR Buffer[256];
        UNICODE_STRING NtSystemRoot;
        UNICODE_STRING DriveLetter = RTL_CONSTANT_STRING(L"\\??\\X:");

        AnsiPath.Length = sprintf(Buffer, "X:%s", LoaderBlock->NtBootPathName);
        AnsiPath.MaximumLength = AnsiPath.Length + 1;
        AnsiPath.Buffer = Buffer;
        RtlInitEmptyUnicodeString(&NtSystemRoot,
                                  SharedUserData->NtSystemRoot,
                                  sizeof(SharedUserData->NtSystemRoot));
        Status = RtlAnsiStringToUnicodeString(&NtSystemRoot, &AnsiPath, FALSE);
        if (!NT_SUCCESS(Status))
        {
            KeBugCheckEx(RAMDISK_BOOT_INITIALIZATION_FAILED,
                         RD_SYSROOT_INIT_FAILED,
                         Status,
                         0,
                         0);
        }
        IoCreateSymbolicLink(&DriveLetter, &DeviceString);
    }

    //
    // Wait for ramdisk relations being initialized
    //

    KeWaitForSingleObject(&PiEnumerationFinished, Executive, KernelMode, FALSE, NULL);

    //
    // We made it
    //
    return STATUS_SUCCESS;
}
