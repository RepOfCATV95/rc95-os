/*
 * PROJECT:    RC95-OS SDK
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Vista credential provider COM interface declarations
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 *
 * ABI: Microsoft Win32 SDK, credentialprovider.h, published at
 * https://github.com/microsoft/win32metadata/tree/main/generation/WinSDK/RecompiledIdlHeaders/um
 * Only the original Vista interfaces are declared here.
 */
#pragma once

#include <windows.h>
#include <objbase.h>
#include <ntsecapi.h>

typedef enum _CREDENTIAL_PROVIDER_USAGE_SCENARIO
{
    CPUS_INVALID, CPUS_LOGON, CPUS_UNLOCK_WORKSTATION,
    CPUS_CHANGE_PASSWORD, CPUS_CREDUI, CPUS_PLAP
} CREDENTIAL_PROVIDER_USAGE_SCENARIO;

typedef enum _CREDENTIAL_PROVIDER_FIELD_TYPE
{
    CPFT_INVALID, CPFT_LARGE_TEXT, CPFT_SMALL_TEXT, CPFT_COMMAND_LINK,
    CPFT_EDIT_TEXT, CPFT_PASSWORD_TEXT, CPFT_TILE_IMAGE, CPFT_CHECKBOX,
    CPFT_COMBOBOX, CPFT_SUBMIT_BUTTON
} CREDENTIAL_PROVIDER_FIELD_TYPE;

typedef enum _CREDENTIAL_PROVIDER_FIELD_STATE
{
    CPFS_HIDDEN, CPFS_DISPLAY_IN_SELECTED_TILE,
    CPFS_DISPLAY_IN_DESELECTED_TILE, CPFS_DISPLAY_IN_BOTH
} CREDENTIAL_PROVIDER_FIELD_STATE;

typedef enum _CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE
{
    CPFIS_NONE, CPFIS_READONLY, CPFIS_DISABLED, CPFIS_FOCUSED
} CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE;

typedef struct _CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR
{
    DWORD dwFieldID;
    CREDENTIAL_PROVIDER_FIELD_TYPE cpft;
    LPWSTR pszLabel;
    GUID guidFieldType;
} CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR;

typedef enum _CREDENTIAL_PROVIDER_GET_SERIALIZATION_RESPONSE
{
    CPGSR_NO_CREDENTIAL_NOT_FINISHED, CPGSR_NO_CREDENTIAL_FINISHED,
    CPGSR_RETURN_CREDENTIAL_FINISHED, CPGSR_RETURN_NO_CREDENTIAL_FINISHED
} CREDENTIAL_PROVIDER_GET_SERIALIZATION_RESPONSE;

typedef enum _CREDENTIAL_PROVIDER_STATUS_ICON
{
    CPSI_NONE, CPSI_ERROR, CPSI_WARNING, CPSI_SUCCESS
} CREDENTIAL_PROVIDER_STATUS_ICON;

typedef struct _CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION
{
    ULONG ulAuthenticationPackage;
    GUID clsidCredentialProvider;
    ULONG cbSerialization;
    BYTE *rgbSerialization;
} CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION;

#define CREDENTIAL_PROVIDER_NO_DEFAULT ((DWORD)-1)

typedef interface ICredentialProvider ICredentialProvider;
typedef interface ICredentialProviderCredential ICredentialProviderCredential;
typedef interface ICredentialProviderFilter ICredentialProviderFilter;
typedef interface ICredentialProviderEvents ICredentialProviderEvents;
typedef interface ICredentialProviderCredentialEvents ICredentialProviderCredentialEvents;

