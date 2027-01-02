/*
 *  ReactOS kernel
 *  Copyright (C) 2003 ReactOS Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */
/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Setup Library
 * FILE:            base/setup/lib/registry.c
 * PURPOSE:         Registry creation functions
 * PROGRAMMERS:     ...
 *                  Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

/* INCLUDES *****************************************************************/

#include "precomp.h"
#include "filesup.h"
#include "infsupp.h"
#include "regutil.h"

#include "registry.h"

#define NDEBUG
#include <debug.h>


// #ifdef __REACTOS__
#if 1 // FIXME: Disable if setupapi.h is included in the code...
#define FLG_ADDREG_BINVALUETYPE           0x00000001
#define FLG_ADDREG_NOCLOBBER              0x00000002
#define FLG_ADDREG_DELVAL                 0x00000004
#define FLG_ADDREG_APPEND                 0x00000008
#define FLG_ADDREG_KEYONLY                0x00000010
#define FLG_ADDREG_OVERWRITEONLY          0x00000020
#define FLG_ADDREG_TYPE_SZ                0x00000000
#define FLG_ADDREG_TYPE_MULTI_SZ          0x00010000
#define FLG_ADDREG_TYPE_EXPAND_SZ         0x00020000
#define FLG_ADDREG_TYPE_BINARY           (0x00000000 | FLG_ADDREG_BINVALUETYPE)
#define FLG_ADDREG_TYPE_DWORD            (0x00010000 | FLG_ADDREG_BINVALUETYPE)
#define FLG_ADDREG_TYPE_NONE             (0x00020000 | FLG_ADDREG_BINVALUETYPE)
#define FLG_ADDREG_TYPE_MASK             (0xFFFF0000 | FLG_ADDREG_BINVALUETYPE)
#endif

/* GLOBALS ******************************************************************/

#define REGISTRY_SETUP_MACHINE  L"\\Registry\\Machine\\SYSTEM\\USetup_Machine\\"
#define REGISTRY_SETUP_USER     L"\\Registry\\Machine\\SYSTEM\\USetup_User\\"
#define SETUP_SYSTEM_MOUNT     L"\\Registry\\Machine\\USetup_SYSTEM"
#define SETUP_CONTROLSET_LINK SETUP_SYSTEM_MOUNT L"\\CurrentControlSet"
#define SETUP_CONTROLSET_TARGET SETUP_SYSTEM_MOUNT L"\\ControlSet001"

typedef struct _ROOT_KEY
{
    PCWSTR Name;
    PCWSTR MountPoint;
    HANDLE Handle;
} ROOT_KEY, *PROOT_KEY;

ROOT_KEY RootKeys[] =
{
    { L"HKCR", REGISTRY_SETUP_MACHINE L"SOFTWARE\\Classes\\", NULL },   /* "\\Registry\\Machine\\SOFTWARE\\Classes\\" */ // HKEY_CLASSES_ROOT
    { L"HKCU", REGISTRY_SETUP_USER    L".DEFAULT\\"         , NULL },   /* "\\Registry\\User\\.DEFAULT\\" */             // HKEY_CURRENT_USER
    { L"HKLM", REGISTRY_SETUP_MACHINE                       , NULL },   /* "\\Registry\\Machine\\"        */             // HKEY_LOCAL_MACHINE
    { L"HKU" , REGISTRY_SETUP_USER                          , NULL },   /* "\\Registry\\User\\"           */             // HKEY_USERS
#if 0
    { L"HKR", NULL, NULL },
#endif
};

/* FUNCTIONS ****************************************************************/

#define IsPredefKey(HKey)       \
    (((ULONG_PTR)(HKey) & 0xF0000000) == 0x80000000)

#define GetPredefKeyIndex(HKey) \
    ((ULONG_PTR)(HKey) & 0x0FFFFFFF)

HANDLE
GetRootKeyByPredefKey(
    IN HANDLE KeyHandle,
    OUT PCWSTR* RootKeyMountPoint OPTIONAL)
{
    ULONG_PTR Index = GetPredefKeyIndex(KeyHandle);

    if (!IsPredefKey(KeyHandle))
        return NULL;
    if (Index >= ARRAYSIZE(RootKeys))
        return NULL;

    if (RootKeyMountPoint)
        *RootKeyMountPoint = RootKeys[Index].MountPoint;
    return RootKeys[Index].Handle;
}

HANDLE
GetRootKeyByName(
    IN PCWSTR RootKeyName,
    OUT PCWSTR* RootKeyMountPoint OPTIONAL)
{
    UCHAR i;

    for (i = 0; i < ARRAYSIZE(RootKeys); ++i)
    {
        if (!_wcsicmp(RootKeyName, RootKeys[i].Name))
        {
            if (RootKeyMountPoint)
                *RootKeyMountPoint = RootKeys[i].MountPoint;
            return RootKeys[i].Handle;
        }
    }

    return NULL;
}


/***********************************************************************
 *            append_multi_sz_value
 *
 * Append a multisz string to a multisz registry value.
 */
// NOTE: Synced with setupapi/install.c ; see also mkhive/reginf.c
#if 0
static void
append_multi_sz_value (HANDLE hkey,
                       const WCHAR *value,
                       const WCHAR *strings,
                       DWORD str_size )
{
    DWORD size, type, total;
    WCHAR *buffer, *p;

    if (RegQueryValueExW( hkey, value, NULL, &type, NULL, &size )) return;
    if (type != REG_MULTI_SZ) return;

    if (!(buffer = HeapAlloc( GetProcessHeap(), 0, size + str_size * sizeof(WCHAR) ))) return;
    if (RegQueryValueExW( hkey, value, NULL, NULL, (BYTE *)buffer, &size )) goto done;

    /* compare each string against all the existing ones */
    total = size;
    while (*strings)
    {
        int len = strlenW(strings) + 1;

        for (p = buffer; *p; p += strlenW(p) + 1)
            if (!strcmpiW( p, strings )) break;

        if (!*p)  /* not found, need to append it */
        {
            memcpy( p, strings, len * sizeof(WCHAR) );
            p[len] = 0;
            total += len;
        }
        strings += len;
    }
    if (total != size)
    {
        TRACE( "setting value %s to %s\n", debugstr_w(value), debugstr_w(buffer) );
        RegSetValueExW( hkey, value, 0, REG_MULTI_SZ, (BYTE *)buffer, total );
    }
 done:
    HeapFree( GetProcessHeap(), 0, buffer );
}
#endif

/***********************************************************************
 *            delete_multi_sz_value
 *
 * Remove a string from a multisz registry value.
 */
