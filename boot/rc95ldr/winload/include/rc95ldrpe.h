/*
 * PROJECT:    RC95LDR
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Portable PE image loading and validation interfaces
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef _RC95LDR_PE_H_
#define _RC95LDR_PE_H_
#include "rc95ldr.h"
#ifdef __cplusplus
extern "C" {
#endif
#define RC95LDR_PE_MACHINE_I386 0x014cu
#define RC95LDR_PE_MACHINE_AMD64 0x8664u
#define RC95LDR_PE_DIRECTORY_BASERELOC 5u
#define RC95LDR_PE_DIRECTORY_IMPORT 1u
#define RC95LDR_PE_MAX_SECTIONS 96u
#define RC95LDR_PE_SCN_MEM_EXECUTE 0x20000000u
#define RC95LDR_PE_SCN_MEM_READ    0x40000000u
#define RC95LDR_PE_SCN_MEM_WRITE   0x80000000u
typedef struct _RC95LDR_PE_SECTION_INFO {
    uint32_t VirtualAddress;
    uint32_t VirtualSize;
    uint32_t MappedSize; /* max(VirtualSize, SizeOfRawData), as mapped by PE */
    uint32_t Characteristics;
} RC95LDR_PE_SECTION_INFO;
typedef enum _RC95LDR_PE_FORMAT { Rc95LdrPe32=1, Rc95LdrPe32Plus=2 } RC95LDR_PE_FORMAT;
typedef struct _RC95LDR_PE_INFO {
    RC95LDR_PE_FORMAT Format;
    uint16_t Machine, SectionCount, Characteristics;
    uint32_t EntryPointRva, SizeOfImage, SizeOfHeaders, SectionAlignment, FileAlignment;
    uint64_t PreferredImageBase;
    RC95LDR_PE_SECTION_INFO Sections[RC95LDR_PE_MAX_SECTIONS];
    uint32_t RelocationRva, RelocationSize, ImportRva, ImportSize;
    uint32_t ResourceRva, ResourceSize;
} RC95LDR_PE_INFO;
RC95LDR_STATUS Rc95LdrPeValidate(const void *FileData, size_t FileSize,
    uint16_t ExpectedMachine, RC95LDR_PE_INFO *Info);
/* Resource-only DLLs have no executable entry point and must have no imports. */
RC95LDR_STATUS Rc95LdrPeValidateResource(const void *FileData, size_t FileSize,
    uint16_t ExpectedMachine, RC95LDR_PE_INFO *Info);
/* A resolver must enforce the target OS's module/dependency policy and
   return an address belonging to a validated, loaded dependency image. */
typedef RC95LDR_STATUS (*RC95LDR_PE_IMPORT_RESOLVER)(
    void *Context, const char *ModuleName, const char *SymbolName,
    uint16_t Ordinal, int ByOrdinal, uint64_t *ResolvedAddress);
/* MapEx binds imports only through the caller's explicit resolver. A missing
   resolver, unresolved symbol, or out-of-range address fails closed. */
RC95LDR_STATUS Rc95LdrPeMapEx(const void *FileData, size_t FileSize,
    const RC95LDR_PE_INFO *Info, void *ImageBuffer, size_t ImageBufferSize,
    uint64_t DestinationBase, RC95LDR_PE_IMPORT_RESOLVER Resolver,
    void *ResolverContext);
/* Only the native boot transaction may stage imports. It must bind them
   successfully before publishing the image to the kernel. */
RC95LDR_STATUS Rc95LdrPeMapDeferredLibraryImports(const void *, size_t,
    const RC95LDR_PE_INFO *, void *, size_t, uint64_t);
RC95LDR_STATUS Rc95LdrPeMapDeferredImports(const void *, size_t,
    const RC95LDR_PE_INFO *, void *, size_t, uint64_t);
RC95LDR_STATUS Rc95LdrPeResolveMappedImports(void *, size_t,
    RC95LDR_PE_IMPORT_RESOLVER, void *);
/* Visit unbound import thunks without writing the IAT. Visitor addresses are ignored. */
RC95LDR_STATUS Rc95LdrPeVisitMappedImports(void *, size_t,
    RC95LDR_PE_IMPORT_RESOLVER, void *);
/* Resolve and validate every address without changing import slots. */
RC95LDR_STATUS Rc95LdrPePreflightMappedImports(void *, size_t,
    RC95LDR_PE_IMPORT_RESOLVER, void *);
RC95LDR_STATUS Rc95LdrPeCheckMappedNativeImage(const void *, size_t,
    uint16_t Machine, uint32_t ProductNtddi);
/* A forwarder is a bounded string borrowed from the mapped export directory;
 * Address remains zero. Callers must resolve it through admitted modules. */
RC95LDR_STATUS Rc95LdrPeFindMappedExportEx(const void *Image, size_t ImageSize,
    uint64_t VirtualBase, const char *Name, uint16_t Ordinal, int ByOrdinal,
    uint64_t *Address, const char **Forwarder);
RC95LDR_STATUS Rc95LdrPeFindMappedExport(const void *, size_t, uint64_t,
    const char *, uint16_t, int, uint64_t *);
/* Inspect an RC95-private kernel data export in a validated mapped image.
 * NotFound means the image predates the contract; Unsupported means a
 * well-formed contract is incompatible with the selected loader. A zero
 * ExpectedProductNtddi skips only the product-generation comparison. */
RC95LDR_STATUS Rc95LdrPeCheckRc95KernelContract(const void *Image,
    const RC95LDR_PE_INFO *Info, uint64_t VirtualBase,
    uint32_t ExpectedProductNtddi, uint32_t ExpectedPagingMode);
/* Validate the HAL's distinct contract using bounded mapped headers. */
RC95LDR_STATUS Rc95LdrPeCheckRc95HalContract(const void *Image, size_t ImageSize,
    uint64_t VirtualBase, uint16_t ExpectedMachine, uint32_t ExpectedProductNtddi,
    uint32_t ExpectedPagingMode);
/* Executable support DLLs may omit their entry point but must be PE DLLs
   with mapped executable sections; imports still require a resolver. */
RC95LDR_STATUS Rc95LdrPeValidateLibrary(const void *, size_t, uint16_t,
    RC95LDR_PE_INFO *);
RC95LDR_STATUS Rc95LdrPeMapLibrary(const void *, size_t,
    const RC95LDR_PE_INFO *, void *, size_t, uint64_t,
    RC95LDR_PE_IMPORT_RESOLVER, void *);
RC95LDR_STATUS Rc95LdrPeMappedImportsModule(const void *, size_t,
    const char *, int *);
/* Legacy no-resolver entry point rejects images that contain imports. */
RC95LDR_STATUS Rc95LdrPeMap(const void *FileData, size_t FileSize,
    const RC95LDR_PE_INFO *Info, void *ImageBuffer, size_t ImageBufferSize,
    uint64_t DestinationBase);
RC95LDR_STATUS Rc95LdrPeMapResource(const void *FileData, size_t FileSize,
    const RC95LDR_PE_INFO *Info, void *ImageBuffer, size_t ImageBufferSize,
    uint64_t DestinationBase);
#ifdef __cplusplus
}
#endif
#endif

