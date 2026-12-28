/*
 *  PROJECT:     CATV 95 Btrfs Disk Utility
 *  LICENSE:     GPL-3.0-or-later
 *  FILE:        boot/rc95ldr/mkbtrfs/format.c
 *  PURPOSE:     Creates an empty single-device Btrfs filesystem
 *  COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 *
 *  The produced layout follows btrfs-progs mkfs for a single device with the
 *  SINGLE profile and CRC32C: system, metadata and data chunks mapped 1:1 from
 *  1 MiB, one leaf per tree, default subvolume 5 with an empty root directory.
 *  All structures use the real on-disk encodings (item data offsets are
 *  relative to the end of the 101-byte tree block header).
 */

#include "mkbtrfs.h"
#include <string.h>

/* ---- Btrfs object ids, key types, flags -------------------------------- */
#define OBJ_ROOT_TREE        1ull
#define OBJ_EXTENT_TREE      2ull
#define OBJ_CHUNK_TREE       3ull
#define OBJ_DEV_TREE         4ull
#define OBJ_FS_TREE          5ull
#define OBJ_ROOT_TREE_DIR    6ull
#define OBJ_CSUM_TREE        7ull
#define OBJ_UUID_TREE        9ull
#define OBJ_DATA_RELOC_TREE  0xFFFFFFFFFFFFFFF7ull   /* (u64)-9 */
#define OBJ_DEV_ITEMS        1ull
#define OBJ_FIRST_CHUNK_TREE 256ull
#define OBJ_FIRST_FREE       256ull

#define KEY_INODE_ITEM       1u
#define KEY_INODE_REF        12u
#define KEY_DIR_ITEM         84u
#define KEY_ROOT_ITEM        132u
#define KEY_EXTENT_ITEM      168u
#define KEY_TREE_BLOCK_REF   176u
#define KEY_BLOCK_GROUP_ITEM 192u
#define KEY_DEV_EXTENT       204u
#define KEY_DEV_ITEM         216u
#define KEY_CHUNK_ITEM       228u
#define KEY_UUID_SUBVOL      251u

#define BG_DATA              1ull
#define BG_SYSTEM            2ull
#define BG_METADATA          4ull

#define EXTENT_FLAG_TREE_BLOCK 2ull
#define HEADER_FLAG_WRITTEN    1ull
#define BACKREF_REV_SHIFT      56u
#define BACKREF_REV_MIXED      1ull

#define HEADER_SIZE          101u
#define ITEM_SIZE            25u
#define ROOT_ITEM_SIZE       439u
#define INODE_ITEM_SIZE      160u
#define CHUNK_ITEM_SIZE      80u
#define DEV_ITEM_SIZE        98u
#define STRIPE_LEN           65536ull
#define MODE_DIR_0755        0x41EDu

/* The kernel treats MIXED_BACKREF as always on and sets it at mount time; the
 * RC95LDR boot readers accept images only while every incompat bit is clear. */
#define SB_INCOMPAT_FLAGS    0ull

#define SB_SYS_ARRAY_OFFSET  0x32Bu
#define SB_LABEL_OFFSET      299u
#define SB_DEV_ITEM_OFFSET   201u

#define MIB                  (1024ull * 1024ull)
#define GENERATION           1ull
#define TREE_COUNT_META      7u

/* ---- CRC32C ------------------------------------------------------------ */
static uint32_t
Crc32cRaw(uint32_t Crc, const void *Buffer, size_t Length)
{
    static uint32_t Table[256];
    static int Ready;
    const uint8_t *B = (const uint8_t *)Buffer;
    size_t I;

    if (!Ready)
    {
        uint32_t N, K;
        for (N = 0; N < 256u; ++N)
        {
            uint32_t C = N;
            for (K = 0; K < 8u; ++K)
                C = (C >> 1) ^ ((C & 1u) ? 0x82F63B78u : 0u);
            Table[N] = C;
        }
        Ready = 1;
    }
    for (I = 0; I < Length; ++I)
        Crc = Table[(Crc ^ B[I]) & 0xFFu] ^ (Crc >> 8);
    return Crc;
}

uint32_t
Rc95MkBtrfsCrc32c(const void *Buffer, size_t Length)
{
    return ~Crc32cRaw(0xFFFFFFFFu, Buffer, Length);
}

uint32_t
Rc95MkBtrfsNameHash(const char *Name, size_t Length)
{
    return Crc32cRaw(0xFFFFFFFEu, Name, Length);   /* ~1, no final inversion */
}

void
Rc95MkBtrfsGenerateUuid(uint64_t *State, uint8_t Uuid[16])
{
    unsigned Half, I;
    for (Half = 0; Half < 2u; ++Half)
    {
        uint64_t Z = (*State += 0x9E3779B97F4A7C15ull);
        Z = (Z ^ (Z >> 30)) * 0xBF58476D1CE4E5B9ull;
        Z = (Z ^ (Z >> 27)) * 0x94D049BB133111EBull;
        Z ^= Z >> 31;
        for (I = 0; I < 8u; ++I)
            Uuid[Half * 8u + I] = (uint8_t)(Z >> (8u * I));
    }
    Uuid[6] = (uint8_t)((Uuid[6] & 0x0Fu) | 0x40u);
    Uuid[8] = (uint8_t)((Uuid[8] & 0x3Fu) | 0x80u);
}

/* ---- Leaf builder ------------------------------------------------------ */
typedef struct _LEAF {
    uint8_t *Node;
    uint32_t NodeSize;
    uint32_t Count;
    uint32_t DataRel;       /* start of used data, relative to header end */
    uint64_t LastObject;
    uint64_t LastOffset;
    uint8_t LastType;
    uint8_t HaveLast;
    RC95LDR_STATUS Error;
} LEAF;

