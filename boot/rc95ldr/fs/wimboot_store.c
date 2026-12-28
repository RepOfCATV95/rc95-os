#include "rc95ldr_wimboot_store.h"
#include <libwim/sha1.h>
#include <string.h>

static RC95LDR_STATUS
StoreMapStatus(WIM_READER_STATUS S)
{
    switch (S) {
    case WIM_READER_OK: return Rc95LdrSuccess;
    case WIM_READER_OUT_OF_MEMORY: return Rc95LdrOutOfMemory;
    case WIM_READER_UNSUPPORTED: return Rc95LdrUnsupported;
    case WIM_READER_INVALID_ARGUMENT: return Rc95LdrInvalidParameter;
    case WIM_READER_BUFFER_TOO_SMALL: return Rc95LdrBufferTooSmall;
    case WIM_READER_BAD_SIGNATURE: case WIM_READER_BAD_HEADER:
    case WIM_READER_BAD_RESOURCE: case WIM_READER_CORRUPT_DATA:
        return Rc95LdrCorruptData;
    default: return Rc95LdrInvalidImage;
    }
}

static RC95LDR_WIMBOOT_SOURCE *
StoreSelectSource(RC95LDR_WIMBOOT_STORE *S, uint64_t Id)
{
    size_t I;
    RC95LDR_WIMBOOT_SOURCE *Any = NULL;
    for (I = 0; I < S->SourceCount; ++I) {
        if (S->Sources[I].DataSourceId == Id &&
            Id != RC95LDR_WIMBOOT_ANY_SOURCE)
            return &S->Sources[I];
        if (S->Sources[I].DataSourceId == RC95LDR_WIMBOOT_ANY_SOURCE)
            Any = &S->Sources[I];
    }
    return Any;
}

static RC95LDR_STATUS
StoreOpen(void *Opaque, const RC95LDR_WIMBOOT_POINTER *P,
          void **Handle, uint64_t *Size)
{
    RC95LDR_WIMBOOT_STORE *S = (RC95LDR_WIMBOOT_STORE *)Opaque;
    RC95LDR_WIMBOOT_SOURCE *Source;
    RC95LDR_WIMBOOT_STORE_SLOT *Slot = NULL;
    const WIM_READER *Reader;
    const WIM_LOOKUP_ENTRY *Entry = NULL;
    uint8_t Digest[RC95LDR_WIMBOOT_HASH_SIZE];
    size_t I, Used = 0;
    uint8_t *Data;
    WIM_READER_STATUS RS;

    if (!S || !S->Initialized || !P || !Handle || !Size)
        return Rc95LdrInvalidParameter;
    *Handle = NULL; *Size = 0;
    Source = StoreSelectSource(S, P->DataSourceId);
    if (!Source || !Source->Wim || !Source->Wim->Reader)
        return Rc95LdrNotFound;
    Reader = Source->Wim->Reader;

    for (I = 0; I < Reader->LookupEntryCount; ++I) {
        const WIM_LOOKUP_ENTRY *E = &Reader->LookupEntries[I];
        if (memcmp(E->Sha1, P->Hash, RC95LDR_WIMBOOT_HASH_SIZE) != 0)
            continue;
        if (E->Resource.Flags &
            (WIM_RESOURCE_FLAG_FREE | WIM_RESOURCE_FLAG_METADATA))
            continue;
        Entry = E;
        break;
    }
    if (!Entry)
        return Rc95LdrNotFound;
    if (Entry->PartNumber != Reader->Header.PartNumber)
        return Rc95LdrUnsupported; /* Split WIM sets are not supported. */
    if (Entry->Resource.OriginalSize > S->MaximumFileSize ||
        Entry->Resource.OriginalSize > (uint64_t)SIZE_MAX)
        return Rc95LdrOutOfBounds;

    for (I = 0; I < RC95LDR_WIMBOOT_STORE_SLOTS; ++I)
        if (!S->Slots[I].InUse) { Slot = &S->Slots[I]; break; }
    if (!Slot)
        return Rc95LdrOutOfMemory;

    Data = (uint8_t *)S->Allocator.Allocate(S->Allocator.Context,
        Entry->Resource.OriginalSize ? (size_t)Entry->Resource.OriginalSize : 1u);
    if (!Data)
        return Rc95LdrOutOfMemory;
    if (Entry->Resource.OriginalSize) {
        RS = WimReaderReadResource(Reader, &Entry->Resource, Data,
            (size_t)Entry->Resource.OriginalSize, &Used);
        if (RS != WIM_READER_OK) {
            S->Allocator.Free(S->Allocator.Context, Data);
            return StoreMapStatus(RS);
        }
        if (Used != (size_t)Entry->Resource.OriginalSize) {
            S->Allocator.Free(S->Allocator.Context, Data);
            return Rc95LdrCorruptData;
        }
    }
    /* Fail closed: never hand the loader bytes that do not hash to the value
     * the pointer file names, whatever the WIM's own table claims. */
    WimSha1(Data, (size_t)Entry->Resource.OriginalSize, Digest);
    if (memcmp(Digest, P->Hash, RC95LDR_WIMBOOT_HASH_SIZE) != 0) {
        S->Allocator.Free(S->Allocator.Context, Data);
        return Rc95LdrCorruptData;
    }
    Slot->Data = Data;
    Slot->Size = Entry->Resource.OriginalSize;
    Slot->InUse = 1u;
    *Handle = Slot;
    *Size = Slot->Size;
    return Rc95LdrSuccess;
}