#if 0
static void delete_multi_sz_value( HKEY hkey, const WCHAR *value, const WCHAR *string )
{
    DWORD size, type;
    WCHAR *buffer, *src, *dst;

    if (RegQueryValueExW( hkey, value, NULL, &type, NULL, &size )) return;
    if (type != REG_MULTI_SZ) return;
    /* allocate double the size, one for value before and one for after */
    if (!(buffer = HeapAlloc( GetProcessHeap(), 0, size * 2 * sizeof(WCHAR) ))) return;
    if (RegQueryValueExW( hkey, value, NULL, NULL, (BYTE *)buffer, &size )) goto done;
    src = buffer;
    dst = buffer + size;
    while (*src)
    {
        int len = strlenW(src) + 1;
        if (strcmpiW( src, string ))
        {
            memcpy( dst, src, len * sizeof(WCHAR) );
            dst += len;
        }
        src += len;
    }
    *dst++ = 0;
    if (dst != buffer + 2*size)  /* did we remove something? */
    {
        TRACE( "setting value %s to %s\n", debugstr_w(value), debugstr_w(buffer + size) );
        RegSetValueExW( hkey, value, 0, REG_MULTI_SZ,
                        (BYTE *)(buffer + size), dst - (buffer + size) );
    }
 done:
    HeapFree( GetProcessHeap(), 0, buffer );
}
#endif

/***********************************************************************
 *            do_reg_operation
 *
 * Perform an add/delete registry operation depending on the flags.
 */
static BOOLEAN
do_reg_operation(HANDLE KeyHandle,
                 PUNICODE_STRING ValueName,
                 PINFCONTEXT Context,
                 ULONG Flags)
{
  WCHAR EmptyStr = 0;
  ULONG Type;
  ULONG Size;
  NTSTATUS Status = STATUS_SUCCESS;

  if (Flags & FLG_ADDREG_DELVAL)  /* deletion */
    {
#if 0
      if (ValueName)
        {
          RegDeleteValueW( KeyHandle, ValueName );
        }
      else
        {
          RegDeleteKeyW( KeyHandle, NULL );
        }
#endif
      return TRUE;
    }

  if (Flags & FLG_ADDREG_KEYONLY)
    return TRUE;

#if 0
  if (Flags & (FLG_ADDREG_NOCLOBBER | FLG_ADDREG_OVERWRITEONLY))
    {
      BOOL exists = !RegQueryValueExW( hkey, ValueName, NULL, NULL, NULL, NULL );
      if (exists && (flags & FLG_ADDREG_NOCLOBBER))
        return TRUE;
      if (!exists & (flags & FLG_ADDREG_OVERWRITEONLY))
        return TRUE;
    }
#endif

  switch (Flags & FLG_ADDREG_TYPE_MASK)
    {
      case FLG_ADDREG_TYPE_SZ:
        Type = REG_SZ;
        break;

      case FLG_ADDREG_TYPE_MULTI_SZ:
        Type = REG_MULTI_SZ;
        break;

      case FLG_ADDREG_TYPE_EXPAND_SZ:
        Type = REG_EXPAND_SZ;
        break;

      case FLG_ADDREG_TYPE_BINARY:
        Type = REG_BINARY;
        break;

      case FLG_ADDREG_TYPE_DWORD:
        Type = REG_DWORD;
        break;

      case FLG_ADDREG_TYPE_NONE:
        Type = REG_NONE;
        break;

      default:
        Type = Flags >> 16;
        break;
    }

  if (!(Flags & FLG_ADDREG_BINVALUETYPE) ||
      (Type == REG_DWORD && SpInfGetFieldCount(Context) == 5))
    {
      PWCHAR Str = NULL;

      if (Type == REG_MULTI_SZ)
        {
          if (!SpInfGetMultiSzField(Context, 5, NULL, 0, &Size))
            Size = 0;

          if (Size)
            {
              Str = (WCHAR*) RtlAllocateHeap(ProcessHeap, 0, Size * sizeof(WCHAR));
              if (Str == NULL)
                return FALSE;

              SpInfGetMultiSzField(Context, 5, Str, Size, NULL);
            }

          if (Flags & FLG_ADDREG_APPEND)
            {
              if (Str == NULL)
                return TRUE;

              DPRINT1("append_multi_sz_value '%S' commented out, WHY??\n", ValueName);
//            append_multi_sz_value( hkey, value, str, size );

              RtlFreeHeap (ProcessHeap, 0, Str);
              return TRUE;
            }
          /* else fall through to normal string handling */
        }
      else
        {
          if (!SpInfGetStringField(Context, 5, NULL, 0, &Size))
            Size = 0;

          if (Size)
            {
              Str = (WCHAR*)RtlAllocateHeap(ProcessHeap, 0, Size * sizeof(WCHAR));
              if (Str == NULL)
                return FALSE;

              SpInfGetStringField(Context, 5, Str, Size, NULL);
            }
        }

      if (Type == REG_DWORD)
        {
          ULONG dw = Str ? wcstoul (Str, NULL, 0) : 0;

          DPRINT("setting dword %wZ to %lx\n", ValueName, dw);

          Status = NtSetValueKey (KeyHandle,
                         ValueName,
                         0,
                         Type,
                         (PVOID)&dw,
                         sizeof(ULONG));
        }
      else
        {
          DPRINT("setting value %wZ to %S\n", ValueName, Str);

          if (Str)
            {
              Status = NtSetValueKey (KeyHandle,
                             ValueName,
                             0,
                             Type,
                             (PVOID)Str,
                             Size * sizeof(WCHAR));
            }
          else
            {
              Status = NtSetValueKey (KeyHandle,
                             ValueName,
                             0,
                             Type,
                             (PVOID)&EmptyStr,
                             sizeof(WCHAR));
            }
        }
      RtlFreeHeap (ProcessHeap, 0, Str);
    }
  else  /* get the binary data */
    {
      PUCHAR Data = NULL;

      if (!SpInfGetBinaryField(Context, 5, NULL, 0, &Size))
        Size = 0;

      if (Size)
        {
          Data = (unsigned char*) RtlAllocateHeap(ProcessHeap, 0, Size);
          if (Data == NULL)
            return FALSE;

          DPRINT("setting binary data %wZ len %lu\n", ValueName, Size);
          SpInfGetBinaryField(Context, 5, Data, Size, NULL);
        }

      Status = NtSetValueKey (KeyHandle,
                     ValueName,
                     0,
                     Type,
                     (PVOID)Data,
                     Size);

      RtlFreeHeap (ProcessHeap, 0, Data);
    }

  return NT_SUCCESS(Status);
}

/***********************************************************************
 *            registry_callback
 *
 * Called once for each AddReg and DelReg entry in a given section.
 */