typedef struct _FORMAT {
    const RC95LDR_BLOCK_DEVICE *Device;
    uint64_t StartLba;
    uint64_t TotalBytes;
    uint32_t NodeSize;
    uint64_t UnixTime;
    uint8_t FsUuid[16];
    uint8_t DeviceUuid[16];
    uint8_t ChunkUuid[16];
    uint8_t SubvolUuid[16];
    uint8_t *Node;
    uint8_t *Super;
    uint64_t Sys, SysLen, Meta, MetaLen, Data, DataLen;
    uint64_t ChunkRoot, RootTree, ExtentTree, FsTree, DevTree, CsumTree,
             RelocTree, UuidTree;
    RC95MKBTRFS_PROGRESS Progress;
    void *ProgressContext;
} FORMAT;

static void
Report(const FORMAT *F, const char *Operation, uint32_t Percent)
{
    if (F->Progress)
        F->Progress(F->ProgressContext, Operation, Percent);
}

static void
LeafBegin(LEAF *L, const FORMAT *F, uint64_t Bytenr, uint64_t Owner)
{
    memset(L, 0, sizeof(*L));
    L->Node = F->Node;
    L->NodeSize = F->NodeSize;
    L->DataRel = F->NodeSize - HEADER_SIZE;
    memset(L->Node, 0, F->NodeSize);
    memcpy(L->Node + 32, F->FsUuid, 16);
    Rc95MkBtrfsPut64(L->Node + 48, Bytenr);
    Rc95MkBtrfsPut64(L->Node + 56,
                     HEADER_FLAG_WRITTEN |
                     (BACKREF_REV_MIXED << BACKREF_REV_SHIFT));
    memcpy(L->Node + 64, F->ChunkUuid, 16);
    Rc95MkBtrfsPut64(L->Node + 80, GENERATION);
    Rc95MkBtrfsPut64(L->Node + 88, Owner);
    L->Node[100] = 0;                               /* level */
}

static void
LeafAdd(LEAF *L, uint64_t Object, uint8_t Type, uint64_t Offset,
        const void *Data, uint32_t Size)
{
    uint8_t *Entry;

    if (L->Error != Rc95LdrSuccess)
        return;
    if (L->HaveLast &&
        !(Object > L->LastObject ||
          (Object == L->LastObject &&
           (Type > L->LastType ||
            (Type == L->LastType && Offset > L->LastOffset)))))
    {
        L->Error = Rc95LdrCorruptData;              /* keys must ascend */
        return;
    }
    if (Size > L->DataRel ||
        (uint64_t)(L->Count + 1u) * ITEM_SIZE > L->DataRel - Size)
    {
        L->Error = Rc95LdrBufferTooSmall;
        return;
    }
    L->DataRel -= Size;
    if (Size)
        memcpy(L->Node + HEADER_SIZE + L->DataRel, Data, Size);
    Entry = L->Node + HEADER_SIZE + L->Count * ITEM_SIZE;
    Rc95MkBtrfsPut64(Entry, Object);
    Entry[8] = Type;
    Rc95MkBtrfsPut64(Entry + 9, Offset);
    Rc95MkBtrfsPut32(Entry + 17, L->DataRel);
    Rc95MkBtrfsPut32(Entry + 21, Size);
    ++L->Count;
    L->LastObject = Object;
    L->LastType = Type;
    L->LastOffset = Offset;
    L->HaveLast = 1;
}

static RC95LDR_STATUS
LeafWrite(LEAF *L, const FORMAT *F, uint64_t Bytenr)
{
    uint32_t Crc;
    uint32_t BlockSize = F->Device->BlockSize;

    if (L->Error != Rc95LdrSuccess)
        return L->Error;
    Rc95MkBtrfsPut32(L->Node + 96, L->Count);
    Crc = Rc95MkBtrfsCrc32c(L->Node + 32, L->NodeSize - 32u);
    memset(L->Node, 0, 32);
    Rc95MkBtrfsPut32(L->Node, Crc);
    return Rc95LdrWriteBlocks(F->Device, F->StartLba + Bytenr / BlockSize,
                              L->NodeSize / BlockSize, L->Node, L->NodeSize);
}

/* ---- Item payload encoders -------------------------------------------- */
static void
PutKey(uint8_t *B, uint64_t Object, uint8_t Type, uint64_t Offset)
{
    Rc95MkBtrfsPut64(B, Object);
    B[8] = Type;
    Rc95MkBtrfsPut64(B + 9, Offset);
}

static void
PutTimespec(uint8_t *B, uint64_t Seconds)
{
    Rc95MkBtrfsPut64(B, Seconds);
    Rc95MkBtrfsPut32(B + 8, 0);
}

static void
BuildInode(uint8_t *B, const FORMAT *F, uint64_t Generation, uint64_t Size,
           uint64_t Nbytes)
{
    memset(B, 0, INODE_ITEM_SIZE);
    Rc95MkBtrfsPut64(B, Generation);
    Rc95MkBtrfsPut64(B + 16, Size);
    Rc95MkBtrfsPut64(B + 24, Nbytes);
    Rc95MkBtrfsPut32(B + 40, 1);                    /* nlink */
    Rc95MkBtrfsPut32(B + 52, MODE_DIR_0755);
    PutTimespec(B + 112, F->UnixTime);              /* atime */
    PutTimespec(B + 124, F->UnixTime);              /* ctime */
    PutTimespec(B + 136, F->UnixTime);              /* mtime */
    PutTimespec(B + 148, F->UnixTime);              /* otime */
}

