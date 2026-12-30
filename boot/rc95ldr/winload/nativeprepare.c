#include <reactos/rc95ldr/vistaaux.h>
#include "rc95ldrnativeprepare.h"
#include "rc95ldrbgfx.h"
#include <string.h>
#include <stdio.h>

static int
Rc95LdrContainsOptionInsensitive(const char *Text,size_t Length,const char *Option)
{
    size_t i,j,n;
    if(!Text||!Option)return 0;
    n=strlen(Option);
    if(!n||n>Length)return 0;
    for(i=0;i<=Length-n;++i){
        for(j=0;j<n;++j){
            unsigned char a=(unsigned char)Text[i+j],b=(unsigned char)Option[j];
            if(a>='a'&&a<='z')a=(unsigned char)(a-('a'-'A'));
            if(b>='a'&&b<='z')b=(unsigned char)(b-('a'-'A'));
            if(a!=b)break;
        }
        if(j==n)return 1;
    }
    return 0;
}

typedef struct _RC95LDR_DRIVER_LOAD_STATE {
    const RC95LDR_NATIVE_PREPARE_REQUEST *Request;
    RC95LDR_LOADED_MODULE *Modules;
    uint32_t BaseCount, Count;
    char (*RegistryPaths)[320];
    RC95LDR_NATIVE_PREPARE_RESULT *Result;
} RC95LDR_DRIVER_LOAD_STATE;

static int IsSafeServiceName(const char *Name, size_t Capacity)
{
    size_t i, length;
    if (!Name) return 0;
    for (length = 0; length < Capacity && Name[length]; ++length) { }
    if (!length || length == Capacity) return 0;
    if ((length == 1 && Name[0] == '.') ||
        (length == 2 && Name[0] == '.' && Name[1] == '.')) return 0;
    for (i = 0; i < length; ++i)
    {
        unsigned char ch = (unsigned char)Name[i];
        /* Service names are single registry-key components. Reject path
         * separators, control bytes and registry path metacharacters. */
        if (ch < 0x20 || ch == 0x7f || ch == '/' || ch == '\\' ||
            ch == ':' ) return 0;
    }
    return 1;
}

static int IsBoundedNonemptyPath(const char *Path, size_t Capacity)
{
    size_t i;
    if (!Path || !Path[0]) return 0;
    for (i = 0; i < Capacity && Path[i]; ++i)
    {
        unsigned char ch = (unsigned char)Path[i];
        if (ch < 0x20 || ch == 0x7f) return 0;
    }
    return i != 0 && i < Capacity;
}

