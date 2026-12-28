/*
 * PROJECT:     CATV 95 Setup
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     Common automatic GPT installation geometry policy
 * COPYRIGHT:   Copyright 2026 Republic of CATV 95
 */
#pragma once
#include <stdint.h>

#define RC95_GPT_MIB (1024ULL * 1024)
#define RC95_GPT_MSR_BYTES (16 * RC95_GPT_MIB)

static inline uint64_t
Rc95GptEspBytes(uint32_t SectorSize)
{
    /* FAT32 needs at least 65525 data clusters; use single-sector clusters. */
    return SectorSize == 512 ? 100 * RC95_GPT_MIB :
           SectorSize == 4096 ? 512 * RC95_GPT_MIB : 0;
}

static inline int
Rc95GptInstallFits(uint32_t SectorSize, uint64_t SectorCount, uint32_t RequiredMiB)
{
    uint64_t Esp = Rc95GptEspBytes(SectorSize);
    uint64_t Required = (uint64_t)RequiredMiB * RC95_GPT_MIB;
    /* Reserve GPT metadata and round both usable boundaries to 1 MiB. */
    return Esp && SectorCount >=
        (Required + Esp + RC95_GPT_MSR_BYTES + 4 * RC95_GPT_MIB) / SectorSize;
}
