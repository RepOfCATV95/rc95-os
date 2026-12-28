/*
 * PROJECT:    RC95-OS WINLOAD
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Firmware-neutral WINLOAD module entry (winload.exe / winload.efi)
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "include/rc95ldrwinloadmodule.h"
#include <stddef.h>

static int WinloadFirmwareMatches(uint32_t ModuleFirmware, uint32_t Firmware)
{
    return (ModuleFirmware == Rc95LdrModuleBios &&
            Firmware == Rc95LdrFirmwareBios) ||
           (ModuleFirmware == Rc95LdrModuleUefi &&
            Firmware == Rc95LdrFirmwareUefi);
}

RC95LDR_STATUS
Rc95LdrWinloadModuleRun(const RC95LDR_MODULE_HANDOFF *Handoff,
                        uint32_t ExpectedFirmware,
                        RC95LDR_WINLOAD_MODULE_RUN Run)
{
    const RC95LDR_MODULE_HANDOFF_V2 *V2;
    const RC95LDR_WINLOAD_APP_SERVICES *Services;
    RC95LDR_STATUS Status;

    if (!Handoff || !Run)
        return Rc95LdrInvalidParameter;
    /* A V1 handoff carries no application payload: there is nothing to run. */
    if (Handoff->Version != RC95LDR_MODULE_HANDOFF_V2_VERSION ||
        Handoff->StructureSize < sizeof(RC95LDR_MODULE_HANDOFF_V2))
        return Rc95LdrInvalidParameter;

    V2 = (const RC95LDR_MODULE_HANDOFF_V2 *)Handoff;
    Status = Rc95LdrValidateModuleHandoffV2(V2, Handoff->StructureSize,
        Rc95LdrModuleWinload, ExpectedFirmware, Handoff->Architecture);
    if (Status != Rc95LdrSuccess)
        return Status;

    /* The handoff validator bounds the service record but does not validate
       its callbacks. Accept all supported generations during migration. */
    if (Handoff->ServicesSize) {
        const RC95LDR_MODULE_SERVICES *ModuleServices =
            (const RC95LDR_MODULE_SERVICES *)(uintptr_t)Handoff->Services;
        if (Handoff->ServicesSize < sizeof(*ModuleServices))
            return Rc95LdrInvalidParameter;
        switch (ModuleServices->Version) {
        case RC95LDR_MODULE_SERVICES_VERSION:
            Status = Rc95LdrValidateModuleServices(ModuleServices,
                (size_t)Handoff->ServicesSize, ExpectedFirmware, Handoff->Architecture);
            break;
        case RC95LDR_MODULE_SERVICES_V2_VERSION:
            Status = Rc95LdrValidateModuleServicesV2(
                (const RC95LDR_MODULE_SERVICES_V2 *)ModuleServices,
                (size_t)Handoff->ServicesSize, ExpectedFirmware, Handoff->Architecture);
            break;
        case RC95LDR_MODULE_SERVICES_V3_VERSION:
            Status = Rc95LdrValidateModuleServicesV3(
                (const RC95LDR_MODULE_SERVICES_V3 *)ModuleServices,
                (size_t)Handoff->ServicesSize, ExpectedFirmware, Handoff->Architecture);
            break;
        default:
            return Rc95LdrUnsupported;
        }
        if (Status != Rc95LdrSuccess) return Status;
    }

    /* The generic validator proved the RC95LDR_APP_SERVICES prefix. The
       WINLOAD extension must lie entirely inside the advertised table. */
    if (V2->ApplicationServicesSize < sizeof(*Services))
        return Rc95LdrInvalidParameter;
    Services = (const RC95LDR_WINLOAD_APP_SERVICES *)
        (uintptr_t)V2->ApplicationServices;
    if (Services->Base.StructureSize < sizeof(*Services) ||
        Services->Base.StructureSize > V2->ApplicationServicesSize ||
        Services->ExtSignature != RC95LDR_WINLOAD_MODULE_EXT_SIGNATURE ||
        Services->ExtVersion != RC95LDR_WINLOAD_MODULE_EXT_VERSION ||
        !Services->Startup || !Services->Result)
        return Rc95LdrInvalidParameter;

    /* Never let a module built for one firmware drive the other's startup. */
    if (Services->Startup->StructureSize < sizeof(*Services->Startup) ||
        !WinloadFirmwareMatches(ExpectedFirmware, Services->Startup->Firmware))
        return Rc95LdrInvalidParameter;

    return Run(Services->Startup, Services->Result);
}
