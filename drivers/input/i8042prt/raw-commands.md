# Deferred PS/2 device commands

I8042PRT serializes both children through the shared controller packet
engine. Raw kernel requests use the existing
`IOCTL_INTERNAL_I8042_KEYBOARD_WRITE_BUFFER` and
`IOCTL_INTERNAL_I8042_MOUSE_WRITE_BUFFER` (METHOD_NEITHER). Each request
contains up to 16 bytes of framed commands (including parameters) in
`Parameters.DeviceIoControl.Type3InputBuffer`. The driver copies the
input before returning pending. The entire sequence is validated before
transmission and executed with exclusive shared packet-engine ownership.
Each command is acknowledged and its reply consumed before the next. A
sequence is limited to five seconds after dispatch; cancellation stops at
a command boundary. A failure does not undo earlier acknowledged commands.

For RC95-OS, raw requests may optionally set
`Parameters.DeviceIoControl.OutputBufferLength` and `Irp->UserBuffer`
to receive the actual device reply bytes, excluding command ACKs. This
is a kernel-only RC95 extension, not a claim about the Windows WDK
write-buffer ABI. Submit requests with output at IRQL <= APC_LEVEL;
the driver pins/maps the output until final completion. A zero output
length retains write-only behavior (responses are still consumed).
An undersized output buffer fails before command dispatch.
Replies from multiple commands are concatenated, up to 64 bytes, in wire
order. Successful output requests report the reply length in
`IoStatus.Information`. Older AT keyboards can return zero ID bytes.

| Device | Command | Wire reply (after ACK unless specified) |
| --- | --- | --- |
| Keyboard | ED, F3 | ACK per byte (LED/typematic parameter) |
| Keyboard | F0 00 | Scan-set byte (possibly controller-translated) |
| Keyboard | F0 nn | ACK per byte (parser-compatible set only) |
| Keyboard | EE | EE echo without ACK |
| Keyboard | F2 | AB/AC-prefixed ID, or no ID on older keyboards |
| Keyboard | F4, F5, F6 | ACK |
| Keyboard | FF | AA BAT; diagnostic failure fails the request |
| Mouse | E6, E7, EA, EC, EE, F0, F4, F5, F6 | ACK (scaling, mode, reporting or defaults) |
| Mouse | E8, F3 | ACK per byte (resolution/sample-rate parameter) |
| Mouse | E9 | Three status bytes |
| Mouse | F2 | One device ID byte |
| Mouse | FF | AA BAT and device ID |
| Mouse | EB | Three or four movement bytes in remote mode |
| Mouse in wrap mode | single byte other than EC or FF | Exact echo without ACK |

A raw reset applies the device defaults rather than replaying the old
settings. The device ID determines the supported three/four-byte mouse
packet decoder. Unframed FE retransmission outside mouse wrap mode and keyboard scan-set-3
programming remain unsupported because replies cannot be framed reliably
or the class scan-code decoder would be invalidated.

## Controller operations

On the keyboard stack, `IOCTL_INTERNAL_I8042_CONTROLLER_WRITE_BUFFER`
accepts 20 (read the cached controller command byte) or 60 followed by
the new command byte. Only the system flag (bit 2) may change. This
avoids changing live interrupt, clock, and translation settings behind
the two input stacks. No arbitrary controller-port writes are allowed.
The optional RC95 reply buffer returns the cached byte for command 20.

## PnP and power

Ordinary suspend and power transitions retain deferred commands and
restore acknowledged configuration before executing them. PnP stop
instead completes queued/active requests with DEVICE_NOT_READY, stops
internal polling and disconnects the affected interrupt. Restart
reconnects and replays the saved configuration. Surprise removal avoids
hardware access; final removal drains outstanding work and frees
resources.

## Automatic remote reporting

An acknowledged F0 selects remote mode. If reporting is enabled (F4),
the shared timer schedules internal EB reads using the acknowledged
sample rate (100 Hz if unknown, subject to system timer resolution).
F5 pauses automatic polling; F4 resumes it. EA, wrap mode, removal,
a pending power transition, or a suspended mouse stops new polls.
Resume configuration replay and eligible queued keyboard/mouse IRPs
take priority over internal polls. No synthetic IRP is allocated for
polling, and only one transaction can own the controller at a time.

A timed-out automatic read has a 250 ms transaction deadline, a 50 ms
quiet interval for late report data and bounded retry backoff (100 ms
to 1 s). The shared scheduler also supports explicit EB requests.
Only complete, valid movement reports reach the mouse parser and idle
automatic reports do not produce redundant class input. The driver
does not automatically poll a mode whose power replay failed; a fresh
mode/status command can confirm it.
