# NTAPM: legacy BIOS power management

NTAPM uses the real-mode APM BIOS interface on IA-32 uniprocessor systems
where the APM firmware bus is present and ACPI is not in use. The BIOS worker
owns the firmware connection and low-memory mappings.

## RC95LDR firmware handoff

On IA-32 BIOS, the native loader first checks ACPI. If no ACPI root is
present, it performs the APM installation check (INT 15h/AX=5300h) and
publishes an ARC multifunction adapter named `APM` on success. The loader
does not connect to, enable, or change the power state of the firmware.
NTAPM still owns connection setup and validates the firmware again.

APM is optional: a missing or unsupported BIOS interface leaves manual
power-off available. ACPI takes precedence when present. NTOSKRNL rejects
APM power-provider registration and the APM BIOS service family unless the
boot firmware is eligible and exactly one processor is active. The
restriction applies equally to PAE and non-PAE IA-32 kernels, including MP
builds. UEFI requires ACPI regardless of bitness; NOACPI cannot enable
APM on UEFI. AMD64 BIOS has no APM path.

## Optional policy

The following REG_DWORD values are read when the driver starts, under
`HKLM\SYSTEM\CurrentControlSet\Services\ntapm\Parameters`. Except for the master
enable value, a missing boolean or any value other than 1 leaves that option
disabled. Invalid types and out-of-range values fail closed. The driver
reads a single start-time policy snapshot before the firmware worker begins.

On supported IA-32 builds, open **APM Utility** in Control Panel (or run
`control apmutils.cpl`). The main checkbox controls APM as a whole;
**Advanced...** exposes the individual opt-in policies listed below plus the
alarm interval. OK/Apply save changed values to the machine registry; Cancel
discards unapplied edits. Administrative write permission is required and
the utility cannot install NTAPM or override firmware/architecture checks.
Restart the computer after saving. Disabling APM stops the BIOS worker,
battery enumeration and APM shutdown/sleep provider at the next driver start;
disabling can leave shutdown requiring a manual power-off. Existing battery
PDOs retained during an in-place PnP stop/start remain invalid until the bus
is removed or the computer restarts. The individual options are preserved
when the master switch is disabled.

The existing automatic battery/shutdown behavior is preserved when the new
master value is absent (enabled by default for backwards compatibility).
Standby, suspend and hibernation remain separate explicit opt-ins. The applet
does not enable kernel hibernation policy, native IDE/DMA dump options or
unsupported storage controllers. Writes use best-effort rollback on ordinary
errors, not a crash-atomic registry transaction; concurrent registry edits
are detected where possible.

| Value | Behavior when set to 1 |
| --- | --- |
| `EnableAdvancedPowerManagement` | Master gate for the driver; missing defaults to 1, explicit 0 disables NTAPM firmware access. |
| `EnableCpuIdleHints` | Experimental advisory CPU idle/busy BIOS notifications on non-slow-clock firmware; defaults off. |
| `EnableLegacySleep` | Exposes experimental APM 1.2 global standby and suspend through the NT system power manager. |
| `EnableLegacyHibernation` | Experimental OS-managed S4 on IA-32 APM systems. Requires the kernel hibernation policy and a usable polled dump stack; independent of standby/suspend. |
| `DisableFirmwareSleepTimer` | Disables APM 1.2 timer-based requests while NTAPM owns the BIOS connection, independently of the sleep option. |
| `ResumeAlarmSeconds` | Relative one-shot RTC wake alarm (1–86400 seconds) for coordinated APM 1.2 standby/suspend. Zero or invalid disables it; requires `EnableLegacySleep=1`. |
| `EnableFirmwareWakeOnRing` | Enables APM 1.2 resume-on-ring only when the BIOS advertises the capability. Independent of the other options. |
| `RecoverFirmwareManagement` | Attempts bounded re-enable/re-engage of a connected BIOS after explicit disabled/disengaged errors, including during initial management setup. Does not itself disconnect or reconnect. |
| `RecoverFirmwareConnection` | Attempts a fresh real-mode connection after explicit BIOS connection loss, independently of management recovery. Never forces a disconnect during recovery. |
| `EnumerateIndividualBatteries` | Exposes separately addressed APM 1.2 battery slots when all slots can be discovered. Requires initial parent enumeration (normally a reboot). |

Example (administrator command prompt; restart after changing settings):