static void
BuildRootItem(uint8_t *B, const FORMAT *F, uint64_t RootDirid, uint64_t Bytenr,
              const uint8_t *Uuid)
{
    memset(B, 0, ROOT_ITEM_SIZE);
    /* Embedded inode as written by btrfs_create_tree()/mkfs. */
    Rc95MkBtrfsPut64(B, GENERATION);
    Rc95MkBtrfsPut64(B + 16, 3);
    Rc95MkBtrfsPut64(B + 24, F->NodeSize);
    Rc95MkBtrfsPut32(B + 40, 1);
    Rc95MkBtrfsPut32(B + 52, MODE_DIR_0755);
    Rc95MkBtrfsPut64(B + 160, GENERATION);          /* generation */
    Rc95MkBtrfsPut64(B + 168, RootDirid);
    Rc95MkBtrfsPut64(B + 176, Bytenr);
    Rc95MkBtrfsPut64(B + 192, F->NodeSize);         /* bytes_used */
    Rc95MkBtrfsPut32(B + 216, 1);                   /* refs */
    Rc95MkBtrfsPut64(B + 239, GENERATION);          /* generation_v2 */
    if (Uuid)
    {
        memcpy(B + 247, Uuid, 16);
        PutTimespec(B + 327, F->UnixTime);          /* ctime */
        PutTimespec(B + 339, F->UnixTime);          /* otime */
    }
}

static void
BuildChunk(uint8_t *B, const FORMAT *F, uint64_t Length, uint64_t Type,
           uint32_t Align, uint64_t Physical)
{
    memset(B, 0, CHUNK_ITEM_SIZE);
    Rc95MkBtrfsPut64(B, Length);
    Rc95MkBtrfsPut64(B + 8, OBJ_EXTENT_TREE);       /* owner */
    Rc95MkBtrfsPut64(B + 16, STRIPE_LEN);
    Rc95MkBtrfsPut64(B + 24, Type);
    Rc95MkBtrfsPut32(B + 32, Align);                /* io_align */
    Rc95MkBtrfsPut32(B + 36, Align);                /* io_width */
    Rc95MkBtrfsPut32(B + 40, RC95MKBTRFS_SECTOR_SIZE);
    Rc95MkBtrfsPut16(B + 44, 1);                    /* num_stripes */
    Rc95MkBtrfsPut16(B + 46, 0);                    /* sub_stripes */
    Rc95MkBtrfsPut64(B + 48, 1);                    /* stripe devid */
    Rc95MkBtrfsPut64(B + 56, Physical);
    memcpy(B + 64, F->DeviceUuid, 16);
}

static void
BuildDevItem(uint8_t *B, const FORMAT *F, uint64_t BytesUsed)
{
    memset(B, 0, DEV_ITEM_SIZE);
    Rc95MkBtrfsPut64(B, 1);                         /* devid */
    Rc95MkBtrfsPut64(B + 8, F->TotalBytes);
    Rc95MkBtrfsPut64(B + 16, BytesUsed);
    Rc95MkBtrfsPut32(B + 24, RC95MKBTRFS_SECTOR_SIZE);
    Rc95MkBtrfsPut32(B + 28, RC95MKBTRFS_SECTOR_SIZE);
    Rc95MkBtrfsPut32(B + 32, RC95MKBTRFS_SECTOR_SIZE);
    memcpy(B + 66, F->DeviceUuid, 16);
    memcpy(B + 82, F->FsUuid, 16);
}

static void
BuildExtentItem(uint8_t *B, uint64_t Root, uint64_t FirstObject,
                uint8_t FirstType, uint64_t FirstOffset)
{
    memset(B, 0, 51);
    Rc95MkBtrfsPut64(B, 1);                         /* refs */
    Rc95MkBtrfsPut64(B + 8, GENERATION);
    Rc95MkBtrfsPut64(B + 16, EXTENT_FLAG_TREE_BLOCK);
    PutKey(B + 24, FirstObject, FirstType, FirstOffset);
    B[41] = 0;                                      /* level */
    B[42] = KEY_TREE_BLOCK_REF;
    Rc95MkBtrfsPut64(B + 43, Root);
}

static void
BuildBlockGroup(uint8_t *B, uint64_t Used, uint64_t Flags)
{
    Rc95MkBtrfsPut64(B, Used);
    Rc95MkBtrfsPut64(B + 8, OBJ_FIRST_CHUNK_TREE);
    Rc95MkBtrfsPut64(B + 16, Flags);
}

/* ---- Tree construction ------------------------------------------------- */
static RC95LDR_STATUS
BuildChunkTree(FORMAT *F)
{
    LEAF L;
    uint8_t Item[CHUNK_ITEM_SIZE];
    uint8_t Dev[DEV_ITEM_SIZE];

    LeafBegin(&L, F, F->ChunkRoot, OBJ_CHUNK_TREE);
    BuildDevItem(Dev, F, F->SysLen + F->MetaLen + F->DataLen);
    LeafAdd(&L, OBJ_DEV_ITEMS, KEY_DEV_ITEM, 1, Dev, DEV_ITEM_SIZE);
    BuildChunk(Item, F, F->SysLen, BG_SYSTEM, 4096u, F->Sys);
    LeafAdd(&L, OBJ_FIRST_CHUNK_TREE, KEY_CHUNK_ITEM, F->Sys, Item,
            CHUNK_ITEM_SIZE);
    BuildChunk(Item, F, F->MetaLen, BG_METADATA, 65536u, F->Meta);
    LeafAdd(&L, OBJ_FIRST_CHUNK_TREE, KEY_CHUNK_ITEM, F->Meta, Item,
            CHUNK_ITEM_SIZE);
    BuildChunk(Item, F, F->DataLen, BG_DATA, 65536u, F->Data);
    LeafAdd(&L, OBJ_FIRST_CHUNK_TREE, KEY_CHUNK_ITEM, F->Data, Item,
            CHUNK_ITEM_SIZE);
    return LeafWrite(&L, F, F->ChunkRoot);
}