static BOOLEAN
registry_callback(HINF hInf, PCWSTR Section, BOOLEAN Delete)
{
    NTSTATUS Status;
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING Name, Value;
    PUNICODE_STRING ValuePtr;
    UINT Flags;
    WCHAR Buffer[MAX_INF_STRING_LENGTH];

    INFCONTEXT Context;
    PCWSTR RootKeyName;
    HANDLE RootKeyHandle, KeyHandle;
    BOOLEAN Ok;

    Ok = SpInfFindFirstLine(hInf, Section, NULL, &Context);
    if (!Ok)
        return TRUE; /* Don't fail if the section isn't present */

    for (;Ok; Ok = SpInfFindNextLine(&Context, &Context))
    {
        /* get root */
        if (!SpInfGetStringField(&Context, 1, Buffer, sizeof(Buffer)/sizeof(WCHAR), NULL))
            continue;
        RootKeyHandle = GetRootKeyByName(Buffer, &RootKeyName);
        if (!RootKeyHandle)
        {
            if (!_wcsicmp(Buffer, L"HKLM") || !_wcsicmp(Buffer, L"HKU") ||
                !_wcsicmp(Buffer, L"HKCR") || !_wcsicmp(Buffer, L"HKCU"))
                return FALSE;
            continue;
        }

        /* get key */
        if (!SpInfGetStringField(&Context, 2, Buffer, sizeof(Buffer)/sizeof(WCHAR), NULL))
            *Buffer = 0;

        DPRINT("KeyName: <%S\\%S>\n", RootKeyName, Buffer);

        /* get flags */
        if (!SpInfGetIntField(&Context, 4, (PINT)&Flags))
            Flags = 0;

        DPRINT("Flags: %lx\n", Flags);

        RtlInitUnicodeString(&Name, Buffer);
        InitializeObjectAttributes(&ObjectAttributes,
                                   &Name,
                                   OBJ_CASE_INSENSITIVE,
                                   RootKeyHandle,
                                   NULL);

        if (Delete || (Flags & FLG_ADDREG_OVERWRITEONLY))
        {
            Status = NtOpenKey(&KeyHandle,
                               KEY_ALL_ACCESS,
                               &ObjectAttributes);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("NtOpenKey(%wZ) failed (Status %lx)\n", &Name, Status);
                if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
                    continue;  /* ignore only missing keys */
                return FALSE;
            }
        }
        else
        {
            Status = CreateNestedKey(&KeyHandle,
                                     KEY_ALL_ACCESS,
                                     &ObjectAttributes,
                                     REG_OPTION_NON_VOLATILE);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("CreateNestedKey(%wZ) failed (Status %lx)\n", &Name, Status);
                return FALSE;
            }
        }

        /* get value name */
        if (SpInfGetStringField(&Context, 3, Buffer, sizeof(Buffer)/sizeof(WCHAR), NULL))
        {
            RtlInitUnicodeString(&Value, Buffer);
            ValuePtr = &Value;
        }
        else
        {
            ValuePtr = NULL;
        }

        /* and now do it */
        if (!do_reg_operation(KeyHandle, ValuePtr, &Context, Flags))
        {
            NtClose(KeyHandle);
            return FALSE;
        }

        NtClose(KeyHandle);
    }

    return TRUE;
}

BOOLEAN
ImportRegistryFile(
    IN PCWSTR SourcePath,
    IN PCWSTR FileName,
    IN PCWSTR Section,
    IN LCID LocaleId,
    IN BOOLEAN Delete)
{
    HINF hInf;
    UINT ErrorLine;
    WCHAR FileNameBuffer[MAX_PATH];

    WCHAR ArchitectureSection[MAX_INF_STRING_LENGTH];
    INFCONTEXT Context;

    if (!SourcePath || !FileName || !*FileName || !Section || !*Section ||
        !NT_SUCCESS(CombinePaths(FileNameBuffer, ARRAYSIZE(FileNameBuffer), 2,
                                SourcePath, FileName)) ||
        !NT_SUCCESS(RtlStringCchPrintfW(ArchitectureSection, ARRAYSIZE(ArchitectureSection),
                                       L"%s.NT" INF_ARCH, Section)))
        return FALSE;

    hInf = SpInfOpenInfFile(FileNameBuffer, NULL, INF_STYLE_WIN4, LocaleId, &ErrorLine);
    if (hInf == INVALID_HANDLE_VALUE)
    {
        DPRINT1("SpInfOpenInfFile(%S) failed at line %u\n", FileNameBuffer, ErrorLine);
        return FALSE;
    }

    if (!SpInfFindFirstLine(hInf, Section, NULL, &Context) ||
        !registry_callback(hInf, Section, Delete) ||
        !registry_callback(hInf, ArchitectureSection, Delete))
    {
        DPRINT1("Registry import failed: %S [%S]\n", FileNameBuffer, Section);
        SpInfCloseInfFile(hInf);
        return FALSE;
    }

    SpInfCloseInfFile(hInf);
    return TRUE;
}


typedef enum _HIVE_UPDATE_STATE
{
    Create, // Create a new hive file and save possibly existing old one with a .old extension.
    Repair, // Re-create a new hive file and save possibly existing old one with a .brk extension.
    Update  // Hive update, do not need to be recreated.
} HIVE_UPDATE_STATE;

typedef struct _HIVE_LIST_ENTRY
{
    PCWSTR HiveName;            // HiveFileName;
    PCWSTR HiveRegistryPath;    // HiveRegMountPoint;
    HANDLE PredefKeyHandle;
    PCWSTR RegSymLink;
    HIVE_UPDATE_STATE State;
    // PUCHAR SecurityDescriptor;
    // ULONG  SecurityDescriptorLength;
} HIVE_LIST_ENTRY, *PHIVE_LIST_ENTRY;

#define NUMBER_OF_STANDARD_REGISTRY_HIVES   3

HIVE_LIST_ENTRY RegistryHives[/*NUMBER_OF_STANDARD_REGISTRY_HIVES*/] =
{
    { L"SYSTEM"  , SETUP_SYSTEM_MOUNT  , HKEY_LOCAL_MACHINE, L"SYSTEM"  , Create /* , SystemSecurity  , sizeof(SystemSecurity)   */ },
    { L"SOFTWARE", L"\\Registry\\Machine\\USetup_SOFTWARE", HKEY_LOCAL_MACHINE, L"SOFTWARE", Create /* , SoftwareSecurity, sizeof(SoftwareSecurity) */ },
    { L"DEFAULT" , L"\\Registry\\User\\USetup_DEFAULT"    , HKEY_USERS        , L".DEFAULT", Create /* , SystemSecurity  , sizeof(SystemSecurity)   */ },

//  { L"BCD"     , L"\\Registry\\Machine\\USetup_BCD", HKEY_LOCAL_MACHINE, L"BCD00000000", Create /* , BcdSecurity     , sizeof(BcdSecurity)      */ },
};
C_ASSERT(_countof(RegistryHives) == NUMBER_OF_STANDARD_REGISTRY_HIVES);

#define NUMBER_OF_SECURITY_REGISTRY_HIVES   2

