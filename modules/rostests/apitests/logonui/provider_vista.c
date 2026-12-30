/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Vista provider public COM identity and field ABI
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#define COBJMACROS
#include <apitest.h>
#include <credentialprovider.h>
#include <reactos/logon/credentialprovidercom.h>

START_TEST(provider_vista)
{
    typedef HRESULT (WINAPI *GETCLASS)(REFCLSID, REFIID, void **);
    HMODULE Module = LoadLibraryW(L"rc95credprov.dll");
    GETCLASS GetClass;
    IClassFactory *Factory = NULL;
    ICredentialProvider *Provider = NULL;
    ICredentialProviderCredential *Tile = NULL;
    ICredentialProviderFilter *Filter = NULL;
    IUnknown *Identity = NULL, *Other = NULL;
    CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR *Field = NULL;
    CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION Code;
    CREDENTIAL_PROVIDER_GET_SERIALIZATION_RESPONSE Response;
    CREDENTIAL_PROVIDER_STATUS_ICON Icon;
    LPWSTR Text = NULL;
    DWORD Count = 0, Default = 0;
    BOOL Auto = TRUE, Allowed[2] = {TRUE, TRUE};
    GUID Classes[2];
    HRESULT Hr;

    Classes[0] = CLSID_Rc95PasswordProvider;
    Classes[1] = IID_IUnknown;
    ok(Module != NULL, "Provider module missing\n");
    if (!Module) return;
    GetClass = (GETCLASS)GetProcAddress(Module, "DllGetClassObject");
    if (!GetClass) goto Cleanup;
    Hr = GetClass(&CLSID_Rc95PasswordProvider, &IID_IClassFactory, (void **)&Factory);
    ok(Hr == S_OK && Factory, "Factory failure: %lx\n", Hr);
    if (!Factory) goto Cleanup;
    Hr = IClassFactory_CreateInstance(Factory, NULL, &IID_ICredentialProvider, (void **)&Provider);
    ok(Hr == S_OK && Provider, "Public provider failure: %lx\n", Hr);
    if (!Provider) goto Cleanup;
    Hr = ICredentialProvider_QueryInterface(Provider, &IID_ICredentialProviderFilter, (void **)&Filter);
    ok(Hr == S_OK && Filter, "Filter QI failed: %lx\n", Hr);
    if (Filter)
    {
        ICredentialProvider_QueryInterface(Provider, &IID_IUnknown, (void **)&Identity);
        ICredentialProviderFilter_QueryInterface(Filter, &IID_IUnknown, (void **)&Other);
        ok(Identity && Identity == Other, "COM identity differs between interfaces\n");
        Hr = ICredentialProviderFilter_Filter(Filter, CPUS_CREDUI, 0, Classes, Allowed, 2);
        ok(Hr == S_OK && !Allowed[0] && Allowed[1], "Filter changed unrelated class or allowed unsupported scenario\n");
    }
    Hr = ICredentialProvider_SetUsageScenario(Provider, CPUS_LOGON, 0);
    ok(Hr == S_OK, "Logon rejected: %lx\n", Hr);
    Hr = ICredentialProvider_GetFieldDescriptorCount(Provider, &Count);
    ok(Hr == S_OK && Count == 4, "Unexpected field count %lu\n", Count);
    Hr = ICredentialProvider_GetFieldDescriptorAt(Provider, 2, &Field);
    ok(Hr == S_OK && Field && Field->cpft == CPFT_PASSWORD_TEXT, "Missing secret field\n");
    if (Field) { CoTaskMemFree(Field->pszLabel); CoTaskMemFree(Field); Field = NULL; }
    Hr = ICredentialProvider_GetCredentialCount(Provider, &Count, &Default, &Auto);
    ok(Hr == S_OK && Count == 1 && Default == 0 && !Auto, "Unexpected credential count/default\n");
    Hr = ICredentialProvider_GetCredentialAt(Provider, 0, &Tile);
    ok(Hr == S_OK && Tile, "Credential tile missing\n");
    if (!Tile) goto Cleanup;
    Hr = ICredentialProviderCredential_SetSelected(Tile, &Auto);
    ok(Hr == S_OK && !Auto, "Unexpected autologon\n");
    Hr = ICredentialProviderCredential_GetSerialization(Tile, &Response, &Code, &Text, &Icon);
    ok(Hr == S_OK && Response == CPGSR_NO_CREDENTIAL_NOT_FINISHED && !Code.rgbSerialization,
       "Empty credential serialized\n");
    CoTaskMemFree(Text); Text = NULL;
    Hr = ICredentialProviderCredential_SetStringValue(Tile, Rc95FieldPassword, L"dummy");
    ok(Hr == S_OK, "SetStringValue failed\n");
    ICredentialProviderCredential_SetDeselected(Tile);
    Hr = ICredentialProviderCredential_GetStringValue(Tile, Rc95FieldPassword, &Text);
    ok(Hr == S_OK && Text && !Text[0], "Deselection retained a password\n");
    CoTaskMemFree(Text); Text = NULL;
    Hr = ICredentialProvider_SetUsageScenario(Provider, CPUS_CHANGE_PASSWORD, 0);
    ok(Hr == S_OK, "Change-password scenario rejected\n");
    Hr = ICredentialProvider_GetFieldDescriptorAt(Provider, 2, &Field);
    ok(Hr == S_OK && Field && Field->dwFieldID == Rc95FieldConfirmPassword &&
       Field->cpft == CPFT_PASSWORD_TEXT, "Incorrect confirmation field\n");

Cleanup:
    if (Field) { CoTaskMemFree(Field->pszLabel); CoTaskMemFree(Field); }
    if (Tile) ICredentialProviderCredential_Release(Tile);
    if (Identity) IUnknown_Release(Identity);
    if (Other) IUnknown_Release(Other);
    if (Filter) ICredentialProviderFilter_Release(Filter);
    if (Provider) ICredentialProvider_Release(Provider);
    if (Factory) IClassFactory_Release(Factory);
    FreeLibrary(Module);
}