static RC95LDR_STATUS LoadHiveDriver(void *opaque,const RC95LDR_HIVE_BOOT_DRIVER *driver)
{
    RC95LDR_DRIVER_LOAD_STATE *s=(RC95LDR_DRIVER_LOAD_STATE*)opaque;
    RC95LDR_LOADED_MODULE module;
    int n;RC95LDR_STATUS status;
    if (!s || !s->Request || !driver ||
        !IsSafeServiceName(driver->ServiceName, sizeof(driver->ServiceName)) ||
        !IsBoundedNonemptyPath(driver->ImagePath, sizeof(driver->ImagePath)))
        return Rc95LdrCorruptData;
    if(s->BaseCount+s->Count>=RC95LDR_MODULE_MAX)return Rc95LdrOutOfBounds;
    if(!s->Request->LoadBootDriver){
        if(s->Request->ReportBootError)s->Request->ReportBootError(
            s->Request->BootErrorContext,"RC95LDR: no LoadBootDriver callback is installed; refusing to publish an unbacked boot-driver module.");
        return Rc95LdrUnsupported;
    }
    memset(&module,0,sizeof(module));
    if (s->Request->BootGraphicsProgress)
        s->Request->BootGraphicsProgress(s->Request->BootGraphicsProgressContext);
    status=s->Request->LoadBootDriver(s->Request->DriverLoadContext,driver,&module);
    if(status!=Rc95LdrSuccess){
        (void)snprintf(s->Result->ErrorMessage,sizeof(s->Result->ErrorMessage),
            "RC95LDR: boot service %.72s (%.110s) failed, status 0x%08X.",
            driver->ServiceName,driver->ImagePath,(unsigned)status);
        return status;
    }
    if(!module.ImageBase||!module.ImageSize||!module.Path ||
       !module.PeSections || !module.PeSectionCount ||
       module.PeSectionCount > RC95LDR_PE_MAX_SECTIONS ||
       !module.PeSizeOfHeaders || module.PeSizeOfHeaders > module.ImageSize ||
       !module.PhysicalBase || !module.PhysicalSize ||
       module.PhysicalSize < module.ImageSize ||
       (module.PhysicalBase & (RC95LDR_MEMORYMAP_PAGE_SIZE - 1u)) ||
       (module.PhysicalSize & (RC95LDR_MEMORYMAP_PAGE_SIZE - 1u)) ||
       module.PhysicalBase > UINT64_MAX - module.PhysicalSize) {
        if(s->Request->ReportBootError)s->Request->ReportBootError(
            s->Request->BootErrorContext,"RC95LDR: LoadBootDriver returned missing PE section metadata or a malformed physical extent (zero base/size, undersized allocation, unaligned range, or address overflow). The module was rejected.");
        return Rc95LdrInvalidImage;
    }
    if(!s->Request->ValidateModuleAllocation ||
       s->Request->ValidateModuleAllocation(s->Request->AllocationValidationContext,
          module.ImageBase,module.PhysicalBase,module.ImageSize,module.PhysicalSize)!=Rc95LdrSuccess) {
        if(s->Request->ReportBootError)s->Request->ReportBootError(
            s->Request->BootErrorContext,"RC95LDR: LoadBootDriver physical extent is not attested by the platform allocator ledger; callback may have fabricated an address or reported a virtual pointer as physical.");
        return Rc95LdrInvalidImage;
    }
    /* An allocator attestation alone does not prove exclusive ownership:
       a provider could return a previously admitted kernel/HAL/driver extent. */
    {
        uint32_t index;
        size_t allocationIndex;
        if (s->Request->NativeAllocationCount >
                RC95LDR_MEMORYMAP_MAX_RESERVATIONS ||
            (s->Request->NativeAllocationCount && !s->Request->NativeAllocations))
            return Rc95LdrInvalidParameter;
        for (allocationIndex = 0;
             allocationIndex < s->Request->NativeAllocationCount;
             ++allocationIndex) {
            const RC95LDR_NATIVE_ALLOCATION *allocation =
                &s->Request->NativeAllocations[allocationIndex];
            if (!allocation->Length ||
                allocation->PhysicalBase > UINT64_MAX - allocation->Length)
                return Rc95LdrInvalidImage;
            if (module.PhysicalBase < allocation->PhysicalBase + allocation->Length &&
                allocation->PhysicalBase < module.PhysicalBase + module.PhysicalSize)
                return Rc95LdrInvalidImage;
        }
        if (module.ImageBase > UINT64_MAX - module.ImageSize)
            return Rc95LdrInvalidImage;
        for (index = 0; index < s->BaseCount + s->Count; ++index) {
            const RC95LDR_LOADED_MODULE *prior = &s->Modules[index];
            if (!prior->PhysicalSize || !prior->ImageSize ||
                prior->PhysicalBase > UINT64_MAX - prior->PhysicalSize ||
                prior->ImageBase > UINT64_MAX - prior->ImageSize)
                return Rc95LdrInvalidImage;
            if ((module.PhysicalBase < prior->PhysicalBase + prior->PhysicalSize &&
                 prior->PhysicalBase < module.PhysicalBase + module.PhysicalSize) ||
                (module.ImageBase < prior->ImageBase + prior->ImageSize &&
                 prior->ImageBase < module.ImageBase + module.ImageSize))
                return Rc95LdrInvalidImage;
        }
    }
    if (!s->Request->AttestDriverAllocation ||
        s->Request->AttestDriverAllocation(s->Request->DriverLoadContext,
            s->Result->TransactionId, (uint64_t)s->Count + 1u,
            module.ImageBase, module.PhysicalBase, module.ImageSize,
            module.PhysicalSize) != Rc95LdrSuccess)
        return Rc95LdrInvalidImage;
    n=snprintf(s->RegistryPaths[s->Count],sizeof(s->RegistryPaths[s->Count]),
        "\\Registry\\Machine\\System\\CurrentControlSet\\Services\\%s",driver->ServiceName);
    if(n<0||(size_t)n>=sizeof(s->RegistryPaths[s->Count]))return Rc95LdrOutOfBounds;
    module.Flags&=~(RC95LDR_MODULE_KERNEL|RC95LDR_MODULE_HAL);
    module.Flags|=RC95LDR_MODULE_BOOT_DRIVER;
    module.RegistryPath=s->RegistryPaths[s->Count];
    s->Modules[s->BaseCount+s->Count]=module;
    {
        RC95LDR_PREPARE_OWNERSHIP *record = &s->Result->Ownership[s->Count];
        record->TransactionId = s->Result->TransactionId;
        record->AllocationId = (uint64_t)s->Count + 1u;
        record->PhysicalBase = module.PhysicalBase;
        record->PhysicalSize = module.PhysicalSize;
        record->VirtualBase = module.ImageBase;
        record->ImageSize = module.ImageSize;
    }
    s->Count++;
    s->Result->OwnershipCount = s->Count;
    return Rc95LdrSuccess;
}
static int DriverPathEndsWith(const char *Path, const char *Name)
{
    size_t n, m;
    const char *base;
    if (!Path || !Name) return 0;
    base = Path;
    for (; *Path; ++Path)
        if (*Path == '/' || *Path == '\\') base = Path + 1;
    n = strlen(base); m = strlen(Name);
    if (n != m) return 0;
    while (n) {
        unsigned char a = (unsigned char)base[--n];
        unsigned char b = (unsigned char)Name[n];
        if (a >= 'A' && a <= 'Z') a = (unsigned char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (unsigned char)(b - 'A' + 'a');
        if (a != b) return 0;
    }
    return 1;
}

RC95LDR_STATUS
Rc95LdrValidateBootResourceModule(
    const RC95LDR_LOADED_MODULE *Module,
    RC95LDR_VALIDATE_MODULE_ALLOCATION ValidateAllocation,
    void *ValidationContext)
{
    if (!Module)
        return Rc95LdrInvalidParameter;

    if (Module->Flags != RC95LDR_MODULE_RESOURCE ||
        !Module->ImageBase || !Module->ImageSize ||
        Module->ImageSize > UINT32_MAX || Module->EntryPoint != 0 ||
        !Module->PhysicalBase || !Module->PhysicalSize ||
        !Module->PeSections || !Module->PeSectionCount ||
        Module->PeSectionCount > RC95LDR_PE_MAX_SECTIONS ||
        !Module->PeSizeOfHeaders || Module->PeSizeOfHeaders > Module->ImageSize ||
        Module->PhysicalSize < Module->ImageSize ||
        (Module->PhysicalBase & (RC95LDR_MEMORYMAP_PAGE_SIZE - 1u)) ||
        (Module->PhysicalSize & (RC95LDR_MEMORYMAP_PAGE_SIZE - 1u)) ||
        Module->PhysicalBase > UINT64_MAX - Module->PhysicalSize ||
        !IsBoundedNonemptyPath(Module->Path, 512u) ||
        !DriverPathEndsWith(Module->Path, "bootres.dll"))
        return Rc95LdrInvalidImage;

    if (!ValidateAllocation)
        return Rc95LdrUnsupported;

    if (ValidateAllocation(ValidationContext,
            Module->ImageBase, Module->PhysicalBase,
            Module->ImageSize, Module->PhysicalSize) != Rc95LdrSuccess)
        return Rc95LdrInvalidImage;

    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrAppendBootResourceModule(
    const RC95LDR_LOADED_MODULE *Module,
    RC95LDR_VALIDATE_MODULE_ALLOCATION ValidateAllocation,
    void *ValidationContext,
    RC95LDR_LOADED_MODULE *Modules,
    uint32_t *ModuleCount,
    uint32_t ModuleCapacity,
    uint32_t *Added)
{
    if (!ModuleCount || !Added || (ModuleCapacity && !Modules))
        return Rc95LdrInvalidParameter;

    *Added = 0;
    if (!Module)
        return Rc95LdrSuccess; /* graphicsmodedisabled */

    if (Rc95LdrValidateBootResourceModule(Module,
            ValidateAllocation, ValidationContext) != Rc95LdrSuccess)
        return Rc95LdrSuccess; /* Optional resource: fail closed, not boot. */

    if (*ModuleCount >= ModuleCapacity)
        return Rc95LdrSuccess; /* Preserve slots for required boot modules. */

    Modules[*ModuleCount] = *Module;
    ++*ModuleCount;
    *Added = 1;
    return Rc95LdrSuccess;
}

/* The I386 multiprocessor HAL also belongs in the boot-driver list.
 * BaseInput already supplies the HAL module itself; this adds its boot
 * driver representation without duplicating an explicitly enumerated image. */
static RC95LDR_STATUS LoadI386MultiprocessorHalDriver(RC95LDR_DRIVER_LOAD_STATE *State)
{
    RC95LDR_HIVE_BOOT_DRIVER driver;
    const char *fileName;
    uint32_t i;
    if (State->Request->BaseInput->Architecture != Rc95LdrNtArchI386)
        return Rc95LdrSuccess;
    fileName = (State->Request->Profile->OsFamily == Rc95LdrOsRc95) ?
        "HALMP.DLL" : "HALMPS.DLL";
    for (i = 0; i < State->BaseCount + State->Count; ++i) {
        if (DriverPathEndsWith(State->Modules[i].Path, fileName)) {
            RC95LDR_LOADED_MODULE module;
            int n;
            /* If the HAL image was already mapped as the HAL module, add a
             * second loader-list record for its boot-driver role. If hive
             * enumeration already loaded it, it is already represented. */
            if (i >= State->BaseCount)
                return Rc95LdrSuccess;
            if (State->BaseCount + State->Count >= RC95LDR_MODULE_MAX)
                return Rc95LdrOutOfBounds;
            module = State->Modules[i];
            module.Flags &= ~(RC95LDR_MODULE_KERNEL | RC95LDR_MODULE_HAL);
            module.Flags |= RC95LDR_MODULE_BOOT_DRIVER;
            n = snprintf(State->RegistryPaths[State->Count],
                sizeof(State->RegistryPaths[State->Count]),
                "\\Registry\\Machine\\System\\CurrentControlSet\\Services\\%s",
                (State->Request->Profile->OsFamily == Rc95LdrOsRc95) ?
                    "HALMP" : "HALMPS");
            if (n < 0 || (size_t)n >= sizeof(State->RegistryPaths[State->Count]))
                return Rc95LdrOutOfBounds;
            module.RegistryPath = State->RegistryPaths[State->Count];
            State->Modules[State->BaseCount + State->Count] = module;
            ++State->Count;
            return Rc95LdrSuccess;
        }
    }

    memset(&driver, 0, sizeof(driver));
    memcpy(driver.ServiceName,
        (State->Request->Profile->OsFamily == Rc95LdrOsRc95) ? "HALMP" : "HALMPS",
        (State->Request->Profile->OsFamily == Rc95LdrOsRc95) ? 6 : 7);
    memcpy(driver.ImagePath, "System32\\", 9);
    memcpy(driver.ImagePath + 9, fileName, strlen(fileName) + 1);
    memcpy(driver.Group, "System Bus Extender", 20);
    driver.Start = 0; /* SERVICE_BOOT_START */
    driver.Type = 1;  /* SERVICE_KERNEL_DRIVER */
    driver.ErrorControl = 1;
    return LoadHiveDriver(State, &driver);
}

static void ReportMpsCompatibilityError(const RC95LDR_NATIVE_PREPARE_REQUEST *Request,
    RC95LDR_NATIVE_PREPARE_RESULT *Result, uint32_t Revision)
{
    unsigned minor=(Revision==1)?1u:(Revision==2)?2u:0u;
    if(minor){
        (void)snprintf(Result->ErrorMessage,sizeof(Result->ErrorMessage),
            "HALMPS.DLL is not supported in Intel MPS version 1.%u. RC95-OS must be reinstalled using an MPS 1.4-compatible system.",
            minor);
    }else{
        (void)snprintf(Result->ErrorMessage,sizeof(Result->ErrorMessage),
            "HALMPS.DLL requires Intel MPS version 1.4 (detected revision %u). RC95-OS must be reinstalled using an MPS 1.4-compatible system.",
            Revision);
    }
    if(Request->ReportBootError)
        Request->ReportBootError(Request->BootErrorContext,Result->ErrorMessage);
}

static RC95LDR_STATUS ReportNativePrepareFailure(
    const RC95LDR_NATIVE_PREPARE_REQUEST *Request,
    RC95LDR_NATIVE_PREPARE_RESULT *Result,
    const char *Stage,
    RC95LDR_STATUS Status)
{
    if (Result && !Result->ErrorMessage[0]) {
        (void)snprintf(Result->ErrorMessage, sizeof(Result->ErrorMessage),
            "RC95LDR native preparation failed during %s (status 0x%08X).",
            Stage ? Stage : "an unknown stage", (unsigned)Status);
    }
    if (Request && Request->ReportBootError && Result)
        Request->ReportBootError(Request->BootErrorContext, Result->ErrorMessage);
    return Status;
}

static void ReleaseProfileLoaderState(RC95LDR_NATIVE_PREPARE_RESULT *Result)
{
    if (!Result) return;
    if (Result->Handoff.OsFamily == Rc95LdrOsRc95)
        Rc95LdrReleaseRc95LoaderState(&Result->Rc95LoaderState);
    else
        Rc95LdrReleaseNtLoaderState(&Result->LoaderState);
}

static RC95LDR_NT_TARGET_VERSION SelectNtVersion(const RC95LDR_OS_PROFILE *p)
{
    if(p->OsMajorVersion==4)return Rc95LdrNtVersion4;
    if(p->OsMajorVersion==5)return Rc95LdrNtVersion5;
    if(p->OsMajorVersion==6&&p->OsMinorVersion==0)return Rc95LdrNtVersion6;
    if(p->OsMajorVersion==6&&p->OsMinorVersion==1)return Rc95LdrNtVersion61;
    if(p->OsMajorVersion==6&&p->OsMinorVersion==2)return Rc95LdrNtVersion62;
    if(p->OsMajorVersion==6&&p->OsMinorVersion==3)return Rc95LdrNtVersion63;
    if(p->OsMajorVersion==10)return Rc95LdrNtVersion10;
    return 0;
}
static RC95LDR_STATUS PrepareNativeLoaderBlockInternal(
    const RC95LDR_NATIVE_PREPARE_REQUEST *request,
    RC95LDR_NATIVE_PREPARE_RESULT *result, int *driverTransactionStarted)
{
    RC95LDR_SYSTEM_HIVE hive;
    RC95LDR_NATIVE_LOADER_INPUT input;
    RC95LDR_RC95_LOADER_INPUT rc95BlockInput;
    RC95LDR_LOADED_MODULE modules[RC95LDR_MODULE_MAX];
    RC95LDR_DRIVER_LOAD_STATE state;
    RC95LDR_STATUS status;
    RC95LDR_OS_IDENTITY identity;RC95LDR_OS_PROFILE verifiedProfile;
    size_t blockSize=0, driverDatabaseSize=0;
    RC95LDR_NT6_PERFORMANCE performance;
    RC95LDR_NT6_HEADLESS headless;
    RC95LDR_LOADERSTATE_RESULT loaderState;
    RC95LDR_RC95_LOADERSTATE_RESULT rc95LoaderState;
    RC95LDR_RC95_CONFIG_COMPONENT_INPUT rc95Components[RC95LDR_CONFIG_COMPONENT_MAX];
    uint64_t configurationRoot = 0;
    RC95LDR_METADATA_RESULT metadata;
    RC95LDR_MEMORY_RESERVATION_SET reservationSet;
    char RamdiskLoadOptions[8192];

    uint32_t i,haveKernel=0,haveHal=0,bootResourceAdded=0;
    RC95LDR_LOADED_MODULE *kernelModule=0;
    const RC95LDR_LOADED_MODULE *halModule=0;
    RC95LDR_KERNEL_HANDOFF_CONTEXT handoff;
    /* Output is valid only for this attempt. Callers must release any
       previously successful result before reusing its storage. */
    if(!result)return Rc95LdrInvalidParameter;
    memset(result,0,sizeof(*result));
    result->StructureSize=sizeof(*result);
    result->Version=RC95LDR_NATIVE_PREPARE_VERSION;
    if(!request||request->StructureSize<sizeof(*request)||
       request->Version!=RC95LDR_NATIVE_PREPARE_VERSION||
       !request->Profile||request->Profile->StructureSize<sizeof(*request->Profile)||
       request->Profile->Version!=RC95LDR_OS_PROFILE_VERSION)
        return Rc95LdrInvalidParameter;
    if(request->Profile->OsFamily==Rc95LdrOsWindowsNtLegacy&&
       request->Profile->BootEntry!=Rc95LdrEntryNtldr)return Rc95LdrUnsupported;
    if(request->Profile->OsFamily==Rc95LdrOsReactOS&&
       request->Profile->BootEntry!=Rc95LdrEntryReactOs)return Rc95LdrUnsupported;
    if(request->Profile->OsFamily==Rc95LdrOsWindowsModern&&
       request->Profile->BootEntry!=Rc95LdrEntryWindowsWinload)return Rc95LdrUnsupported;
    if(request->Profile->OsFamily==Rc95LdrOsRc95&&
       request->Profile->BootEntry!=Rc95LdrEntryRc95Winload)return Rc95LdrUnsupported;
    memset(&identity,0,sizeof(identity));identity.StructureSize=sizeof(identity);identity.Version=RC95LDR_OS_PROFILE_VERSION;
    identity.OsFamily=request->Profile->OsFamily;identity.Firmware=request->Profile->Firmware;
    identity.BootEntry=request->Profile->BootEntry;identity.OsMajorVersion=request->Profile->OsMajorVersion;
    identity.OsMinorVersion=request->Profile->OsMinorVersion;identity.OsBuildNumber=request->Profile->OsBuildNumber;
    identity.Flags=request->Profile->Flags;
    status=Rc95LdrSelectOsProfile(&identity,&verifiedProfile);if(status!=Rc95LdrSuccess)return status;
    result->Handoff.OsFamily=request->Profile->OsFamily;
    /* ReactOS keeps its dedicated {rosboot} -> rosload.exe path. The
       ReactOS ABI builder remains available to rosload-side integration,
       but RC95LDR does not replace rosload's own preparation sequence. */
    if(request->Profile->OsFamily==Rc95LdrOsReactOS){
        if(!request->LaunchRosLoad||!request->RosLoadPath)return Rc95LdrUnsupported;
        status=request->LaunchRosLoad(request->RosLoadContext,request);
        return status==Rc95LdrSuccess?Rc95LdrUnsupported:status;
    }
    if(!request->BaseInput||request->BaseInput->StructureSize<sizeof(*request->BaseInput)||
       request->BaseInput->Version!=RC95LDR_NATIVE_LOADER_INPUT_VERSION||!request->SystemHiveBytes||!request->SystemHiveSize||
       !request->LoaderBlockBuffer||!request->LoaderBlockCapacity)
        return Rc95LdrInvalidParameter;
    if (request->Profile->OsFamily == Rc95LdrOsRc95 &&
        request->ReadDriverDatabase) {
        if (request->ReadDriverDatabase(request->DriverDatabaseContext,
                result->DriverDatabaseScratch, sizeof(result->DriverDatabaseScratch),
                &driverDatabaseSize) != Rc95LdrSuccess ||
            driverDatabaseSize > sizeof(result->DriverDatabaseScratch) ||
            !Rc95DriverDatabaseValid(result->DriverDatabaseScratch, (uint32_t)driverDatabaseSize))
            driverDatabaseSize = 0;
    }
    /* The IA-32 physical-memory ceiling is a paging-mode policy, not
       the AMD64 boot alias limit. Never truncate an AMD64 firmware map. */
    if(request->BaseInput->Architecture==Rc95LdrNtArchAmd64 &&
       request->PhysicalMemoryLimit)
        return Rc95LdrInvalidParameter;
    if(request->BaseInput->ModuleCount>RC95LDR_MODULE_MAX||
       (request->BaseInput->ModuleCount&&!request->BaseInput->Modules))
        return Rc95LdrInvalidParameter;
    memset(&hive,0,sizeof(hive));
    status=Rc95LdrOpenSystemHive(request->SystemHiveBytes,request->SystemHiveSize,&hive);
    if(status!=Rc95LdrSuccess)return ReportNativePrepareFailure(request,result,"opening and validating the SYSTEM registry hive",status);
    if(request->BaseInput->ModuleCount)
        memcpy(modules,request->BaseInput->Modules,
            request->BaseInput->ModuleCount*sizeof(modules[0]));
    for(i=0;i<request->BaseInput->ModuleCount;i++){
        if(modules[i].Flags&RC95LDR_MODULE_KERNEL){
            if(haveKernel || !request->KernelPhysicalBase ||
               !request->KernelPhysicalSize ||
               request->KernelPhysicalSize < modules[i].ImageSize ||
               (request->KernelPhysicalBase & (RC95LDR_MEMORYMAP_PAGE_SIZE - 1u)) ||
               (request->KernelPhysicalSize & (RC95LDR_MEMORYMAP_PAGE_SIZE - 1u)) ||
               request->KernelPhysicalBase > UINT64_MAX - request->KernelPhysicalSize)
                return Rc95LdrInvalidImage;
            /* osload owns the kernel AllocatePages result, so this physical
               extent is authoritative. Reject stale or conflicting metadata. */
            if ((modules[i].PhysicalBase || modules[i].PhysicalSize) &&
                (modules[i].PhysicalBase != request->KernelPhysicalBase ||
                 modules[i].PhysicalSize != request->KernelPhysicalSize))
                return Rc95LdrInvalidImage;
            modules[i].PhysicalBase = request->KernelPhysicalBase;
            modules[i].PhysicalSize = request->KernelPhysicalSize;
            haveKernel=1;
            kernelModule=&modules[i];
        }
        if(modules[i].Flags&RC95LDR_MODULE_HAL){
            if(haveHal || !modules[i].PhysicalBase || !modules[i].PhysicalSize ||
               modules[i].PhysicalSize < modules[i].ImageSize ||
               (modules[i].PhysicalBase & (RC95LDR_MEMORYMAP_PAGE_SIZE - 1u)) ||
               (modules[i].PhysicalSize & (RC95LDR_MEMORYMAP_PAGE_SIZE - 1u)) ||
               modules[i].PhysicalBase > UINT64_MAX - modules[i].PhysicalSize)
                return Rc95LdrInvalidImage;
            haveHal=1;
            halModule=&modules[i];
        }
    }
    if(!haveKernel||!haveHal)return ReportNativePrepareFailure(request,result,"validating the required kernel and HAL module records",Rc95LdrInvalidParameter);
    if(!request->PlatformInventoryInput)return Rc95LdrInvalidParameter;
    status=Rc95LdrBuildPlatformInventory(request->PlatformInventoryInput,
        &result->PlatformInventory);
    if(status!=Rc95LdrSuccess)return ReportNativePrepareFailure(request,result,"building the firmware platform inventory",status);
    if(request->Profile->OsFamily==Rc95LdrOsRc95 && request->BootFramebuffer)
        (void)Rc95LdrAppendBootDisplay(&result->PlatformInventory,
            request->BootFramebuffer,
            request->BaseInput->Architecture==Rc95LdrNtArchAmd64);
    /* AMD64 remains stricter: ACPI, MADT/I/O APIC and long mode are required. */
    if (request->BaseInput->Architecture == Rc95LdrNtArchAmd64) {
        if (!result->PlatformInventory.Topology.AcpiPresent) {
            (void)snprintf(result->ErrorMessage, sizeof(result->ErrorMessage),
                "RC95LDR AMD64 requirement failed: ACPI firmware tables are required but were not found.");
            if (request->ReportBootError)
                request->ReportBootError(request->BootErrorContext, result->ErrorMessage);
            return Rc95LdrUnsupported;
        }
        if (!result->PlatformInventory.Topology.MadtPresent ||
            result->PlatformInventory.Topology.IoControllerCount == 0) {
            (void)snprintf(result->ErrorMessage, sizeof(result->ErrorMessage),
                "RC95LDR AMD64 requirement failed: an ACPI MADT containing at least one I/O APIC is required.");
            if (request->ReportBootError)
                request->ReportBootError(request->BootErrorContext, result->ErrorMessage);
            return Rc95LdrUnsupported;
        }
        if (request->Profile->OsFamily == Rc95LdrOsRc95 &&
            request->Profile->Firmware == Rc95LdrFirmwareBios) {
            status = Rc95LdrAppendAmd64AcpiBiosNode(&result->PlatformInventory,
                request->FirmwareMemoryRanges, request->FirmwareMemoryRangeCount);
            if (status != Rc95LdrSuccess)
                return ReportNativePrepareFailure(request, result,
                    "building the native AMD64 ACPI BIOS resource node", status);
        }
        if (!request->CheckAmd64CpuSupport ||
            request->CheckAmd64CpuSupport(request->CpuFeatureContext) != Rc95LdrSuccess) {
            (void)snprintf(result->ErrorMessage, sizeof(result->ErrorMessage),
                "RC95LDR AMD64 requirement failed: a 64-bit-capable CPU with AMD64 long-mode support is required.");
            if (request->ReportBootError)
                request->ReportBootError(request->BootErrorContext, result->ErrorMessage);
            return Rc95LdrUnsupported;
        }
    }
    /* UEFI requires ACPI regardless of bitness or compatibility profile.
       For native RC95 IA-32 BIOS, ACPI wins over the optional APM probe. */
    if (request->Profile->Firmware == Rc95LdrFirmwareUefi ||
        (request->Profile->OsFamily == Rc95LdrOsRc95 &&
         request->BaseInput->Architecture == Rc95LdrNtArchI386)) {
        status = Rc95LdrApplyFirmwarePowerPolicy(request->PlatformInventoryInput,
            &result->PlatformInventory, request->BaseInput->Architecture,
            request->Profile->Firmware);
        if (status != Rc95LdrSuccess) {
            if (request->Profile->Firmware == Rc95LdrFirmwareUefi &&
                !result->PlatformInventory.Topology.AcpiPresent) {
                (void)snprintf(result->ErrorMessage, sizeof(result->ErrorMessage),
                    "RC95LDR UEFI requirement failed: ACPI firmware tables are required but were not found.");
                if (request->ReportBootError)
                    request->ReportBootError(request->BootErrorContext, result->ErrorMessage);
                return Rc95LdrUnsupported;
            }
            return ReportNativePrepareFailure(request, result,
                "applying firmware power management policy", status);
        }
    }
    /* IA-32 ACPI HAL consumes the same ARC resource node on BIOS and UEFI.
       The resource payload uses normalized firmware ranges, not BIOS calls. */
    if (request->BaseInput->Architecture == Rc95LdrNtArchI386 &&
        request->Profile->OsFamily == Rc95LdrOsRc95 &&
        result->PlatformInventory.Topology.AcpiPresent) {
        status = Rc95LdrAppendI386AcpiBiosNode(&result->PlatformInventory,
            request->FirmwareMemoryRanges, request->FirmwareMemoryRangeCount);
        if (status != Rc95LdrSuccess)
            return ReportNativePrepareFailure(request, result,
                "building the native IA-32 ACPI BIOS resource node", status);
    }
    /* HALMPS.DLL requires Intel MP Specification 1.4. Do not let an
       incompatible firmware revision reach kernel/HAL initialization. */
    if(request->BaseInput->Architecture==Rc95LdrNtArchI386 &&
       request->Profile->OsFamily!=Rc95LdrOsRc95 &&
       result->PlatformInventory.Topology.MpsPresent &&
       result->PlatformInventory.Topology.MpsSpecificationRevision!=4u){
        ReportMpsCompatibilityError(request,result,
            result->PlatformInventory.Topology.MpsSpecificationRevision);
        return Rc95LdrUnsupported;
    }
    if (request->LoadBootDriver && (!request->RollbackBootDrivers ||
        !request->BeginDriverTransaction || !request->AttestDriverAllocation))
        return ReportNativePrepareFailure(request,result,
            "requiring transactional boot-driver ownership callbacks",
            Rc95LdrInvalidParameter);
    memset(&state,0,sizeof(state));state.Request=request;
    state.Modules=modules;state.BaseCount=request->BaseInput->ModuleCount;
     state.RegistryPaths=result->DriverRegistryPaths;
    /* Synchronous boot-processor transaction; never recycle an ID on wrap. */
    {
        static uint64_t nextTransactionId;
        if (nextTransactionId == UINT64_MAX)
            return Rc95LdrOutOfBounds;
        result->TransactionId = ++nextTransactionId;
    }
    state.Result = result;
    if (request->BeginDriverTransaction) {
        status = request->BeginDriverTransaction(request->DriverLoadContext,
            result->TransactionId);
        if (status != Rc95LdrSuccess)
            return ReportNativePrepareFailure(request,result,
                "beginning allocator ownership transaction",status);
    }
    *driverTransactionStarted = 1;
    /* The hive dependency graph does not fit on a small BIOS or EFI stack.
       Native production callers have a physical allocator; retain the host
       compatibility wrapper only for callers without native state. */
    if(request->Profile->OsFamily==Rc95LdrOsRc95 &&
       (request->BaseInput->Architecture==Rc95LdrNtArchI386 ||
        (request->BaseInput->Architecture==Rc95LdrNtArchAmd64 &&
         (request->BindBootDriverImports ||
          (request->Rc95LoaderStateInput &&
           request->Rc95LoaderStateInput->PhysicalMemory))))) {
        RC95LDR_PHYSMEM_ALLOCATION scratch;
        const RC95LDR_PHYSMEM_OPS *memory=request->Rc95LoaderStateInput?
            request->Rc95LoaderStateInput->PhysicalMemory:NULL;
        const uint64_t pages=(sizeof(RC95LDR_HIVE_BOOT_DRIVER_WORKSPACE)+
            RC95LDR_PHYSMEM_PAGE_SIZE-1u)/RC95LDR_PHYSMEM_PAGE_SIZE;
        if(!memory)return ReportNativePrepareFailure(request,result,
            "allocating the native SYSTEM enumeration workspace",Rc95LdrInvalidParameter);
        status=Rc95LdrPhysMemAllocate(memory,pages,1,
            RC95LDR_PHYSMEM_ALLOC_CONTIGUOUS|RC95LDR_PHYSMEM_ALLOC_BELOW_4GB|
            RC95LDR_PHYSMEM_ALLOC_ZERO,RC95LDR_PHYSMEM_MAP_WRITABLE,&scratch);
        if(status==Rc95LdrSuccess) {
            if(scratch.MappingLength<sizeof(RC95LDR_HIVE_BOOT_DRIVER_WORKSPACE))
                status=Rc95LdrBufferTooSmall;
            else
                status=Rc95LdrHiveEnumerateBootDriversWithWorkspace(&hive,
                    LoadHiveDriver,&state,scratch.WritableMapping);
            Rc95LdrPhysMemRelease(memory,&scratch);
        }
    } else
        status=Rc95LdrHiveEnumerateBootDrivers(&hive,LoadHiveDriver,&state);
    if(status!=Rc95LdrSuccess)return ReportNativePrepareFailure(request,result,"enumerating and loading SYSTEM-hive boot-start drivers",status);
    if(request->Profile->OsFamily!=Rc95LdrOsRc95) {
        status=LoadI386MultiprocessorHalDriver(&state);
        if(status!=Rc95LdrSuccess)return ReportNativePrepareFailure(request,result,"adding the architecture-specific multiprocessor HAL driver",status);
    }
    /* Native HAL (UP or MP) is already represented in the load-order list;
       do not invent a HALMP registry service or blindly load HALMP.DLL. */
    if(request->BindBootDriverImports) {
        char failedPath[128]={0};
        status=request->BindBootDriverImports(request->DriverLoadContext,
            failedPath,sizeof(failedPath));
        if(status!=Rc95LdrSuccess) {
            (void)snprintf(result->ErrorMessage,sizeof(result->ErrorMessage),
                "RC95LDR: binding boot image imports for %.120s failed (0x%08X).",
                failedPath,(unsigned)status);
            return ReportNativePrepareFailure(request,result,"binding boot image imports",status);
        }
    }
    /* Optional graphics resources are appended after boot-start drivers so
       they cannot consume a slot needed by a required SYSTEM-hive driver.
       A NULL BootResourceModule is the graphicsmodedisabled path. */
    if (request->Profile->OsFamily == Rc95LdrOsRc95) {
        status = Rc95LdrAppendBootResourceModule(
            request->BootResourceModule,
            request->ValidateModuleAllocation,
            request->AllocationValidationContext,
            &modules[state.BaseCount],
            &state.Count,
            RC95LDR_MODULE_MAX - state.BaseCount,
            &bootResourceAdded);
        if (status != Rc95LdrSuccess)
            return ReportNativePrepareFailure(request,result,
                "admitting the optional boot resource module",status);
        result->LoadedBootResource = bootResourceAdded;
    }
    if (!request->MemoryReservations || !request->NativeAllocations ||
        !request->FirmwareMemoryRanges || !request->FirmwareMemoryRangeCount)
        return Rc95LdrInvalidParameter;
    reservationSet = *request->MemoryReservations;
    if (request->Profile->Firmware == Rc95LdrFirmwareBios) {
        int supplied = request->BiosFirmwareStateAddress ||
            request->BiosFirmwareStateSize || request->BiosFirmwareStateVersion ||
            request->BiosFirmwareStatePhysicalBase ||
            request->BiosFirmwareStateAllocationSize;
        if (supplied) {
            size_t ai;
            int found = 0;
            if (!request->BiosFirmwareStateAddress ||
                request->BiosFirmwareStateAddress > UINTPTR_MAX ||
                request->BiosFirmwareStateSize < 16u ||
                request->BiosFirmwareStateVersion != 1u ||
                !request->BiosFirmwareStatePhysicalBase ||
                !request->BiosFirmwareStateAllocationSize ||
                request->NativeAllocationCount > RC95LDR_MEMORYMAP_MAX_RESERVATIONS ||
                request->BiosFirmwareStateSize > request->BiosFirmwareStateAllocationSize ||
                (request->BiosFirmwareStatePhysicalBase & 0xfffu) ||
                (request->BiosFirmwareStateAllocationSize & 0xfffu) ||
                request->BiosFirmwareStatePhysicalBase >
                    UINT64_MAX - request->BiosFirmwareStateAllocationSize)
                return Rc95LdrInvalidParameter;
            for (ai = 0; ai < request->NativeAllocationCount; ++ai) {
                const RC95LDR_NATIVE_ALLOCATION *a = &request->NativeAllocations[ai];
                if (a->Kind == RC95LDR_ALLOC_BIOS_FIRMWARE_STATE &&
                    a->MemoryType == LoaderMemoryData &&
                    a->PhysicalBase == request->BiosFirmwareStatePhysicalBase &&
                    a->Length == request->BiosFirmwareStateAllocationSize)
                    found = 1;
            }
            if (!found) return Rc95LdrInvalidParameter;
        }
    } else if (request->BiosFirmwareStateAddress ||
               request->BiosFirmwareStateSize || request->BiosFirmwareStateVersion ||
               request->BiosFirmwareStatePhysicalBase ||
               request->BiosFirmwareStateAllocationSize) {
        return Rc95LdrInvalidParameter;
    }
    status = Rc95LdrRegisterNativeAllocations(modules,
        state.BaseCount + state.Count, request->NativeAllocations,
        request->NativeAllocationCount,
        request->Profile->Firmware == Rc95LdrFirmwareUefi,
        &reservationSet);
    if (status != Rc95LdrSuccess) return ReportNativePrepareFailure(request,result,"validating and reserving loader-owned physical allocations",status);
    /* Firmware owns the aperture; never free it as a loader allocation.
       Reserve the complete advertised surface, including scanline padding. */
    if (request->Profile->OsFamily==Rc95LdrOsRc95 && request->BootFramebuffer &&
        Rc95LdrBgfxValidateFramebuffer(request->BootFramebuffer)==Rc95LdrSuccess) {
        const RC95LDR_BGFX_FRAMEBUFFER *fb=request->BootFramebuffer;
        status=Rc95LdrReserveMmioAperture(&reservationSet,
            (uint64_t)(uintptr_t)fb->Base,fb->Size);
        if(status!=Rc95LdrSuccess)
            return ReportNativePrepareFailure(request,result,
                "reserving the firmware framebuffer aperture",status);
    }
    input=*request->BaseInput;
    if (request->RamdiskPhysicalBase || request->RamdiskAllocationSize ||
        request->RamdiskImageOffset || request->RamdiskImageLength) {
        size_t ai, OptionLength=0; int FoundRamdisk=0; int n;
        if ((request->WimImageIndex ?
             (request->Profile->OsFamily != Rc95LdrOsRc95 || request->RamdiskImageOffset) :
             (request->Profile->OsFamily!=Rc95LdrOsWindowsNtLegacy &&
              request->Profile->OsFamily!=Rc95LdrOsWindowsModern)) ||
            !request->RamdiskPhysicalBase || !request->RamdiskAllocationSize ||
            !request->RamdiskImageLength ||
            request->RamdiskPhysicalBase>UINT64_MAX-request->RamdiskAllocationSize ||
            request->RamdiskImageOffset>request->RamdiskAllocationSize ||
            request->RamdiskImageLength>request->RamdiskAllocationSize-request->RamdiskImageOffset ||
            (request->RamdiskPhysicalBase&0xfffu) ||
            (request->RamdiskAllocationSize&0xfffu) || !request->NativeAllocations ||
            request->NativeAllocationCount>RC95LDR_MEMORYMAP_MAX_RESERVATIONS)
            return Rc95LdrInvalidParameter;
        if (input.LoadOptions) {
            while (OptionLength<sizeof(RamdiskLoadOptions)-128u &&
                   input.LoadOptions[OptionLength]) ++OptionLength;
            if (OptionLength==sizeof(RamdiskLoadOptions)-128u)
                return Rc95LdrBufferTooSmall;
        }
        for (ai=0;ai<request->NativeAllocationCount;++ai) {
            const RC95LDR_NATIVE_ALLOCATION *A=&request->NativeAllocations[ai];
            if (A->Kind==RC95LDR_ALLOC_RAMDISK && A->MemoryType==LoaderXIPRom &&
                A->PhysicalBase==request->RamdiskPhysicalBase &&
                A->Length==request->RamdiskAllocationSize) FoundRamdisk=1;
        }
        if (!FoundRamdisk) return Rc95LdrInvalidParameter;
        if (Rc95LdrContainsOptionInsensitive(input.LoadOptions,OptionLength,
                "RDIMAGEOFFSET") ||
            Rc95LdrContainsOptionInsensitive(input.LoadOptions,OptionLength,
                "RDIMAGELENGTH"))
            return Rc95LdrCorruptData;
        n=snprintf(RamdiskLoadOptions,sizeof(RamdiskLoadOptions),
            "%.*s%sRDIMAGEOFFSET=%llu RDIMAGELENGTH=%llu",
            (int)OptionLength,input.LoadOptions?input.LoadOptions:"",
            OptionLength?" ":"",
            (unsigned long long)request->RamdiskImageOffset,
            (unsigned long long)request->RamdiskImageLength);
        if(n<0||(size_t)n>=sizeof(RamdiskLoadOptions))return Rc95LdrBufferTooSmall;
        if (request->WimImageIndex) {
            size_t Used = (size_t)n;
            n = snprintf(RamdiskLoadOptions + Used,
                sizeof(RamdiskLoadOptions) - Used,
                " RC95WIMBASE=%llu RC95WIMINDEX=%u",
                (unsigned long long)request->RamdiskPhysicalBase,
                request->WimImageIndex);
            if (n < 0 || (size_t)n >= sizeof(RamdiskLoadOptions) - Used)
                return Rc95LdrBufferTooSmall;
            /* Problem: the boot ARC path is virtual for WIM boots.
             * Why: preserve the original provider hint for diagnostics.
             * How: serialize separately, with strict token bounds. */
            if (request->WimSourceArcHint[0]) {
                size_t Ch = 0;
                Used += (size_t)n;
                while (Ch < sizeof(request->WimSourceArcHint) &&
                       request->WimSourceArcHint[Ch]) {
                    unsigned char C = (unsigned char)request->WimSourceArcHint[Ch++];
                    if (!((C >= 'a' && C <= 'z') || (C >= 'A' && C <= 'Z') ||
                          (C >= '0' && C <= '9') || C == '(' || C == ')'))
                        return Rc95LdrInvalidParameter;
                }
                if (Ch == sizeof(request->WimSourceArcHint) ||
                    Rc95LdrContainsOptionInsensitive(input.LoadOptions, OptionLength,
                        "RC95WIMSOURCEHINT"))
                    return Rc95LdrCorruptData;
                n = snprintf(RamdiskLoadOptions + Used,
                    sizeof(RamdiskLoadOptions) - Used,
                    " RC95WIMSOURCEHINT=%s", request->WimSourceArcHint);
                if (n < 0 || (size_t)n >= sizeof(RamdiskLoadOptions) - Used)
                    return Rc95LdrBufferTooSmall;
            }
            input.ArcHalDevice = "ramdisk(0)";
        }
        input.ArcBootDevice="ramdisk(0)";
        input.LoadOptions=RamdiskLoadOptions;
    }
    /* The previous generic extension pointer is not an ABI builder. */
    input.LoaderExtension=0;
    input.OsMajorVersion=request->Profile->OsMajorVersion;
    input.OsMinorVersion=request->Profile->OsMinorVersion;
    input.OsBuildNumber=request->Profile->OsBuildNumber;
    input.FirmwareIsUefi=request->Profile->Firmware==Rc95LdrFirmwareUefi;
    input.FirmwareSystemTable=request->FirmwareSystemTable;
    input.Modules=modules;input.ModuleCount=state.BaseCount+state.Count;
    input.RegistryBase=request->SystemHiveBytes;
    if(request->SystemHiveSize>UINT32_MAX)return Rc95LdrOutOfBounds;
    input.RegistryLength=(uint32_t)request->SystemHiveSize;
    memset(&loaderState,0,sizeof(loaderState));
    memset(&rc95LoaderState,0,sizeof(rc95LoaderState));
    memset(&metadata,0,sizeof(metadata));
    if(!request->MetadataInput)return Rc95LdrInvalidParameter;
    {uintptr_t mb=(uintptr_t)request->MetadataInput->Buffer,me,bb=(uintptr_t)request->LoaderBlockBuffer,be;
     if(!mb||request->MetadataInput->BufferSize>UINTPTR_MAX-mb||!bb||request->LoaderBlockCapacity>UINTPTR_MAX-bb)return Rc95LdrOutOfBounds;
     me=mb+request->MetadataInput->BufferSize;be=bb+request->LoaderBlockCapacity;
     if(mb<be&&bb<me)return Rc95LdrInvalidParameter;}
    if (request->BootGraphicsProgress)
        request->BootGraphicsProgress(request->BootGraphicsProgressContext);
    status=Rc95LdrBuildLoaderMetadata(request->MetadataInput,&metadata);
    if(status!=Rc95LdrSuccess)return ReportNativePrepareFailure(request,result,"building NLS and ARC disk metadata",status);
    input.NlsData=metadata.NlsData;input.ArcDiskInformation=metadata.ArcDiskInformation;
    if (request->Profile->OsFamily == Rc95LdrOsRc95) {
        RC95LDR_RC95_LOADERSTATE_INPUT rc95Input;
        uint32_t componentIndex;
        if (!request->Rc95LoaderStateInput ||
            !request->Rc95LoaderStateInput->PhysicalMemory ||
            result->PlatformInventory.ComponentCount > RC95LDR_CONFIG_COMPONENT_MAX)
            return Rc95LdrInvalidParameter;
        for (componentIndex = 0;
             componentIndex < result->PlatformInventory.ComponentCount;
             ++componentIndex) {
            const RC95LDR_CONFIG_COMPONENT_INPUT *source =
                &result->PlatformInventory.Components[componentIndex];
            rc95Components[componentIndex].Class = source->Class;
            rc95Components[componentIndex].Type = source->Type;
            rc95Components[componentIndex].Flags = source->Flags;
            rc95Components[componentIndex].Version = source->Version;
            rc95Components[componentIndex].Revision = source->Revision;
            rc95Components[componentIndex].Key = source->Key;
            rc95Components[componentIndex].AffinityMask = source->AffinityMask;
            rc95Components[componentIndex].Identifier = source->Identifier;
            rc95Components[componentIndex].ConfigurationData = source->ConfigurationData;
            rc95Components[componentIndex].ConfigurationDataLength = source->ConfigurationDataLength;
            rc95Components[componentIndex].ParentIndex = source->ParentIndex;
        }
        memset(&rc95Input, 0, sizeof(rc95Input));
        rc95Input.StructureSize = sizeof(rc95Input);
        rc95Input.Version = RC95LDR_RC95_LOADERSTATE_VERSION;
        rc95Input.Components = rc95Components;
        rc95Input.ComponentCount = result->PlatformInventory.ComponentCount;
        rc95Input.PhysicalMemory = request->Rc95LoaderStateInput->PhysicalMemory;
        status = Rc95LdrBuildRc95LoaderState(&rc95Input, &rc95LoaderState);
        if (status != Rc95LdrSuccess)
            return ReportNativePrepareFailure(request,result,
                "building the RC95-owned hardware configuration tree",status);
        configurationRoot = rc95LoaderState.ConfigurationRoot;
        if (!configurationRoot) {
            Rc95LdrReleaseRc95LoaderState(&rc95LoaderState);
            return Rc95LdrInvalidParameter;
        }
        status = Rc95LdrReserveMemoryRange(&reservationSet,
            rc95LoaderState.Allocation.PhysicalBase,
            rc95LoaderState.Allocation.PageCount * RC95LDR_PHYSMEM_PAGE_SIZE,
            LoaderMemoryData);
        if (status != Rc95LdrSuccess) {
            Rc95LdrReleaseRc95LoaderState(&rc95LoaderState);
            return ReportNativePrepareFailure(request,result,
                "reserving memory for the RC95 configuration tree",status);
        }
    } else if (request->Profile->OsFamily == Rc95LdrOsWindowsNtLegacy ||
               request->Profile->OsFamily == Rc95LdrOsWindowsModern) {
        RC95LDR_LOADERSTATE_INPUT stateInput;
        if (!request->LoaderStateInput) return Rc95LdrInvalidParameter;
        stateInput = *request->LoaderStateInput;
        stateInput.Components = result->PlatformInventory.Components;
        stateInput.ComponentCount = result->PlatformInventory.ComponentCount;
        if (!stateInput.PhysicalMemory) return Rc95LdrInvalidParameter;
        stateInput.NtVersion = SelectNtVersion(request->Profile);
        stateInput.OsMajorVersion = request->Profile->OsMajorVersion;
        stateInput.OsMinorVersion = request->Profile->OsMinorVersion;
        status = Rc95LdrBuildNtLoaderState(&stateInput, &loaderState);
        if (status != Rc95LdrSuccess)
            return ReportNativePrepareFailure(request,result,
                "building the Windows NT loader state and configuration tree",status);
        if (!loaderState.ConfigurationRoot) {
            Rc95LdrReleaseNtLoaderState(&loaderState);
            return Rc95LdrInvalidParameter;
        }
        status = Rc95LdrReserveMemoryRange(&reservationSet,
            loaderState.Allocation.PhysicalBase,
            loaderState.Allocation.PageCount * RC95LDR_PHYSMEM_PAGE_SIZE,
            LoaderMemoryData);
        if (status != Rc95LdrSuccess) {
            Rc95LdrReleaseNtLoaderState(&loaderState);
            return ReportNativePrepareFailure(request,result,
                "reserving memory for the NT configuration tree",status);
        }
        configurationRoot = loaderState.ConfigurationRoot;
    }
    input.ConfigurationRoot = (RC95LDR_NT_PTR)configurationRoot;
    if (request->BootGraphicsProgress)
        request->BootGraphicsProgress(request->BootGraphicsProgressContext);
    if (request->PhysicalMemoryLimit) {
        status = Rc95LdrBuildFinalMemoryMapBelow(request->FirmwareMemoryRanges,
            request->FirmwareMemoryRangeCount, reservationSet.Entries,
            reservationSet.Count, request->PhysicalMemoryLimit,
            &result->FinalMemoryMap);
    } else {
        status = Rc95LdrBuildFinalMemoryMap(request->FirmwareMemoryRanges,
            request->FirmwareMemoryRangeCount, reservationSet.Entries,
            reservationSet.Count, &result->FinalMemoryMap);
    }
    if (status != Rc95LdrSuccess) {
        Rc95LdrReleaseNtLoaderState(&loaderState);
        Rc95LdrReleaseRc95LoaderState(&rc95LoaderState);
        return ReportNativePrepareFailure(request,result,"constructing the final firmware and loader memory map",status);
    }
    input.MemoryRanges = (const RC95LDR_MEMORY_RANGE *)result->FinalMemoryMap.Ranges;
    input.MemoryRangeCount = result->FinalMemoryMap.RangeCount;
    if(request->Profile->OsFamily==Rc95LdrOsWindowsNtLegacy){
        input.NtVersion=SelectNtVersion(request->Profile);
        status=Rc95LdrBuildNtLegacyLoaderBlock(&input,request->LoaderBlockBuffer,
            request->LoaderBlockCapacity,&blockSize);
    }else if(request->Profile->OsFamily==Rc95LdrOsWindowsModern){
        input.NtVersion=SelectNtVersion(request->Profile);
        status=Rc95LdrBuildWindowsModernLoaderBlock(&input,request->LoaderBlockBuffer,
            request->LoaderBlockCapacity,&blockSize);
    } else {
        memset(&rc95BlockInput, 0, sizeof(rc95BlockInput));
        rc95BlockInput.StructureSize = sizeof(rc95BlockInput);
        rc95BlockInput.Version = RC95LDR_RC95_LOADER_INPUT_VERSION;
#if (defined(RC95_KERNEL_ABI_NTDDI) && (RC95_KERNEL_ABI_NTDDI & 0xffff0000u) == 0x06000000u) || \
    (!defined(RC95_KERNEL_ABI_NTDDI) && defined(REACTOS_TARGET_NTDDI) && \
     (REACTOS_TARGET_NTDDI & 0xffff0000u) == 0x06000000u)
        rc95BlockInput.PayloadVersion = Rc95LdrNtVersion6;
#endif
        rc95BlockInput.OsMajorVersion = input.OsMajorVersion;
        rc95BlockInput.OsMinorVersion = input.OsMinorVersion;
        rc95BlockInput.OsBuildNumber = input.OsBuildNumber;
        rc95BlockInput.Architecture = (uint32_t)input.Architecture;
        rc95BlockInput.MachineType = input.MachineType;
        rc95BlockInput.FirmwareIsUefi = input.FirmwareIsUefi;
        rc95BlockInput.FirmwareVersion = input.FirmwareVersion;
        rc95BlockInput.FirmwareSystemTable = input.FirmwareSystemTable;
        rc95BlockInput.FirmwareServices = input.VirtualEfiRuntimeServices;
        rc95BlockInput.FirmwareMap = input.FirmwareMapAddress;
        rc95BlockInput.FirmwareMapSize = input.FirmwareMapSize;
        rc95BlockInput.FirmwareMapDescriptorSize = input.FirmwareMapDescriptorSize;
        rc95BlockInput.RegistryLength = input.RegistryLength;
        rc95BlockInput.SystemHiveAllocationSize =
            request->SystemHiveAllocationSize;
        rc95BlockInput.SystemHive = input.RegistryBase;
        rc95BlockInput.ModuleCount = input.ModuleCount;
        rc95BlockInput.Modules = input.Modules;
        rc95BlockInput.MemoryRangeCount = input.MemoryRangeCount;
        rc95BlockInput.MemoryRanges = input.MemoryRanges;
        rc95BlockInput.BootDevice = input.ArcBootDevice;
        rc95BlockInput.HalDevice = input.ArcHalDevice;
        rc95BlockInput.SystemRoot = input.NtBootPath;
        rc95BlockInput.LoadOptions = input.LoadOptions;
        rc95BlockInput.NtHalPath = input.NtHalPath;
        rc95BlockInput.ConfigurationRoot = (uint64_t)input.ConfigurationRoot;
        rc95BlockInput.ConfigurationRootBase =
            (uint64_t)(uintptr_t)rc95LoaderState.Allocation.WritableMapping;
        rc95BlockInput.NlsData = (uint64_t)input.NlsData;
        rc95BlockInput.ArcDiskInformation = (uint64_t)input.ArcDiskInformation;
        rc95BlockInput.ConfigurationRootSize = rc95LoaderState.BytesUsed;
        rc95BlockInput.NlsDataSize = metadata.NlsDataSize;
        rc95BlockInput.ArcDiskInformationSize =
            metadata.ArcDiskInformationSize;
        rc95BlockInput.NlsAnsiDataSize =
            request->MetadataInput->Nls.AnsiSize;
        rc95BlockInput.NlsOemDataSize =
            request->MetadataInput->Nls.OemSize;
        rc95BlockInput.NlsUnicodeDataSize =
            request->MetadataInput->Nls.UnicodeSize;
        if (rc95BlockInput.PayloadVersion == Rc95LdrNtVersion6) {
            const RC95LDR_PLATFORM_INVENTORY_RESULT *inventory = &result->PlatformInventory;
            const RC95LDR_PLATFORM_INVENTORY_INPUT *firmware = request->PlatformInventoryInput;
            uint64_t endMilliseconds;
            memcpy(rc95BlockInput.BootIdentifier, request->BootIdentifier, 16);
            if (driverDatabaseSize) {
                rc95BlockInput.DriverDatabase = result->DriverDatabaseScratch;
                rc95BlockInput.DriverDatabaseSize = (uint32_t)driverDatabaseSize;
            }
            if (request->StartTimeValid && request->QueryMonotonicMilliseconds &&
                request->QueryMonotonicMilliseconds(request->MonotonicClockContext,
                    &endMilliseconds) == Rc95LdrSuccess &&
                endMilliseconds >= request->StartMilliseconds &&
                endMilliseconds <= UINT64_MAX / 10000u) {
                performance.StartTime = request->StartMilliseconds * 10000u;
                performance.EndTime = endMilliseconds * 10000u;
                rc95BlockInput.Performance = &performance;
            }
            if (!rc95BlockInput.FirmwareIsUefi) {
                const uint8_t *ports = firmware->MapPhysical(firmware->FirmwareContext, 0x400u, 8);
                if (Rc95BuildBiosHeadless(input.LoadOptions, ports, &headless))
                    rc95BlockInput.Headless = &headless;
            }

            rc95BlockInput.AcpiRootSize = inventory->AcpiRootSize;
            if (inventory->AcpiRootSize)
                rc95BlockInput.AcpiRoot = firmware->MapPhysical(firmware->FirmwareContext,
                    inventory->AcpiRootPhysicalAddress, inventory->AcpiRootSize);
            /* The SDK's Vista EPS has a 16-bit table length. Keep larger
               SMBIOS 3.x inventories in the ARC tree instead of truncating. */
            if (inventory->Smbios.UsedTableLength <= RC95LDR_NT6_SMBIOS_MAX &&
                inventory->Smbios.UsedTableLength) {
                rc95BlockInput.SmbiosTableSize = inventory->Smbios.UsedTableLength;
                rc95BlockInput.SmbiosTable = firmware->MapPhysical(firmware->FirmwareContext,
                    inventory->Smbios.TableAddress, inventory->Smbios.UsedTableLength);
                rc95BlockInput.SmbiosMajor = inventory->Smbios.MajorVersion;
                rc95BlockInput.SmbiosMinor = inventory->Smbios.MinorVersion;
            }
        }
        status = Rc95LdrBuildRc95NativeLoaderBlock(&rc95BlockInput,
            request->LoaderBlockBuffer, request->LoaderBlockCapacity, &blockSize);
    }
    if(status!=Rc95LdrSuccess){Rc95LdrReleaseNtLoaderState(&loaderState);Rc95LdrReleaseRc95LoaderState(&rc95LoaderState);return ReportNativePrepareFailure(request,result,"building the selected profile loader block",status);}
    /* Publish a typed handoff contract now, but do not transfer control.
       The architecture transition remains blocked until every requirement
       (including extension/configuration/NLS/stack/page tables) is complete. */
    memset(&handoff,0,sizeof(handoff));
    handoff.Signature=RC95LDR_HANDOFF_SIGNATURE;
    handoff.StructureSize=sizeof(handoff);
    handoff.Version=RC95LDR_HANDOFF_VERSION;
    handoff.OsFamily=request->Profile->OsFamily;
    handoff.Firmware=request->Profile->Firmware;
    handoff.Architecture=input.Architecture;
    handoff.MachineType=input.MachineType;
    handoff.OsMajorVersion=request->Profile->OsMajorVersion;
    handoff.OsMinorVersion=request->Profile->OsMinorVersion;
    handoff.KernelEntry=kernelModule->EntryPoint;
    handoff.KernelBase=kernelModule->ImageBase;
    handoff.KernelSize=kernelModule->ImageSize;
    handoff.HalBase=halModule->ImageBase;
    handoff.LoaderBlockAddress=(uint64_t)(uintptr_t)request->LoaderBlockBuffer;
    handoff.LoaderBlockSize=(uint32_t)blockSize;
    handoff.MemoryRangeCount=input.MemoryRangeCount;
    handoff.FirmwareSystemTable=request->FirmwareSystemTable;
    handoff.FirmwareRuntimeServices=input.VirtualEfiRuntimeServices;
    handoff.FirmwareMemoryMap=input.FirmwareMapAddress;
    handoff.FirmwareMemoryMapSize=input.FirmwareMapSize;
    handoff.FirmwareMemoryMapDescriptorSize=input.FirmwareMapDescriptorSize;
    handoff.RequiredRequirements = (request->Profile->OsFamily == Rc95LdrOsRc95) ?
        RC95LDR_HANDOFF_RC95_REQUIRED : RC95LDR_HANDOFF_REQUIRED;
    if(input.Architecture==Rc95LdrNtArchPowerPc||input.Architecture==Rc95LdrNtArchArm)
        handoff.RequiredRequirements&=~RC95LDR_HANDOFF_PROCESSOR_CONTROL;
    if(request->Profile->OsFamily==Rc95LdrOsWindowsNtLegacy &&
       request->Profile->OsMajorVersion==4)
        handoff.RequiredRequirements&=~RC95LDR_HANDOFF_LOADER_EXTENSION;
    if (request->RamdiskPhysicalBase) {
        handoff.RamdiskPhysicalBase=request->RamdiskPhysicalBase;
        handoff.RamdiskAllocationSize=request->RamdiskAllocationSize;
        handoff.RamdiskImageOffset=request->RamdiskImageOffset;
        handoff.RamdiskImageLength=request->RamdiskImageLength;
    }
    handoff.CompletedRequirements=RC95LDR_HANDOFF_KERNEL_MAPPED |
        RC95LDR_HANDOFF_HAL_MAPPED | RC95LDR_HANDOFF_SYSTEM_HIVE |
        RC95LDR_HANDOFF_BOOT_DRIVERS | RC95LDR_HANDOFF_LOADER_BLOCK;
    if(input.MemoryRangeCount)handoff.CompletedRequirements|=RC95LDR_HANDOFF_MEMORY_MAP;
    if (request->RamdiskPhysicalBase)
        handoff.CompletedRequirements|=RC95LDR_HANDOFF_RAMDISK;
    if(input.ConfigurationRoot) {
        handoff.ConfigurationRoot=input.ConfigurationRoot;
        handoff.CompletedRequirements|=RC95LDR_HANDOFF_CONFIGURATION_TREE;
    }
    if(input.NlsData){handoff.NlsData=input.NlsData;handoff.CompletedRequirements|=RC95LDR_HANDOFF_NLS;}
    if(input.ArcDiskInformation){handoff.ArcDiskInformation=input.ArcDiskInformation;handoff.CompletedRequirements|=RC95LDR_HANDOFF_ARC_DISK_INFO;}
    /* No temporary extension prefix is fabricated. Non-NT4 handoff remains
       incomplete until the exact target-generation extension ABI is built. */
    if (request->Profile->OsFamily == Rc95LdrOsRc95 &&
        !request->ArchitectureHandoffInput) {
        Rc95LdrReleaseNtLoaderState(&loaderState);
            Rc95LdrReleaseRc95LoaderState(&rc95LoaderState);
        return ReportNativePrepareFailure(request, result,
            "requiring RC95-owned stack, page tables, CPU state and register frame",
            Rc95LdrUnsupported);
    }
    if (request->ArchitectureHandoffInput) {
        const RC95LDR_ARCH_HANDOFF_INPUT *arch =
            request->ArchitectureHandoffInput;
        /* The frame must enter the exact PE-mapped kernel and receive the
         * exact loader block just built above. A platform may not substitute
         * a stale entry point or a different loader-block pointer. */
        if (arch->StructureSize < sizeof(*arch) ||
            arch->Version != RC95LDR_ARCH_HANDOFF_INPUT_VERSION ||
            arch->Architecture != input.Architecture ||
            arch->KernelEntry != kernelModule->EntryPoint ||
            arch->LoaderBlockArgument !=
                (uint64_t)(uintptr_t)request->LoaderBlockBuffer) {
            Rc95LdrReleaseNtLoaderState(&loaderState);
            Rc95LdrReleaseRc95LoaderState(&rc95LoaderState);
            return ReportNativePrepareFailure(request, result,
                "binding the architecture register frame to the mapped kernel and native loader block",
                Rc95LdrInvalidImage);
        }
        status = Rc95LdrPrepareArchitectureHandoff(arch, &handoff);
        if (status != Rc95LdrSuccess) {
            Rc95LdrReleaseNtLoaderState(&loaderState);
            Rc95LdrReleaseRc95LoaderState(&rc95LoaderState);
            return ReportNativePrepareFailure(request, result,
                "preparing architecture-specific processor and firmware state",
                status);
        }
    }
    if(request->Profile->Firmware==Rc95LdrFirmwareUefi && request->FirmwareSystemTable &&
       input.VirtualEfiRuntimeServices && input.FirmwareMapAddress && input.FirmwareMapSize &&
       input.FirmwareMapDescriptorSize && input.FirmwareMapSize%input.FirmwareMapDescriptorSize==0)
        handoff.CompletedRequirements|=RC95LDR_HANDOFF_FIRMWARE_STATE;
    if (request->Profile->Firmware == Rc95LdrFirmwareBios &&
        request->BiosFirmwareStateAddress) {
        handoff.BiosFirmwareStateAddress = request->BiosFirmwareStateAddress;
        handoff.BiosFirmwareStateSize = request->BiosFirmwareStateSize;
        handoff.BiosFirmwareStateVersion = request->BiosFirmwareStateVersion;
        handoff.CompletedRequirements |= RC95LDR_HANDOFF_FIRMWARE_STATE;
    }
    if (request->BootGraphicsProgress)
        request->BootGraphicsProgress(request->BootGraphicsProgressContext);
    status=Rc95LdrValidateKernelHandoff(&handoff);
    if(status!=Rc95LdrSuccess&&status!=Rc95LdrUnsupported){Rc95LdrReleaseNtLoaderState(&loaderState);Rc95LdrReleaseRc95LoaderState(&rc95LoaderState);return ReportNativePrepareFailure(request,result,"validating the final kernel handoff contract",status);}
    /* Problem: a partial RC95 preparation is not a bootable transaction.
     * Why: publishing reservations on an unsupported handoff makes the
     * caller observe success despite missing mandatory kernel state.
     * How: release the unpublished state and report the missing contract
     * before committing reservations. Keep legacy ABI inspection behavior.
     */
    if (status == Rc95LdrUnsupported &&
        request->Profile->OsFamily == Rc95LdrOsRc95)
    {
        Rc95LdrReleaseRc95LoaderState(&rc95LoaderState);
        result->LoaderBlock = NULL;
        result->LoaderBlockSize = 0;
        result->HandoffReady = 0;
        return ReportNativePrepareFailure(request, result,
            "completing mandatory RC95 kernel handoff requirements", status);
    }
    /* Problem: early publication exposes released loader-state pointers.
     * Why: architecture and firmware validation can still fail.
     * How: transfer ownership only after the final validation gate.
     */
    /* Do not publish a handoff whose admission ledger is inconsistent. */
    if (!result->TransactionId ||
        result->OwnershipCount != state.Count - bootResourceAdded) {
        Rc95LdrReleaseNtLoaderState(&loaderState);
        Rc95LdrReleaseRc95LoaderState(&rc95LoaderState);
        return ReportNativePrepareFailure(request,result,
            "validating transaction ownership count",Rc95LdrCorruptData);
    }
    {
        uint32_t index;
        for (index = 0; index < result->OwnershipCount; ++index) {
            const RC95LDR_PREPARE_OWNERSHIP *record = &result->Ownership[index];
            const RC95LDR_LOADED_MODULE *module = &modules[state.BaseCount + index];
            if (record->TransactionId != result->TransactionId ||
                record->AllocationId != (uint64_t)index + 1u ||
                record->PhysicalBase != module->PhysicalBase ||
                record->PhysicalSize != module->PhysicalSize ||
                record->VirtualBase != module->ImageBase ||
                record->ImageSize != module->ImageSize ||
                !request->AttestDriverAllocation ||
                request->AttestDriverAllocation(request->DriverLoadContext,
                    record->TransactionId, record->AllocationId,
                    record->VirtualBase, record->PhysicalBase,
                    record->ImageSize, record->PhysicalSize) != Rc95LdrSuccess) {
                Rc95LdrReleaseNtLoaderState(&loaderState);
                Rc95LdrReleaseRc95LoaderState(&rc95LoaderState);
                return ReportNativePrepareFailure(request,result,
                    "validating transaction ownership extents",Rc95LdrCorruptData);
            }
        }
    }
    if (request->FinalizePageTables) {
        status = request->FinalizePageTables(request->FinalizePageTablesContext,
            request, modules, state.BaseCount + state.Count,
            rc95LoaderState.Allocation.PhysicalBase,
            rc95LoaderState.Allocation.PageCount * RC95LDR_PHYSMEM_PAGE_SIZE);
        if (status != Rc95LdrSuccess) {
            Rc95LdrReleaseNtLoaderState(&loaderState);
            Rc95LdrReleaseRc95LoaderState(&rc95LoaderState);
            return ReportNativePrepareFailure(request,result,
                "finalizing kernel page tables with all admitted boot modules",status);
        }
    }
    result->LoaderBlock=request->LoaderBlockBuffer;
    result->LoaderBlockSize=blockSize;
    result->LoadedBootDriverCount=state.Count-bootResourceAdded;
    if (request->Profile->OsFamily == Rc95LdrOsRc95)
        result->Rc95LoaderState = rc95LoaderState;
    else
        result->LoaderState = loaderState;
    result->Metadata=metadata;
    *request->MemoryReservations = reservationSet;
    result->Handoff=handoff;
    result->HandoffReady=(status==Rc95LdrSuccess)?1u:0u;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS Rc95LdrPrepareNativeLoaderBlock(
    const RC95LDR_NATIVE_PREPARE_REQUEST *request,
    RC95LDR_NATIVE_PREPARE_RESULT *result)
{
    int driverTransactionStarted = 0;
    RC95LDR_STATUS status=PrepareNativeLoaderBlockInternal(request,result,
        &driverTransactionStarted);
    if(status!=Rc95LdrSuccess && result) {
        char error[sizeof(result->ErrorMessage)];
        memcpy(error,result->ErrorMessage,sizeof(error));
        Rc95LdrReleaseNativePrepareResult(result);
        if(driverTransactionStarted && request && request->StructureSize>=sizeof(*request) &&
           request->Version==RC95LDR_NATIVE_PREPARE_VERSION &&
           request->RollbackBootDrivers) {
            RC95LDR_STATUS CleanupStatus = request->RollbackBootDrivers(request->DriverLoadContext);
            if (CleanupStatus != Rc95LdrSuccess) status = CleanupStatus;
        }
        memset(result,0,sizeof(*result));
        result->StructureSize=sizeof(*result);
        result->Version=RC95LDR_NATIVE_PREPARE_VERSION;
        memcpy(result->ErrorMessage,error,sizeof(error));
    }
    return status;
}

void Rc95LdrReleaseNativePrepareResult(RC95LDR_NATIVE_PREPARE_RESULT *result)
{
    if(!result)return;
    ReleaseProfileLoaderState(result);
    result->HandoffReady=0;
    memset(&result->Handoff,0,sizeof(result->Handoff));
    memset(&result->Metadata,0,sizeof(result->Metadata));
    memset(&result->FinalMemoryMap,0,sizeof(result->FinalMemoryMap));
    result->TransactionId=0;
    result->OwnershipCount=0;
    memset(result->Ownership,0,sizeof(result->Ownership));
    result->LoadedBootDriverCount=0;
    result->LoadedBootResource=0;
    result->LoaderBlock=NULL;
    result->LoaderBlockSize=0;
    memset(result->DriverRegistryPaths,0,sizeof(result->DriverRegistryPaths));
}



