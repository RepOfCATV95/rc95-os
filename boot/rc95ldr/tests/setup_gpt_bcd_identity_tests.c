#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../../../base/setup/lib/utils/rc95gptbcdidentity.h"

typedef struct _FIXTURE
{
    unsigned char DiskGuid[RC95_GPT_GUID_SIZE];
    unsigned char PartitionGuid[RC95_GPT_GUID_SIZE];
    int IsGptDisk;
    int DiskGuidValid;
    int IsGptPartition;
    int HasVolume;
    int Token;
} FIXTURE;

static void
SetGuid(unsigned char Guid[RC95_GPT_GUID_SIZE], unsigned char Seed)
{
    unsigned int Index;
    for (Index = 0; Index < RC95_GPT_GUID_SIZE; ++Index)
        Guid[Index] = (unsigned char)(Seed + Index);
}

static void
Consider(RC95_GPT_BCD_RESOLVER *Resolver, FIXTURE *Fixture)
{
    Rc95GptBcdResolverConsider(
        Resolver,
        Fixture->IsGptDisk,
        Fixture->DiskGuidValid,
        Fixture->DiskGuid,
        Fixture->IsGptPartition,
        Fixture->PartitionGuid,
        Fixture->HasVolume,
        &Fixture->Token);
}

static void
InitializeFixture(FIXTURE *Fixture, unsigned char DiskSeed,
                  unsigned char PartitionSeed)
{
    memset(Fixture, 0, sizeof(*Fixture));
    SetGuid(Fixture->DiskGuid, DiskSeed);
    SetGuid(Fixture->PartitionGuid, PartitionSeed);
    Fixture->IsGptDisk = 1;
    Fixture->DiskGuidValid = 1;
    Fixture->IsGptPartition = 1;
    Fixture->HasVolume = 1;
}

static void
TestExactPairMatches(void)
{
    RC95_GPT_BCD_RESOLVER Resolver;
    FIXTURE Candidate;
    unsigned char DiskGuid[RC95_GPT_GUID_SIZE];
    unsigned char PartitionGuid[RC95_GPT_GUID_SIZE];

    SetGuid(DiskGuid, 0x10);
    SetGuid(PartitionGuid, 0x40);
    InitializeFixture(&Candidate, 0x10, 0x40);
    Rc95GptBcdResolverInitialize(&Resolver, DiskGuid, PartitionGuid);
    Consider(&Resolver, &Candidate);
    assert(Rc95GptBcdResolverGetResult(&Resolver) == &Candidate.Token);
}

static void
TestZeroIdentityGuidsRejected(void)
{
    RC95_GPT_BCD_RESOLVER Resolver;
    FIXTURE Candidate;
    unsigned char ZeroGuid[RC95_GPT_GUID_SIZE] = {0};
    unsigned char ValidGuid[RC95_GPT_GUID_SIZE];

    SetGuid(ValidGuid, 0x20);
    InitializeFixture(&Candidate, 0x10, 0x40);

    Rc95GptBcdResolverInitialize(&Resolver, ZeroGuid, ValidGuid);
    Consider(&Resolver, &Candidate);
    assert(Rc95GptBcdResolverGetResult(&Resolver) == 0);

    Rc95GptBcdResolverInitialize(&Resolver, ValidGuid, ZeroGuid);
    Consider(&Resolver, &Candidate);
    assert(Rc95GptBcdResolverGetResult(&Resolver) == 0);
}

static void
TestClonedDiskGuidRequiresPartitionGuid(void)
{
    RC95_GPT_BCD_RESOLVER Resolver;
    FIXTURE CloneOtherPartition, IntendedPartition;
    unsigned char DiskGuid[RC95_GPT_GUID_SIZE];
    unsigned char PartitionGuid[RC95_GPT_GUID_SIZE];

    SetGuid(DiskGuid, 0x10);
    SetGuid(PartitionGuid, 0x60);
    InitializeFixture(&CloneOtherPartition, 0x10, 0x70);
    InitializeFixture(&IntendedPartition, 0x10, 0x60);

    Rc95GptBcdResolverInitialize(&Resolver, DiskGuid, PartitionGuid);
    Consider(&Resolver, &CloneOtherPartition);
    Consider(&Resolver, &IntendedPartition);
    assert(Rc95GptBcdResolverGetResult(&Resolver) == &IntendedPartition.Token);
}

static void
TestSamePartitionGuidOnDifferentDiskDoesNotMatch(void)
{
    RC95_GPT_BCD_RESOLVER Resolver;
    FIXTURE OtherDiskSamePartitionGuid, IntendedPartition;
    unsigned char DiskGuid[RC95_GPT_GUID_SIZE];
    unsigned char PartitionGuid[RC95_GPT_GUID_SIZE];

    SetGuid(DiskGuid, 0x10);
    SetGuid(PartitionGuid, 0x60);
    InitializeFixture(&OtherDiskSamePartitionGuid, 0x30, 0x60);
    InitializeFixture(&IntendedPartition, 0x10, 0x60);

    Rc95GptBcdResolverInitialize(&Resolver, DiskGuid, PartitionGuid);
    Consider(&Resolver, &OtherDiskSamePartitionGuid);
    Consider(&Resolver, &IntendedPartition);
    assert(Rc95GptBcdResolverGetResult(&Resolver) == &IntendedPartition.Token);
}

