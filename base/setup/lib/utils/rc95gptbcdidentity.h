/*
 * Portable GPT BCD identity resolver core shared by Setup and host tests.
 * A result is usable only when exactly one GPT partition matches the exact
 * (disk GUID, unique partition GUID) pair and that partition has a volume.
 */
#ifndef RC95_GPT_BCD_IDENTITY_H
#define RC95_GPT_BCD_IDENTITY_H

#define RC95_GPT_GUID_SIZE 16

typedef struct _RC95_GPT_BCD_RESOLVER
{
    const void *Match;
    int MatchHasVolume;
    int Ambiguous;
    int ValidIdentity;
    unsigned char DiskGuid[RC95_GPT_GUID_SIZE];
    unsigned char PartitionGuid[RC95_GPT_GUID_SIZE];
} RC95_GPT_BCD_RESOLVER;

static int
Rc95GptGuidIsZero(const unsigned char *Guid)
{
    unsigned int Index;
    for (Index = 0; Index < RC95_GPT_GUID_SIZE; ++Index)
    {
        if (Guid[Index] != 0)
            return 0;
    }
    return 1;
}

static int
Rc95GptGuidEqual(const unsigned char *Left, const unsigned char *Right)
{
    unsigned int Index;
    for (Index = 0; Index < RC95_GPT_GUID_SIZE; ++Index)
    {
        if (Left[Index] != Right[Index])
            return 0;
    }
    return 1;
}

static void
Rc95GptBcdResolverInitialize(
    RC95_GPT_BCD_RESOLVER *Resolver,
    const unsigned char *DiskGuid,
    const unsigned char *PartitionGuid)
{
    unsigned int Index;
    Resolver->Match = 0;
    Resolver->MatchHasVolume = 0;
    Resolver->Ambiguous = 0;
    Resolver->ValidIdentity = !Rc95GptGuidIsZero(DiskGuid) &&
                              !Rc95GptGuidIsZero(PartitionGuid);
    for (Index = 0; Index < RC95_GPT_GUID_SIZE; ++Index)
    {
        Resolver->DiskGuid[Index] = DiskGuid[Index];
        Resolver->PartitionGuid[Index] = PartitionGuid[Index];
    }
}

static void
Rc95GptBcdResolverConsider(
    RC95_GPT_BCD_RESOLVER *Resolver,
    int IsGptDisk,
    int DiskGuidValid,
    const unsigned char *CandidateDiskGuid,
    int IsGptPartition,
    const unsigned char *CandidatePartitionGuid,
    int HasVolume,
    const void *Candidate)
{
    if (!Resolver->ValidIdentity || Resolver->Ambiguous ||
        !IsGptDisk || !DiskGuidValid || !IsGptPartition ||
        Rc95GptGuidIsZero(CandidateDiskGuid) ||
        Rc95GptGuidIsZero(CandidatePartitionGuid) ||
        !Rc95GptGuidEqual(CandidateDiskGuid, Resolver->DiskGuid) ||
        !Rc95GptGuidEqual(CandidatePartitionGuid, Resolver->PartitionGuid))
    {
        return;
    }

    /* Count matches before checking volume association: unmounted duplicates
       still make the identity ambiguous and must not be hidden. */
    if (Resolver->Match != 0)
    {
        Resolver->Ambiguous = 1;
        Resolver->Match = 0;
        Resolver->MatchHasVolume = 0;
        return;
    }

    Resolver->Match = Candidate;
    Resolver->MatchHasVolume = HasVolume;
}

static const void *
Rc95GptBcdResolverGetResult(const RC95_GPT_BCD_RESOLVER *Resolver)
{
    if (!Resolver->ValidIdentity || Resolver->Ambiguous ||
        !Resolver->Match || !Resolver->MatchHasVolume)
        return 0;
    return Resolver->Match;
}

#endif /* RC95_GPT_BCD_IDENTITY_H */
