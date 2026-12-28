/*
 * PROJECT:    RC95-OS WIM image utility
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Transactional image publication and native Windows metadata.
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
/* Private implementation included after the streaming extraction helpers. */

#ifdef _WIN32
static int EnablePrivilege(const char *Name)
{
    HANDLE Token;
    TOKEN_PRIVILEGES Privileges;
    int Ok = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token))
        return 0;
    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueA(NULL, Name, &Privileges.Privileges[0].Luid))
    {
        SetLastError(ERROR_SUCCESS);
        Ok = AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL) &&
             GetLastError() == ERROR_SUCCESS;
    }
    CloseHandle(Token);
    return Ok;
}

/* Validate the self-relative offsets before handing untrusted WIM bytes to
 * APIs that accept a descriptor pointer but no enclosing buffer length. */
static unsigned Read16(const uint8_t *P)
{
    return P[0] | ((unsigned)P[1] << 8);
}

static uint32_t Read32(const uint8_t *P)
{
    return Read16(P) | ((uint32_t)Read16(P + 2) << 16);
}

static int ValidateDescriptor(const uint8_t *Data, uint32_t Size)
{
    unsigned I;
    if (Size < 20 || Data[0] != SECURITY_DESCRIPTOR_REVISION ||
        !(Read16(Data + 2) & SE_SELF_RELATIVE)) return 0;
    for (I = 0; I < 4; ++I)
    {
        uint32_t Offset = Read32(Data + 4 + I * 4);
        uint32_t Length, At, Count;
        if (!Offset) continue;
        if (Offset < 20 || (Offset & 3) || Offset > Size || Size - Offset < 8) return 0;
        if (I < 2)
        {
            if (Data[Offset] != SID_REVISION || Data[Offset + 1] > SID_MAX_SUB_AUTHORITIES ||
                8u + 4u * Data[Offset + 1] > Size - Offset) return 0;
            continue;
        }
        Length = Read16(Data + Offset + 2);
        Count = Read16(Data + Offset + 4);
        if (Length < 8 || Length > Size - Offset) return 0;
        At = 8;
        while (Count--)
        {
            uint32_t AceSize;
            if (Length - At < 4) return 0;
            AceSize = Read16(Data + Offset + At + 2);
            if (AceSize < 4 || (AceSize & 3) || AceSize > Length - At) return 0;
            At += AceSize;
        }
    }
    return IsValidSecurityDescriptor((PSECURITY_DESCRIPTOR)Data);
}

