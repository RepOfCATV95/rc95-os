#include "rc95ldrmemorymap.h"
#include <reactos/rc95ldr/loaderblock.h>
#include <assert.h>
#include <string.h>

typedef struct _TEST_EFI_DESCRIPTOR {
    uint32_t Type, Pad;
    uint64_t PhysicalStart, VirtualStart, NumberOfPages, Attribute;
} TEST_EFI_DESCRIPTOR;

typedef struct _TEST_UEFI {
    TEST_EFI_DESCRIPTOR Descriptors[3];
    unsigned GetCalls, ExitCalls;
} TEST_UEFI;

static RC95LDR_STATUS BiosNext(void *ctx, uint32_t *key,
    RC95LDR_FIRMWARE_MEMORY_RANGE *range, int *done)
{
    (void)ctx;
    if (*key == 0) {
        range->Base=0x100000; range->Length=0x100000;
        range->Kind=Rc95LdrFirmwareMemoryAvailable; *key=1; *done=0;
    } else if (*key == 1) {
        range->Base=0x200000; range->Length=0x1000;
        range->Kind=Rc95LdrFirmwareMemoryUnusable; *key=2; *done=0;
    } else if (*key == 2) {
        range->Base=0x201000; range->Length=0x2ff000;
        range->Kind=Rc95LdrFirmwareMemoryAvailable; *key=3; *done=0;
    } else *done=1;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS GetMap(void *ctx, void *buffer, size_t *bytes,
    size_t *stride, uint64_t *key, uint32_t *version)
{
    TEST_UEFI *u=(TEST_UEFI*)ctx;
    size_t need=sizeof(u->Descriptors);
    ++u->GetCalls;
    if (*bytes < need) return Rc95LdrBufferTooSmall;
    memcpy(buffer,u->Descriptors,need);
    *bytes=need; *stride=sizeof(TEST_EFI_DESCRIPTOR);
    *key=u->GetCalls; *version=1;
    return Rc95LdrSuccess;
}
static RC95LDR_STATUS ExitBoot(void *ctx, uint64_t image, uint64_t key)
{
    TEST_UEFI *u=(TEST_UEFI*)ctx;
    (void)image; (void)key; ++u->ExitCalls;
    return Rc95LdrSuccess;
}

static void TestNonPaeMemoryLimit(void)
{
    RC95LDR_FIRMWARE_MEMORY_RANGE fw[3] = {0};
    RC95LDR_MEMORY_RESERVATION res = {0};
    RC95LDR_MEMORYMAP_RESULT map;
    const uint64_t limit = UINT64_C(0x100000000);
    fw[0].Base = 0x100000; fw[0].Length = 0x100000;
    fw[1].Base = limit - 0x2000; fw[1].Length = 0x4000;
    fw[2].Base = UINT64_C(0x1000000000); fw[2].Length = 0x100000;
    fw[0].Kind = fw[1].Kind = fw[2].Kind = Rc95LdrFirmwareMemoryAvailable;
    assert(Rc95LdrBuildFinalMemoryMapBelow(fw, 3, NULL, 0, limit, &map)
        == Rc95LdrSuccess);
    assert(map.RangeCount == 2);
    assert(map.Ranges[1].BasePage == 0xffffeu && map.Ranges[1].PageCount == 2);
    assert(fw[1].Length == 0x4000 && fw[2].Base == UINT64_C(0x1000000000));
    res.Base = limit - 0x1000; res.Length = 0x1000;
    res.MemoryType = LoaderOsloaderHeap;
    assert(Rc95LdrBuildFinalMemoryMapBelow(fw, 3, &res, 1, limit, &map)
        == Rc95LdrSuccess);
    assert(map.Ranges[map.RangeCount - 1].Type == LoaderOsloaderHeap);
    res.Length = 0x2000;
    assert(Rc95LdrBuildFinalMemoryMapBelow(fw, 3, &res, 1, limit, &map)
        == Rc95LdrOutOfBounds);
    /* AMD64 uses the unrestricted builder even when the same firmware
       inventory contains memory above both IA-32 limits. */
    assert(Rc95LdrBuildFinalMemoryMap(fw, 3, NULL, 0, &map)
        == Rc95LdrSuccess);
    assert(map.RangeCount == 3);
    assert(map.Ranges[1].BasePage == 0xffffeu && map.Ranges[1].PageCount == 4);
    assert(map.Ranges[2].BasePage == UINT64_C(0x1000000) &&
           map.Ranges[2].PageCount == 0x100);
    fw[2].Length = UINT64_MAX;
    assert(Rc95LdrBuildFinalMemoryMapBelow(fw, 3, NULL, 0, limit, &map)
        == Rc95LdrCorruptData);
}

static void TestLiveBootOwnership(void)
{
    RC95LDR_RC95_NATIVE_LOADER_BLOCK block = {0};
    RC95LDR_RC95_MEMORY_DESCRIPTOR range[2] = {0};

    block.MemoryRangeCount = 2;
    block.MemoryDescriptorListHead.Flink = (uintptr_t)&range[0];
    block.MemoryDescriptorListHead.Blink = (uintptr_t)&range[1];
    range[0].ListEntry.Blink = (uintptr_t)&block.MemoryDescriptorListHead;
    range[0].ListEntry.Flink = (uintptr_t)&range[1];
    range[1].ListEntry.Blink = (uintptr_t)&range[0];
    range[1].ListEntry.Flink = (uintptr_t)&block.MemoryDescriptorListHead;
    range[0].BasePage = 0x100;
    range[0].PageCount = 8;
    range[0].MemoryType = RC95LDR_RC95_MEMORY_DATA;
    range[1].BasePage = 0x108;
    range[1].PageCount = 4;
    range[1].MemoryType = RC95LDR_RC95_MEMORY_LOADER_STACK;
    assert(Rc95LdrRc95OwnedPhysicalRange(&block, 0x100000, 0x8000,
        RC95LDR_RC95_MEMORY_DATA));
    assert(!Rc95LdrRc95OwnedPhysicalRange(&block, 0x100000, 0x8001,
        RC95LDR_RC95_MEMORY_DATA));
    assert(Rc95LdrRc95OwnedPhysicalRange(&block, 0x108fff, 1,
        RC95LDR_RC95_MEMORY_LOADER_STACK));
    assert(!Rc95LdrRc95OwnedPhysicalRange(&block, 0x108fff, 1,
        RC95LDR_RC95_MEMORY_DATA));
    range[0].MemoryType = RC95LDR_RC95_MEMORY_FREE;
    assert(!Rc95LdrRc95OwnedPhysicalRange(&block, 0x100000, 0x8000,
        RC95LDR_RC95_MEMORY_DATA));
}

int main(void)
{
    TestNonPaeMemoryLimit();
    RC95LDR_FIRMWARE_MEMORY_RANGE raw[8];
    RC95LDR_MEMORY_RESERVATION_SET reservations, nativeReservations;
    RC95LDR_NATIVE_ALLOCATION_SET nativeAllocations;
    RC95LDR_LOADED_MODULE nativeModules[7];
    size_t nativeIndex;
    int sawKernel=0,sawHal=0,sawDriver=0,sawRegistry=0,sawNls=0,sawBootResource=0,sawHeapReservation=0,sawStackReservation=0,sawPageTables=0,sawUefiMap=0;
    RC95LDR_MEMORYMAP_RESULT map;
    RC95LDR_BIOS_MEMORY_OPS bios;
    RC95LDR_UEFI_MEMORY_OPS uefi;
    MEMORY_ALLOCATION_DESCRIPTOR descriptors[8];
    LIST_ENTRY head;
    size_t count=0, rawBytes=0, stride=0;
    uint32_t version=0;
    uint8_t efiBuffer[sizeof(TEST_EFI_DESCRIPTOR)*3];
    TEST_UEFI mock;
    size_t i;
    int sawHeap=0, sawStack=0, sawBad=0, sawFree=0;

    /* Reservation insertion rejects invalid ownership types and never
       accepts a duplicate early enough to hide later set corruption. */
    {
        RC95LDR_MEMORY_RESERVATION_SET candidate, before;
        memset(&candidate, 0, sizeof(candidate));
        assert(Rc95LdrReserveMemoryRange(&candidate, 0x180000, 0x1000,
            (TYPE_OF_MEMORY)-1) == Rc95LdrInvalidParameter);
        assert(candidate.Count == 0);

        candidate.Count = 1;
        candidate.Entries[0].Base = 0x180000;
        candidate.Entries[0].Length = 0x1000;
        candidate.Entries[0].MemoryType = (TYPE_OF_MEMORY)-1;
        before = candidate;
        assert(Rc95LdrReserveMemoryRange(&candidate, 0x190000, 0x1000,
            LoaderOsloaderHeap) == Rc95LdrCorruptData);
        assert(memcmp(&candidate, &before, sizeof(candidate)) == 0);

        memset(&candidate, 0, sizeof(candidate));
        candidate.Count = 2;
        candidate.Entries[0].Base = 0x180000;
        candidate.Entries[0].Length = 0x1000;
        candidate.Entries[0].MemoryType = LoaderOsloaderHeap;
        candidate.Entries[1].Base = 0x180800;
        candidate.Entries[1].Length = 0x1000;
        candidate.Entries[1].MemoryType = LoaderOsloaderStack;
        before = candidate;
        assert(Rc95LdrReserveMemoryRange(&candidate, 0x180000, 0x1000,
            LoaderOsloaderHeap) == Rc95LdrCorruptData);
        assert(memcmp(&candidate, &before, sizeof(candidate)) == 0);

        memset(&candidate, 0, sizeof(candidate));
        candidate.Count = 1;
        candidate.Entries[0].Base = 0x180000;
        candidate.Entries[0].Length = 0x1000;
        candidate.Entries[0].MemoryType = LoaderOsloaderHeap;
        assert(Rc95LdrReserveMemoryRange(&candidate, 0x180000, 0x1000,
            LoaderOsloaderHeap) == Rc95LdrSuccess);
        assert(candidate.Count == 1);
    }

    /* Entirely omitted MMIO, partial coverage, and ordinary ownership. */
    {
        RC95LDR_FIRMWARE_MEMORY_RANGE fw[] = {
            {0x100000,0x200000,Rc95LdrFirmwareMemoryAvailable,0},
            {0xe0000000,0x1000,Rc95LdrFirmwareMemoryReserved,0}
        };
        RC95LDR_MEMORY_RESERVATION_SET mmio;
        memset(&mmio,0,sizeof(mmio));
        assert(Rc95LdrReserveMmioAperture(&mmio,0xf0000000,0x100000)==Rc95LdrSuccess);
        assert(Rc95LdrBuildFinalMemoryMap(fw,2,mmio.Entries,mmio.Count,&map)==Rc95LdrSuccess);
        assert(map.RangeCount==2);
        assert(Rc95LdrReserveMmioAperture(&mmio,0xe0000000,0x2000)==Rc95LdrSuccess);
        assert(Rc95LdrReserveMmioAperture(&mmio,0x180001,0x1000)==Rc95LdrSuccess);
        assert(Rc95LdrBuildFinalMemoryMap(fw,2,mmio.Entries,mmio.Count,&map)==Rc95LdrSuccess);
        assert(map.RangeCount==4);
        assert(map.Ranges[1].Type==LoaderFirmwarePermanent);
        assert(map.Ranges[1].PageCount==2);
        assert(Rc95LdrReserveMemoryRange(&mmio,0x180000,0x1000,LoaderSystemCode)==Rc95LdrCorruptData);
        assert(Rc95LdrReserveMemoryRange(&mmio,0xd0000000,0x1000,LoaderFirmwarePermanent)==Rc95LdrSuccess);
        assert(Rc95LdrBuildFinalMemoryMap(fw,2,mmio.Entries,mmio.Count,&map)==Rc95LdrCorruptData);
    }

    bios.Context=NULL; bios.E820Next=BiosNext;
    assert(Rc95LdrCollectBiosE820(&bios,raw,8,&count)==Rc95LdrSuccess);
    assert(count==3);

    memset(&reservations,0,sizeof(reservations));
    memset(&nativeReservations,0,sizeof(nativeReservations));
    memset(&nativeAllocations,0,sizeof(nativeAllocations));
    memset(nativeModules,0,sizeof(nativeModules));
    nativeModules[0].ImageBase=0xFFFF800000100000ULL;
    nativeModules[0].PhysicalBase=0x1000000;
    nativeModules[0].ImageSize=0x80000; nativeModules[0].PhysicalSize=0x80000;
    nativeModules[0].Flags=RC95LDR_MODULE_KERNEL;
    nativeModules[1].ImageBase=0xFFFF800000200000ULL;
    nativeModules[1].PhysicalBase=0x1080000;
    nativeModules[1].ImageSize=0x20000; nativeModules[1].PhysicalSize=0x20000;
    nativeModules[1].Flags=RC95LDR_MODULE_HAL;
    nativeModules[2]=nativeModules[1];
    nativeModules[2].Flags=RC95LDR_MODULE_BOOT_DRIVER; /* HALMPS dual role */
    nativeModules[3].ImageBase=0xFFFF800000300000ULL;
    nativeModules[3].PhysicalBase=0x10A0000;
    nativeModules[3].ImageSize=0x10000; nativeModules[3].PhysicalSize=0x10000;
    nativeModules[3].Flags=RC95LDR_MODULE_BOOT_DRIVER;
    nativeModules[4].ImageBase=0xFFFF800000400000ULL;
    nativeModules[4].PhysicalBase=0x10B0000;
    nativeModules[4].ImageSize=0x8000; nativeModules[4].PhysicalSize=0x10000;
    nativeModules[4].Flags=RC95LDR_MODULE_RESOURCE;
    nativeModules[4].Path="\\SystemRoot\\System32\\bootres.dll";
    /* AMD64 import-bearing kernel/HAL support libraries have role zero;
       their complete physical backing must nevertheless be reserved. */
    nativeModules[5].ImageBase=0xFFFFF800010C0000ULL;
    nativeModules[5].PhysicalBase=0x10C0000;
    nativeModules[5].ImageSize=0x3000; nativeModules[5].PhysicalSize=0x4000;
    nativeModules[5].Flags=RC95LDR_MODULE_DEPENDENCY;
    nativeModules[5].Path="kdcom.dll";
    nativeModules[6]=nativeModules[5];
    nativeModules[6].ImageBase=0xFFFFF800010D0000ULL;
    nativeModules[6].PhysicalBase=0x10D0000;
    nativeModules[6].Path="bootvid.dll";
    assert(Rc95LdrTrackNativeAllocation(&nativeAllocations,RC95LDR_ALLOC_REGISTRY,0x1100000,0x10000)==Rc95LdrSuccess);
    assert(Rc95LdrTrackNativeAllocation(&nativeAllocations,RC95LDR_ALLOC_NLS,0x1120000,0x10000)==Rc95LdrSuccess);
    assert(Rc95LdrTrackNativeAllocation(&nativeAllocations,RC95LDR_ALLOC_LOADER_HEAP,0x1140000,0x20000)==Rc95LdrSuccess);
    assert(Rc95LdrTrackNativeAllocation(&nativeAllocations,RC95LDR_ALLOC_LOADER_STACK,0x1160000,0x10000)==Rc95LdrSuccess);
    assert(Rc95LdrTrackNativeAllocation(&nativeAllocations,RC95LDR_ALLOC_PAGE_TABLES,0x1180000,0x10000)==Rc95LdrSuccess);
    assert(Rc95LdrTrackNativeAllocation(&nativeAllocations,RC95LDR_ALLOC_UEFI_MAP,0x11A0000,0x10000)==Rc95LdrSuccess);
    assert(Rc95LdrTrackNativeAllocation(&nativeAllocations,RC95LDR_ALLOC_LOADER_BLOCK,0x11C0000,0x10000)==Rc95LdrSuccess);
    assert(Rc95LdrTrackNativeAllocation(&nativeAllocations,RC95LDR_ALLOC_BIOS_FIRMWARE_STATE,0x11E0000,0x10000)==Rc95LdrSuccess);
    assert(Rc95LdrRegisterNativeAllocations(nativeModules,7,
        nativeAllocations.Entries,nativeAllocations.Count,1,
        &nativeReservations)==Rc95LdrSuccess);
    assert(nativeReservations.Count==14);
    {
        /* Hardware descriptor tables are live after loader heap reclamation. */
        RC95LDR_NATIVE_ALLOCATION_SET biosAllocations = nativeAllocations;
        RC95LDR_MEMORY_RESERVATION_SET biosReservations = {0};
        RC95LDR_FIRMWARE_MEMORY_RANGE fw = {
            0x1000000,0x300000,Rc95LdrFirmwareMemoryAvailable,0
        };
        uint64_t first = 0x1200000 >> 12, last = first + 8;
        int covered = 0;
        assert(Rc95LdrTrackNativeAllocation(&biosAllocations,
            RC95LDR_ALLOC_I386_BOOT_TABLES,0x1200000,0x8000)==Rc95LdrSuccess);
        assert(biosAllocations.Entries[biosAllocations.Count - 1].MemoryType ==
            LoaderMemoryData);
        assert(Rc95LdrTrackNativeAllocation(&biosAllocations,
            RC95LDR_ALLOC_LOADER_HEAP,0x1200000,0x8000)==Rc95LdrCorruptData);
        assert(Rc95LdrRegisterNativeAllocations(nativeModules,7,
            biosAllocations.Entries,biosAllocations.Count,0,
            &biosReservations)==Rc95LdrSuccess);
        assert(Rc95LdrBuildFinalMemoryMap(&fw,1,biosReservations.Entries,
            biosReservations.Count,&map)==Rc95LdrSuccess);
        for (i=0;i<map.RangeCount;++i)
            if (map.Ranges[i].Type==LoaderMemoryData &&
                map.Ranges[i].BasePage<=first &&
                map.Ranges[i].BasePage+map.Ranges[i].PageCount>=last)
                covered=1;
        assert(covered);
    }

    {
        RC95LDR_FIRMWARE_MEMORY_RANGE fw = {
            0x1000000,0x300000,Rc95LdrFirmwareMemoryAvailable,0
        };
        size_t moduleIndex;
        assert(Rc95LdrBuildFinalMemoryMap(&fw,1,nativeReservations.Entries,
            nativeReservations.Count,&map)==Rc95LdrSuccess);
        for (moduleIndex=5; moduleIndex<7; ++moduleIndex) {
            uint64_t first=nativeModules[moduleIndex].PhysicalBase>>12;
            uint64_t last=first+(nativeModules[moduleIndex].PhysicalSize>>12);
            int covered=0;
            for (i=0;i<map.RangeCount;++i)
                if (map.Ranges[i].Type==LoaderBootDriver &&
                    map.Ranges[i].BasePage<=first &&
                    map.Ranges[i].BasePage+map.Ranges[i].PageCount>=last)
                    covered=1;
            assert(covered);
        }
    }
    /* Allocation identity is the kind, not merely the resulting NT
       memory type. Cross-kind aliases must not satisfy independent needs. */
    {
        RC95LDR_NATIVE_ALLOCATION_SET candidate;
        RC95LDR_MEMORY_RESERVATION_SET rejected, before;
        RC95LDR_LOADED_MODULE conflicting[2];
        memset(&candidate,0,sizeof(candidate));
        assert(Rc95LdrTrackNativeAllocation(&candidate,RC95LDR_ALLOC_PAGE_TABLES,
            0x1210000,0x1000)==Rc95LdrSuccess);
        assert(Rc95LdrTrackNativeAllocation(&candidate,RC95LDR_ALLOC_PAGE_TABLES,
            0x1210000,0x1000)==Rc95LdrSuccess);
        assert(candidate.Count==1);
        assert(Rc95LdrTrackNativeAllocation(&candidate,RC95LDR_ALLOC_UEFI_MAP,
            0x1210000,0x1000)==Rc95LdrCorruptData);
        assert(candidate.Count==1);
        assert(Rc95LdrTrackNativeAllocation(&candidate,RC95LDR_ALLOC_UEFI_MAP,
            0x1211000,0x1000)==Rc95LdrSuccess);
        candidate.Entries[0].MemoryType=LoaderNlsData;
        assert(Rc95LdrTrackNativeAllocation(&candidate,RC95LDR_ALLOC_PAGE_TABLES,
            0x1212000,0x1000)==Rc95LdrCorruptData);
        assert(Rc95LdrTrackNativeAllocation(&candidate,RC95LDR_ALLOC_LOADER_BLOCK,
            0x1213001,0x1000)==Rc95LdrInvalidParameter);
        assert(Rc95LdrTrackNativeAllocation(&candidate,RC95LDR_ALLOC_LOADER_BLOCK,
            0x1214000,0x1001)==Rc95LdrInvalidParameter);

        memset(&candidate,0,sizeof(candidate));
        assert(Rc95LdrTrackNativeAllocation(&candidate,RC95LDR_ALLOC_REGISTRY,
            0x1220000,0x1000)==Rc95LdrSuccess);
        candidate.Entries[0].MemoryType=LoaderNlsData;
        memset(&rejected,0,sizeof(rejected)); before=rejected;
        assert(Rc95LdrRegisterNativeAllocations(0,0,candidate.Entries,
            candidate.Count,0,&rejected)==Rc95LdrInvalidParameter);
        assert(memcmp(&rejected,&before,sizeof(rejected))==0);

        memset(&candidate,0,sizeof(candidate));
        assert(Rc95LdrTrackNativeAllocation(&candidate,RC95LDR_ALLOC_REGISTRY,
            0x1230000,0x1000)==Rc95LdrSuccess);
        assert(Rc95LdrTrackNativeAllocation(&candidate,RC95LDR_ALLOC_NLS,
            0x1232000,0x1000)==Rc95LdrSuccess);
        assert(Rc95LdrTrackNativeAllocation(&candidate,RC95LDR_ALLOC_LOADER_HEAP,
            0x1234000,0x1000)==Rc95LdrSuccess);
        assert(Rc95LdrTrackNativeAllocation(&candidate,RC95LDR_ALLOC_LOADER_STACK,
            0x1236000,0x1000)==Rc95LdrSuccess);
        assert(Rc95LdrTrackNativeAllocation(&candidate,RC95LDR_ALLOC_PAGE_TABLES,
            0x1238000,0x1000)==Rc95LdrSuccess);
        candidate.Entries[4].PhysicalBase=0x1238001;
        memset(&rejected,0,sizeof(rejected)); before=rejected;
        assert(Rc95LdrRegisterNativeAllocations(0,0,candidate.Entries,
            candidate.Count,0,&rejected)==Rc95LdrInvalidParameter);
        assert(memcmp(&rejected,&before,sizeof(rejected))==0);

        /* A caller-built array cannot alias PAGE_TABLES as UEFI_MAP to
           forge the required UEFI map-presence bit. */
        {
            RC95LDR_NATIVE_ALLOCATION forged[6];
            const uint32_t kinds[6] = {
                RC95LDR_ALLOC_REGISTRY, RC95LDR_ALLOC_NLS,
                RC95LDR_ALLOC_LOADER_HEAP, RC95LDR_ALLOC_LOADER_STACK,
                RC95LDR_ALLOC_PAGE_TABLES, RC95LDR_ALLOC_UEFI_MAP
            };
            for (i=0;i<6;i++) {
                forged[i].Kind=kinds[i];
                forged[i].MemoryType=(i==0)?LoaderRegistryData:
                    (i==1)?LoaderNlsData:(i==2)?LoaderOsloaderHeap:
                    (i==3)?LoaderOsloaderStack:LoaderMemoryData;
                forged[i].PhysicalBase=(i==5)?0x1248000:
                    (i==4)?0x1248000:0x1240000+(uint64_t)i*0x2000;
                forged[i].Length=0x1000;
            }
            memset(&rejected,0,sizeof(rejected)); before=rejected;
            assert(Rc95LdrRegisterNativeAllocations(0,0,forged,6,1,
                &rejected)==Rc95LdrCorruptData);
            assert(memcmp(&rejected,&before,sizeof(rejected))==0);
        }

        memset(conflicting,0,sizeof(conflicting));
        conflicting[0].PhysicalBase=0x1300000;
        conflicting[0].PhysicalSize=0x2000;
        conflicting[0].ImageSize=0x1000;
        conflicting[0].Flags=RC95LDR_MODULE_KERNEL;
        conflicting[1]=conflicting[0];
        conflicting[1].Flags=RC95LDR_MODULE_HAL;
        memset(&rejected,0,sizeof(rejected)); before=rejected;
        assert(Rc95LdrRegisterNativeAllocations(conflicting,2,0,0,0,
            &rejected)==Rc95LdrCorruptData);
        assert(memcmp(&rejected,&before,sizeof(rejected))==0);

        /* Same role and physical extent are not enough to identify the
           same loaded image: a different virtual image base is corruption. */
        conflicting[1]=conflicting[0];
        conflicting[1].ImageBase=0xFFFF800000500000ULL;
        memset(&rejected,0,sizeof(rejected)); before=rejected;
        assert(Rc95LdrRegisterNativeAllocations(conflicting,2,0,0,0,
            &rejected)==Rc95LdrCorruptData);
        assert(memcmp(&rejected,&before,sizeof(rejected))==0);

        /* A dependency can neither alias an unrelated module nor omit its
           physical backing just because its ownership role is zero. */
        conflicting[0].Flags=RC95LDR_MODULE_DEPENDENCY;
        conflicting[1]=conflicting[0];
        conflicting[1].Flags=RC95LDR_MODULE_HAL;
        memset(&rejected,0,sizeof(rejected)); before=rejected;
        assert(Rc95LdrRegisterNativeAllocations(conflicting,2,0,0,0,
            &rejected)==Rc95LdrCorruptData);
        assert(memcmp(&rejected,&before,sizeof(rejected))==0);
        conflicting[0].PhysicalBase=0;
        assert(Rc95LdrRegisterNativeAllocations(conflicting,1,0,0,0,
            &rejected)==Rc95LdrInvalidParameter);
        conflicting[0].PhysicalBase=0x1300000;

        /* A single module record cannot claim multiple ownership roles. */
        conflicting[0].Flags=RC95LDR_MODULE_HAL | RC95LDR_MODULE_BOOT_DRIVER;
        memset(&rejected,0,sizeof(rejected)); before=rejected;
        assert(Rc95LdrRegisterNativeAllocations(conflicting,1,0,0,0,
            &rejected)==Rc95LdrInvalidParameter);
        assert(memcmp(&rejected,&before,sizeof(rejected))==0);
    }
    /* Generic metadata storage must not satisfy the distinct NLS-table
       allocation requirement merely because both use LoaderNlsData. */
    {
        RC95LDR_NATIVE_ALLOCATION_SET incomplete;
        RC95LDR_MEMORY_RESERVATION_SET rejected, rejectedBefore;
        memset(&incomplete,0,sizeof(incomplete));
        memset(&rejected,0,sizeof(rejected));
        rejectedBefore = rejected;
        assert(Rc95LdrTrackNativeAllocation(&incomplete,RC95LDR_ALLOC_REGISTRY,0x1200000,0x1000)==Rc95LdrSuccess);
        assert(Rc95LdrTrackNativeAllocation(&incomplete,RC95LDR_ALLOC_METADATA,0x1202000,0x1000)==Rc95LdrSuccess);
        assert(Rc95LdrTrackNativeAllocation(&incomplete,RC95LDR_ALLOC_LOADER_HEAP,0x1204000,0x1000)==Rc95LdrSuccess);
        assert(Rc95LdrTrackNativeAllocation(&incomplete,RC95LDR_ALLOC_LOADER_STACK,0x1206000,0x1000)==Rc95LdrSuccess);
        assert(Rc95LdrTrackNativeAllocation(&incomplete,RC95LDR_ALLOC_PAGE_TABLES,0x1208000,0x1000)==Rc95LdrSuccess);
        assert(Rc95LdrRegisterNativeAllocations(0,0,incomplete.Entries,
            incomplete.Count,0,&rejected)==Rc95LdrInvalidParameter);
        assert(memcmp(&rejected, &rejectedBefore, sizeof(rejected)) == 0);
    }
    /* A module without its physical allocation extent must not be accepted. */
    {
        RC95LDR_LOADED_MODULE missingExtent = nativeModules[0];
        RC95LDR_MEMORY_RESERVATION_SET rejectedReservations;
        memset(&rejectedReservations,0,sizeof(rejectedReservations));
        missingExtent.PhysicalBase=0;
        assert(Rc95LdrRegisterNativeAllocations(&missingExtent,1,0,0,0,
            &rejectedReservations)==Rc95LdrInvalidParameter);
    }
    for(nativeIndex=0;nativeIndex<nativeReservations.Count;nativeIndex++) {
        TYPE_OF_MEMORY type=nativeReservations.Entries[nativeIndex].MemoryType;
        if(type==LoaderSystemCode)sawKernel=1;
        if(type==LoaderHalCode)sawHal=1;
        if(type==LoaderBootDriver)sawDriver=1;
        if(type==LoaderRegistryData)sawRegistry=1;
        if(type==LoaderNlsData)sawNls=1;
        if(type==LoaderMemoryData &&
           nativeReservations.Entries[nativeIndex].Base==0x10B0000)
            sawBootResource=1;
        if(type==LoaderOsloaderHeap)sawHeapReservation=1;
        if(type==LoaderOsloaderStack)sawStackReservation=1;
        if(type==LoaderMemoryData) {
            if(nativeReservations.Entries[nativeIndex].Base==0x1180000)sawPageTables=1;
            if(nativeReservations.Entries[nativeIndex].Base==0x11A0000)sawUefiMap=1;
        }
    }
    assert(sawKernel && sawHal && sawDriver && sawRegistry && sawNls && sawBootResource &&
        sawHeapReservation && sawStackReservation && sawPageTables && sawUefiMap);
    assert(Rc95LdrReserveMemoryRange(&reservations,0x180000,0x2000,
        LoaderOsloaderHeap)==Rc95LdrSuccess);
    assert(Rc95LdrReserveMemoryRange(&reservations,0x300000,0x3000,
        LoaderOsloaderStack)==Rc95LdrSuccess);
    assert(Rc95LdrBuildFinalMemoryMap(raw,count,reservations.Entries,
        reservations.Count,&map)==Rc95LdrSuccess);
    for(i=0;i<map.RangeCount;i++) {
        assert(map.Ranges[i].PageCount != 0);
        if(map.Ranges[i].Type==LoaderOsloaderHeap) sawHeap=1;
        if(map.Ranges[i].Type==LoaderOsloaderStack) sawStack=1;
        if(map.Ranges[i].Type==LoaderBad) sawBad=1;
        if(map.Ranges[i].Type==LoaderFree) sawFree=1;
    }
    assert(sawHeap && sawStack && sawBad && sawFree);
    assert(Rc95LdrBuildArcMemoryDescriptorList(&map,descriptors,8,&head)==Rc95LdrSuccess);
    assert(head.Flink==&descriptors[0].ListEntry);
    assert(head.Blink==&descriptors[map.RangeCount-1].ListEntry);

    /* Corrupt each field independently, including non-dereferenceable links. */
    {
        MEMORY_ALLOCATION_DESCRIPTOR saved = descriptors[0];
        LIST_ENTRY savedHead = head;
        uintptr_t vd = 0x90000000u, vh = 0x91000000u;
        size_t k;
        assert(Rc95LdrVerifyArcMemoryDescriptorList(&map,descriptors,8,&head)==Rc95LdrSuccess);
        descriptors[0].BasePage++;
        assert(Rc95LdrVerifyArcMemoryDescriptorList(&map,descriptors,8,&head)==Rc95LdrCorruptData);
        descriptors[0]=saved;
        descriptors[0].PageCount=0;
        assert(Rc95LdrVerifyArcMemoryDescriptorList(&map,descriptors,8,&head)==Rc95LdrCorruptData);
        descriptors[0]=saved;
        descriptors[0].MemoryType=LoaderMaximum;
        assert(Rc95LdrVerifyArcMemoryDescriptorList(&map,descriptors,8,&head)==Rc95LdrCorruptData);
        descriptors[0]=saved;
        descriptors[0].ListEntry.Flink=(PLIST_ENTRY)(uintptr_t)1;
        assert(Rc95LdrVerifyArcMemoryDescriptorList(&map,descriptors,8,&head)==Rc95LdrCorruptData);
        descriptors[0]=saved;
        head.Blink=0;
        assert(Rc95LdrVerifyArcMemoryDescriptorList(&map,descriptors,8,&head)==Rc95LdrCorruptData);
        head=savedHead;
        assert(Rc95LdrVerifyArcMemoryDescriptorList(&map,descriptors,0,&head)==Rc95LdrInvalidParameter);
        /* Simulate relocation without mapping the kernel virtual addresses. */
        for(k=0;k<map.RangeCount;k++) {
            descriptors[k].ListEntry.Blink=(PLIST_ENTRY)(k ? vd+(k-1)*sizeof(saved)+offsetof(MEMORY_ALLOCATION_DESCRIPTOR,ListEntry) : vh);
            descriptors[k].ListEntry.Flink=(PLIST_ENTRY)(k+1<map.RangeCount ? vd+(k+1)*sizeof(saved)+offsetof(MEMORY_ALLOCATION_DESCRIPTOR,ListEntry) : vh);
        }
        head.Flink=(PLIST_ENTRY)(vd+offsetof(MEMORY_ALLOCATION_DESCRIPTOR,ListEntry));
        head.Blink=(PLIST_ENTRY)(vd+(map.RangeCount-1)*sizeof(saved)+offsetof(MEMORY_ALLOCATION_DESCRIPTOR,ListEntry));
        assert(Rc95LdrVerifyRelocatedArcMemoryDescriptorList(&map,descriptors,8,&head,vd,vh)==Rc95LdrSuccess);
        descriptors[0].ListEntry.Blink=&head;
        assert(Rc95LdrVerifyRelocatedArcMemoryDescriptorList(&map,descriptors,8,&head,vd,vh)==Rc95LdrCorruptData);
        assert(Rc95LdrBuildArcMemoryDescriptorList(&map,descriptors,8,&head)==Rc95LdrSuccess);
    }

    /* Exercise the production relocation API, including failure atomicity. */
    {
        MEMORY_ALLOCATION_DESCRIPTOR before[8];
        LIST_ENTRY beforeHead=head;
        uintptr_t vd=0x90000000u, vh=0x91000000u;
        memcpy(before,descriptors,sizeof(before));
        assert(Rc95LdrRelocateArcMemoryDescriptorList(&map,descriptors,8,&head,0,vh)==Rc95LdrInvalidParameter);
        assert(Rc95LdrRelocateArcMemoryDescriptorList(&map,descriptors,8,&head,vd+1,vh)==Rc95LdrInvalidParameter);
        assert(Rc95LdrRelocateArcMemoryDescriptorList(&map,descriptors,8,&head,vd,vd)==Rc95LdrInvalidParameter);
        assert(Rc95LdrRelocateArcMemoryDescriptorList(&map,descriptors,8,&head,UINTPTR_MAX & ~(uintptr_t)(sizeof(uintptr_t)-1),vh)==Rc95LdrInvalidParameter);
        assert(memcmp(before,descriptors,sizeof(before))==0);
        assert(memcmp(&beforeHead,&head,sizeof(head))==0);
        assert(Rc95LdrRelocateArcMemoryDescriptorList(&map,descriptors,8,&head,vd,vh)==Rc95LdrSuccess);
        assert(Rc95LdrVerifyRelocatedArcMemoryDescriptorList(&map,descriptors,8,&head,vd,vh)==Rc95LdrSuccess);
        for(i=0;i<map.RangeCount;i++){
            assert(descriptors[i].BasePage==before[i].BasePage);
            assert(descriptors[i].PageCount==before[i].PageCount);
            assert(descriptors[i].MemoryType==before[i].MemoryType);
        }
        assert(Rc95LdrRelocateArcMemoryDescriptorList(&map,descriptors,8,&head,vd,vh)==Rc95LdrCorruptData);
        assert(Rc95LdrBuildArcMemoryDescriptorList(&map,descriptors,8,&head)==Rc95LdrSuccess);
    }

    memset(&mock,0,sizeof(mock));
    mock.Descriptors[0].Type=7; /* EfiConventionalMemory */
    mock.Descriptors[0].PhysicalStart=0x100000;
    mock.Descriptors[0].NumberOfPages=0x100;
    mock.Descriptors[1].Type=8; /* EfiUnusableMemory */
    mock.Descriptors[1].PhysicalStart=0x200000;
    mock.Descriptors[1].NumberOfPages=0x10;
    mock.Descriptors[2].Type=4; /* EfiBootServicesData */
    mock.Descriptors[2].PhysicalStart=0x300000;
    mock.Descriptors[2].NumberOfPages=0x20;
    uefi.Context=&mock; uefi.ImageHandle=1;
    uefi.GetMemoryMap=GetMap; uefi.ExitBootServices=ExitBoot;
    assert(Rc95LdrUefiFinalizeMemoryMap(&uefi,efiBuffer,sizeof(efiBuffer),
        raw,8,&count,&rawBytes,&stride,&version)==Rc95LdrSuccess);
    assert(mock.GetCalls==1 && mock.ExitCalls==1);
    assert(count==3 && rawBytes==sizeof(mock.Descriptors));
    assert(raw[0].Kind==Rc95LdrFirmwareMemoryAvailable);
    assert(raw[1].Kind==Rc95LdrFirmwareMemoryUnusable);
    assert(raw[2].Kind==Rc95LdrFirmwareMemoryLoaderTemporary);

    /* The handoff variant builds NT descriptors from the final map before
       the successful ExitBootServices call, using only preallocated buffers. */
    mock.GetCalls=0; mock.ExitCalls=0;
    assert(Rc95LdrUefiFinalizeNtMemoryMap(&uefi,efiBuffer,sizeof(efiBuffer),
        raw,8,reservations.Entries,reservations.Count,&map,descriptors,8,
        &head,&rawBytes,&stride,&version)==Rc95LdrSuccess);
    assert(mock.GetCalls==1 && mock.ExitCalls==1);
    assert(map.RangeCount==6);
    assert(descriptors[0].MemoryType==LoaderFree);
    assert(descriptors[1].MemoryType==LoaderOsloaderHeap);
    assert(descriptors[2].MemoryType==LoaderFree);
    assert(descriptors[3].MemoryType==LoaderBad);
    TestLiveBootOwnership();
    return 0;
}


