/*
 * assembly parser
 *
 * Copyright 2008 James Hawkins
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdarg.h>
#include <stdio.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "winver.h"
#include "bcrypt.h"
#include "dbghelp.h"
#include "ole2.h"
#include "fusion.h"
#include "corhdr.h"

#include "fusionpriv.h"
#include "wine/debug.h"

#define TableFromToken(tk) (TypeFromToken(tk) >> 24)
#define TokenFromTable(idx) (idx << 24)

#define MAX_CLR_TABLES  64

#define MD_STRINGS_BIT 0x1
#define MD_GUIDS_BIT   0x2
#define MD_BLOBS_BIT   0x4

typedef struct tagCLRTABLE
{
    INT rows;
    DWORD offset;
} CLRTABLE;

struct tagASSEMBLY
{
    LPWSTR path;

    HANDLE hfile;
    HANDLE hmap;
    BYTE *data;
    DWORD file_size;
    DWORD strings_size, blobs_size;

    IMAGE_NT_HEADERS *nthdr;
    IMAGE_COR20_HEADER *corhdr;

    METADATAHDR *metadatahdr;

    METADATATABLESHDR *tableshdr;
    DWORD numtables;
    DWORD *numrows;
    CLRTABLE tables[MAX_CLR_TABLES];

    DWORD stringsz;
    DWORD guidsz;
    DWORD blobsz;

    BYTE *strings;
    BYTE *blobs;
};

/* PE and CLR offsets are untrusted file data, not virtual addresses. */
static BOOL fusion_range(DWORD size, DWORD offset, DWORD length)
{
    return offset <= size && length <= size - offset;
}

static BOOL rva_to_offset(const ASSEMBLY *assembly, DWORD rva, DWORD size, DWORD *offset)
{
    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(assembly->nthdr);
    WORD i;

    for (i = 0; i < assembly->nthdr->FileHeader.NumberOfSections; ++i)
    {
        DWORD delta;
        if (rva < section[i].VirtualAddress) continue;
        delta = rva - section[i].VirtualAddress;
        if (!fusion_range(section[i].SizeOfRawData, delta, size) ||
            !fusion_range(assembly->file_size, section[i].PointerToRawData, delta))
            continue;
        *offset = section[i].PointerToRawData + delta;
        return fusion_range(assembly->file_size, *offset, size);
    }
    return FALSE;
}

static BYTE *GetData(BYTE *data, DWORD available, ULONG *length)
{
    DWORD header, value;
    *length = 0;
    if (!available) return NULL;
    if (!(data[0] & 0x80))
    {
        header = 1;
        value = data[0];
    }
    else if ((data[0] & 0xc0) == 0x80 && available >= 2)
    {
        header = 2;
        value = ((DWORD)(data[0] & 0x3f) << 8) | data[1];
    }
    else if ((data[0] & 0xe0) == 0xc0 && available >= 4)
    {
        header = 4;
        value = ((DWORD)(data[0] & 0x1f) << 24) | ((DWORD)data[1] << 16) |
                ((DWORD)data[2] << 8) | data[3];
    }
    else return NULL;
    if (!fusion_range(available, header, value)) return NULL;
    *length = value;
    return data + header;
}

static VOID *assembly_data_offset(ASSEMBLY *assembly, ULONG offset)
{
    if (offset >= assembly->file_size) return NULL;
    return assembly->data + offset;
}

#define MAX_TABLES_WORD 0xFFFF
#define MAX_TABLES_1BIT_ENCODE 32767
#define MAX_TABLES_2BIT_ENCODE 16383
#define MAX_TABLES_3BIT_ENCODE 8191
#define MAX_TABLES_5BIT_ENCODE 2047