```cmd
reg add "HKLM\SYSTEM\CurrentControlSet\Services\ntapm\Parameters" /v DisableFirmwareSleepTimer /t REG_DWORD /d 1 /f
```

Set the value to 0 to opt out. NTAPM queries the original timer-request state
before changing it, verifies the resulting state, reapplies the policy after
resume, and attempts to restore the original state before disconnecting.
Unsupported or failed timer operations are logged and do not prevent battery
monitoring or power-off. Timer-based requests are separate from scheduled wake
alarms; this timer-request option does not modify a wake alarm or prevent a BIOS from
performing a critical or autonomous suspend.

`EnableFirmwareWakeOnRing=1` uses the APM 1.2 resume-on-ring switch (5312h).
NTAPM checks the standby/suspend ring capability bits, preserves the original
setting, verifies the write, rechecks after resume or capability change and
attempts restoration before disconnect. Ring wake is separate from the timer
wait-wake path and does not provide device-specific wake attribution.

## Live platform diagnostics

The APM Utility **Status...** button queries a private, versioned,
read-only device interface published by the NTAPM FDO. It displays the
policy sampled at driver start, current connection state, negotiated BIOS
version, management and event health, the registered power-off provider,
advertised sleep/timer capabilities, polling hold, alarm ownership and battery
PDO count. The advertised S4 capability is not proof that the kernel or a
storage controller can successfully create a hibernation image.

The query uses METHOD_BUFFERED with read access, no input payload and a
fixed-size output structure. It copies a spin-lock-protected snapshot;
the worker remains the sole BIOS caller. The interface is published only
after successful PnP start (including a deliberately disabled master policy),
withdrawn before stop/removal and drained on final removal. Outstanding user
handles cannot initiate BIOS operations or prevent the remove-lock drain.
A missing interface, denied access, or incompatible version is reported as
unavailable rather than inferring actual status from registry policy.
A restart is still required to apply saved configuration changes. The
interface structure and GUID in `apm/ntapmstatus.h` are RC95-OS-private,
not Windows DDIs; a layout change requires a version change.

## Experimental CPU idle/busy notifications

Enable `EnableCpuIdleHints=1` (also available in APM Utility Advanced
settings) to permit the firmware worker to sample cumulative scheduler idle
and total ticks once per normal event poll. Only a sample with at least
16 ticks and 90 percent idle time can issue INT 15h/5305h (CPU Idle).
The worker immediately pairs it with 5306h (CPU Busy), including a failed
idle command if the connection is still owned. Explicit errors disable
hints until a fresh successful BIOS connection; no hints are sent during
coordinated transitions, pending firmware requests or alarm cleanup, or on
an unhealthy or unengaged connection.

The installation-check CPU-idle-slow-clock flag prohibits hints entirely:
a passive worker cannot guarantee a busy notification before arbitrary
scheduler work executes. The IA-32 V86 handler treats HLT only inside the
kernel's explicit APM CPU-idle BIOS invocation as an immediate wake, not an
actual hardware halt. Ordinary V86 HLT handling and the HAL scheduler idle
path are unchanged. These are bounded-frequency advisory calls rather than
scheduler idle callbacks or true firmware-controlled processor sleep. Real
firmware execution remains experimental; the option is disabled by default.
The diagnostics structure version is now 2 because its policy array grew.

## Firmware and battery reporting

The negotiated protocol version cannot exceed the version requested by NTAPM.
BIOS enable/engage failures leave battery polling and best-effort shutdown
available, but withhold optional sleep and timer policies until management
and event polling are ready. Requested policies remain configured across
firmware readiness changes and negotiated protocol downgrades.

By default the battery driver exposes the aggregate system battery, with
capacity in relative percentage units rather than fabricated absolute energy
values. With `EnumerateIndividualBatteries=1`, NTAPM queries the APM 1.2 battery
slot count and probes device IDs 8001h through 8008h as appropriate. It exposes
one stable PDO per discovered slot and no aggregate PDO, falling back to the
aggregate if any slot query fails, the count is outside 1–8, or individual
PDO allocation fails. Slot topology is fixed until the parent is removed and
re-enumerated; battery insertion/removal within existing slots changes tags,
not PDO identities. Relative capacity is not a physical energy measurement;
composite percentages may be imprecise when individual packs differ in size.
Explicit APM 1.2 battery-absent responses invalidate the current battery
identity until a new battery appears. Unknown or failed firmware readings
invalidate the sample without treating it as a physical removal. The tag
changes only on a known insertion or driver restart; a failed query does not
change it. Runtime estimates are reported only when the battery is discharging
and the caller asks about the present load. Voltage and charge/discharge rate
remain unknown because APM does not measure them.

