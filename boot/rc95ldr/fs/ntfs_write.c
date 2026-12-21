/*
 * PROJECT:    RC95-OS loader filesystems
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    NTFS write support for the RC95LDR provider
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

/*
 * RC95LDR NTFS write support.
 *
 * See the "Write support" comment in rc95ldr_ntfs_provider.h for the exact
 * supported surface. Every mutation is validated before the first byte is
 * written and ordered data -> $Bitmap -> FILE record, so an interrupted
 * update leaves either the old file contents or leaked clusters (the volume
 * stays marked dirty until Flush, so Windows runs CHKDSK in that case).
 */
#include "ntfs_provider_internal.h"
#include <string.h>

#define NTFS_ATTR_VOLUME_INFORMATION 0x70u
#define NTFS_ATTR_DATA 0x80u
#define NTFS_VOLUME_IS_DIRTY 0x0001u
#define NTFS_RECORD_VOLUME 3u
#define NTFS_RECORD_BITMAP 6u
#define NTFS_MAX_FILE_BYTES (UINT64_C(1) << 40)

/* ------------------------------------------------------------------ */
/* Workspace layout                                                    */
/* ------------------------------------------------------------------ */

typedef struct _NTFS_WRITE_WORKSPACE {
    uint8_t *Rec[4];          /* four FILE-record buffers */
    uint8_t *Sector[2];       /* two sector buffers */
    RC95LDR_NTFS_STREAM *FileStream;
    RC95LDR_NTFS_STREAM *BitmapStream;
} NTFS_WRITE_WORKSPACE;

static size_t NtfsAlign8(size_t V) { return (V + 7u) & ~(size_t)7u; }