static RC95LDR_STATUS
BuildRootTree(FORMAT *F)
{
    LEAF L;
    uint8_t Root[ROOT_ITEM_SIZE];
    uint8_t Inode[INODE_ITEM_SIZE];
    uint8_t Ref[12];
    uint8_t DefaultRef[17];
    uint8_t Dir[37];
    uint32_t Hash = Rc95MkBtrfsNameHash("default", 7);

    LeafBegin(&L, F, F->RootTree, OBJ_ROOT_TREE);
    BuildRootItem(Root, F, 0, F->ExtentTree, NULL);
    LeafAdd(&L, OBJ_EXTENT_TREE, KEY_ROOT_ITEM, 0, Root, ROOT_ITEM_SIZE);
    BuildRootItem(Root, F, 0, F->DevTree, NULL);
    LeafAdd(&L, OBJ_DEV_TREE, KEY_ROOT_ITEM, 0, Root, ROOT_ITEM_SIZE);

    Rc95MkBtrfsPut64(DefaultRef, 0);                /* index */
    Rc95MkBtrfsPut16(DefaultRef + 8, 7);
    memcpy(DefaultRef + 10, "default", 7);
    LeafAdd(&L, OBJ_FS_TREE, KEY_INODE_REF, OBJ_ROOT_TREE_DIR, DefaultRef, 17);
    BuildRootItem(Root, F, OBJ_FIRST_FREE, F->FsTree, F->SubvolUuid);
    LeafAdd(&L, OBJ_FS_TREE, KEY_ROOT_ITEM, 0, Root, ROOT_ITEM_SIZE);

    BuildInode(Inode, F, GENERATION, 0, F->NodeSize);
    LeafAdd(&L, OBJ_ROOT_TREE_DIR, KEY_INODE_ITEM, 0, Inode, INODE_ITEM_SIZE);
    Rc95MkBtrfsPut64(Ref, 0);
    Rc95MkBtrfsPut16(Ref + 8, 2);
    memcpy(Ref + 10, "..", 2);
    LeafAdd(&L, OBJ_ROOT_TREE_DIR, KEY_INODE_REF, OBJ_ROOT_TREE_DIR, Ref, 12);

    memset(Dir, 0, sizeof(Dir));
    PutKey(Dir, OBJ_FS_TREE, KEY_ROOT_ITEM, 0xFFFFFFFFFFFFFFFFull);
    Rc95MkBtrfsPut16(Dir + 25, 0);                  /* data_len */
    Rc95MkBtrfsPut16(Dir + 27, 7);                  /* name_len */
    Dir[29] = 2;                                    /* BTRFS_FT_DIR */
    memcpy(Dir + 30, "default", 7);
    LeafAdd(&L, OBJ_ROOT_TREE_DIR, KEY_DIR_ITEM, Hash, Dir, 37);

    BuildRootItem(Root, F, 0, F->CsumTree, NULL);
    LeafAdd(&L, OBJ_CSUM_TREE, KEY_ROOT_ITEM, 0, Root, ROOT_ITEM_SIZE);
    BuildRootItem(Root, F, 0, F->UuidTree, NULL);
    LeafAdd(&L, OBJ_UUID_TREE, KEY_ROOT_ITEM, 0, Root, ROOT_ITEM_SIZE);
    BuildRootItem(Root, F, OBJ_FIRST_FREE, F->RelocTree, NULL);
    LeafAdd(&L, OBJ_DATA_RELOC_TREE, KEY_ROOT_ITEM, 0, Root, ROOT_ITEM_SIZE);
    return LeafWrite(&L, F, F->RootTree);
}

static void
AddTreeBlockExtent(LEAF *L, const FORMAT *F, uint64_t Bytenr, uint64_t Root,
                   uint64_t KeyObject, uint8_t KeyType, uint64_t KeyOffset)
{
    uint8_t Item[51];
    BuildExtentItem(Item, Root, KeyObject, KeyType, KeyOffset);
    LeafAdd(L, Bytenr, KEY_EXTENT_ITEM, F->NodeSize, Item, 51);
}

static RC95LDR_STATUS
BuildExtentTree(FORMAT *F)
{
    LEAF L;
    uint8_t Group[24];

    LeafBegin(&L, F, F->ExtentTree, OBJ_EXTENT_TREE);
    BuildBlockGroup(Group, F->NodeSize, BG_SYSTEM);
    LeafAdd(&L, F->Sys, KEY_BLOCK_GROUP_ITEM, F->SysLen, Group, 24);
    AddTreeBlockExtent(&L, F, F->ChunkRoot, OBJ_CHUNK_TREE,
                       OBJ_DEV_ITEMS, KEY_DEV_ITEM, 1);
    AddTreeBlockExtent(&L, F, F->RootTree, OBJ_ROOT_TREE,
                       OBJ_EXTENT_TREE, KEY_ROOT_ITEM, 0);
    BuildBlockGroup(Group, (uint64_t)TREE_COUNT_META * F->NodeSize,
                    BG_METADATA);
    LeafAdd(&L, F->Meta, KEY_BLOCK_GROUP_ITEM, F->MetaLen, Group, 24);
    AddTreeBlockExtent(&L, F, F->ExtentTree, OBJ_EXTENT_TREE,
                       F->Sys, KEY_BLOCK_GROUP_ITEM, F->SysLen);
    AddTreeBlockExtent(&L, F, F->FsTree, OBJ_FS_TREE,
                       OBJ_FIRST_FREE, KEY_INODE_ITEM, 0);
    AddTreeBlockExtent(&L, F, F->DevTree, OBJ_DEV_TREE,
                       1, KEY_DEV_EXTENT, F->Sys);
    AddTreeBlockExtent(&L, F, F->CsumTree, OBJ_CSUM_TREE, 0, 0, 0);
    AddTreeBlockExtent(&L, F, F->RelocTree, OBJ_DATA_RELOC_TREE, 0, 0, 0);
    AddTreeBlockExtent(&L, F, F->UuidTree, OBJ_UUID_TREE, 0, 0, 0);
    BuildBlockGroup(Group, 0, BG_DATA);
    LeafAdd(&L, F->Data, KEY_BLOCK_GROUP_ITEM, F->DataLen, Group, 24);
    return LeafWrite(&L, F, F->ExtentTree);
}

