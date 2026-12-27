/*
 * PROJECT:    RC95-OS APM Utility
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Configure persistent NTAPM policies
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <winreg.h>
#include <cpl.h>
#include <string.h>
#include <setupapi.h>
#include <winioctl.h>
#include <strsafe.h>
#include <initguid.h>
#include <apm/ntapmstatus.h>

#include "resource.h"

#define MAX_POLICY_BACKUP_BYTES (64 * 1024)
#define APM_ARRAYSIZE(Array) (sizeof(Array) / sizeof((Array)[0]))

static HINSTANCE AppletInstance;
static const NTAPM_POLICY_DEFINITION PolicyDefinitions[NtApmPolicyCount] =
{
    NTAPM_POLICY_TABLE(NTAPM_POLICY_ENTRY)
};

typedef struct _APM_SETTINGS
{
    DWORD Values[NtApmPolicyCount];
} APM_SETTINGS;

typedef struct _APM_DIALOG
{
    APM_SETTINGS Original;
    APM_SETTINGS Pending;
    BOOL Writable;
} APM_DIALOG;

typedef struct _APM_RAW_VALUE
{
    BYTE *Data;
    DWORD Type;
    DWORD Length;
    BOOL Present;
} APM_RAW_VALUE;

static const struct
{
    NTAPM_POLICY_INDEX Index;
    UINT Control;
} AdvancedChecks[] =
{
    { NtApmLegacySleep, IDC_SLEEP },
    { NtApmLegacyHibernation, IDC_HIBERNATION },
    { NtApmDisableSleepTimer, IDC_DISABLE_TIMER },
    { NtApmWakeOnRing, IDC_RING },
    { NtApmRecoverManagement, IDC_RECOVER_MANAGEMENT },
    { NtApmRecoverConnection, IDC_RECOVER_CONNECTION },
    { NtApmIndividualBatteries, IDC_INDIVIDUAL_BATTERIES },
    { NtApmCpuIdleHints, IDC_CPU_IDLE_HINTS }
};

static BOOL
MissingKey(LONG Error)
{
    return Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND;
}

static VOID
ShowMessage(HWND Dialog, UINT Message, UINT Flags)
{
    WCHAR Caption[64], Text[320];

    LoadStringW(AppletInstance, IDS_CPLNAME, Caption, APM_ARRAYSIZE(Caption));
    LoadStringW(AppletInstance, Message, Text, APM_ARRAYSIZE(Text));
    MessageBoxW(Dialog, Text, Caption, MB_OK | Flags);
}

static VOID
SetStatus(HWND Dialog, UINT Message)
{
    WCHAR Text[320];

    LoadStringW(AppletInstance, Message, Text, APM_ARRAYSIZE(Text));
    SetDlgItemTextW(Dialog, IDC_STATUS, Text);
}

/* A missing Parameters key is legitimate; a missing service is not. */
static LONG
OpenForWrite(HKEY *Key)
{
    HKEY Service;
    LONG Error;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, NTAPM_PARAMETERS_KEY, 0,
                          KEY_QUERY_VALUE | KEY_SET_VALUE, Key);
    if (!MissingKey(Error))
        return Error;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, NTAPM_SERVICE_KEY, 0,
                          KEY_CREATE_SUB_KEY, &Service);
    if (Error != ERROR_SUCCESS)
        return Error;

    Error = RegCreateKeyExW(Service, L"Parameters", 0, NULL, REG_OPTION_NON_VOLATILE,
                            KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, Key, NULL);
    RegCloseKey(Service);
    return Error;
}

static LONG
ReadPolicy(HKEY Key, UINT Index, DWORD *Value)
{
    DWORD Type, Size = sizeof(*Value);
    LONG Error;

    *Value = PolicyDefinitions[Index].DefaultValue;
    if (!Key)
        return ERROR_SUCCESS;

    Error = RegQueryValueExW(Key, PolicyDefinitions[Index].Name, NULL,
                             &Type, (BYTE *)Value, &Size);
    if (MissingKey(Error))
    {
        *Value = PolicyDefinitions[Index].DefaultValue;
        return ERROR_SUCCESS;
    }
    if (Error == ERROR_MORE_DATA)
    {
        *Value = 0;
        return ERROR_SUCCESS;
    }
    if (Error != ERROR_SUCCESS)
        return Error;

    if (Type != REG_DWORD || Size != sizeof(*Value))
        *Value = 0;
    else
        *Value = NtApmNormalizePolicyValue(*Value, PolicyDefinitions[Index].MaximumValue);
    return ERROR_SUCCESS;
}

