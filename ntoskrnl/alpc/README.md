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
for the synchronous caller reports the needed length and is retained for a receive retry if the inbound queue has capacity.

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

NtAlpcQueryInformation also supports the RC95 AlpcPortInformation query extension: it snapshots effective port flags, QoS and normalized message/section limits under the transport lock; unsupported fields are zero.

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

## Inline transport phase 6

The release-message flag in NtAlpcSendWaitReceivePort now declines an
outstanding delivered request without a reply. The receiving endpoint
(or listener routing to its accepted channel) must match both message
and client IDs; sender-side, forged and repeated releases fail. The
operation completes a synchronous sender with STATUS_CANCELLED and retires
an asynchronous waiter. No payload is read for release. This is the
documented RC95 subset, not an assertion of full Windows release semantics.

When a synchronous reply is larger than the receive buffer, the transport
requeues the reply under AlpcLock, preserving it for a subsequent receive
and updating waitable/completion state, subject to ordinary queue quotas.
If requeue fails, return the quota/completion error rather than promising
a retry. The WOW64 bridge translates the required size into guest units,
checks output aliasing, supports release using only a widened header, and
captures bounded self-relative object security descriptors.

## Inline transport phase 7

NtAlpcCreateResourceReserve and NtAlpcDeleteResourceReserve are appended to
the RC95 NT6 service list, retaining previous syscall IDs. The resource
is a reusable preallocated packet with a per-port opaque ID. Limit each
port to 16 reservations and 256 KiB of reserved message capacity. Use the
RC95-private RC95_ALPC_MSGFLG_USE_RESERVE send flag and place the ID in the
outgoing header MessageId; successful send independently stamps its ordinary
message ID. Replies and release requests do not accept this flag. Concurrent
reuse before consumption returns STATUS_DEVICE_BUSY; oversize packets fail;
the ordinary queue and waiter limits are unchanged. A reservation's list
reference and in-flight packet reference are independent, so deletion or
disconnect cannot free a still-queued packet. The guest bridge converts
packet capacity and preserves unsigned resource IDs. The API names/arity
are native-shaped; the explicit reserve flag is RC95-specific, not a claim
of Windows ALPC reservation wire compatibility.

## Inline transport phase 8

Deleting a busy resource reservation retires its token immediately, but
keeps its capacity and count charged until the last queued packet is
returned. The next reservation operation or resource query reaps completed
retired entries. This preserves the per-port reservation limit across
delete/recreate cycles. The private information class 0x10000 reports
active and still-charged retired counts, total native reserved bytes,
configured reservation limits and section counts/capacity. Its fixed-width
layout is shared with the PE32 bridge; it is not a Windows ALPC class.

## Inline transport phase 10

Every receive queue is bound to its receiving port under AlpcLock. A
server endpoint's queue is additionally charged to the listener, even
when the endpoint owns its own completion port. This caps the aggregate
queued inline data across accepted channels and pending connection
messages, rather than allowing each channel a separate unlimited share
of listener memory. The ordinary 64-message/256-KiB per-queue ceiling
remains; the listener-wide default is 512 messages and 2 MiB. Endpoint
defaults remain 64 messages and 256 KiB. Enqueue checks both accounts
before posting completion; unlink, cancellation, short-reply retry and
disconnect update the same accounts. Counters measure native inline
message lengths, not pool allocations, reserved memory or delivered
requests retained by waiters.

Rc95AlpcQueueInformation (private class 0x10001) queries a fixed-width
snapshot of message/byte charges and limits. Setting it requires zero
charge fields, nonzero limits within the relevant caps and space for at
least a native PORT_MESSAGE. Shrinking below currently queued charges
fails with STATUS_DEVICE_BUSY without altering policy. The guest bridge
copies the fixed-width values without converting native byte charges.
This is RC95-specific receive-queue policy, not the Windows MaxPoolUsage
attribute or a complete ALPC memory budget.

## Inline transport phase 13