static HANDLE OpenMetadata(const wchar_t *Path, DWORD Access)
{
    return CreateFileW(Path, Access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
}

static FILETIME NativeTime(uint64_t Time)
{
    FILETIME Ft;
    Ft.dwLowDateTime = (DWORD)Time;
    Ft.dwHighDateTime = (DWORD)(Time >> 32);
    return Ft;
}

static int ApplySecurity(HANDLE Handle, const uint8_t *Data, uint32_t Size)
{
    SECURITY_DESCRIPTOR_CONTROL Control;
    DWORD Revision, Flags = 0;
    PSECURITY_DESCRIPTOR Sd = (PSECURITY_DESCRIPTOR)Data;
    PSID Owner, Group;
    PACL Acl;
    BOOL Present, Defaulted;
    if (!ValidateDescriptor(Data, Size) ||
        !GetSecurityDescriptorControl(Sd, &Control, &Revision) ||
        !GetSecurityDescriptorOwner(Sd, &Owner, &Defaulted) ||
        !GetSecurityDescriptorGroup(Sd, &Group, &Defaulted) ||
        !GetSecurityDescriptorDacl(Sd, &Present, &Acl, &Defaulted)) return 0;
    if (Owner) Flags |= OWNER_SECURITY_INFORMATION;
    if (Group) Flags |= GROUP_SECURITY_INFORMATION;
    if (Present)
        Flags |= DACL_SECURITY_INFORMATION | ((Control & SE_DACL_PROTECTED) ?
                 PROTECTED_DACL_SECURITY_INFORMATION : UNPROTECTED_DACL_SECURITY_INFORMATION);
    if (!GetSecurityDescriptorSacl(Sd, &Present, &Acl, &Defaulted)) return 0;
    if (Present)
        Flags |= SACL_SECURITY_INFORMATION | ((Control & SE_SACL_PROTECTED) ?
                 PROTECTED_SACL_SECURITY_INFORMATION : UNPROTECTED_SACL_SECURITY_INFORMATION);
    /* The handle-based API does not recursively propagate inheritable ACEs
     * over the explicit descriptors of already restored child objects. */
    return !Flags || SetKernelObjectSecurity(Handle, Flags, Sd);
}

static int NativeMetadata(WIM_READER *Reader, const WIM_DIRECTORY_NODE *Root,
                          const WIM_DIRECTORY_NODE *Node, const char *Path)
{
    wchar_t Wide[WIMAGE_PATH_CAPACITY];
    HANDLE Handle;
    const uint8_t *Descriptor;
    uint32_t Size;
    DWORD Access = FILE_WRITE_ATTRIBUTES | FILE_READ_ATTRIBUTES, Returned, Attr;
    BY_HANDLE_FILE_INFORMATION Info;
    FILETIME Created = NativeTime(Node->CreationTime), Accessed = NativeTime(Node->LastAccessTime),
             Written = NativeTime(Node->LastWriteTime);
    int Ok = 0;
    if (!WidePath(Path, Wide) ||
        WimImageGetSecurity(Root, Node->SecurityId, &Descriptor, &Size) != WIM_READER_OK) return 0;
    if (Descriptor)
    {
        if (!ValidateDescriptor(Descriptor, Size)) return 0;
        Access |= WRITE_DAC | WRITE_OWNER;
        if (Read16(Descriptor + 2) & SE_SACL_PRESENT) Access |= ACCESS_SYSTEM_SECURITY;
    }
    if (Node->Attributes & (FILE_ATTRIBUTE_COMPRESSED | FILE_ATTRIBUTE_REPARSE_POINT))
        Access |= GENERIC_WRITE | GENERIC_READ;
    Handle = OpenMetadata(Wide, Access);
    if (Handle == INVALID_HANDLE_VALUE) return 0;
    if (Node->Attributes & FILE_ATTRIBUTE_COMPRESSED)
    {
        USHORT Format = COMPRESSION_FORMAT_DEFAULT;
        if (!DeviceIoControl(Handle, FSCTL_SET_COMPRESSION, &Format, sizeof(Format),
                             NULL, 0, &Returned, NULL)) goto Done;
    }
    if (!GetFileInformationByHandle(Handle, &Info)) goto Done;
    if (!(Node->Attributes & FILE_ATTRIBUTE_COMPRESSED) &&
        (Info.dwFileAttributes & FILE_ATTRIBUTE_COMPRESSED))
    {
        USHORT Format = COMPRESSION_FORMAT_NONE;
        HANDLE Compression = OpenMetadata(Wide, GENERIC_READ | GENERIC_WRITE);
        int Cleared;
        if (Compression == INVALID_HANDLE_VALUE) goto Done;
        Cleared = DeviceIoControl(Compression, FSCTL_SET_COMPRESSION, &Format, sizeof(Format),
                                  NULL, 0, &Returned, NULL);
        CloseHandle(Compression);
        if (!Cleared) goto Done;
    }
    Attr = Node->Attributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN |
             FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_TEMPORARY |
             FILE_ATTRIBUTE_NOT_CONTENT_INDEXED);
    if (!SetFileAttributesW(Wide, Attr ? Attr : FILE_ATTRIBUTE_NORMAL)) goto Done;
    if (Node->ReparseTag)
    {
        uint8_t Buffer[16384];
        size_t Used;
        if (WimImageReadReparsePoint(Reader, Node, Buffer, sizeof(Buffer), &Used) != WIM_READER_OK ||
            !DeviceIoControl(Handle, FSCTL_SET_REPARSE_POINT, Buffer, (DWORD)Used,
                             NULL, 0, &Returned, NULL)) goto Done;
    }
    if (!SetFileTime(Handle, Node->CreationTime ? &Created : NULL,
                     Node->LastAccessTime ? &Accessed : NULL, Node->LastWriteTime ? &Written : NULL)) goto Done;
    if (Descriptor && !ApplySecurity(Handle, Descriptor, Size)) goto Done;
    Ok = 1;
Done:
    CloseHandle(Handle);
    if (!Ok) fprintf(stderr, "wimage: native metadata failed for '%s' (Win32 %lu)\n",
                     Path, (unsigned long)GetLastError());
    return Ok;
}