/** These hives are created by LSASS during 2nd stage setup */
HIVE_LIST_ENTRY SecurityRegistryHives[/*NUMBER_OF_SECURITY_REGISTRY_HIVES*/] =
{
    { L"SAM"     , L"\\Registry\\Machine\\USetup_SAM"     , HKEY_LOCAL_MACHINE, L"SAM"     , Create /* , SystemSecurity  , sizeof(SystemSecurity)   */ },
    { L"SECURITY", L"\\Registry\\Machine\\USetup_SECURITY", HKEY_LOCAL_MACHINE, L"SECURITY", Create /* , NULL            , 0                        */ },
};
C_ASSERT(_countof(SecurityRegistryHives) == NUMBER_OF_SECURITY_REGISTRY_HIVES);


/* Only missing or demonstrably invalid hive files are repair candidates.
 * An access, sharing, I/O or unload failure is not evidence of corruption. */
static BOOLEAN
IsHiveRepairCandidate(NTSTATUS Status)
{
    return Status == STATUS_REGISTRY_CORRUPT ||
           Status == STATUS_NOT_REGISTRY_FILE ||
           Status == STATUS_OBJECT_NAME_NOT_FOUND ||
           Status == STATUS_OBJECT_PATH_NOT_FOUND ||
           Status == STATUS_NO_SUCH_FILE;
}

NTSTATUS
VerifyRegistryHives(
    IN PUNICODE_STRING NtSystemRoot,
    OUT PBOOLEAN ShouldRepairRegistry)
{
    NTSTATUS Status;
    BOOLEAN PrivilegeSet[2] = {FALSE, FALSE};
    UINT i;

    /* Suppose first the registry hives do not have to be fully recreated */
    *ShouldRepairRegistry = FALSE;

    /* Acquire restore privilege */
    Status = RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, TRUE, FALSE, &PrivilegeSet[0]);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE) failed (Status 0x%08lx)\n", Status);
        /* Exit prematurely here.... */
        return Status;
    }

    /* Acquire backup privilege */
    Status = RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, TRUE, FALSE, &PrivilegeSet[1]);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE) failed (Status 0x%08lx)\n", Status);
        RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, PrivilegeSet[0], FALSE, &PrivilegeSet[0]);
        /* Exit prematurely here.... */
        return Status;
    }

    for (i = 0; i < ARRAYSIZE(RegistryHives); ++i)
    {
        Status = VerifyRegistryHive(NtSystemRoot, RegistryHives[i].HiveName);
        if (!NT_SUCCESS(Status))
        {
            if (!IsHiveRepairCandidate(Status))
                goto RestorePrivileges;
            DPRINT1("Registry hive '%S' needs repair!\n", RegistryHives[i].HiveName);
            RegistryHives[i].State = Repair;
            *ShouldRepairRegistry = TRUE;
        }
        else
        {
            RegistryHives[i].State = Update;
        }
    }

    /** These hives are created by LSASS during 2nd stage setup */
    for (i = 0; i < ARRAYSIZE(SecurityRegistryHives); ++i)
    {
        Status = VerifyRegistryHive(NtSystemRoot, SecurityRegistryHives[i].HiveName);
        if (!NT_SUCCESS(Status))
        {
            if (!IsHiveRepairCandidate(Status))
                goto RestorePrivileges;
            DPRINT1("Registry hive '%S' needs repair!\n", SecurityRegistryHives[i].HiveName);
            SecurityRegistryHives[i].State = Repair;
            /*
             * Note that it's not the role of the 1st-stage installer to fix
             * the security hives. This should be done at 2nd-stage installation
             * by LSASS.
             */
        }
        else
        {
            SecurityRegistryHives[i].State = Update;
        }
    }

    /* Reset the status (we succeeded in checking all the hives) */
    Status = STATUS_SUCCESS;

RestorePrivileges:
    /* Remove restore and backup privileges */
    RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, PrivilegeSet[1], FALSE, &PrivilegeSet[1]);
    RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, PrivilegeSet[0], FALSE, &PrivilegeSet[0]);

    return Status;
}

/* Track only keys and mounts owned by this invocation. Never unload a
 * hive just because an attempt to mount it failed. */
static BOOLEAN MountedHives[NUMBER_OF_STANDARD_REGISTRY_HIVES];
static BOOLEAN LinkedHives[NUMBER_OF_STANDARD_REGISTRY_HIVES];
static BOOLEAN ControlSetLink;
static BOOLEAN SetupRootsActive;

static NTSTATUS
CreateSetupRoot(PCWSTR Path, PHANDLE Root)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    ULONG Disposition;
    HANDLE Key = NULL;
    NTSTATUS Status;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateKey(&Key, KEY_ALL_ACCESS, &Attributes, 0, NULL,
                         REG_OPTION_VOLATILE, &Disposition);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Disposition != REG_CREATED_NEW_KEY)
    {
        NtClose(Key);
        return STATUS_OBJECT_NAME_COLLISION;
    }
    *Root = Key;
    return STATUS_SUCCESS;
}

static NTSTATUS
OpenSetupSubkey(HANDLE Root, PCWSTR Path, BOOLEAN Create, PHANDLE Key)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, Root, NULL);
    if (Create)
        return CreateNestedKey(Key, KEY_ALL_ACCESS, &Attributes, REG_OPTION_NON_VOLATILE);
    return NtOpenKey(Key, KEY_ALL_ACCESS, &Attributes);
}

/* Record the first failure while attempting every independent cleanup. */
static VOID
RecordRegistryFailure(PNTSTATUS First, NTSTATUS Status)
{
    if (NT_SUCCESS(*First) && !NT_SUCCESS(Status))
        *First = Status;
}