An outstanding request entry is charged to the submitting communication
endpoint and its listener under AlpcLock, independently of whether the
request packet is still queued. The endpoint default/maximum is 64
outstanding requests; the listener aggregate across both directions of
all its channels defaults to 512. The existing 64-waiter per-channel
ceiling remains. A delivered but unanswered request continues to pin
sender process/thread/token/security references, so draining a receive
queue no longer permits unbounded listener fan-out of retained requests.
The charge is removed only with the waiter: async reply or cancellation,
or synchronous collection after reply, cancellation, timeout or
disconnect. A waiter holds an explicit sender-port reference until
unlink, including if its endpoint disconnected while its sender slept.

Rc95AlpcRequestInformation (private class 0x10002) queries the outstanding
count and configured limit and allows a nonzero bounded limit to be set
with a zero count field. Shrink below current usage fails with
STATUS_DEVICE_BUSY; new requests above the limit fail with
STATUS_QUOTA_EXCEEDED without queue publication. Datagram sends and
connection requests are already covered by their respective receive queue
and connection quotas and do not allocate retained request entries.
Private counts are fixed-width and passed unchanged by the WOW64 bridge.
These are RC95 policy limits, not Windows public ALPC information classes
or an exact bound on temporary allocations before admission.

## Inline transport phase 16

Synchronous replies held by a waiter are accounted separately from receive
queues and request counts. The sender endpoint and its common listener are
charged at reply admission, before signaling the waiter; if either byte
budget is exhausted the replier gets STATUS_QUOTA_EXCEEDED and the delivered
request remains outstanding and eligible for another reply. The charge is
removed at waiter collection, including when disconnect occurs after reply.
A short reply requeued for a receive retry moves to the existing queue budget.
Async replies use the receive queue and are not double-charged.

Rc95AlpcReplyInformation (private port class 0x10003) queries retained count,
native bytes and byte limit; setting requires zero count/byte fields and a
limit between one native PORT_MESSAGE and the endpoint or listener maximum.
Endpoint default/max is 256 KiB and listener default/max is 2 MiB. Shrink
below current usage fails with STATUS_DEVICE_BUSY. These limits bound
retained inline reply packets, not total pool allocations or connect replies.

## Inline transport phase 17

Rc95AlpcMessageStateInformation (private message class 0x10000) snapshots
a live request waiter on an access-checked communication port or listener.
Match the transport message ID and stamped client ID under AlpcLock; the
snapshot contains the queued/delivered/replied/cancelled state, native
status, async flag, sender side, and retained native reply length. No token,
pointer or application payload is exposed. Async replies/cancellations
retire their waiter immediately; synchronous replies/cancellations are
visible only before collection. Missing, forged, or already-retired
requests return STATUS_NOT_FOUND (closed/disconnected handles report the
transport failure). The query is a snapshot, not an ownership transfer or
durable cancellation receipt. The fixed-width reply and state structures
are supported by WOW64 without translation.

## Inline transport phases 21–22: registered-section access and quota

NtRc95AlpcOpenPortSection opens a normal memory-manager section handle
from a local port registration ID. Only its referenced registering process
can open it, and the requested rights must be a nonempty subset of
SECTION_QUERY, SECTION_MAP_READ and SECTION_MAP_WRITE. The object is
referenced under the mutex, opened in UserMode outside it, and the new
handle is closed if publication faults. Callers use NtMapViewOfSection to
map the handle, and NtUnmapViewOfSection to remove a view. Deleting a
registration does not invalidate separately opened handles or views;
there is no address-based port cleanup.

Rc95AlpcSectionInformation (private port class 0x10004) describes registered
section count, bytes, count limit and byte limit (four 32-bit fields).
Endpoints default to a maximum of 16 registrations/16 MiB each and the
listener accounts for its own registrations and both endpoints of every
accepted channel, with default/max 64 registrations/64 MiB. Existing
per-port section-size/count restrictions also apply. Setting the policy
requires zero usage fields and nonzero bounded limits; shrinking below
registered use returns STATUS_DEVICE_BUSY. Registration, deletion and
port close balance the charges under AlpcLock. This accounts for
registrations, not independent native handles and views.

## Inline transport phases 23–24: opt-in one-shot handle grants

The private RC95_ALPC_PORTFLG_HANDLE_GRANTS flag must be enabled on the
listener and both connected endpoints. After submitting an async request,
its sending process can use its captured context to offer an object with
NtRc95AlpcOfferHandle. The sender port and referenced submission process
must match, and one grant is permitted per live waiter. Only event,
semaphore, non-execute section and I/O completion objects are eligible,
with a restricted set of specific rights (no generic or maximum-allowed
access); they must be covered by the sender handle. A sender may revoke
an unclaimed grant with NtRc95AlpcRevokeHandle.

