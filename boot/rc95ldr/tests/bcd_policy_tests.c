/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    BCD boot policy regression tests
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "rc95ldrpolicy.h"
#include "rc95ldrwinload.h"
#include "rc95bcdwalk.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>

static void put32(uint8_t *p, uint32_t v)
{ p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); p[2]=(uint8_t)(v>>16); p[3]=(uint8_t)(v>>24); }
static void put64(uint8_t *p, uint64_t v)
{ put32(p,(uint32_t)v); put32(p+4,(uint32_t)(v>>32)); }

static int InitRamdiskCandidate(RC95LDR_BCD_BOOT_CANDIDATE *Candidate)
{
    static const char Path[] = "\\sources\\boot.wim";
    static const uint16_t Root[] = {'\\','W','i','n','d','o','w','s',0};
    static const uint16_t Loader[] = {'\\','w','i','n','l','o','a','d','.','e','f','i',0};
    uint8_t Payload[52u + sizeof(Path) * 2u] = {0};
    RC95BCD_VALUE Value;
    uint32_t Index;

    memset(Candidate, 0, sizeof(*Candidate));
    Candidate->IsEnabled = Candidate->IsWindowsLoader = 1;
    Candidate->IsDefault = 1;
    Candidate->DisplayOrder = 1u;
    put32(Payload, 4u);
    put32(Payload + 8u, 0x31444d52u);
    put32(Payload + 12u, 1u);
    put32(Payload + 28u, 20u);
    put32(Payload + 32u, 2u);
    put32(Payload + 40u, 0x12345678u);
    put64(Payload + 44u, 1048576u);
    for (Index = 0; Index < sizeof(Path); ++Index)
        Payload[52u + Index * 2u] = (uint8_t)Path[Index];

    memset(&Value, 0, sizeof(Value));
    Value.Length = sizeof(Payload);
    Value.Type = 3u;
    for (Index = 0; Index < 2u; ++Index)
    {
        RC95LDR_BCD_CANDIDATE_ELEMENT *Element = &Candidate->Elements[Index];
        RC95BCD_ELEMENT_VIEW *View = Index ? &Candidate->OsDeviceElementStorage :
                                            &Candidate->DeviceElementStorage;
        Element->ElementId = Index ? RC95BCD_OSLOADER_OS_DEVICE :
                                     RC95BCD_LIBRARY_APPLICATION_DEVICE;
        Element->Kind = Rc95BcdElementDevice;
        Element->PayloadOffset = Index * sizeof(Payload);
        Element->PayloadLength = sizeof(Payload);
        memcpy(Candidate->ElementPayloadStorage + Element->PayloadOffset,
               Payload, sizeof(Payload));
        Value.Data = Candidate->ElementPayloadStorage + Element->PayloadOffset;
        if (Rc95BcdDecodeElement(Element->ElementId, &Value, View) != Rc95LdrSuccess)
            return 0;
    }
    Candidate->ElementCount = 2u;
    Candidate->ElementPayloadBytes = 2u * sizeof(Payload);
    Candidate->DeviceElement = &Candidate->DeviceElementStorage;
    Candidate->OsDeviceElement = &Candidate->OsDeviceElementStorage;
    memcpy(Candidate->SystemRootStorage, Root, sizeof(Root));
    Candidate->SystemRootUtf16 = Candidate->SystemRootStorage;
    Candidate->SystemRootCharacters = sizeof(Root)/sizeof(Root[0])-1u;
    memcpy(Candidate->LoaderPathStorage, Loader, sizeof(Loader));
    Candidate->LoaderPathUtf16 = Candidate->LoaderPathStorage;
    Candidate->LoaderPathCharacters = sizeof(Loader)/sizeof(Loader[0])-1u;
    return 1;
}

