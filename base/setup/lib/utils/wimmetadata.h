/*
 * PROJECT:    CATV 95 Setup Library
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Native image stream, hardlink and deferred metadata restoration.
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
/* Private implementation, included after the journal and stream helpers. */

#ifndef FILE_SUPPORTS_HARD_LINKS
#define FILE_SUPPORTS_HARD_LINKS 0x00400000
#endif

static NTSTATUS
WimQueryTargetFeatures(HANDLE File, WIM_PROGRESS *Progress)
{
    union {
        FILE_FS_ATTRIBUTE_INFORMATION Info;
        UCHAR Bytes[sizeof(FILE_FS_ATTRIBUTE_INFORMATION) + 64 * sizeof(WCHAR)];
    } Buffer;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    ULONG Length;
    RtlZeroMemory(&Buffer, sizeof(Buffer));
    Status = NtQueryVolumeInformationFile(File, &Io, &Buffer, sizeof(Buffer),
                                          FileFsAttributeInformation);
    if (!NT_SUCCESS(Status)) return Status;
    if (Io.Information < FIELD_OFFSET(FILE_FS_ATTRIBUTE_INFORMATION, FileSystemName))
        return STATUS_DATA_ERROR;
    Length = Buffer.Info.FileSystemNameLength;
    if (Length % sizeof(WCHAR) ||
        Length > sizeof(Buffer) - FIELD_OFFSET(FILE_FS_ATTRIBUTE_INFORMATION, FileSystemName) ||
        Length > Io.Information - FIELD_OFFSET(FILE_FS_ATTRIBUTE_INFORMATION, FileSystemName))
        return STATUS_DATA_ERROR;
    Progress->FsFeatures = Buffer.Info.FileSystemAttributes;
    /* NTFS timestamps use exact FILETIME values and its file references
     * survive basic metadata changes. FAT timestamps/slot IDs do not. */
    Progress->ExactCreation = Length == 4 * sizeof(WCHAR) &&
                              !_wcsnicmp(Buffer.Info.FileSystemName, L"NTFS", 4);
    return STATUS_SUCCESS;
}

/* WIM stores bare stream names; older RC95 archives store :name:$DATA.
 * Decode using the same strict UTF-8 component validator as normal paths. */
static NTSTATUS
WimImageStreamName(const char *Name, PWSTR Output, SIZE_T Capacity)
{
    char Bare[SETUP_WIM_PATH_CHARS];
    SIZE_T Length;
    NTSTATUS Status;
    if (!Name) return STATUS_DATA_ERROR;
    Length = strlen(Name);
    if (Length > 7 && Name[0] == ':' && !strcmp(Name + Length - 6, ":$DATA"))
    {
        if (Length - 7 >= sizeof(Bare)) return STATUS_NAME_TOO_LONG;
        RtlCopyMemory(Bare, Name + 1, Length - 7);
        Bare[Length - 7] = 0;
        Name = Bare;
    }
    Output[0] = 0;
    Status = WimAppendName(Output, Capacity, Name);
    if (!NT_SUCCESS(Status)) return Status;
    Length = wcslen(Output);
    if (Length + 8 > Capacity) return STATUS_NAME_TOO_LONG;
    RtlMoveMemory(Output + 1, Output, (Length + 1) * sizeof(WCHAR));
    Output[0] = L':';
    return RtlStringCchCatW(Output, Capacity, L":$DATA");
}

