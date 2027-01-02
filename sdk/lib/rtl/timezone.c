/*
 * COPYRIGHT:         See COPYING in the top level directory
 * PROJECT:           ReactOS system libraries
 * PURPOSE:           Timezone functions
 * FILE:              lib/rtl/timezone.c
 * PROGRAMER:         Eric Kohl
 */

/* INCLUDES *****************************************************************/

#include <rtl.h>
#include <ndk/cmfuncs.h>

#define NDEBUG
#include <debug.h>

/* FUNCTIONS ***************************************************************/

/* Fixed-size queries must not use RTL_QUERY_REGISTRY_DIRECT with an
 * untrusted registry type or length. Native TIME_FIELDS are used in the
 * active control set; the zone database TZI uses SYSTEMTIME. */
static NTSTATUS
RtlpReadZoneValue(HANDLE Key, PCWSTR Name, ULONG Type, PVOID Value,
                  ULONG Capacity, BOOLEAN String)
{
    union
    {
        KEY_VALUE_PARTIAL_INFORMATION Info;
        UCHAR Bytes[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 256];
    } Buffer;
    UNICODE_STRING ValueName;
    ULONG Length;
    NTSTATUS Status;

    RtlInitUnicodeString(&ValueName, Name);
    Status = ZwQueryValueKey(Key, &ValueName, KeyValuePartialInformation,
                             &Buffer, sizeof(Buffer), &Length);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Length > sizeof(Buffer) || Length < FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) ||
        Buffer.Info.Type != Type ||
        Buffer.Info.DataLength > Capacity ||
        Buffer.Info.DataLength > Length - FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data))
        return STATUS_DATA_ERROR;

    if (String)
    {
        ULONG Bytes = Buffer.Info.DataLength;
        WCHAR Last = 0;
        if (Bytes % sizeof(WCHAR))
            return STATUS_DATA_ERROR;
        if (Bytes)
            RtlCopyMemory(&Last, Buffer.Info.Data + Bytes - sizeof(WCHAR), sizeof(Last));
        if (Bytes == Capacity && Last)
            return STATUS_DATA_ERROR;
        RtlZeroMemory(Value, Capacity);
        RtlCopyMemory(Value, Buffer.Info.Data, Bytes);
    }
    else
    {
        if (Buffer.Info.DataLength != Capacity)
            return STATUS_DATA_ERROR;
        RtlCopyMemory(Value, Buffer.Info.Data, Capacity);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
RtlpOpenZoneKey(PCWSTR Path, HANDLE Root, PHANDLE Key)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               Root, NULL);
    return ZwOpenKey(Key, KEY_QUERY_VALUE, &Attributes);
}

NTSTATUS
NTAPI
RtlQueryDynamicTimeZoneInformation(PRTL_DYNAMIC_TIME_ZONE_INFORMATION Info)
{
    RTL_DYNAMIC_TIME_ZONE_INFORMATION Local;
    HANDLE Key;
    ULONG Disabled = 0;
    NTSTATUS Status;

    if (!Info)
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(&Local, sizeof(Local));
    Status = RtlpOpenZoneKey(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\TimeZoneInformation",
                             NULL, &Key);
    if (!NT_SUCCESS(Status))
        return Status;

#define READ_ZONE(Name, Type, Member, String) \
    do { Status = RtlpReadZoneValue(Key, L##Name, Type, &Local.Member, \
                                  sizeof(Local.Member), String); \
         if (!NT_SUCCESS(Status)) goto Done; } while (0)
    READ_ZONE("Bias", REG_DWORD, Bias, FALSE);
    READ_ZONE("StandardName", REG_SZ, StandardName, TRUE);
    READ_ZONE("StandardBias", REG_DWORD, StandardBias, FALSE);
    READ_ZONE("StandardStart", REG_BINARY, StandardDate, FALSE);
    READ_ZONE("DaylightName", REG_SZ, DaylightName, TRUE);
    READ_ZONE("DaylightBias", REG_DWORD, DaylightBias, FALSE);
    READ_ZONE("DaylightStart", REG_BINARY, DaylightDate, FALSE);
#undef READ_ZONE

    Status = RtlpReadZoneValue(Key, L"TimeZoneKeyName", REG_SZ,
                               Local.TimeZoneKeyName, sizeof(Local.TimeZoneKeyName), TRUE);
    if (!NT_SUCCESS(Status) && Status != STATUS_OBJECT_NAME_NOT_FOUND)
        goto Done;
    Status = RtlpReadZoneValue(Key, L"DynamicDaylightTimeDisabled", REG_DWORD,
                               &Disabled, sizeof(Disabled), FALSE);
    if (!NT_SUCCESS(Status) && Status != STATUS_OBJECT_NAME_NOT_FOUND)
        goto Done;
    Local.DynamicDaylightTimeDisabled = Disabled != 0;
    *Info = Local;
    Status = STATUS_SUCCESS;
Done:
    ZwClose(Key);
    return Status;
}

