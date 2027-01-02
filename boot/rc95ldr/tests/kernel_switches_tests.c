#include "rc95ldrkernelswitches.h"
#include "rc95bcdwalk.h"
#include "rc95ldrtextui.h"
#include <string.h>
#include <stdio.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)

static RC95LDR_BCD_CANDIDATE_ELEMENT B(uint32_t id, uint32_t v)
{ RC95LDR_BCD_CANDIDATE_ELEMENT e; memset(&e,0,sizeof e); e.ElementId=id; e.Kind=Rc95BcdElementBoolean; e.BooleanValue=v; return e; }
static RC95LDR_BCD_CANDIDATE_ELEMENT I(uint32_t id, uint64_t v)
{ RC95LDR_BCD_CANDIDATE_ELEMENT e; memset(&e,0,sizeof e); e.ElementId=id; e.Kind=Rc95BcdElementInteger; e.IntegerValue=v; return e; }

static RC95LDR_WINDOWS_INSTALLATION Inst;

static void SetOpts(const char *s)
{ size_t i; memset(&Inst,0,sizeof Inst); strcpy(Inst.KernelSwitches,"SOS BOOTLOG NUMPROC=2"); for (i=0;s[i];++i) Inst.BootOptionsUtf16[i]=(uint8_t)s[i]; Inst.BootOptionsCharacters=(uint32_t)i; }

