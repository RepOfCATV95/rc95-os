#include "rc95ldruedisk.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static uint8_t Disk[128*4096];
static uint8_t Disk2[128*4096];
static size_t TestHandleCount = 2;
static uint32_t TestBlockSize = 512;
static uint64_t TestPartitionLastBlock = 60;
static int PartitionHandle;
static uint32_t crc32(const uint8_t *p,size_t n)
{
    uint32_t c=0xffffffffu; size_t i; unsigned b;
    for(i=0;i<n;i++){c^=p[i];for(b=0;b<8;b++)c=(c>>1)^((c&1)?0xedb88320u:0);}
    return ~c;
}
static void p16(uint8_t*p,uint16_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);}
static void p32(uint8_t*p,uint32_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);p[2]=(uint8_t)(v>>16);p[3]=(uint8_t)(v>>24);}
static void p64(uint8_t*p,uint64_t v){p32(p,(uint32_t)v);p32(p+4,(uint32_t)(v>>32));}
static RC95LDR_STATUS read_blocks(void *p,uint32_t id,uint64_t lba,size_t bytes,void *out)
{uint8_t *media=(uint8_t *)p;size_t offset;(void)id;if(media!=Disk&&media!=Disk2)return Rc95LdrInvalidParameter;if(!TestBlockSize||lba>sizeof(Disk)/TestBlockSize)return Rc95LdrOutOfBounds;offset=(size_t)lba*TestBlockSize;if(offset>sizeof(Disk)||bytes>sizeof(Disk)-offset)return Rc95LdrOutOfBounds;memcpy(out,media+offset,bytes);return Rc95LdrSuccess;}
static RC95LDR_STATUS count_handles(void *c,size_t *n){(void)c;*n=TestHandleCount;return Rc95LdrSuccess;}
static RC95LDR_STATUS get_handle(void *c,size_t i,void **h){(void)c;if(i==0)*h=Disk;else if(i==1)*h=&PartitionHandle;else if(i==2&&TestHandleCount>2)*h=Disk2;else return Rc95LdrNotFound;return Rc95LdrSuccess;}
static RC95LDR_STATUS open_io(void *c,void *h,RC95LDR_UEFI_BLOCK_IO *io)
{(void)c;if(h!=Disk&&h!=Disk2&&h!=&PartitionHandle)return Rc95LdrNotFound;memset(io,0,sizeof(*io));io->Protocol=(h==&PartitionHandle)?Disk:h;io->Media.MediaPresent=1;io->Media.BlockSize=TestBlockSize;io->Media.LastBlock=(h==Disk||h==Disk2)?(sizeof(Disk)/TestBlockSize)-1:TestPartitionLastBlock;io->Media.LogicalPartition=(h==&PartitionHandle);io->ReadBlocks=read_blocks;return Rc95LdrSuccess;}
static uint8_t PartitionPath[46];
static RC95LDR_STATUS get_path(void *c,void *h,const uint8_t **p,size_t *n)
{(void)c;if(h!=&PartitionHandle)return Rc95LdrNotFound;*p=PartitionPath;*n=sizeof(PartitionPath);return Rc95LdrSuccess;}

static RC95LDR_STATUS enumerate_gpt_fixture(
    RC95LDR_PARTITION_INFO *Parts, size_t Capacity, size_t *Count,
    void *Scratch, size_t ScratchLength);