static NTSTATUS
WimWriteImageStream(WIM_READER *Reader, HANDLE File, ULONGLONG Size, BOOLEAN HasLookup,
                    size_t Lookup, const uint8_t Sha1[20], ULONG Attributes,
                    WIM_PROGRESS *Progress)
{
    WIM_LOOKUP_ENTRY Entry;
    WIM_SHA1_CONTEXT Hash;
    UCHAR Digest[20];
    PUCHAR Data = NULL;
    ULONGLONG Offset;
    SIZE_T Count, Used, i;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status = STATUS_SUCCESS;
    BOOLEAN Sparse = FALSE;
    FILE_END_OF_FILE_INFORMATION End;

    if (Size > 0x7fffffffffffffffULL || (!HasLookup && Size))
        return STATUS_FILE_CORRUPT_ERROR;
    if (HasLookup)
    {
        Status = WimStatus(WimReaderGetLookupEntry(Reader, Lookup, &Entry));
        if (!NT_SUCCESS(Status)) return Status;
        if (Entry.PartNumber != Reader->Header.PartNumber || Entry.Resource.OriginalSize != Size ||
            RtlCompareMemory(Entry.Sha1, Sha1, sizeof(Digest)) != sizeof(Digest))
            return STATUS_FILE_CORRUPT_ERROR;
    }

    /* Layout flags are optional on portable images. Native filesystem
     * drivers can decline FSCTL mutations; retain logical bytes in that
     * case rather than failing a normal FAT/NTFS installation. */
    if ((Attributes & FILE_ATTRIBUTE_COMPRESSED) &&
        (Progress->FsFeatures & FILE_FILE_COMPRESSION))
    {
        USHORT Compression = COMPRESSION_FORMAT_DEFAULT;
        Status = WimStreamControl(File, FSCTL_SET_COMPRESSION, &Compression,
                                  sizeof(Compression), NULL, 0, NULL);
        if (!NT_SUCCESS(Status) && !WimEaUnsupported(Status)) return Status;
    }
    if ((Attributes & FILE_ATTRIBUTE_SPARSE_FILE) &&
        (Progress->FsFeatures & FILE_SUPPORTS_SPARSE_FILES))
    {
        Status = WimStreamControl(File, FSCTL_SET_SPARSE, NULL, 0, NULL, 0, NULL);
        if (!NT_SUCCESS(Status) && !WimEaUnsupported(Status)) return Status;
        Sparse = NT_SUCCESS(Status);
    }
    Status = STATUS_SUCCESS;
    if (Size)
    {
        Data = WimAlloc(NULL, (SIZE_T)min(Size, (ULONGLONG)SETUP_WIM_IO_SIZE));
        if (!Data) return STATUS_NO_MEMORY;
    }
    WimSha1Initialize(&Hash);
    for (Offset = 0; Offset < Size; Offset += Count)
    {
        Status = WimPollProgress(Progress);
        if (!NT_SUCCESS(Status)) goto Done;
        Count = (SIZE_T)min(Size - Offset, (ULONGLONG)SETUP_WIM_IO_SIZE);
        Status = WimStatus(WimReaderReadResourceRange(Reader, &Entry.Resource, Offset,
                                                      Data, Count, &Used));
        if (!NT_SUCCESS(Status)) goto Done;
        if (Used != Count) { Status = STATUS_FILE_CORRUPT_ERROR; goto Done; }
        WimSha1Update(&Hash, Data, Count);
        i = 0;
        if (Sparse) while (i < Count && !Data[i]) ++i;
        if (!Sparse || i != Count)
        {
            LARGE_INTEGER Position;
            Position.QuadPart = Offset;
            Status = NtWriteFile(File, NULL, NULL, NULL, &Io, Data, (ULONG)Count, &Position, NULL);
            if (NT_SUCCESS(Status) && Io.Information != Count) Status = STATUS_DISK_FULL;
            if (!NT_SUCCESS(Status)) goto Done;
        }
        Progress->Completed += Count;
    }
    WimSha1Finalize(&Hash, Digest);
    if (HasLookup && RtlCompareMemory(Digest, Sha1, sizeof(Digest)) != sizeof(Digest))
    { Status = STATUS_FILE_CORRUPT_ERROR; goto Done; }
    if (Sparse)
    {
        End.EndOfFile.QuadPart = Size;
        Status = NtSetInformationFile(File, &Io, &End, sizeof(End), FileEndOfFileInformation);
    }
    if (NT_SUCCESS(Status)) Status = NtFlushBuffersFile(File, &Io);
    if (NT_SUCCESS(Status)) Status = WimPollProgress(Progress);
Done:
    WimFree(NULL, Data);
    return Status;
}

/* The first encountered member materializes the shared stream. Each
 * subsequent name is journaled with the canonical object's identity BEFORE
 * link creation; rollback can then distinguish it from a competing file. */