DEFINE_GUID(IID_ICredentialProvider, 0xd27c3481,0x5a1c,0x45b2,0x8a,0xaa,0xc2,0x0e,0xbb,0xe8,0x22,0x9e);
DEFINE_GUID(IID_ICredentialProviderCredential, 0x63913a93,0x40c1,0x481a,0x81,0x8d,0x40,0x72,0xff,0x8c,0x70,0xcc);
DEFINE_GUID(IID_ICredentialProviderFilter, 0xa5da53f9,0xd475,0x4080,0xa1,0x20,0x91,0x0c,0x4a,0x73,0x98,0x80);
DEFINE_GUID(IID_ICredentialProviderEvents, 0x34201e5a,0xa787,0x41a3,0xa5,0xa4,0xbd,0x6d,0xcf,0x2a,0x85,0x4e);
DEFINE_GUID(IID_ICredentialProviderCredentialEvents, 0xfa6fa76b,0x66b7,0x4b11,0x95,0xf1,0x86,0x17,0x11,0x18,0xe8,0x16);

#undef INTERFACE
#define INTERFACE ICredentialProvider
DECLARE_INTERFACE_IID_(ICredentialProvider, IUnknown, "d27c3481-5a1c-45b2-8aaa-c20ebbe8229e")
{
    STDMETHOD(QueryInterface)(THIS_ REFIID, void **) PURE;
    STDMETHOD_(ULONG, AddRef)(THIS) PURE;
    STDMETHOD_(ULONG, Release)(THIS) PURE;
    STDMETHOD(SetUsageScenario)(THIS_ CREDENTIAL_PROVIDER_USAGE_SCENARIO, DWORD) PURE;
    STDMETHOD(SetSerialization)(THIS_ const CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION *) PURE;
    STDMETHOD(Advise)(THIS_ ICredentialProviderEvents *, UINT_PTR) PURE;
    STDMETHOD(UnAdvise)(THIS) PURE;
    STDMETHOD(GetFieldDescriptorCount)(THIS_ DWORD *) PURE;
    STDMETHOD(GetFieldDescriptorAt)(THIS_ DWORD, CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR **) PURE;
    STDMETHOD(GetCredentialCount)(THIS_ DWORD *, DWORD *, BOOL *) PURE;
    STDMETHOD(GetCredentialAt)(THIS_ DWORD, ICredentialProviderCredential **) PURE;
};

#undef INTERFACE
#define INTERFACE ICredentialProviderCredential
DECLARE_INTERFACE_IID_(ICredentialProviderCredential, IUnknown, "63913a93-40c1-481a-818d-4072ff8c70cc")
{
    STDMETHOD(QueryInterface)(THIS_ REFIID, void **) PURE;
    STDMETHOD_(ULONG, AddRef)(THIS) PURE;
    STDMETHOD_(ULONG, Release)(THIS) PURE;
    STDMETHOD(Advise)(THIS_ ICredentialProviderCredentialEvents *) PURE;
    STDMETHOD(UnAdvise)(THIS) PURE;
    STDMETHOD(SetSelected)(THIS_ BOOL *) PURE;
    STDMETHOD(SetDeselected)(THIS) PURE;
    STDMETHOD(GetFieldState)(THIS_ DWORD, CREDENTIAL_PROVIDER_FIELD_STATE *, CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE *) PURE;
    STDMETHOD(GetStringValue)(THIS_ DWORD, LPWSTR *) PURE;
    STDMETHOD(GetBitmapValue)(THIS_ DWORD, HBITMAP *) PURE;
    STDMETHOD(GetCheckboxValue)(THIS_ DWORD, BOOL *, LPWSTR *) PURE;
    STDMETHOD(GetSubmitButtonValue)(THIS_ DWORD, DWORD *) PURE;
    STDMETHOD(GetComboBoxValueCount)(THIS_ DWORD, DWORD *, DWORD *) PURE;
    STDMETHOD(GetComboBoxValueAt)(THIS_ DWORD, DWORD, LPWSTR *) PURE;
    STDMETHOD(SetStringValue)(THIS_ DWORD, LPCWSTR) PURE;
    STDMETHOD(SetCheckboxValue)(THIS_ DWORD, BOOL) PURE;
    STDMETHOD(SetComboBoxSelectedValue)(THIS_ DWORD, DWORD) PURE;
    STDMETHOD(CommandLinkClicked)(THIS_ DWORD) PURE;
    STDMETHOD(GetSerialization)(THIS_ CREDENTIAL_PROVIDER_GET_SERIALIZATION_RESPONSE *, CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION *, LPWSTR *, CREDENTIAL_PROVIDER_STATUS_ICON *) PURE;
    STDMETHOD(ReportResult)(THIS_ NTSTATUS, NTSTATUS, LPWSTR *, CREDENTIAL_PROVIDER_STATUS_ICON *) PURE;
};

