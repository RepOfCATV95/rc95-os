# RC95LDR native video initialization

RC95LDR owns its video path. The native implementation does not call
FreeLoader video routines, FreeLoader machine tables, or FreeLoader display
mode parsers.

## Shared renderer and policy

`bgfx` is the firmware-independent framebuffer renderer. Firmware adapters
populate `RC95LDR_BGFX_PLATFORM`; `Rc95LdrBgfxInitialize` applies the common
mode policy and validates the framebuffer before it can be rendered.

The preferred graphics mode is **1024x768**. The shared firmware-menu policy
uses that mode when available; otherwise it accepts a sane desktop mode from
640x400 through 4096x2160, with a supported pixel format and a conventional
aspect ratio, preferring the largest pixel area. The framebuffer contract
carries the physical pixel format, byte size, visible dimensions, and
pixels-per-scanline.

`graphicsmodedisabled` is a graphics policy for both firmware paths:

- BIOS with the option enabled switches to 80x50 text (720x400) and uses the
  native text UI.
- UEFI uses firmware text output without requesting a GOP mode.
- UEFI application consoles accept the same policy through
  `Rc95LdrUefiSetAppConsoleGraphicsPolicy` before their first write.
  The launcher must explicitly propagate the selected BCD value to this API.
- Normal BIOS text screens are cleared with attribute 0x07 (black background).
  `Rc95LdrBiosShowErrorScreen` clears error screens with attribute 0x4F
  (white foreground, red background).
- The framebuffer renderer uses black for ordinary screens and red for its
  error-screen renderer, including unsupported-loader and boot-failure text.

The firmware-menu adapter exports the selected OS-loader's decoded BCD
Boolean through `RC95LDR_FIRMWARE_MENU_OPS.GraphicsModeDisabledOutput`.
Connect that output to `RC95LDR_BIOS_STARTUP.GraphicsModeDisabled` so the BIOS
startup stage applies the policy for the entry actually chosen by the user,
not merely the initially highlighted entry.

## Firmware adapters

### BIOS

`bios/video.c` uses the RC95LDR-owned INT 10h gateway. It queries the VBE 2.0
controller block, validates the far pointer to the terminated mode list, and
queries each listed mode's information block. It accepts VBE 2.x legacy pitch/mask fields and prefers VBE 3.0 linear
pitch/mask fields when present. Supported linear-framebuffer formats are
RGB565 and 32-bit RGB/BGR layouts, with validated dimensions, pitch, and
physical range. Invalid or unterminated mode lists are rejected. The shared selector prefers 1024x768 and can select a
suitable alternate VBE resolution; mode changes use the selected VBE mode ID
with the linear-framebuffer flag. Framebuffers are exposed through the
identity-mapped physical address contract of the native BIOS stage. Text
fallback is provided by the native INT 10h text-mode adapter; 80x50 is selected
by loading the VGA 8x8 font after setting mode 3.

### UEFI

`uefi/uefivideo.c` locates the Graphics Output Protocol, enumerates available
modes, and exposes supported RGBX8888, BGRX8888, or exact RGB565 framebuffer
formats. The shared firmware-menu policy prefers 1024x768 and can fall back
to a suitable native GOP resolution. Keyboard input is read from the UEFI
Simple Text Input protocol.

## Tests

The host-side `rc95ldr_bgfx_tests` exercise the BIOS text override, UEFI
graphics-mode policy, framebuffer validation, and red error rendering. The
BIOS service tests also cover VBE controller-list enumeration, malformed
far pointers, unterminated lists, and switching between 1024x768 RGB565 and
800x600 32-bit modes. VBE 3.0 linear pitch and pixel-mask decoding is tested
alongside the VBE 2.0 legacy-field path.
`rc95ldr_firmware_menu_tests` exercise preferred 1024x768 selection,
native-resolution fallback, and text fallback. `rc95ldr_uefi_video_tests`
exercise GOP pixel-format recognition, mode enumeration, framebuffer mapping,
and invalid-mode rejection.

