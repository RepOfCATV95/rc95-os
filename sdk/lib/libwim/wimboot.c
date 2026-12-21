/*
 * PROJECT:    RC95-OS libwim
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    WIMBoot pointer files, WimOverlay.dat and backing resolution.
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95
 */
#include <string.h>
#include <libwim/wimboot.h>

static uint16_t Rd16(const uint8_t *P) { return (uint16_t)(P[0] | (P[1] << 8)); }
static uint32_t Rd32(const uint8_t *P)
{
    return (uint32_t)P[0] | ((uint32_t)P[1] << 8) |
           ((uint32_t)P[2] << 16) | ((uint32_t)P[3] << 24);
}
static uint64_t Rd64(const uint8_t *P)
{
    return (uint64_t)Rd32(P) | ((uint64_t)Rd32(P + 4) << 32);
}
static void Wr16(uint8_t *P, uint16_t V) { P[0] = (uint8_t)V; P[1] = (uint8_t)(V >> 8); }
static void Wr32(uint8_t *P, uint32_t V) { Wr16(P, (uint16_t)V); Wr16(P + 2, (uint16_t)(V >> 16)); }
static void Wr64(uint8_t *P, uint64_t V) { Wr32(P, (uint32_t)V); Wr32(P + 4, (uint32_t)(V >> 32)); }

/* ---- reparse payload ------------------------------------------------ */

WIM_WIMBOOT_STATUS
WimBootParseReparse(const void *Buffer, size_t Size, WIM_WIMBOOT_POINTER *Ptr)
{
    const uint8_t *B = (const uint8_t *)Buffer;
    const uint8_t *R;
    size_t DataLength, Payload;
    uint32_t RecVer;

    if (!Buffer || !Ptr)
        return WIM_WIMBOOT_INVALID_ARGUMENT;
    memset(Ptr, 0, sizeof(*Ptr));
    if (Size < 4)
        return WIM_WIMBOOT_CORRUPT_DATA;
    if (Rd32(B) != WIM_WOF_REPARSE_TAG)
        return WIM_WIMBOOT_NOT_WIMBOOT;
    if (Size < WIM_WIMBOOT_REPARSE_HEADER_SIZE)
        return WIM_WIMBOOT_CORRUPT_DATA;
    DataLength = Rd16(B + 4);
    if (DataLength != Size - WIM_WIMBOOT_REPARSE_HEADER_SIZE || DataLength < 8)
        return WIM_WIMBOOT_CORRUPT_DATA;

    if (Rd32(B + 8) != WIM_WOF_CURRENT_VERSION ||
        Rd32(B + 12) != WIM_WOF_PROVIDER_WIM)
        return WIM_WIMBOOT_UNSUPPORTED;

    R = B + 16;
    Payload = DataLength - 8;
    if (Payload < 4)
        return WIM_WIMBOOT_CORRUPT_DATA;
    RecVer = Rd32(R);
    if (RecVer == 1) {
        if (Payload != WIM_WIMBOOT_RECORD_V1_SIZE)
            return WIM_WIMBOOT_CORRUPT_DATA;
    } else if (RecVer == 2) {
        if (Payload != WIM_WIMBOOT_RECORD_V2_SIZE)
            return WIM_WIMBOOT_CORRUPT_DATA;
    } else {
        return WIM_WIMBOOT_UNSUPPORTED;
    }

    Ptr->RecordVersion = RecVer;
    Ptr->Flags = Rd32(R + 4);
    Ptr->DataSourceId = Rd64(R + 8);
    memcpy(Ptr->ResourceHash, R + 16, WIM_SHA1_SIZE);
    if (RecVer == 2) {
        memcpy(Ptr->BlobTableHash, R + 36, WIM_SHA1_SIZE);
        Ptr->Size = Rd64(R + 56);
        Ptr->SizeInWim = Rd64(R + 64);
        Ptr->OffsetInWim = Rd64(R + 72);
    }
    return WIM_WIMBOOT_OK;
}