static int test_device_path(void)
{
    uint8_t *path=PartitionPath,guid[16];uint32_t pn;uint64_t start,count;
    memset(path,0,sizeof(PartitionPath));
    path[0]=4;path[1]=1;p16(path+2,42);p32(path+4,1);p64(path+8,40);p64(path+16,61);
    path[24]=1;path[40]=2;path[41]=2;path[42]=0x7f;path[43]=0xff;p16(path+44,4);
    if(Rc95LdrParseUefiDevicePath(path,sizeof(PartitionPath),&pn,&start,&count,guid)!=Rc95LdrSuccess)return 0;
    return pn==1&&start==40&&count==61&&guid[0]==1;
}
static int test_mbr_enumeration(void)
{
    RC95LDR_UEFI_FIRMWARE_OPS ops;
    RC95LDR_PARTITION_INFO parts[8];
    RC95LDR_UEFI_BLOCK_IO partitionIo;
    RC95LDR_PARTITION_IDENTITY identity;
    size_t resolvedIndex = (size_t)-1;
    size_t count = 0, scratchSize = 512 + 128 * 128;
    uint8_t *Scratch;
    uint8_t *Entry = Disk + 446;
    uint32_t Signature = 0x78563412u;
    RC95LDR_STATUS Status;

    memset(Disk, 0, sizeof(Disk));
    p32(Disk + 440, Signature);
    Entry[4] = 0x07; /* NTFS/HPFS/exFAT partition type. */
    p32(Entry + 8, 40);
    p32(Entry + 12, 61);
    Disk[510] = 0x55;
    Disk[511] = 0xaa;
    Disk[40 * 512 + 3] = 'N';
    Disk[40 * 512 + 4] = 'T';
    Disk[40 * 512 + 5] = 'F';
    Disk[40 * 512 + 6] = 'S';
    Disk[40 * 512 + 7] = ' ';
    Disk[40 * 512 + 510] = 0x55;
    Disk[40 * 512 + 511] = 0xaa;

    memset(PartitionPath, 0, sizeof(PartitionPath));
    PartitionPath[0] = 4;
    PartitionPath[1] = 1;
    p16(PartitionPath + 2, 42);
    p32(PartitionPath + 4, 1);
    p64(PartitionPath + 8, 40);
    p64(PartitionPath + 16, 61);
    p32(PartitionPath + 24, Signature);
    PartitionPath[40] = 1; /* MBR partition format. */
    PartitionPath[41] = 1; /* MBR signature type. */
    PartitionPath[42] = 0x7f;
    PartitionPath[43] = 0xff;
    p16(PartitionPath + 44, 4);

    memset(&ops, 0, sizeof(ops));
    ops.GetHandleCount = count_handles;
    ops.GetHandleAt = get_handle;
    ops.OpenBlockIo = open_io;
    ops.GetDevicePath = get_path;
    Scratch = malloc(scratchSize);
    if (!Scratch)
        return 0;

    Status = Rc95LdrUefiEnumeratePartitions(&ops, parts, 8, &count,
        Scratch, scratchSize);
    free(Scratch);
    if (Status != Rc95LdrSuccess || count != 1 ||
        parts[0].Style != Rc95LdrPartitionMbr ||
        parts[0].MbrDiskSignature != Signature ||
        parts[0].StartLba != 40 || parts[0].BlockCount != 61 ||
        parts[0].FileSystem != Rc95LdrFsNtfs ||
        parts[0].FirmwareHandleIndex != 1 ||
        parts[0].ParentDiskHandleIndex != 0 ||
        parts[0].FirmwarePartitionNumber != 1)
        return 0;

    if (open_io(NULL, &PartitionHandle, &partitionIo) != Rc95LdrSuccess ||
        Rc95LdrUefiValidatePartitionHandle(&parts[0], &partitionIo,
            PartitionPath, sizeof(PartitionPath)) != Rc95LdrSuccess)
        return 0;

    memset(&identity, 0, sizeof(identity));
    identity.Kind = Rc95LdrPartitionIdMbr;
    identity.MbrDiskSignature = Signature;
    identity.MbrPartitionOffsetBytes = 40u * 512u;
    if (Rc95LdrResolvePartition(parts, count, &identity, Rc95LdrFsNtfs,
            &resolvedIndex) != Rc95LdrSuccess || resolvedIndex != 0)
        return 0;
    identity.MbrPartitionOffsetBytes++;
    if (Rc95LdrResolvePartition(parts, count, &identity, Rc95LdrFsUnknown,
            &resolvedIndex) != Rc95LdrNotFound)
        return 0;

    /* The exact byte offset is the UEFI device-path identity, not a rounded LBA. */
    p64(PartitionPath + 8, 41);
    if (Rc95LdrUefiValidatePartitionHandle(&parts[0], &partitionIo,
            PartitionPath, sizeof(PartitionPath)) != Rc95LdrNotFound)
        return 0;
    p64(PartitionPath + 8, 40);
    p32(PartitionPath + 24, Signature ^ 1u);
    if (Rc95LdrUefiValidatePartitionHandle(&parts[0], &partitionIo,
            PartitionPath, sizeof(PartitionPath)) != Rc95LdrNotFound)
        return 0;
    return 1;
}

static int
test_multiple_primary_mbr_partitions(void)
{
    RC95LDR_UEFI_FIRMWARE_OPS Ops;
    RC95LDR_PARTITION_INFO Parts[4];
    uint8_t Scratch[512u + 128u * 128u];
    size_t Count = 0, OldHandleCount = TestHandleCount;
    RC95LDR_STATUS Status;
    unsigned i;

    /* Each filesystem probe overwrites the scratch sector. The second MBR
       entry must still come from LBA zero rather than the first VBR. */
    memset(Disk, 0, sizeof(Disk));
    p32(Disk + 440, 0x12345678);
    Disk[510] = 0x55;
    Disk[511] = 0xaa;
    for (i = 0; i < 2; ++i)
    {
        uint8_t *Entry = Disk + 446 + i * 16;
        uint32_t Start = 8u + i * 32u;
        uint8_t *Vbr = Disk + Start * 512u;
        Entry[4] = 7;
        p32(Entry + 8, Start);
        p32(Entry + 12, 16);
        memcpy(Vbr + 3, "NTFS ", 5);
        Vbr[510] = 0x55;
        Vbr[511] = 0xaa;
    }
    memset(&Ops, 0, sizeof(Ops));
    Ops.GetHandleCount = count_handles;
    Ops.GetHandleAt = get_handle;
    Ops.OpenBlockIo = open_io;
    Ops.GetDevicePath = get_path;
    TestHandleCount = 1;
    Status = Rc95LdrUefiEnumeratePartitions(&Ops, Parts, 4, &Count,
                                            Scratch, sizeof(Scratch));
    TestHandleCount = OldHandleCount;
    return Status == Rc95LdrSuccess && Count == 2 &&
        Parts[0].StartLba == 8 && Parts[1].StartLba == 40 &&
        Parts[0].FileSystem == Rc95LdrFsNtfs &&
        Parts[1].FileSystem == Rc95LdrFsNtfs;
}