static NTSTATUS
WimCreateImageLink(PCWSTR Path, const WIM_DIRECTORY_NODE *Node,
                   WIM_PROGRESS *Progress, PBOOLEAN Linked)
{
    WIM_UNDO_ENTRY *Entry;
    HANDLE Source = NULL;
    PFILE_LINK_INFORMATION Link = NULL;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    SIZE_T NameBytes, Bytes;
    WCHAR Stage[SETUP_WIM_PATH_CHARS];
    *Linked = FALSE;
    for (Entry = Progress->Undo; Entry; Entry = Entry->Next)
        if (Entry->Canonical == Node->Identity) break;
    if (!Entry) return STATUS_SUCCESS;

    Status = WimRequireAbsent(Path);
    if (NT_SUCCESS(Status)) Status = WimStageName(Path, Stage);
    if (NT_SUCCESS(Status)) Status = WimRequireAbsent(Stage);
    if (!NT_SUCCESS(Status)) return Status;
    Status = WimOpenExisting(Entry->Path, DELETE | FILE_READ_ATTRIBUTES, &Source);
    if (!NT_SUCCESS(Status)) return Status;
    Status = WimValidateLiveObject(Source, &Entry->Identity);
    if (!NT_SUCCESS(Status)) goto Done;
    NameBytes = wcslen(Path) * sizeof(WCHAR);
    Bytes = FIELD_OFFSET(FILE_LINK_INFORMATION, FileName) + NameBytes;
    Link = WimAlloc(NULL, Bytes);
    if (!Link) { Status = STATUS_NO_MEMORY; goto Done; }
    RtlZeroMemory(Link, Bytes);
    Link->FileNameLength = (ULONG)NameBytes;
    RtlCopyMemory(Link->FileName, Path, NameBytes);
    Status = WimJournalAppend(Progress->Journal, 1, Path, NULL);
    if (NT_SUCCESS(Status)) Status = WimJournalAppend(Progress->Journal, 11, Path, Source);
    if (NT_SUCCESS(Status))
        Status = NtSetInformationFile(Source, &Io, Link, (ULONG)Bytes, FileLinkInformation);
    if (NT_SUCCESS(Status))
        Status = WimJournalAppendEx(Progress->Journal, 3, Path, Source, NULL,
                                    Entry->Desired.CreationTime.QuadPart, 0);
    if (NT_SUCCESS(Status)) *Linked = TRUE;
Done:
    WimFree(NULL, Link);
    NtClose(Source);
    return Status;
}

static NTSTATUS
WimOpenMetadataObject(const WIM_UNDO_ENTRY *Entry, ACCESS_MASK Access, PHANDLE File)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    BOOLEAN Backup = FALSE, Restore = FALSE, Security = FALSE, Ignored;
    BOOLEAN HasBackup, HasRestore, HasSecurity = FALSE;
    NTSTATUS Status;
    HasBackup = NT_SUCCESS(RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, TRUE, FALSE, &Backup));
    HasRestore = NT_SUCCESS(RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, TRUE, FALSE, &Restore));
    if (Access & ACCESS_SYSTEM_SECURITY)
        HasSecurity = NT_SUCCESS(RtlAdjustPrivilege(SE_SECURITY_PRIVILEGE, TRUE, FALSE, &Security));
    RtlInitUnicodeString(&Name, Entry->Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(File, Access | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &Attributes, &Io, FILE_SHARE_READ,
                        FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT |
                        FILE_OPEN_FOR_BACKUP_INTENT |
                        (Entry->Directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE));
    if (HasSecurity) RtlAdjustPrivilege(SE_SECURITY_PRIVILEGE, Security, FALSE, &Ignored);
    if (HasRestore) RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, Restore, FALSE, &Ignored);
    if (HasBackup) RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, Backup, FALSE, &Ignored);
    if (NT_SUCCESS(Status))
    {
        Status = WimValidateLiveObject(*File, &Entry->Identity);
        if (!NT_SUCCESS(Status)) { NtClose(*File); *File = NULL; }
    }
    return Status;
}

static SECURITY_INFORMATION
WimImageSecurityMask(const WIM_UNDO_ENTRY *Entry)
{
    SECURITY_DESCRIPTOR_RELATIVE Header;
    SECURITY_INFORMATION Mask = 0;
    RtlCopyMemory(&Header, Entry->Security, sizeof(Header));
    if (Header.Owner) Mask |= OWNER_SECURITY_INFORMATION;
    if (Header.Group) Mask |= GROUP_SECURITY_INFORMATION;
    if (Header.Control & SE_DACL_PRESENT)
        Mask |= DACL_SECURITY_INFORMATION | ((Header.Control & SE_DACL_PROTECTED) ?
                PROTECTED_DACL_SECURITY_INFORMATION : UNPROTECTED_DACL_SECURITY_INFORMATION);
    if (Header.Control & SE_SACL_PRESENT)
        Mask |= SACL_SECURITY_INFORMATION | ((Header.Control & SE_SACL_PROTECTED) ?
                PROTECTED_SACL_SECURITY_INFORMATION : UNPROTECTED_SACL_SECURITY_INFORMATION);
    return Mask;
}