NTSTATUS
RegCleanupRegistryEx(IN PUNICODE_STRING NtSystemRoot, IN BOOLEAN SaveHives)
{
    NTSTATUS First = STATUS_SUCCESS, Status;
    BOOLEAN Restore, Backup;
    UINT i;
    HANDLE Machine = RootKeys[GetPredefKeyIndex(HKEY_LOCAL_MACHINE)].Handle;
    HANDLE Users = RootKeys[GetPredefKeyIndex(HKEY_USERS)].Handle;
    HANDLE Key;
    WCHAR Source[MAX_PATH], Destination[MAX_PATH];

    if (!SetupRootsActive)
        return STATUS_SUCCESS;

    Status = RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, TRUE, FALSE, &Restore);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, TRUE, FALSE, &Backup);
    if (!NT_SUCCESS(Status))
    {
        RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, Restore, FALSE, &Restore);
        return Status;
    }

    /* HKCR and HKCU refer to actual keys INSIDE the target hives. Close,
     * never delete them, before trying a normal hive unload. */
    i = GetPredefKeyIndex(HKEY_CLASSES_ROOT);
    if (RootKeys[i].Handle)
    {
        NtClose(RootKeys[i].Handle);
        RootKeys[i].Handle = NULL;
    }
    i = GetPredefKeyIndex(HKEY_CURRENT_USER);
    if (RootKeys[i].Handle)
    {
        NtClose(RootKeys[i].Handle);
        RootKeys[i].Handle = NULL;
    }

    if (ControlSetLink)
    {
        Status = DeleteSymLinkKey(NULL, SETUP_CONTROLSET_LINK);
        if (!NT_SUCCESS(Status))
            DPRINT1("Delete temporary CurrentControlSet link failed: 0x%08lx\n", Status);
        RecordRegistryFailure(&First, Status);
        if (NT_SUCCESS(Status))
            ControlSetLink = FALSE;
    }

    for (i = 0; i < ARRAYSIZE(RegistryHives); ++i)
    {
        HANDLE Root = RootKeys[GetPredefKeyIndex(RegistryHives[i].PredefKeyHandle)].Handle;
        BOOLEAN SystemHive = i == 0; /* SYSTEM is the first standard hive. */

        if (LinkedHives[i])
        {
            Status = DeleteSymLinkKey(Root, RegistryHives[i].RegSymLink);
            if (!NT_SUCCESS(Status))
                DPRINT1("Delete registry alias %S failed: 0x%08lx\n",
                        RegistryHives[i].RegSymLink, Status);
            RecordRegistryFailure(&First, Status);
            if (NT_SUCCESS(Status))
                LinkedHives[i] = FALSE;
        }

        /* Flush the actual mount, not a temporary alias that might already
         * be gone after a partial cleanup. Never unload while our links
         * still refer to the hive. Keep ownership for a later retry. */
        if (MountedHives[i] && !LinkedHives[i] && !(SystemHive && ControlSetLink))
        {
            if (SaveHives)
            {
                Key = NULL;
                Status = OpenSetupSubkey(NULL, RegistryHives[i].HiveRegistryPath, FALSE, &Key);
                if (NT_SUCCESS(Status))
                {
                    Status = NtFlushKey(Key);
                    NtClose(Key);
                }
                if (!NT_SUCCESS(Status))
                    DPRINT1("Flush target hive %S failed: 0x%08lx\n", RegistryHives[i].HiveName, Status);
                RecordRegistryFailure(&First, Status);
            }

            Status = DisconnectRegistry(NULL, RegistryHives[i].HiveRegistryPath, 0);
            if (!NT_SUCCESS(Status))
                DPRINT1("Unload target hive %S failed: 0x%08lx\n", RegistryHives[i].HiveName, Status);
            RecordRegistryFailure(&First, Status);
            if (NT_SUCCESS(Status))
                MountedHives[i] = FALSE;
        }
    }

    if (Machine && !LinkedHives[0] && !LinkedHives[1])
    {
        Status = NtDeleteKey(Machine);
        if (!NT_SUCCESS(Status))
            DPRINT1("Delete Setup machine root failed: 0x%08lx\n", Status);
        RecordRegistryFailure(&First, Status);
        if (NT_SUCCESS(Status))
        {
            NtClose(Machine);
            RootKeys[GetPredefKeyIndex(HKEY_LOCAL_MACHINE)].Handle = NULL;
        }
    }
    if (Users && !LinkedHives[2])
    {
        Status = NtDeleteKey(Users);
        if (!NT_SUCCESS(Status))
            DPRINT1("Delete Setup user root failed: 0x%08lx\n", Status);
        RecordRegistryFailure(&First, Status);
        if (NT_SUCCESS(Status))
        {
            NtClose(Users);
            RootKeys[GetPredefKeyIndex(HKEY_USERS)].Handle = NULL;
        }
    }

    /* The saved copies must reflect the completed and unloaded primary
     * hives. Do not publish them on an import or unload failure. */
    if (SaveHives && NT_SUCCESS(First))
    {
        for (i = 0; i < ARRAYSIZE(RegistryHives); ++i)
        {
            Status = CombinePaths(Source, ARRAYSIZE(Source), 3,
                                 NtSystemRoot->Buffer, L"System32\\config", RegistryHives[i].HiveName);
            if (NT_SUCCESS(Status))
                Status = RtlStringCchPrintfW(Destination, ARRAYSIZE(Destination), L"%s.sav", Source);
            if (NT_SUCCESS(Status))
                Status = SetupCopyFile(Source, Destination, FALSE);
            RecordRegistryFailure(&First, Status);
        }
    }

    /* If cleanup failed, keep ownership information for a retry rather
     * than accidentally reusing or destroying another mount. */
    SetupRootsActive = ControlSetLink ||
        RootKeys[GetPredefKeyIndex(HKEY_LOCAL_MACHINE)].Handle != NULL ||
        RootKeys[GetPredefKeyIndex(HKEY_USERS)].Handle != NULL;
    for (i = 0; i < ARRAYSIZE(RegistryHives); ++i)
        SetupRootsActive = SetupRootsActive || MountedHives[i] || LinkedHives[i];

    RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, Backup, FALSE, &Backup);
    RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, Restore, FALSE, &Restore);
    return First;
}

VOID
RegCleanupRegistry(IN PUNICODE_STRING NtSystemRoot)
{
    NTSTATUS Status = RegCleanupRegistryEx(NtSystemRoot, TRUE);
    if (!NT_SUCCESS(Status))
        DPRINT1("RegCleanupRegistry failed: 0x%08lx\n", Status);
}