static int
test_mbr_cloned_disk_identity(void)
{
    RC95LDR_UEFI_FIRMWARE_OPS Ops;
    RC95LDR_PARTITION_INFO Parts[4];
    RC95LDR_PARTITION_IDENTITY Identity;
    size_t Count = 0, ResolvedIndex = (size_t)-1;
    size_t ScratchLength = 512u + 128u * 128u;
    uint8_t *Scratch = (uint8_t *)malloc(ScratchLength);
    uint8_t *Entry;
    uint32_t Signature = 0x78563412u;
    RC95LDR_STATUS Status;

    if (!Scratch)
        return 0;
    memset(Disk, 0, sizeof(Disk));
    TestBlockSize = 512u;
    TestPartitionLastBlock = 60u;
    p32(Disk + 440, Signature);
    Entry = Disk + 446;
    Entry[4] = 0x07u;
    p32(Entry + 8, 40u);
    p32(Entry + 12, 61u);
    Disk[510] = 0x55u;
    Disk[511] = 0xaau;
    memcpy(Disk2, Disk, sizeof(Disk));

    memset(PartitionPath, 0, sizeof(PartitionPath));
    PartitionPath[0] = 4u;
    PartitionPath[1] = 1u;
    p16(PartitionPath + 2, 42u);
    p32(PartitionPath + 4, 1u);
    p64(PartitionPath + 8, 40u);
    p64(PartitionPath + 16, 61u);
    p32(PartitionPath + 24, Signature);
    PartitionPath[40] = 1u;
    PartitionPath[41] = 1u;
    PartitionPath[42] = 0x7fu;
    PartitionPath[43] = 0xffu;
    p16(PartitionPath + 44, 4u);

    memset(&Ops, 0, sizeof(Ops));
    Ops.GetHandleCount = count_handles;
    Ops.GetHandleAt = get_handle;
    Ops.OpenBlockIo = open_io;
    Ops.GetDevicePath = get_path;
    TestHandleCount = 3u;
    Status = Rc95LdrUefiEnumeratePartitions(&Ops, Parts, 4u, &Count,
        Scratch, ScratchLength);
    TestHandleCount = 2u;
    free(Scratch);

    if (Status != Rc95LdrSuccess || Count != 2u ||
        Parts[0].ParentDiskHandleIndex != 0u ||
        Parts[1].ParentDiskHandleIndex != 2u ||
        Parts[0].MbrDiskSignature != Parts[1].MbrDiskSignature ||
        Parts[0].StartLba != Parts[1].StartLba ||
        Parts[0].BlockCount != Parts[1].BlockCount ||
        Rc95LdrGetPartitionIdentity(&Parts[0], &Identity) != Rc95LdrSuccess)
        return 0;

    /* MBR clones share both the 32-bit disk signature and byte offset.
       The resolver must report ambiguity, not choose the first disk. */
    Status = Rc95LdrResolvePartition(Parts, Count, &Identity,
        Rc95LdrFsUnknown, &ResolvedIndex);
    return Status == Rc95LdrCorruptData &&
        ResolvedIndex == (size_t)-1;
}


static void
build_ebr_fixture(int Variant)
{
    uint8_t *Ebr1, *Ebr2;
    memset(Disk, 0, sizeof(Disk));
    TestBlockSize = 512u;
    p32(Disk + 440, 0x78563412u);
    Disk[446 + 4] = 0x0fu;
    p32(Disk + 446 + 8, 100u);
    p32(Disk + 446 + 12, 200u);
    Disk[510] = 0x55; Disk[511] = 0xaa;

    Ebr1 = Disk + 100u * 512u;
    Ebr1[446 + 4] = 0x07;
    p32(Ebr1 + 446 + 8, 1u);
    p32(Ebr1 + 446 + 12, Variant == 4 ? 80u : 20u);
    Ebr1[462 + 4] = 0x0fu;
    p32(Ebr1 + 462 + 8, Variant == 3 ? 199u : 60u);
    p32(Ebr1 + 462 + 12, Variant == 3 ? 10u : 140u);
    Ebr1[510] = 0x55; Ebr1[511] = 0xaa;

    Ebr2 = Disk + 160u * 512u;
    Ebr2[446 + 4] = 0x07;
    p32(Ebr2 + 446 + 8, 1u);
    p32(Ebr2 + 446 + 12, 30u);
    if (Variant == 2)
    {
        /* Link back to EBR #1: a cycle must be rejected. */
        Ebr2[462 + 4] = 0x0fu;
        p32(Ebr2 + 462 + 8, 0u);
        p32(Ebr2 + 462 + 12, 200u);
    }
    Ebr2[510] = 0x55; Ebr2[511] = 0xaa;

    if (Variant == 1)
    {
        /* Corrupt the second EBR signature after a valid first partition. */
        Ebr2[510] = 0;
        Ebr2[511] = 0;
    }
    if (Variant == 4)
    {
        /* Place second logical data in the first logical partition's range. */
        p32(Ebr2 + 446 + 8, 1u);
    }
}