The opposite endpoint or receiving listener can redeem only a delivered
pending request with matching message and client IDs. Requested rights
must be covered by the offer. A successful claim is linearized under the
transport mutex; opening the object outside the mutex performs normal
receiver user-mode access checks. The grant cannot be claimed again even
if opening or handle publication fails. Reply, cancellation, disconnect
and waiter destruction retire any unclaimed reference. An opened handle
has ordinary object-manager lifetime and is not revoked retroactively.

Rc95AlpcMessageGrantInformation (private message class 0x10001) provides
state, offered access and object kind for a retained request (three
32-bit fields). It exposes no kernel pointers and is not a durable grant
history. The new calls and flag are RC95 extensions, not the Windows ALPC
handle attribute wire format. An asynchronous sender must coordinate
with the receiver to offer before it attempts to redeem; phase 32 provides an atomic alternative.

## Inline transport phases 28–31: peer sections, security revocation and notification journal

NtRc95AlpcOfferSection associates a registered section ID with a live
request through the existing three-port opt-in one-shot grant. Only the
referenced registering process that submitted the request may offer it.
The access mask must be a nonempty subset of SECTION_QUERY,
SECTION_MAP_READ and SECTION_MAP_WRITE. The grant references the section
independently of registration; the receiver redeems through
NtRc95AlpcRedeemHandle with an ordinary user-mode access check, then maps
its own memory-manager view. Closing or disconnecting a channel retires
both endpoint registration lists and reservation references immediately,
even if the other endpoint handle remains open, balancing the listener
aggregate charges. Registered quotas do not count views or independent
object handles already granted. There is no automatic mapping by address
or unmapping of a foreign view.

NtRc95AlpcRevokeSecurity retires the initiating client's static
impersonation snapshot by the captured request context, only for a live
request owned by the calling process. A receiver that has already
referenced the token or impersonated cannot be retroactively revoked.
Sender SID/token lookup has independent references; this is not the
Windows ALPC security-context wire format.

Ports opting in via RC95_ALPC_PORTFLG_COMPLETION_LOG receive a bounded
32-entry FIFO of enqueue notifications. Each listed port records its own
enqueues; the listener also records its aggregate accepted server-side
queues, regardless of IOCP routing. Each record contains a nonzero
non-reused per-port sequence, message ID, message type and native bytes.
Query Rc95AlpcCompletionInformation (private class 0x10005) returns
count, saturating dropped-count, capacity and the immutable head snapshot.
NtRc95AlpcAckCompletion removes only the exact head sequence. Repeated or
stale acknowledgements fail without consuming another record. Query
faults consume nothing. A full journal drops new hints (not messages);
drain the normal transport queue independently. Cancellation after an
enqueue may leave a historical hint, and disconnected endpoint journals
are cleared. The existing waitable port signals and IOCP association
semantics are unchanged. This is intentionally a private notification
journal, not a Windows shared mapped completion list, nor a message
receive operation.

## Inline transport phases 32–34: atomic grants and completion batches

NtRc95AlpcSendWithGrant is a private request-only extension of the
ordinary eight-argument send/wait/receive service. It adds the source
handle, explicit desired access and policy. The object is referenced
and its kind/access verified before publication; listener and both
endpoint consent are verified under AlpcLock before enqueue. The
request waiter and grant are visible together; asynchronous and
synchronous request retirement, failed enqueue, cancellation and
reply share the existing reference cleanup. Only user-mode callers
can use the private entry point. The original send service supplies
zero extension arguments, preserving its ABI. The policy bit
RC95_ALPC_SEND_NO_IMPERSONATION skips creation of the static
impersonation context; SID/token information remains independent.
The older post-send OfferHandle remains supported.

NtRc95AlpcQueryCompletions captures a FIFO prefix of 1–32 requested
slots into a kernel-local buffer, then publishes up to that number
of 16-byte records and the actual record count outside the transport
mutex. Overlapping destinations and invalid capacities are rejected.
NtRc95AlpcAckCompletions removes a specified count only if the
first sequence is still the exact journal head and sufficient records
remain; stale, invalid and overlarge acknowledgements consume nothing.
NtRc95AlpcAckCompletion is the same operation with count one.

