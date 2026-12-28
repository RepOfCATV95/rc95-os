/*
 * PROJECT:    RC95-OS Setup
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Resolve an unattended target by stable on-disk identity
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "rc95sup_header.h"

static BOOLEAN
MatchGuid(const GUID *Guid, const uint8_t *Bytes)
{
    ULONG D1 = ((ULONG)Bytes[0] << 24) | ((ULONG)Bytes[1] << 16) |
               ((ULONG)Bytes[2] << 8) | Bytes[3];
    USHORT D2 = ((USHORT)Bytes[4] << 8) | Bytes[5];
    USHORT D3 = ((USHORT)Bytes[6] << 8) | Bytes[7];
    return Guid->Data1 == D1 && Guid->Data2 == D2 && Guid->Data3 == D3 &&
           RtlCompareMemory(Guid->Data4, Bytes + 8, 8) == 8;
}

static BOOLEAN
MatchDisk(const RC95_ANSWER *Answer, PDISKENTRY Disk)
{
    if (Answer->DiskStyle == 1)
        return Disk->DiskStyle == PARTITION_STYLE_MBR && Disk->LayoutBuffer &&
               Disk->LayoutBuffer->Signature == Answer->MbrSignature;
    return Disk->DiskStyle == PARTITION_STYLE_GPT && Disk->GptDiskIdValid &&
           MatchGuid(&Disk->GptDiskId, Answer->DiskGuid);
}

static BOOLEAN
MatchPartition(const RC95_ANSWER *Answer, PPARTENTRY Part)
{
    /* GPT OS images belong on a basic-data partition, never on an ESP,
     * MSR, recovery or vendor partition even if its identity matches. */
    static const GUID BasicData = {0xebd0a0a2,0xb9e5,0x4433,{0x87,0xc0,0x68,0xb6,0xb7,0x26,0x99,0xc7}};
    ULONG Bps = Part->DiskEntry->BytesPerSector;
    if (Answer->DiskStyle == 2 &&
        (!Part->IsGptPartition || !MatchGuid(&Part->GptPartitionId, Answer->PartitionGuid) ||
         RtlCompareMemory(&Part->GptPartitionType, &BasicData, sizeof(GUID)) != sizeof(GUID)))
        return FALSE;
    if (!Part->IsPartitioned || Part->New || !Part->Volume ||
        Part->IsGptPartition != (Answer->DiskStyle == 2) ||
        (!Part->IsGptPartition && IsContainerPartition(Part->PartitionType)) ||
        Bps < 512 || Bps > 4096 || (Bps & (Bps - 1)) != 0 ||
        !Part->PartitionNumber || Part->StartSector.QuadPart > UINT64_MAX / Bps ||
        Part->SectorCount.QuadPart > UINT64_MAX / Bps)
        return FALSE;
    return Part->StartSector.QuadPart * Bps == Answer->PartitionOffset &&
           Part->SectorCount.QuadPart * Bps == Answer->PartitionLength;
}

PPARTENTRY
ResolveAnswerTarget(PPARTLIST List, const RC95_ANSWER *Answer)
{
    PLIST_ENTRY Link;
    PDISKENTRY Disk = NULL;
    PPARTENTRY Match = NULL;
    PLIST_ENTRY Heads[2];
    ULONG I, Count;
    if (!List || !Answer->Enabled) return NULL;

    /* Reject cloned disk identities, not merely duplicate disk numbers. */
    for (Link = List->DiskListHead.Flink; Link != &List->DiskListHead; Link = Link->Flink)
    {
        PDISKENTRY Entry = CONTAINING_RECORD(Link, DISKENTRY, ListEntry);
        if (!MatchDisk(Answer, Entry)) continue;
        if (Disk) return NULL;
        Disk = Entry;
    }
    if (!Disk || Disk->NewDisk) return NULL;
    if (Answer->DiskStyle == 2)
    {
        Heads[0] = &Disk->GptPartListHead;
        Count = 1;
    }
    else
    {
        Heads[0] = &Disk->PrimaryPartListHead;
        Heads[1] = &Disk->LogicalPartListHead;
        Count = 2;
    }
    for (I = 0; I < Count; ++I)
    {
        ULONG GuidMatches = 0;
        for (Link = Heads[I]->Flink; Link != Heads[I]; Link = Link->Flink)
        {
            PPARTENTRY Part = CONTAINING_RECORD(Link, PARTENTRY, ListEntry);
            if (Answer->DiskStyle == 2 && Part->IsGptPartition &&
                MatchGuid(&Part->GptPartitionId, Answer->PartitionGuid) &&
                ++GuidMatches > 1)
                return NULL;
            if (!MatchPartition(Answer, Part)) continue;
            if (Match) return NULL;
            Match = Part;
        }
    }
    return Match;
}

BOOLEAN
ValidateLiveAnswerTarget(PSETUPDATA Data, PPARTENTRY Target)
{
    PPARTLIST Fresh;
    PPARTENTRY Match;
    BOOLEAN Valid;
    if (!Data->bUnattend) return TRUE;
    if (!Target || ResolveAnswerTarget(Data->PartitionList, &Data->USetupData.Answer) != Target ||
        IsProtectedSourceDisk(Data, Target->DiskEntry))
        return FALSE;
    Fresh = CreatePartitionList();
    if (!Fresh) return FALSE;
    Match = ResolveAnswerTarget(Fresh, &Data->USetupData.Answer);
    Valid = Match && Match->DiskEntry->DiskNumber == Target->DiskEntry->DiskNumber &&
            Match->PartitionNumber == Target->PartitionNumber &&
            Match->DiskEntry->BytesPerSector == Target->DiskEntry->BytesPerSector;
    DestroyPartitionList(Fresh);
    return Valid;
}