static LONG
ReadSettings(HKEY Key, APM_SETTINGS *Settings)
{
    UINT Index;
    LONG Error;

    for (Index = 0; Index < NtApmPolicyCount; ++Index)
    {
        Error = ReadPolicy(Key, Index, &Settings->Values[Index]);
        if (Error != ERROR_SUCCESS)
            return Error;
    }
    return ERROR_SUCCESS;
}

static UINT
LoadSettings(APM_DIALOG *State)
{
    HKEY Key, Service, TestKey;
    LONG Error;
    BOOL ParametersExist;

    State->Writable = FALSE;
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, NTAPM_SERVICE_KEY, 0,
                          KEY_QUERY_VALUE, &Service);
    if (MissingKey(Error))
        return IDS_NOT_INSTALLED;
    if (Error != ERROR_SUCCESS)
        return IDS_READ_ERROR;
    RegCloseKey(Service);

    Key = NULL;
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, NTAPM_PARAMETERS_KEY, 0,
                          KEY_QUERY_VALUE, &Key);
    if (Error != ERROR_SUCCESS && !MissingKey(Error))
        return IDS_READ_ERROR;

    ParametersExist = (Error == ERROR_SUCCESS);
    Error = ReadSettings(Key, &State->Original);
    if (Key)
        RegCloseKey(Key);
    if (Error != ERROR_SUCCESS)
        return IDS_READ_ERROR;

    State->Pending = State->Original;

    /* Test permissions without creating or modifying anything on opening. */
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                          ParametersExist ? NTAPM_PARAMETERS_KEY : NTAPM_SERVICE_KEY,
                          0, ParametersExist ? KEY_SET_VALUE : KEY_CREATE_SUB_KEY,
                          &TestKey);
    if (Error != ERROR_SUCCESS)
        return IDS_READONLY;

    RegCloseKey(TestKey);
    State->Writable = TRUE;
    return State->Pending.Values[NtApmEnabled] ? IDS_READY : IDS_DISABLED;
}

static BOOL
SettingsEqual(const APM_SETTINGS *Left, const APM_SETTINGS *Right)
{
    UINT Index;

    for (Index = 0; Index < NtApmPolicyCount; ++Index)
    {
        if (Left->Values[Index] != Right->Values[Index])
            return FALSE;
    }
    return TRUE;
}

/* Preserve exact type, bytes and absence for best-effort rollback. */
static LONG
ReadRawValue(HKEY Key, UINT Index, APM_RAW_VALUE *Raw)
{
    LONG Error;
    DWORD Size;

    Error = RegQueryValueExW(Key, PolicyDefinitions[Index].Name, NULL,
                             &Raw->Type, NULL, &Raw->Length);
    if (MissingKey(Error))
        return ERROR_SUCCESS;
    if (Error != ERROR_SUCCESS)
        return Error;
    if (Raw->Length > MAX_POLICY_BACKUP_BYTES)
        return ERROR_MORE_DATA;

    Size = Raw->Length;
    Raw->Data = HeapAlloc(GetProcessHeap(), 0, Size ? Size : 1);
    if (!Raw->Data)
        return ERROR_NOT_ENOUGH_MEMORY;

    Error = RegQueryValueExW(Key, PolicyDefinitions[Index].Name, NULL,
                             &Raw->Type, Raw->Data, &Size);
    if (Error != ERROR_SUCCESS)
        return Error;

    Raw->Length = Size;
    Raw->Present = TRUE;
    return ERROR_SUCCESS;
}

static DWORD
NormalizeRawValue(UINT Index, const APM_RAW_VALUE *Raw)
{
    DWORD Value;

    if (!Raw->Present)
        return PolicyDefinitions[Index].DefaultValue;
    if (Raw->Type != REG_DWORD || Raw->Length != sizeof(Value))
        return 0;

    CopyMemory(&Value, Raw->Data, sizeof(Value));
    return NtApmNormalizePolicyValue(Value, PolicyDefinitions[Index].MaximumValue);
}