static void
AddDevExtent(LEAF *L, const FORMAT *F, uint64_t Physical, uint64_t Length)
{
    uint8_t B[48];
    Rc95MkBtrfsPut64(B, OBJ_CHUNK_TREE);
    Rc95MkBtrfsPut64(B + 8, OBJ_FIRST_CHUNK_TREE);
    Rc95MkBtrfsPut64(B + 16, Physical);             /* chunk_offset */
    Rc95MkBtrfsPut64(B + 24, Length);
    memcpy(B + 32, F->ChunkUuid, 16);
    LeafAdd(L, 1, KEY_DEV_EXTENT, Physical, B, 48);
}

static RC95LDR_STATUS
BuildDevTree(FORMAT *F)
{
    LEAF L;
    LeafBegin(&L, F, F->DevTree, OBJ_DEV_TREE);
    AddDevExtent(&L, F, F->Sys, F->SysLen);
    AddDevExtent(&L, F, F->Meta, F->MetaLen);
    AddDevExtent(&L, F, F->Data, F->DataLen);
    return LeafWrite(&L, F, F->DevTree);
}

static RC95LDR_STATUS
BuildDirTree(FORMAT *F, uint64_t Bytenr, uint64_t Owner, uint64_t Nbytes)
{
    LEAF L;
    uint8_t Inode[INODE_ITEM_SIZE];
    uint8_t Ref[12];

    LeafBegin(&L, F, Bytenr, Owner);
    BuildInode(Inode, F, GENERATION, 0, Nbytes);
    LeafAdd(&L, OBJ_FIRST_FREE, KEY_INODE_ITEM, 0, Inode, INODE_ITEM_SIZE);
    Rc95MkBtrfsPut64(Ref, 0);
    Rc95MkBtrfsPut16(Ref + 8, 2);
    memcpy(Ref + 10, "..", 2);
    LeafAdd(&L, OBJ_FIRST_FREE, KEY_INODE_REF, OBJ_FIRST_FREE, Ref, 12);
    return LeafWrite(&L, F, Bytenr);
}

static RC95LDR_STATUS
BuildEmptyTree(FORMAT *F, uint64_t Bytenr, uint64_t Owner)
{
    LEAF L;
    LeafBegin(&L, F, Bytenr, Owner);
    return LeafWrite(&L, F, Bytenr);
}

static RC95LDR_STATUS
BuildUuidTree(FORMAT *F)
{
    LEAF L;
    uint8_t Value[8];
    LeafBegin(&L, F, F->UuidTree, OBJ_UUID_TREE);
    Rc95MkBtrfsPut64(Value, OBJ_FS_TREE);
    LeafAdd(&L, Rc95LdrReadU64(F->SubvolUuid), KEY_UUID_SUBVOL,
            Rc95LdrReadU64(F->SubvolUuid + 8), Value, 8);
    return LeafWrite(&L, F, F->UuidTree);
}

static RC95LDR_STATUS
BuildSuperblock(const FORMAT *F, const char *Label, uint64_t Offset,
                uint8_t *Out)
{
    uint8_t *S = Out;
    size_t LabelLength = Label ? strlen(Label) : 0;
    uint32_t Crc;

    memset(S, 0, RC95MKBTRFS_SUPERBLOCK_SIZE);
    memcpy(S + 32, F->FsUuid, 16);
    Rc95MkBtrfsPut64(S + 48, Offset);
    Rc95MkBtrfsPut64(S + 56, HEADER_FLAG_WRITTEN);
    Rc95MkBtrfsPut64(S + 64, RC95MKBTRFS_MAGIC);
    Rc95MkBtrfsPut64(S + 72, GENERATION);
    Rc95MkBtrfsPut64(S + 80, F->RootTree);
    Rc95MkBtrfsPut64(S + 88, F->ChunkRoot);
    Rc95MkBtrfsPut64(S + 112, F->TotalBytes);
    Rc95MkBtrfsPut64(S + 120, (uint64_t)(1u + TREE_COUNT_META) * F->NodeSize);
    Rc95MkBtrfsPut64(S + 128, OBJ_ROOT_TREE_DIR);
    Rc95MkBtrfsPut64(S + 136, 1);                   /* num_devices */
    Rc95MkBtrfsPut32(S + 144, RC95MKBTRFS_SECTOR_SIZE);
    Rc95MkBtrfsPut32(S + 148, F->NodeSize);
    Rc95MkBtrfsPut32(S + 152, F->NodeSize);         /* leafsize */
    Rc95MkBtrfsPut32(S + 156, RC95MKBTRFS_SECTOR_SIZE);
    Rc95MkBtrfsPut32(S + 160, 17u + CHUNK_ITEM_SIZE);
    Rc95MkBtrfsPut64(S + 164, GENERATION);          /* chunk_root_generation */
    Rc95MkBtrfsPut64(S + 188, SB_INCOMPAT_FLAGS);
    Rc95MkBtrfsPut16(S + 196, 0);                   /* csum_type: crc32c */
    BuildDevItem(S + SB_DEV_ITEM_OFFSET, F, F->SysLen + F->MetaLen + F->DataLen);
    if (LabelLength)
        memcpy(S + SB_LABEL_OFFSET, Label, LabelLength);
    Rc95MkBtrfsPut64(S + 555, 0xFFFFFFFFFFFFFFFFull);/* cache_generation */
    /* sys_chunk_array: key + SYSTEM chunk item */
    PutKey(S + SB_SYS_ARRAY_OFFSET, OBJ_FIRST_CHUNK_TREE, KEY_CHUNK_ITEM,
           F->Sys);
    BuildChunk(S + SB_SYS_ARRAY_OFFSET + 17u, F, F->SysLen, BG_SYSTEM, 4096u,
               F->Sys);
    Crc = Rc95MkBtrfsCrc32c(S + 32, RC95MKBTRFS_SUPERBLOCK_SIZE - 32u);
    Rc95MkBtrfsPut32(S, Crc);
    return Rc95LdrSuccess;
}