int main(void)
{
    char out[256]; RC95LDR_BCD_CANDIDATE_ELEMENT e[8];

    /* Empty and false flags produce nothing. */
    CHECK(Rc95LdrMapBcdKernelSwitches(NULL,0,out,sizeof out)==Rc95LdrSuccess && !out[0]);
    e[0]=B(RC95BCD_OSLOADER_SOS_BOOT,0);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,1,out,sizeof out)==Rc95LdrSuccess && !out[0]);

    /* Fixed table order, independent of element order. */
    e[0]=B(RC95BCD_OSLOADER_BOOT_LOG,1);
    e[1]=B(RC95BCD_OSLOADER_SOS_BOOT,1);
    e[2]=I(RC95BCD_OSLOADER_NUMBER_OF_PROCESSORS,2);
    e[3]=B(RC95BCD_OSLOADER_DISABLE_BOOT_DISPLAY,1);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,4,out,sizeof out)==Rc95LdrSuccess);
    CHECK(!strcmp(out,"SOS BOOTLOG NOGUIBOOT NUMPROC=2"));

    /* quietboot is the OS-loader Boolean, not graphicsmodedisabled. */
    e[0]=B(0x26000041u,1);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,1,out,sizeof out)==Rc95LdrSuccess);
    CHECK(!strcmp(out,"NOGUIBOOT"));
    SetOpts("/FASTDETECT /noguiboot");
    strcpy(Inst.KernelSwitches,out);
    CHECK(Rc95LdrBuildKernelLoadOptions(&Inst,out,sizeof out)==Rc95LdrSuccess);
    CHECK(!strcmp(out,"/FASTDETECT /noguiboot"));
    e[0]=B(0x26000041u,0);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,1,out,sizeof out)==Rc95LdrSuccess && !out[0]);
    e[0]=B(0x26000041u,2);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,1,out,sizeof out)==Rc95LdrCorruptData);
    e[0]=I(0x26000041u,1);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,1,out,sizeof out)==Rc95LdrCorruptData);
    e[0]=B(0x26000046u,1);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,1,out,sizeof out)==Rc95LdrSuccess && !out[0]);

    /* winpe is a Boolean on the selected OS-loader object, not a WIM format. */
    e[0]=B(0x26000022u,1);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,1,out,sizeof out)==Rc95LdrSuccess);
    CHECK(!strcmp(out,"MININT"));
    SetOpts("/FASTDETECT /minint");
    strcpy(Inst.KernelSwitches,out);
    CHECK(Rc95LdrBuildKernelLoadOptions(&Inst,out,sizeof out)==Rc95LdrSuccess);
    CHECK(!strcmp(out,"/FASTDETECT /minint"));
    SetOpts("MININT=0 ramdisk=sources/minint.wim");
    strcpy(Inst.KernelSwitches,"MININT");
    CHECK(Rc95LdrBuildKernelLoadOptions(&Inst,out,sizeof out)==Rc95LdrSuccess);
    CHECK(!strcmp(out,"MININT=0 ramdisk=sources/minint.wim MININT"));
    e[0]=B(0x26000022u,0);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,1,out,sizeof out)==Rc95LdrSuccess && !out[0]);
    SetOpts("/FASTDETECT");
    Inst.KernelSwitches[0]=0;
    CHECK(Rc95LdrBuildKernelLoadOptions(&Inst,out,sizeof out)==Rc95LdrSuccess);
    CHECK(!strcmp(out,"/FASTDETECT"));
    e[0]=B(0x26000022u,2);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,1,out,sizeof out)==Rc95LdrCorruptData);
    e[0]=I(0x26000022u,1);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,1,out,sizeof out)==Rc95LdrCorruptData);

    /* A direct Setup image has the media default only on its canonical path. */
    memset(&Inst,0,sizeof Inst);
    Rc95LdrApplyDirectWimPolicy(&Inst,"sources/install.wim");
    CHECK(!Inst.KernelSwitches[0]);
    Rc95LdrApplyDirectWimPolicy(&Inst,"backup/sources/boot.wim");
    CHECK(!Inst.KernelSwitches[0]);
    Rc95LdrApplyDirectWimPolicy(&Inst,"sources/boot.wim.bak");
    CHECK(!Inst.KernelSwitches[0]);
    Rc95LdrApplyDirectWimPolicy(&Inst,"sources/boot.wim");
    CHECK(!strcmp(Inst.KernelSwitches,"MININT"));
    CHECK(Rc95LdrBuildKernelLoadOptions(&Inst,out,sizeof out)==Rc95LdrSuccess);
    CHECK(!strcmp(out,"MININT"));
    memset(&Inst,0,sizeof Inst);
    Rc95LdrApplyDirectWimPolicy(&Inst,"\\SoUrCeS\\BoOt.WiM");
    CHECK(!strcmp(Inst.KernelSwitches,"MININT"));

    /* Safe boot, with and without the alternate shell. */
    e[0]=I(RC95BCD_OSLOADER_SAFE_BOOT,0); e[1]=B(RC95BCD_OSLOADER_SAFE_BOOT_ALT_SHELL,1);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,2,out,sizeof out)==Rc95LdrSuccess);
    CHECK(!strcmp(out,"SAFEBOOT:MINIMAL(ALTERNATESHELL)"));
    e[0]=I(RC95BCD_OSLOADER_SAFE_BOOT,1);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,2,out,sizeof out)==Rc95LdrSuccess);
    CHECK(!strcmp(out,"SAFEBOOT:NETWORK"));
    e[0]=I(RC95BCD_OSLOADER_SAFE_BOOT,3);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,1,out,sizeof out)==Rc95LdrCorruptData);

    /* Wrong kinds, bad Booleans and out-of-range integers fail closed. */
    e[0]=I(RC95BCD_OSLOADER_SOS_BOOT,1);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,1,out,sizeof out)==Rc95LdrCorruptData);
    e[0]=B(RC95BCD_OSLOADER_SOS_BOOT,2);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,1,out,sizeof out)==Rc95LdrCorruptData);
    e[0]=I(RC95BCD_OSLOADER_NUMBER_OF_PROCESSORS,0);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,1,out,sizeof out)==Rc95LdrCorruptData);
    e[0]=I(RC95BCD_OSLOADER_REMOVE_MEMORY,512);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,1,out,sizeof out)==Rc95LdrSuccess && !strcmp(out,"BURNMEMORY=512"));

    /* Small buffer. */
    e[0]=B(RC95BCD_OSLOADER_SOS_BOOT,1);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,1,out,3)==Rc95LdrBufferTooSmall);

    /* Final LoadOptions: loadoptions text first, mapped switches appended,
       explicit loadoptions win over BCD elements. */
    SetOpts("/FASTDETECT /sos");
    CHECK(Rc95LdrBuildKernelLoadOptions(&Inst,out,sizeof out)==Rc95LdrSuccess);
    CHECK(!strcmp(out,"/FASTDETECT /sos BOOTLOG NUMPROC=2"));
    SetOpts("numproc=4");
    CHECK(Rc95LdrBuildKernelLoadOptions(&Inst,out,sizeof out)==Rc95LdrSuccess);
    CHECK(!strcmp(out,"numproc=4 SOS BOOTLOG"));
    SetOpts("");
    CHECK(Rc95LdrBuildKernelLoadOptions(&Inst,out,sizeof out)==Rc95LdrSuccess);
    CHECK(!strcmp(out,"SOS BOOTLOG NUMPROC=2"));
    CHECK(Rc95LdrBuildKernelLoadOptions(&Inst,out,8)==Rc95LdrBufferTooSmall);
    SetOpts("x"); Inst.BootOptionsUtf16[0]=0x263a;
    CHECK(Rc95LdrBuildKernelLoadOptions(&Inst,out,sizeof out)==Rc95LdrCorruptData);
    e[0]=I(RC95BCD_LIBRARY_DEBUGGER_TYPE,0);
    e[1]=I(RC95BCD_LIBRARY_SERIAL_PORT,2);
    e[2]=I(RC95BCD_LIBRARY_SERIAL_BAUD,57600);
    e[3]=B(RC95BCD_OSLOADER_KERNEL_DEBUGGER,1);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,4,out,sizeof out)==Rc95LdrSuccess);
    CHECK(!strcmp(out,"DEBUGPORT=COM2 BAUDRATE=57600 DEBUG"));
    e[1]=I(RC95BCD_LIBRARY_SERIAL_PORT,0);
    CHECK(Rc95LdrMapBcdKernelSwitches(e,4,out,sizeof out)==Rc95LdrCorruptData);
    SetOpts("/FASTDETECT /NODEBUG /DEBUGPORT=COM2 /BAUDRATE=9600");
    strcpy(Inst.KernelSwitches,"BOOTLOG DEBUG DEBUGPORT=COM3");
    CHECK(Rc95LdrApplyDebugMode(&Inst,RC95LDR_DEBUG_MODE_SCREEN)==Rc95LdrSuccess);
    CHECK(Rc95LdrBuildKernelLoadOptions(&Inst,out,sizeof out)==Rc95LdrSuccess);
    CHECK(!strcmp(out,"/FASTDETECT BOOTLOG DEBUG DEBUGPORT=SCREEN"));
    CHECK(Rc95LdrApplyDebugMode(&Inst,RC95LDR_DEBUG_MODE_SERIAL)==Rc95LdrSuccess);
    CHECK(Rc95LdrBuildKernelLoadOptions(&Inst,out,sizeof out)==Rc95LdrSuccess);
    CHECK(!strcmp(out,"/FASTDETECT BOOTLOG DEBUG DEBUGPORT=COM1 BAUDRATE=115200"));
    puts("kernel switch tests passed");
    return 0;
}
