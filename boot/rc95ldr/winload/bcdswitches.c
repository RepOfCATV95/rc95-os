#include "rc95ldrkernelswitches.h"
#include "rc95bcdwalk.h"
#include "rc95ldrtextui.h"
#include <string.h>

typedef enum _SWITCH_KIND { SwFlag, SwInteger, SwSafeBoot } SWITCH_KIND;

typedef struct _SWITCH_MAP {
    uint32_t ElementId;
    SWITCH_KIND Kind;
    const char *Text;      /* Flag: the switch. Integer: "NAME=" prefix. */
    uint64_t Min, Max;     /* Integer range (inclusive). */
} SWITCH_MAP;

/* Only switches that NTOSKRNL/HAL actually parse are listed. */
static const SWITCH_MAP Map[] = {
    { RC95BCD_OSLOADER_SOS_BOOT,           SwFlag,    "SOS",       0, 0 },
    { RC95BCD_OSLOADER_BOOT_LOG,           SwFlag,    "BOOTLOG",   0, 0 },
    { RC95BCD_OSLOADER_DISABLE_BOOT_DISPLAY, SwFlag,  "NOGUIBOOT", 0, 0 },
    { RC95BCD_OSLOADER_WINPE_MODE,         SwFlag,    "MININT",    0, 0 },
    { RC95BCD_OSLOADER_KERNEL_DEBUGGER,    SwFlag,    "DEBUG",     0, 0 },
    { RC95BCD_OSLOADER_DEBUGGER_HAL_BREAK, SwFlag,    "BREAK",     0, 0 },
    { RC95BCD_OSLOADER_USE_BOOT_PROC_ONLY, SwFlag,    "ONECPU",    0, 0 },
    { RC95BCD_OSLOADER_FORCE_MAX_PROCESSORS, SwFlag,  "MAXPROC",   0, 0 },
    { RC95BCD_OSLOADER_NUMBER_OF_PROCESSORS, SwInteger, "NUMPROC=", 1, 1024 },
    { RC95BCD_OSLOADER_REMOVE_MEMORY,      SwInteger, "BURNMEMORY=", 1, 0xffffffffull },
    { RC95BCD_OSLOADER_SAFE_BOOT,          SwSafeBoot, "SAFEBOOT:", 0, 2 },
};

typedef struct _OUTBUF { char *P; size_t Cap, Len; } OUTBUF;