static void
TestDuplicateExactPairIsAmbiguousEvenIfSecondIsUnmounted(void)
{
    RC95_GPT_BCD_RESOLVER Resolver;
    FIXTURE First, DuplicateWithoutVolume;
    unsigned char DiskGuid[RC95_GPT_GUID_SIZE];
    unsigned char PartitionGuid[RC95_GPT_GUID_SIZE];

    SetGuid(DiskGuid, 0x10);
    SetGuid(PartitionGuid, 0x60);
    InitializeFixture(&First, 0x10, 0x60);
    InitializeFixture(&DuplicateWithoutVolume, 0x10, 0x60);
    DuplicateWithoutVolume.HasVolume = 0;

    Rc95GptBcdResolverInitialize(&Resolver, DiskGuid, PartitionGuid);
    Consider(&Resolver, &First);
    Consider(&Resolver, &DuplicateWithoutVolume);
    assert(Rc95GptBcdResolverGetResult(&Resolver) == 0);
    assert(Resolver.Ambiguous);
}

static void
TestMissingVolumeAssociationRejected(void)
{
    RC95_GPT_BCD_RESOLVER Resolver;
    FIXTURE Candidate;
    unsigned char DiskGuid[RC95_GPT_GUID_SIZE];
    unsigned char PartitionGuid[RC95_GPT_GUID_SIZE];

    SetGuid(DiskGuid, 0x10);
    SetGuid(PartitionGuid, 0x60);
    InitializeFixture(&Candidate, 0x10, 0x60);
    Candidate.HasVolume = 0;

    Rc95GptBcdResolverInitialize(&Resolver, DiskGuid, PartitionGuid);
    Consider(&Resolver, &Candidate);
    assert(Rc95GptBcdResolverGetResult(&Resolver) == 0);
}

static void
TestZeroInventoryGuidsIgnored(void)
{
    RC95_GPT_BCD_RESOLVER Resolver;
    FIXTURE ZeroDiskGuid, ZeroPartitionGuid, Valid;
    unsigned char DiskGuid[RC95_GPT_GUID_SIZE];
    unsigned char PartitionGuid[RC95_GPT_GUID_SIZE];

    SetGuid(DiskGuid, 0x10);
    SetGuid(PartitionGuid, 0x60);
    InitializeFixture(&ZeroDiskGuid, 0x10, 0x60);
    memset(ZeroDiskGuid.DiskGuid, 0, sizeof(ZeroDiskGuid.DiskGuid));
    InitializeFixture(&ZeroPartitionGuid, 0x10, 0x60);
    memset(ZeroPartitionGuid.PartitionGuid, 0, sizeof(ZeroPartitionGuid.PartitionGuid));
    InitializeFixture(&Valid, 0x10, 0x60);

    Rc95GptBcdResolverInitialize(&Resolver, DiskGuid, PartitionGuid);
    Consider(&Resolver, &ZeroDiskGuid);
    Consider(&Resolver, &ZeroPartitionGuid);
    Consider(&Resolver, &Valid);
    assert(Rc95GptBcdResolverGetResult(&Resolver) == &Valid.Token);
}

static void
TestMalformedInventoryEntriesIgnored(void)
{
    RC95_GPT_BCD_RESOLVER Resolver;
    FIXTURE Candidate, Valid;
    unsigned char DiskGuid[RC95_GPT_GUID_SIZE];
    unsigned char PartitionGuid[RC95_GPT_GUID_SIZE];

    SetGuid(DiskGuid, 0x10);
    SetGuid(PartitionGuid, 0x60);
    InitializeFixture(&Candidate, 0x10, 0x60);
    Candidate.DiskGuidValid = 0;
    InitializeFixture(&Valid, 0x10, 0x60);

    Rc95GptBcdResolverInitialize(&Resolver, DiskGuid, PartitionGuid);
    Consider(&Resolver, &Candidate);
    Candidate.DiskGuidValid = 1;
    Candidate.IsGptDisk = 0;
    Consider(&Resolver, &Candidate);
    Candidate.IsGptDisk = 1;
    Candidate.IsGptPartition = 0;
    Consider(&Resolver, &Candidate);
    Consider(&Resolver, &Valid);
    assert(Rc95GptBcdResolverGetResult(&Resolver) == &Valid.Token);
}

int
main(void)
{
    TestExactPairMatches();
    TestZeroIdentityGuidsRejected();
    TestClonedDiskGuidRequiresPartitionGuid();
    TestSamePartitionGuidOnDifferentDiskDoesNotMatch();
    TestDuplicateExactPairIsAmbiguousEvenIfSecondIsUnmounted();
    TestMissingVolumeAssociationRejected();
    TestZeroInventoryGuidsIgnored();
    TestMalformedInventoryEntriesIgnored();
    puts("GPT BCD identity resolver tests passed");
    return 0;
}
