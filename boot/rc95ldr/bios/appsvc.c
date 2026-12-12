#include "include/rc95ldrbiosappsvc.h"
#include <string.h>

static RC95LDR_STATUS RC95LDR_MODULE_ABI
BiosAppWriteConsole(void *Opaque, const char *Text)
{
    RC95LDR_BIOS_APP_CONTEXT *C = (RC95LDR_BIOS_APP_CONTEXT *)Opaque;
    if (!C || !Text) return Rc95LdrInvalidParameter;
    return Rc95LdrBiosWriteText(&C->Text, Text);
}

static RC95LDR_STATUS RC95LDR_MODULE_ABI
BiosAppReadKey(void *Opaque, uint32_t *Key)
{
    RC95LDR_BIOS_APP_CONTEXT *C = (RC95LDR_BIOS_APP_CONTEXT *)Opaque;
    if (!C || !Key) return Rc95LdrInvalidParameter;
    return Rc95LdrBiosReadKey(&C->Text, Key);
}

static RC95LDR_STATUS
BiosAppRefreshDisks(RC95LDR_BIOS_APP_CONTEXT *C)
{
    uint32_t I;
    C->DiskCount = 0;
    for (I = 0; I < RC95LDR_BIOS_APP_MAX_DISKS; ++I)
    {
        RC95LDR_BIOS_DISK Disk;
        RC95LDR_STATUS Status = Rc95LdrBiosProbeDisk(C->BiosServices,
            (uint8_t)(RC95LDR_BIOS_APP_FIRST_DRIVE + I), &Disk);
        if (Status == Rc95LdrSuccess)
            C->Disks[C->DiskCount++] = Disk;
    }
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS RC95LDR_MODULE_ABI
BiosAppGetBlockDeviceCount(void *Opaque, uint32_t *Count)
{
    RC95LDR_BIOS_APP_CONTEXT *C = (RC95LDR_BIOS_APP_CONTEXT *)Opaque;
    RC95LDR_STATUS Status;
    if (!C || !Count) return Rc95LdrInvalidParameter;
    Status = BiosAppRefreshDisks(C);
    if (Status == Rc95LdrSuccess) *Count = C->DiskCount;
    return Status;
}

static RC95LDR_STATUS RC95LDR_MODULE_ABI
BiosAppGetBlockDeviceInfo(void *Opaque, uint32_t Index,
                          RC95LDR_APP_BLOCK_DEVICE_INFO *Info)
{
    RC95LDR_BIOS_APP_CONTEXT *C = (RC95LDR_BIOS_APP_CONTEXT *)Opaque;
    RC95LDR_BIOS_DISK *D;
    RC95LDR_STATUS Status;
    if (!C || !Info) return Rc95LdrInvalidParameter;
    Status = BiosAppRefreshDisks(C);
    if (Status != Rc95LdrSuccess) return Status;
    if (Index >= C->DiskCount) return Rc95LdrNotFound;
    D = &C->Disks[Index];
    Info->StructureSize = sizeof(*Info);
    Info->Version = RC95LDR_APP_BLOCK_DEVICE_INFO_VERSION;
    Info->BlockCount = D->BlockCount;
    Info->BlockSize = D->BytesPerSector;
    Info->Flags = D->EddSupported ? RC95LDR_APP_DEVICE_WRITABLE : 0u;
    Info->DeviceId = D->Drive;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
BiosAppGetDisk(RC95LDR_BIOS_APP_CONTEXT *C, uint32_t Index,
               RC95LDR_BIOS_DISK **Disk)
{
    RC95LDR_STATUS Status = BiosAppRefreshDisks(C);
    if (Status != Rc95LdrSuccess) return Status;
    if (Index >= C->DiskCount) return Rc95LdrNotFound;
    *Disk = &C->Disks[Index];
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS RC95LDR_MODULE_ABI
BiosAppReadBlocks(void *Opaque, uint32_t Index, uint64_t Lba,
                  uint32_t Count, void *Buffer, size_t Length)
{
    RC95LDR_BIOS_APP_CONTEXT *C = (RC95LDR_BIOS_APP_CONTEXT *)Opaque;
    RC95LDR_BIOS_DISK *D;
    RC95LDR_STATUS Status;
    if (!C || !Buffer) return Rc95LdrInvalidParameter;
    Status = BiosAppGetDisk(C, Index, &D);
    if (Status != Rc95LdrSuccess) return Status;
    return Rc95LdrBiosReadDisk(C->BiosServices, D, Lba, Count,
                               Buffer, Length);
}

static RC95LDR_STATUS RC95LDR_MODULE_ABI
BiosAppWriteBlocks(void *Opaque, uint32_t Index, uint64_t Lba,
                   uint32_t Count, const void *Buffer, size_t Length)
{
    RC95LDR_BIOS_APP_CONTEXT *C = (RC95LDR_BIOS_APP_CONTEXT *)Opaque;
    RC95LDR_BIOS_DISK *D;
    RC95LDR_STATUS Status;
    if (!C || !Buffer) return Rc95LdrInvalidParameter;
    Status = BiosAppGetDisk(C, Index, &D);
    if (Status != Rc95LdrSuccess) return Status;
    if (!D->EddSupported) return Rc95LdrUnsupported;
    return Rc95LdrBiosWriteDisk(C->BiosServices, D, Lba, Count,
                                Buffer, Length);
}

RC95LDR_STATUS
Rc95LdrBiosInitializeAppServices(
    const RC95LDR_BIOS_SERVICES *BiosServices,
    uint32_t Architecture,
    RC95LDR_BIOS_APP_CONTEXT *Context,
    RC95LDR_APP_SERVICES *ApplicationServices)
{
    RC95LDR_STATUS Status;
    if (!Context || !ApplicationServices ||
        (Architecture != Rc95LdrModuleI386 &&
         Architecture != Rc95LdrModuleAmd64))
        return Rc95LdrInvalidParameter;
    Status = Rc95LdrBiosValidateServices(BiosServices);
    if (Status != Rc95LdrSuccess) return Status;

    memset(Context, 0, sizeof(*Context));
    memset(ApplicationServices, 0, sizeof(*ApplicationServices));
    Context->BiosServices = BiosServices;
    Context->Text.Services = BiosServices;

    ApplicationServices->Signature = RC95LDR_APP_SERVICES_SIGNATURE;
    ApplicationServices->StructureSize = sizeof(*ApplicationServices);
    ApplicationServices->Version = RC95LDR_APP_SERVICES_VERSION;
    ApplicationServices->Firmware = Rc95LdrModuleBios;
    ApplicationServices->Architecture = Architecture;
    ApplicationServices->Capabilities = RC95LDR_APP_CAP_BLOCK_WRITE;
    ApplicationServices->Context = Context;
    ApplicationServices->WriteConsole = BiosAppWriteConsole;
    ApplicationServices->ReadKey = BiosAppReadKey;
    ApplicationServices->GetBlockDeviceCount = BiosAppGetBlockDeviceCount;
    ApplicationServices->GetBlockDeviceInfo = BiosAppGetBlockDeviceInfo;
    ApplicationServices->ReadBlocks = BiosAppReadBlocks;
    ApplicationServices->WriteBlocks = BiosAppWriteBlocks;
    Status = Rc95LdrValidateAppServices(ApplicationServices,
        sizeof(*ApplicationServices), Rc95LdrModuleBios, Architecture);
    if (Status != Rc95LdrSuccess)
    {
        memset(ApplicationServices, 0, sizeof(*ApplicationServices));
        memset(Context, 0, sizeof(*Context));
    }
    return Status;
}