static int NativeStreams(WIM_READER *Reader, const WIM_DIRECTORY_NODE *Node, const char *Path)
{
    size_t I;
    for (I = 0; I < Node->NamedStreamCount; ++I)
    {
        const WIM_NAMED_STREAM *Stream = &Node->NamedStreams[I];
        char Target[WIMAGE_PATH_CAPACITY], Name[WIMAGE_PATH_CAPACITY];
        const char *Bare = Stream->Name;
        size_t Length = strlen(Bare);
        /* Older WIMs stored the fully qualified :name:$DATA form. */
        if (Length > 7 && Bare[0] == ':' && !strcmp(Bare + Length - 6, ":$DATA"))
        {
            if (Length - 7 >= sizeof(Name)) return 0;
            memcpy(Name, Bare + 1, Length - 7);
            Name[Length - 7] = 0;
            Bare = Name;
        }
        if (!SafeComponent(Bare) || strlen(Path) + strlen(Bare) + 8 >= sizeof(Target)) return 0;
        strcpy(Target, Path);
        strcat(Target, ":");
        strcat(Target, Bare);
        strcat(Target, ":$DATA");
        if (!ExtractStream(Reader, Target, Stream->Size, Stream->HasLookup,
                           Stream->LookupIndex, Stream->Sha1, 0)) return 0;
    }
    return 1;
}

static int NodePath(const WIM_DIRECTORY_NODE *Node, const char *Stage, char *Path)
{
    char Parent[WIMAGE_PATH_CAPACITY];
    if (Node->Parent == Node)
    {
        strcpy(Path, Stage);
        return 1;
    }
    return NodePath(Node->Parent, Stage, Parent) &&
           BuildChildPath(Path, WIMAGE_PATH_CAPACITY, Parent, Node->Name);
}

/* All objects are created before links, attributes and ACLs are installed.
 * A reparse object is never used as a parent or followed during restoration. */
static int NativeCreate(WIM_READER *Reader, const WIM_DIRECTORY_NODE *Node, const char *Path)
{
    size_t I;
    if (Node->Attributes & (FILE_ATTRIBUTE_ENCRYPTED | FILE_ATTRIBUTE_DEVICE |
                           FILE_ATTRIBUTE_OFFLINE)) return 0;
    if (Node->ReparseTag && (Node->ChildCount || Node->NamedStreamCount || Node->MainStreamSize ||
        (Node->ReparseTag != IO_REPARSE_TAG_SYMLINK && Node->ReparseTag != IO_REPARSE_TAG_MOUNT_POINT)))
        return 0;
    if (Node->Identity != Node) return 1;
    if (Node->IsDirectory)
    {
        if (Node->Parent != Node)
        {
            wchar_t Wide[WIMAGE_PATH_CAPACITY];
            if (!WidePath(Path, Wide) || !CreateDirectoryW(Wide, NULL)) return 0;
        }
        for (I = 0; I < Node->ChildCount; ++I)
        {
            char Child[WIMAGE_PATH_CAPACITY];
            if (!BuildChildPath(Child, sizeof(Child), Path, Node->Children[I]->Name) ||
                !NativeCreate(Reader, Node->Children[I], Child)) return 0;
        }
    }
    else if (!ExtractStream(Reader, Path, Node->MainStreamSize, Node->HasMainStream,
                            Node->MainStreamLookupIndex, Node->MainSha1,
                            (Node->Attributes & FILE_ATTRIBUTE_SPARSE_FILE) ? 2 : 0)) return 0;
    return NativeStreams(Reader, Node, Path);
}