static RC95LDR_STATUS
enumerate_ebr_fixture(RC95LDR_PARTITION_INFO *Parts, size_t Capacity,
    size_t *Count, void *Scratch, size_t ScratchLength)
{
    RC95LDR_UEFI_FIRMWARE_OPS Ops;
    memset(&Ops, 0, sizeof(Ops));
    Ops.GetHandleCount = count_handles;
    Ops.GetHandleAt = get_handle;
    Ops.OpenBlockIo = open_io;
    Ops.GetDevicePath = get_path;
    return Rc95LdrUefiEnumeratePartitions(&Ops, Parts, Capacity, Count,
        Scratch, ScratchLength);
}

static int
test_ebr_chain_traversal_and_validation(void)
{
    RC95LDR_PARTITION_INFO Parts[256];
    size_t Count, ScratchLength = 512u + 128u * 128u;
    uint8_t *Scratch = (uint8_t *)malloc(ScratchLength);
    RC95LDR_STATUS Status;
    int Variant;

    if (!Scratch)
        return 0;
    TestHandleCount = 1u;

    /* A two-member chain yields logical partitions numbered 5 and 6.
       Logical start is relative to each EBR; the link is relative to base. */
    build_ebr_fixture(0);
    Count = 0;
    Status = enumerate_ebr_fixture(Parts, 8u, &Count, Scratch, ScratchLength);
    if (Status != Rc95LdrSuccess || Count != 2u ||
        Parts[0].StartLba != 101u || Parts[0].BlockCount != 20u ||
        Parts[0].FirmwarePartitionNumber != 5u ||
        Parts[1].StartLba != 161u || Parts[1].BlockCount != 30u ||
        Parts[1].FirmwarePartitionNumber != 6u ||
        Parts[0].MbrDiskSignature != 0x78563412u ||
        Parts[1].ParentDiskHandleIndex != 0u)
    {
        free(Scratch);
        TestHandleCount = 2u;
        return 0;
    }

    /* Corruption after one valid logical partition must roll back the list. */
    for (Variant = 1; Variant <= 4; ++Variant)
    {
        build_ebr_fixture(Variant);
        Count = 99u;
        Status = enumerate_ebr_fixture(Parts, 8u, &Count,
            Scratch, ScratchLength);
        if (Status != Rc95LdrCorruptData || Count != 0u)
        {
            free(Scratch);
            TestHandleCount = 2u;
            return 0;
        }
    }

    /* The 129th EBR exceeds the fixed 128-sector traversal bound.
       Build non-overlapping one-sector logical volumes between EBR sectors. */
    memset(Disk, 0, sizeof(Disk));
    p32(Disk + 440, 0x78563412u);
    Disk[446 + 4] = 0x0fu;
    p32(Disk + 446 + 8, 100u);
    p32(Disk + 446 + 12, 500u);
    Disk[510] = 0x55; Disk[511] = 0xaa;
    {
        unsigned EbrIndex;
        for (EbrIndex = 0; EbrIndex < 129u; ++EbrIndex)
        {
            uint64_t EbrLba = 100u + (uint64_t)EbrIndex * 2u;
            uint8_t *Ebr = Disk + (size_t)EbrLba * 512u;
            Ebr[446 + 4] = 0x07;
            p32(Ebr + 446 + 8, 1u);
            p32(Ebr + 446 + 12, 1u);
            Ebr[510] = 0x55; Ebr[511] = 0xaa;
            if (EbrIndex < 128u)
            {
                uint32_t Relative = (EbrIndex + 1u) * 2u;
                Ebr[462 + 4] = 0x0fu;
                p32(Ebr + 462 + 8, Relative);
                p32(Ebr + 462 + 12, 500u - Relative);
            }
        }
    }
    Count = 99u;
    Status = enumerate_ebr_fixture(Parts, 256u, &Count,
        Scratch, ScratchLength);
    free(Scratch);
    TestHandleCount = 2u;
    return Status == Rc95LdrCorruptData && Count == 0u;
}

