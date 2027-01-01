/*
 * PROJECT:    RC95-OS host tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Regression tests for namespace and installer replacement policy
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../redirection.h"
#include <reactos/rc95wow64installer.h>
static size_t text(uint16_t *p, const char *s)
{
    size_t i;
    for (i=0;s[i];++i) p[i]=(unsigned char)s[i];
    p[i]=0;
    return i;
}
static void check(const char *path, const char *expected, int enabled, int key, int result)
{
    uint16_t p[256], root[16], compare[256];
    size_t n=text(p,path), r=text(root,"C:\\RC95"), want=text(compare,expected);
    assert((key ? WowRedirectKey(p,&n,256,enabled) :
                  WowRedirectFile(p,&n,256,root,r,enabled)) == result);
    if(result >= 0) assert(want == n && !memcmp(p,compare,(n+1)*2));
}
static unsigned family(const char *name)
{
    uint8_t b[258]={0};
    size_t n=strlen(name);
    b[0]=(uint8_t)n; memcpy(b+1,name,n);
    assert(Rc95InstallerFamily(b,n+2)==Rc95InstallerNone);
    return Rc95InstallerFamily(b,n+3);
}
int main(void)
{
    check("\\SystemRoot\\SYSTEM32\\test.dll","\\SystemRoot\\SysWOW64\\test.dll",1,0,1);
    check("\\??\\C:\\RC95\\System32","\\??\\C:\\RC95\\SysWOW64",1,0,1);
    check("\\??\\C:\\RC95x\\System32","\\??\\C:\\RC95x\\System32",1,0,0);
    check("\\SystemRoot\\System32x\\a","\\SystemRoot\\System32x\\a",1,0,0);
    check("\\SystemRoot\\Sysnative\\a","\\SystemRoot\\System32\\a",1,0,1);
    check("\\SystemRoot\\System32\\drivers\\etc\\hosts","\\SystemRoot\\System32\\drivers\\etc\\hosts",1,0,0);
    check("\\SystemRoot\\System32\\test.dll","\\SystemRoot\\System32\\test.dll",0,0,0);
    check("\\DosDevices\\C:\\RC95\\System32\\a","\\DosDevices\\C:\\RC95\\SysWOW64\\a",1,0,1);
    check("\\SystemRoot\\System32\\DriverStore\\a","\\SystemRoot\\System32\\DriverStore\\a",1,0,0);
    check("\\SystemRoot\\System32\\..\\a","",1,0,-1);
    check("\\Registry\\Machine\\Software","\\Registry\\Machine\\Software\\Wow6432Node",1,1,1);
    check("\\Registry\\Machine\\Software\\App","\\Registry\\Machine\\Software\\Wow6432Node\\App",1,1,1);
    check("\\Registry\\Machine\\Software\\App","\\Registry\\Machine\\Software\\App",0,1,0);
    check("\\Registry\\Machine\\Software\\Classes\\X","\\Registry\\Machine\\Software\\Classes\\X",1,1,0);
    check("\\Registry\\Machine\\Software\\Classes\\CLSID\\X","\\Registry\\Machine\\Software\\Classes\\Wow6432Node\\CLSID\\X",1,1,1);
    check("\\Registry\\Machine\\Software\\Classes\\Interface","\\Registry\\Machine\\Software\\Classes\\Interface",0,1,0);
    check("\\Registry\\Machine\\Software\\Classes\\Wow6432Node\\CLSID","\\Registry\\Machine\\Software\\Classes\\Wow6432Node\\CLSID",1,1,0);
    check("\\Registry\\Machine\\Software\\Wow6432Node\\App","\\Registry\\Machine\\Software\\Wow6432Node\\App",1,1,0);
    check("\\Registry\\User\\Software\\App","\\Registry\\User\\Software\\App",1,1,0);
    check("\\GLOBAL??\\C:\\RC95\\System32\\a","\\GLOBAL??\\C:\\RC95\\SysWOW64\\a",1,0,1);
    check("\\Registry\\User\\S-1-5-21-1\\Software\\Classes\\CLSID\\X","\\Registry\\User\\S-1-5-21-1\\Software\\Classes\\Wow6432Node\\CLSID\\X",1,1,1);
    check("\\Registry\\User\\S-1-5-21-1_Classes\\Interface","\\Registry\\User\\S-1-5-21-1_Classes\\Wow6432Node\\Interface",1,1,1);
    check("\\Registry\\User\\S-1-5-21-1_Classes\\App","\\Registry\\User\\S-1-5-21-1_Classes\\App",1,1,0);
    check("\\Registry\\User\\S-1-5-21-1_Classes\\TypeLib","\\Registry\\User\\S-1-5-21-1_Classes\\TypeLib",0,1,0);
    assert(family("InstallShield 5.0")==Rc95InstallerInstallShield);
    assert(family("InstallShield v12")==Rc95InstallerInstallShield);
    assert(!family("InstallShield 4.9") && !family("InstallShield"));
    assert(family("Microsoft ACME Setup 2.1")==Rc95InstallerAcme);
    assert(!family("ACME Setup 1.9") && !family("Generic setup.exe"));
    puts("WOW64 redirection and installer policy tests passed");
    return 0;
}
