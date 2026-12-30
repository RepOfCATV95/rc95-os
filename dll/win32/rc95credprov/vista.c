/*
 * PROJECT:    RC95-OS Logon
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Vista password credential provider and credential tile COM objects
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#define COBJMACROS
#include <windows.h>
#include <credentialprovider.h>
#include <reactos/logon/credentialprovidercom.h>

extern LONG Rc95ProviderObjects;

#define SUBMIT_FIELD 6

typedef struct
{
    ICredentialProviderCredential Interface;
    LONG References;
    DWORD Scenario;
    RC95_CP_PACKET Packet;
    ICredentialProviderCredentialEvents *Events;
} TILE;

typedef struct
{
    ICredentialProvider Public;
    IRc95CredentialProvider Private;
    ICredentialProviderFilter Filter;
    LONG References;
    DWORD Scenario;
    TILE *Tile;
    ICredentialProviderEvents *Events;
    UINT_PTR Context;
} PROVIDER;

static const RC95_CP_FIELD_INFO LogonFields[] =
{
    {Rc95FieldUser, FALSE, L"User name"},
    {Rc95FieldDomain, FALSE, L"Domain or computer"},
    {Rc95FieldPassword, TRUE, L"Password"}
};
static const RC95_CP_FIELD_INFO ChangeFields[] =
{
    {Rc95FieldPassword, TRUE, L"Current password"},
    {Rc95FieldNewPassword, TRUE, L"New password"},
    {Rc95FieldConfirmPassword, TRUE, L"Confirm new password"}
};

static DWORD MapScenario(CREDENTIAL_PROVIDER_USAGE_SCENARIO Scenario)
{
    switch (Scenario)
    {
        case CPUS_LOGON: return Rc95CpLogon;
        case CPUS_UNLOCK_WORKSTATION: return Rc95CpUnlock;
        case CPUS_CHANGE_PASSWORD: return Rc95CpChangePassword;
        default: return 0;
    }
}

static const RC95_CP_FIELD_INFO *Fields(DWORD Scenario)
{
    if (!Scenario) return NULL;
    return Rc95CpPasswordChange(Scenario) ? ChangeFields : LogonFields;
}

static const RC95_CP_FIELD_INFO *FieldById(DWORD Scenario, DWORD Id)
{
    const RC95_CP_FIELD_INFO *List = Fields(Scenario);
    unsigned i;
    if (!List) return NULL;
    for (i = 0; i < 3; ++i)
        if (List[i].Id == Id) return &List[i];
    return NULL;
}

static uint16_t *FieldBuffer(TILE *Tile, DWORD Id)
{
    if (!FieldById(Tile->Scenario, Id)) return NULL;
    switch (Id)
    {
        case Rc95FieldUser: return Tile->Packet.User;
        case Rc95FieldDomain: return Tile->Packet.Domain;
        case Rc95FieldPassword: return Tile->Packet.Password;
        case Rc95FieldNewPassword: return Tile->Packet.NewPassword;
        case Rc95FieldConfirmPassword: return Tile->Packet.ConfirmPassword;
        default: return NULL;
    }
}

static HRESULT CopyString(LPCWSTR Value, LPWSTR *Out)
{
    SIZE_T Bytes;
    if (!Out) return E_POINTER;
    *Out = NULL;
    Bytes = (lstrlenW(Value) + 1) * sizeof(WCHAR);
    *Out = CoTaskMemAlloc(Bytes);
    if (!*Out) return E_OUTOFMEMORY;
    CopyMemory(*Out, Value, Bytes);
    return S_OK;
}

static void ClearSecrets(TILE *Tile)
{
    SecureZeroMemory(Tile->Packet.Password, sizeof(Tile->Packet.Password));
    SecureZeroMemory(Tile->Packet.NewPassword, sizeof(Tile->Packet.NewPassword));
    SecureZeroMemory(Tile->Packet.ConfirmPassword, sizeof(Tile->Packet.ConfirmPassword));
}

static HRESULT STDMETHODCALLTYPE TileQuery(ICredentialProviderCredential *This, REFIID Iid, void **Out)
{
    if (!Out) return E_POINTER;
    *Out = NULL;
    if (!IsEqualIID(Iid, &IID_IUnknown) && !IsEqualIID(Iid, &IID_ICredentialProviderCredential))
        return E_NOINTERFACE;
    *Out = This;
    ICredentialProviderCredential_AddRef(This);
    return S_OK;
}
static ULONG STDMETHODCALLTYPE TileAddRef(ICredentialProviderCredential *This)
{
    return InterlockedIncrement(&((TILE *)This)->References);
}
static HRESULT STDMETHODCALLTYPE TileUnAdvise(ICredentialProviderCredential *This)
{
    TILE *Tile = (TILE *)This;
    ICredentialProviderCredentialEvents *Events = Tile->Events;
    Tile->Events = NULL;
    if (Events) ICredentialProviderCredentialEvents_Release(Events);
    return S_OK;
}
static ULONG STDMETHODCALLTYPE TileRelease(ICredentialProviderCredential *This)
{
    TILE *Tile = (TILE *)This;
    LONG Count = InterlockedDecrement(&Tile->References);
    if (!Count)
    {
        TileUnAdvise(This);
        SecureZeroMemory(&Tile->Packet, sizeof(Tile->Packet));
        HeapFree(GetProcessHeap(), 0, Tile);
        InterlockedDecrement(&Rc95ProviderObjects);
    }
    return Count;
}
static HRESULT STDMETHODCALLTYPE TileAdvise(ICredentialProviderCredential *This, ICredentialProviderCredentialEvents *Events)
{
    TILE *Tile = (TILE *)This;
    if (!Events) return E_POINTER;
    ICredentialProviderCredentialEvents_AddRef(Events);
    TileUnAdvise(This);
    Tile->Events = Events;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE TileSelected(ICredentialProviderCredential *This, BOOL *Auto)
{
    UNREFERENCED_PARAMETER(This);
    if (!Auto) return E_POINTER;
    *Auto = FALSE;
    return S_OK;
}
static void NotifyCleared(TILE *Tile)
{
    ICredentialProviderCredentialEvents *Events = Tile->Events;
    const RC95_CP_FIELD_INFO *List = Fields(Tile->Scenario);
    unsigned i;
    if (!Events || !List) return;
    ICredentialProviderCredentialEvents_AddRef(Events);
    for (i = 0; i < 3; ++i)
        if (List[i].Secret)
            ICredentialProviderCredentialEvents_SetFieldString(Events, &Tile->Interface,
                                                               List[i].Id, L"");
    ICredentialProviderCredentialEvents_Release(Events);
}

static HRESULT STDMETHODCALLTYPE TileDeselected(ICredentialProviderCredential *This)
{
    ClearSecrets((TILE *)This);
    NotifyCleared((TILE *)This);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE TileState(ICredentialProviderCredential *This, DWORD Id,
    CREDENTIAL_PROVIDER_FIELD_STATE *State, CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE *Interactive)
{
    TILE *Tile = (TILE *)This;
    if (!State || !Interactive) return E_POINTER;
    *State = CPFS_HIDDEN;
    *Interactive = CPFIS_NONE;
    if (!Tile->Scenario || (Id != SUBMIT_FIELD && !FieldById(Tile->Scenario, Id))) return E_INVALIDARG;
    *State = CPFS_DISPLAY_IN_SELECTED_TILE;
    if (Id == Fields(Tile->Scenario)[0].Id) *Interactive = CPFIS_FOCUSED;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE TileGetString(ICredentialProviderCredential *This, DWORD Id, LPWSTR *Out)
{
    uint16_t *Value = FieldBuffer((TILE *)This, Id);
    if (!Out) return E_POINTER;
    *Out = NULL;
    if (Id == SUBMIT_FIELD) return CopyString(L"Submit", Out);
    if (!Value) return E_INVALIDARG;
    return CopyString((LPCWSTR)Value, Out);
}
static HRESULT STDMETHODCALLTYPE TileGetBitmap(ICredentialProviderCredential *This, DWORD Id, HBITMAP *Out)
{
    UNREFERENCED_PARAMETER(This); UNREFERENCED_PARAMETER(Id);
    if (!Out) return E_POINTER;
    *Out = NULL; return E_INVALIDARG;
}
static HRESULT STDMETHODCALLTYPE TileGetCheckbox(ICredentialProviderCredential *This, DWORD Id, BOOL *Checked, LPWSTR *Label)
{
    UNREFERENCED_PARAMETER(This); UNREFERENCED_PARAMETER(Id);
    if (!Checked || !Label) return E_POINTER;
    *Checked = FALSE; *Label = NULL; return E_INVALIDARG;
}
static HRESULT STDMETHODCALLTYPE TileGetSubmit(ICredentialProviderCredential *This, DWORD Id, DWORD *Adjacent)
{
    if (!Adjacent) return E_POINTER;
    *Adjacent = 0;
    if (Id != SUBMIT_FIELD || !((TILE *)This)->Scenario) return E_INVALIDARG;
    *Adjacent = Fields(((TILE *)This)->Scenario)[2].Id;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE TileGetComboCount(ICredentialProviderCredential *This, DWORD Id, DWORD *Count, DWORD *Selected)
{
    UNREFERENCED_PARAMETER(This); UNREFERENCED_PARAMETER(Id);
    if (!Count || !Selected) return E_POINTER;
    *Count = 0; *Selected = 0; return E_INVALIDARG;
}
static HRESULT STDMETHODCALLTYPE TileGetComboAt(ICredentialProviderCredential *This, DWORD Id, DWORD Item, LPWSTR *Out)
{
    UNREFERENCED_PARAMETER(This); UNREFERENCED_PARAMETER(Id); UNREFERENCED_PARAMETER(Item);
    if (!Out) return E_POINTER;
    *Out = NULL; return E_INVALIDARG;
}
static HRESULT STDMETHODCALLTYPE TileSetString(ICredentialProviderCredential *This, DWORD Id, LPCWSTR Value)
{
    uint16_t *Dest = FieldBuffer((TILE *)This, Id);
    SIZE_T Len = 0;
    if (!Dest || !Value) return E_INVALIDARG;
    while (Len < RC95_CP_TEXT_MAX && Value[Len]) ++Len;
    if (Len == RC95_CP_TEXT_MAX) return E_INVALIDARG;
    SecureZeroMemory(Dest, RC95_CP_TEXT_MAX * sizeof(*Dest));
    CopyMemory(Dest, Value, Len * sizeof(*Dest));
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE TileSetCheckbox(ICredentialProviderCredential *This, DWORD Id, BOOL Value)
{
    UNREFERENCED_PARAMETER(This); UNREFERENCED_PARAMETER(Id); UNREFERENCED_PARAMETER(Value);
    return E_INVALIDARG;
}
static HRESULT STDMETHODCALLTYPE TileSetCombo(ICredentialProviderCredential *This, DWORD Id, DWORD Value)
{
    UNREFERENCED_PARAMETER(This); UNREFERENCED_PARAMETER(Id); UNREFERENCED_PARAMETER(Value);
    return E_INVALIDARG;
}
static HRESULT STDMETHODCALLTYPE TileCommand(ICredentialProviderCredential *This, DWORD Id)
{
    UNREFERENCED_PARAMETER(This); UNREFERENCED_PARAMETER(Id); return E_INVALIDARG;
}

static BOOL CompletePacket(RC95_CP_PACKET *Packet, DWORD Scenario)
{
    Packet->Size = sizeof(*Packet);
    Packet->Version = RC95_CP_VERSION;
    Packet->Provider = RC95_CP_PASSWORD;
    Packet->Scenario = Scenario;
    Packet->Action = Rc95CpPasswordChange(Scenario) ? Rc95CpChangeSubmit : Rc95CpSubmit;
    return Rc95CpValidate(Packet, Scenario);
}

/* Serialize local MSV interactive credentials with offsets, never process
 * addresses. The secure RC95 host uses its existing independently validated
 * private packet path for authentication, including password changes. */
