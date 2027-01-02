/*
 * RC95-OS bootres resource access. BMPs are named RCDATA entries.
 */
#include <ntoskrnl.h>
#include "../include/bgfx_bitmap.h"

#define BGFX_BOOTRES_TYPE MAKEINTRESOURCE(10)

static PLDR_DATA_TABLE_ENTRY BgfxFindBootResModule(VOID)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"bootres.dll");
    PLIST_ENTRY Head, Link;
    if (!KeLoaderBlock) return NULL;
    Head = &KeLoaderBlock->LoadOrderListHead;
    for (Link = Head->Flink; Link != Head; Link = Link->Flink)
    {
        PLDR_DATA_TABLE_ENTRY Entry =
            CONTAINING_RECORD(Link, LDR_DATA_TABLE_ENTRY, InLoadOrderLinks);
        if (RtlEqualUnicodeString(&Entry->BaseDllName, &Name, TRUE))
            return Entry;
    }
    return NULL;
}

NTSTATUS NTAPI
BgfxLoadBitmapResource(PCWSTR ResourceName, PBGFX_BITMAP Bitmap)
{
    UNICODE_STRING Name;
    LDR_RESOURCE_INFO Info;
    PIMAGE_RESOURCE_DATA_ENTRY Entry;
    PLDR_DATA_TABLE_ENTRY Module;
    PVOID Data;
    ULONG DataSize;
    NTSTATUS Status;

    if (!Bitmap) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(Bitmap, sizeof(*Bitmap));
    if (!ResourceName) return STATUS_INVALID_PARAMETER;
    Module = BgfxFindBootResModule();
    if (!Module || !Module->DllBase || !Module->SizeOfImage)
        return STATUS_RESOURCE_DATA_NOT_FOUND;
    RtlInitUnicodeString(&Name, ResourceName);
    Info.Type = (ULONG_PTR)BGFX_BOOTRES_TYPE;
    Info.Name = (ULONG_PTR)&Name;
    Info.Language = MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL);
    Status = LdrFindResource_U(Module->DllBase, &Info, RESOURCE_DATA_LEVEL, &Entry);
    if (!NT_SUCCESS(Status)) return Status;
    Status = LdrAccessResource(Module->DllBase, Entry, &Data, &DataSize);
    if (!NT_SUCCESS(Status)) return Status;
    if (!Data || !DataSize || DataSize > Module->SizeOfImage ||
        (ULONG_PTR)Data < (ULONG_PTR)Module->DllBase ||
        (ULONG_PTR)Data - (ULONG_PTR)Module->DllBase >
            Module->SizeOfImage - DataSize)
        return STATUS_INVALID_IMAGE_FORMAT;
    return BgfxDecodeBmp((const UCHAR *)Data, DataSize, Bitmap);
}