RC95LDR_STATUS
Rc95LdrNtfsWriteWorkspaceSize(const RC95LDR_NTFS_VOLUME *V, size_t *Length)
{
    size_t N = 0, T;
    if (!V || !V->Mounted || !Length) return Rc95LdrInvalidParameter;
    if (!Rc95LdrMultiplySize(V->Geometry.FileRecordBytes, 4u, &N) ||
        !Rc95LdrAddSize(N, (size_t)V->Geometry.BytesPerSector * 2u, &T) ||
        !Rc95LdrAddSize(NtfsAlign8(T),
            2u * sizeof(RC95LDR_NTFS_STREAM) + 8u, &N))
        return Rc95LdrIntegerOverflow;
    *Length = N;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
NtfsWorkspace(RC95LDR_NTFS_PROVIDER_CONTEXT *C, NTFS_WRITE_WORKSPACE *W)
{
    const RC95LDR_NTFS_VOLUME *V;
    size_t RB, SB, Offset;
    uintptr_t Base;
    if (!C || !C->WriteEnabled || !C->WriteWorkspace)
        return Rc95LdrUnsupported;
    V = C->Volume;
    RB = V->Geometry.FileRecordBytes;
    SB = V->Geometry.BytesPerSector;
    W->Rec[0] = C->WriteWorkspace;
    W->Rec[1] = W->Rec[0] + RB;
    W->Rec[2] = W->Rec[1] + RB;
    W->Rec[3] = W->Rec[2] + RB;
    W->Sector[0] = W->Rec[3] + RB;
    W->Sector[1] = W->Sector[0] + SB;
    Offset = (size_t)(W->Sector[1] + SB - C->WriteWorkspace);
    Offset = NtfsAlign8(Offset);
    Base = (uintptr_t)C->WriteWorkspace;
    Base = (Base + Offset + 7u) & ~(uintptr_t)7u;
    W->FileStream = (RC95LDR_NTFS_STREAM *)Base;
    W->BitmapStream = W->FileStream + 1;
    return Rc95LdrSuccess;
}

/* ------------------------------------------------------------------ */
/* Raw sector I/O                                                      */
/* ------------------------------------------------------------------ */

static RC95LDR_STATUS
NtfsWriteSectors(const RC95LDR_NTFS_VOLUME *V, uint64_t Lba, uint32_t Count,
                 const void *Buffer)
{
    if (!V->DeviceStorage.Write) return Rc95LdrUnsupported;
    if (!Count) return Rc95LdrSuccess;
    if (Lba > V->PartitionBlockCount || Count > V->PartitionBlockCount - Lba ||
        V->PartitionStartLba > UINT64_MAX - Lba)
        return Rc95LdrOutOfBounds;
    return Rc95LdrWriteBlocks(&V->DeviceStorage, V->PartitionStartLba + Lba,
        Count, Buffer, (size_t)Count * V->Geometry.BytesPerSector);
}

static RC95LDR_STATUS
NtfsFlushDevice(const RC95LDR_NTFS_VOLUME *V)
{
    if (V->DeviceStorage.Flush) return V->DeviceStorage.Flush(
        V->DeviceStorage.DeviceContext);
    return Rc95LdrSuccess;
}

/* Maps a sector-aligned byte offset in the allocated part of a stream. */
static RC95LDR_STATUS
NtfsStreamSectorLba(const RC95LDR_NTFS_VOLUME *V, const RC95LDR_NTFS_STREAM *S,
                    uint64_t Offset, uint64_t *Lba, uint64_t *SectorsInRun)
{
    uint64_t CB = V->Geometry.BytesPerCluster, Vcn, InRun, Cluster;
    uint32_t SB = V->Geometry.BytesPerSector;
    size_t I;
    if (!CB || Offset % SB) return Rc95LdrInvalidParameter;
    Vcn = Offset / CB;
    for (I = 0; I < S->RunCount; ++I) {
        const RC95LDR_NTFS_RUN *R = &S->Runs[I];
        if (Vcn < R->Vcn || Vcn - R->Vcn >= R->ClusterCount) continue;
        if (R->Sparse) return Rc95LdrUnsupported;
        InRun = Vcn - R->Vcn;
        if (R->Lcn > UINT64_MAX - InRun) return Rc95LdrIntegerOverflow;
        Cluster = R->Lcn + InRun;
        if (Cluster > UINT64_MAX / V->Geometry.SectorsPerCluster)
            return Rc95LdrIntegerOverflow;
        *Lba = Cluster * V->Geometry.SectorsPerCluster +
               (Offset % CB) / SB;
        /* Sectors left until the end of this run. */
        *SectorsInRun = (R->ClusterCount - InRun) *
                        V->Geometry.SectorsPerCluster - (Offset % CB) / SB;
        return Rc95LdrSuccess;
    }
    return Rc95LdrOutOfBounds;
}

/* Writes whole sectors into a stream's allocated range. */
static RC95LDR_STATUS
NtfsStreamWriteSectors(const RC95LDR_NTFS_VOLUME *V,
                       const RC95LDR_NTFS_STREAM *S, uint64_t Offset,
                       const uint8_t *Buffer, size_t Length)
{
    uint32_t SB = V->Geometry.BytesPerSector;
    if (Offset % SB || Length % SB) return Rc95LdrInvalidParameter;
    if (Offset > S->AllocatedSize ||
        (uint64_t)Length > S->AllocatedSize - Offset)
        return Rc95LdrOutOfBounds;
    while (Length) {
        uint64_t Lba, InRun, Take;
        RC95LDR_STATUS St = NtfsStreamSectorLba(V, S, Offset, &Lba, &InRun);
        if (St != Rc95LdrSuccess) return St;
        Take = Length / SB;
        if (Take > InRun) Take = InRun;
        if (Take > UINT32_MAX) Take = UINT32_MAX;
        St = NtfsWriteSectors(V, Lba, (uint32_t)Take, Buffer);
        if (St != Rc95LdrSuccess) return St;
        Buffer += (size_t)Take * SB;
        Offset += Take * SB;
        Length -= (size_t)Take * SB;
    }
    return Rc95LdrSuccess;
}

/* Writes Length bytes (zeros when Buffer is NULL) at any byte offset inside
 * the allocated range, using read-modify-write for partial sectors. */
static RC95LDR_STATUS
NtfsStreamWriteBytes(const RC95LDR_NTFS_VOLUME *V,
                     const RC95LDR_NTFS_STREAM *S, uint64_t Offset,
                     const uint8_t *Buffer, uint64_t Length,
                     uint8_t *Sec0, uint8_t *Sec1)
{
    uint32_t SB = V->Geometry.BytesPerSector;
    while (Length) {
        uint64_t Aligned = Offset & ~((uint64_t)SB - 1u);
        size_t Within = (size_t)(Offset - Aligned);
        RC95LDR_STATUS St;
        if (!Within && Buffer && Length >= SB) {
            size_t Take = (size_t)(Length - Length % SB);
            if (Length > (uint64_t)SIZE_MAX) Take = (size_t)(((uint64_t)SIZE_MAX / SB) * SB);
            St = NtfsStreamWriteSectors(V, S, Offset, Buffer, Take);
            if (St != Rc95LdrSuccess) return St;
            Buffer += Take; Offset += Take; Length -= Take;
            continue;
        }
        {
            size_t Take = SB - Within;
            if ((uint64_t)Take > Length) Take = (size_t)Length;
            if (!Within && Take == SB) {
                memset(Sec0, 0, SB);       /* whole zero sector, no read */
            } else {
                St = Rc95LdrNtfsReadStreamRange(V, S, Aligned, Sec0, SB,
                                                Sec1, SB);
                if (St != Rc95LdrSuccess) return St;
                if (Buffer) memcpy(Sec0 + Within, Buffer, Take);
                else memset(Sec0 + Within, 0, Take);
            }
            if (!Within && Take == SB && Buffer) memcpy(Sec0, Buffer, SB);
            St = NtfsStreamWriteSectors(V, S, Aligned, Sec0, SB);
            if (St != Rc95LdrSuccess) return St;
            if (Buffer) Buffer += Take;
            Offset += Take; Length -= Take;
        }
    }
    return Rc95LdrSuccess;
}

/* ------------------------------------------------------------------ */
/* MFT record write-back                                               */
/* ------------------------------------------------------------------ */

static RC95LDR_STATUS
NtfsMftSectorLba(const RC95LDR_NTFS_VOLUME *V, uint64_t ByteOffset,
                 uint64_t *Lba)
{
    uint64_t CB = V->Geometry.BytesPerCluster, Vcn;
    size_t I;
    Vcn = ByteOffset / CB;
    for (I = 0; I < V->MftRunCount; ++I) {
        const RC95LDR_NTFS_RUN *R = &V->MftRuns[I];
        if (Vcn < R->Vcn || Vcn - R->Vcn >= R->ClusterCount) continue;
        if (R->Sparse) return Rc95LdrCorruptData;
        *Lba = (R->Lcn + (Vcn - R->Vcn)) * V->Geometry.SectorsPerCluster +
               (ByteOffset % CB) / V->Geometry.BytesPerSector;
        return Rc95LdrSuccess;
    }
    return Rc95LdrOutOfBounds;
}

RC95LDR_STATUS
Rc95LdrNtfsWriteMftRecord(const RC95LDR_NTFS_VOLUME *V, uint64_t Number,
                          void *Record, size_t Length)
{
    uint8_t *R = (uint8_t *)Record;
    uint32_t SB, RB;
    uint16_t UsaOffset, UsaCount, Usn;
    size_t I, Sectors;
    RC95LDR_STATUS St = Rc95LdrSuccess, Un;
    if (!V || !V->Mounted || !R || !V->DeviceStorage.Write)
        return Rc95LdrInvalidParameter;
    SB = V->Geometry.BytesPerSector; RB = V->Geometry.FileRecordBytes;
    if (!SB || !RB || RB % SB || Length != RB ||
        Number >= V->MftDataSize / RB)
        return Rc95LdrInvalidParameter;
    if (Rc95LdrReadU32(R) != RC95LDR_NTFS_FILE_MAGIC)
        return Rc95LdrInvalidImage;
    UsaOffset = Rc95LdrReadU16(R + 4); UsaCount = Rc95LdrReadU16(R + 6);
    Sectors = RB / SB;
    if (UsaCount != RB / 512u + 1u || UsaOffset < 48u || (UsaOffset & 1u) ||
        (size_t)UsaOffset + (size_t)UsaCount * 2u > 510u ||
        (size_t)UsaOffset + (size_t)UsaCount * 2u > Rc95LdrReadU16(R + 20))
        return Rc95LdrCorruptData;
    /* Advance the USN (never 0 or 0xFFFF) and stamp every sector end. */
    Usn = Rc95LdrReadU16(R + UsaOffset);
    Usn = (uint16_t)(Usn + 1u);
    if (Usn == 0u || Usn == 0xffffu) Usn = 1u;
    for (I = 1; I < UsaCount; ++I) {
        size_t T = I * 512u - 2u;
        R[UsaOffset + I * 2u] = R[T]; R[UsaOffset + I * 2u + 1u] = R[T + 1u];
        R[T] = (uint8_t)Usn; R[T + 1u] = (uint8_t)(Usn >> 8);
    }
    R[UsaOffset] = (uint8_t)Usn; R[UsaOffset + 1u] = (uint8_t)(Usn >> 8);
    for (I = 0; I < Sectors && St == Rc95LdrSuccess; ++I) {
        uint64_t Lba;
        St = NtfsMftSectorLba(V, Number * RB + (uint64_t)I * SB, &Lba);
        if (St == Rc95LdrSuccess) St = NtfsWriteSectors(V, Lba, 1u, R + I * SB);
    }
    if (St == Rc95LdrSuccess && Number < 4u && V->Geometry.MftMirrorLcn) {
        uint64_t Base = V->Geometry.MftMirrorLcn *
                        V->Geometry.SectorsPerCluster +
                        (Number * RB) / SB;
        for (I = 0; I < Sectors && St == Rc95LdrSuccess; ++I)
            St = NtfsWriteSectors(V, Base + I, 1u, R + I * SB);
    }
    /* Always hand the caller back the fixed-up form. */
    Un = Rc95LdrNtfsApplyFileRecordFixups(R, RB, SB);
    if (St != Rc95LdrSuccess) return St;
    return Un;
}

/* ------------------------------------------------------------------ */
/* In-record attribute editing                                         */
/* ------------------------------------------------------------------ */

static RC95LDR_STATUS
NtfsRecordResizeAttribute(uint8_t *R, size_t AttrOffset, size_t NewLength)
{
    uint32_t OldLength = Rc95LdrReadU32(R + AttrOffset + 4u);
    uint32_t Used = Rc95LdrReadU32(R + 24), Allocated = Rc95LdrReadU32(R + 28);
    size_t TailStart = AttrOffset + OldLength, TailLength;
    uint32_t NewUsed;
    if (NewLength & 7u || NewLength < 16u) return Rc95LdrInvalidParameter;
    if (TailStart > Used) return Rc95LdrCorruptData;
    if (NewLength == OldLength) return Rc95LdrSuccess;
    TailLength = Used - TailStart;
    if (NewLength > OldLength) {
        if (NewLength - OldLength > Allocated - Used)
            return Rc95LdrUnsupported; /* no room in the base record */
        NewUsed = Used + (uint32_t)(NewLength - OldLength);
        memmove(R + AttrOffset + NewLength, R + TailStart, TailLength);
        memset(R + TailStart, 0, NewLength - OldLength);
    } else {
        NewUsed = Used - (uint32_t)(OldLength - NewLength);
        memmove(R + AttrOffset + NewLength, R + TailStart, TailLength);
        memset(R + NewUsed, 0, Used - NewUsed);
    }
    R[24] = (uint8_t)NewUsed; R[25] = (uint8_t)(NewUsed >> 8);
    R[26] = (uint8_t)(NewUsed >> 16); R[27] = (uint8_t)(NewUsed >> 24);
    R[AttrOffset + 4u] = (uint8_t)NewLength;
    R[AttrOffset + 5u] = (uint8_t)(NewLength >> 8);
    R[AttrOffset + 6u] = (uint8_t)(NewLength >> 16);
    R[AttrOffset + 7u] = (uint8_t)(NewLength >> 24);
    return Rc95LdrSuccess;
}

static void NtfsPut16(uint8_t *P, uint16_t V) { P[0] = (uint8_t)V; P[1] = (uint8_t)(V >> 8); }
static void NtfsPut32(uint8_t *P, uint32_t V) { NtfsPut16(P, (uint16_t)V); NtfsPut16(P + 2, (uint16_t)(V >> 16)); }
static void NtfsPut64(uint8_t *P, uint64_t V) { NtfsPut32(P, (uint32_t)V); NtfsPut32(P + 4, (uint32_t)(V >> 32)); }

/* ------------------------------------------------------------------ */
/* Volume dirty flag                                                   */
/* ------------------------------------------------------------------ */

static RC95LDR_STATUS
NtfsVolumeFlags(RC95LDR_NTFS_PROVIDER_CONTEXT *C, NTFS_WRITE_WORKSPACE *W,
                uint16_t *Flags, size_t *FlagsRecordOffset)
{
    const RC95LDR_NTFS_VOLUME *V = C->Volume;
    RC95LDR_NTFS_ATTRIBUTE A;
    RC95LDR_STATUS St;
    St = Rc95LdrNtfsReadMftRecord(V, NTFS_RECORD_VOLUME, W->Rec[2],
                                  V->Geometry.FileRecordBytes);
    if (St != Rc95LdrSuccess) return St;
    St = Rc95LdrNtfsFindAttribute(W->Rec[2], V->Geometry.FileRecordBytes,
        V->Geometry.BytesPerSector, NTFS_ATTR_VOLUME_INFORMATION, &A);
    if (St != Rc95LdrSuccess) return St;
    if (A.NonResident || A.ValueLength < 12u) return Rc95LdrCorruptData;
    *Flags = Rc95LdrReadU16(A.Value + 10u);
    *FlagsRecordOffset = (size_t)(A.Value - W->Rec[2]) + 10u;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
NtfsSetVolumeDirty(RC95LDR_NTFS_PROVIDER_CONTEXT *C, NTFS_WRITE_WORKSPACE *W,
                   int Dirty)
{
    uint16_t Flags; size_t At; RC95LDR_STATUS St;
    St = NtfsVolumeFlags(C, W, &Flags, &At);
    if (St != Rc95LdrSuccess) return St;
    if (Dirty) {
        if (Flags & NTFS_VOLUME_IS_DIRTY) return Rc95LdrSuccess;
        Flags |= NTFS_VOLUME_IS_DIRTY;
    } else {
        if (!(Flags & NTFS_VOLUME_IS_DIRTY)) return Rc95LdrSuccess;
        Flags = (uint16_t)(Flags & ~NTFS_VOLUME_IS_DIRTY);
    }
    NtfsPut16(W->Rec[2] + At, Flags);
    St = Rc95LdrNtfsWriteMftRecord(C->Volume, NTFS_RECORD_VOLUME, W->Rec[2],
                                   C->Volume->Geometry.FileRecordBytes);
    if (St != Rc95LdrSuccess) return St;
    return NtfsFlushDevice(C->Volume);
}

/* ------------------------------------------------------------------ */
/* $Bitmap cluster allocation                                          */
/* ------------------------------------------------------------------ */

typedef struct _NTFS_BITMAP_CACHE {
    uint64_t SectorOffset;
    int Valid, Dirty;
} NTFS_BITMAP_CACHE;

static RC95LDR_STATUS
NtfsBitmapFlush(const RC95LDR_NTFS_VOLUME *V, const RC95LDR_NTFS_STREAM *B,
                NTFS_BITMAP_CACHE *K, uint8_t *Sec)
{
    RC95LDR_STATUS St = Rc95LdrSuccess;
    if (K->Valid && K->Dirty) {
        St = NtfsStreamWriteSectors(V, B, K->SectorOffset, Sec,
                                    V->Geometry.BytesPerSector);
        if (St == Rc95LdrSuccess) K->Dirty = 0;
    }
    return St;
}

static RC95LDR_STATUS
NtfsBitmapLoad(const RC95LDR_NTFS_VOLUME *V, const RC95LDR_NTFS_STREAM *B,
               NTFS_BITMAP_CACHE *K, uint8_t *Sec, uint8_t *Bounce,
               uint64_t Cluster)
{
    uint32_t SB = V->Geometry.BytesPerSector;
    uint64_t Off = (Cluster / 8u) & ~((uint64_t)SB - 1u);
    RC95LDR_STATUS St;
    if (K->Valid && K->SectorOffset == Off) return Rc95LdrSuccess;
    St = NtfsBitmapFlush(V, B, K, Sec);
    if (St != Rc95LdrSuccess) return St;
    St = Rc95LdrNtfsReadStreamRange(V, B, Off, Sec, SB, Bounce, SB);
    if (St != Rc95LdrSuccess) return St;
    K->SectorOffset = Off; K->Valid = 1; K->Dirty = 0;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
NtfsBitmapTest(const RC95LDR_NTFS_VOLUME *V, const RC95LDR_NTFS_STREAM *B,
               NTFS_BITMAP_CACHE *K, uint8_t *Sec, uint8_t *Bounce,
               uint64_t Cluster, int *Used)
{
    RC95LDR_STATUS St = NtfsBitmapLoad(V, B, K, Sec, Bounce, Cluster);
    if (St != Rc95LdrSuccess) return St;
    *Used = (Sec[(Cluster / 8u) - K->SectorOffset] >> (Cluster & 7u)) & 1;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
NtfsBitmapSet(const RC95LDR_NTFS_VOLUME *V, const RC95LDR_NTFS_STREAM *B,
              NTFS_BITMAP_CACHE *K, uint8_t *Sec, uint8_t *Bounce,
              uint64_t Cluster, int Used)
{
    RC95LDR_STATUS St = NtfsBitmapLoad(V, B, K, Sec, Bounce, Cluster);
    uint8_t *Byte;
    if (St != Rc95LdrSuccess) return St;
    Byte = &Sec[(Cluster / 8u) - K->SectorOffset];
    if (Used) *Byte = (uint8_t)(*Byte | (1u << (Cluster & 7u)));
    else *Byte = (uint8_t)(*Byte & ~(1u << (Cluster & 7u)));
    K->Dirty = 1;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
NtfsLoadBitmapStream(RC95LDR_NTFS_PROVIDER_CONTEXT *C, NTFS_WRITE_WORKSPACE *W)
{
    const RC95LDR_NTFS_VOLUME *V = C->Volume;
    RC95LDR_NTFS_FILE_RECORD_INFO Info;
    uint64_t Ref;
    RC95LDR_STATUS St = Rc95LdrNtfsReadMftRecord(V, NTFS_RECORD_BITMAP,
        W->Rec[2], V->Geometry.FileRecordBytes);
    if (St != Rc95LdrSuccess) return St;
    St = Rc95LdrNtfsGetFileRecordInfo(W->Rec[2],
        V->Geometry.FileRecordBytes, &Info);
    if (St != Rc95LdrSuccess) return St;
    Ref = ((uint64_t)Info.SequenceNumber << 48) | NTFS_RECORD_BITMAP;
    St = Rc95LdrNtfsCollectStream(V, W->Rec[2], V->Geometry.FileRecordBytes,
        Ref, NTFS_ATTR_DATA, NULL, 0u, W->Rec[3],
        V->Geometry.FileRecordBytes, W->BitmapStream);
    if (St != Rc95LdrSuccess) return St;
    if (W->BitmapStream->InitializedSize != W->BitmapStream->DataSize ||
        W->BitmapStream->DataSize < (V->Geometry.ClusterCount + 7u) / 8u)
        return Rc95LdrCorruptData;
    return Rc95LdrSuccess;
}

/* Allocates up to Want contiguous clusters, preferring Hint. */
static RC95LDR_STATUS
NtfsAllocateRun(RC95LDR_NTFS_PROVIDER_CONTEXT *C, NTFS_WRITE_WORKSPACE *W,
                uint64_t Want, uint64_t Hint, uint64_t *Lcn, uint64_t *Got)
{
    const RC95LDR_NTFS_VOLUME *V = C->Volume;
    NTFS_BITMAP_CACHE K;
    uint64_t N = V->Geometry.ClusterCount, Start = 0, Scanned, Cluster, Count = 0;
    int Used = 1, Found = 0;
    RC95LDR_STATUS St, Fl;
    memset(&K, 0, sizeof(K));
    if (Hint >= N) Hint = 0;
    Cluster = Hint;
    for (Scanned = 0; Scanned < N; ++Scanned) {
        St = NtfsBitmapTest(V, W->BitmapStream, &K, W->Sector[0],
                            W->Sector[1], Cluster, &Used);
        if (St != Rc95LdrSuccess) return St;
        if (!Used) { Found = 1; Start = Cluster; break; }
        if (++Cluster >= N) Cluster = 0;
    }
    if (!Found) return Rc95LdrOutOfMemory; /* volume full */
    for (Count = 0; Count < Want && Start + Count < N; ++Count) {
        St = NtfsBitmapTest(V, W->BitmapStream, &K, W->Sector[0],
                            W->Sector[1], Start + Count, &Used);
        if (St != Rc95LdrSuccess) return St;
        if (Used) break;
    }
    for (Cluster = 0; Cluster < Count; ++Cluster) {
        St = NtfsBitmapSet(V, W->BitmapStream, &K, W->Sector[0],
                           W->Sector[1], Start + Cluster, 1);
        if (St != Rc95LdrSuccess) return St;
    }
    Fl = NtfsBitmapFlush(V, W->BitmapStream, &K, W->Sector[0]);
    if (Fl != Rc95LdrSuccess) return Fl;
    *Lcn = Start; *Got = Count;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
NtfsFreeRun(RC95LDR_NTFS_PROVIDER_CONTEXT *C, NTFS_WRITE_WORKSPACE *W,
            uint64_t Lcn, uint64_t Count)
{
    const RC95LDR_NTFS_VOLUME *V = C->Volume;
    NTFS_BITMAP_CACHE K;
    uint64_t I;
    RC95LDR_STATUS St;
    memset(&K, 0, sizeof(K));
    for (I = 0; I < Count; ++I) {
        St = NtfsBitmapSet(V, W->BitmapStream, &K, W->Sector[0],
                           W->Sector[1], Lcn + I, 0);
        if (St != Rc95LdrSuccess) return St;
    }
    return NtfsBitmapFlush(V, W->BitmapStream, &K, W->Sector[0]);
}

/* ------------------------------------------------------------------ */
/* File mutation primitives                                            */
/* ------------------------------------------------------------------ */

typedef struct _NTFS_FILE_EDIT {
    RC95LDR_NTFS_ATTRIBUTE Data;
    size_t AttrOffset;
} NTFS_FILE_EDIT;

static RC95LDR_STATUS
NtfsEditLoad(RC95LDR_NTFS_PROVIDER_CONTEXT *C, NTFS_WRITE_WORKSPACE *W,
             RC95LDR_NTFS_FILE_SLOT *Slot, NTFS_FILE_EDIT *E)
{
    const RC95LDR_NTFS_VOLUME *V = C->Volume;
    RC95LDR_STATUS St = Rc95LdrNtfsReadMftRecordByReference(V, Slot->Reference,
        W->Rec[0], V->Geometry.FileRecordBytes);
    if (St != Rc95LdrSuccess) return St;
    St = Rc95LdrNtfsFindAttribute(W->Rec[0], V->Geometry.FileRecordBytes,
        V->Geometry.BytesPerSector, NTFS_ATTR_DATA, &E->Data);
    if (St != Rc95LdrSuccess) return St;
    if (E->Data.NameLength || E->Data.Flags) return Rc95LdrUnsupported;
    E->AttrOffset = (size_t)(E->Data.Record - W->Rec[0]);
    return Rc95LdrSuccess;
}

/* Sets a resident value to NewLength (zero-filling growth). */
static RC95LDR_STATUS
NtfsResidentSetLength(const RC95LDR_NTFS_VOLUME *V, uint8_t *R,
                      NTFS_FILE_EDIT *E, uint64_t NewLength)
{
    uint16_t ValueOffset = Rc95LdrReadU16(E->Data.Record + 20u);
    uint32_t OldLength = Rc95LdrReadU32(E->Data.Record + 16u);
    size_t NewAttr;
    RC95LDR_STATUS St;
    (void)V;
    if (NewLength > V->Geometry.FileRecordBytes) return Rc95LdrUnsupported;
    NewAttr = NtfsAlign8((size_t)ValueOffset + (size_t)NewLength);
    if (NewAttr < 24u) NewAttr = 24u;
    St = NtfsRecordResizeAttribute(R, E->AttrOffset, NewAttr);
    if (St != Rc95LdrSuccess) return St;
    if (NewLength > OldLength)
        memset(R + E->AttrOffset + ValueOffset + OldLength, 0,
               (size_t)(NewLength - OldLength));
    NtfsPut32(R + E->AttrOffset + 16u, (uint32_t)NewLength);
    return Rc95LdrSuccess;
}

/* Grows a non-resident stream's allocation to cover NewEnd bytes. */
static RC95LDR_STATUS
NtfsGrowAllocation(RC95LDR_NTFS_PROVIDER_CONTEXT *C, NTFS_WRITE_WORKSPACE *W,
                   NTFS_FILE_EDIT *E, uint64_t NewEnd)
{
    const RC95LDR_NTFS_VOLUME *V = C->Volume;
    RC95LDR_NTFS_STREAM *S = W->FileStream;
    uint64_t CB = V->Geometry.BytesPerCluster;
    uint64_t NeedClusters = (NewEnd + CB - 1u) / CB;
    uint64_t HaveClusters = S->NextVcn, Remaining, Hint = 0;
    size_t OldRuns = S->RunCount, I, Added = 0;
    uint64_t AddLcn[RC95LDR_NTFS_MAX_STREAM_RUNS], AddCount[RC95LDR_NTFS_MAX_STREAM_RUNS];
    size_t Encoded = 0, NewAttr;
    uint16_t MappingOffset;
    RC95LDR_STATUS St = Rc95LdrSuccess;
    uint8_t *R = W->Rec[0];
    if (NeedClusters <= HaveClusters) return Rc95LdrSuccess;
    Remaining = NeedClusters - HaveClusters;
    St = NtfsLoadBitmapStream(C, W);
    if (St != Rc95LdrSuccess) return St;
    if (S->RunCount) {
        const RC95LDR_NTFS_RUN *L = &S->Runs[S->RunCount - 1u];
        if (!L->Sparse) Hint = L->Lcn + L->ClusterCount;
    }
    while (Remaining && St == Rc95LdrSuccess) {
        uint64_t Lcn = 0, Got = 0;
        RC95LDR_NTFS_RUN *L;
        if (Added >= RC95LDR_NTFS_MAX_STREAM_RUNS) { St = Rc95LdrUnsupported; break; }
        St = NtfsAllocateRun(C, W, Remaining, Hint, &Lcn, &Got);
        if (St != Rc95LdrSuccess) break;
        AddLcn[Added] = Lcn; AddCount[Added] = Got; ++Added;
        L = S->RunCount ? &S->Runs[S->RunCount - 1u] : NULL;
        if (L && !L->Sparse && L->Lcn + L->ClusterCount == Lcn) {
            L->ClusterCount += Got;
        } else {
            if (S->RunCount >= RC95LDR_NTFS_MAX_STREAM_RUNS) { St = Rc95LdrUnsupported; break; }
            S->Runs[S->RunCount].Vcn = S->NextVcn;
            S->Runs[S->RunCount].Lcn = Lcn;
            S->Runs[S->RunCount].ClusterCount = Got;
            S->Runs[S->RunCount].Sparse = 0;
            ++S->RunCount;
        }
        S->NextVcn += Got;
        Remaining -= Got; Hint = Lcn + Got;
    }
    if (St == Rc95LdrSuccess) {
        MappingOffset = Rc95LdrReadU16(E->Data.Record + 32u);
        St = Rc95LdrNtfsEncodeRunlist(S->Runs, S->RunCount, NULL, 0, &Encoded);
        if (St == Rc95LdrBufferTooSmall) St = Rc95LdrSuccess;
        if (St == Rc95LdrSuccess) {
            NewAttr = NtfsAlign8((size_t)MappingOffset + Encoded);
            St = NtfsRecordResizeAttribute(R, E->AttrOffset, NewAttr);
        }
        if (St == Rc95LdrSuccess) {
            size_t Written = 0;
            St = Rc95LdrNtfsEncodeRunlist(S->Runs, S->RunCount,
                R + E->AttrOffset + MappingOffset, Encoded, &Written);
            if (St == Rc95LdrSuccess) {
                S->AllocatedSize = S->NextVcn * CB;
                NtfsPut64(R + E->AttrOffset + 24u, S->NextVcn - 1u);
                NtfsPut64(R + E->AttrOffset + 40u, S->AllocatedSize);
            }
        }
    }
    if (St != Rc95LdrSuccess) {
        /* Return every cluster claimed by this call to the bitmap. The FILE
         * record in memory is discarded by the caller on failure. */
        for (I = 0; I < Added; ++I) (void)NtfsFreeRun(C, W, AddLcn[I], AddCount[I]);
        S->RunCount = OldRuns;
        return St;
    }
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
NtfsMutationBegin(RC95LDR_NTFS_PROVIDER_CONTEXT *C, NTFS_WRITE_WORKSPACE *W,
                  void *Handle, RC95LDR_NTFS_FILE_SLOT **Slot)
{
    RC95LDR_STATUS St = NtfsWorkspace(C, W);
    if (St != Rc95LdrSuccess) return St;
    *Slot = NtfsProviderFindSlot(C, Handle);
    if (!*Slot || !(*Slot)->Writable) return Rc95LdrInvalidParameter;
    if (C->WriteFailed) return Rc95LdrIoError; /* fail closed after any error */
    if (!C->VolumeDirtyByUs) {
        St = NtfsSetVolumeDirty(C, W, 1);
        if (St != Rc95LdrSuccess) { C->WriteFailed = 1; return St; }
        C->VolumeDirtyByUs = 1;
    }
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
NtfsMutationEnd(RC95LDR_NTFS_PROVIDER_CONTEXT *C, RC95LDR_NTFS_FILE_SLOT *Slot,
                RC95LDR_STATUS St)
{
    if (St != Rc95LdrSuccess && St != Rc95LdrUnsupported &&
        St != Rc95LdrInvalidParameter && St != Rc95LdrOutOfBounds &&
        St != Rc95LdrOutOfMemory)
        C->WriteFailed = 1;
    if (NtfsProviderLoadSlot(C, Slot, Slot->Reference, 1) != Rc95LdrSuccess) {
        C->WriteFailed = 1;
        if (St == Rc95LdrSuccess) St = Rc95LdrIoError;
    }
    return St;
}

static RC95LDR_STATUS
NtfsFileResize(RC95LDR_NTFS_PROVIDER_CONTEXT *C, NTFS_WRITE_WORKSPACE *W,
               RC95LDR_NTFS_FILE_SLOT *Slot, uint64_t NewSize)
{
    const RC95LDR_NTFS_VOLUME *V = C->Volume;
    NTFS_FILE_EDIT E;
    uint8_t *R = W->Rec[0];
    RC95LDR_STATUS St;
    if (NewSize > NTFS_MAX_FILE_BYTES) return Rc95LdrOutOfBounds;
    St = NtfsEditLoad(C, W, Slot, &E);
    if (St != Rc95LdrSuccess) return St;
    if (!E.Data.NonResident) {
        St = NtfsResidentSetLength(V, R, &E, NewSize);
    } else {
        St = Rc95LdrNtfsCollectStream(V, R, V->Geometry.FileRecordBytes,
            Slot->Reference, NTFS_ATTR_DATA, NULL, 0u, W->Rec[1],
            V->Geometry.FileRecordBytes, W->FileStream);
        if (St != Rc95LdrSuccess) return St;
        if (E.Data.LowestVcn != 0u) return Rc95LdrUnsupported;
        if (NewSize > W->FileStream->AllocatedSize) {
            St = NtfsGrowAllocation(C, W, &E, NewSize);
            if (St != Rc95LdrSuccess) return St;
        }
        {
            uint64_t Init = W->FileStream->InitializedSize;
            if (Init > NewSize) Init = NewSize;
            NtfsPut64(R + E.AttrOffset + 48u, NewSize);
            NtfsPut64(R + E.AttrOffset + 56u, Init);
        }
    }
    if (St != Rc95LdrSuccess) return St;
    St = Rc95LdrNtfsWriteMftRecord(V, Slot->Reference & UINT64_C(0xffffffffffff),
        R, V->Geometry.FileRecordBytes);
    return St;
}

/* ------------------------------------------------------------------ */
/* RC95LDR_FILESYSTEM write callbacks                                  */
/* ------------------------------------------------------------------ */

static RC95LDR_STATUS
NtfsFsOpenWrite(void *Opaque, const char *Path, int Create, void **Handle,
                uint64_t *FileSize)
{
    RC95LDR_NTFS_PROVIDER_CONTEXT *C = (RC95LDR_NTFS_PROVIDER_CONTEXT *)Opaque;
    if (!C || !C->Initialized || !C->WriteEnabled || C->WriteFailed)
        return Rc95LdrUnsupported;
    return NtfsProviderOpenInternal(C, Path, 1, Create, Handle, FileSize);
}

static RC95LDR_STATUS
NtfsFsWriteAt(void *Opaque, void *Handle, uint64_t Offset, const void *Buffer,
              size_t Length)
{
    RC95LDR_NTFS_PROVIDER_CONTEXT *C = (RC95LDR_NTFS_PROVIDER_CONTEXT *)Opaque;
    NTFS_WRITE_WORKSPACE W;
    RC95LDR_NTFS_FILE_SLOT *Slot;
    NTFS_FILE_EDIT E;
    const RC95LDR_NTFS_VOLUME *V;
    uint64_t End;
    uint8_t *R;
    RC95LDR_STATUS St;
    if (!C || (!Buffer && Length)) return Rc95LdrInvalidParameter;
    St = NtfsMutationBegin(C, &W, Handle, &Slot);
    if (St != Rc95LdrSuccess) return St;
    if (!Length) return Rc95LdrSuccess;
    if (Offset > NTFS_MAX_FILE_BYTES || (uint64_t)Length > NTFS_MAX_FILE_BYTES - Offset)
        return Rc95LdrOutOfBounds;
    End = Offset + Length;
    V = C->Volume; R = W.Rec[0];
    St = NtfsEditLoad(C, &W, Slot, &E);
    if (St != Rc95LdrSuccess) return NtfsMutationEnd(C, Slot, St);
    if (!E.Data.NonResident) {
        uint64_t OldLength = E.Data.ValueLength, NewLength = OldLength;
        uint16_t ValueOffset = Rc95LdrReadU16(E.Data.Record + 20u);
        if (End > NewLength) NewLength = End;
        St = NtfsResidentSetLength(V, R, &E, NewLength);
        if (St == Rc95LdrSuccess) {
            memcpy(R + E.AttrOffset + ValueOffset + (size_t)Offset, Buffer, Length);
            St = Rc95LdrNtfsWriteMftRecord(V,
                Slot->Reference & UINT64_C(0xffffffffffff), R,
                V->Geometry.FileRecordBytes);
        }
        return NtfsMutationEnd(C, Slot, St);
    }
    St = Rc95LdrNtfsCollectStream(V, R, V->Geometry.FileRecordBytes,
        Slot->Reference, NTFS_ATTR_DATA, NULL, 0u, W.Rec[1],
        V->Geometry.FileRecordBytes, W.FileStream);
    if (St != Rc95LdrSuccess) return NtfsMutationEnd(C, Slot, St);
    if (E.Data.LowestVcn != 0u)
        return NtfsMutationEnd(C, Slot, Rc95LdrUnsupported);
    {
        RC95LDR_NTFS_STREAM *S = W.FileStream;
        uint64_t Init = S->InitializedSize, Data = S->DataSize;
        if (End > S->AllocatedSize) {
            St = NtfsGrowAllocation(C, &W, &E, End);
            if (St != Rc95LdrSuccess) return NtfsMutationEnd(C, Slot, St);
        }
        /* 1. Zero the gap so exposing InitializedSize never leaks old data. */
        if (Offset > Init) {
            St = NtfsStreamWriteBytes(V, S, Init, NULL, Offset - Init,
                                      W.Sector[0], W.Sector[1]);
            if (St != Rc95LdrSuccess) return NtfsMutationEnd(C, Slot, St);
        }
        /* 2. The data itself. */
        St = NtfsStreamWriteBytes(V, S, Offset, (const uint8_t *)Buffer,
                                  Length, W.Sector[0], W.Sector[1]);
        if (St != Rc95LdrSuccess) return NtfsMutationEnd(C, Slot, St);
        /* 3. Metadata last. */
        if (End > Data) Data = End;
        if (End > Init) Init = End;
        NtfsPut64(R + E.AttrOffset + 48u, Data);
        NtfsPut64(R + E.AttrOffset + 56u, Init);
        St = Rc95LdrNtfsWriteMftRecord(V,
            Slot->Reference & UINT64_C(0xffffffffffff), R,
            V->Geometry.FileRecordBytes);
    }
    return NtfsMutationEnd(C, Slot, St);
}

static RC95LDR_STATUS
NtfsFsResize(void *Opaque, void *Handle, uint64_t NewSize)
{
    RC95LDR_NTFS_PROVIDER_CONTEXT *C = (RC95LDR_NTFS_PROVIDER_CONTEXT *)Opaque;
    NTFS_WRITE_WORKSPACE W;
    RC95LDR_NTFS_FILE_SLOT *Slot;
    RC95LDR_STATUS St;
    if (!C) return Rc95LdrInvalidParameter;
    St = NtfsMutationBegin(C, &W, Handle, &Slot);
    if (St != Rc95LdrSuccess) return St;
    St = NtfsFileResize(C, &W, Slot, NewSize);
    return NtfsMutationEnd(C, Slot, St);
}

static RC95LDR_STATUS
NtfsFsFlush(void *Opaque, void *Handle)
{
    RC95LDR_NTFS_PROVIDER_CONTEXT *C = (RC95LDR_NTFS_PROVIDER_CONTEXT *)Opaque;
    NTFS_WRITE_WORKSPACE W;
    RC95LDR_STATUS St;
    if (!C || !NtfsProviderFindSlot(C, Handle)) return Rc95LdrInvalidParameter;
    St = NtfsWorkspace(C, &W);
    if (St != Rc95LdrSuccess) return St;
    St = NtfsFlushDevice(C->Volume);
    if (St != Rc95LdrSuccess) { C->WriteFailed = 1; return St; }
    if (C->WriteFailed) return Rc95LdrIoError; /* stay dirty for CHKDSK */
    if (C->VolumeDirtyByUs) {
        St = NtfsSetVolumeDirty(C, &W, 0);
        if (St != Rc95LdrSuccess) { C->WriteFailed = 1; return St; }
        C->VolumeDirtyByUs = 0;
    }
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
NtfsFsRenameReplace(void *Opaque, const char *Source, const char *Destination)
{
    (void)Opaque; (void)Source; (void)Destination;
    return Rc95LdrUnsupported;
}

RC95LDR_STATUS
Rc95LdrNtfsEnableWrite(RC95LDR_NTFS_PROVIDER_CONTEXT *C, void *Workspace,
                       size_t WorkspaceLength)
{
    size_t Required, I;
    NTFS_WRITE_WORKSPACE W;
    uint16_t Flags; size_t At;
    RC95LDR_STATUS St;
    if (!C || !C->Initialized || !C->Volume || !Workspace ||
        ((uintptr_t)Workspace & 7u))
        return Rc95LdrInvalidParameter;
    if (!C->Volume->DeviceStorage.Write) return Rc95LdrUnsupported;
    for (I = 0; I < RC95LDR_NTFS_PROVIDER_MAX_OPEN_FILES; ++I)
        if (C->Slots[I].InUse) return Rc95LdrInvalidParameter;
    St = Rc95LdrNtfsWriteWorkspaceSize(C->Volume, &Required);
    if (St != Rc95LdrSuccess) return St;
    if (WorkspaceLength < Required) return Rc95LdrBufferTooSmall;
    C->WriteWorkspace = (uint8_t *)Workspace;
    C->WriteWorkspaceLength = WorkspaceLength;
    C->WriteEnabled = 1u; C->WriteFailed = 0u; C->VolumeDirtyByUs = 0u;
    (void)NtfsWorkspace(C, &W);
    St = NtfsVolumeFlags(C, &W, &Flags, &At);
    if (St == Rc95LdrSuccess && (Flags & NTFS_VOLUME_IS_DIRTY))
        St = Rc95LdrUnsupported; /* unclean/hibernated volume: refuse */
    if (St != Rc95LdrSuccess) {
        C->WriteEnabled = 0u; C->WriteWorkspace = NULL; C->WriteWorkspaceLength = 0;
        return St;
    }
    C->Interface.OpenWrite = NtfsFsOpenWrite;
    C->Interface.WriteAt = NtfsFsWriteAt;
    C->Interface.Resize = NtfsFsResize;
    C->Interface.Flush = NtfsFsFlush;
    C->Interface.RenameReplace = NtfsFsRenameReplace;
    return Rc95LdrSuccess;
}