NTSTATUS
RegInitializeRegistry(IN PUNICODE_STRING NtSystemRoot)
{
    NTSTATUS Status, Cleanup;
    HANDLE Proto = NULL, Key = NULL;
    HANDLE *Machine = &RootKeys[GetPredefKeyIndex(HKEY_LOCAL_MACHINE)].Handle;
    HANDLE *Users = &RootKeys[GetPredefKeyIndex(HKEY_USERS)].Handle;
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    BOOLEAN Restore, Backup;
    ULONG Disposition;
    UINT i;
    WCHAR Config[MAX_PATH];

    if (SetupRootsActive)
    {
        Status = RegCleanupRegistryEx(NtSystemRoot, FALSE);
        if (!NT_SUCCESS(Status) || SetupRootsActive)
            return NT_SUCCESS(Status) ? STATUS_DEVICE_BUSY : Status;
    }

    Status = CombinePaths(Config, ARRAYSIZE(Config), 2,
                          NtSystemRoot->Buffer, L"System32\\config");
    if (!NT_SUCCESS(Status))
        return Status;
    if (!DoesDirExist(NULL, Config))
    {
        Status = SetupCreateDirectory(Config);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    Status = RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, TRUE, FALSE, &Restore);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, TRUE, FALSE, &Backup);
    if (!NT_SUCCESS(Status))
    {
        RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, Restore, FALSE, &Restore);
        return Status;
    }

    /* Fresh installation is independent of prior VerifyRegistryHives calls. */
    SetupRootsActive = TRUE;
    RtlInitUnicodeString(&Name, L"\\Registry\\Machine\\SYSTEM\\$$$PROTO.HIV");
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateKey(&Proto, KEY_ALL_ACCESS, &Attributes, 0, NULL,
                         REG_OPTION_NON_VOLATILE, &Disposition);
    if (!NT_SUCCESS(Status))
        goto Quit;
    if (Disposition != REG_CREATED_NEW_KEY)
    {
        NtClose(Proto);
        Proto = NULL;
        Status = STATUS_OBJECT_NAME_COLLISION;
        goto Quit;
    }

    for (i = 0; i < ARRAYSIZE(RegistryHives); ++i)
    {
        RegistryHives[i].State = Create;
        Status = CreateRegistryFile(NtSystemRoot, RegistryHives[i].HiveName, TRUE, Proto);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("CreateRegistryFile(%S) failed: 0x%08lx\n", RegistryHives[i].HiveName, Status);
            goto Quit;
        }
    }
    Status = NtDeleteKey(Proto);
    NtClose(Proto);
    Proto = NULL;
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = CreateSetupRoot(L"\\Registry\\Machine\\SYSTEM\\USetup_Machine", Machine);
    if (!NT_SUCCESS(Status))
        goto Quit;
    Status = CreateSetupRoot(L"\\Registry\\Machine\\SYSTEM\\USetup_User", Users);
    if (!NT_SUCCESS(Status))
        goto Quit;

    for (i = 0; i < ARRAYSIZE(RegistryHives); ++i)
    {
        Status = ConnectRegistry(NULL, RegistryHives[i].HiveRegistryPath,
                                 NtSystemRoot, RegistryHives[i].HiveName);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("ConnectRegistry(%S) failed: 0x%08lx\n", RegistryHives[i].HiveName, Status);
            goto Quit;
        }
        MountedHives[i] = TRUE;
        Status = CreateSymLinkKey(RootKeys[GetPredefKeyIndex(RegistryHives[i].PredefKeyHandle)].Handle,
                                  RegistryHives[i].RegSymLink,
                                  RegistryHives[i].HiveRegistryPath);
        if (!NT_SUCCESS(Status))
            goto Quit;
        LinkedHives[i] = TRUE;
    }

    Status = OpenSetupSubkey(*Users, L".DEFAULT", FALSE,
                             &RootKeys[GetPredefKeyIndex(HKEY_CURRENT_USER)].Handle);
    if (!NT_SUCCESS(Status))
        goto Quit;
    Status = OpenSetupSubkey(*Machine, L"SOFTWARE\\Classes", TRUE,
                             &RootKeys[GetPredefKeyIndex(HKEY_CLASSES_ROOT)].Handle);
    if (!NT_SUCCESS(Status))
        goto Quit;
    Status = OpenSetupSubkey(*Machine, L"SYSTEM\\ControlSet001", TRUE, &Key);
    if (!NT_SUCCESS(Status))
        goto Quit;
    NtClose(Key);
    Status = CreateSymLinkKey(NULL, SETUP_CONTROLSET_LINK, SETUP_CONTROLSET_TARGET);
    if (NT_SUCCESS(Status))
        ControlSetLink = TRUE;

Quit:
    if (Proto)
    {
        NtDeleteKey(Proto);
        NtClose(Proto);
    }
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Registry initialization failed: 0x%08lx\n", Status);
        Cleanup = RegCleanupRegistryEx(NtSystemRoot, FALSE);
        if (!NT_SUCCESS(Cleanup))
            DPRINT1("Registry initialization cleanup failed: 0x%08lx\n", Cleanup);
    }
    RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, Backup, FALSE, &Backup);
    RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, Restore, FALSE, &Restore);
    return Status;
}

/* EOF */

/* Upgrade migration uses real offline hives, never the dummy repair roots.
 * Only OS service registration fields and explicitly owned product entries
 * are imported. Account, device, profile and application settings are excluded. */
/* Product identity belongs to the installed OS. Preserve the original
 * value type, bytes and absence in every migrated control set. This guard
 * is independent of INF flags and the migration allowlist. */
static BOOLEAN
IsPreservedUpgradeProductValue(PCWSTR Value)
{
    return !_wcsicmp(Value, L"ReportAsWorkstation") ||
           !_wcsicmp(Value, L"ProductType") ||
           !_wcsicmp(Value, L"ProductSuite");
}

/* Keep this allowlist restricted to the built-in password provider from
 * hivesft.inf. Do not import third-party COM classes or authentication policy. */
static BOOLEAN
IsUpgradeCredentialProviderValue(PCWSTR Key, PCWSTR Value)
{
#define PASSWORD_CLSID L"{9C3A9F90-087D-4B15-B4CF-734FDBBB5D7E}"
    static const WCHAR Provider[] =
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\Credential Providers\\" PASSWORD_CLSID;
    static const WCHAR Filter[] =
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\Credential Provider Filters\\" PASSWORD_CLSID;
    static const WCHAR Policy[] = L"SOFTWARE\\RC95\\CredentialProviders\\" PASSWORD_CLSID;
    static const WCHAR Class[] = L"SOFTWARE\\Classes\\CLSID\\" PASSWORD_CLSID;
    static const WCHAR Server[] = L"SOFTWARE\\Classes\\CLSID\\" PASSWORD_CLSID L"\\InprocServer32";
#undef PASSWORD_CLSID

    if (!_wcsicmp(Key, Policy))
        return !_wcsicmp(Value, L"Enabled");
    if (!_wcsicmp(Key, Server))
        return !*Value || !_wcsicmp(Value, L"ThreadingModel");
    return !*Value && (!_wcsicmp(Key, Provider) ||
                       !_wcsicmp(Key, Filter) ||
                       !_wcsicmp(Key, Class));
}

/* The WOW64 media INF contains only these key-creation directives.
 * Do not import values or arbitrary descendants from the guest view. */
static BOOLEAN
IsUpgradeWow64Key(PCWSTR Key, PCWSTR Value, ULONG Flags)
{
    if (*Value || Flags != FLG_ADDREG_KEYONLY)
        return FALSE;

    return !_wcsicmp(Key, L"SOFTWARE\\Wow6432Node") ||
           !_wcsicmp(Key, L"SOFTWARE\\Classes\\Wow6432Node") ||
           !_wcsicmp(Key, L"SOFTWARE\\Classes\\Wow6432Node\\CLSID") ||
           !_wcsicmp(Key, L"SOFTWARE\\Classes\\Wow6432Node\\Interface") ||
           !_wcsicmp(Key, L"SOFTWARE\\Classes\\Wow6432Node\\TypeLib");
}

