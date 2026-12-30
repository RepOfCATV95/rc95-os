/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    In-box credential provider COM contract regression
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#define COBJMACROS
#include <apitest.h>
#include <reactos/logon/credentialprovidercom.h>

START_TEST(provider_com)
{
    typedef HRESULT (WINAPI *GETCLASS)(REFCLSID, REFIID, void **);
    typedef HRESULT (WINAPI *CANUNLOAD)(void);
    HMODULE Module = LoadLibraryW(L"rc95credprov.dll");
    GETCLASS GetClass;
    CANUNLOAD CanUnload;
    IClassFactory *Factory = NULL;
    IRc95CredentialProvider *Provider = NULL;
    RC95_CP_FIELD_INFO Field;
    RC95_CP_PACKET Packet = {0};
    DWORD Count = 0;
    HRESULT Hr;

    ok(Module != NULL, "Provider module missing: %lu\n", GetLastError());
    if (!Module) return;
    GetClass = (GETCLASS)GetProcAddress(Module, "DllGetClassObject");
    CanUnload = (CANUNLOAD)GetProcAddress(Module, "DllCanUnloadNow");
    ok(GetClass && CanUnload, "Missing COM exports\n");
    if (!GetClass || !CanUnload) goto Cleanup;
    ok(CanUnload() == S_OK, "New module not unloadable\n");
    Hr = GetClass(&IID_IRc95CredentialProvider, &IID_IClassFactory, (void **)&Factory);
    ok(Hr == CLASS_E_CLASSNOTAVAILABLE && !Factory, "Accepted invalid class\n");
    Hr = GetClass(&CLSID_Rc95PasswordProvider, &IID_IClassFactory, (void **)&Factory);
    ok(Hr == S_OK && Factory, "Factory creation failed: %lx\n", Hr);
    if (FAILED(Hr) || !Factory) goto Cleanup;
    ok(CanUnload() == S_FALSE, "Live factory not counted\n");
    Hr = IClassFactory_CreateInstance(Factory, NULL, &IID_IRc95CredentialProvider, (void **)&Provider);
    ok(Hr == S_OK && Provider, "Provider creation failed: %lx\n", Hr);
    if (FAILED(Hr) || !Provider) goto Cleanup;
    ok(Provider->lpVtbl->SetUsageScenario(Provider, Rc95CpSecurity) == E_INVALIDARG,
       "Security menu accepted as credential scenario\n");
    ok(Provider->lpVtbl->GetFieldCount(Provider, &Count) == E_UNEXPECTED && !Count,
       "Uninitialized scenario exposed fields\n");
    ok(Provider->lpVtbl->SetUsageScenario(Provider, Rc95CpLogon) == S_OK, "Logon rejected\n");
    ok(Provider->lpVtbl->GetFieldCount(Provider, &Count) == S_OK && Count == 3,
       "Unexpected logon field count\n");
    ok(Provider->lpVtbl->GetFieldDescriptor(Provider, 2, &Field) == S_OK &&
       Field.Id == Rc95FieldPassword && Field.Secret, "Password not secret\n");
    ok(Provider->lpVtbl->GetSerialization(Provider, &Packet) == E_INVALIDARG,
       "Empty user accepted\n");
    Packet.User[0] = 'u';
    ok(Provider->lpVtbl->GetSerialization(Provider, &Packet) == S_OK &&
       Rc95CpValidate(&Packet, Rc95CpLogon), "Valid logon packet rejected\n");
    ZeroMemory(&Packet, sizeof(Packet));
    ok(Provider->lpVtbl->SetUsageScenario(Provider, Rc95CpExpiredPassword) == S_OK,
       "Expired-password scenario rejected\n");
    Packet.NewPassword[0] = 'n';
    ok(Provider->lpVtbl->GetSerialization(Provider, &Packet) == E_INVALIDARG,
       "Mismatched confirmation accepted\n");
    Packet.ConfirmPassword[0] = 'n';
    ok(Provider->lpVtbl->GetSerialization(Provider, &Packet) == S_OK &&
       Rc95CpValidate(&Packet, Rc95CpExpiredPassword), "Valid change packet rejected\n");
    SecureZeroMemory(&Packet, sizeof(Packet));

Cleanup:
    if (Provider) Provider->lpVtbl->Release(Provider);
    if (Factory) IClassFactory_Release(Factory);
    if (CanUnload) ok(CanUnload() == S_OK, "COM references leaked\n");
    FreeLibrary(Module);
}