#undef INTERFACE
#define INTERFACE ICredentialProviderFilter
DECLARE_INTERFACE_IID_(ICredentialProviderFilter, IUnknown, "a5da53f9-d475-4080-a120-910c4a739880")
{
    STDMETHOD(QueryInterface)(THIS_ REFIID, void **) PURE;
    STDMETHOD_(ULONG, AddRef)(THIS) PURE;
    STDMETHOD_(ULONG, Release)(THIS) PURE;
    STDMETHOD(Filter)(THIS_ CREDENTIAL_PROVIDER_USAGE_SCENARIO, DWORD, GUID *, BOOL *, DWORD) PURE;
    STDMETHOD(UpdateRemoteCredential)(THIS_ const CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION *, CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION *) PURE;
};

#undef INTERFACE
#define INTERFACE ICredentialProviderEvents
DECLARE_INTERFACE_IID_(ICredentialProviderEvents, IUnknown, "34201e5a-a787-41a3-a5a4-bd6dcf2a854e")
{
    STDMETHOD(QueryInterface)(THIS_ REFIID, void **) PURE;
    STDMETHOD_(ULONG, AddRef)(THIS) PURE;
    STDMETHOD_(ULONG, Release)(THIS) PURE;
    STDMETHOD(CredentialsChanged)(THIS_ UINT_PTR) PURE;
};

#undef INTERFACE
#define INTERFACE ICredentialProviderCredentialEvents
DECLARE_INTERFACE_IID_(ICredentialProviderCredentialEvents, IUnknown, "fa6fa76b-66b7-4b11-95f1-86171118e816")
{
    STDMETHOD(QueryInterface)(THIS_ REFIID, void **) PURE;
    STDMETHOD_(ULONG, AddRef)(THIS) PURE;
    STDMETHOD_(ULONG, Release)(THIS) PURE;
    STDMETHOD(SetFieldState)(THIS_ ICredentialProviderCredential *, DWORD, CREDENTIAL_PROVIDER_FIELD_STATE) PURE;
    STDMETHOD(SetFieldInteractiveState)(THIS_ ICredentialProviderCredential *, DWORD, CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE) PURE;
    STDMETHOD(SetFieldString)(THIS_ ICredentialProviderCredential *, DWORD, LPCWSTR) PURE;
    STDMETHOD(SetFieldCheckbox)(THIS_ ICredentialProviderCredential *, DWORD, BOOL, LPCWSTR) PURE;
    STDMETHOD(SetFieldBitmap)(THIS_ ICredentialProviderCredential *, DWORD, HBITMAP) PURE;
    STDMETHOD(SetFieldComboBoxSelectedItem)(THIS_ ICredentialProviderCredential *, DWORD, DWORD) PURE;
    STDMETHOD(DeleteFieldComboBoxItem)(THIS_ ICredentialProviderCredential *, DWORD, DWORD) PURE;
    STDMETHOD(AppendFieldComboBoxItem)(THIS_ ICredentialProviderCredential *, DWORD, LPCWSTR) PURE;
    STDMETHOD(SetFieldSubmitButton)(THIS_ ICredentialProviderCredential *, DWORD, DWORD) PURE;
    STDMETHOD(OnCreatingWindow)(THIS_ HWND *) PURE;
};
#undef INTERFACE