Battery class notifications now wake independent synchronous waiters. Each
request rechecks its own tag or thresholds, keeps its original timeout, and
periodically polls (up to five seconds) if miniport notification is unavailable.
Status queries terminate on device removal or invalid tags; cancellation is
observed on the next recheck, rather than through an immediate cancel routine.

## Resume and clock reconciliation

The kernel pins a provider registration generation to each coordinated APM
sleep transition. If NTAPM is removed or restarted during the transition,
a replacement provider cannot receive callbacks from the earlier transition.
Device restoration remains the responsibility of the system power manager.

NTAPM also recognizes BIOS update-time and unsolicited resume notifications,
including critical resume. It requests a passive-level system clock resync
from the existing kernel RTC path, serialized with system power actions.
Busy requests are retried by the BIOS worker. A short window suppresses
the matching normal resume notification after a coordinated sleep, which
already resynchronizes the clock. Firmware policy and battery refreshes still
run on resume. This clock reconciliation does not perform a synthetic device
suspend/resume or guarantee restoration after autonomous firmware sleep.

## Firmware event error recovery

The V86 call result and the carry-set BIOS AH error are tracked separately.
Only GET EVENT with AH=80h is treated as an empty event queue. Other failures
withdraw advertised standby/suspend states immediately, without stopping
battery polling or best-effort power-off. Event polling continues once per
second and republishes live capabilities only after a successful event or a
confirmed empty queue. Sleep preparation also refuses a zero capability mask,
and event health is revalidated after each attempted BIOS sleep.

With `RecoverFirmwareManagement=1`, an existing connection may be
re-enabled or re-engaged after 30 eligible worker ticks following an explicit
BIOS disabled/disengaged error from any operation. A successful GET EVENT
cannot clear this latched management fault, and draining multiple events
in one tick cannot accelerate recovery. Recovery is deferred
during an outstanding BIOS sleep request or a coordinated device transition.
A V86 transport failure does not trigger either management writes or a
reconnect. An explicit disabled/disengaged error withdraws management
readiness; successful event polling alone does not prove it was re-enabled.
A successful management recovery command alone does not restore sleep
capabilities: the subsequent event poll must succeed.

### Connection loss

An explicit BIOS AH=03h from any connected firmware operation, including
battery, alarm and capability queries or switch writes, latches connection
loss at the call boundary. Further ordinary BIOS calls are suppressed even
within the same worker iteration. Normal BIOS requests are withheld, battery samples
become unknown without changing battery identities, and shutdown returns
not-connected so the kernel can use its fallback. By default a driver restart
is required. With `RecoverFirmwareConnection=1` NTAPM attempts a new
installation check and real-mode connect at 30-second polling intervals,
only outside a coordinated transition and after any BIOS sleep request
has completed. It never forcibly disconnects another connection to do so.

A successful connect negotiates the protocol again. Sleep and optional
firmware switch operations require a ready APM 1.2 connection; a downgrade
withdraws them and leaves existing battery PDO identities unchanged.
Numbered battery readings become unknown on pre-1.2 firmware. Sleep states
are not advertised until a subsequent valid event poll. Original timer and
ring switch snapshots are retained across reconnects; restoration is
best-effort and cannot be attempted while disconnected or under an older
protocol. Startup still handles boot-loader connection cleanup as before.

APM 1.0 uses the legacy FFFFh all-device identifier for Enable Power
Management; APM 1.1 and later use 0001h and the engage call. No APM 1.2
capability or switch operations are introduced on older firmware.

## Experimental OS-managed hibernation

APM has no native S4 image protocol. With `EnableLegacyHibernation=1`,
the NT power manager can advertise S4 when the kernel hibernation policy
allows it and the registered APM connection is healthy and management-ready.
This is independent of `EnableLegacySleep`. The existing kernel
`hiberfil.sys` image format and BIOS boot-loader resume path are used;
APM supplies final platform power-off (5307h, state 0003h), not suspend.