NtRc95AlpcCreateCompletionSnapshot captures the full bounded journal
into a 528-byte pointer-free version-1 structure (Version, Count,
Dropped, Limit and 32 records), creates a pagefile-backed committed
section and fills it through a temporary kernel writer alias,
outside the transport mutex (read-only maximum protection as of phase 38). It returns only SECTION_QUERY and
SECTION_MAP_READ access. The section's contents do not change after
capture and ordinary section/view reference ownership applies even
after the original port disconnects. Creation, mapping or handle
publication failure does not consume journal records. This is a
point-in-time snapshot, not a live shared producer/consumer ring;
clients must use explicit acknowledgement and independent message
receive. The existing IOCP notification and waitable-port semantics
remain unchanged.

## Inline transport phases 38–39: live mirrors and registered section grants

NtRc95AlpcOpenCompletionList returns a read/query section handle for a
live version-1 mirror of the opt-in completion journal. There is at most
one live mapping per port and a 256-port global allocation quota (including
reserved creations and, as of phase 48, retiring writers). Allocations and teardown occur outside the
transport mutex. The 536-byte structure consists of Generation, Version,
Flags, Count, Dropped, Limit and 32 records, with the same record order
and sequences as the private journal. Unused slots are zeroed. The
writer updates under AlpcLock: increment to odd, publish with ordering
barriers, then increment to even. Readers must acquire an even generation,
copy the fields and issue an acquire barrier before rechecking the same
generation; retry any inconsistent sample. No shared user producer or
consumer indices are trusted. Query/ack services remain authoritative:
a stale acknowledgement consumes nothing and the mirror does not deliver
or own messages. Disconnect publishes CLOSED with an empty journal.
The view has independent section ownership and remains valid after
port destruction; its kernel writer is released with the port.

Both the live mirror and the existing immutable snapshot use
PAGE_READONLY maximum section protection and SEC_NO_CHANGE. The kernel
pins the backing page and uses a writable MDL system alias; user mapping
or protection elevation to writable is not intended to be possible,
including through handle duplication. ARM3 unlock marks write-locked
PFNs modified before dropping their references. The live mapping stays
pinned until port deletion; the immutable snapshot releases its writer
before returning. These are private journal APIs, not the Windows ALPC
completion-list registration or ring ABI.

NtRc95AlpcSendWithGrant now accepts RC95_ALPC_SEND_SECTION_GRANT
independently of NO_IMPERSONATION. With this bit, the grant argument is
a nonzero registered section ID and the access mask is restricted to
SECTION_QUERY, SECTION_MAP_READ and SECTION_MAP_WRITE. Under AlpcLock
the registration creator, peer consent and live channel are checked,
and the request acquires its own section reference before enqueue.
Registration retirement therefore cannot invalidate an already queued
grant. The existing one-shot redeem/revoke/retirement code handles the
grant without any new wire attribute. Unknown policy bits fail closed.

Native regression cases cover the read-only section mapping, protection
elevation rejection, stable journal generations, disconnect and atomic
section grants. The guest bridge tests exercise the private fixed-width
API and unsigned section ID conversion. Target builds and SMP/VM execution
are still required to validate the kernel lifetime and memory ordering.

## Inline transport phases 46–48: authority and notification lifecycle

NtAlpcCreatePortSection accepts the RC95-private
RC95_ALPC_SECTION_READ_ONLY flag. Imported sections require only
SECTION_QUERY | SECTION_MAP_READ with this flag; without it the
previous QUERY | MAP_READ | MAP_WRITE contract remains unchanged.
For newly created read-only sections the backing protection is
PAGE_READONLY. A registration retains its access mask, flags, section
object and creator process. Opening or atomically granting from it
must request a subset of its retained authority; no write or execute
authority can be added by this transport. A read-only registration of
an imported writable section does not make the underlying section
immutable or override its independent handle security. Only the
creator can explicitly query/delete the registration from user mode;
disconnect still retires every registration. Overlapping output slots
are rejected before allocation.