static int NativeApply(WIM_READER *Reader, WIM_DIRECTORY_NODE *Root,
                       const WIM_FILE_INDEX *Index, const char *Stage)
{
    size_t I;
    if (!NativeCreate(Reader, Root, Stage)) return 0;
    for (I = 0; I < Index->Count; ++I)
    {
        const WIM_DIRECTORY_NODE *Node = Index->Entries[I];
        if (Node->Identity != Node)
        {
            wchar_t Source[WIMAGE_PATH_CAPACITY], Link[WIMAGE_PATH_CAPACITY];
            char Path[WIMAGE_PATH_CAPACITY];
            if (!NodePath(Node, Stage, Path) || !WidePath(Path, Link) ||
                !NodePath(Node->Identity, Stage, Path) || !WidePath(Path, Source) ||
                !CreateHardLinkW(Link, Source, NULL)) return 0;
        }
    }
    /* Restore shared file metadata once per hardlink group. Directories
     * are finalized by a separate postorder tree walk. */
    for (I = 0; I < Index->Count; ++I)
    {
        const WIM_DIRECTORY_NODE *Node = Index->Entries[I];
        char Path[WIMAGE_PATH_CAPACITY];
        if (!Node->IsDirectory && Node->Identity == Node &&
            (!NodePath(Node, Stage, Path) || !NativeMetadata(Reader, Root, Node, Path))) return 0;
    }
    return 1;
}

static int NativeDirectories(WIM_READER *Reader, const WIM_DIRECTORY_NODE *Root,
                             const WIM_DIRECTORY_NODE *Node, const char *Path)
{
    size_t I;
    for (I = 0; I < Node->ChildCount; ++I)
    {
        char Child[WIMAGE_PATH_CAPACITY];
        if (!Node->Children[I]->IsDirectory) continue;
        if (!BuildChildPath(Child, sizeof(Child), Path, Node->Children[I]->Name) ||
            !NativeDirectories(Reader, Root, Node->Children[I], Child)) return 0;
    }
    return NativeMetadata(Reader, Root, Node, Path);
}
#endif

/* Remove only a stage created by this process. Never traverse reparse points
 * or symlinks. Reset private staged ACLs before cleanup if restoration failed. */
#ifdef _WIN32
static int PrivateDirectorySecurity(const wchar_t *Path, HANDLE Handle);

static int RemoveWideTree(const wchar_t *Path)
{
    DWORD Attr;
    HANDLE H;
    int Ok = 1;
    BY_HANDLE_FILE_INFORMATION Info;
    H = OpenMetadata(Path, WRITE_DAC | FILE_READ_ATTRIBUTES);
    if (H == INVALID_HANDLE_VALUE) return 0;
    if (!GetFileInformationByHandle(H, &Info)) { CloseHandle(H); return 0; }
    Attr = Info.dwFileAttributes;
    if (!PrivateDirectorySecurity(NULL, H)) Ok = 0;
    CloseHandle(H);
    SetFileAttributesW(Path, FILE_ATTRIBUTE_NORMAL);
    if (Attr & FILE_ATTRIBUTE_DIRECTORY)
    {
        if (!(Attr & FILE_ATTRIBUTE_REPARSE_POINT))
        {
            wchar_t Child[WIMAGE_PATH_CAPACITY];
            WIN32_FIND_DATAW Data;
            HANDLE Find;
            size_t Length = wcslen(Path);
            if (Length + 3 >= WIMAGE_PATH_CAPACITY) return 0;
            wcscpy(Child, Path); wcscat(Child, L"\\*");
            Find = FindFirstFileW(Child, &Data);
            if (Find == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_NOT_FOUND) return 0;
            if (Find != INVALID_HANDLE_VALUE)
            {
                do {
                    if (!wcscmp(Data.cFileName,L".") || !wcscmp(Data.cFileName,L"..")) continue;
                    if (Length + 1 + wcslen(Data.cFileName) >= WIMAGE_PATH_CAPACITY) { Ok = 0; continue; }
                    Child[Length] = L'\\'; wcscpy(Child + Length + 1, Data.cFileName);
                    if (!RemoveWideTree(Child)) Ok = 0;
                } while (FindNextFileW(Find, &Data));
                if (GetLastError() != ERROR_NO_MORE_FILES) Ok = 0;
                FindClose(Find);
            }
        }
        return RemoveDirectoryW(Path) && Ok;
    }
    return DeleteFileW(Path) && Ok;
}