NTSTATUS
NTAPI
RtlQueryTimeZoneInformation(PRTL_TIME_ZONE_INFORMATION Info)
{
    RTL_DYNAMIC_TIME_ZONE_INFORMATION Dynamic;
    NTSTATUS Status;

    if (!Info)
        return STATUS_INVALID_PARAMETER;
    Status = RtlQueryDynamicTimeZoneInformation(&Dynamic);
    if (NT_SUCCESS(Status))
        RtlCopyMemory(Info, &Dynamic, sizeof(*Info));
    return Status;
}

/* Registry TZI records use Win32 SYSTEMTIME order, not TIME_FIELDS. */
typedef struct _RTL_ZONE_RULE
{
    LONG Bias, StandardBias, DaylightBias;
    SYSTEMTIME StandardDate, DaylightDate;
} RTL_ZONE_RULE;

static TIME_FIELDS
RtlpZoneDateToFields(const SYSTEMTIME *Date)
{
    TIME_FIELDS Fields;
    Fields.Year = Date->wYear;
    Fields.Month = Date->wMonth;
    Fields.Day = Date->wDay;
    Fields.Hour = Date->wHour;
    Fields.Minute = Date->wMinute;
    Fields.Second = Date->wSecond;
    Fields.Milliseconds = Date->wMilliseconds;
    Fields.Weekday = Date->wDayOfWeek;
    return Fields;
}

/* Internal helper shared with the executive: resolve a database rule for
 * the requested year, clamping outside the published range. Missing
 * dynamic data falls back to the zone's static TZI or supplied rule. */