static int TestRamdiskCandidateRetention(void)
{
    RC95LDR_PARTITION_INFO Parts[2];
    RC95LDR_BCD_BOOT_CANDIDATE Entries[2];
    RC95LDR_WINDOWS_INSTALLATION Install;
    RC95BCD_RAMDISK_DEVICE Decoded;
    size_t Count;

    memset(Parts, 0, sizeof(Parts));
    Parts[0].Style = Rc95LdrPartitionMbr;
    Parts[0].MbrDiskSignature = 0x12345678u;
    Parts[0].StartLba = 256u;
    Parts[0].BlockSize = 4096u; /* physical byte offset, not sector count */
    Parts[0].BlockCount = 65536u;
    Parts[0].FileSystem = Rc95LdrFsFat32;

    memset(&Entries[0], 0, sizeof(Entries[0]));
    if (!InitRamdiskCandidate(&Entries[1]))
        return 0;
    Count = 2u;
    if (Rc95LdrFilterWindowsBootCandidates(Parts, 1u, Entries, &Count) != Rc95LdrSuccess ||
        Count != 1u || !Entries[0].HasRamdiskDevice || !Entries[0].HasRamdiskOsDevice ||
        !Entries[0].IsDefault || Entries[0].DisplayOrder != 1u)
        return 0;
    memset(&Entries[1], 0, sizeof(Entries[1])); /* old slot may be reused */
    if (Entries[0].DeviceElement != &Entries[0].DeviceElementStorage ||
        Entries[0].OsDeviceElement != &Entries[0].OsDeviceElementStorage ||
        Entries[0].LoaderPathUtf16 != Entries[0].LoaderPathStorage ||
        Entries[0].SystemRootUtf16 != Entries[0].SystemRootStorage ||
        Rc95BcdDecodeRamdiskDevice(Entries[0].OsDeviceElement, &Decoded) != Rc95LdrSuccess ||
        Decoded.BackingPartition.Identity.MbrPartitionOffsetBytes != 1048576u ||
        Entries[0].RamdiskOsDevice.WimPathCharacters != 17u ||
        Rc95LdrResolveWindowsBootCandidate(Parts, 1u, &Entries[0], &Install) != Rc95LdrUnsupported ||
        Rc95LdrSelectWindowsInstallation(Parts, 1u, Entries, Count, &Install) != Rc95LdrNotFound)
        return 0;

    /* Duplicate physical identity is never resolved by enumeration order. */
    Parts[1] = Parts[0];
    Count = 1u;
    if (Rc95LdrFilterWindowsBootCandidates(Parts, 2u, Entries, &Count) != Rc95LdrNotFound ||
        Count != 0u)
        return 0;
    if (!InitRamdiskCandidate(&Entries[0]))
        return 0;

    /* Incompatible options object references cannot name one WIM target. */
    Entries[0].ElementPayloadStorage[12u] ^= 3u;
    Count = 1u;
    if (Rc95LdrFilterWindowsBootCandidates(Parts, 1u, Entries, &Count) != Rc95LdrNotFound ||
        Count != 0u)
        return 0;
    if (!InitRamdiskCandidate(&Entries[0]))
        return 0;
    Parts[0].FileSystem = Rc95LdrFsNtfs;
    Count = 1u;
    return Rc95LdrFilterWindowsBootCandidates(Parts, 1u, Entries, &Count) == Rc95LdrSuccess &&
           Count == 1u;
}

