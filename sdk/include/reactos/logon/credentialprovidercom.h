/*
 * PROJECT:    RC95-OS Logon
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Private RC95 COM credential provider interface
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once
#include <objbase.h>
#include <reactos/logon/credentialprovider.h>

/* Private interface: deliberately not the Microsoft ICredentialProvider ABI. */
#define RC95_CP_CLSID_TEXT L"{9C3A9F90-087D-4B15-B4CF-734FDBBB5D7E}"
#define RC95_CP_REG_KEY L"SOFTWARE\\RC95\\CredentialProviders\\" RC95_CP_CLSID_TEXT
static const CLSID CLSID_Rc95PasswordProvider =
    {0x9c3a9f90,0x087d,0x4b15,{0xb4,0xcf,0x73,0x4f,0xdb,0xbb,0x5d,0x7e}};
static const IID IID_IRc95CredentialProvider =
    {0x1658b490,0xfecd,0x44d1,{0x8f,0x65,0xd2,0x89,0xc4,0x55,0xfb,0x3e}};

enum RC95_CP_FIELD
{
    Rc95FieldUser = 1, Rc95FieldDomain, Rc95FieldPassword,
    Rc95FieldNewPassword, Rc95FieldConfirmPassword
};

typedef struct _RC95_CP_FIELD_INFO
{
    DWORD Id;
    BOOL Secret;
    LPCWSTR Label; /* borrowed, valid while the provider is alive */
} RC95_CP_FIELD_INFO;

typedef struct IRc95CredentialProvider IRc95CredentialProvider;
typedef struct IRc95CredentialProviderVtbl
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IRc95CredentialProvider *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(IRc95CredentialProvider *);
    ULONG (STDMETHODCALLTYPE *Release)(IRc95CredentialProvider *);
    HRESULT (STDMETHODCALLTYPE *SetUsageScenario)(IRc95CredentialProvider *, DWORD);
    HRESULT (STDMETHODCALLTYPE *GetFieldCount)(IRc95CredentialProvider *, DWORD *);
    HRESULT (STDMETHODCALLTYPE *GetFieldDescriptor)(IRc95CredentialProvider *, DWORD, RC95_CP_FIELD_INFO *);
    HRESULT (STDMETHODCALLTYPE *GetSerialization)(IRc95CredentialProvider *, RC95_CP_PACKET *);
} IRc95CredentialProviderVtbl;

struct IRc95CredentialProvider
{
    const IRc95CredentialProviderVtbl *lpVtbl;
};
