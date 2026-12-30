# RC95 Credential Provider session host (NT 6.0 migration)

This branch no longer builds or loads msgina.dll. Winlogon starts logonui.exe
from System32 on WinSta0\Winlogon, handles SAS, and is the sole consumer of
authentication results. The built-in password provider supports interactive
sign-in, workstation unlock, password change and expired-password recovery.
The Security Options scenario offers lock, sign-out, Task Manager, shutdown,
restart, password change, Switch User and cancel.

The shared RC95 provider contract in reactos/logon/credentialprovider.h
enumerates built-in providers by scenario and defines a versioned, pointer-free,
2592-byte version-3 submission. It is **not the Microsoft ICredentialProvider COM ABI**.
The in-box password provider now also implements the original Vista SDK
ICredentialProvider, ICredentialProviderCredential, ICredentialProviderFilter,
and provider/credential event contracts, with the Microsoft-published GUIDs
and vtable order from Win32 SDK credentialprovider.h (Microsoft win32metadata,
generation/WinSDK/RecompiledIdlHeaders/um). LogonUI enumerates the public
tile and field descriptors, applies the in-box scenario filter, and passes
field values through the tile. The existing private RC95 packet bridge
remains the actual Winlogon trust boundary, including account-bound password
changes. Public local sign-in/unlock serialization contains self-relative
MSV1_0_INTERACTIVE_LOGON and the resolved MSV authentication package ID.
Public remote credential import, public password-change serialization and
CredUI/PLAP are not implemented. Provider and filter registration is present
in the standard machine Authentication catalogue, with an RC95 policy key
and a hardcoded System32 allowlist; arbitrary provider DLL activation is
not allowed. Explicit disable in either registration fails closed. LogonUI checks its SYSTEM
identity and secure desktop before accepting provider mode. Winlogon starts the
collector with a private anonymous pipe inherited as standard output; the
read handle is noninheritable, the write handle is immediately closed in the
parent, and the desktop handles are noninheritable. The child is trusted OS
code; the target kernel32 does not yet implement the process attribute handle
allow-list, so all other inheritable process handles must remain absent.
Provider packets never contain trusted token handles or authentication outcomes.
The parent validates exact size, version, provider, usage scenario, action and
bounded terminated fields before calling LogonUserW (MSV1_0/LSA). Unlock requires
a matching authenticated TokenUser SID and does not replace the session token.
Password packet buffers are zeroed; Advapi32 also zeroes its authentication
serialization before freeing it. This is not a guarantee that all downstream
LSA/SAM, edit-control or paging buffers are protected.

Password-change packets contain old/new/confirmation fields and no account
selector. Winlogon binds the account to the current authenticated user or the
expiry result of an LSA attempt. Changes use NetUserChangePassword (old
password verification), not a privileged password reset. Expired sign-in or
unlock requires a fresh successful logon with the new password; unlock still
requires the existing session's SID. A successful signed-in password change
returns to the security options screen. Cancel discards all pending identity
state. SAM itself remains responsible for password policy; complete history
and complexity enforcement and domain/remote password changes require further
qualification. The existing built-in Administrator restriction exemption is
not removed by this change.

Console routing: the kernel owns a serialized generation-checked route
transaction with begin/commit/abort/revoke, publishing no active session
during transfer. Win32k uses it for the first physical desktop attachment
and revokes ownership on station/logon teardown. The raw input gate uses
the published route. A failed desktop activation aborts publication; stale
transition completions are rejected. Winlogon observes loss and reattachment,
cancels stale credentials, preserves the authenticated user token, and requires
unlock after reconnect. MSV checks captured interactive string offsets, bounds,
alignment and overlap; plain long passwords are not treated as encoded lengths.

The secure session picker is available in sign-in, unlock and security
scenarios when the active source and a disconnected target both have
registered session-local console endpoints. It honors HideFastUserSwitching,
uses a pointer-free v3 packet with the destination's endpoint incarnation,
and never passes a password or account token to the session control API.
Winlogon revalidates the snapshot, keeps the secure desktop active, and
requests a synchronous handoff. Kernel endpoint pinning rejects stale session
IDs or incarnations. Destination authentication remains Winlogon's job;
connection does not unlock a session. If the destination vanishes or the
device handoff fails, Winlogon remains on the secure desktop.

**Current limitation:** secondary interactive startup remains gated. The
private Win32k/font images can be mapped, relocated, bound and sealed with
read-only code/header pages, but are not published for execution. SMSS still
rejects starting secondary CSRSS until initialization and complete teardown
are safe. The boot interactive session remains session 0. The picker is hidden
when a real endpoint is unavailable rather than offering a nonfunctional
switch. Native session creation, complete session 0 isolation and end-to-end
graphics/input handoff still require native integration testing.

SYSSETUP uses the RC95-specific NtDisplayMessage native service, appended
after existing NT6 services without changing their indices. It requires
SeTcbPrivilege and uses the owned boot display (BGFX or INBV); when setup uses
the GUI it launches LogonUI status on the setup desktop, because the native
boot display cannot guarantee visibility after graphics takeover. The old
GINA-style bitmap status window and timer thread are removed. The service is
an RC95 extension, not a Windows Vista syscall. Rebuild kernel and NTDLL
together with SYSSETUP.

The SAS message loop polls the child without blocking on an interactive UI.
Timeout, process failure, malformed results and cancel leave the workstation
logged off/locked or return to the existing user's desktop. Winlogon owns the
status process and replaces it during welcome/profile loading, settings,
logoff, shutdown and restart. It starts configured Userinit and Task Manager
under the authenticated user token on the application desktop. The former GINA
shell shutdown dialog has been replaced by a shell-owned selection dialog.
Registry plaintext autologon is deliberately unsupported: new hives disable
it, setup removes the obsolete password value and user management does not
offer the setting. Existing installations should remove stale DefaultPassword
values. Legacy GINA sources and tests are retained in the tree, not built.

Remaining work: native Vista serialization interoperability, arbitrary third-party provider discovery under an explicit trust policy,
full provider callback hosting and multiple provider tiles, recovery,
smart-card and biometric providers, domain
and remote session qualification, pre-logon power policy, localized credential
strings, and restoring the shell's optional fade animation without GINA.
No native Windows-target or on-device integration test is implied by the
portable packet tests.

Portable regression (from repository root):
```
gcc -std=c11 -Wall -Wextra -Werror -DRC95_CP_HOST_TEST -I sdk/include \
    modules/rostests/apitests/logonui/provider_packet.c -o provider_packet
./provider_packet
gcc -std=c11 -Wall -Wextra -Werror -DRC95_CONSOLE_HOST_TEST -I sdk/include \
    modules/rostests/apitests/logonui/console_route.c -o console_route
./console_route
```

Before production use, build Winlogon, LogonUI, Advapi32, Shell32, Syssetup and
the control panel for IA-32/AMD64 and verify clean boot/setup, invalid password,
successful sign-in, unlock as same and different users, SAS/cancel, timeout,
unexpected LogonUI exit, old-password rejection, password expiry, minimum
password age, successful change, failed fresh authentication, unsupported
session-switch behavior, profile failure, shell launch, logoff/reboot/shutdown,
and the secure desktop access checks. Verify that no unrelated handles are
inherited by LogonUI and test pipe end-of-file behavior on native NPFS.