int main(void)
{
    if (!TestRamdiskCandidateRetention())
    {
        fprintf(stderr, "BCD RAMDISK candidate retention failed\n");
        return 1;
    }

    uint8_t mbrBoot[12]={0}, mbrOs[12]={0}, mbrOs2[12]={0};
    RC95BCD_ELEMENT_VIEW bootView, osView, osView2;
    RC95LDR_BCD_BOOT_CANDIDATE entries[2];
    RC95LDR_PARTITION_INFO parts[3];
    RC95LDR_WINDOWS_INSTALLATION install;
    uint16_t root[]={'\\','W','i','n','d','o','w','s',0};
    uint16_t loader[]={'\\','W','i','n','d','o','w','s','\\','S','y','s','t','e','m','3','2','\\','w','i','n','l','o','a','d','.','e','f','i',0};

    put32(mbrBoot,0x12345678); put64(mbrBoot+4,1048576);
    put32(mbrOs,0x12345678); put64(mbrOs+4,2097152);
    put32(mbrOs2,0x12345678); put64(mbrOs2+4,3145728);
    memset(&bootView,0,sizeof(bootView)); bootView.Kind=Rc95BcdElementDevice;
    bootView.DeviceType=RC95BCD_DEVICE_TYPE_PARTITION;
    bootView.DeviceData=mbrBoot; bootView.DeviceDataLength=sizeof(mbrBoot);
    memset(&osView,0,sizeof(osView)); osView.Kind=Rc95BcdElementDevice;
    osView.DeviceType=RC95BCD_DEVICE_TYPE_PARTITION;
    osView.DeviceData=mbrOs; osView.DeviceDataLength=sizeof(mbrOs);
    memset(&osView2,0,sizeof(osView2)); osView2.Kind=Rc95BcdElementDevice;
    osView2.DeviceType=RC95BCD_DEVICE_TYPE_PARTITION;
    osView2.DeviceData=mbrOs2; osView2.DeviceDataLength=sizeof(mbrOs2);

    memset(parts,0,sizeof(parts));
    parts[0].Style=Rc95LdrPartitionMbr; parts[0].FileSystem=Rc95LdrFsNtfs;
    parts[0].MbrDiskSignature=0x12345678; parts[0].StartLba=2048;
    parts[0].BlockSize=512; parts[0].BlockCount=100000;
    parts[1]=parts[0]; parts[1].StartLba=4096;
    parts[2]=parts[1]; parts[2].StartLba=6144;
    parts[0].FileSystem=Rc95LdrFsFat32; /* ESP/boot files may be FAT32. */

    memset(entries,0,sizeof(entries));
    entries[0].IsWindowsLoader=1; entries[0].IsEnabled=1;
    entries[0].DisplayOrder=0; entries[0].IsDefault=1;
    entries[0].DeviceElement=&bootView; entries[0].OsDeviceElement=&osView;
    entries[0].SystemRootUtf16=root; entries[0].SystemRootCharacters=8;
    entries[0].LoaderPathUtf16=loader; entries[0].LoaderPathCharacters=29;
    entries[0].BootOptionsStorage[0]='-';
    entries[0].BootOptionsStorage[1]='n';
    entries[0].BootOptionsStorage[2]='o';
    entries[0].BootOptionsCharacters=3;
    if (Rc95LdrSelectWindowsInstallation(parts,2,entries,1,&install)!=Rc95LdrSuccess)
        return 1;
    if (install.PartitionIndex!=0 || install.OsPartitionIndex!=1 ||
        install.SystemRootCharacters!=8 || install.SystemRootUtf16[8]!=0 ||
        install.LoaderPathCharacters!=29 || install.LoaderPathUtf16[29]!=0 ||
        install.BootOptionsCharacters!=3 ||
        install.BootOptionsUtf16[0]!='-' ||
        install.BootOptionsUtf16[1]!='n' ||
        install.BootOptionsUtf16[2]!='o' ||
        install.BootOptionsUtf16[3]!=0)
        return 1;

    /* A user-selected non-default BCD object must resolve its own osdevice,
       rather than inheriting the default candidate's NTFS partition. */
    entries[1]=entries[0];
    entries[1].IsDefault=0; entries[1].DisplayOrder=1;
    entries[1].OsDeviceElement=&osView2;
    entries[1].BootOptionsStorage[0]='-';
    entries[1].BootOptionsStorage[1]='s';
    entries[1].BootOptionsStorage[2]='a';
    entries[1].BootOptionsStorage[3]='f';
    entries[1].BootOptionsStorage[4]='e';
    entries[1].BootOptionsCharacters=5;
    if (Rc95LdrResolveWindowsBootCandidate(parts,3,&entries[1],&install)!=Rc95LdrSuccess ||
        install.PartitionIndex!=0 || install.OsPartitionIndex!=2 ||
        install.OsPartition.StartLba!=6144 ||
        install.BootOptionsCharacters!=5 ||
        install.BootOptionsUtf16[4]!='e' ||
        install.BootOptionsUtf16[5]!=0)
        return 1;

    /* The per-object "sos" Boolean follows the selected candidate and a
       non-Boolean value (>1) is rejected rather than coerced. */
    if (install.SosBoot!=0) return 1;
    entries[1].SosBoot=1;
    if (Rc95LdrResolveWindowsBootCandidate(parts,3,&entries[1],&install)!=Rc95LdrSuccess ||
        install.SosBoot!=1)
        return 1;
    entries[1].SosBoot=2;
    if (Rc95LdrResolveWindowsBootCandidate(parts,3,&entries[1],&install)==Rc95LdrSuccess)
        return 1;
    entries[1].SosBoot=0;

    /* A Btrfs osdevice is retained as the exact BCD-selected candidate.
       Filtering must not discard it or substitute another partition; UEFI
       mounts and validates the native read-only provider after selection. */
    parts[2].FileSystem=Rc95LdrFsBtrfs;
    if (Rc95LdrResolveWindowsBootCandidate(parts,3,&entries[1],&install)!=Rc95LdrSuccess ||
        install.OsPartition.FileSystem!=Rc95LdrFsBtrfs ||
        install.OsPartition.StartLba!=6144)
        return 1;
    {
        size_t BtrfsCandidateCount=1;
        RC95LDR_BCD_BOOT_CANDIDATE BtrfsCandidate=entries[1];
        if (Rc95LdrFilterWindowsBootCandidates(parts,3,&BtrfsCandidate,
                &BtrfsCandidateCount)!=Rc95LdrSuccess||
            BtrfsCandidateCount!=1)
            return 1;
    }

    parts[2].FileSystem=Rc95LdrFsUnknown;
    if (Rc95LdrResolveWindowsBootCandidate(parts,3,&entries[1],&install)==Rc95LdrSuccess)
        return 1;
    parts[2].FileSystem=Rc95LdrFsNtfs;

    /* An unterminated or over-capacity BCD option payload is never copied. */
    entries[1].BootOptionsCharacters=RC95LDR_MAX_BCD_STRING_CHARS;
    if (Rc95LdrResolveWindowsBootCandidate(parts,3,&entries[1],&install)==Rc95LdrSuccess)
        return 1;
    entries[1].BootOptionsCharacters=5;

    /* A loader path and SystemRoot must both be absolute volume-relative
       paths. The policy resolver must not silently normalize either one. */
    entries[1].LoaderPathUtf16=loader+1;
    if (Rc95LdrResolveWindowsBootCandidate(parts,3,&entries[1],&install)==Rc95LdrSuccess)
        return 1;
    entries[1].LoaderPathUtf16=loader;
    entries[1].SystemRootUtf16=root+1;
    if (Rc95LdrResolveWindowsBootCandidate(parts,3,&entries[1],&install)==Rc95LdrSuccess)
        return 1;
    entries[1].SystemRootUtf16=root;

    /* Embedded NULs are not a valid BCD options payload. */
    entries[1].BootOptionsStorage[2]=0;
    if (Rc95LdrResolveWindowsBootCandidate(parts,3,&entries[1],&install)==Rc95LdrSuccess)
        return 1;
    entries[1].BootOptionsStorage[2]='a';

    /* GPT ApplicationDevice and OsDevice are independent identities:
       the loader lives on a FAT32 ESP while Windows lives on another GPT
       partition on the same disk. */
    {
        uint8_t gptBoot[32], gptOs[32];
        RC95BCD_ELEMENT_VIEW gptBootView, gptOsView;
        RC95LDR_BCD_BOOT_CANDIDATE gptCandidate;
        RC95LDR_PARTITION_INFO gptParts[2];
        RC95LDR_WINDOWS_INSTALLATION gptInstall;
        size_t i;

        for (i = 0; i < 16; ++i)
        {
            gptBoot[i] = (uint8_t)(0x10u + i);
            gptOs[i] = gptBoot[i];
            gptBoot[16 + i] = (uint8_t)(0x30u + i);
            gptOs[16 + i] = (uint8_t)(0x50u + i);
        }

        memset(gptParts, 0, sizeof(gptParts));
        gptParts[0].Style = Rc95LdrPartitionGpt;
        gptParts[0].FileSystem = Rc95LdrFsFat32;
        gptParts[0].StartLba = 2048;
        gptParts[0].BlockSize = 512;
        gptParts[0].BlockCount = 65536;
        memcpy(gptParts[0].DiskGuid, gptBoot, 16);
        memcpy(gptParts[0].UniqueGuid, gptBoot + 16, 16);

        gptParts[1] = gptParts[0];
        gptParts[1].FileSystem = Rc95LdrFsNtfs;
        gptParts[1].StartLba = 131072;
        memcpy(gptParts[1].UniqueGuid, gptOs + 16, 16);

        memset(&gptBootView, 0, sizeof(gptBootView));
        gptBootView.Kind = Rc95BcdElementDevice;
        gptBootView.DeviceType = RC95BCD_DEVICE_TYPE_PARTITION;
        gptBootView.DeviceData = gptBoot;
        gptBootView.DeviceDataLength = sizeof(gptBoot);
        memset(&gptOsView, 0, sizeof(gptOsView));
        gptOsView.Kind = Rc95BcdElementDevice;
        gptOsView.DeviceType = RC95BCD_DEVICE_TYPE_PARTITION;
        gptOsView.DeviceData = gptOs;
        gptOsView.DeviceDataLength = sizeof(gptOs);

        memset(&gptCandidate, 0, sizeof(gptCandidate));
        gptCandidate.IsWindowsLoader = 1;
        gptCandidate.IsEnabled = 1;
        gptCandidate.DeviceElement = &gptBootView;
        gptCandidate.OsDeviceElement = &gptOsView;
        gptCandidate.SystemRootUtf16 = root;
        gptCandidate.SystemRootCharacters = 8;
        gptCandidate.LoaderPathUtf16 = loader;
        gptCandidate.LoaderPathCharacters = 29;

        assert(Rc95LdrResolveWindowsBootCandidate(gptParts, 2,
            &gptCandidate, &gptInstall) == Rc95LdrSuccess);
        assert(gptInstall.PartitionIndex == 0);
        assert(gptInstall.OsPartitionIndex == 1);
        assert(gptInstall.BootPartition.FileSystem == Rc95LdrFsFat32);
        assert(gptInstall.OsPartition.FileSystem == Rc95LdrFsNtfs);

        /* Reversing the two identities would make the ESP the OS device;
           reject it instead of silently substituting the application device. */
        gptCandidate.OsDeviceElement = &gptBootView;
        assert(Rc95LdrResolveWindowsBootCandidate(gptParts, 2,
            &gptCandidate, &gptInstall) == Rc95LdrUnsupported);

        /* A stale/mismatched application-device GUID must not be repaired
           from a valid osdevice match. */
        gptBoot[16] ^= 0x7fu;
        gptCandidate.OsDeviceElement = &gptOsView;
        assert(Rc95LdrResolveWindowsBootCandidate(gptParts, 2,
            &gptCandidate, &gptInstall) != Rc95LdrSuccess);
    }

    /* GPT payload is disk GUID followed by the unique partition GUID. */
    {
        uint8_t gpt[32];
        RC95BCD_PARTITION_DEVICE decoded;
        size_t i;
        for (i=0;i<sizeof(gpt);++i) gpt[i]=(uint8_t)(i+1);
        bootView.DeviceData=gpt; bootView.DeviceDataLength=sizeof(gpt);
        if (Rc95BcdDecodePartitionDevice(&bootView,&decoded)!=Rc95LdrSuccess ||
            decoded.Encoding!=Rc95BcdPartitionGpt ||
            decoded.Identity.Kind!=Rc95LdrPartitionIdGpt ||
            decoded.Identity.GptDiskGuid[0]!=1 ||
            decoded.Identity.GptUniqueGuid[0]!=17)
            return 1;
        bootView.DeviceType=3; /* BCD file-device payload is not a partition. */
        if (Rc95BcdDecodePartitionDevice(&bootView,&decoded)!=Rc95LdrUnsupported)
            return 1;
        bootView.DeviceType=RC95BCD_DEVICE_TYPE_PARTITION;
        bootView.DeviceData=mbrBoot;
    }

    /* Truncated/unknown device tails must never be treated as a partition. */
    bootView.DeviceDataLength=11;
    if (Rc95LdrSelectWindowsInstallation(parts,2,entries,1,&install)==Rc95LdrSuccess)
        return 1;
    /* The selected candidate's graphics option is copied into the
       WINLOAD request; absent BCD element defaults to graphics enabled. */
    {
        RC95LDR_WINDOWS_INSTALLATION selected;
        RC95LDR_WINLOAD_REQUEST request;
        memset(&selected,0,sizeof(selected));
        memset(&request,0,sizeof(request));
        request.StructureSize=sizeof(request);
        selected.GraphicsModeDisabled=1;
        assert(Rc95LdrApplyInstallationGraphicsPolicy(&selected,&request)==Rc95LdrSuccess);
        assert(request.GraphicsModeDisabled==1);
        assert(request.GraphicsModePolicyValid==1);
        selected.GraphicsModeDisabled=0;
        assert(Rc95LdrApplyInstallationGraphicsPolicy(&selected,&request)==Rc95LdrSuccess);
        assert(request.GraphicsModeDisabled==0);
        selected.GraphicsModeDisabled=2;
        assert(Rc95LdrApplyInstallationGraphicsPolicy(&selected,&request)==Rc95LdrInvalidParameter);
        selected.GraphicsModeDisabled=1;
        request.StructureSize=(uint32_t)offsetof(RC95LDR_WINLOAD_REQUEST,GraphicsModeDisabled);
        assert(Rc95LdrApplyInstallationGraphicsPolicy(&selected,&request)==Rc95LdrBufferTooSmall);
    }
    /* Restore the valid MBR device payload after the truncated-payload test. */
    bootView.DeviceDataLength=sizeof(mbrBoot);
    /* The graphics policy belongs to the exact selected BCD object. Verify
       that text-only selection survives candidate resolution and reaches the
       WINLOAD request, while an absent/zero option keeps graphics enabled. */
    {
        RC95LDR_WINDOWS_INSTALLATION selected;
        RC95LDR_WINLOAD_REQUEST request;
        memset(&request,0,sizeof(request));
        request.StructureSize=sizeof(request);
        entries[1].GraphicsModeDisabled=1;
        assert(Rc95LdrResolveWindowsBootCandidate(parts,3,&entries[1],&selected)==
               Rc95LdrSuccess);
        assert(selected.GraphicsModeDisabled==1);
        assert(Rc95LdrApplyInstallationGraphicsPolicy(&selected,&request)==
               Rc95LdrSuccess);
        assert(request.GraphicsModePolicyValid==1);
        assert(request.GraphicsModeDisabled==1);

        entries[1].GraphicsModeDisabled=0;
        assert(Rc95LdrResolveWindowsBootCandidate(parts,3,&entries[1],&selected)==
               Rc95LdrSuccess);
        assert(selected.GraphicsModeDisabled==0);
        assert(Rc95LdrApplyInstallationGraphicsPolicy(&selected,&request)==
               Rc95LdrSuccess);
        assert(request.GraphicsModePolicyValid==1);
        assert(request.GraphicsModeDisabled==0);

        /* bootres admission is an explicit RC95-only policy decision.
           graphicsmodedisabled=1 must never load/map the optional DLL. */
        assert(Rc95LdrShouldLoadBootResource(Rc95LdrOsRc95,1,0));
        assert(!Rc95LdrShouldLoadBootResource(Rc95LdrOsRc95,1,1));
        assert(!Rc95LdrShouldLoadBootResource(Rc95LdrOsRc95,0,0));
        assert(!Rc95LdrShouldLoadBootResource(Rc95LdrOsWindowsModern,1,0));
        assert(!Rc95LdrShouldLoadBootResource(Rc95LdrOsRc95,2,0));
    }
    puts("RC95LDR BCD policy tests passed");
    return 0;
}
