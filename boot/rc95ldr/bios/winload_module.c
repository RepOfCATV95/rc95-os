/*
 * PROJECT:    RC95-OS BIOS Loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    winload.exe (BIOS) module entry point
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "../winload/include/rc95ldrwinloadmodule.h"

/* PE entry of winload.exe: loaded and invoked by the BIOS module loader. */
RC95LDR_STATUS RC95LDR_MODULE_ABI
Rc95WinloadModuleEntry(const RC95LDR_MODULE_HANDOFF *Handoff)
{
    return Rc95LdrWinloadModuleRun(Handoff, Rc95LdrModuleBios,
                                   Rc95LdrBiosWinloadEntry);
}