static RC95LDR_STATUS PutStr(OUTBUF *O, const char *S)
{
    size_t n = strlen(S);
    if (n >= O->Cap - O->Len) return Rc95LdrBufferTooSmall;
    memcpy(O->P + O->Len, S, n + 1);
    O->Len += n;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS PutU64(OUTBUF *O, uint64_t V)
{
    char T[21]; size_t i = sizeof(T) - 1;
    T[i] = 0;
    do { T[--i] = (char)('0' + (V % 10u)); V /= 10u; } while (V);
    return PutStr(O, T + i);
}

/* Starts a new switch: inserts the separating space when needed. */
static RC95LDR_STATUS Begin(OUTBUF *O)
{
    return O->Len ? PutStr(O, " ") : Rc95LdrSuccess;
}

static const RC95LDR_BCD_CANDIDATE_ELEMENT *
Find(const RC95LDR_BCD_CANDIDATE_ELEMENT *E, uint32_t N, uint32_t Id)
{
    uint32_t i;
    for (i = 0; i < N; ++i) if (E[i].ElementId == Id) return &E[i];
    return NULL;
}

RC95LDR_STATUS
Rc95LdrMapBcdKernelSwitches(const RC95LDR_BCD_CANDIDATE_ELEMENT *Elements,
                            uint32_t ElementCount, char *Out, size_t Capacity)
{
    OUTBUF O; size_t m; RC95LDR_STATUS S;
    if (!Out || !Capacity || (!Elements && ElementCount))
        return Rc95LdrInvalidParameter;
    Out[0] = 0; O.P = Out; O.Cap = Capacity; O.Len = 0;

    {
        const RC95LDR_BCD_CANDIDATE_ELEMENT *Type = Find(Elements, ElementCount, RC95BCD_LIBRARY_DEBUGGER_TYPE);
        const RC95LDR_BCD_CANDIDATE_ELEMENT *Port = Find(Elements, ElementCount, RC95BCD_LIBRARY_SERIAL_PORT);
        const RC95LDR_BCD_CANDIDATE_ELEMENT *Baud = Find(Elements, ElementCount, RC95BCD_LIBRARY_SERIAL_BAUD);
        if (Type && Type->Kind != Rc95BcdElementInteger) return Rc95LdrCorruptData;
        if ((!Type || Type->IntegerValue == 0) && (Type || Port || Baud))
        {
            uint64_t P = Port ? Port->IntegerValue : 1;
            uint64_t B = Baud ? Baud->IntegerValue : 115200;
            if ((Port && Port->Kind != Rc95BcdElementInteger) ||
                (Baud && Baud->Kind != Rc95BcdElementInteger) || P < 1 || P > 4 ||
                (B != 9600 && B != 19200 && B != 38400 && B != 57600 && B != 115200))
                return Rc95LdrCorruptData;
            if ((S = PutStr(&O, "DEBUGPORT=COM")) || (S = PutU64(&O, P)) ||
                (S = PutStr(&O, " BAUDRATE=")) || (S = PutU64(&O, B))) return S;
        }
    }
    for (m = 0; m < sizeof(Map) / sizeof(Map[0]); ++m)
    {
        const SWITCH_MAP *M = &Map[m];
        const RC95LDR_BCD_CANDIDATE_ELEMENT *E = Find(Elements, ElementCount, M->ElementId);
        if (!E) continue;

        if (M->Kind == SwFlag)
        {
            if (E->Kind != Rc95BcdElementBoolean || E->BooleanValue > 1u)
                return Rc95LdrCorruptData;
            if (!E->BooleanValue) continue;
            if ((S = Begin(&O)) != Rc95LdrSuccess || (S = PutStr(&O, M->Text)) != Rc95LdrSuccess)
                return S;
        }
        else if (M->Kind == SwInteger)
        {
            if (E->Kind != Rc95BcdElementInteger ||
                E->IntegerValue < M->Min || E->IntegerValue > M->Max)
                return Rc95LdrCorruptData;
            if ((S = Begin(&O)) != Rc95LdrSuccess || (S = PutStr(&O, M->Text)) != Rc95LdrSuccess ||
                (S = PutU64(&O, E->IntegerValue)) != Rc95LdrSuccess)
                return S;
        }
        else /* SwSafeBoot: 0 = minimal, 1 = network, 2 = DS repair */
        {
            static const char *const Mode[3] = { "MINIMAL", "NETWORK", "DSREPAIR" };
            const RC95LDR_BCD_CANDIDATE_ELEMENT *Alt;
            int AltShell = 0;
            if (E->Kind != Rc95BcdElementInteger || E->IntegerValue > M->Max)
                return Rc95LdrCorruptData;
            Alt = Find(Elements, ElementCount, RC95BCD_OSLOADER_SAFE_BOOT_ALT_SHELL);
            if (Alt)
            {
                if (Alt->Kind != Rc95BcdElementBoolean || Alt->BooleanValue > 1u)
                    return Rc95LdrCorruptData;
                /* The kernel only honours the alternate shell with MINIMAL. */
                AltShell = Alt->BooleanValue && E->IntegerValue == 0;
            }
            if ((S = Begin(&O)) != Rc95LdrSuccess || (S = PutStr(&O, M->Text)) != Rc95LdrSuccess ||
                (S = PutStr(&O, Mode[E->IntegerValue])) != Rc95LdrSuccess)
                return S;
            if (AltShell && (S = PutStr(&O, "(ALTERNATESHELL)")) != Rc95LdrSuccess)
                return S;
        }
    }
    return Rc95LdrSuccess;
}

static char Up(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static int IsSep(char c) { return c == ' ' || c == '\t' || c == ','; }

void Rc95LdrApplyDirectWimPolicy(RC95LDR_WINDOWS_INSTALLATION *Installation,
                                  const char *WimPath)
{
    const char *Expected = "SOURCES/BOOT.WIM";
    const char *Path = WimPath;

    if (!Installation || !Path) return;
    if (*Path == '/' || *Path == '\\') ++Path;
    while (*Expected && *Path)
    {
        char C = *Path++;
        if (C == '\\') C = '/';
        if (Up(C) != *Expected++) return;
    }
    if (*Expected || *Path) return;

    /* The media BCD has winpe=Yes. Direct boot of that same Setup image
     * has no typed BCD object, so supply the equivalent bare switch. */
    memcpy(Installation->KernelSwitches, "MININT", sizeof("MININT"));
}

/* Length of the option key: text before the first '=' or ':'. */
static size_t KeyLen(const char *S, size_t N)
{
    size_t i;
    for (i = 0; i < N && S[i] != '=' && S[i] != ':' && !IsSep(S[i]); ++i) {}
    return i;
}

/* MININT is a bare option in the kernel, not a key/value or path substring. */
static int HasBareMinint(const char *Opts, size_t N)
{
    size_t i = 0;
    while (i < N)
    {
        size_t s, e, j;
        while (i < N && (Opts[i] == ' ' || Opts[i] == '\t')) ++i;
        s = i;
        while (i < N && Opts[i] != ' ' && Opts[i] != '\t') ++i;
        e = i;
        if (s < e && (Opts[s] == '/' || Opts[s] == '-')) ++s;
        if (e - s != sizeof("MININT") - 1u) continue;
        for (j = 0; j < e - s && Up(Opts[s + j]) == "MININT"[j]; ++j) {}
        if (j == e - s) return 1;
    }
    return 0;
}

static int HasKey(const char *Opts, size_t N, const char *Sw, size_t SwKeyLen)
{
    size_t i = 0;
    while (i < N)
    {
        size_t s, e, k, j;
        while (i < N && IsSep(Opts[i])) ++i;
        s = i;
        while (i < N && !IsSep(Opts[i])) ++i;
        e = i;
        while (s < e && (Opts[s] == '/' || Opts[s] == '-')) ++s;
        k = KeyLen(Opts + s, e - s);
        if (k != SwKeyLen) continue;
        for (j = 0; j < k && Up(Opts[s + j]) == Up(Sw[j]); ++j) {}
        if (j == k) return 1;
    }
    return 0;
}

RC95LDR_STATUS
Rc95LdrBuildKernelLoadOptions(const RC95LDR_WINDOWS_INSTALLATION *Inst,
                              char *Out, size_t Capacity)
{
    OUTBUF O; uint32_t i; const char *P; RC95LDR_STATUS S;
    if (!Inst || !Out || !Capacity) return Rc95LdrInvalidParameter;
    if (Inst->BootOptionsCharacters >= RC95LDR_MAX_BCD_STRING_CHARS ||
        Inst->KernelSwitches[RC95LDR_MAX_KERNEL_SWITCH_CHARS - 1u] != 0)
        return Rc95LdrCorruptData;
    if (Inst->BootOptionsCharacters >= Capacity) return Rc95LdrBufferTooSmall;

    for (i = 0; i < Inst->BootOptionsCharacters; ++i)
    {
        uint16_t c = Inst->BootOptionsUtf16[i];
        if (c == 0 || c > 0x7f) return Rc95LdrCorruptData;
        Out[i] = (char)c;
    }
    Out[i] = 0;
    O.P = Out; O.Cap = Capacity; O.Len = i;

    P = Inst->KernelSwitches;
    while (*P)
    {
        const char *T = P; size_t n;
        while (*P && *P != ' ') ++P;
        n = (size_t)(P - T);
        while (*P == ' ') ++P;
        if (n == sizeof("MININT") - 1u && !memcmp(T, "MININT", n))
        {
            if (HasBareMinint(Out, Inst->BootOptionsCharacters)) continue;
        }
        else if (HasKey(Out, Inst->BootOptionsCharacters, T, KeyLen(T, n))) continue;
        if ((S = Begin(&O)) != Rc95LdrSuccess) return S;
        if (n >= O.Cap - O.Len) return Rc95LdrBufferTooSmall;
        memcpy(O.P + O.Len, T, n); O.Len += n; O.P[O.Len] = 0;
    }
    return Rc95LdrSuccess;
}

/* Explicit F8 choice overrides conflicting typed or free-form debug switches.
 * Preserve every unrelated option and do not change the on-disk BCD. */
static int DebugKey(const char *Text, size_t Length)
{
    static const char *const Keys[] = {"DEBUG","NODEBUG","CRASHDEBUG","DEBUGPORT","BAUDRATE","DEBUGTYPE"};
    size_t I, J, K;
    if (Length && (*Text == '/' || *Text == '-')) { ++Text; --Length; }
    K = KeyLen(Text, Length);
    for (I=0; I<RC95LDR_ARRAY_COUNT(Keys); ++I) {
        if (strlen(Keys[I]) != K) continue;
        for (J=0; J<K && Up(Text[J])==Keys[I][J]; ++J) {}
        if (J==K) return 1;
    }
    return 0;
}

static void RemoveDebugTokens(char *Text)
{
    char *Read=Text, *WritePos=Text;
    while (*Read) {
        char *Start;
        size_t N;
        while (*Read==' ' || *Read=='\t') ++Read;
        Start=Read;
        while (*Read && *Read!=' ' && *Read!='\t') ++Read;
        N=(size_t)(Read-Start);
        if (!N || DebugKey(Start,N)) continue;
        if (WritePos!=Text) *WritePos++=' ';
        memmove(WritePos,Start,N);
        WritePos+=N;
    }
    *WritePos=0;
}

RC95LDR_STATUS Rc95LdrApplyDebugMode(RC95LDR_WINDOWS_INSTALLATION *Installation,
                                    uint32_t Mode)
{
    char Options[RC95LDR_MAX_BCD_STRING_CHARS], Switches[RC95LDR_MAX_KERNEL_SWITCH_CHARS];
    const char *Debug;
    size_t I, N;
    if (!Installation) return Rc95LdrInvalidParameter;
    if (Mode==RC95LDR_DEBUG_MODE_DEFAULT) return Rc95LdrSuccess;
    if (Mode!=RC95LDR_DEBUG_MODE_SERIAL && Mode!=RC95LDR_DEBUG_MODE_SCREEN)
        return Rc95LdrInvalidParameter;
    if (Installation->BootOptionsCharacters>=sizeof(Options) ||
        Installation->KernelSwitches[sizeof(Switches)-1]) return Rc95LdrCorruptData;
    for (I=0; I<Installation->BootOptionsCharacters; ++I) {
        uint16_t C=Installation->BootOptionsUtf16[I];
        if (!C || C>127) return Rc95LdrCorruptData;
        Options[I]=(char)C;
    }
    Options[I]=0;
    memcpy(Switches,Installation->KernelSwitches,sizeof(Switches));
    RemoveDebugTokens(Options);
    RemoveDebugTokens(Switches);
    Debug=Mode==RC95LDR_DEBUG_MODE_SCREEN?"DEBUG DEBUGPORT=SCREEN":"DEBUG DEBUGPORT=COM1 BAUDRATE=115200";
    N=strlen(Switches);
    if (N + (N!=0) + strlen(Debug)>=sizeof(Switches)) return Rc95LdrBufferTooSmall;
    if (N) Switches[N++]=' ';
    memcpy(Switches+N,Debug,strlen(Debug)+1);
    memset(Installation->BootOptionsUtf16,0,sizeof(Installation->BootOptionsUtf16));
    for (I=0; Options[I]; ++I) Installation->BootOptionsUtf16[I]=(uint16_t)(unsigned char)Options[I];
    Installation->BootOptionsCharacters=(uint32_t)I;
    memset(Installation->KernelSwitches,0,sizeof(Installation->KernelSwitches));
    memcpy(Installation->KernelSwitches,Switches,strlen(Switches)+1);
    return Rc95LdrSuccess;
}