static inline ULONG get_table_size(const ASSEMBLY *assembly, DWORD index)
{
    DWORD size;
    INT tables;

    switch (TokenFromTable(index))
    {
        case mdtModule:
        {
            size = sizeof(MODULETABLE) + (assembly->stringsz - sizeof(WORD)) +
                   3 * (assembly->guidsz - sizeof(WORD));
            break;
        }
        case mdtTypeRef:
        {
            size = sizeof(TYPEREFTABLE) + 2 * (assembly->stringsz - sizeof(WORD));

            /* ResolutionScope:ResolutionScope */
            tables = max(assembly->tables[TableFromToken(mdtModule)].rows,
                         assembly->tables[TableFromToken(mdtModuleRef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtAssemblyRef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtTypeRef)].rows);
            size += (tables > MAX_TABLES_2BIT_ENCODE) ? sizeof(WORD) : 0;
            break;
        }
        case mdtTypeDef:
        {
            size = sizeof(TYPEDEFTABLE) + 2 * (assembly->stringsz - sizeof(WORD));

            /* Extends:TypeDefOrRef */
            tables = max(assembly->tables[TableFromToken(mdtTypeDef)].rows,
                         assembly->tables[TableFromToken(mdtTypeRef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtTypeSpec)].rows);
            size += (tables > MAX_TABLES_2BIT_ENCODE) ? sizeof(WORD) : 0;

            size += (assembly->tables[TableFromToken(mdtFieldDef)].rows >
                     MAX_TABLES_WORD) ? sizeof(WORD) : 0;
            size += (assembly->tables[TableFromToken(mdtMethodDef)].rows >
                     MAX_TABLES_WORD) ? sizeof(WORD) : 0;
            break;
        }
        case mdtFieldDef:
        {
            size = sizeof(FIELDTABLE) + (assembly->stringsz - sizeof(WORD)) +
                   (assembly->blobsz - sizeof(WORD));
            break;
        }
        case mdtMethodDef:
        {
            size = sizeof(METHODDEFTABLE) + (assembly->stringsz - sizeof(WORD)) +
                   (assembly->blobsz - sizeof(WORD));

            size += (assembly->tables[TableFromToken(mdtParamDef)].rows >
                     MAX_TABLES_WORD) ? sizeof(WORD) : 0;
            break;
        }
        case mdtParamDef:
        {
            size = sizeof(PARAMTABLE) + (assembly->stringsz - sizeof(WORD));
            break;
        }
        case mdtInterfaceImpl:
        {
            size = sizeof(INTERFACEIMPLTABLE);

            /* Interface:TypeDefOrRef */
            tables = max(assembly->tables[TableFromToken(mdtTypeDef)].rows,
                         assembly->tables[TableFromToken(mdtTypeRef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtTypeSpec)].rows);
            size += (tables > MAX_TABLES_2BIT_ENCODE) ? sizeof(WORD) : 0;
            break;
        }
        case mdtMemberRef:
        {
            size = sizeof(MEMBERREFTABLE) + (assembly->stringsz - sizeof(WORD)) +
                   (assembly->blobsz - sizeof(WORD));

            /* Class:MemberRefParent */
            tables = max(assembly->tables[TableFromToken(mdtTypeRef)].rows,
                         assembly->tables[TableFromToken(mdtModuleRef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtMethodDef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtTypeSpec)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtTypeDef)].rows);
            size += (tables > MAX_TABLES_3BIT_ENCODE) ? sizeof(WORD) : 0;
            break;
        }
        case 0x0B000000: /* FIXME */
        {
            size = sizeof(CONSTANTTABLE) + (assembly->blobsz - sizeof(WORD));

            /* Parent:HasConstant */
            tables = max(assembly->tables[TableFromToken(mdtParamDef)].rows,
                         assembly->tables[TableFromToken(mdtFieldDef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtProperty)].rows);
            size += (tables > MAX_TABLES_2BIT_ENCODE) ? sizeof(WORD) : 0;
            break;
        }
        case mdtCustomAttribute:
        {
            size = sizeof(CUSTOMATTRIBUTETABLE) + (assembly->blobsz - sizeof(WORD));

            /* Parent:HasCustomAttribute */
            tables = max(assembly->tables[TableFromToken(mdtMethodDef)].rows,
                         assembly->tables[TableFromToken(mdtFieldDef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtTypeRef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtTypeDef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtParamDef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtInterfaceImpl)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtMemberRef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtPermission)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtProperty)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtEvent)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtSignature)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtModuleRef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtTypeSpec)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtAssembly)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtFile)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtExportedType)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtManifestResource)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtAssemblyRef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtGenericParam)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtGenericParamConstraint)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtMethodSpec)].rows);
            size += (tables > MAX_TABLES_5BIT_ENCODE) ? sizeof(WORD) : 0;

            /* Type:CustomAttributeType */
            tables = max(assembly->tables[TableFromToken(mdtMethodDef)].rows,
                         assembly->tables[TableFromToken(mdtMemberRef)].rows);
            size += (tables > MAX_TABLES_3BIT_ENCODE) ? sizeof(WORD) : 0;
            break;
        }
        case 0x0D000000: /* FIXME */
        {
            size = sizeof(FIELDMARSHALTABLE) + (assembly->blobsz - sizeof(WORD));

            /* Parent:HasFieldMarshal */
            tables = max(assembly->tables[TableFromToken(mdtFieldDef)].rows,
                         assembly->tables[TableFromToken(mdtParamDef)].rows);
            size += (tables > MAX_TABLES_1BIT_ENCODE) ? sizeof(WORD) : 0;
            break;
        }
        case mdtPermission:
        {
            size = sizeof(DECLSECURITYTABLE) + (assembly->blobsz - sizeof(WORD));

            /* Parent:HasDeclSecurity */
            tables = max(assembly->tables[TableFromToken(mdtTypeDef)].rows,
                         assembly->tables[TableFromToken(mdtMethodDef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtAssembly)].rows);
            size += (tables > MAX_TABLES_2BIT_ENCODE) ? sizeof(WORD) : 0;
            break;
        }
        case 0x0F000000: /* FIXME */
        {
            size = sizeof(CLASSLAYOUTTABLE);
            size += (assembly->tables[TableFromToken(mdtTypeDef)].rows >
                     MAX_TABLES_WORD) ? sizeof(WORD) : 0;
            break;
        }
        case 0x10000000: /* FIXME */
        {
            size = sizeof(FIELDLAYOUTTABLE);
            size += (assembly->tables[TableFromToken(mdtFieldDef)].rows >
                     MAX_TABLES_WORD) ? sizeof(WORD) : 0;
            break;
        }
        case mdtSignature:
        {
            size = sizeof(STANDALONESIGTABLE) + (assembly->blobsz - sizeof(WORD));
            break;
        }
        case 0x12000000: /* FIXME */
        {
            size = sizeof(EVENTMAPTABLE);
            size += (assembly->tables[TableFromToken(mdtTypeDef)].rows >
                     MAX_TABLES_WORD) ? sizeof(WORD) : 0;
            size += (assembly->tables[TableFromToken(mdtEvent)].rows >
                     MAX_TABLES_WORD) ? sizeof(WORD) : 0;
            break;
        }
        case mdtEvent:
        {
            size = sizeof(EVENTTABLE) + (assembly->stringsz - sizeof(WORD));

            /* EventType:TypeDefOrRef */
            tables = max(assembly->tables[TableFromToken(mdtTypeDef)].rows,
                         assembly->tables[TableFromToken(mdtTypeRef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtTypeSpec)].rows);
            size += (tables > MAX_TABLES_2BIT_ENCODE) ? sizeof(WORD) : 0;
            break;
        }
        case 0x15000000:/* FIXME */
        {
            size = sizeof(PROPERTYMAPTABLE);
            size += (assembly->tables[TableFromToken(mdtTypeDef)].rows >
                     MAX_TABLES_WORD) ? sizeof(WORD) : 0;
            size += (assembly->tables[TableFromToken(mdtProperty)].rows >
                     MAX_TABLES_WORD) ? sizeof(WORD) : 0;
            break;
        }
        case mdtProperty:
        {
            size = sizeof(PROPERTYTABLE) + (assembly->stringsz - sizeof(WORD)) +
                   (assembly->blobsz - sizeof(WORD));
            break;
        }
        case 0x18000000: /* FIXME */
        {
            size = sizeof(METHODSEMANTICSTABLE);

            /* Association:HasSemantics */
            tables = max(assembly->tables[TableFromToken(mdtEvent)].rows,
                         assembly->tables[TableFromToken(mdtProperty)].rows);
            size += (tables > MAX_TABLES_1BIT_ENCODE) ? sizeof(WORD) : 0;

            size += (assembly->tables[TableFromToken(mdtMethodDef)].rows >
                     MAX_TABLES_WORD) ? sizeof(WORD) : 0;
            break;
        }
        case 0x19000000: /* FIXME */
        {
            size = sizeof(METHODIMPLTABLE);

            /* MethodBody:MethodDefOrRef, MethodDeclaration:MethodDefOrRef */
            tables = max(assembly->tables[TableFromToken(mdtMethodDef)].rows,
                         assembly->tables[TableFromToken(mdtMemberRef)].rows);
            size += (tables > MAX_TABLES_1BIT_ENCODE) ? 2 * sizeof(WORD) : 0;

            size += (assembly->tables[TableFromToken(mdtTypeDef)].rows >
                     MAX_TABLES_WORD) ? sizeof(WORD) : 0;
            break;
        }
        case mdtModuleRef:
        {
            size = sizeof(MODULEREFTABLE) + (assembly->stringsz - sizeof(WORD));
            break;
        }
        case mdtTypeSpec:
        {
            size = sizeof(TYPESPECTABLE) + (assembly->blobsz - sizeof(WORD));
            break;
        }
        case 0x1C000000: /* FIXME */
        {
            size = sizeof(IMPLMAPTABLE) + (assembly->stringsz - sizeof(WORD));

            /* MemberForwarded:MemberForwarded */
            tables = max(assembly->tables[TableFromToken(mdtFieldDef)].rows,
                         assembly->tables[TableFromToken(mdtMethodDef)].rows);
            size += (tables > MAX_TABLES_1BIT_ENCODE) ? sizeof(WORD) : 0;

            size += (assembly->tables[TableFromToken(mdtModuleRef)].rows >
                     MAX_TABLES_WORD) ? sizeof(WORD) : 0;
            break;
        }
        case 0x1D000000: /* FIXME */
        {
            size = sizeof(FIELDRVATABLE);
            size += (assembly->tables[TableFromToken(mdtFieldDef)].rows >
                     MAX_TABLES_WORD) ? sizeof(WORD) : 0;
            break;
        }
        case mdtAssembly:
        {
            size = sizeof(ASSEMBLYTABLE) + 2 * (assembly->stringsz - sizeof(WORD)) +
                   (assembly->blobsz - sizeof(WORD));
            break;
        }
        case 0x21000000: /* AssemblyProcessor */
        {
            size = sizeof(ASSEMBLYPROCESSORTABLE);
            break;
        }
        case 0x22000000: /* FIXME */
        {
            size = sizeof(ASSEMBLYOSTABLE);
            break;
        }
        case mdtAssemblyRef:
        {
            size = sizeof(ASSEMBLYREFTABLE) + 2 * (assembly->stringsz - sizeof(WORD)) +
                   2 * (assembly->blobsz - sizeof(WORD));
            break;
        }
        case 0x24000000: /* FIXME */
        {
            size = sizeof(ASSEMBLYREFPROCESSORTABLE);
            size += (assembly->tables[TableFromToken(mdtAssemblyRef)].rows >
                     MAX_TABLES_WORD) ? sizeof(WORD) : 0;
            break;
        }
        case 0x25000000: /* FIXME */
        {
            size = sizeof(ASSEMBLYREFOSTABLE);
            size += (assembly->tables[TableFromToken(mdtAssemblyRef)].rows >
                     MAX_TABLES_WORD) ? sizeof(WORD) : 0;
            break;
        }
        case mdtFile:
        {
            size = sizeof(FILETABLE) + (assembly->stringsz - sizeof(WORD)) +
                   (assembly->blobsz - sizeof(WORD));
            break;
        }
        case mdtExportedType:
        {
            size = sizeof(EXPORTEDTYPETABLE) + 2 * (assembly->stringsz - sizeof(WORD));

            /* Implementation:Implementation */
            tables = max(assembly->tables[TableFromToken(mdtFile)].rows,
                         assembly->tables[TableFromToken(mdtAssemblyRef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtExportedType)].rows);
            size += (tables > MAX_TABLES_2BIT_ENCODE) ? sizeof(WORD) : 0;
            break;
        }
        case mdtManifestResource:
        {
            size = sizeof(MANIFESTRESTABLE) + (assembly->stringsz - sizeof(WORD));

            /* Implementation:Implementation */
            tables = max(assembly->tables[TableFromToken(mdtFile)].rows,
                         assembly->tables[TableFromToken(mdtAssemblyRef)].rows);
            size += (tables > MAX_TABLES_2BIT_ENCODE) ? sizeof(WORD) : 0;
            break;
        }
        case 0x29000000: /* FIXME */
        {
            size = sizeof(NESTEDCLASSTABLE);
            size += (assembly->tables[TableFromToken(mdtTypeDef)].rows >
                     MAX_TABLES_WORD) ? 2 * sizeof(WORD) : 0;
            break;
        }
        case 0x03000000: /* FieldPtr */
            return assembly->tables[TableFromToken(mdtFieldDef)].rows > MAX_TABLES_WORD ? 4 : 2;
        case 0x05000000: /* MethodPtr */
            return assembly->tables[TableFromToken(mdtMethodDef)].rows > MAX_TABLES_WORD ? 4 : 2;
        case 0x07000000: /* ParamPtr */
            return assembly->tables[TableFromToken(mdtParamDef)].rows > MAX_TABLES_WORD ? 4 : 2;
        case 0x13000000: /* EventPtr */
            return assembly->tables[TableFromToken(mdtEvent)].rows > MAX_TABLES_WORD ? 4 : 2;
        case 0x16000000: /* PropertyPtr */
            return assembly->tables[TableFromToken(mdtProperty)].rows > MAX_TABLES_WORD ? 4 : 2;
        case 0x1e000000: /* ENCLog */
            return 8;
        case 0x1f000000: /* ENCMap */
            return 4;
        case mdtGenericParam:
            tables = max(assembly->tables[TableFromToken(mdtTypeDef)].rows,
                         assembly->tables[TableFromToken(mdtMethodDef)].rows);
            return sizeof(GENERICPARAMTABLE) + assembly->stringsz +
                   (tables > MAX_TABLES_1BIT_ENCODE ? 4 : 2);
        case mdtMethodSpec:
            tables = max(assembly->tables[TableFromToken(mdtMethodDef)].rows,
                         assembly->tables[TableFromToken(mdtMemberRef)].rows);
            return assembly->blobsz + (tables > MAX_TABLES_1BIT_ENCODE ? 4 : 2);
        case mdtGenericParamConstraint:
            tables = max(assembly->tables[TableFromToken(mdtTypeDef)].rows,
                         assembly->tables[TableFromToken(mdtTypeRef)].rows);
            tables = max(tables, assembly->tables[TableFromToken(mdtTypeSpec)].rows);
            return (assembly->tables[TableFromToken(mdtGenericParam)].rows > MAX_TABLES_WORD ? 4 : 2) +
                   (tables > MAX_TABLES_2BIT_ENCODE ? 4 : 2);
        default:
            return 0;
    }

    return size;
}