NtRc95AlpcQueryPortSection returns a 16-byte pointer-free structure
(Size, Access, Flags, Reserved), captured under AlpcLock and copied
outside the lock. Stale IDs are rejected; section/view references
already handed out continue to have ordinary object-manager and
memory-manager lifetimes. Automatic unmapping by a cached raw view
address remains deliberately unsupported.

NtRc95AlpcRevokeRequestCapabilities takes the stamped request context
and a mask of RC95_ALPC_REVOKE_GRANT and/or
RC95_ALPC_REVOKE_IMPERSONATION. The caller must be the referenced
submission process on the owning endpoint. Under AlpcLock, any
selected unclaimed grant and still-present static security snapshot
are retired together. If neither selected resource exists, the call
returns STATUS_NOT_FOUND; unknown/empty masks fail. Already claimed
handles or already referenced/installed impersonation tokens cannot
be recalled. Cancellation and reply also retire an unclaimed static snapshot
before waking a synchronous waiter. The separate pre-existing
revocation services retain their ABI.

NtRc95AlpcCloseCompletionList detaches a published mirror from a port,
publishes CLOSED while preserving the final journal snapshot, and
releases the pinned writer outside AlpcLock. It does not acknowledge
or drain messages. A later open may allocate a fresh mirror of the
current journal; views of the previous section stay frozen forever.
Close during initialization returns STATUS_DEVICE_BUSY, and repeated
close without a published mirror returns STATUS_NOT_FOUND. The
global 256-mapping quota covers reservations, published writers and
retiring writers until physical cleanup is complete. Disconnect still
publishes an empty CLOSED journal for a currently attached mirror.

The native NtAlpc tests cover attenuated import rights and registration
query/deletion, atomic retirement of both capabilities before a
receiver can claim them, and completion-list close/reopen with a
frozen old view. Host bridge tests validate the new marshalled forms.
The transport remains RC95-specific; SMP stress and target compiler/VM
tests must validate lifetime and protection behavior.

## Phases 56–60: managed committed pagefile section views

RC95 introduces three private native services:

- `NtRc95AlpcMapSectionView(Port, SectionId, Protection, Size, Output)`:
  map a prefix (zero size means the whole section) of the caller-owned
  registration; allow PAGE_READONLY or PAGE_READWRITE according to the
  registration's attenuated authority. Only committed ARM3 pagefile
  sections are accepted. The mapping is noninherited, nonexecutable,
  protection-immutable, automatically placed below the guest ceiling.
- `NtRc95AlpcQuerySectionView(Port, ViewId, Output)`: return metadata
  only to the creating process; reject a manually unmapped or replaced
  view with STATUS_NOT_MAPPED_VIEW.
- `NtRc95AlpcDeleteSectionView(Port, ViewId)`: remove the capability and
  unmap exactly its VAD. A previously manually unmapped view is safe to
  retire; the replacement address is not touched.

Output is the same six-ULONG (24-byte) RC95_ALPC_VIEW_INFORMATION on
both architectures: Id, SectionId, Base, Size (page rounded), Protection,
Reserved (zero). IDs are allocated by the existing non-reusing allocator.
The MM installs the identity before insertion in the VAD tree and checks
it under the address-space lock shared with ordinary unmapping. Ordinary
views are unaffected. A section handle granted/opened using earlier private
APIs still gives the normal independent MM lifetime.

Creation reserves one of 16 per-port slots and one of 256 global slots,
with a 128-MiB global rounded view-byte budget, before leaving AlpcLock.
Section/process references keep the backing and creator alive across
mapping. Output failure, section deletion, disconnect and creation races
retire the new VAD by its identity; no cached registration pointer is
used after releasing the mutex. Section deletion or disconnect detaches
published views and schedules preallocated work items; MM unmap runs
outside AlpcLock. The global quota covers pending, published and retiring
views until cleanup. An ordinary manual unmap leaves the registration
charged until explicit deletion or port retirement. Port handle duplication
does not convey view ownership to another process.

The native regression exercises exact-address reuse of the same section
object, immutable protection, invalid requests, explicit deletion and
bounded polling for deferred retirement. Full target compiler builds,
live native/WOW64 execution and SMP/process-exit stress remain necessary.
This is not an implementation of the standard Windows ALPC_DATA_VIEW_ATTR
or general file-backed, image, remote or executable section mapping.