/* Run only after Setup has finished its loose-file overrides, hive updates
 * and boot preparation. Reverse creation order finalizes children before
 * directories; no preexisting directory/file ACL is changed on upgrade. */
static NTSTATUS
WimFinalizeImageMetadata(WIM_UNDO_ENTRY *Entry, HANDLE Journal)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK Io;
    HANDLE File;
    WIM_JOURNAL_FRAME Root;
    WCHAR Volume[MAX_PATH];
    BOOLEAN Backup = FALSE, Restore = FALSE, Security = FALSE, Ignored;
    BOOLEAN HasBackup, HasRestore, HasSecurity;
    if (!Entry) return STATUS_SUCCESS;
    HasBackup = NT_SUCCESS(RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, TRUE, FALSE, &Backup));
    HasRestore = NT_SUCCESS(RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, TRUE, FALSE, &Restore));
    HasSecurity = NT_SUCCESS(RtlAdjustPrivilege(SE_SECURITY_PRIVILEGE, TRUE, FALSE, &Security));
    while (Entry)
    {
        if (Entry->RestoreMetadata)
        {
            SECURITY_INFORMATION Mask = Entry->Security ? WimImageSecurityMask(Entry) : 0;
            ACCESS_MASK Access = FILE_WRITE_ATTRIBUTES;
            if (Mask & (OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION)) Access |= WRITE_OWNER;
            if (Mask & DACL_SECURITY_INFORMATION) Access |= WRITE_DAC;
            if (Mask & SACL_SECURITY_INFORMATION) Access |= ACCESS_SYSTEM_SECURITY;
            if (Entry->ReparseTag) Access |= FILE_WRITE_DATA | FILE_READ_DATA;
            Status = WimOpenMetadataObject(Entry, Access, &File);
            if (!NT_SUCCESS(Status)) goto Failure;
            if (Entry->ReparseTag)
            {
                FILE_STANDARD_INFORMATION Standard;
                Status = NtQueryInformationFile(File, &Io, &Standard, sizeof(Standard), FileStandardInformation);
                if (NT_SUCCESS(Status) && !Entry->Directory && Standard.EndOfFile.QuadPart)
                    Status = STATUS_OBJECT_NAME_COLLISION;
                if (NT_SUCCESS(Status))
                    Status = WimStreamControl(File, FSCTL_SET_REPARSE_POINT, Entry->ReparseData,
                                              Entry->ReparseLength, NULL, 0, NULL);
                if (!NT_SUCCESS(Status)) { NtClose(File); goto Failure; }
            }
            Status = NtSetInformationFile(File, &Io, &Entry->Desired, sizeof(Entry->Desired), FileBasicInformation);
            /* Portable images may target a filesystem without writable
             * basic metadata. Never silently drop a native ACL. */
            if (!Entry->Security && !Entry->ReparseTag && WimEaUnsupported(Status)) Status = STATUS_SUCCESS;
            if (NT_SUCCESS(Status) && Mask)
                Status = NtSetSecurityObject(File, Mask, (PSECURITY_DESCRIPTOR)Entry->Security);
            /* The volume is flushed once after all metadata changes. */
            NtClose(File);
            if (!NT_SUCCESS(Status)) goto Failure;
        }
        Entry = Entry->Next;
    }
    Status = WimReadFrame(Journal, 0, &Root);
    if (NT_SUCCESS(Status)) Status = ResolveBootDevice(&Root.DeviceIdentity, Volume, ARRAYSIZE(Volume));
    if (NT_SUCCESS(Status)) Status = WimFlushStageVolume(Volume, &Root);
    goto Done;
Failure:
    DPRINT1("WIM final metadata failed: %S (0x%08lx)\n", Entry->Path, Status);
Done:
    if (HasSecurity) RtlAdjustPrivilege(SE_SECURITY_PRIVILEGE, Security, FALSE, &Ignored);
    if (HasRestore) RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, Restore, FALSE, &Ignored);
    if (HasBackup) RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, Backup, FALSE, &Ignored);
    return Status;
}