static HRESULT parse_clr_tables(ASSEMBLY *assembly, ULONG offset, DWORD length)
{
    DWORD i, count;
    ULONG currofs;
    ULONGLONG mask;

    if (length < sizeof(METADATATABLESHDR)) return E_FAIL;
    currofs = offset;
    assembly->tableshdr = assembly_data_offset(assembly, currofs);
    if (!assembly->tableshdr)
        return E_FAIL;

    assembly->stringsz = (assembly->tableshdr->HeapOffsetSizes & MD_STRINGS_BIT) ?
                         sizeof(DWORD) : sizeof(WORD);
    assembly->guidsz = (assembly->tableshdr->HeapOffsetSizes & MD_GUIDS_BIT) ?
                       sizeof(DWORD) : sizeof(WORD);
    assembly->blobsz = (assembly->tableshdr->HeapOffsetSizes & MD_BLOBS_BIT) ?
                       sizeof(DWORD) : sizeof(WORD);

    currofs += sizeof(METADATATABLESHDR);
    assembly->numrows = assembly_data_offset(assembly, currofs);
    if (!assembly->numrows)
        return E_FAIL;

    memset(assembly->tables, -1, MAX_CLR_TABLES * sizeof(CLRTABLE));

    for (i = count = 0, mask = 1; i < MAX_CLR_TABLES; i++, mask <<= 1)
    {
        if (assembly->tableshdr->MaskValid.QuadPart & mask)
        {
            DWORD rows;
            if (!fusion_range(length, sizeof(METADATATABLESHDR), (count + 1) * sizeof(DWORD)))
                return E_FAIL;
            memcpy(&rows, (BYTE *)assembly->numrows + count * sizeof(DWORD), sizeof(rows));
            if (rows > MAXLONG) return E_FAIL;
            assembly->tables[i].rows = (INT)rows;
            ++count;
        }
        else
            assembly->tables[i].rows = 0;
    }
    assembly->numtables = count;
    currofs += assembly->numtables * sizeof(DWORD);

    for (i = 0, mask = 1; i < MAX_CLR_TABLES; i++, mask <<= 1)
    {
        if (assembly->tableshdr->MaskValid.QuadPart & mask)
        {
            ULONG row_size = get_table_size(assembly, i);
            DWORD rows = assembly->tables[i].rows;
            if (!row_size || rows > (offset + length - currofs) / row_size)
                return E_FAIL;
            assembly->tables[i].offset = rows ? currofs : (DWORD)-1;
            currofs += row_size * rows;
        }
    }

    return S_OK;
}