static void PackString(UNICODE_STRING *String, BYTE *Base, BYTE **Tail, const uint16_t *Value)
{
    SIZE_T Bytes = lstrlenW((LPCWSTR)Value) * sizeof(WCHAR);
    String->Length = (USHORT)Bytes;
    String->MaximumLength = (USHORT)(Bytes + sizeof(WCHAR));
    String->Buffer = (PWSTR)(ULONG_PTR)(*Tail - Base);
    CopyMemory(*Tail, Value, Bytes + sizeof(WCHAR));
    *Tail += Bytes + sizeof(WCHAR);
}

static HRESULT STDMETHODCALLTYPE TileSerialization(ICredentialProviderCredential *This,
    CREDENTIAL_PROVIDER_GET_SERIALIZATION_RESPONSE *Response,
    CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION *Serialization,
    LPWSTR *Text, CREDENTIAL_PROVIDER_STATUS_ICON *Icon)
{
    TILE *Tile = (TILE *)This;
    PMSV1_0_INTERACTIVE_LOGON Logon;
    LSA_STRING Name;
    HANDLE Lsa;
    ULONG Package, Size;
    NTSTATUS Status;
    BYTE *Tail;
    if (!Response || !Serialization || !Text || !Icon) return E_POINTER;
    *Response = CPGSR_NO_CREDENTIAL_NOT_FINISHED;
    ZeroMemory(Serialization, sizeof(*Serialization));
    *Text = NULL; *Icon = CPSI_NONE;
    if (!CompletePacket(&Tile->Packet, Tile->Scenario))
        return S_OK;
    if (Rc95CpPasswordChange(Tile->Scenario))
        return E_NOTIMPL; /* RC95 password change uses account-bound NetUserChangePassword. */
    Status = LsaConnectUntrusted(&Lsa);
    if (Status < 0) return HRESULT_FROM_WIN32(LsaNtStatusToWinError(Status));
    Name.Buffer = MSV1_0_PACKAGE_NAME;
    Name.Length = sizeof(MSV1_0_PACKAGE_NAME) - 1;
    Name.MaximumLength = sizeof(MSV1_0_PACKAGE_NAME);
    Status = LsaLookupAuthenticationPackage(Lsa, &Name, &Package);
    LsaDeregisterLogonProcess(Lsa);
    if (Status < 0) return HRESULT_FROM_WIN32(LsaNtStatusToWinError(Status));
    Size = sizeof(*Logon) + (lstrlenW((LPCWSTR)Tile->Packet.Domain) +
        lstrlenW((LPCWSTR)Tile->Packet.User) + lstrlenW((LPCWSTR)Tile->Packet.Password) + 3) * sizeof(WCHAR);
    Logon = CoTaskMemAlloc(Size);
    if (!Logon) return E_OUTOFMEMORY;
    ZeroMemory(Logon, Size);
    Logon->MessageType = Tile->Scenario == Rc95CpUnlock ? MsV1_0WorkstationUnlockLogon : MsV1_0InteractiveLogon;
    Tail = (BYTE *)(Logon + 1);
    PackString(&Logon->LogonDomainName, (BYTE *)Logon, &Tail, Tile->Packet.Domain);
    PackString(&Logon->UserName, (BYTE *)Logon, &Tail, Tile->Packet.User);
    PackString(&Logon->Password, (BYTE *)Logon, &Tail, Tile->Packet.Password);
    Serialization->ulAuthenticationPackage = Package;
    Serialization->clsidCredentialProvider = CLSID_Rc95PasswordProvider;
    Serialization->cbSerialization = Size;
    Serialization->rgbSerialization = (BYTE *)Logon;
    *Response = CPGSR_RETURN_CREDENTIAL_FINISHED;
    ClearSecrets(Tile);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE TileReport(ICredentialProviderCredential *This, NTSTATUS Status, NTSTATUS SubStatus,
    LPWSTR *Text, CREDENTIAL_PROVIDER_STATUS_ICON *Icon)
{
    TILE *Tile = (TILE *)This;
    UNREFERENCED_PARAMETER(SubStatus);
    if (!Text || !Icon) return E_POINTER;
    *Text = NULL; *Icon = Status < 0 ? CPSI_ERROR : CPSI_NONE;
    ClearSecrets(Tile);
    NotifyCleared(Tile);
    if (Status < 0) return CopyString(L"Sign-in failed. Please try again.", Text);
    return S_OK;
}

static ICredentialProviderCredentialVtbl TileVtbl =
{
    TileQuery, TileAddRef, TileRelease, TileAdvise, TileUnAdvise, TileSelected,
    TileDeselected, TileState, TileGetString, TileGetBitmap, TileGetCheckbox,
    TileGetSubmit, TileGetComboCount, TileGetComboAt, TileSetString, TileSetCheckbox,
    TileSetCombo, TileCommand, TileSerialization, TileReport
};

static HRESULT SetScenario(PROVIDER *Provider, DWORD Scenario)
{
    TILE *Tile;
    if (!Rc95CpFindProvider(RC95_CP_PASSWORD, Scenario))
    {
        if (Provider->Tile)
        {
            ClearSecrets(Provider->Tile);
            Provider->Tile->Scenario = 0;
            TileRelease(&Provider->Tile->Interface);
            Provider->Tile = NULL;
        }
        Provider->Scenario = 0;
        return E_INVALIDARG;
    }
    Tile = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Tile));
    if (!Tile) return E_OUTOFMEMORY;
    Tile->Interface.lpVtbl = &TileVtbl;
    Tile->References = 1;
    Tile->Scenario = Scenario;
    InterlockedIncrement(&Rc95ProviderObjects);
    if (Provider->Tile)
    {
        ClearSecrets(Provider->Tile);
        Provider->Tile->Scenario = 0;
        TileRelease(&Provider->Tile->Interface);
    }
    Provider->Tile = Tile;
    Provider->Scenario = Scenario;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE PublicQuery(ICredentialProvider *This, REFIID Iid, void **Out)
{
    PROVIDER *Provider = CONTAINING_RECORD(This, PROVIDER, Public);
    if (!Out) return E_POINTER;
    *Out = NULL;
    if (IsEqualIID(Iid, &IID_IUnknown) || IsEqualIID(Iid, &IID_ICredentialProvider))
        *Out = &Provider->Public;
    else if (IsEqualIID(Iid, &IID_IRc95CredentialProvider))
        *Out = &Provider->Private;
    else if (IsEqualIID(Iid, &IID_ICredentialProviderFilter))
        *Out = &Provider->Filter;
    else return E_NOINTERFACE;
    ICredentialProvider_AddRef(This);
    return S_OK;
}
static ULONG STDMETHODCALLTYPE PublicAddRef(ICredentialProvider *This)
{
    return InterlockedIncrement(&CONTAINING_RECORD(This, PROVIDER, Public)->References);
}
static HRESULT STDMETHODCALLTYPE PublicUnAdvise(ICredentialProvider *This)
{
    PROVIDER *Provider = CONTAINING_RECORD(This, PROVIDER, Public);
    ICredentialProviderEvents *Events = Provider->Events;
    Provider->Events = NULL; Provider->Context = 0;
    if (Events) ICredentialProviderEvents_Release(Events);
    return S_OK;
}
static ULONG STDMETHODCALLTYPE PublicRelease(ICredentialProvider *This)
{
    PROVIDER *Provider = CONTAINING_RECORD(This, PROVIDER, Public);
    LONG Count = InterlockedDecrement(&Provider->References);
    if (!Count)
    {
        PublicUnAdvise(This);
        if (Provider->Tile)
        {
            ClearSecrets(Provider->Tile);
            Provider->Tile->Scenario = 0;
            TileRelease(&Provider->Tile->Interface);
        }
        HeapFree(GetProcessHeap(), 0, Provider);
        InterlockedDecrement(&Rc95ProviderObjects);
    }
    return Count;
}
static HRESULT STDMETHODCALLTYPE PublicScenario(ICredentialProvider *This, CREDENTIAL_PROVIDER_USAGE_SCENARIO Scenario, DWORD Flags)
{
    PROVIDER *Provider = CONTAINING_RECORD(This, PROVIDER, Public);
    DWORD Mapped = MapScenario(Scenario);
    HRESULT Hr;
    if (Flags) return E_INVALIDARG;
    Hr = SetScenario(Provider, Mapped);
    if (!Mapped) return E_NOTIMPL;
    if (SUCCEEDED(Hr) && Provider->Events)
    {
        ICredentialProviderEvents *Events = Provider->Events;
        UINT_PTR Context = Provider->Context;
        ICredentialProviderEvents_AddRef(Events);
        ICredentialProviderEvents_CredentialsChanged(Events, Context);
        ICredentialProviderEvents_Release(Events);
    }
    return Hr;
}
static HRESULT STDMETHODCALLTYPE PublicSerialization(ICredentialProvider *This, const CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION *Serialization)
{
    UNREFERENCED_PARAMETER(This);
    return Serialization ? E_NOTIMPL : E_POINTER; /* No remote/autologon credential import. */
}
static HRESULT STDMETHODCALLTYPE PublicAdvise(ICredentialProvider *This, ICredentialProviderEvents *Events, UINT_PTR Context)
{
    PROVIDER *Provider = CONTAINING_RECORD(This, PROVIDER, Public);
    if (!Events) return E_POINTER;
    ICredentialProviderEvents_AddRef(Events);
    PublicUnAdvise(This);
    Provider->Events = Events; Provider->Context = Context;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE PublicCount(ICredentialProvider *This, DWORD *Count)
{
    if (!Count) return E_POINTER;
    *Count = CONTAINING_RECORD(This, PROVIDER, Public)->Scenario ? 4 : 0;
    return *Count ? S_OK : E_UNEXPECTED;
}
static HRESULT STDMETHODCALLTYPE PublicField(ICredentialProvider *This, DWORD Index, CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR **Out)
{
    PROVIDER *Provider = CONTAINING_RECORD(This, PROVIDER, Public);
    CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR *Descriptor;
    const RC95_CP_FIELD_INFO *Info;
    HRESULT Hr;
    if (!Out) return E_POINTER;
    *Out = NULL;
    if (!Provider->Scenario || Index >= 4) return E_INVALIDARG;
    Descriptor = CoTaskMemAlloc(sizeof(*Descriptor));
    if (!Descriptor) return E_OUTOFMEMORY;
    ZeroMemory(Descriptor, sizeof(*Descriptor));
    if (Index == 3)
    {
        Descriptor->dwFieldID = SUBMIT_FIELD;
        Descriptor->cpft = CPFT_SUBMIT_BUTTON;
        Hr = CopyString(L"Submit", &Descriptor->pszLabel);
    }
    else
    {
        Info = &Fields(Provider->Scenario)[Index];
        Descriptor->dwFieldID = Info->Id;
        Descriptor->cpft = Info->Secret ? CPFT_PASSWORD_TEXT : CPFT_EDIT_TEXT;
        Hr = CopyString(Info->Label, &Descriptor->pszLabel);
    }
    if (FAILED(Hr)) { CoTaskMemFree(Descriptor); return Hr; }
    *Out = Descriptor;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE PublicCredentialCount(ICredentialProvider *This, DWORD *Count, DWORD *Default, BOOL *Auto)
{
    if (!Count || !Default || !Auto) return E_POINTER;
    *Count = CONTAINING_RECORD(This, PROVIDER, Public)->Tile ? 1 : 0;
    *Default = *Count ? 0 : CREDENTIAL_PROVIDER_NO_DEFAULT;
    *Auto = FALSE;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE PublicCredentialAt(ICredentialProvider *This, DWORD Index, ICredentialProviderCredential **Out)
{
    PROVIDER *Provider = CONTAINING_RECORD(This, PROVIDER, Public);
    if (!Out) return E_POINTER;
    *Out = NULL;
    if (Index || !Provider->Tile) return E_INVALIDARG;
    *Out = &Provider->Tile->Interface;
    ICredentialProviderCredential_AddRef(*Out);
    return S_OK;
}
static ICredentialProviderVtbl PublicVtbl =
{
    PublicQuery, PublicAddRef, PublicRelease, PublicScenario, PublicSerialization,
    PublicAdvise, PublicUnAdvise, PublicCount, PublicField, PublicCredentialCount, PublicCredentialAt
};

#define PRIVATE_OWNER(This) CONTAINING_RECORD(This, PROVIDER, Private)
static HRESULT STDMETHODCALLTYPE PrivateQuery(IRc95CredentialProvider *This, REFIID Iid, void **Out)
{ return PublicQuery(&PRIVATE_OWNER(This)->Public, Iid, Out); }
static ULONG STDMETHODCALLTYPE PrivateAddRef(IRc95CredentialProvider *This)
{ return PublicAddRef(&PRIVATE_OWNER(This)->Public); }
static ULONG STDMETHODCALLTYPE PrivateRelease(IRc95CredentialProvider *This)
{ return PublicRelease(&PRIVATE_OWNER(This)->Public); }
static HRESULT STDMETHODCALLTYPE PrivateScenario(IRc95CredentialProvider *This, DWORD Scenario)
{ return SetScenario(PRIVATE_OWNER(This), Scenario); }
static HRESULT STDMETHODCALLTYPE PrivateCount(IRc95CredentialProvider *This, DWORD *Count)
{
    if (!Count) return E_POINTER;
    *Count = PRIVATE_OWNER(This)->Scenario ? 3 : 0;
    return *Count ? S_OK : E_UNEXPECTED;
}
static HRESULT STDMETHODCALLTYPE PrivateField(IRc95CredentialProvider *This, DWORD Index, RC95_CP_FIELD_INFO *Info)
{
    if (!Info) return E_POINTER;
    ZeroMemory(Info, sizeof(*Info));
    if (!PRIVATE_OWNER(This)->Scenario || Index >= 3) return E_INVALIDARG;
    *Info = Fields(PRIVATE_OWNER(This)->Scenario)[Index];
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE PrivateSerialize(IRc95CredentialProvider *This, RC95_CP_PACKET *Packet)
{
    if (!Packet) return E_POINTER;
    if (!PRIVATE_OWNER(This)->Scenario) return E_UNEXPECTED;
    return CompletePacket(Packet, PRIVATE_OWNER(This)->Scenario) ? S_OK : E_INVALIDARG;
}
static const IRc95CredentialProviderVtbl PrivateVtbl =
{
    PrivateQuery, PrivateAddRef, PrivateRelease, PrivateScenario, PrivateCount, PrivateField, PrivateSerialize
};

#define FILTER_OWNER(This) CONTAINING_RECORD(This, PROVIDER, Filter)
static HRESULT STDMETHODCALLTYPE FilterQuery(ICredentialProviderFilter *This, REFIID Iid, void **Out)
{ return PublicQuery(&FILTER_OWNER(This)->Public, Iid, Out); }
static ULONG STDMETHODCALLTYPE FilterAddRef(ICredentialProviderFilter *This)
{ return PublicAddRef(&FILTER_OWNER(This)->Public); }
static ULONG STDMETHODCALLTYPE FilterRelease(ICredentialProviderFilter *This)
{ return PublicRelease(&FILTER_OWNER(This)->Public); }
static HRESULT STDMETHODCALLTYPE FilterApply(ICredentialProviderFilter *This, CREDENTIAL_PROVIDER_USAGE_SCENARIO Scenario,
    DWORD Flags, GUID *Classes, BOOL *Allow, DWORD Count)
{
    DWORD i;
    UNREFERENCED_PARAMETER(This); UNREFERENCED_PARAMETER(Flags);
    if (Count && (!Classes || !Allow)) return E_POINTER;
    /* Do not override another filter's decisions or block unrelated classes. */
    if (!MapScenario(Scenario))
        for (i = 0; i < Count; ++i)
            if (IsEqualGUID(&Classes[i], &CLSID_Rc95PasswordProvider)) Allow[i] = FALSE;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE FilterRemote(ICredentialProviderFilter *This,
    const CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION *In, CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION *Out)
{
    UNREFERENCED_PARAMETER(This);
    if (!In || !Out || In == Out) return E_INVALIDARG;
    ZeroMemory(Out, sizeof(*Out));
    return E_NOTIMPL;
}
static ICredentialProviderFilterVtbl FilterVtbl =
{
    FilterQuery, FilterAddRef, FilterRelease, FilterApply, FilterRemote
};

HRESULT Rc95CreateProvider(REFIID Iid, void **Out)
{
    PROVIDER *Provider;
    HRESULT Hr;
    if (!Out) return E_POINTER;
    *Out = NULL;
    Provider = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Provider));
    if (!Provider) return E_OUTOFMEMORY;
    Provider->Public.lpVtbl = &PublicVtbl;
    Provider->Private.lpVtbl = &PrivateVtbl;
    Provider->Filter.lpVtbl = &FilterVtbl;
    Provider->References = 1;
    InterlockedIncrement(&Rc95ProviderObjects);
    Hr = PublicQuery(&Provider->Public, Iid, Out);
    PublicRelease(&Provider->Public);
    return Hr;
}