static BOOL
RestoreRawValue(HKEY Key, UINT Index, DWORD Written, const APM_RAW_VALUE *Raw)
{
    LONG Error;
    DWORD Type, Size = sizeof(DWORD), Current;

    /* Avoid overwriting a registry value changed by another editor. */
    Error = RegQueryValueExW(Key, PolicyDefinitions[Index].Name, NULL,
                             &Type, (BYTE *)&Current, &Size);
    if (Error != ERROR_SUCCESS || Type != REG_DWORD ||
        Size != sizeof(Current) || Current != Written)
        return FALSE;

    if (Raw->Present)
        Error = RegSetValueExW(Key, PolicyDefinitions[Index].Name, 0,
                               Raw->Type, Raw->Data, Raw->Length);
    else
        Error = RegDeleteValueW(Key, PolicyDefinitions[Index].Name);
    return Error == ERROR_SUCCESS;
}

/*
 * Save only changed policies. Snapshot old raw values before writing any.
 * Disable the master first, enable it last. On an ordinary write failure,
 * restore earlier values in reverse order. This is not a registry transaction
 * and cannot guarantee atomicity across a crash or concurrent registry edit.
 */
static UINT
SaveSettings(APM_DIALOG *State)
{
    HKEY Key;
    APM_SETTINGS Current;
    APM_RAW_VALUE Backup[NtApmPolicyCount];
    UINT Written[NtApmPolicyCount], Count = 0, Index, Pass;
    UINT Result = IDS_SAVE_ERROR;
    LONG Error;
    BOOL Restored = TRUE;

    ZeroMemory(Backup, sizeof(Backup));
    Error = OpenForWrite(&Key);
    if (Error != ERROR_SUCCESS)
        return Result;

    if (ReadSettings(Key, &Current) != ERROR_SUCCESS)
        goto Done;
    if (!SettingsEqual(&Current, &State->Original))
    {
        Result = IDS_CONFLICT;
        goto Done;
    }

    for (Index = 0; Index < NtApmPolicyCount; ++Index)
    {
        if (State->Pending.Values[Index] == State->Original.Values[Index])
            continue;
        if (ReadRawValue(Key, Index, &Backup[Index]) != ERROR_SUCCESS)
            goto Done;
        if (NormalizeRawValue(Index, &Backup[Index]) != State->Original.Values[Index])
        {
            Result = IDS_CONFLICT;
            goto Done;
        }
    }

    for (Pass = 0; Pass < NtApmPolicyCount; ++Pass)
    {
        Index = State->Pending.Values[NtApmEnabled] ?
                (Pass + 1) % NtApmPolicyCount : Pass;
        if (State->Pending.Values[Index] == State->Original.Values[Index])
            continue;

        Error = RegSetValueExW(Key, PolicyDefinitions[Index].Name, 0, REG_DWORD,
                               (const BYTE *)&State->Pending.Values[Index], sizeof(DWORD));
        if (Error != ERROR_SUCCESS)
        {
            while (Count)
            {
                Index = Written[--Count];
                if (!RestoreRawValue(Key, Index, State->Pending.Values[Index], &Backup[Index]))
                    Restored = FALSE;
            }
            if (!Restored)
                Result = IDS_ROLLBACK_ERROR;
            goto Done;
        }
        Written[Count++] = Index;
    }

    State->Original = State->Pending;
    Result = 0;

Done:
    for (Index = 0; Index < NtApmPolicyCount; ++Index)
    {
        if (Backup[Index].Data)
            HeapFree(GetProcessHeap(), 0, Backup[Index].Data);
    }
    RegCloseKey(Key);
    return Result;
}

static BOOL
ReadAlarmSeconds(HWND Dialog, DWORD *Value)
{
    WCHAR Text[6];
    INT Length, Index;
    DWORD Seconds = 0;

    Length = GetWindowTextLengthW(GetDlgItem(Dialog, IDC_ALARM_SECONDS));
    if (Length < 1 || Length >= (INT)APM_ARRAYSIZE(Text) ||
        GetDlgItemTextW(Dialog, IDC_ALARM_SECONDS, Text, APM_ARRAYSIZE(Text)) != (UINT)Length)
        return FALSE;

    for (Index = 0; Index < Length; ++Index)
    {
        if (Text[Index] < L'0' || Text[Index] > L'9')
            return FALSE;
        Seconds = Seconds * 10 + (Text[Index] - L'0');
    }
    if (Seconds > NTAPM_MAX_RESUME_ALARM_SECONDS)
        return FALSE;

    *Value = Seconds;
    return TRUE;
}