static HRESULT parse_clr_metadata(ASSEMBLY *assembly)
{
    DWORD offset, length, cursor, version_length, i;
    BYTE *base;
    BOOL tables = FALSE;

    length = assembly->corhdr->MetaData.Size;
    if (!rva_to_offset(assembly, assembly->corhdr->MetaData.VirtualAddress, length, &offset) ||
        length < 20)
        return E_FAIL;
    base = assembly->data + offset;
    if (memcmp(base, "BSJB", 4)) return E_FAIL;
    memcpy(&version_length, base + 12, sizeof(version_length));
    if (!version_length || !fusion_range(length, 16, version_length) ||
        !memchr(base + 16, 0, version_length))
        return E_FAIL;
    cursor = 16 + version_length;
    if (cursor > MAXDWORD - 3) return E_FAIL;
    cursor = (cursor + 3) & ~3u;
    if (!fusion_range(length, cursor, 4)) return E_FAIL;

    assembly->metadatahdr = calloc(1, sizeof(*assembly->metadatahdr));
    if (!assembly->metadatahdr) return E_OUTOFMEMORY;
    memcpy(assembly->metadatahdr, base, 16);
    assembly->metadatahdr->Version = (LPSTR)(base + 16);
    assembly->metadatahdr->Flags = base[cursor];
    memcpy(&assembly->metadatahdr->Streams, base + cursor + 2, sizeof(WORD));
    cursor += 4;

    for (i = 0; i < assembly->metadatahdr->Streams; ++i)
    {
        METADATASTREAMHDR stream;
        const char *name, *end;
        DWORD name_length;
        HRESULT hr;

        if (!fusion_range(length, cursor, sizeof(stream))) return E_FAIL;
        memcpy(&stream, base + cursor, sizeof(stream));
        cursor += sizeof(stream);
        name = (const char *)base + cursor;
        end = memchr(name, 0, length - cursor);
        if (!end || end - name >= 32 || !fusion_range(length, stream.Offset, stream.Size))
            return E_FAIL;
        name_length = ((DWORD)(end - name) + 4) & ~3u;
        if (!fusion_range(length, cursor, name_length)) return E_FAIL;
        cursor += name_length;

        if (!strcmp(name, "#~") || !strcmp(name, "#-"))
        {
            if (tables) return E_FAIL;
            hr = parse_clr_tables(assembly, offset + stream.Offset, stream.Size);
            if (FAILED(hr)) return hr;
            tables = TRUE;
        }
        else if (!strcmp(name, "#Strings") || !strcmp(name, "Strings"))
        {
            if (assembly->strings) return E_FAIL;
            assembly->strings = base + stream.Offset;
            assembly->strings_size = stream.Size;
        }
        else if (!strcmp(name, "#Blob") || !strcmp(name, "Blob"))
        {
            if (assembly->blobs) return E_FAIL;
            assembly->blobs = base + stream.Offset;
            assembly->blobs_size = stream.Size;
        }
    }
    return tables && assembly->strings && assembly->blobs ? S_OK : E_FAIL;
}