static RC95LDR_WIMBOOT_STORE_SLOT *
StoreFindSlot(RC95LDR_WIMBOOT_STORE *S, void *Handle)
{
    size_t I;
    if (!S || !S->Initialized || !Handle) return NULL;
    for (I = 0; I < RC95LDR_WIMBOOT_STORE_SLOTS; ++I)
        if (Handle == &S->Slots[I] && S->Slots[I].InUse)
            return &S->Slots[I];
    return NULL;
}

static RC95LDR_STATUS
StoreReadAt(void *Opaque, void *Handle, uint64_t Offset,
            void *Buffer, size_t Length)
{
    RC95LDR_WIMBOOT_STORE_SLOT *Slot =
        StoreFindSlot((RC95LDR_WIMBOOT_STORE *)Opaque, Handle);
    if (!Slot || (!Buffer && Length)) return Rc95LdrInvalidParameter;
    if (Offset > Slot->Size || (uint64_t)Length > Slot->Size - Offset)
        return Rc95LdrOutOfBounds;
    if (Length) memcpy(Buffer, Slot->Data + (size_t)Offset, Length);
    return Rc95LdrSuccess;
}

static void
StoreClose(void *Opaque, void *Handle)
{
    RC95LDR_WIMBOOT_STORE *S = (RC95LDR_WIMBOOT_STORE *)Opaque;
    RC95LDR_WIMBOOT_STORE_SLOT *Slot = StoreFindSlot(S, Handle);
    if (!Slot) return;
    S->Allocator.Free(S->Allocator.Context, Slot->Data);
    Slot->Data = NULL; Slot->Size = 0; Slot->InUse = 0;
}

RC95LDR_STATUS
Rc95LdrWimbootStoreInitialize(RC95LDR_WIMBOOT_STORE *S,
    const RC95LDR_WIM_ALLOCATOR *A, uint64_t MaxFile)
{
    if (!S || !A || !A->Allocate || !A->Free)
        return Rc95LdrInvalidParameter;
    memset(S, 0, sizeof(*S));
    S->Allocator = *A;
    S->MaximumFileSize = MaxFile ? MaxFile : RC95LDR_WIM_DEFAULT_MAX_FILE_SIZE;
    S->Backing.Context = S;
    S->Backing.Open = StoreOpen;
    S->Backing.ReadAt = StoreReadAt;
    S->Backing.Close = StoreClose;
    S->Initialized = 1u;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrWimbootStoreAddSource(RC95LDR_WIMBOOT_STORE *S, uint64_t Id,
                             RC95LDR_WIM_CONTEXT *Wim)
{
    size_t I;
    WIM_READER_STATUS RS;
    if (!S || !S->Initialized || !Wim || !Wim->Reader)
        return Rc95LdrInvalidParameter;
    if (S->SourceCount >= RC95LDR_WIMBOOT_MAX_SOURCES)
        return Rc95LdrOutOfMemory;
    for (I = 0; I < S->SourceCount; ++I)
        if (S->Sources[I].DataSourceId == Id || S->Sources[I].Wim == Wim)
            return Rc95LdrAlreadyExists;
    if (!Wim->Reader->LookupEntries && !Wim->Reader->LookupEntryCount) {
        RS = WimReaderLoadLookupTable(Wim->Reader);
        if (RS != WIM_READER_OK)
            return StoreMapStatus(RS);
    }
    S->Sources[S->SourceCount].DataSourceId = Id;
    S->Sources[S->SourceCount].Wim = Wim;
    ++S->SourceCount;
    return Rc95LdrSuccess;
}

const RC95LDR_WIMBOOT_BACKING *
Rc95LdrWimbootStoreGetBacking(RC95LDR_WIMBOOT_STORE *S)
{
    return S && S->Initialized ? &S->Backing : NULL;
}

void
Rc95LdrWimbootStoreDestroy(RC95LDR_WIMBOOT_STORE *S)
{
    size_t I;
    if (!S) return;
    if (S->Initialized)
        for (I = 0; I < RC95LDR_WIMBOOT_STORE_SLOTS; ++I)
            if (S->Slots[I].InUse)
                StoreClose(S, &S->Slots[I]);
    memset(S, 0, sizeof(*S));
}