static int
AllZero(const uint8_t *B, size_t N)
{
    size_t I;
    for (I = 0; I < N; ++I)
        if (B[I])
            return 0;
    return 1;
}

RC95LDR_STATUS
Rc95MkBtrfsFormat(const RC95LDR_BLOCK_DEVICE *Device, uint64_t StartLba,
                  uint64_t BlockCount, const RC95MKBTRFS_FORMAT_OPTIONS *Opt,
                  uint8_t *Workspace, size_t WorkspaceLength,
                  RC95MKBTRFS_FORMAT_RESULT *Result)
{
    FORMAT F;
    uint64_t State, PartitionBytes;
    uint32_t NodeSize, BlockSize, Preserve = 0, I;
    size_t LabelLength = 0;
    RC95LDR_STATUS Status;
    uint64_t Mirror;

    if (!Device || !Opt || !Workspace || !Result ||
        Opt->StructureSize < sizeof(*Opt) || (Opt->Flags &
        ~RC95MKBTRFS_FORMAT_VALID_FLAGS))
        return Rc95LdrInvalidParameter;
    BlockSize = Device->BlockSize;
    if (!Device->Write)
        return Rc95LdrUnsupported;
    if (BlockSize < 512u || BlockSize > RC95MKBTRFS_SECTOR_SIZE ||
        (BlockSize & (BlockSize - 1u)))
        return Rc95LdrInvalidParameter;

    NodeSize = Opt->NodeSize ? Opt->NodeSize : RC95MKBTRFS_NODE_SIZE_DEFAULT;
    if (NodeSize < RC95MKBTRFS_NODE_SIZE_MIN ||
        NodeSize > RC95MKBTRFS_NODE_SIZE_MAX || (NodeSize & (NodeSize - 1u)))
        return Rc95LdrInvalidParameter;
    if (WorkspaceLength < RC95MKBTRFS_FORMAT_WORKSPACE(NodeSize))
        return Rc95LdrBufferTooSmall;

    if (Opt->Label)
    {
        while (Opt->Label[LabelLength])
        {
            unsigned char C = (unsigned char)Opt->Label[LabelLength];
            if (C < 0x20u || C == '/' || C == 0x7Fu ||
                LabelLength >= RC95MKBTRFS_LABEL_MAX)
                return Rc95LdrInvalidParameter;
            ++LabelLength;
        }
    }

    if (StartLba > Device->BlockCount ||
        BlockCount > Device->BlockCount - StartLba ||
        BlockCount > UINT64_MAX / BlockSize)
        return Rc95LdrOutOfBounds;
    PartitionBytes = BlockCount * BlockSize;
    PartitionBytes -= PartitionBytes % RC95MKBTRFS_SECTOR_SIZE;
    if (PartitionBytes < RC95MKBTRFS_MIN_VOLUME_BYTES)
        return Rc95LdrBufferTooSmall;

    memset(&F, 0, sizeof(F));
    F.Device = Device;
    F.StartLba = StartLba;
    F.TotalBytes = PartitionBytes;
    F.NodeSize = NodeSize;
    F.UnixTime = Opt->UnixTime;
    F.Node = Workspace;
    F.Super = Workspace + NodeSize;
    F.Progress = Opt->Progress;
    F.ProgressContext = Opt->ProgressContext;

    State = Opt->Entropy ^ (StartLba * 0x9E3779B97F4A7C15ull) ^
            (Device->BlockCount * 0xC2B2AE3D27D4EB4Full) ^ PartitionBytes;
    memcpy(F.FsUuid, Opt->FsUuid, 16);
    memcpy(F.DeviceUuid, Opt->DeviceUuid, 16);
    memcpy(F.ChunkUuid, Opt->ChunkTreeUuid, 16);
    memcpy(F.SubvolUuid, Opt->SubvolumeUuid, 16);
    if (AllZero(F.FsUuid, 16))      Rc95MkBtrfsGenerateUuid(&State, F.FsUuid);
    if (AllZero(F.DeviceUuid, 16))  Rc95MkBtrfsGenerateUuid(&State, F.DeviceUuid);
    if (AllZero(F.ChunkUuid, 16))   Rc95MkBtrfsGenerateUuid(&State, F.ChunkUuid);
    if (AllZero(F.SubvolUuid, 16))  Rc95MkBtrfsGenerateUuid(&State, F.SubvolUuid);

    F.Sys = MIB;                F.SysLen = RC95MKBTRFS_SYSTEM_CHUNK_BYTES;
    F.Meta = F.Sys + F.SysLen;  F.MetaLen = RC95MKBTRFS_METADATA_CHUNK_BYTES;
    F.Data = F.Meta + F.MetaLen;F.DataLen = RC95MKBTRFS_DATA_CHUNK_BYTES;
    F.ChunkRoot = F.Sys + NodeSize;
    F.RootTree = F.Meta;
    F.ExtentTree = F.Meta + 1ull * NodeSize;
    F.FsTree = F.Meta + 2ull * NodeSize;
    F.DevTree = F.Meta + 3ull * NodeSize;
    F.CsumTree = F.Meta + 4ull * NodeSize;
    F.RelocTree = F.Meta + 5ull * NodeSize;
    F.UuidTree = F.Meta + 6ull * NodeSize;
    if (F.Data + F.DataLen > PartitionBytes)
        return Rc95LdrBufferTooSmall;

    /* 1. Clear the reserved first MiB (optionally sparing the boot sector). */
    Report(&F, "Clearing reserved area...", 0);
    if (Opt->Flags & RC95MKBTRFS_FORMAT_PRESERVE_BOOT_AREA)
        Preserve = (RC95MKBTRFS_VBR_SIZE + BlockSize - 1u) / BlockSize;
    Status = Rc95MkBtrfsZeroBlocks(Device, StartLba + Preserve,
                                   RC95MKBTRFS_RESERVED_BYTES / BlockSize -
                                   Preserve, F.Node, NodeSize);
    if (Status != Rc95LdrSuccess)
        return Status;
    /* Retire stale superblock mirrors; those that fit are rewritten below. */
    for (I = 0; I < 2u; ++I)
    {
        Mirror = I ? RC95MKBTRFS_SUPERBLOCK_MIRROR2 : RC95MKBTRFS_SUPERBLOCK_MIRROR1;
        if (Mirror + RC95MKBTRFS_SUPERBLOCK_SIZE <= PartitionBytes)
        {
            Status = Rc95MkBtrfsZeroBlocks(Device,
                         StartLba + Mirror / BlockSize,
                         RC95MKBTRFS_SUPERBLOCK_SIZE / BlockSize, F.Node,
                         NodeSize);
            if (Status != Rc95LdrSuccess)
                return Status;
        }
    }

    /* 2. Trees. */
    Report(&F, "Writing chunk tree...", 25);
    Status = BuildChunkTree(&F);
    if (Status == Rc95LdrSuccess) { Report(&F, "Writing root tree...", 35);
        Status = BuildRootTree(&F); }
    if (Status == Rc95LdrSuccess) { Report(&F, "Writing extent tree...", 45);
        Status = BuildExtentTree(&F); }
    if (Status == Rc95LdrSuccess) { Report(&F, "Writing device tree...", 55);
        Status = BuildDevTree(&F); }
    if (Status == Rc95LdrSuccess) { Report(&F, "Writing subvolume trees...", 65);
        Status = BuildDirTree(&F, F.FsTree, OBJ_FS_TREE, NodeSize); }
    if (Status == Rc95LdrSuccess)
        Status = BuildEmptyTree(&F, F.CsumTree, OBJ_CSUM_TREE);
    if (Status == Rc95LdrSuccess)
        Status = BuildDirTree(&F, F.RelocTree, OBJ_DATA_RELOC_TREE, 0);
    if (Status == Rc95LdrSuccess)
        Status = BuildUuidTree(&F);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (Device->Flush)
    {
        Status = Device->Flush(Device->DeviceContext);
        if (Status != Rc95LdrSuccess)
            return Status;
    }

    /* 3. Superblocks last: the filesystem becomes visible only when complete. */
    Report(&F, "Writing superblock...", 85);
    for (I = 0; I < 2u && !(Opt->Flags & RC95MKBTRFS_FORMAT_NO_MIRROR); ++I)
    {
        Mirror = I ? RC95MKBTRFS_SUPERBLOCK_MIRROR2 : RC95MKBTRFS_SUPERBLOCK_MIRROR1;
        if (Mirror + RC95MKBTRFS_SUPERBLOCK_SIZE > PartitionBytes)
            continue;
        BuildSuperblock(&F, Opt->Label, Mirror, F.Super);
        Status = Rc95LdrWriteBlocks(Device, StartLba + Mirror / BlockSize,
                     RC95MKBTRFS_SUPERBLOCK_SIZE / BlockSize, F.Super,
                     RC95MKBTRFS_SUPERBLOCK_SIZE);
        if (Status != Rc95LdrSuccess)
            return Status;
    }
    BuildSuperblock(&F, Opt->Label, RC95MKBTRFS_SUPERBLOCK_OFFSET, F.Super);
    Status = Rc95MkBtrfsWriteAndFlush(Device,
                 StartLba + RC95MKBTRFS_SUPERBLOCK_OFFSET / BlockSize,
                 RC95MKBTRFS_SUPERBLOCK_SIZE / BlockSize, F.Super,
                 RC95MKBTRFS_SUPERBLOCK_SIZE);
    if (Status != Rc95LdrSuccess)
        return Status;

    memset(Result, 0, sizeof(*Result));
    Result->TotalBytes = F.TotalBytes;
    Result->NodeSize = NodeSize;
    Result->SystemChunk = F.Sys;
    Result->MetadataChunk = F.Meta;
    Result->DataChunk = F.Data;
    Result->ChunkRoot = F.ChunkRoot;
    Result->RootTreeRoot = F.RootTree;
    memcpy(Result->FsUuid, F.FsUuid, 16);
    Report(&F, "Done.", 100);
    return Rc95LdrSuccess;
}