static HRESULT parse_pe_header(ASSEMBLY *assembly)
{
    DWORD pe, optional, sections, directory_offset, directory_count, offset;
    IMAGE_DOS_HEADER *dos;
    IMAGE_DATA_DIRECTORY directory;
    IMAGE_FILE_HEADER *file;
    WORD magic;

    if (assembly->file_size < sizeof(*dos)) return E_FAIL;
    dos = (IMAGE_DOS_HEADER *)assembly->data;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0) return E_FAIL;
    pe = dos->e_lfanew;
    if (!fusion_range(assembly->file_size, pe, sizeof(DWORD) + sizeof(*file)) ||
        memcmp(assembly->data + pe, "PE\0\0", 4)) return E_FAIL;
    assembly->nthdr = (IMAGE_NT_HEADERS *)(assembly->data + pe);
    file = &assembly->nthdr->FileHeader;
    optional = pe + sizeof(DWORD) + sizeof(*file);
    if (!fusion_range(assembly->file_size, optional, file->SizeOfOptionalHeader) ||
        file->SizeOfOptionalHeader < sizeof(magic)) return E_FAIL;
    memcpy(&magic, assembly->data + optional, sizeof(magic));
    if (magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC)
    {
        directory_offset = FIELD_OFFSET(IMAGE_OPTIONAL_HEADER64, DataDirectory);
        directory_count = FIELD_OFFSET(IMAGE_OPTIONAL_HEADER64, NumberOfRvaAndSizes);
    }
    else if (magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC)
    {
        directory_offset = FIELD_OFFSET(IMAGE_OPTIONAL_HEADER32, DataDirectory);
        directory_count = FIELD_OFFSET(IMAGE_OPTIONAL_HEADER32, NumberOfRvaAndSizes);
    }
    else return E_FAIL;
    if (!fusion_range(file->SizeOfOptionalHeader, directory_offset,
                      (IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR + 1) * sizeof(directory)))
        return E_FAIL;
    memcpy(&offset, assembly->data + optional + directory_count, sizeof(offset));
    if (offset <= IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR) return E_FAIL;
    memcpy(&directory, assembly->data + optional + directory_offset +
           IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR * sizeof(directory), sizeof(directory));
    sections = optional + file->SizeOfOptionalHeader;
    if (!fusion_range(assembly->file_size, sections, file->NumberOfSections * sizeof(IMAGE_SECTION_HEADER)) ||
        directory.Size < sizeof(IMAGE_COR20_HEADER) ||
        !rva_to_offset(assembly, directory.VirtualAddress, sizeof(IMAGE_COR20_HEADER), &offset))
        return E_FAIL;
    assembly->corhdr = (IMAGE_COR20_HEADER *)(assembly->data + offset);
    return S_OK;
}