The hibernation action holds the same provider generation and system power
action reservation across preparation, image creation and power-off:

- Refuse a pending firmware sleep, query devices, hold BIOS polling, collect
  hibernation discard ranges and restore working devices before writing.
- Require the existing polled dump stack. The filesystem-mediated image
  writer is not used by this APM path because memory must remain stable.
  The current stack requires supported IDE I/O ports, 512-byte sectors and
  a compatible single-disk mapping. The existing IA-32 non-PAE,
  uniprocessor and kernel hibernation policy restrictions still apply.
- Flush an invalid header before starting, commit the complete image using
  the existing writer and only then lower devices and request BIOS power-off.
  If power-off returns, restore devices, invalidate and flush the image,
  release the provider's polling hold and return failure. No manual-off
  fallback is used on this experimental APM path.
- On image resume, restore system time and all device states, invalidate and
  flush the consumed image, then reacquire a fresh BIOS connection on the
  restored worker. A cold boot may have discarded the old connection; this
  resume path performs the normal boot-time connection cleanup. Sleep
  capabilities are withheld until event access is revalidated.

APM's resume timer capability bits apply to standby/suspend only; they do not
promise S4 wake or BIOS-initiated hibernation. It is experimental: the real image/boot/resume cycle
has to be verified on supported hardware before use with important work.
If the disk cannot flush an invalidated header after a failure, a stale
on-disk image may remain; do not attempt to resume it.

## Scheduled resume and platform wait-wake

With `EnableLegacySleep=1` and a nonzero `ResumeAlarmSeconds` (maximum
86400), NTAPM advertises RTC wake only for the APM 1.2 standby/suspend
states whose timer capability bit is present. The firmware worker queries
5311h before setting a one-shot alarm in RTC local time (BCD seconds,
minutes, hours, date and year). It refuses to overwrite an existing alarm,
verifies the newly set alarm and refuses the sleep transition if the
requested alarm cannot be armed. POWER_ACTION_DISABLE_WAKES suppresses
this OS-programmed alarm; it does not disable other firmware wake sources.
On resume or rollback, the driver disables only its matching alarm and
verifies that it is gone. Wake completion is deferred until after the
synchronous provider callback returns, and new wait-wake submissions are
suppressed while the firmware transition holds polling. A failed cleanup remains pending for retry;
firmware errors or connection loss can prevent cleanup.

The APM FDO accepts one cancellable IRP_MN_WAIT_WAKE for a supported
standby/suspend timer state. The cancel spin lock protects the request and
its generation; a replacement request cannot consume an earlier alarm's
completion. A successful coordinated resume at or past the armed deadline
completes a matching generation. A resume before the deadline is not
reported as a timer wake. Stop and capability withdrawal complete pending
requests with failure. APM cannot report the exact physical wake source,
so deadline-based completion is inferred, not proof of an RTC interrupt.
Battery PDOs and unrelated device stacks do not advertise wait-wake.
This is platform wait-wake, not a bridge from SetWaitableTimer(fResume)
or arbitrary NT device-specific wake requests.

## Experimental native PCI IDE dump stack

Set REG_DWORD `HiberNativeIdeDump=1` under
`HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Power` to include
PCI IDE native-mode controllers with enabled, valid I/O BARs. Compatibility
mode and ISA fallback remain available without this option. Native command
and control BARs are validated for I/O type, alignment, range and overlap;
the driver never sizes/reprograms BARs, enables disabled devices or changes
PCI mode. The mapped image test sectors must uniquely identify a disk
before any raw hibernation image writes are issued. SCSI, USB, MMIO IDE
and 4Kn remain unsupported by this polled writer.

### AHCI and NVMe leased DMA backends

The hibernation writer now contains bounded AHCI DMA EXT/FLUSH CACHE EXT
and NVMe NVM read/write/flush engines. Both use a provider-owned coherent
4 KiB DMA bounce page, single outstanding command, completion checks,
bounded polling and fail-closed error handling. NVMe tracks submission
tail, completion head, phase, queue ID and command ID. AHCI validates
the reserved port/slot, DMA address width and PRDBC.