NTSTATUS
NTAPI
RtlpQueryDynamicTimeZoneYear(PRTL_DYNAMIC_TIME_ZONE_INFORMATION Info, ULONG Year,
                             PRTL_TIME_ZONE_INFORMATION Rule)
{
    HANDLE Root, Key, Dynamic;
    RTL_ZONE_RULE Data;
    ULONG First, Last, Index;
    WCHAR NameBuffer[16];
    UNICODE_STRING Name;
    NTSTATUS Status;

    RtlCopyMemory(Rule, Info, sizeof(*Rule));
    if (!Info->TimeZoneKeyName[0])
        return STATUS_SUCCESS;
    for (Index = 0; Index < RTL_NUMBER_OF(Info->TimeZoneKeyName); ++Index)
    {
        WCHAR Ch = Info->TimeZoneKeyName[Index];
        if (!Ch) break;
        if (Ch == L'\\' || Ch == L'/') return STATUS_INVALID_PARAMETER;
    }
    if (Index == RTL_NUMBER_OF(Info->TimeZoneKeyName))
        return STATUS_INVALID_PARAMETER;
    Status = RtlpOpenZoneKey(L"\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion\\Time Zones",
                             NULL, &Root);
    if (!NT_SUCCESS(Status)) goto Disable;
    Status = RtlpOpenZoneKey(Info->TimeZoneKeyName, Root, &Key);
    ZwClose(Root);
    if (!NT_SUCCESS(Status)) goto Disable;

    Status = RtlpOpenZoneKey(L"Dynamic DST", Key, &Dynamic);
    if (NT_SUCCESS(Status))
    {
        Status = RtlpReadZoneValue(Dynamic, L"FirstEntry", REG_DWORD, &First, sizeof(First), FALSE);
        if (NT_SUCCESS(Status))
            Status = RtlpReadZoneValue(Dynamic, L"LastEntry", REG_DWORD, &Last, sizeof(Last), FALSE);
        if (NT_SUCCESS(Status) && First && First <= Last && Last <= MAXUSHORT)
        {
            Year = min(max(Year, First), Last);
            Name.Buffer = NameBuffer;
            Name.Length = 0;
            Name.MaximumLength = sizeof(NameBuffer);
            Status = RtlIntegerToUnicodeString(Year, 10, &Name);
            if (NT_SUCCESS(Status))
            {
                NameBuffer[Name.Length / sizeof(WCHAR)] = 0;
                Status = RtlpReadZoneValue(Dynamic, NameBuffer, REG_BINARY, &Data, sizeof(Data), FALSE);
            }
        }
        else Status = STATUS_DATA_ERROR;
        ZwClose(Dynamic);
    }
    if (!NT_SUCCESS(Status))
        Status = RtlpReadZoneValue(Key, L"TZI", REG_BINARY, &Data, sizeof(Data), FALSE);
    ZwClose(Key);
    if (NT_SUCCESS(Status))
    {
        Rule->Bias = Data.Bias;
        Rule->StandardBias = Data.StandardBias;
        Rule->DaylightBias = Data.DaylightBias;
        Rule->StandardDate = RtlpZoneDateToFields(&Data.StandardDate);
        Rule->DaylightDate = RtlpZoneDateToFields(&Data.DaylightDate);
    }
Disable:
    if (Info->DynamicDaylightTimeDisabled)
    {
        LONGLONG Bias = (LONGLONG)Rule->Bias + Rule->StandardBias;
        if (Bias < -(LONGLONG)MAXLONG - 1 || Bias > MAXLONG) return STATUS_INVALID_PARAMETER;
        Rule->Bias = (LONG)Bias;
        Rule->StandardBias = Rule->DaylightBias = 0;
        RtlZeroMemory(&Rule->StandardDate, sizeof(Rule->StandardDate));
        RtlZeroMemory(&Rule->DaylightDate, sizeof(Rule->DaylightDate));
    }
    return STATUS_SUCCESS;
}

static BOOLEAN
RtlpZoneNameTerminated(const WCHAR *Name, ULONG Count)
{
    ULONG Index;
    for (Index = 0; Index < Count; ++Index)
        if (!Name[Index]) return TRUE;
    return FALSE;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
RtlSetTimeZoneInformation(PRTL_TIME_ZONE_INFORMATION TimeZoneInformation)
{
    SIZE_T Length;
    NTSTATUS Status;

    if (!TimeZoneInformation ||
        !RtlpZoneNameTerminated(TimeZoneInformation->StandardName, RTL_NUMBER_OF(TimeZoneInformation->StandardName)) ||
        !RtlpZoneNameTerminated(TimeZoneInformation->DaylightName, RTL_NUMBER_OF(TimeZoneInformation->DaylightName)))
        return STATUS_INVALID_PARAMETER;

    DPRINT("RtlSetTimeZoneInformation()\n");

    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"Bias",
                                   REG_DWORD,
                                   &TimeZoneInformation->Bias,
                                   sizeof(LONG));
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Length = (wcslen(TimeZoneInformation->StandardName) + 1) * sizeof(WCHAR);
    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"StandardName",
                                   REG_SZ,
                                   TimeZoneInformation->StandardName,
                                   (ULONG)Length);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"StandardBias",
                                   REG_DWORD,
                                   &TimeZoneInformation->StandardBias,
                                   sizeof(LONG));
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"StandardStart",
                                   REG_BINARY,
                                   &TimeZoneInformation->StandardDate,
                                   sizeof(SYSTEMTIME));
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Length = (wcslen(TimeZoneInformation->DaylightName) + 1) * sizeof(WCHAR);
    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"DaylightName",
                                   REG_SZ,
                                   TimeZoneInformation->DaylightName,
                                   (ULONG)Length);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"DaylightBias",
                                   REG_DWORD,
                                   &TimeZoneInformation->DaylightBias,
                                   sizeof(LONG));
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"DaylightStart",
                                   REG_BINARY,
                                   &TimeZoneInformation->DaylightDate,
                                   sizeof(SYSTEMTIME));

    if (!NT_SUCCESS(Status))
        return Status;

    /* SetTimeZoneInformation does not support dynamic daylight time */
    WCHAR EmptyString[] = L"";
    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                L"TimeZoneInformation",
                                L"TimeZoneKeyName",
                                REG_SZ,
                                &EmptyString,
                                sizeof(EmptyString));

    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    LONG Value = 1;
    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"DynamicDaylightTimeDisabled",
                                   REG_DWORD,
                                   &Value,
                                   sizeof(Value));

    return Status;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