HRESULT assembly_create(ASSEMBLY **out, LPCWSTR file)
{
    ASSEMBLY *assembly;
    HRESULT hr;
    LARGE_INTEGER file_size;

    if (!out || !file) return E_INVALIDARG;
    *out = NULL;

    if (!(assembly = calloc(1, sizeof(*assembly)))) return E_OUTOFMEMORY;

    assembly->path = wcsdup(file);
    if (!assembly->path)
    {
        hr = E_OUTOFMEMORY;
        goto failed;
    }

    assembly->hfile = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ,
                                  NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (assembly->hfile == INVALID_HANDLE_VALUE)
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        goto failed;
    }

    if (!GetFileSizeEx(assembly->hfile, &file_size) || file_size.QuadPart <= 0 ||
        file_size.QuadPart > MAXLONG)
    {
        hr = E_FAIL;
        goto failed;
    }
    assembly->file_size = (DWORD)file_size.QuadPart;

    assembly->hmap = CreateFileMappingW(assembly->hfile, NULL, PAGE_READONLY,
                                        0, 0, NULL);
    if (!assembly->hmap)
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        goto failed;
    }

    assembly->data = MapViewOfFile(assembly->hmap, FILE_MAP_READ, 0, 0, 0);
    if (!assembly->data)
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        goto failed;
    }

    hr = parse_pe_header(assembly);
    if (FAILED(hr)) goto failed;

    hr = parse_clr_metadata(assembly);
    if (FAILED(hr)) goto failed;

    *out = assembly;
    return S_OK;

