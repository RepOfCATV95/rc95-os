#include "rc95bcd.h"
#include <string.h>

#define RC95BCD_PATH_CAPACITY 512u

static RC95LDR_STATUS
Rc95BcdBuildSiblingPath(const char *Path, const char *Suffix, char *Output)
{
    size_t Length, SuffixLength, Index, Leaf = 0;
    if (!Path || !Suffix || !Output) return Rc95LdrInvalidParameter;
    Length = strlen(Path);
    SuffixLength = strlen(Suffix);
    if (!Length || Length + SuffixLength >= RC95BCD_PATH_CAPACITY)
        return Rc95LdrBufferTooSmall;
    for (Index = 0; Index < Length; ++Index)
        if (Path[Index] == '/' || Path[Index] == '\\')
            Leaf = Index + 1u;
    if (Leaf == Length) return Rc95LdrInvalidParameter;
    memcpy(Output, Path, Length);
    memcpy(Output + Length, Suffix, SuffixLength + 1u);
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
Rc95BcdReadAndValidate(const RC95LDR_FILESYSTEM *Fs, const char *Path,
                       void *Buffer, size_t Capacity, size_t *ImageSize)
{
    void *Handle = NULL;
    uint64_t Size = 0;
    RC95BCD_HIVE Hive;
    RC95LDR_STATUS Status;
    if (!Fs || !Path || !Buffer || !ImageSize ||
        !Fs->OpenRead || !Fs->ReadAt || !Fs->Close)
        return Rc95LdrInvalidParameter;
    *ImageSize = 0;
    Status = Fs->OpenRead(Fs->FileSystemContext, Path, &Handle, &Size);
    if (Status != Rc95LdrSuccess) return Status;
    if (Size > (uint64_t)Capacity || Size > (uint64_t)((size_t)-1))
        Status = Rc95LdrBufferTooSmall;
    else if (Size < RC95BCD_HIVE_HEADER_SIZE)
        Status = Rc95LdrInvalidImage;
    else
    {
        Status = Fs->ReadAt(Fs->FileSystemContext, Handle, 0,
                            Buffer, (size_t)Size);
        if (Status == Rc95LdrSuccess)
        {
            Status = Rc95BcdOpenHive(Buffer, (size_t)Size, &Hive);
            if (Status == Rc95LdrSuccess) *ImageSize = (size_t)Size;
        }
    }
    Fs->Close(Fs->FileSystemContext, Handle);
    return Status;
}

static RC95LDR_STATUS
Rc95BcdRemoveIfPresent(const RC95LDR_FILESYSTEM *Fs, const char *Path,
                       void *VerifyBuffer, size_t VerifyCapacity)
{
    size_t Size;
    RC95LDR_STATUS Status = Rc95BcdReadAndValidate(
        Fs, Path, VerifyBuffer, VerifyCapacity, &Size);
    if (Status == Rc95LdrNotFound) return Rc95LdrSuccess;
    if (Status != Rc95LdrSuccess) return Status;
    if (!Fs->DeleteFile) return Rc95LdrUnsupported;
    return Fs->DeleteFile(Fs->FileSystemContext, Path);
}

RC95LDR_STATUS
Rc95BcdCommitToVolume(const RC95LDR_VOLUME *Volume, const char *Path,
                      const void *Image, size_t ImageSize,
                      void *VerifyBuffer, size_t VerifyCapacity)
{
    const RC95LDR_FILESYSTEM *Fs;
    char Temporary[RC95BCD_PATH_CAPACITY], Backup[RC95BCD_PATH_CAPACITY];
    RC95BCD_HIVE Hive;
    void *Handle = NULL;
    uint64_t ExistingSize = 0;
    size_t VerifiedSize = 0;
    int HaveOriginal = 0, BackupMoved = 0, NewFileInstalled = 0;
    RC95LDR_STATUS Status, RollbackStatus;
    uintptr_t ImageAddress, VerifyAddress;

    if (!Volume || !Volume->FileSystem || !Path || !Image ||
        !VerifyBuffer || ImageSize < RC95BCD_HIVE_HEADER_SIZE)
        return Rc95LdrInvalidParameter;
    ImageAddress = (uintptr_t)Image;
    VerifyAddress = (uintptr_t)VerifyBuffer;
    if (ImageSize > UINTPTR_MAX - ImageAddress ||
        VerifyCapacity > UINTPTR_MAX - VerifyAddress ||
        (ImageAddress < VerifyAddress + VerifyCapacity &&
         VerifyAddress < ImageAddress + ImageSize))
        return Rc95LdrInvalidParameter;
    Fs = Volume->FileSystem;
    if (!Fs->OpenRead || !Fs->ReadAt || !Fs->Close ||
        !Fs->OpenWrite || !Fs->WriteAt || !Fs->Resize ||
        !Fs->Flush || !Fs->RenameReplace)
        return Rc95LdrUnsupported;
    if (VerifyCapacity < ImageSize) return Rc95LdrBufferTooSmall;

    Status = Rc95BcdOpenHive(Image, ImageSize, &Hive);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdBuildSiblingPath(Path, ".TMP", Temporary);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdBuildSiblingPath(Path, ".BAK", Backup);
    if (Status != Rc95LdrSuccess) return Status;

    /* A stale temporary is disposable while the authoritative store remains
       untouched. OpenWrite(Create=1) is deliberately followed by Resize(0):
       the filesystem contract does not promise implicit truncation. */
    Status = Fs->OpenWrite(Fs->FileSystemContext, Temporary, 1,
                           &Handle, &ExistingSize);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Fs->Resize(Fs->FileSystemContext, Handle, 0);
    if (Status == Rc95LdrSuccess)
        Status = Fs->Resize(Fs->FileSystemContext, Handle, ImageSize);
    if (Status == Rc95LdrSuccess)
        Status = Fs->WriteAt(Fs->FileSystemContext, Handle, 0,
                             Image, ImageSize);
    if (Status == Rc95LdrSuccess)
        Status = Fs->Flush(Fs->FileSystemContext, Handle);
    Fs->Close(Fs->FileSystemContext, Handle);
    Handle = NULL;
    if (Status != Rc95LdrSuccess) goto CleanupTemporary;

    /* Never move the old store until the complete temporary hive has been
       read back byte-for-byte and independently reopened by the parser. */
    Status = Rc95BcdReadAndValidate(Fs, Temporary, VerifyBuffer,
                                    VerifyCapacity, &VerifiedSize);
    if (Status != Rc95LdrSuccess) goto CleanupTemporary;
    if (VerifiedSize != ImageSize ||
        memcmp(VerifyBuffer, Image, ImageSize) != 0)
    {
        Status = Rc95LdrCorruptData;
        goto CleanupTemporary;
    }

    Status = Rc95BcdReadAndValidate(Fs, Path, VerifyBuffer,
                                    VerifyCapacity, &VerifiedSize);
    if (Status == Rc95LdrSuccess) HaveOriginal = 1;
    else if (Status != Rc95LdrNotFound) goto CleanupTemporary;

    if (HaveOriginal)
    {
        /* Retire an older backup only after the new candidate is durable.
           If this step fails, the currently active BCD is still untouched. */
        Status = Rc95BcdRemoveIfPresent(Fs, Backup, VerifyBuffer,
                                        VerifyCapacity);
        if (Status != Rc95LdrSuccess) goto CleanupTemporary;
        Status = Fs->RenameReplace(Fs->FileSystemContext, Path, Backup);
        if (Status != Rc95LdrSuccess) goto CleanupTemporary;
        BackupMoved = 1;
    }

    Status = Fs->RenameReplace(Fs->FileSystemContext, Temporary, Path);
    if (Status != Rc95LdrSuccess)
    {
        if (BackupMoved)
        {
            RollbackStatus = Fs->RenameReplace(
                Fs->FileSystemContext, Backup, Path);
            if (RollbackStatus != Rc95LdrSuccess)
                return RollbackStatus; /* Backup remains the recovery copy. */
        }
        goto CleanupTemporary;
    }
    NewFileInstalled = 1;

    Status = Rc95BcdReadAndValidate(Fs, Path, VerifyBuffer,
                                    VerifyCapacity, &VerifiedSize);
    if (Status == Rc95LdrSuccess &&
        (VerifiedSize != ImageSize ||
         memcmp(VerifyBuffer, Image, ImageSize) != 0))
        Status = Rc95LdrCorruptData;
    if (Status == Rc95LdrSuccess)
        return Rc95LdrSuccess; /* Keep .BAK until a later qualified boot. */

    /* The promoted file failed read-back. Restore the previous BCD rather
       than leaving the new file authoritative. If rollback itself fails,
       leave the backup in place for recovery tooling. */
    if (NewFileInstalled && Fs->DeleteFile)
        (void)Fs->DeleteFile(Fs->FileSystemContext, Path);
    if (BackupMoved)
    {
        RollbackStatus = Fs->RenameReplace(Fs->FileSystemContext, Backup, Path);
        if (RollbackStatus != Rc95LdrSuccess) return RollbackStatus;
    }
    return Status;

CleanupTemporary:
    if (Handle) Fs->Close(Fs->FileSystemContext, Handle);
    if (Fs->DeleteFile)
        (void)Fs->DeleteFile(Fs->FileSystemContext, Temporary);
    return Status;
}