static int
test_protective_mbr_never_falls_back_to_mbr(void)
{
    RC95LDR_PARTITION_INFO Parts[8];
    RC95LDR_UEFI_FIRMWARE_OPS Ops;
    size_t Count = 99u, ScratchLength = 512u + 128u * 128u;
    uint8_t *Scratch = (uint8_t *)malloc(ScratchLength);
    RC95LDR_STATUS Status;

    if (!Scratch) return 0;
    memset(Disk, 0, sizeof(Disk));
    TestBlockSize = 512u;
    Disk[450] = 0xee;
    p32(Disk + 454, 1u);
    p32(Disk + 458, (uint32_t)(sizeof(Disk) / 512u - 1u));
    Disk[510] = 0x55; Disk[511] = 0xaa;
    /* A competing ordinary MBR entry must not leak through GPT fallback. */
    Disk[466] = 0x07;
    p32(Disk + 470, 40u);
    p32(Disk + 474, 20u);
    /* LBA 1 intentionally lacks the EFI PART signature. */

    Status = enumerate_gpt_fixture(Parts, 8u, &Count, Scratch, ScratchLength);
    free(Scratch);
    if (Status != Rc95LdrCorruptData || Count != 0u)
        return 0;

    Scratch = (uint8_t *)malloc(ScratchLength);
    if (!Scratch) return 0;
    memset(&Ops, 0, sizeof(Ops));
    Ops.GetHandleCount = count_handles;
    Ops.GetHandleAt = get_handle;
    Ops.OpenBlockIo = open_io;
    Ops.GetDevicePath = get_path;
    Count = 99u;
    Status = Rc95LdrUefiEnumeratePartitions(&Ops, Parts, 8u, &Count,
        Scratch, ScratchLength);
    free(Scratch);
    return Status == Rc95LdrCorruptData && Count == 0u;
}


static void
build_gpt_image(uint32_t blockSize, unsigned partCount, int variant)
{
    uint8_t *Header, *Entries;
    unsigned i, j;
    size_t entryBytes = 128u * 128u;

    TestBlockSize = blockSize;
    memset(Disk, 0, sizeof(Disk));
    Header = Disk + blockSize;
    Entries = Disk + (size_t)2u * blockSize;

    /* Protective MBR: a malformed GPT must never fall back to MBR discovery. */
    Disk[446 + 4] = 0xee;
    p32(Disk + 446 + 8, 1);
    p32(Disk + 446 + 12, (uint32_t)(sizeof(Disk) / blockSize - 1u));
    Disk[510] = 0x55;
    Disk[511] = 0xaa;

    p64(Header, 0x5452415020494645ULL);
    p32(Header + 8, 0x00010000u);
    p32(Header + 12, 92u);
    p64(Header + 24, 1u);
    {
        uint64_t LastLba = sizeof(Disk) / blockSize - 1u;
        uint64_t EntryBlocks = (entryBytes + blockSize - 1u) / blockSize;
        uint64_t BackupEntriesLba = LastLba - EntryBlocks;
        p64(Header + 32, LastLba);
        p64(Header + 40, 34u);
        p64(Header + 48, BackupEntriesLba - 1u);
    }
    for (j = 0; j < 16; ++j)
        Header[56 + j] = (uint8_t)(0x55u + j);
    p64(Header + 72, 2u);
    p32(Header + 80, 128u);
    p32(Header + 84, 128u);

    for (i = 0; i < partCount; ++i)
    {
        uint8_t *Entry = Entries + (size_t)i * 128u;
        for (j = 0; j < 16; ++j)
        {
            Entry[j] = (uint8_t)(0x20u + j); /* Basic-data type GUID */
            Entry[16 + j] = (uint8_t)(0x70u + i * 16u + j);
        }
        p64(Entry + 32, 40u + (uint64_t)i * 20u);
        p64(Entry + 40, 59u + (uint64_t)i * 20u);
    }

    if (variant == 1 && partCount > 1)
        memcpy(Entries + 128 + 16, Entries + 16, 16); /* Duplicate unique GUID */
    if (variant == 2 && partCount)
        memset(Entries + 16, 0, 16);                 /* Zero unique GUID */
    if (variant == 3 && partCount)
        p64(Entries + 32, 33u);                      /* Before FirstUsableLba */
    if (variant == 4 && partCount > 1)
    {
        p64(Entries + 128 + 32, 50u);
        p64(Entries + 128 + 40, 69u);                /* Overlap */
    }
    if (variant == 5)
        p64(Header + 72, 120u);                      /* Entry array in usable area */
    if (variant == 6)
        p64(Header + 24, 2u);                        /* Wrong MyLBA */
    if (variant == 7)
        memset(Header + 56, 0, 16);                  /* Zero disk GUID */
    if (variant == 8)
        p32(Header + 84, 127u);                      /* Invalid entry size */

    p32(Header + 88, crc32(Entries, entryBytes));
    p32(Header + 16, 0);
    p32(Header + 16, crc32(Header, 92));
    {
        uint64_t LastLba = sizeof(Disk) / blockSize - 1u;
        uint64_t EntryBlocks = (entryBytes + blockSize - 1u) / blockSize;
        uint64_t BackupEntriesLba = LastLba - EntryBlocks;
        uint8_t *BackupEntries = Disk + (size_t)BackupEntriesLba * blockSize;
        uint8_t *BackupHeader = Disk + (size_t)LastLba * blockSize;
        memcpy(BackupEntries, Entries, entryBytes);
        p64(BackupHeader, 0x5452415020494645ULL);
        p32(BackupHeader + 8, 0x00010000u);
        p32(BackupHeader + 12, 92u);
        p64(BackupHeader + 24, LastLba);
        p64(BackupHeader + 32, 1u);
        p64(BackupHeader + 40, 34u);
        p64(BackupHeader + 48, BackupEntriesLba - 1u);
        memcpy(BackupHeader + 56, Header + 56, 16u);
        p64(BackupHeader + 72, BackupEntriesLba);
        p32(BackupHeader + 80, 128u);
        p32(BackupHeader + 84, 128u);
        p32(BackupHeader + 88, crc32(BackupEntries, entryBytes));
        p32(BackupHeader + 16, 0);
        p32(BackupHeader + 16, crc32(BackupHeader, 92u));
        if (variant == 12)
            BackupHeader[16] ^= 0x01u;               /* Backup header CRC */
        if (variant == 13)
            BackupEntries[entryBytes - 1u] ^= 0x01u;  /* Backup array CRC */
        if (variant == 14) {
            p64(BackupHeader + 24, LastLba - 1u);     /* Wrong backup MyLBA */
            p32(BackupHeader + 16, 0);
            p32(BackupHeader + 16, crc32(BackupHeader, 92u));
        }
        if (variant == 15) {
            BackupHeader[56] ^= 0x01u;               /* Different disk GUID */
            p32(BackupHeader + 16, 0);
            p32(BackupHeader + 16, crc32(BackupHeader, 92u));
        }
    }
    if (variant == 10)
        Header[16] ^= 0x01u;                         /* Bad primary header CRC */
    if (variant == 11)
        Entries[128u * 128u - 1u] ^= 0x01u;          /* Bad primary array CRC */
}