failed:
    assembly_release(assembly);
    return hr;
}

HRESULT assembly_release(ASSEMBLY *assembly)
{
    if (!assembly)
        return S_OK;

    free(assembly->metadatahdr);
    free(assembly->path);
    if (assembly->data) UnmapViewOfFile(assembly->data);
    if (assembly->hmap) CloseHandle(assembly->hmap);
    if (assembly->hfile && assembly->hfile != INVALID_HANDLE_VALUE) CloseHandle(assembly->hfile);
    free(assembly);

    return S_OK;
}

static LPWSTR assembly_dup_str(const ASSEMBLY *assembly, DWORD index)
{
    int len;
    LPWSTR cpy;
    LPCSTR str;

    if (index >= assembly->strings_size) return NULL;
    str = (LPCSTR)assembly->strings + index;
    if (!memchr(str, 0, assembly->strings_size - index)) return NULL;

    len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, str, -1, NULL, 0);

    if (len <= 0) return NULL;
    if ((cpy = malloc((SIZE_T)len * sizeof(WCHAR))))
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, str, -1, cpy, len);

    return cpy;
}

HRESULT assembly_get_name(ASSEMBLY *assembly, LPWSTR *name)
{
    BYTE *ptr;
    LONG offset;
    DWORD stridx;

    offset = assembly->tables[TableFromToken(mdtAssembly)].offset;
    if (offset == -1)
        return E_FAIL;

    ptr = assembly_data_offset(assembly, offset);
    if (!ptr)
        return E_FAIL;

    ptr += FIELD_OFFSET(ASSEMBLYTABLE, PublicKey) + assembly->blobsz;
    stridx = 0;
    memcpy(&stridx, ptr, assembly->stringsz);

    *name = assembly_dup_str(assembly, stridx);
    if (!*name)
        return E_OUTOFMEMORY;
    if (!**name || wcschr(*name, '/') || wcschr(*name, '\\') || wcschr(*name, ':') ||
        !wcscmp(*name, L".") || !wcscmp(*name, L".."))
    {
        free(*name);
        *name = NULL;
        return E_FAIL;
    }
    return S_OK;
}

HRESULT assembly_get_path(const ASSEMBLY *assembly, LPWSTR *path)
{
    WCHAR *cpy = malloc((lstrlenW(assembly->path) + 1) * sizeof(WCHAR));
    *path = cpy;
    if (cpy)
        lstrcpyW(cpy, assembly->path);
    else
        return E_OUTOFMEMORY;

    return S_OK;
}

HRESULT assembly_get_version(ASSEMBLY *assembly, LPWSTR *version)
{
    static const WCHAR format[] = {'%','u','.','%','u','.','%','u','.','%','u',0};

    ASSEMBLYTABLE *asmtbl;
    LONG offset;

    *version = NULL;

    offset = assembly->tables[TableFromToken(mdtAssembly)].offset;
    if (offset == -1)
        return E_FAIL;

    asmtbl = assembly_data_offset(assembly, offset);
    if (!asmtbl)
        return E_FAIL;

    if (!(*version = malloc(24 * sizeof(WCHAR))))
        return E_OUTOFMEMORY;

    swprintf(*version, 24, format, asmtbl->MajorVersion, asmtbl->MinorVersion,
             asmtbl->BuildNumber, asmtbl->RevisionNumber);

    return S_OK;
}