static BOOLEAN
UpgradeRegistrySection(HINF Inf, PCWSTR Section, HANDLE System, HANDLE Software,
                       ULONG ControlSet)
{
    INFCONTEXT Line;
    WCHAR Root[16], Key[MAX_INF_STRING_LENGTH], Value[MAX_INF_STRING_LENGTH];
    WCHAR Target[MAX_INF_STRING_LENGTH];
    static const PCWSTR Fields[] = {
        L"Type", L"ImagePath", L"ErrorControl", L"Group",
        L"DisplayName", L"Description", L"Start", L"ServiceDll"
    };
    static const WCHAR ServicePrefix[] = L"SYSTEM\\CurrentControlSet\\Services\\";
    static const WCHAR ProductPrefix[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    HANDLE Hive, Handle;
    UNICODE_STRING Name, ValueName;
    OBJECT_ATTRIBUTES Attributes;
    ULONG Flags, i, Needed;
    NTSTATUS Status;
    BOOLEAN Allowed;
    PCWSTR Tail, Slash;

    if (!SpInfFindFirstLine(Inf, Section, NULL, &Line)) return TRUE;
    do
    {
        if (!SpInfGetStringField(&Line, 1, Root, ARRAYSIZE(Root), NULL) ||
            _wcsicmp(Root, L"HKLM") ||
            !SpInfGetStringField(&Line, 2, Key, ARRAYSIZE(Key), NULL) ||
            !SpInfGetStringField(&Line, 3, Value, ARRAYSIZE(Value), NULL))
            continue;
        /* Never import product identity defaults during an upgrade. */
        if (IsPreservedUpgradeProductValue(Value))
            continue;
        Flags = 0;
        SpInfGetIntField(&Line, 4, (PINT)&Flags);
        if (IsUpgradeWow64Key(Key, Value, Flags))
        {
            /* The merged registry.inf includes this section only on media
             * with controlled WOW64 startup. Retain all existing values. */
            RtlInitUnicodeString(&Name, Key + 9); /* Strip SOFTWARE\\ */
            InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE,
                                       Software, NULL);
            Status = CreateNestedKey(&Handle, KEY_ALL_ACCESS, &Attributes,
                                     REG_OPTION_NON_VOLATILE);
            if (!NT_SUCCESS(Status)) return FALSE;
            NtClose(Handle);
            continue;
        }
        if (Flags & (FLG_ADDREG_DELVAL | FLG_ADDREG_APPEND | FLG_ADDREG_KEYONLY))
            continue;
        if (!_wcsnicmp(Key, ServicePrefix, ARRAYSIZE(ServicePrefix)-1))
        {
            Tail = Key + ARRAYSIZE(ServicePrefix)-1;
            if (!*Tail) continue;
            Slash = wcschr(Tail, L'\\');
            if (Slash && (_wcsicmp(Slash, L"\\Parameters") ||
                          _wcsicmp(Value, L"ServiceDll"))) continue;
            Allowed = FALSE;
            for (i = 0; i < ARRAYSIZE(Fields); ++i)
                if (!_wcsicmp(Value, Fields[i])) Allowed = TRUE;
            if (!Allowed) continue;
            if (!NT_SUCCESS(RtlStringCchPrintfW(Target, ARRAYSIZE(Target),
                                                L"ControlSet%03lu\\Services\\%s",
                                                ControlSet, Tail))) return FALSE;
            Hive = System;
        }
        else if (!_wcsicmp(Key, ProductPrefix) &&
                 (!_wcsicmp(Value, L"CurrentVersion") ||
                  !_wcsicmp(Value, L"CurrentBuildNumber") ||
                  !_wcsicmp(Value, L"CurrentBuild") ||
                  !_wcsicmp(Value, L"BuildLab") ||
                  !_wcsicmp(Value, L"BuildLabEx")))
        {
            if (!NT_SUCCESS(RtlStringCchCopyW(Target, ARRAYSIZE(Target), Key + 9)))
                return FALSE;
            Hive = Software;
        }
        else if (IsUpgradeCredentialProviderValue(Key, Value))
        {
            if (!NT_SUCCESS(RtlStringCchCopyW(Target, ARRAYSIZE(Target), Key + 9)))
                return FALSE;
            Hive = Software;
        }
        else continue;
        RtlInitUnicodeString(&Name, Target);
        InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, Hive, NULL);
        Status = CreateNestedKey(&Handle, KEY_ALL_ACCESS, &Attributes, REG_OPTION_NON_VOLATILE);
        if (!NT_SUCCESS(Status)) return FALSE;
        RtlInitUnicodeString(&ValueName, Value);
        /* Keep administrator-selected startup modes and explicit no-clobber values. */
        if (!_wcsicmp(Value, L"Start") ||
            (!_wcsicmp(Value, L"Enabled") && IsUpgradeCredentialProviderValue(Key, Value)) ||
            (Flags & FLG_ADDREG_NOCLOBBER))
        {
            Status = NtQueryValueKey(Handle, &ValueName, KeyValueBasicInformation,
                                     NULL, 0, &Needed);
            if (Status == STATUS_BUFFER_TOO_SMALL || Status == STATUS_BUFFER_OVERFLOW ||
                NT_SUCCESS(Status))
            {
                NtClose(Handle);
                continue;
            }
            if (Status != STATUS_OBJECT_NAME_NOT_FOUND)
            {
                NtClose(Handle);
                return FALSE;
            }
        }
        Allowed = do_reg_operation(Handle, &ValueName, &Line, Flags);
        NtClose(Handle);
        if (!Allowed) return FALSE;
    } while (SpInfFindNextLine(&Line, &Line));
    return TRUE;
}


/*
 * Second-stage handoff goes into the installed OS hive, not the
 * live SYSTEM hive used by the first-stage installer.
 */
NTSTATUS
SetOfflineSetupProgress(PUNICODE_STRING Root, BOOLEAN Upgrade)
{
    static const WCHAR Mount[] = L"\\Registry\\Machine\\USetup_StageHandoff";
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Hive = NULL, Key = NULL;
    BOOLEAN Restore, Mounted = FALSE;
    NTSTATUS Status, Unload;
    ULONG Disposition;
    ULONG Enabled = 1, Disabled = 0;
    static const WCHAR SetupCommand[] = L"\"%SystemRoot%\\system32\\setup.exe\" -newsetup";

    if (!Root || !Root->Buffer)
        return STATUS_INVALID_PARAMETER;

    Status = RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, TRUE, FALSE, &Restore);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ConnectRegistry(NULL, Mount, Root, L"SYSTEM");
    if (!NT_SUCCESS(Status))
        goto RestorePrivilege;
    Mounted = TRUE;

    RtlInitUnicodeString(&Name, Mount);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenKey(&Hive, KEY_CREATE_SUB_KEY, &Attributes);
    if (!NT_SUCCESS(Status))
        goto Done;

    RtlInitUnicodeString(&Name, L"Setup");
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, Hive, NULL);
    Status = NtCreateKey(&Key, KEY_SET_VALUE, &Attributes, 0, NULL,
                         REG_OPTION_NON_VOLATILE, &Disposition);
    if (!NT_SUCCESS(Status))
        goto Done;

    RtlInitUnicodeString(&Name, L"SystemSetupInProgress");
    Status = NtSetValueKey(Key, &Name, 0, REG_DWORD,
                           Upgrade ? &Disabled : &Enabled, sizeof(Enabled));
    if (!NT_SUCCESS(Status))
        goto Done;

    RtlInitUnicodeString(&Name, L"UpgradeInProgress");
    Status = NtSetValueKey(Key, &Name, 0, REG_DWORD,
                           Upgrade ? &Enabled : &Disabled, sizeof(Enabled));
    if (!NT_SUCCESS(Status))
        goto Done;

    /* Winlogon gates second-stage launch on SetupType, not the progress
     * markers. Rearm both fresh and upgrade installs, using the installed
     * system directory rather than PATH or a stale previous command. */
    RtlInitUnicodeString(&Name, L"CmdLine");
    Status = NtSetValueKey(Key, &Name, 0, REG_EXPAND_SZ,
                           (PVOID)SetupCommand, sizeof(SetupCommand));
    if (!NT_SUCCESS(Status))
        goto Done;

    RtlInitUnicodeString(&Name, L"SetupType");
    Status = NtSetValueKey(Key, &Name, 0, REG_DWORD, &Enabled, sizeof(Enabled));
    if (NT_SUCCESS(Status))
        Status = NtFlushKey(Key);

