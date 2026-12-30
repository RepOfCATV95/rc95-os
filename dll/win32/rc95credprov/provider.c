/*
 * PROJECT:    RC95-OS Logon
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    In-box password credential provider COM class
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#define COBJMACROS
#include <windows.h>
#include <reactos/logon/credentialprovidercom.h>

LONG Rc95ProviderObjects;
static LONG Locks, FactoryReferences;

HRESULT Rc95CreateProvider(REFIID Iid, void **Out);

static HRESULT STDMETHODCALLTYPE
FactoryQuery(IClassFactory *This, REFIID Iid, void **Out)
{
    if (!Out) return E_POINTER;
    *Out = NULL;
    if (!IsEqualIID(Iid, &IID_IUnknown) && !IsEqualIID(Iid, &IID_IClassFactory))
        return E_NOINTERFACE;
    *Out = This;
    IClassFactory_AddRef(This);
    return S_OK;
}

static ULONG STDMETHODCALLTYPE
FactoryAddRef(IClassFactory *This)
{
    UNREFERENCED_PARAMETER(This);
    return InterlockedIncrement(&FactoryReferences);
}

static ULONG STDMETHODCALLTYPE
FactoryRelease(IClassFactory *This)
{
    UNREFERENCED_PARAMETER(This);
    return InterlockedDecrement(&FactoryReferences);
}

static HRESULT STDMETHODCALLTYPE
FactoryCreate(IClassFactory *This, IUnknown *Outer, REFIID Iid, void **Out)
{
    UNREFERENCED_PARAMETER(This);
    if (!Out) return E_POINTER;
    *Out = NULL;
    if (Outer) return CLASS_E_NOAGGREGATION;
    return Rc95CreateProvider(Iid, Out);
}

static HRESULT STDMETHODCALLTYPE
FactoryLock(IClassFactory *This, BOOL Lock)
{
    LONG Count;
    UNREFERENCED_PARAMETER(This);
    if (Lock)
        InterlockedIncrement(&Locks);
    else
    {
        do
        {
            Count = InterlockedCompareExchange(&Locks, 0, 0);
            if (!Count) return E_UNEXPECTED;
        } while (InterlockedCompareExchange(&Locks, Count - 1, Count) != Count);
    }
    return S_OK;
}

static IClassFactoryVtbl FactoryVtbl =
{
    FactoryQuery, FactoryAddRef, FactoryRelease, FactoryCreate, FactoryLock
};
static IClassFactory Factory = {&FactoryVtbl};

HRESULT WINAPI DllGetClassObject(REFCLSID Class, REFIID Iid, void **Out)
{
    if (!Out) return E_POINTER;
    *Out = NULL;
    if (!IsEqualCLSID(Class, &CLSID_Rc95PasswordProvider))
        return CLASS_E_CLASSNOTAVAILABLE;
    return FactoryQuery(&Factory, Iid, Out);
}

HRESULT WINAPI DllCanUnloadNow(void)
{
    return Rc95ProviderObjects || Locks || FactoryReferences ? S_FALSE : S_OK;
}