PEKIND assembly_get_architecture(ASSEMBLY *assembly)
{
    if ((assembly->corhdr->MajorRuntimeVersion == 2) && (assembly->corhdr->MinorRuntimeVersion == 0))
        return peNone; /* .NET 1.x assembly */

    if (assembly->nthdr->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        return peAMD64; /* AMD64/IA64 assembly */

    if ((assembly->corhdr->Flags & COMIMAGE_FLAGS_ILONLY) && !(assembly->corhdr->Flags & COMIMAGE_FLAGS_32BITREQUIRED))
        return peMSIL; /* MSIL assembly */

    return peI386; /* x86 assembly */
}

static BYTE *assembly_get_blob(ASSEMBLY *assembly, DWORD index, ULONG *size)
{
    *size = 0;
    if (index >= assembly->blobs_size) return NULL;
    return GetData(assembly->blobs + index, assembly->blobs_size - index, size);
}

HRESULT assembly_get_pubkey_token(ASSEMBLY *assembly, LPWSTR *token)
{
    ULONG i, size;
    LONG offset;
    BYTE hashdata[20], *pubkey, *ptr;
    BYTE tokbytes[BYTES_PER_TOKEN];
    WCHAR *tok;
    DWORD idx;

    *token = NULL;

    offset = assembly->tables[TableFromToken(mdtAssembly)].offset;
    if (offset == -1)
        return E_FAIL;

    ptr = assembly_data_offset(assembly, offset);
    if (!ptr)
        return E_FAIL;

    ptr += FIELD_OFFSET(ASSEMBLYTABLE, PublicKey);
    idx = 0;
    memcpy(&idx, ptr, assembly->blobsz);

    pubkey = assembly_get_blob(assembly, idx, &size);
    if (!pubkey) return E_FAIL;

    if (BCryptHash(BCRYPT_SHA1_ALG_HANDLE, NULL, 0, pubkey, size, hashdata, sizeof(hashdata)) != STATUS_SUCCESS)
        return E_FAIL;

    size = sizeof(hashdata);
    for (i = size - 1; i >= size - 8; i--)
        tokbytes[size - i - 1] = hashdata[i];

    if (!(tok = malloc((TOKEN_LENGTH + 1) * sizeof(WCHAR))))
        return E_OUTOFMEMORY;

    token_to_str(tokbytes, tok);

    *token = tok;
    return S_OK;
}

HRESULT assembly_get_runtime_version(ASSEMBLY *assembly, LPSTR *version)
{
    *version = assembly->metadatahdr->Version;
    return S_OK;
}

HRESULT assembly_get_external_files(ASSEMBLY *assembly, LPWSTR **files, DWORD *count)
{
    LONG offset;
    INT i, num_rows;
    WCHAR **ret;
    BYTE *ptr;
    DWORD idx;

    *count = 0;
    *files = NULL;

    offset = assembly->tables[TableFromToken(mdtFile)].offset;
    if (offset == -1)
        return S_OK;

    ptr = assembly_data_offset(assembly, offset);
    if (!ptr)
        return S_OK;

    num_rows = assembly->tables[TableFromToken(mdtFile)].rows;
    if (num_rows <= 0)
        return S_OK;

    if ((ULONG)num_rows > MAXLONG / sizeof(WCHAR *)) return E_OUTOFMEMORY;
    if (!(ret = malloc((SIZE_T)num_rows * sizeof(WCHAR *)))) return E_OUTOFMEMORY;

    for (i = 0; i < num_rows; i++)
    {
        ptr += sizeof(DWORD); /* skip Flags field */
        idx = 0;
        memcpy(&idx, ptr, assembly->stringsz);

        ret[i] = assembly_dup_str(assembly, idx);
        if (!ret[i] || !*ret[i] || wcschr(ret[i], '/') || wcschr(ret[i], '\\') ||
            wcschr(ret[i], ':') || !wcscmp(ret[i], L".") || !wcscmp(ret[i], L".."))
        {
            HRESULT hr = ret[i] ? E_FAIL : E_OUTOFMEMORY;
            for (; i >= 0; i--) free(ret[i]);
            free(ret);
            return hr;
        }
        ptr += assembly->stringsz; /* skip Name field */
        ptr += assembly->blobsz; /* skip Hash field */
    }
    *count = num_rows;
    *files = ret;
    return S_OK;
}