static INT_PTR CALLBACK
AdvancedDialogProc(HWND Dialog, UINT Message, WPARAM wParam, LPARAM lParam)
{
    APM_SETTINGS *Settings = (APM_SETTINGS *)GetWindowLongPtrW(Dialog, DWLP_USER);
    DWORD Alarm;
    UINT Index;

    switch (Message)
    {
        case WM_INITDIALOG:
            Settings = (APM_SETTINGS *)lParam;
            SetWindowLongPtrW(Dialog, DWLP_USER, (LONG_PTR)Settings);
            for (Index = 0; Index < APM_ARRAYSIZE(AdvancedChecks); ++Index)
                CheckDlgButton(Dialog, AdvancedChecks[Index].Control,
                               Settings->Values[AdvancedChecks[Index].Index] ? BST_CHECKED : BST_UNCHECKED);
            SendDlgItemMessageW(Dialog, IDC_ALARM_SECONDS, EM_SETLIMITTEXT, 5, 0);
            SetDlgItemInt(Dialog, IDC_ALARM_SECONDS, Settings->Values[NtApmResumeAlarm], FALSE);
            return TRUE;

        case WM_COMMAND:
            if (!Settings)
                break;
            switch (LOWORD(wParam))
            {
                case IDOK:
                    if (!ReadAlarmSeconds(Dialog, &Alarm))
                    {
                        ShowMessage(Dialog, IDS_ALARM_RANGE, MB_ICONWARNING);
                        SetFocus(GetDlgItem(Dialog, IDC_ALARM_SECONDS));
                        return TRUE;
                    }
                    for (Index = 0; Index < APM_ARRAYSIZE(AdvancedChecks); ++Index)
                        Settings->Values[AdvancedChecks[Index].Index] =
                            IsDlgButtonChecked(Dialog, AdvancedChecks[Index].Control) == BST_CHECKED;
                    Settings->Values[NtApmResumeAlarm] = Alarm;
                    EndDialog(Dialog, IDOK);
                    return TRUE;

                case IDCANCEL:
                    EndDialog(Dialog, IDCANCEL);
                    return TRUE;
            }
            break;

        case WM_CLOSE:
            EndDialog(Dialog, IDCANCEL);
            return TRUE;
    }
    return FALSE;
}