#if defined(COBJMACROS) && (!defined(__cplusplus) || defined(CINTERFACE))
#define ICredentialProvider_QueryInterface(This,a0,a1) ((This)->lpVtbl->QueryInterface((This),(a0),(a1)))
#define ICredentialProvider_AddRef(This) ((This)->lpVtbl->AddRef((This)))
#define ICredentialProvider_Release(This) ((This)->lpVtbl->Release((This)))
#define ICredentialProvider_SetUsageScenario(This,a0,a1) ((This)->lpVtbl->SetUsageScenario((This),(a0),(a1)))
#define ICredentialProvider_SetSerialization(This,a0) ((This)->lpVtbl->SetSerialization((This),(a0)))
#define ICredentialProvider_Advise(This,a0,a1) ((This)->lpVtbl->Advise((This),(a0),(a1)))
#define ICredentialProvider_UnAdvise(This) ((This)->lpVtbl->UnAdvise((This)))
#define ICredentialProvider_GetFieldDescriptorCount(This,a0) ((This)->lpVtbl->GetFieldDescriptorCount((This),(a0)))
#define ICredentialProvider_GetFieldDescriptorAt(This,a0,a1) ((This)->lpVtbl->GetFieldDescriptorAt((This),(a0),(a1)))
#define ICredentialProvider_GetCredentialCount(This,a0,a1,a2) ((This)->lpVtbl->GetCredentialCount((This),(a0),(a1),(a2)))
#define ICredentialProvider_GetCredentialAt(This,a0,a1) ((This)->lpVtbl->GetCredentialAt((This),(a0),(a1)))
#define ICredentialProviderCredential_QueryInterface(This,a0,a1) ((This)->lpVtbl->QueryInterface((This),(a0),(a1)))
#define ICredentialProviderCredential_AddRef(This) ((This)->lpVtbl->AddRef((This)))
#define ICredentialProviderCredential_Release(This) ((This)->lpVtbl->Release((This)))
#define ICredentialProviderCredential_Advise(This,a0) ((This)->lpVtbl->Advise((This),(a0)))
#define ICredentialProviderCredential_UnAdvise(This) ((This)->lpVtbl->UnAdvise((This)))
#define ICredentialProviderCredential_SetSelected(This,a0) ((This)->lpVtbl->SetSelected((This),(a0)))
#define ICredentialProviderCredential_SetDeselected(This) ((This)->lpVtbl->SetDeselected((This)))
#define ICredentialProviderCredential_GetFieldState(This,a0,a1,a2) ((This)->lpVtbl->GetFieldState((This),(a0),(a1),(a2)))
#define ICredentialProviderCredential_GetStringValue(This,a0,a1) ((This)->lpVtbl->GetStringValue((This),(a0),(a1)))
#define ICredentialProviderCredential_GetBitmapValue(This,a0,a1) ((This)->lpVtbl->GetBitmapValue((This),(a0),(a1)))
#define ICredentialProviderCredential_GetCheckboxValue(This,a0,a1,a2) ((This)->lpVtbl->GetCheckboxValue((This),(a0),(a1),(a2)))
#define ICredentialProviderCredential_GetSubmitButtonValue(This,a0,a1) ((This)->lpVtbl->GetSubmitButtonValue((This),(a0),(a1)))
#define ICredentialProviderCredential_GetComboBoxValueCount(This,a0,a1,a2) ((This)->lpVtbl->GetComboBoxValueCount((This),(a0),(a1),(a2)))
#define ICredentialProviderCredential_GetComboBoxValueAt(This,a0,a1,a2) ((This)->lpVtbl->GetComboBoxValueAt((This),(a0),(a1),(a2)))
#define ICredentialProviderCredential_SetStringValue(This,a0,a1) ((This)->lpVtbl->SetStringValue((This),(a0),(a1)))
#define ICredentialProviderCredential_SetCheckboxValue(This,a0,a1) ((This)->lpVtbl->SetCheckboxValue((This),(a0),(a1)))
#define ICredentialProviderCredential_SetComboBoxSelectedValue(This,a0,a1) ((This)->lpVtbl->SetComboBoxSelectedValue((This),(a0),(a1)))
#define ICredentialProviderCredential_CommandLinkClicked(This,a0) ((This)->lpVtbl->CommandLinkClicked((This),(a0)))
#define ICredentialProviderCredential_GetSerialization(This,a0,a1,a2,a3) ((This)->lpVtbl->GetSerialization((This),(a0),(a1),(a2),(a3)))
#define ICredentialProviderCredential_ReportResult(This,a0,a1,a2,a3) ((This)->lpVtbl->ReportResult((This),(a0),(a1),(a2),(a3)))
#define ICredentialProviderFilter_QueryInterface(This,a0,a1) ((This)->lpVtbl->QueryInterface((This),(a0),(a1)))
#define ICredentialProviderFilter_AddRef(This) ((This)->lpVtbl->AddRef((This)))
#define ICredentialProviderFilter_Release(This) ((This)->lpVtbl->Release((This)))
#define ICredentialProviderFilter_Filter(This,a0,a1,a2,a3,a4) ((This)->lpVtbl->Filter((This),(a0),(a1),(a2),(a3),(a4)))
#define ICredentialProviderFilter_UpdateRemoteCredential(This,a0,a1) ((This)->lpVtbl->UpdateRemoteCredential((This),(a0),(a1)))
#define ICredentialProviderEvents_QueryInterface(This,a0,a1) ((This)->lpVtbl->QueryInterface((This),(a0),(a1)))
#define ICredentialProviderEvents_AddRef(This) ((This)->lpVtbl->AddRef((This)))
#define ICredentialProviderEvents_Release(This) ((This)->lpVtbl->Release((This)))
#define ICredentialProviderEvents_CredentialsChanged(This,a0) ((This)->lpVtbl->CredentialsChanged((This),(a0)))
#define ICredentialProviderCredentialEvents_QueryInterface(This,a0,a1) ((This)->lpVtbl->QueryInterface((This),(a0),(a1)))
#define ICredentialProviderCredentialEvents_AddRef(This) ((This)->lpVtbl->AddRef((This)))
#define ICredentialProviderCredentialEvents_Release(This) ((This)->lpVtbl->Release((This)))
#define ICredentialProviderCredentialEvents_SetFieldState(This,a0,a1,a2) ((This)->lpVtbl->SetFieldState((This),(a0),(a1),(a2)))
#define ICredentialProviderCredentialEvents_SetFieldInteractiveState(This,a0,a1,a2) ((This)->lpVtbl->SetFieldInteractiveState((This),(a0),(a1),(a2)))
#define ICredentialProviderCredentialEvents_SetFieldString(This,a0,a1,a2) ((This)->lpVtbl->SetFieldString((This),(a0),(a1),(a2)))
#define ICredentialProviderCredentialEvents_SetFieldCheckbox(This,a0,a1,a2,a3) ((This)->lpVtbl->SetFieldCheckbox((This),(a0),(a1),(a2),(a3)))
#define ICredentialProviderCredentialEvents_SetFieldBitmap(This,a0,a1,a2) ((This)->lpVtbl->SetFieldBitmap((This),(a0),(a1),(a2)))
#define ICredentialProviderCredentialEvents_SetFieldComboBoxSelectedItem(This,a0,a1,a2) ((This)->lpVtbl->SetFieldComboBoxSelectedItem((This),(a0),(a1),(a2)))
#define ICredentialProviderCredentialEvents_DeleteFieldComboBoxItem(This,a0,a1,a2) ((This)->lpVtbl->DeleteFieldComboBoxItem((This),(a0),(a1),(a2)))
#define ICredentialProviderCredentialEvents_AppendFieldComboBoxItem(This,a0,a1,a2) ((This)->lpVtbl->AppendFieldComboBoxItem((This),(a0),(a1),(a2)))
#define ICredentialProviderCredentialEvents_SetFieldSubmitButton(This,a0,a1,a2) ((This)->lpVtbl->SetFieldSubmitButton((This),(a0),(a1),(a2)))
#define ICredentialProviderCredentialEvents_OnCreatingWindow(This,a0) ((This)->lpVtbl->OnCreatingWindow((This),(a0)))
#endif