RtlSetDynamicTimeZoneInformation(PRTL_DYNAMIC_TIME_ZONE_INFORMATION TimeZoneInformation)
{
    SIZE_T Length;
    LONG DynamicDisabled;
    NTSTATUS Status;

    if (!TimeZoneInformation ||
        !RtlpZoneNameTerminated(TimeZoneInformation->StandardName, RTL_NUMBER_OF(TimeZoneInformation->StandardName)) ||
        !RtlpZoneNameTerminated(TimeZoneInformation->DaylightName, RTL_NUMBER_OF(TimeZoneInformation->DaylightName)) ||
        !RtlpZoneNameTerminated(TimeZoneInformation->TimeZoneKeyName, RTL_NUMBER_OF(TimeZoneInformation->TimeZoneKeyName)))
        return STATUS_INVALID_PARAMETER;

    DPRINT("RtlSetTimeZoneInformation()\n");

    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"Bias",
                                   REG_DWORD,
                                   &TimeZoneInformation->Bias,
                                   sizeof(LONG));
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Length = (wcslen(TimeZoneInformation->StandardName) + 1) * sizeof(WCHAR);
    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"StandardName",
                                   REG_SZ,
                                   TimeZoneInformation->StandardName,
                                   (ULONG)Length);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"StandardBias",
                                   REG_DWORD,
                                   &TimeZoneInformation->StandardBias,
                                   sizeof(LONG));
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"StandardStart",
                                   REG_BINARY,
                                   &TimeZoneInformation->StandardDate,
                                   sizeof(SYSTEMTIME));
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Length = (wcslen(TimeZoneInformation->DaylightName) + 1) * sizeof(WCHAR);
    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"DaylightName",
                                   REG_SZ,
                                   TimeZoneInformation->DaylightName,
                                   (ULONG)Length);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"DaylightBias",
                                   REG_DWORD,
                                   &TimeZoneInformation->DaylightBias,
                                   sizeof(LONG));
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"DaylightStart",
                                   REG_BINARY,
                                   &TimeZoneInformation->DaylightDate,
                                   sizeof(SYSTEMTIME));

    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Length = (wcslen(TimeZoneInformation->TimeZoneKeyName) + 1) * sizeof(WCHAR);
    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"TimeZoneKeyName",
                                   REG_SZ,
                                   &TimeZoneInformation->TimeZoneKeyName,
                                   (ULONG)Length);

    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    DynamicDisabled = TimeZoneInformation->DynamicDaylightTimeDisabled != FALSE ? 1 : 0;

    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"DynamicDaylightTimeDisabled",
                                   REG_DWORD,
                                   &DynamicDisabled,
                                   sizeof(DynamicDisabled));

    return Status;
}

/* EOF */