Done:
    if (Key) NtClose(Key);
    if (Hive) NtClose(Hive);
    if (Mounted)
    {
        Unload = DisconnectRegistry(NULL, Mount, 0);
        if (NT_SUCCESS(Status))
            Status = Unload;
    }
RestorePrivilege:
    RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, Restore, FALSE, &Restore);
    return Status;
}

NTSTATUS
MigrateUpgradeRegistry(PUNICODE_STRING Root, PCWSTR Source, LCID Locale)
{
    static const WCHAR SystemMount[] = L"\\Registry\\Machine\\USetup_UpgradeSystem";
    static const WCHAR SoftwareMount[] = L"\\Registry\\Machine\\USetup_UpgradeSoftware";
    HANDLE System = NULL, Software = NULL, Select = NULL;
    BOOLEAN Restore, Backup, MountedSystem = FALSE, MountedSoftware = FALSE;
    NTSTATUS Status, Unload;
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    ULONG Needed, ControlSet, Index, Previous;
    UINT ErrorLine;
    union { KEY_VALUE_PARTIAL_INFORMATION Info; UCHAR Bytes[64]; } Data;
    static const PCWSTR SelectValues[] = { L"Default", L"Current", L"LastKnownGood" };
    /* ARRAYSIZE uses a GNU statement expression in C and is not an ICE. */
    ULONG ControlSets[RTL_NUMBER_OF_V1(SelectValues)] = {0};
    WCHAR Path[MAX_PATH];
    HINF Inf = INVALID_HANDLE_VALUE;

    if (!Root || !Root->Buffer || !Root->Length || !Source || !*Source)
        return STATUS_INVALID_PARAMETER;

    Status = RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, TRUE, FALSE, &Restore);
    if (!NT_SUCCESS(Status)) return Status;
    Status = RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, TRUE, FALSE, &Backup);
    if (!NT_SUCCESS(Status)) goto RestorePrivilege;
    Status = ConnectRegistry(NULL, SystemMount, Root, L"SYSTEM");
    if (!NT_SUCCESS(Status)) goto Done;
    MountedSystem = TRUE;
    Status = ConnectRegistry(NULL, SoftwareMount, Root, L"SOFTWARE");
    if (!NT_SUCCESS(Status)) goto Done;
    MountedSoftware = TRUE;
    RtlInitUnicodeString(&Name, SystemMount);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenKey(&System, KEY_ALL_ACCESS, &Attributes);
    if (!NT_SUCCESS(Status)) goto Done;
    RtlInitUnicodeString(&Name, SoftwareMount);
    Status = NtOpenKey(&Software, KEY_ALL_ACCESS, &Attributes);
    if (!NT_SUCCESS(Status)) goto Done;
    RtlInitUnicodeString(&Name, L"Select");
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, System, NULL);
    Status = NtOpenKey(&Select, KEY_QUERY_VALUE, &Attributes);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = CombinePaths(Path, ARRAYSIZE(Path), 2, Source, L"registry.inf");
    if (!NT_SUCCESS(Status)) goto Done;
    Inf = SpInfOpenInfFile(Path, NULL, INF_STYLE_WIN4, Locale, &ErrorLine);
    if (Inf == INVALID_HANDLE_VALUE) { Status = STATUS_UNSUCCESSFUL; goto Done; }
    for (Index = 0; Index < ARRAYSIZE(SelectValues); ++Index)
    {
        RtlInitUnicodeString(&Name, SelectValues[Index]);
        Status = NtQueryValueKey(Select, &Name, KeyValuePartialInformation,
                                 &Data, sizeof(Data), &Needed);
        if (!NT_SUCCESS(Status)) goto Done;
        if (Needed < FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(ULONG) ||
            Needed > sizeof(Data) ||
            Data.Info.Type != REG_DWORD || Data.Info.DataLength != sizeof(ULONG))
        { Status = STATUS_DATA_ERROR; goto Done; }
        RtlCopyMemory(&ControlSet, Data.Info.Data, sizeof(ControlSet));
        if (!ControlSet && Index != 0) continue;
        if (!ControlSet || ControlSet > 999)
        { Status = STATUS_DATA_ERROR; goto Done; }
        ControlSets[Index] = ControlSet;
    }

    /* Validate all selectors before modifying either hive. Import each
     * control set once even when Current and Default refer to the same set. */
    for (Index = 0; Index < ARRAYSIZE(SelectValues); ++Index)
    {
        ControlSet = ControlSets[Index];
        if (!ControlSet) continue;
        for (Previous = 0; Previous < Index; ++Previous)
            if (ControlSets[Previous] == ControlSet) break;
        if (Previous != Index) continue;
        if (!UpgradeRegistrySection(Inf, L"AddReg", System, Software, ControlSet) ||
            !UpgradeRegistrySection(Inf, L"AddReg.NT" INF_ARCH, System, Software, ControlSet))
        { Status = STATUS_UNSUCCESSFUL; goto Done; }
    }
    Status = NtFlushKey(System);
    if (NT_SUCCESS(Status)) Status = NtFlushKey(Software);
Done:
    if (Inf != INVALID_HANDLE_VALUE) SpInfCloseInfFile(Inf);
    if (Select) NtClose(Select);
    if (Software) NtClose(Software);
    if (System) NtClose(System);
    if (MountedSoftware)
    {
        Unload = DisconnectRegistry(NULL, SoftwareMount, 0);
        if (NT_SUCCESS(Status)) Status = Unload;
    }
    if (MountedSystem)
    {
        Unload = DisconnectRegistry(NULL, SystemMount, 0);
        if (NT_SUCCESS(Status)) Status = Unload;
    }
    RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, Backup, FALSE, &Backup);
RestorePrivilege:
    RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, Restore, FALSE, &Restore);
    return Status;
}
