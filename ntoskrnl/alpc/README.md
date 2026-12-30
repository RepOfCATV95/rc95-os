# Native ALPC transport

This is an original RC95 implementation for the Vista target. It uses a distinct
object-manager type and does not reinterpret LPC objects or rely on the remaining
NT5 ETHREAD fields.

## ABI and dispatch

- Port attributes and the message-attributes header follow the public Vista SP2
  x86 and x64 symbol layouts: see `_ALPC_PORT_ATTRIBUTES` and
  `_ALPC_MESSAGE_ATTRIBUTES` in the Windows public-symbol-derived
  [ntdiff header inventory](https://github.com/ntdiff/headers/tree/master/WinVista_SP2).
  Port attribute sizes are 0x2c (x86) and 0x48 (x64); the message attribute header
  is 8 bytes on both.
- The native syscall declarations, context attribute, message information classes
  and completion association declaration are cross-checked against publicly
  published [native API declarations](https://github.com/winsiderss/systeminformer/blob/master/phnt/include/ntlpcapi.h).
  These private interfaces are not fully declared in the public SDK/WDK headers.
  The context payload is 0x14 bytes on x86 and 0x20 on x64. The context ABI and
  semantics still need verification on actual Vista SP2; no external kernel
  implementation was used.
- The calls are appended to RC95's existing NT6 extension block in
  `ntoskrnl/include/sysfuncs.h`. This preserves existing RC95 NT5 and NT6 syscall
  indices; it does **not** claim compatibility with Microsoft's raw Vista syscall
  numbers. Both native DLL stubs and kernel Zw wrappers use the same list.

## Supported operations

Named port creation and access-checked connection, accept/refuse, inline datagrams,
synchronous request/reply, listener or communication-port reception, basic query,
explicit disconnect, last-handle cleanup, relative/absolute timeouts and alertable
waits. An explicit LPC_REQUEST in a non-sync send starts an async request; its
reply is received from the originating port's normal receive queue. An ordinary
short receive reports the required size without consuming the packet. A timed-out
request is removed if undelivered; late replies are rejected. A reply too large
for the synchronous caller reports the needed length but is not retained.

Context-only message attributes are supported and initialized by NTDLL helpers.
Context IDs are opaque numeric, port-scoped identifiers; Sequence and
MessageContext encode the non-recycled transport message ID and never expose a
kernel pointer. Sender and receiver contexts can cancel requests via
NtAlpcCancelMessage with flags 0 or TRY_CANCEL (the latter refuses delivered
requests). Cancellation of async requests removes their outstanding record; a
late reply fails. A context also permits cancellation of a queued inline datagram
(in either direction on the referenced channel); already-delivered datagrams and
completed replies cannot be cancelled. This is RC95 inline-transport behavior,
not a verified Vista cancellation contract. FLUSH, RELEASE_MESSAGE and other
unsupported flags fail closed.
A delivered request must be matched before replying or opening sender objects.

NtAlpcOpenSenderProcess/Thread open the referenced original sender (rather than
looking up a potentially recycled PID/TID), using the receiver's normal object
access check. Message SID and ModifiedId queries use a reference to the effective
token at send time, with no fallback from an anonymously impersonated token.
Queries and sender opens are currently restricted to outstanding delivered
connection and request messages, not datagrams or already-completed replies.
Token queries reflect the referenced token when queried, not a cloned token.

Named-port creation captures the process primary token's user SID, independently
of the caller's object security descriptor or thread impersonation state.
NtAlpcConnectPort validates and captures a supplied RequiredServerSid before any
connection is queued; a mismatch returns STATUS_SERVER_SID_MISMATCH. The
identity is the port creator at creation time, not a check of a later thread
that receives a duplicated server handle.

ALPC_PORFLG_WAITABLE_PORT grants SYNCHRONIZE at creation. The port body's first
field is a real dispatcher notification event, not the object manager's shared
default event. It represents inbound queue readiness or closed/disconnected
state. Listener readiness includes connection requests and all accepted
server-side queues. Listener receive alternates between new connections and
accepted channels when both have work and round-robins accepted channels. A
short receive does not rotate the selected channel and leaves the event signaled; dequeue,
timeout, cancellation and channel teardown recompute readiness under AlpcLock.
Normal port creation does not request SYNCHRONIZE; if a caller separately
obtains this right through the object manager, the event is still valid.

NtAlpcImpersonateClientOfPort supports local, static, effective-only
impersonation of outstanding delivered client connection/request messages.
Both the client and receiver must opt in with ALPC_PORFLG_ALLOW_IMPERSONATION,
and the client must supply SecurityImpersonation QoS. The sender's security
context is captured at send time using SeCreateClientSecurity and the receiver
matches the live message ID and client ID on its own port. The copied token
is independently referenced across the call to SeImpersonateClientEx, which
enforces normal impersonation policy; cancellation, reply and disconnect
release the stored reference. Impersonation is not supported on datagrams,
completed requests, or server-originated requests. Delegation, dynamic
tracking (with impersonation enabled), and nonzero impersonation syscall flags
are unsupported. Port creation flags and QoS are immutable; only idle listener
limits can be updated. The explicit consent policy is intentionally narrower
than the complete Windows ALPC security model.

NtAlpcSetInformation supports updating idle listener limits and one-time
completion-port association before messages are pending. A queued packet posts
one completion notification with the supplied key, NULL APC context and its
length as the information value. Client-to-server packets prefer the server
communication port's completion object when associated, otherwise the listener's.
A failed completion allocation prevents enqueue. This is notification integration,
not a shared completion-list implementation or exact Vista completion-packet ABI.

NtAlpcCreatePortSection and NtAlpcDeletePortSection manage actual referenced
pagefile-backed or access-checked imported section objects, with opaque
non-recycled IDs scoped to the owning port. Section count and bytes are bounded
and optional MaxSectionSize/MaxTotalSectionSize limits are enforced. Sections
are released on explicit deletion and port teardown. These are resource
registrations only: view mapping and cross-process view transfer are not yet
implemented.

Queue, connection and outstanding request counts are bounded; inline messages are
limited to 0x7fff bytes including their header. Relative deadlines use interrupt
time. IDs fail closed on exhaustion rather than reusing stale identifiers.
The lock serializes transport state. No user memory access, dispatcher waits,
or potentially blocking object deletion occurs under it; final sender/section
and security-token dereferences use deferred deletion. An asynchronous request
whose context publication fails is cancelled if it is still outstanding, and an
unpublished datagram is retracted if still queued. A connect or synchronous
request reports the publication fault even if a concurrent accept or reply wins
the race. Listener-routed replies report the matched communication port context.
Section output fault rollback uses the already-referenced port object, never a
second lookup of a possibly recycled handle. Disconnected peer endpoints reject
new sections, port-configuration changes, and sender lookup; existing local
sections can still be explicitly deleted. Relative deadline overflow
saturates using an explicit unsigned 64-bit limit, independent of SDK macros.

## Deliberate remaining work

Mapped section views require memory-manager-backed mapping identity/rundown
protection, including protection against stale view-address reuse. Handle
attributes/transfers, resource reserves, security-context creation/deletion/
revocation and explicit security message attributes, shared completion lists,
full impersonation/connection-security semantics, WOW64 marshalling, and RPC/COM integration
are not implemented. Unsupported flags, attributes and information classes fail
closed. The implemented subset must not be advertised as complete Vista ALPC
compatibility.

The kernel's internal header ABI is temporarily pinned coherently to NT 5.2
SP2; the configured product target and Vista API exports remain selected by
REACTOS_TARGET_NTDDI and DLL_EXPORT_VERSION. This avoids mismatched header version
macros while the remaining kernel structure migration is completed.

`ntdll_apitest NtAlpc` covers the implemented subset. Run on native x86 and x64
Vista-target RC95 builds, including SMP, and verify actual Vista ABI differences
before relying on the transport for production system services.