`HiberDmaDump=1` under
`HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Power`
opts into querying the private `GUID_PO_HIBER_DMA_INTERFACE` from the
actual hibernation partition stack. The interface contract is defined in
`sdk/include/reactos/drivers/hibdump/hibdumpif.h`. A participating
storage driver must pin its exact physical disk/namespace and preallocate
the coherent DMA resources, grant exclusive idle hardware ownership at
DISPATCH_LEVEL, and retire or isolate outstanding DMA before relinquishing
the lease. The kernel verifies the mapped test patterns read-only after
acquiring the lease, then captures CPU state and writes the image. On
cold-boot image resume, the captured lease is abandoned without touching
stale hardware registers.

**Storage-stack integration:** the basic partition PDO now forwards only
the private DMA interface request to its exact underlying whole-disk stack
after checking live enumeration, 512-byte sectors and partition bounds.
The kernel uses an explicitly allocated PnP IRP with synchronous completion
and caller-owned lifetime. ClassPnP already forwards this request on an FDO.
StorPort now gates adapter-wide submissions (including flush, shutdown and
miniport IOCTL SRBs) while paused or drained. Timed pauses use seconds;
zero is an indefinite pause. A new pause replaces the prior deadline.
StorPortResume releases only the ordinary pause. Queued requests retain
per-LUN ordering and remain cancellable; other eligible LUNs can progress.

PortDrainAdapter provides a bounded PASSIVE_LEVEL drain and
PortTryDrainAdapter provides a nonblocking drain acquisition at IRQL <=
DISPATCH_LEVEL. Both close the gate before exclusive use; only
PortReleaseAdapterDrain relinquishes a successful drain. Outstanding
requests retain their accounting until DMA mappings are returned, and the
drain also waits for active miniport submission callbacks. A timed-out
drain relinquishes its own hold without clearing an ordinary pause.
An ordinary pause alone is not evidence that the adapter is idle.
PnP stop closes admission, cancels waiting requests and bounds its wait
for in-flight work; resources must not be freed on a failed drain.

**Activation status:** adapter pause and software request drain are now
implemented, but neither establishes hardware-level controller ownership
or disables controller interrupts/DMA by itself. This branch has no
native NVMe miniport. The command
engines and kernel-side lease consumer are implemented, but no production
AHCI or NVMe provider is registered yet. The policy therefore does not
make these controllers usable for hibernation on this branch by itself.
The kernel never blindly probes or resets live AHCI/NVMe controllers.
An unsupported provider fails closed for APM hibernation. The existing
IDE backend remains available independently.

## Validation on legacy hardware

Use a test system with a supported APM BIOS and no active ACPI driver. Save
open work before testing sleep.

1. With all options disabled, check battery reporting and normal shutdown.
2. Enable the timer option and check BIOS timer-based request behavior.
   Confirm that user-initiated power events are still handled by NTAPM.
3. With experimental sleep enabled, exercise standby and suspend, including
   application vetoes. Confirm device restoration and battery polling after
   resume, and that timer-based requests remain disabled.
4. Stop/restart the driver on a test system where PnP permits it. Verify that
   the original timer setting is restored on stop and re-applied on start.
5. Test a BIOS without timer-request support: the failure must not disable
   battery reporting or automatic power-off.

6. Enable individual enumeration on an APM 1.2 multi-battery test machine.
   Verify stable distinct instance IDs, no duplicate aggregate device, and
   independent tag changes when packs are inserted or removed. Verify fallback
   on firmware that rejects numbered queries.
7. Start simultaneous battery-tag/status waits and remove a battery or stop
   the driver; verify that waiters complete correctly and the driver can unload.
8. On hardware with resume-on-ring capability, opt in to firmware ring wake;
   verify the setting, resume behavior and restoration after stopping NTAPM.
   Test a BIOS without the capability and confirm no switch write is attempted.

9. Exercise normal resume, unsolicited resume and BIOS update-time events.
   Check the system clock against the RTC and verify that no extra device
   power transition is fabricated. Test a pending sleep request across driver
   stop/restart; callbacks must not reach the replacement provider.

10. Inject GET EVENT failures, transport errors, and the normal AH=80h empty
    queue response. Verify sleep capabilities are withdrawn on errors and
    restored on a valid poll, including after a BIOS sleep failure.
11. With recovery enabled, inject persistent AH=01h or AH=0Ah responses.
    Verify the retry interval, no writes during a pending sleep request,
    and no automatic reconnect on AH=03h or a V86 transport failure.