static int RemoveStage(const char *Path)
{
    wchar_t Wide[WIMAGE_PATH_CAPACITY];
    return WidePath(Path, Wide) && RemoveWideTree(Wide);
}
#else
static int RemoveStage(const char *Path)
{
    struct stat St;
    DIR *Dir;
    struct dirent *Entry;
    int Ok = 1;
    if (lstat(Path, &St)) return 0;
    if (!S_ISDIR(St.st_mode)) return unlink(Path) == 0;
    Dir = opendir(Path);
    if (!Dir) return 0;
    for (;;)
    {
        char Child[WIMAGE_PATH_CAPACITY];
        errno = 0;
        Entry = readdir(Dir);
        if (!Entry) { if (errno) Ok = 0; break; }
        if (!strcmp(Entry->d_name, ".") || !strcmp(Entry->d_name, "..")) continue;
        if (snprintf(Child, sizeof(Child), "%s/%s", Path, Entry->d_name) >= (int)sizeof(Child) ||
            !RemoveStage(Child)) Ok = 0;
    }
    if (closedir(Dir)) Ok = 0;
    return rmdir(Path) == 0 && Ok;
}
#endif

#ifdef _WIN32
static int PrivateDirectorySecurity(const wchar_t *Path, HANDLE Handle)
{
    HANDLE Token;
    DWORD Needed = 0, AclBytes;
    TOKEN_USER *User = NULL;
    PACL Acl = NULL;
    SECURITY_DESCRIPTOR Sd;
    SECURITY_ATTRIBUTES Sa;
    int Ok = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token)) return 0;
    GetTokenInformation(Token, TokenUser, NULL, 0, &Needed);
    if (!Needed) goto Done;
    User = (TOKEN_USER *)malloc(Needed);
    if (!User || !GetTokenInformation(Token, TokenUser, User, Needed, &Needed)) goto Done;
    AclBytes = sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD) + GetLengthSid(User->User.Sid);
    Acl = (PACL)malloc(AclBytes);
    if (!Acl || !InitializeAcl(Acl, AclBytes, ACL_REVISION) ||
        !AddAccessAllowedAceEx(Acl, ACL_REVISION, 0, FILE_ALL_ACCESS, User->User.Sid) ||
        !InitializeSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&Sd, TRUE, Acl, FALSE) ||
        !SetSecurityDescriptorControl(&Sd, SE_DACL_PROTECTED, SE_DACL_PROTECTED)) goto Done;
    Sa.nLength = sizeof(Sa); Sa.lpSecurityDescriptor = &Sd; Sa.bInheritHandle = FALSE;
    if (Handle)
        Ok = SetKernelObjectSecurity(Handle, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, &Sd);
    else
        Ok = CreateDirectoryW(Path, &Sa);
Done:
    free(Acl); free(User); CloseHandle(Token);
    return Ok;
}
#else
/* Data is flushed by ExtractStream. Flush directories bottom-up as well,
 * before the namespace publication, on hosts supporting directory fsync. */