WIM_WIMBOOT_STATUS
WimBootBuildReparse(const WIM_WIMBOOT_POINTER *Ptr, void *Buffer,
                    size_t Capacity, size_t *Used)
{
    uint8_t *B = (uint8_t *)Buffer;
    size_t Payload, Total;

    if (Used)
        *Used = 0;
    if (!Ptr || !Buffer || !Used ||
        (Ptr->RecordVersion != 1 && Ptr->RecordVersion != 2))
        return WIM_WIMBOOT_INVALID_ARGUMENT;
    Payload = Ptr->RecordVersion == 1 ? WIM_WIMBOOT_RECORD_V1_SIZE
                                      : WIM_WIMBOOT_RECORD_V2_SIZE;
    Total = WIM_WIMBOOT_REPARSE_HEADER_SIZE + 8 + Payload;
    if (Capacity < Total)
        return WIM_WIMBOOT_BUFFER_TOO_SMALL;

    memset(B, 0, Total);
    Wr32(B, WIM_WOF_REPARSE_TAG);
    Wr16(B + 4, (uint16_t)(8 + Payload));
    Wr32(B + 8, WIM_WOF_CURRENT_VERSION);
    Wr32(B + 12, WIM_WOF_PROVIDER_WIM);
    Wr32(B + 16, Ptr->RecordVersion);
    Wr32(B + 20, Ptr->Flags);
    Wr64(B + 24, Ptr->DataSourceId);
    memcpy(B + 32, Ptr->ResourceHash, WIM_SHA1_SIZE);
    if (Ptr->RecordVersion == 2) {
        memcpy(B + 52, Ptr->BlobTableHash, WIM_SHA1_SIZE);
        Wr64(B + 72, Ptr->Size);
        Wr64(B + 80, Ptr->SizeInWim);
        Wr64(B + 88, Ptr->OffsetInWim);
    }
    *Used = Total;
    return WIM_WIMBOOT_OK;
}

/* ---- WimOverlay.dat -------------------------------------------------- */

#define OV_HEADER_SIZE   24u
#define OV_ENTRY1_SIZE   40u
#define OV_ENTRY2_FIXED  104u

WIM_WIMBOOT_STATUS
WimBootParseOverlay(const void *Data, size_t Size,
                    WIM_WIMBOOT_OVERLAY_SOURCE *Sources, size_t Capacity,
                    size_t *Count, uint64_t *NextId)
{
    const uint8_t *D = (const uint8_t *)Data;
    size_t N, I;

    if (Count)
        *Count = 0;
    if (!Data || !Count || (Capacity && !Sources))
        return WIM_WIMBOOT_INVALID_ARGUMENT;
    if (Size < OV_HEADER_SIZE || Rd32(D) != WIM_WIMBOOT_OVERLAY_MAGIC)
        return WIM_WIMBOOT_CORRUPT_DATA;
    if (Rd32(D + 4) != 1)
        return WIM_WIMBOOT_UNSUPPORTED;
    N = Rd32(D + 12);
    if (N > (Size - OV_HEADER_SIZE) / OV_ENTRY1_SIZE)
        return WIM_WIMBOOT_CORRUPT_DATA;
    if (NextId)
        *NextId = Rd64(D + 16);
    *Count = N;
    if (N > Capacity)
        return WIM_WIMBOOT_BUFFER_TOO_SMALL;

    for (I = 0; I < N; ++I) {
        const uint8_t *E1 = D + OV_HEADER_SIZE + I * OV_ENTRY1_SIZE;
        WIM_WIMBOOT_OVERLAY_SOURCE *S = &Sources[I];
        uint32_t Off2 = Rd32(E1 + 8), Len2 = Rd32(E1 + 12);
        const uint8_t *E2;
        size_t PathBytes, K;
        int Terminated;

        if (Off2 > Size || Len2 > Size - Off2 || Len2 < OV_ENTRY2_FIXED + 2 ||
            Rd32(D + Off2 + 8) != Len2)
            return WIM_WIMBOOT_CORRUPT_DATA;
        E2 = D + Off2;

        memset(S, 0, sizeof(*S));
        S->DataSourceId = Rd64(E1);
        S->WimType = Rd32(E1 + 16);
        S->WimIndex = Rd32(E1 + 20);
        memcpy(S->WimGuid, E1 + 24, WIM_GUID_SIZE);

        S->PartitionTableType = Rd32(E2 + 0x44);
        if (S->PartitionTableType == WIM_WIMBOOT_PARTITION_MBR) {
            S->PartitionStartOffset = Rd64(E2 + 0x30);
            S->DiskId = Rd32(E2 + 0x48);
        } else if (S->PartitionTableType == WIM_WIMBOOT_PARTITION_GPT) {
            memcpy(S->PartitionGuid, E2 + 0x30, WIM_GUID_SIZE);
            memcpy(S->DiskGuid, E2 + 0x48, WIM_GUID_SIZE);
        } else {
            return WIM_WIMBOOT_UNSUPPORTED;
        }

        PathBytes = Len2 - OV_ENTRY2_FIXED;
        Terminated = 0;
        for (K = 0; K + 2 <= PathBytes; K += 2) {
            uint16_t Ch = Rd16(E2 + OV_ENTRY2_FIXED + K);
            if (Ch == 0) {
                Terminated = 1;
                break;
            }
            if (K / 2 >= WIM_WIMBOOT_MAX_PATH)
                return WIM_WIMBOOT_UNSUPPORTED;
            S->Path[K / 2] = Ch;
        }
        if (!Terminated)
            return WIM_WIMBOOT_CORRUPT_DATA;
        S->PathLength = K / 2;
        S->Path[S->PathLength] = 0;
    }
    return WIM_WIMBOOT_OK;
}