12. Inject AH=03h during event polling or a failed sleep attempt. Verify no
    normal BIOS calls follow until a fresh connection succeeds. With
    recovery disabled, restart the driver; with recovery enabled, verify
    bounded retries and a fresh negotiation without a forced disconnect.
    Test a competing connection and negotiated downgrade to APM 1.0,
    ensuring battery tags remain stable and sleep capabilities remain absent.

13. On supported non-PAE uniprocessor IA-32 hardware with legacy IDE and
    an appropriate hibernation-file mapping, enable OS hibernation and
    `EnableLegacyHibernation`. Verify S4 is reported independently of S1/S2.
    Save test data, hibernate, cold boot through the resume loader and verify
    the restored kernel, devices, clock, connection and battery polling.
14. Inject device veto, dump-stack initialization failure, incomplete
    image, BIOS power-off failure, and BIOS reconnect failure on resume.
    Verify no premature power-off, all device rollback attempts, image
    invalidation and polling release.

15. Configure a 60-second alarm, exercise both supported sleep states,
    test early wake, foreign alarms, failed readback, failed cleanup, wait-wake
    cancellation and replacement IRPs, and POWER_ACTION_DISABLE_WAKES.
16. Enable native IDE dump on a test controller with assigned I/O BARs.
    Exercise compatibility/native mixed mode, invalid/overlapping BARs and
    ambiguous disk signatures. Verify write/flush and cold-boot resume
    only after unique mapping validation.

17. Use a mock or participating storage provider to verify leased AHCI
    and NVMe command submission, timeout/error handling, test-pattern mismatch
    rejection and lease release on failures. Verify that unsupported
    controllers are not reset or programmed. Real DMA/hibernation validation
    requires a driver implementing the storage-provider contract.

18. Inject AH=03h into the battery, switch, alarm and capabilities paths.
    Verify no additional connected BIOS operations are issued, including
    within a multi-battery refresh or switch readback, and that the next
    worker observation withdraws capabilities and invalidates readings.
19. Inject AH=01h or AH=0Ah into management setup or an ordinary BIOS
    operation while GET EVENT remains successful. Verify management is
    withheld until bounded opt-in recovery and a new valid event poll.
    Verify no recovery while a coordinated transition or request is pending,
    and no retries merely because of transport errors without a latched BIOS
    error. Verify requested policy survives a reconnect/downgrade.

20. Open `apmutils.cpl` on a supported IA-32 installation. Verify absent
    values show the compatibility master default and disabled opt-ins, and
    that invalid types/values are normalized. On an account without write
    access or a system without NTAPM installed, verify controls are read-only.
21. Change advanced options and Cancel; verify the registry is unchanged.
    Apply selected options, reopen the applet, and verify exact DWORD
    values including alarm limits. Verify an intercepted write failure
    restores earlier changed values and that an external edit is reported.
22. Disable the master and restart: the BIOS connection, PDO creation and
    power provider must be skipped. Re-enable and restart: the earlier
    opt-ins must be restored without automatically enabling unsupported
    sleep states. Verify ACPI and SMP restrictions are unchanged.

23. Open the live status view before and after a successful APM start,
    then after connection loss and a successful reconnect. Compare the
    displayed negotiated version and capabilities with the worker logs.
    Change a saved policy without restarting; the live snapshot must not
    report that change as active. Verify a disabled master still reports
    inactive status on supported hardware.
24. Exercise zero-length and undersized output, nonzero input, unknown
    IOCTL, stop/surprise removal and concurrent status queries. Confirm no
    uninitialized bytes or BIOS operations are exposed and stopped or
    removed devices reject the request.

25. Enable CPU idle hints on non-slow-clock APM firmware. Verify no call
    on busy samples or during transitions, immediate CPU Busy pairing,
    disable-on-error, and no hints on firmware advertising clock slowdown.
    Confirm ordinary HAL idle behavior remains unchanged.
26. Query the DMA interface on a basic partition with valid geometry and on
    unsupported, removed, non-512-byte or out-of-bounds partitions. Verify
    only the valid request reaches the matching disk. Test pending PnP
    query completion and FDO queue saturation across different LUNs.
    Confirm the absence of an actual provider still fails closed.

Actual BIOS suspend/resume, timer operation and multi-battery enumeration remain
firmware-dependent and require hardware validation. The registry options do not enable APM under
ACPI or on multiprocessor systems.