static RC95LDR_STATUS
enumerate_gpt_fixture(RC95LDR_PARTITION_INFO *Parts, size_t Capacity,
                      size_t *Count, void *Scratch, size_t ScratchLength)
{
    RC95LDR_UEFI_FIRMWARE_OPS Ops;
    memset(&Ops, 0, sizeof(Ops));
    Ops.GetHandleCount = count_handles;
    Ops.GetHandleAt = get_handle;
    Ops.OpenBlockIo = open_io;
    Ops.GetDevicePath = get_path;
    return Rc95LdrUefiEnumerateGptPartitions(&Ops, Parts, Capacity, Count,
        Scratch, ScratchLength);
}

static int
test_gpt_disk_image_fixtures(void)
{
    RC95LDR_PARTITION_INFO Parts[8];
    size_t Count, ScratchLength = 4096u + 128u * 128u;
    uint8_t *Scratch = (uint8_t *)malloc(ScratchLength);
    RC95LDR_STATUS Status;
    RC95LDR_PARTITION_IDENTITY CloneIdentity;
    size_t ResolvedIndex;
    unsigned Variant;

    if (!Scratch)
        return 0;

    /* Valid 512-byte image with two independent partitions. */
    build_gpt_image(512u, 2u, 0);
    Count = 0;
    Status = enumerate_gpt_fixture(Parts, 8u, &Count, Scratch, ScratchLength);
    if (Status != Rc95LdrSuccess || Count != 2u ||
        Parts[0].StartLba != 40u || Parts[0].BlockCount != 20u ||
        Parts[1].StartLba != 60u || Parts[1].BlockCount != 20u ||
        Parts[0].FirmwarePartitionNumber != 1u ||
        Parts[1].FirmwarePartitionNumber != 2u ||
        memcmp(Parts[0].DiskGuid, Parts[1].DiskGuid, 16u) != 0 ||
        memcmp(Parts[0].UniqueGuid, Parts[1].UniqueGuid, 16u) == 0)
    {
        free(Scratch);
        return 0;
    }

    /* Validate a real GPT hard-drive device-path node against the discovered
       partition identity, including its unique partition GUID and geometry. */
    memset(PartitionPath, 0, sizeof(PartitionPath));
    PartitionPath[0] = 4;
    PartitionPath[1] = 1;
    p16(PartitionPath + 2, 42);
    p32(PartitionPath + 4, 1);
    p64(PartitionPath + 8, Parts[0].StartLba);
    p64(PartitionPath + 16, Parts[0].BlockCount);
    memcpy(PartitionPath + 24, Parts[0].UniqueGuid, 16);
    PartitionPath[40] = 2;
    PartitionPath[41] = 2;
    PartitionPath[42] = 0x7f;
    PartitionPath[43] = 0xff;
    p16(PartitionPath + 44, 4);
    TestPartitionLastBlock = Parts[0].BlockCount - 1u;
    {
        RC95LDR_UEFI_BLOCK_IO PartitionIo;
        if (open_io(NULL, &PartitionHandle, &PartitionIo) != Rc95LdrSuccess ||
            Rc95LdrUefiValidatePartitionHandle(&Parts[0], &PartitionIo,
                PartitionPath, sizeof(PartitionPath)) != Rc95LdrSuccess)
        {
            free(Scratch);
            return 0;
        }
        PartitionPath[24] ^= 0x80u;
        if (Rc95LdrUefiValidatePartitionHandle(&Parts[0], &PartitionIo,
                PartitionPath, sizeof(PartitionPath)) != Rc95LdrNotFound)
        {
            free(Scratch);
            return 0;
        }
        PartitionPath[24] ^= 0x80u;
        p64(PartitionPath + 8, Parts[0].StartLba + 1u);
        if (Rc95LdrUefiValidatePartitionHandle(&Parts[0], &PartitionIo,
                PartitionPath, sizeof(PartitionPath)) != Rc95LdrNotFound)
        {
            free(Scratch);
            return 0;
        }
    }
    TestPartitionLastBlock = 60u;

    /* Two physical disks are enumerated independently and retain their own
       parent-handle indices and disk GUIDs. */
    build_gpt_image(512u, 2u, 0);
    memcpy(Disk2, Disk, sizeof(Disk));
    {
        uint8_t *Header2 = Disk2 + 512u;
        uint8_t *Entries2 = Disk2 + 1024u;
        unsigned j;
        uint8_t *BackupHeader2 = Disk2 + sizeof(Disk) - 512u;
        uint8_t *BackupEntries2 = Disk2 + sizeof(Disk) - 512u - 128u * 128u;
        for (j = 0; j < 16; ++j)
        {
            Header2[56 + j] = (uint8_t)(0xa0u + j);
            BackupHeader2[56 + j] = (uint8_t)(0xa0u + j);
            Entries2[16 + j] = (uint8_t)(0xc0u + j);
            Entries2[128 + 16 + j] = (uint8_t)(0xd0u + j);
            BackupEntries2[16 + j] = (uint8_t)(0xc0u + j);
            BackupEntries2[128 + 16 + j] = (uint8_t)(0xd0u + j);
        }
        p32(Header2 + 88, crc32(Entries2, 128u * 128u));
        p32(Header2 + 16, 0);
        p32(Header2 + 16, crc32(Header2, 92u));
        p32(BackupHeader2 + 88, crc32(BackupEntries2, 128u * 128u));
        p32(BackupHeader2 + 16, 0);
        p32(BackupHeader2 + 16, crc32(BackupHeader2, 92u));
    }
    TestHandleCount = 3u;
    Count = 0;
    Status = enumerate_gpt_fixture(Parts, 8u, &Count, Scratch, ScratchLength);
    TestHandleCount = 2u;
    if (Status != Rc95LdrSuccess || Count != 4u ||
        Parts[0].ParentDiskHandleIndex != 0u ||
        Parts[2].ParentDiskHandleIndex != 2u ||
        memcmp(Parts[0].DiskGuid, Parts[2].DiskGuid, 16u) == 0 ||
        memcmp(Parts[0].UniqueGuid, Parts[2].UniqueGuid, 16u) == 0)
    {
        free(Scratch);
        return 0;
    }

    /* Different physical disks with distinct GPT identities must resolve
       to the matching record, not merely the first matching geometry. */
    if (Rc95LdrGetPartitionIdentity(&Parts[2], &CloneIdentity) !=
            Rc95LdrSuccess ||
        Rc95LdrResolvePartition(Parts, Count, &CloneIdentity,
            Rc95LdrFsUnknown, &ResolvedIndex) != Rc95LdrSuccess ||
        ResolvedIndex != 2u)
    {
        free(Scratch);
        return 0;
    }

    /* An exact sector-for-sector clone has duplicate disk and partition
       GUIDs. Enumeration retains both physical disks, but BCD resolution
       must fail closed instead of picking one based on handle order. */
    memcpy(Disk2, Disk, sizeof(Disk));
    TestHandleCount = 3u;
    Count = 0;
    Status = enumerate_gpt_fixture(Parts, 8u, &Count, Scratch, ScratchLength);
    TestHandleCount = 2u;
    if (Status != Rc95LdrSuccess || Count != 4u ||
        Parts[0].ParentDiskHandleIndex != 0u ||
        Parts[2].ParentDiskHandleIndex != 2u ||
        memcmp(Parts[0].DiskGuid, Parts[2].DiskGuid, 16u) != 0 ||
        memcmp(Parts[0].UniqueGuid, Parts[2].UniqueGuid, 16u) != 0 ||
        Rc95LdrGetPartitionIdentity(&Parts[0], &CloneIdentity) !=
            Rc95LdrSuccess)
    {
        free(Scratch);
        return 0;
    }
    ResolvedIndex = (size_t)-1;
    if (Rc95LdrResolvePartition(Parts, Count, &CloneIdentity,
            Rc95LdrFsUnknown, &ResolvedIndex) != Rc95LdrCorruptData ||
        ResolvedIndex != (size_t)-1)
    {
        free(Scratch);
        return 0;
    }

    /* The same GPT layout must parse when the logical sector is 4 KiB. */
    build_gpt_image(4096u, 2u, 0);
    Count = 0;
    Status = enumerate_gpt_fixture(Parts, 8u, &Count, Scratch, ScratchLength);
    if (Status != Rc95LdrSuccess || Count != 2u ||
        Parts[0].BlockSize != 4096u || Parts[1].StartLba != 60u ||
        Parts[0].DiskGuid[0] != 0x55u ||
        Parts[1].DiskGuid[15] != 0x64u)
    {
        free(Scratch);
        return 0;
    }

    /* Corrupt and ambiguous images fail closed and publish no partial list. */
    for (Variant = 1; Variant <= 8; ++Variant)
    {
        build_gpt_image(512u, 2u, (int)Variant);
        Count = 99u;
        Status = enumerate_gpt_fixture(Parts, 8u, &Count, Scratch, ScratchLength);
        if (Status != Rc95LdrCorruptData || Count != 0u)
        {
            free(Scratch);
            return 0;
        }
    }

    /* Header and entry-array CRC mismatches are independently detected. */
    for (Variant = 10; Variant <= 11; ++Variant)
    {
        build_gpt_image(512u, 2u, (int)Variant);
        Count = 99u;
        Status = enumerate_gpt_fixture(Parts, 8u, &Count, Scratch, ScratchLength);
        if (Status != Rc95LdrCorruptData || Count != 0u)
        {
            free(Scratch);
            return 0;
        }
    }

    /* Backup header and backup entry-array integrity are mandatory for
       both supported logical-sector sizes. */
    {
        static const uint32_t SectorSizes[] = { 512u, 4096u };
        size_t SectorIndex;
        for (SectorIndex = 0;
             SectorIndex < sizeof(SectorSizes) / sizeof(SectorSizes[0]);
             ++SectorIndex)
        {
            for (Variant = 12; Variant <= 15; ++Variant)
            {
                build_gpt_image(SectorSizes[SectorIndex], 2u, (int)Variant);
                Count = 99u;
                Status = enumerate_gpt_fixture(Parts, 8u, &Count,
                    Scratch, ScratchLength);
                if (Status != Rc95LdrCorruptData || Count != 0u)
                {
                    free(Scratch);
                    return 0;
                }
            }
        }
    }

    /* Entry-array storage must fit in the supplied scratch buffer. */
    build_gpt_image(4096u, 2u, 0);
    Count = 99u;
    Status = enumerate_gpt_fixture(Parts, 8u, &Count, Scratch, 4096u + 100u);
    if (Status != Rc95LdrBufferTooSmall || Count != 0u)
    {
        free(Scratch);
        return 0;
    }

    /* A valid image with more entries than the caller can retain is rejected. */
    build_gpt_image(512u, 2u, 0);
    Count = 99u;
    Status = enumerate_gpt_fixture(Parts, 1u, &Count, Scratch, ScratchLength);
    if (Status != Rc95LdrBufferTooSmall || Count != 0u)
    {
        free(Scratch);
        return 0;
    }

    free(Scratch);
    TestBlockSize = 512u;
    TestPartitionLastBlock = 60u;
    TestHandleCount = 2u;
    return 1;
}

int main(void)
{
    if (!test_device_path())
        return 1;
    TestBlockSize = 512u;
    if (!test_mbr_enumeration())
    {
        puts("RC95LDR UEFI MBR/device-path tests failed");
        return 1;
    }
    if (!test_gpt_disk_image_fixtures())
    {
        puts("RC95LDR UEFI GPT disk-image fixtures failed");
        return 1;
    }
    if (!test_multiple_primary_mbr_partitions())
    {
        puts("RC95LDR multiple-primary MBR enumeration failed");
        return 1;
    }
    if (!test_mbr_cloned_disk_identity())
    {
        puts("RC95LDR cloned MBR disk identity tests failed");
        return 1;
    }
    if (!test_ebr_chain_traversal_and_validation())
    {
        puts("RC95LDR UEFI EBR-chain traversal tests failed");
        return 1;
    }
    if (!test_protective_mbr_never_falls_back_to_mbr())
    {
        puts("RC95LDR protective-MBR handling tests failed");
        return 1;
    }
    puts("RC95LDR UEFI GPT/MBR disk-image tests passed");
    return 0;
}
