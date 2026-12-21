/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    BIOS EDD recovery and optical ARC inventory regression
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "rc95ldrbiosplatformprovider.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <string.h>
#include <stdio.h>

static unsigned char Low[0x100000];
static unsigned ReadCalls, ResetCalls, ProbeCalls, CdCalls;
static unsigned FailReads, FailProbes, ShortReads, TransportFailures;
static int Inventory;
static RC95LDR_STATUS Map(void *Context, uint32_t Physical, size_t Length, void **Mapping)
{
    (void)Context;
    if (Physical >= sizeof(Low) || Length > sizeof(Low) - Physical)
        return Rc95LdrOutOfBounds;
    *Mapping = Low + Physical;
    return Rc95LdrSuccess;
}
static void Unmap(void *Context, void *Mapping, size_t Length)
{ (void)Context; (void)Mapping; (void)Length; }
static void Put16(void *p, uint16_t v) { memcpy(p, &v, 2); }
static void Put64(void *p, uint64_t v) { memcpy(p, &v, 8); }
static RC95LDR_STATUS Invoke(void *Context, uint8_t Interrupt, RC95LDR_BIOS_REGISTERS *R)
{
    unsigned Drive = R->Edx & 255u, Ah = (R->Eax >> 8) & 255u;
    unsigned char *p = Low + ((uint32_t)R->Ds << 4) + (R->Esi & 65535u);
    (void)Context;
    assert(Interrupt == 0x13);
    R->Eflags = 0;
    if (Drive == 0xe0) ++CdCalls;
    if (Ah == 0) { ++ResetCalls; return Rc95LdrSuccess; }
    if (Ah == 0x41) {
        if (Inventory && Drive != 0x80 && Drive != 0x81 && Drive != 0xe0) {
            R->Eflags = 1; return Rc95LdrSuccess;
        }
        R->Ebx = 0xaa55; R->Ecx = 1; return Rc95LdrSuccess;
    }
    if (Ah == 0x48) {
        ++ProbeCalls;
        if (FailProbes) { --FailProbes; R->Eflags = 1; Put16(p, 0); return Rc95LdrSuccess; }
        assert(Rc95LdrReadU16(p) == 30);
        Put16(p, 30); Put64(p + 16, 64); Put16(p + 24, Drive == 0xe0 ? 2048 : 512);
        return Rc95LdrSuccess;
    }
    assert(Ah == 0x42);
    ++ReadCalls;
    if (TransportFailures) { --TransportFailures; return Rc95LdrCorruptData; }
    assert(Rc95LdrReadU16(p + 2) == 1);
    if (FailReads || (Inventory && (Drive == 0x80 || Drive == 0xe0))) {
        if (FailReads) --FailReads;
        Put16(p + 2, 0); R->Eflags = 1; return Rc95LdrSuccess;
    }
    if (ShortReads) { --ShortReads; Put16(p + 2, 0); return Rc95LdrSuccess; }
    {
        unsigned char *Target = Low + ((uint32_t)Rc95LdrReadU16(p+6) << 4) +
                                Rc95LdrReadU16(p+4);
        memset(Target, 0, 512);
        Target[440] = 0x81; Target[510] = 0x55; Target[511] = 0xaa;
    }
    return Rc95LdrSuccess;
}

int main(void)
{
    RC95LDR_BIOS_SERVICES S;
    RC95LDR_BIOS_DISK D;
    RC95LDR_ARC_DISK_INPUT Disks[4];
    char Names[4][48];
    uint8_t Buf[4096];
    uint32_t Count;
    memset(&S, 0, sizeof(S));
    S.StructureSize = sizeof(S); S.Version = RC95LDR_BIOS_ABI_VERSION;
    S.ScratchPhysical = 0x10000; S.ScratchLength = sizeof(Buf);
    S.MapLowMemory = Map; S.UnmapLowMemory = Unmap; S.InvokeInterrupt = Invoke;
    S.BootDrive = 0x80;
    FailProbes = 1;
    assert(Rc95LdrBiosProbeDisk(&S, 0x80, &D) == Rc95LdrSuccess);
    assert(ProbeCalls == 2 && ResetCalls == 1);
    FailReads = 1; ShortReads = 1;
    assert(Rc95LdrBiosReadDisk(&S, &D, 0, 1, Buf, 512) == Rc95LdrSuccess);
    assert(ReadCalls == 3 && ResetCalls == 3 && Buf[510] == 0x55);
    FailReads = 3;
    memset(Buf, 0xa5, 512);
    assert(Rc95LdrBiosReadDisk(&S, &D, 0, 1, Buf, 512) == Rc95LdrIoError);
    assert(ReadCalls == 6 && ResetCalls == 5 && Buf[0] == 0xa5);
    TransportFailures = 1;
    assert(Rc95LdrBiosReadDisk(&S, &D, 0, 1, Buf, 512) == Rc95LdrCorruptData);
    assert(ReadCalls == 7 && ResetCalls == 5);
    Inventory = 1; S.BootDrive = 0xe0;
    assert(Rc95LdrBiosEnumerateArcDisksForBoot(&S, 1, Disks, Names, 4,
        Buf, sizeof(Buf), &Count) == Rc95LdrSuccess);
    assert(Count == 1 && !CdCalls && Disks[0].Signature == 0x81);
    assert(strcmp(Disks[0].ArcName, "multi(0)disk(0)rdisk(1)") == 0);
    S.BootDrive = 0x80;
    assert(Rc95LdrBiosEnumerateArcDisks(&S, Disks, Names, 4, Buf,
        sizeof(Buf), &Count) == Rc95LdrIoError);
    assert(Count == 0);
    FailProbes = 3;
    assert(Rc95LdrBiosProbeDisk(&S, 0x80, &D) == Rc95LdrIoError);
    assert(!D.BlockCount);
    puts("BIOS disk recovery tests passed");
    return 0;
}
