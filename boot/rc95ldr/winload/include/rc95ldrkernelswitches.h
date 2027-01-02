#ifndef _RC95LDR_KERNEL_SWITCHES_H_
#define _RC95LDR_KERNEL_SWITCHES_H_
#include "rc95bcdwalk.h"
#ifdef __cplusplus
extern "C" {
#endif

/* BCD OS-loader element IDs that map to NTOSKRNL/HAL load-option switches.
 * RC95BCD_OSLOADER_SOS_BOOT lives in rc95bcdwalk.h. */
#define RC95BCD_OSLOADER_DISABLE_BOOT_DISPLAY  0x26000041u /* quietboot        -> NOGUIBOOT     */
#define RC95BCD_OSLOADER_REMOVE_MEMORY         0x25000031u /* removememory MB  -> BURNMEMORY=n  */
#define RC95BCD_OSLOADER_USE_BOOT_PROC_ONLY    0x26000060u /* onecpu           -> ONECPU        */
#define RC95BCD_OSLOADER_NUMBER_OF_PROCESSORS  0x25000061u /* numproc          -> NUMPROC=n     */
#define RC95BCD_OSLOADER_FORCE_MAX_PROCESSORS  0x26000062u /* maxproc          -> MAXPROC       */
#define RC95BCD_OSLOADER_SAFE_BOOT             0x25000080u /* safeboot 0/1/2   -> SAFEBOOT:...  */
#define RC95BCD_OSLOADER_SAFE_BOOT_ALT_SHELL   0x26000081u /* safebootalternateshell            */
#define RC95BCD_OSLOADER_BOOT_LOG              0x26000090u /* bootlog          -> BOOTLOG       */
#define RC95BCD_OSLOADER_KERNEL_DEBUGGER       0x260000a0u /* debug            -> DEBUG         */
#define RC95BCD_OSLOADER_DEBUGGER_HAL_BREAK    0x260000a1u /* halbreakpoint    -> BREAK         */

#define RC95BCD_LIBRARY_DEBUGGER_TYPE 0x15000011u
#define RC95BCD_LIBRARY_SERIAL_PORT 0x15000013u
#define RC95BCD_LIBRARY_SERIAL_BAUD 0x15000014u
#define RC95BCD_LIBRARY_DEBUGGER_ENABLED 0x16000010u

RC95LDR_STATUS Rc95LdrApplyDebugMode(RC95LDR_WINDOWS_INSTALLATION *Installation,
                                    uint32_t Mode);

/* Translates the typed BCD elements of one OS-loader object into a
 * space-separated, NUL-terminated list of kernel switches. Output order is
 * the fixed table order, independent of hive order. A mapped element of the
 * wrong kind, a Boolean above 1, or an out-of-range integer fails with
 * Rc95LdrCorruptData; an undersized buffer fails with Rc95LdrBufferTooSmall.
 * Elements without a mapping are ignored. */
RC95LDR_STATUS Rc95LdrMapBcdKernelSwitches(
    const RC95LDR_BCD_CANDIDATE_ELEMENT *Elements,
    uint32_t ElementCount,
    char *Out,
    size_t Capacity);

/* A direct, non-BCD media boot defaults to PE only for sources/boot.wim.
 * Call with a freshly initialized fallback installation, never a BCD choice. */
void Rc95LdrApplyDirectWimPolicy(RC95LDR_WINDOWS_INSTALLATION *Installation,
                                  const char *WimPath);

/* Builds the complete kernel LoadOptions string: the exact BCD loadoptions
 * text followed by every mapped switch whose key is not already present in
 * it (explicit loadoptions win; comparison is ASCII case-insensitive and
 * ignores a leading '/' or '-'). Non-ASCII loadoptions are rejected. */
RC95LDR_STATUS Rc95LdrBuildKernelLoadOptions(
    const RC95LDR_WINDOWS_INSTALLATION *Installation,
    char *Out,
    size_t Capacity);

#ifdef __cplusplus
}
#endif
#endif