/* ---- store ----------------------------------------------------------- */

void
WimBootStoreInitialize(WIM_WIMBOOT_STORE *Store)
{
    if (Store)
        memset(Store, 0, sizeof(*Store));
}

WIM_WIMBOOT_STATUS
WimBootStoreAddSource(WIM_WIMBOOT_STORE *Store, uint64_t Id, const WIM_CORE *Core)
{
    size_t I;
    if (!Store || !Core)
        return WIM_WIMBOOT_INVALID_ARGUMENT;
    for (I = 0; I < Store->Count; ++I)
        if (Store->Sources[I].DataSourceId == Id)
            return WIM_WIMBOOT_INVALID_ARGUMENT;
    if (Store->Count == WIM_WIMBOOT_STORE_MAX_SOURCES)
        return WIM_WIMBOOT_BUFFER_TOO_SMALL;
    Store->Sources[Store->Count].DataSourceId = Id;
    Store->Sources[Store->Count].Core = Core;
    ++Store->Count;
    return WIM_WIMBOOT_OK;
}

WIM_WIMBOOT_STATUS
WimBootStoreAddByOverlay(WIM_WIMBOOT_STORE *Store,
                         const WIM_WIMBOOT_OVERLAY_SOURCE *Sources, size_t Count,
                         const WIM_CORE *Core)
{
    WIM_CORE_INFO Info;
    size_t I;
    if (!Store || !Core || (Count && !Sources))
        return WIM_WIMBOOT_INVALID_ARGUMENT;
    WimCoreGetInfo(Core, &Info);
    for (I = 0; I < Count; ++I)
        if (memcmp(Sources[I].WimGuid, Info.Guid, WIM_GUID_SIZE) == 0)
            return WimBootStoreAddSource(Store, Sources[I].DataSourceId, Core);
    return WIM_WIMBOOT_NOT_FOUND;
}

static const WIM_CORE *
FindSource(const WIM_WIMBOOT_STORE *Store, uint64_t Id)
{
    const WIM_CORE *Any = NULL;
    size_t I;
    for (I = 0; I < Store->Count; ++I) {
        if (Store->Sources[I].DataSourceId == Id)
            return Store->Sources[I].Core;
        if (Store->Sources[I].DataSourceId == WIM_WIMBOOT_ANY_SOURCE)
            Any = Store->Sources[I].Core;
    }
    return Any;
}

static WIM_WIMBOOT_STATUS
MapCore(WIM_CORE_STATUS S)
{
    switch (S) {
    case WIM_CORE_OK: return WIM_WIMBOOT_OK;
    case WIM_CORE_OUT_OF_MEMORY: return WIM_WIMBOOT_OUT_OF_MEMORY;
    case WIM_CORE_IO_ERROR: return WIM_WIMBOOT_IO_ERROR;
    case WIM_CORE_UNSUPPORTED: return WIM_WIMBOOT_UNSUPPORTED;
    case WIM_CORE_NOT_FOUND: return WIM_WIMBOOT_NOT_FOUND;
    case WIM_CORE_HASH_MISMATCH: return WIM_WIMBOOT_MISMATCH;
    case WIM_CORE_INVALID_ARGUMENT: return WIM_WIMBOOT_INVALID_ARGUMENT;
    default: return WIM_WIMBOOT_CORRUPT_DATA;
    }
}