/* The status interface is optional and may disappear during PnP removal. */
static BOOL
QueryLiveStatus(NTAPM_PLATFORM_STATUS *Status)
{
    HDEVINFO Devices;
    SP_DEVICE_INTERFACE_DATA Interface;
    PSP_DEVICE_INTERFACE_DETAIL_DATA_W Detail = NULL;
    DWORD Needed = 0, Returned = 0;
    HANDLE Device = INVALID_HANDLE_VALUE;
    BOOL Success = FALSE;

    Devices = SetupDiGetClassDevsW(&GUID_DEVINTERFACE_NTAPM_STATUS, NULL, NULL,
                                  DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (Devices == INVALID_HANDLE_VALUE)
        return FALSE;

    ZeroMemory(&Interface, sizeof(Interface));
    Interface.cbSize = sizeof(Interface);
    if (!SetupDiEnumDeviceInterfaces(Devices, NULL, &GUID_DEVINTERFACE_NTAPM_STATUS, 0, &Interface))
        goto Done;

    if (SetupDiGetDeviceInterfaceDetailW(Devices, &Interface, NULL, 0, &Needed, NULL) ||
        GetLastError() != ERROR_INSUFFICIENT_BUFFER ||
        Needed < sizeof(*Detail) || Needed > 65536)
        goto Done;

    Detail = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Needed);
    if (!Detail)
        goto Done;
    Detail->cbSize = sizeof(*Detail);
    if (!SetupDiGetDeviceInterfaceDetailW(Devices, &Interface, Detail, Needed, NULL, NULL))
        goto Done;

    Device = CreateFileW(Detail->DevicePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                         NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (Device == INVALID_HANDLE_VALUE)
        goto Done;

    ZeroMemory(Status, sizeof(*Status));
    Success = DeviceIoControl(Device, IOCTL_NTAPM_QUERY_STATUS, NULL, 0,
                              Status, sizeof(*Status), &Returned, NULL) &&
              Returned == sizeof(*Status) && Status->Size == sizeof(*Status) &&
              Status->Version == NTAPM_STATUS_VERSION &&
              (Status->Flags & NTAPM_STATUS_STARTED);

Done:
    if (Device != INVALID_HANDLE_VALUE)
        CloseHandle(Device);
    if (Detail)
        HeapFree(GetProcessHeap(), 0, Detail);
    SetupDiDestroyDeviceInfoList(Devices);
    return Success;
}

static VOID
ShowLiveStatus(HWND Dialog)
{
    NTAPM_PLATFORM_STATUS Status;
    WCHAR Format[512], Text[1024], Caption[64], Yes[32], No[32], Protocol[32];
    ULONG Flags, Caps;

    if (!QueryLiveStatus(&Status))
    {
        ShowMessage(Dialog, IDS_LIVE_UNAVAILABLE, MB_ICONINFORMATION);
        return;
    }

    Flags = Status.Flags;
    Caps = Status.Capabilities;
    LoadStringW(AppletInstance, IDS_LIVE_FORMAT, Format, APM_ARRAYSIZE(Format));
    LoadStringW(AppletInstance, IDS_LIVE_TITLE, Caption, APM_ARRAYSIZE(Caption));
    LoadStringW(AppletInstance, IDS_LIVE_YES, Yes, APM_ARRAYSIZE(Yes));
    LoadStringW(AppletInstance, IDS_LIVE_NO, No, APM_ARRAYSIZE(No));
    if (Status.FirmwareVersion)
        StringCchPrintfW(Protocol, APM_ARRAYSIZE(Protocol), L"%u.%02x",
                         (UINT)(Status.FirmwareVersion >> 8), (UINT)(Status.FirmwareVersion & 0xff));
    else
        LoadStringW(AppletInstance, IDS_LIVE_UNKNOWN, Protocol, APM_ARRAYSIZE(Protocol));

    if (SUCCEEDED(StringCchPrintfW(Text, APM_ARRAYSIZE(Text), Format,
                 Status.Policy[NtApmEnabled] ? Yes : No,
                 Flags & NTAPM_STATUS_CONNECTED ? Yes : No, Protocol,
                 Flags & NTAPM_STATUS_MANAGEMENT ? Yes : No,
                 Flags & NTAPM_STATUS_EVENTS ? Yes : No,
                 Flags & NTAPM_STATUS_POWER_OFF ? Yes : No,
                 Caps & NTAPM_STATUS_CAP_STANDBY ? Yes : No,
                 Caps & NTAPM_STATUS_CAP_SUSPEND ? Yes : No,
                 Caps & NTAPM_STATUS_CAP_HIBERNATE ? Yes : No,
                 Caps & (NTAPM_STATUS_CAP_RTC_STANDBY | NTAPM_STATUS_CAP_RTC_SUSPEND) ? Yes : No,
                 Flags & NTAPM_STATUS_PAUSED ? Yes : No,
                 Flags & NTAPM_STATUS_ALARM_OWNED ? Yes : No,
                 Status.Policy[NtApmCpuIdleHints] ? Yes : No,
                 Status.BatteryPdoCount, Status.Policy[NtApmResumeAlarm])))
        MessageBoxW(Dialog, Text, Caption, MB_OK | MB_ICONINFORMATION);
    else
        ShowMessage(Dialog, IDS_LIVE_UNAVAILABLE, MB_ICONINFORMATION);
}

static VOID
UpdateControls(HWND Dialog, const APM_DIALOG *State)
{
    EnableWindow(GetDlgItem(Dialog, IDC_APM_ENABLE), State->Writable);
    EnableWindow(GetDlgItem(Dialog, IDC_ADVANCED),
                 State->Writable && State->Pending.Values[NtApmEnabled]);
    EnableWindow(GetDlgItem(Dialog, IDC_APPLY),
                 State->Writable && !SettingsEqual(&State->Original, &State->Pending));
}

/* Apply commits the draft; Cancel only discards unapplied changes. */
static BOOL
ApplySettings(HWND Dialog, APM_DIALOG *State)
{
    UINT Error;

    if (!State->Writable || SettingsEqual(&State->Original, &State->Pending))
        return TRUE;

    Error = SaveSettings(State);
    if (Error)
    {
        if (Error == IDS_CONFLICT || Error == IDS_ROLLBACK_ERROR)
        {
            State->Writable = FALSE;
            SetStatus(Dialog, Error);
            UpdateControls(Dialog, State);
        }
        ShowMessage(Dialog, Error, MB_ICONERROR);
        return FALSE;
    }

    SetStatus(Dialog, IDS_RESTART);
    UpdateControls(Dialog, State);
    ShowMessage(Dialog, IDS_RESTART, MB_ICONINFORMATION);
    return TRUE;
}

static INT_PTR CALLBACK
MainDialogProc(HWND Dialog, UINT Message, WPARAM wParam, LPARAM lParam)
{
    APM_DIALOG *State = (APM_DIALOG *)GetWindowLongPtrW(Dialog, DWLP_USER);

    switch (Message)
    {
        case WM_INITDIALOG:
            State = (APM_DIALOG *)lParam;
            SetWindowLongPtrW(Dialog, DWLP_USER, (LONG_PTR)State);
            SetStatus(Dialog, LoadSettings(State));
            CheckDlgButton(Dialog, IDC_APM_ENABLE,
                           State->Pending.Values[NtApmEnabled] ? BST_CHECKED : BST_UNCHECKED);
            SendMessageW(Dialog, WM_SETICON, ICON_SMALL,
                         (LPARAM)LoadIconW(AppletInstance, MAKEINTRESOURCEW(IDI_APM)));
            UpdateControls(Dialog, State);
            return TRUE;

        case WM_COMMAND:
            if (!State)
                break;
            switch (LOWORD(wParam))
            {
                case IDC_APM_ENABLE:
                    if (HIWORD(wParam) == BN_CLICKED && State->Writable)
                    {
                        State->Pending.Values[NtApmEnabled] =
                            IsDlgButtonChecked(Dialog, IDC_APM_ENABLE) == BST_CHECKED;
                        SetStatus(Dialog, State->Pending.Values[NtApmEnabled] ? IDS_READY : IDS_DISABLED);
                        UpdateControls(Dialog, State);
                    }
                    return TRUE;

                case IDC_ADVANCED:
                    if (State->Writable && State->Pending.Values[NtApmEnabled])
                    {
                        DialogBoxParamW(AppletInstance, MAKEINTRESOURCEW(IDD_ADVANCED),
                                        Dialog, AdvancedDialogProc, (LPARAM)&State->Pending);
                        UpdateControls(Dialog, State);
                    }
                    return TRUE;

                case IDC_LIVE_STATUS:
                    ShowLiveStatus(Dialog);
                    return TRUE;

                case IDC_APPLY:
                    ApplySettings(Dialog, State);
                    return TRUE;

                case IDOK:
                    if (ApplySettings(Dialog, State))
                        EndDialog(Dialog, IDOK);
                    return TRUE;

                case IDCANCEL:
                    EndDialog(Dialog, IDCANCEL);
                    return TRUE;
            }
            break;

        case WM_CLOSE:
            EndDialog(Dialog, IDCANCEL);
            return TRUE;
    }
    return FALSE;
}

static BOOL
ShowApplet(HWND Parent)
{
    APM_DIALOG State;

    ZeroMemory(&State, sizeof(State));
    return DialogBoxParamW(AppletInstance, MAKEINTRESOURCEW(IDD_APM), Parent,
                           MainDialogProc, (LPARAM)&State) != -1;
}

LONG CALLBACK
CPlApplet(HWND Parent, UINT Message, LPARAM Param1, LPARAM Param2)
{
    CPLINFO *Info;

    switch (Message)
    {
        case CPL_INIT:
            return TRUE;

        case CPL_GETCOUNT:
            return 1;

        case CPL_INQUIRE:
            if (Param1 == 0 && Param2)
            {
                Info = (CPLINFO *)Param2;
                Info->idIcon = IDI_APM;
                Info->idName = IDS_CPLNAME;
                Info->idInfo = IDS_CPLDESCRIPTION;
                Info->lData = 0;
            }
            break;

        case CPL_DBLCLK:
            if (Param1 == 0)
                ShowApplet(Parent);
            break;

        case CPL_STARTWPARMSA:
        case CPL_STARTWPARMSW:
            return Param1 == 0 && ShowApplet(Parent);
    }
    return 0;
}

BOOL WINAPI
DllMain(HINSTANCE Instance, DWORD Reason, LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);
    if (Reason == DLL_PROCESS_ATTACH)
    {
        AppletInstance = Instance;
        DisableThreadLibraryCalls(Instance);
    }
    return TRUE;
}