static int SyncDirectory(const char *Path, int Recursive)
{
    int Fd = open(Path, O_RDONLY | O_DIRECTORY
#ifdef O_NOFOLLOW
                  | O_NOFOLLOW
#endif
                  );
    int Ok = 1;
    if (Fd < 0) return 0;
    if (Recursive)
    {
        DIR *Dir = opendir(Path);
        struct dirent *Entry;
        if (!Dir) { close(Fd); return 0; }
        for (;;)
        {
            char Child[WIMAGE_PATH_CAPACITY];
            struct stat St;
            errno = 0;
            Entry = readdir(Dir);
            if (!Entry) { if (errno) Ok = 0; break; }
            if (!strcmp(Entry->d_name, ".") || !strcmp(Entry->d_name, "..")) continue;
            if (snprintf(Child, sizeof(Child), "%s/%s", Path, Entry->d_name) >= (int)sizeof(Child) ||
                lstat(Child, &St) || (S_ISDIR(St.st_mode) && !SyncDirectory(Child, 1))) { Ok = 0; break; }
        }
        if (closedir(Dir)) Ok = 0;
    }
    if (fsync(Fd)) Ok = 0;
    if (close(Fd)) Ok = 0;
    return Ok;
}
#endif

static int CreateStage(const char *Destination, char *Stage)
{
#ifdef _WIN32
    unsigned I;
    wchar_t Wide[WIMAGE_PATH_CAPACITY];
    for (I = 0; I < 128; ++I)
    {
        if (snprintf(Stage, WIMAGE_PATH_CAPACITY, "%s.wimage-%08lx-%08lx-%u", Destination,
                     (unsigned long)GetCurrentProcessId(), (unsigned long)GetTickCount(), I)
            >= WIMAGE_PATH_CAPACITY || !WidePath(Stage, Wide)) return 0;
        if (PrivateDirectorySecurity(Wide, NULL)) return 1;
        if (GetFileAttributesW(Wide) == INVALID_FILE_ATTRIBUTES) return 0;
    }
    return 0;
#else
    if (snprintf(Stage, WIMAGE_PATH_CAPACITY, "%s.wimage-XXXXXX", Destination) >= WIMAGE_PATH_CAPACITY)
        return 0;
    return mkdtemp(Stage) != NULL;
#endif
}

static int PublishStage(const char *Stage, const char *Destination)
{
#ifdef _WIN32
    wchar_t Source[WIMAGE_PATH_CAPACITY], Target[WIMAGE_PATH_CAPACITY];
    return WidePath(Stage, Source) && WidePath(Destination, Target) &&
           MoveFileExW(Source, Target, MOVEFILE_WRITE_THROUGH);
#elif defined(__linux__) && defined(SYS_renameat2)
    /* Do not replace even an empty directory created after preflight. */
    return syscall(SYS_renameat2, AT_FDCWD, Stage, AT_FDCWD, Destination, 1u /* RENAME_NOREPLACE */) == 0;
#elif defined(__APPLE__) && defined(RENAME_EXCL)
    return renamex_np(Stage, Destination, RENAME_EXCL) == 0;
#else
    fprintf(stderr, "wimage: atomic no-replace directory rename unavailable on this host\n");
    return 0;
#endif
}

static int DestinationAbsent(const char *Path)
{
#ifdef _WIN32
    wchar_t Wide[WIMAGE_PATH_CAPACITY];
    return WidePath(Path, Wide) && GetFileAttributesW(Wide) == INVALID_FILE_ATTRIBUTES &&
           GetLastError() == ERROR_FILE_NOT_FOUND;
#else
    struct stat St;
    return lstat(Path, &St) != 0 && errno == ENOENT;
#endif
}