The BIOS VBE adapter enumerates the VBE 2.0 controller mode list and supports
alternate-resolution switching. Legacy VBE implementations that do not expose
a valid VBE 2.0 mode list continue to use the text fallback; VBE 1.x controller support and runtime validation under multiple physical
BIOS implementations remain follow-up work.

## Live framebuffer query and kernel handoff

RC95LDR's direct WIM startup shows a BGFX progress screen before reading
the boot archive. WINLOAD initializes its own presentation before kernel
loading and queries the currently active firmware graphics surface again
before native loader-block preparation. If no usable surface exists,
an explicit optional activation callback selects a supported firmware mode.
It does not depend on whether the menu selected the mode or bootres.dll is
available. No mode switch or framebuffer write is performed by the
acquisition callback itself.

- BIOS invokes INT 10h VBE function 4F03h (current mode), checks the linear
  framebuffer flag, and uses 4F01h (mode information) for dimensions, physical
  base and direct-color masks. 4F06h/BL=01h supplies actual scanline length when
  supported; otherwise the mode-info pitch is used (RC95LDR never programs
  a custom logical scanline). Text, banked, invalid or out-of-range surfaces
  are rejected.
- UEFI prefers the GOP on the console-out handle, falling back to protocol
  discovery, and snapshots its active `Mode`/`Info`, including the
  firmware-provided physical base, aperture size and pixels per scanline.
  RGBX8888, BGRX8888, exact RGB565 and explicit canonical 32-bit bitmasks
  are supported. BLT-only, unknown layout and malformed apertures are rejected.
  GOP is never invoked after firmware handoff.

Both paths pass validated metadata to the existing ARC boot-display inventory;
NTOSKRNL maps that physical resource rather than calling firmware. A mode
change or failed re-query stops the loader animation instead of using its old
surface. BCD `graphicsmodedisabled` still prevents WINLOAD framebuffer access.
The native AMD64 BIOS VGA/trace path remains available when no linear framebuffer is handed off.



## EDID and final screen ownership

While firmware services are live, BIOS uses VBE/DDC INT 10h AX=4F15h:
BL=0 requests DDC capabilities for controller 0, BL=1 reads EDID block 0
into the checked low-memory scratch buffer. This works independently of the
VBE 2.x or 3.x mode-info layout. UEFI tries EDID Active, then EDID Discovered,
on the handle owning the selected GOP (including a GOP-handle enumeration
fallback). Missing, unsupported or invalid EDID never prevents graphics boot.

The transport is an optional RC95-specific suffix following the existing
44-byte ARC framebuffer data: four-byte signature RCED, version byte 1, three
zero reserved bytes and one 128-byte EDID base block. Both the EDID fixed
header and checksum are checked before adding the suffix and again by BGK
and repfb. The original resource header and geometry remain unchanged, and
legacy records without EDID remain valid. Only the base block is carried;
extension blocks and multiple monitor topology are not represented yet.
BGK copies the bytes into its transient surface and repfb copies them from
the same ARC resource or hardware-description registry snapshot, publishing
a monitor descriptor through VideoPort when the base block is valid.

The native loader resolves the kernel's bootvid.dll import to LFBBVID.DLL
on UEFI and on BIOS with an active VBE linear framebuffer. BIOS text/VGA
continues to load BOOTVID.DLL. Changing a live VBE mode to planar VGA would
invalidate the aperture subsequently used by repfb, so graphical BIOS
keeps the linear backend under the bootvid import name. Both linear
boot-video and BGFX use the same conservative UC mapping policy when INBV
is installed. LFBBVID supports RGB565 and both canonical 32-bit byte orders.

At the end of executive phase one, before launching SMSS, BGFX stops accepting
text, cancels and drains animation work, fills the entire visible surface
black and drops its mapping. A validated, privileged NtDisplayMessage call
instead selects the existing INBV AUTOCHK presentation, once, and sends the
text to the boot-video console. AUTOCHK uses that service explicitly.
NtDrawText remains the BGFX text path while graphics is active. VideoPort
ownership loss is serialized against passive-level BGFX transitions and
cleans up the boot console before Win32k takes the screen. Neither BGFX nor
NtDisplayMessage reacquires a display already handed to the graphics stack.