WIM_WIMBOOT_STATUS
WimBootOpenPointer(const WIM_WIMBOOT_STORE *Store, const WIM_WIMBOOT_POINTER *P,
                   uint32_t Flags, WIM_CORE_STREAM **StreamOut)
{
    const WIM_CORE *Core;
    WIM_CORE_STREAM *Stream = NULL;
    WIM_CORE_STATUS Cs;
    int V2;

    if (StreamOut)
        *StreamOut = NULL;
    if (!Store || !P || !StreamOut ||
        (P->RecordVersion != 1 && P->RecordVersion != 2) ||
        (Flags & ~(WIM_WIMBOOT_OPEN_VERIFY_HASH |
                   WIM_WIMBOOT_OPEN_CHECK_TABLE_HASH |
                   WIM_WIMBOOT_OPEN_TRUST_LOCATION)))
        return WIM_WIMBOOT_INVALID_ARGUMENT;
    V2 = P->RecordVersion == 2;
    if (!V2 && (Flags & (WIM_WIMBOOT_OPEN_CHECK_TABLE_HASH |
                         WIM_WIMBOOT_OPEN_TRUST_LOCATION)))
        return WIM_WIMBOOT_INVALID_ARGUMENT;

    Core = FindSource(Store, P->DataSourceId);
    if (!Core)
        return WIM_WIMBOOT_NOT_FOUND;

    if (Flags & WIM_WIMBOOT_OPEN_CHECK_TABLE_HASH) {
        uint8_t Hash[WIM_SHA1_SIZE];
        Cs = WimCoreGetLookupTableHash(Core, Hash);
        if (Cs != WIM_CORE_OK)
            return MapCore(Cs);
        if (memcmp(Hash, P->BlobTableHash, WIM_SHA1_SIZE) != 0)
            return WIM_WIMBOOT_MISMATCH;
    }

    if (Flags & WIM_WIMBOOT_OPEN_TRUST_LOCATION) {
        WIM_RESOURCE_DESCRIPTOR D;
        memset(&D, 0, sizeof(D));
        D.Offset = P->OffsetInWim;
        D.CompressedSize = P->SizeInWim;
        D.OriginalSize = P->Size;
        D.Flags = P->SizeInWim != P->Size ? WIM_RESOURCE_FLAG_COMPRESSED : 0;
        Cs = WimCoreOpenResourceStream(Core, &D, &Stream);
    } else {
        size_t Index;
        WIM_LOOKUP_ENTRY E;
        Cs = WimCoreFindBlob(Core, P->ResourceHash, 0, &Index);
        if (Cs != WIM_CORE_OK)
            return MapCore(Cs);
        Cs = WimCoreGetBlob(Core, Index, &E);
        if (Cs != WIM_CORE_OK)
            return MapCore(Cs);
        if (V2 && (E.Resource.OriginalSize != P->Size ||
                   E.Resource.CompressedSize != P->SizeInWim ||
                   E.Resource.Offset != P->OffsetInWim))
            return WIM_WIMBOOT_MISMATCH;
        Cs = WimCoreOpenBlobStream(Core, Index, &Stream);
    }
    if (Cs != WIM_CORE_OK)
        return MapCore(Cs);

    if (Flags & WIM_WIMBOOT_OPEN_VERIFY_HASH) {
        Cs = WimCoreStreamVerify(Stream, P->ResourceHash);
        if (Cs != WIM_CORE_OK) {
            WimCoreStreamClose(Stream);
            return MapCore(Cs);
        }
    }
    *StreamOut = Stream;
    return WIM_WIMBOOT_OK;
}

int
WimBootIsRecommendedBacking(const WIM_CORE_INFO *Info)
{
    return Info != NULL && Info->Algorithm == WIM_CODEC_XPRESS_HUFFMAN &&
           Info->ChunkSize == 4096;
}