## Phases 61–71: explicit static security contexts and section-grant acceptance

The RC95-private static security registration lifecycle is exposed via
NtRc95AlpcCreateSecurityContext, NtRc95AlpcQuerySecurityContext,
NtRc95AlpcRevokeSecurityContext and NtRc95AlpcDeleteSecurityContext.
Only a connected client whose endpoints and listener all opt in to
impersonation may create one. Capture uses the security subsystem's
static, effective-only impersonation copy from a referenced subject.
The captured original token and its ModifiedId are retained; the token
is checked again at explicit send capture, including the original
thread and impersonation level. Token query/copy work is outside
AlpcLock. The transport does not hold a token lock across a request or
revoke already installed impersonation; these checks are at capture,
not a promise of continuous token-state monitoring.

One of 16 per-port and 256 global registration slots is reserved before
snapshot creation, and remains charged until deletion (including a
revoked registration). Disconnect retires both endpoint lists. Creation
rolls back after output failure or a disconnect race. Query returns
Id, State, OutstandingRequests and Reserved (zero); no token address
or handle is disclosed. Query/revoke/delete are process-owned so
another thread of that process can retire resources after the creating
thread exits. Only the originating thread can attach the context.

NtRc95AlpcSendWithSecurity accepts a nonzero registration ID for a
synchronous or asynchronous request, not a datagram, reply, release or
grant-policy combination. The kernel validates and attaches an
independently referenced snapshot while serializing request insertion
under AlpcLock. Revocation retires the registration and all still
unclaimed request snapshot references under that same lock, without
cancelling the messages. Deletion also releases the registration slot;
reply, cancellation and disconnect retain their existing waiter cleanup
rules. A receiver that already referenced the token is not retroactively
de-impersonated.

NtRc95AlpcAcceptSectionGrant accepts a delivered section grant on the
actual receiving communication endpoint (not the multiplexed listener).
It requests SECTION_QUERY and SECTION_MAP_READ, with SECTION_MAP_WRITE
only when not flagged read-only. It requires grant consent, the stamped
request identity, offered rights, and the receiver's independently
checked object access. A one-shot claim moves the retained object
reference into a new receiver-owned registration using the same section
quota/accounting as normal registration. Query/size validation and
object authorization happen outside AlpcLock; insertion rechecks
disconnect and quota. The 16-byte result is Id, Size, Access and Flags.
Failure after claim does not restore the grant. Output failure rolls
back the new registration; ordinary section/managed-view lifecycle
then applies, including endpoint disconnect cleanup.

This permits a negotiated transfer of a shared section via the private
grant protocol without exposing a sender's address or a temporary
section handle. It does not synthesize a Windows ALPC data-view/security
attribute, map automatically in the other process, or implement full
RPC/COM protocol semantics. Direct cross-process execution and SMP
stress have not been validated by the host regression suite.

## Deliberate remaining work

Standard ALPC mapped-view attributes and full cross-process shared-view semantics remain unsupported. Standard handle
attributes/transfers, standard security-context and explicit security message attributes, standard shared mapped completion lists,
full impersonation/connection-security semantics, and RPC/COM integration
are not implemented. A private AMD64 WOW64 inline bridge now marshals RC95
guest message headers, capacities, context attributes, port queries/configuration,
section registrations and sender/token operations; see
[dll/ntdll/wow64/README.md](../../dll/ntdll/wow64/README.md). This is connected to the controlled guest CPU provider and the restricted
NTDLL import veneers, but does not implement application-specific
protocol payload conversion. Unsupported flags, attributes and information classes fail
closed. The implemented subset must not be advertised as complete Vista ALPC
compatibility.

The kernel's internal header ABI is temporarily pinned coherently to NT 5.2
SP2; the configured product target and Vista API exports remain selected by
REACTOS_TARGET_NTDDI and DLL_EXPORT_VERSION. This avoids mismatched header version
macros while the remaining kernel structure migration is completed.

`ntdll_apitest NtAlpc` covers the implemented subset. Run on native x86 and x64
Vista-target RC95 builds, including SMP, and verify actual Vista ABI differences
before relying on the transport for production system services.