static int ApplyImage(const char *Image, const char *IndexText, const char *Destination, int DataOnly)
{
    char Stage[WIMAGE_PATH_CAPACITY], Payload[WIMAGE_PATH_CAPACITY], Parent[WIMAGE_PATH_CAPACITY];
    const char *Name;
    char *Separator;
    size_t Index, I;
    WIM_IO *Input = NULL;
    WIM_READER *Reader = NULL;
    WIM_DIRECTORY_NODE *Root = NULL;
    WIM_FILE_INDEX Files = {0};
    int Staged = 0, Ok = 0;
#ifdef _WIN32
    char Utf8[WIMAGE_PATH_CAPACITY];
    if (!ArgumentPath(Destination, Utf8)) return 2;
    Destination = Utf8;
#else
    /* A non-Windows host cannot restore NT security descriptors or ADS. */
    if (!DataOnly)
    {
        fprintf(stderr, "wimage: native metadata requires Windows; use --data-only explicitly\n");
        return 2;
    }
#endif
    if (!ParseImageIndex(IndexText, &Index) || strlen(Destination) >= sizeof(Parent)) return 2;
    strcpy(Parent, Destination);
    Separator = strrchr(Parent, '/');
#ifdef _WIN32
    {
        char *Backslash = strrchr(Parent, '\\');
        if (Backslash && (!Separator || Backslash > Separator)) Separator = Backslash;
    }
#endif
    Name = Separator ? Separator + 1 : Parent;
    if (!SafeComponent(Name) || !DestinationAbsent(Destination))
    {
        fprintf(stderr, "wimage: apply requires a nonexistent destination directory\n");
        return 2;
    }
    if (Separator)
    {
        if (Separator == Parent || (Separator == Parent + 2 && Parent[1] == ':')) Separator[1] = 0;
        else *Separator = 0;
    }
    else strcpy(Parent, ".");
    if (!IsSafeDirectory(Parent)) return 2;
    Reader = OpenImage(Image, &Input);
    if (!Reader) return 1;
    if (WimReaderLoadImageDirectoryTree(Reader, Index, &Root) != WIM_READER_OK ||
        WimImageBuildFileIndex(Reader, Root, &Files) != WIM_READER_OK) goto Done;
    /* Verify metadata and every resource before publishing, including the
     * optional integrity table. Stage extraction also hashes each stream. */
    {
        uint8_t *Buffer = (uint8_t *)malloc(WIMAGE_IO_SIZE);
        int Valid, Present;
        if (!Buffer) goto Done;
        Valid = WimReaderVerifyResources(Reader, Buffer, WIMAGE_IO_SIZE) == WIM_READER_OK &&
                WimReaderVerifyIntegrity(Reader, Buffer, WIMAGE_IO_SIZE, &Present) == WIM_READER_OK;
        free(Buffer);
        if (!Valid) goto Done;
    }
    if (!CreateStage(Destination, Stage)) goto Done;
    Staged = 1;
    if (!BuildChildPath(Payload, sizeof(Payload), Stage, "image") ||
        !MakeChildDirectory(Payload)) goto Done;
#ifdef _WIN32
    if (!DataOnly)
    {
        EnablePrivilege("SeBackupPrivilege");
        EnablePrivilege("SeRestorePrivilege");
        EnablePrivilege("SeSecurityPrivilege");
        if (!NativeApply(Reader, Root, &Files, Payload) ||
            !NativeDirectories(Reader, Root, Root, Payload)) goto Done;
    }
    else
#endif
    {
        for (I = 0; I < Root->ChildCount; ++I)
            if (!ExtractNode(Reader, Root->Children[I], Payload)) goto Done;
    }
#ifndef _WIN32
    if (!SyncDirectory(Stage, 1)) goto Done;
#endif
    if (!PublishStage(Payload, Destination)) goto Done;
    Ok = 1;
#ifndef _WIN32
    if (!SyncDirectory(Parent, 0))
        fprintf(stderr, "wimage: image published but parent directory flush failed\n");
#endif
Done:
    if (Staged && !RemoveStage(Stage))
        fprintf(stderr, "wimage: cannot remove abandoned staging directory '%s'\n", Stage);
#ifndef _WIN32
    if (Staged && Ok && !SyncDirectory(Parent, 0))
        fprintf(stderr, "wimage: stage cleanup could not be flushed\n");
#endif
    if (!Ok) fprintf(stderr, "wimage: apply failed; destination was not published\n");
    WimImageFreeFileIndex(Reader, &Files);
    WimImageDirectoryTreeFree(Reader, Root);
    WimReaderClose(Reader);
    WimIoClose(Input);
    return Ok ? 0 : 1;
}
