/*
 * PROJECT:     RC95-OS API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Register SetupAPI regression tests
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#define STANDALONE
#include <apitest.h>

extern void func_devclass(void);
extern void func_SetupDiGetActualModelsSection(void);
extern void func_SetupDiInstallClassExA(void);
extern void func_SetupInstallServicesFromInfSectionEx(void);

extern void func_SetupQueueCopyNodecomp(void);

const struct test winetest_testlist[] =
{
    { "devclass", func_devclass },
    { "SetupDiGetActualModelsSection", func_SetupDiGetActualModelsSection },
    { "SetupDiInstallClassExA", func_SetupDiInstallClassExA },
    { "SetupInstallServicesFromInfSectionEx", func_SetupInstallServicesFromInfSectionEx },
    { "SetupQueueCopyNodecomp", func_SetupQueueCopyNodecomp },
    { 0, 0 }
};