/* ---- Verification ------------------------------------------------------ */
static RC95LDR_STATUS
CheckNode(const RC95LDR_BLOCK_DEVICE *Device, uint64_t StartLba,
          uint64_t Bytenr, uint32_t NodeSize, const uint8_t *FsUuid,
          uint64_t SuperGeneration, uint8_t *Node)
{
    RC95LDR_STATUS Status;
    uint32_t BlockSize = Device->BlockSize;

    Status = Rc95LdrReadBlocks(Device, StartLba + Bytenr / BlockSize,
                               NodeSize / BlockSize, Node, NodeSize);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (Rc95LdrReadU32(Node) != Rc95MkBtrfsCrc32c(Node + 32, NodeSize - 32u) ||
        memcmp(Node + 32, FsUuid, 16) != 0 ||
        Rc95LdrReadU64(Node + 48) != Bytenr ||
        Rc95LdrReadU64(Node + 80) > SuperGeneration ||
        Node[100] != 0)
        return Rc95LdrCorruptData;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95MkBtrfsVerify(const RC95LDR_BLOCK_DEVICE *Device, uint64_t StartLba,
                  uint64_t BlockCount, uint8_t *Workspace,
                  size_t WorkspaceLength)
{
    uint8_t *Super, *Node;
    uint32_t NodeSize, BlockSize, Items, I;
    uint64_t Generation, Total, ChunkRoot, RootTree;
    uint8_t FsUuid[16];
    RC95LDR_STATUS Status;

    if (!Device || !Workspace || !Device->BlockSize ||
        WorkspaceLength < RC95MKBTRFS_SUPERBLOCK_SIZE +
                          RC95MKBTRFS_NODE_SIZE_MIN)
        return Rc95LdrInvalidParameter;
    BlockSize = Device->BlockSize;
    Super = Workspace;
    Node = Workspace + RC95MKBTRFS_SUPERBLOCK_SIZE;
    if (StartLba > Device->BlockCount ||
        BlockCount > Device->BlockCount - StartLba)
        return Rc95LdrOutOfBounds;

    Status = Rc95LdrReadBlocks(Device,
                 StartLba + RC95MKBTRFS_SUPERBLOCK_OFFSET / BlockSize,
                 RC95MKBTRFS_SUPERBLOCK_SIZE / BlockSize, Super,
                 RC95MKBTRFS_SUPERBLOCK_SIZE);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (Rc95LdrReadU64(Super + 64) != RC95MKBTRFS_MAGIC ||
        Rc95LdrReadU64(Super + 48) != RC95MKBTRFS_SUPERBLOCK_OFFSET ||
        Rc95LdrReadU32(Super) != Rc95MkBtrfsCrc32c(Super + 32,
                                 RC95MKBTRFS_SUPERBLOCK_SIZE - 32u))
        return Rc95LdrCorruptData;
    NodeSize = Rc95LdrReadU32(Super + 148);
    Generation = Rc95LdrReadU64(Super + 72);
    Total = Rc95LdrReadU64(Super + 112);
    RootTree = Rc95LdrReadU64(Super + 80);
    ChunkRoot = Rc95LdrReadU64(Super + 88);
    memcpy(FsUuid, Super + 32, 16);
    if (NodeSize < RC95MKBTRFS_NODE_SIZE_MIN ||
        NodeSize > RC95MKBTRFS_NODE_SIZE_MAX || (NodeSize & (NodeSize - 1u)) ||
        WorkspaceLength < RC95MKBTRFS_SUPERBLOCK_SIZE + NodeSize ||
        Total > BlockCount * (uint64_t)BlockSize)
        return Rc95LdrCorruptData;

    /* Chunks are identity mapped by this formatter; refuse anything else. */
    Status = CheckNode(Device, StartLba, ChunkRoot, NodeSize, FsUuid,
                       Generation, Node);
    if (Status != Rc95LdrSuccess)
        return Status;
    Items = Rc95LdrReadU32(Node + 96);
    if (Items > (NodeSize - HEADER_SIZE) / ITEM_SIZE)
        return Rc95LdrCorruptData;
    for (I = 0; I < Items; ++I)
    {
        const uint8_t *E = Node + HEADER_SIZE + I * ITEM_SIZE;
        if (E[8] == KEY_CHUNK_ITEM)
        {
            uint32_t Off = Rc95LdrReadU32(E + 17);
            if (Off > NodeSize - HEADER_SIZE - CHUNK_ITEM_SIZE ||
                Rc95LdrReadU32(E + 21) < CHUNK_ITEM_SIZE ||
                Rc95LdrReadU64(Node + HEADER_SIZE + Off + 56) !=
                    Rc95LdrReadU64(E + 9))
                return Rc95LdrUnsupported;
        }
    }

    Status = CheckNode(Device, StartLba, RootTree, NodeSize, FsUuid,
                       Generation, Node);
    if (Status != Rc95LdrSuccess)
        return Status;
    Items = Rc95LdrReadU32(Node + 96);
    if (Items > (NodeSize - HEADER_SIZE) / ITEM_SIZE)
        return Rc95LdrCorruptData;
    {
        uint64_t Roots[8];
        uint32_t RootCount = 0;
        for (I = 0; I < Items; ++I)
        {
            const uint8_t *E = Node + HEADER_SIZE + I * ITEM_SIZE;
            if (E[8] == KEY_ROOT_ITEM)
            {
                uint32_t Off = Rc95LdrReadU32(E + 17);
                if (RootCount >= 8u ||
                    Off > NodeSize - HEADER_SIZE - ROOT_ITEM_SIZE ||
                    Rc95LdrReadU32(E + 21) < ROOT_ITEM_SIZE)
                    return Rc95LdrCorruptData;
                Roots[RootCount++] =
                    Rc95LdrReadU64(Node + HEADER_SIZE + Off + 176);
            }
        }
        for (I = 0; I < RootCount; ++I)
        {
            Status = CheckNode(Device, StartLba, Roots[I], NodeSize, FsUuid,
                               Generation, Node);
            if (Status != Rc95LdrSuccess)
                return Status;
        }
    }
    return Rc95LdrSuccess;
}
