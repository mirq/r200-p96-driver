# Hardware and bus facts

Everything here was measured on the target machine. Re-measure after any
hardware or firmware change.

## Machine (2026-11-21)

| Item | Value |
|---|---|
| Computer | Amiga 4000, TF4060 (68060 @ 50 MHz) |
| PCI bridge | Firebird A4000 (Prometheus clone), FireStorm firmware |
| Card | Radeon HD 5450, PCI `1002:68F9` rev 0, subsystem `174B:E199` (Sapphire) |
| Card bus | PCIe GPU behind a PLX PEX8112 (`10B5:8112`) on the card, GPU on bus 1 |
| VBIOS | "AMD HD5450 128MX16 2G", ATOMBIOSBK-ATI VER012.020.000.062, 58,880 bytes, checksum ok |
| Monitor | VGA (LG Flatron), phone camera pointed at it |

## Address map with prometheus.library 4.7

CPU address = `0x40000000` + PCI memory address.

| Device | BAR | PCI | CPU | Size |
|---|---|---|---|---|
| Radeon | BAR0 framebuffer (64-bit pref) | `0x00000000` | `0x40000000` | 256 MB, all usable |
| Radeon | BAR2 registers (64-bit) | `0x10000000` | `0x50000000` | 128 KB |
| Radeon | ROM (decode on) | `0x10020000` | `0x50020000` | 128 KB |
| Radeon | BAR4 I/O | `0x1000` | `0x5FE01000` | 256 bytes (unused) |
| PEX8112 | BAR0 own registers (64-bit) | `0x10110000` | `0x50110000` | 64 KB |
| PEX8112 | windows | pref `0x0-0x0FFFFFFF`, mem `0x10000000-0x100FFFFF`, I/O `0x1000-0x1FFF` | | |
| RTL8139 | I/O, mem | `0x2000`, `0x10100000` | | |
| SB Live | I/O | `0x2100` | | |
| `1057:480B` | mem | `0x10101000`, `0x10102000`, `0x10140000` | | |

### prometheus.library 4.6 → 4.7

4.6 (read with `egprobe`): the PEX8112's own BAR0 stayed at PCI 0 (it was never
sized), i.e. under the framebuffer, and the RTL8139 (I/O `0x1100`, memory
`0x10040000`), the SB Live (I/O `0x1200`) and the `1057` card were placed
inside the bridge's 1 MB memory / 4 KB I/O windows. 4.7 sizes bridge BARs like
any bus-0 request and aligns the start and end of every bus behind a bridge to
the window granularity. Checked with `egprobe` after a reboot, loaded through
`Assign LIBS: PI0:evg/Libs SYS:Libs`.

## Cold state (every boot)

`CONFIG_MEMSIZE` 0, CRTC0/1 control `0x00400110` (master enable off),
`BUS_CNTL` 0, `ROM_CNTL` `0x11030300`. The ROM is readable through the ROM BAR
without the disabled-ROM sequence.

## AtomBIOS port (2026-11-21)

`egpost DRYRUN` runs ASIC_Init against a zeroed register shadow with virtual
time (1 ms per read). 68060 and x86 host (`make test`): result -22 (the
shadow never reports memory ready, so the 5 s loop guard fires), **6138
accesses, CRC `2d00fd4a` on both**. The interpreter reads the BIOS byte-wise
and keeps the parameter space little-endian, so this was expected; it is now
measured.

## POST (egpost, 2026-11-21)

ASIC_Init on the 68060: 134 ms. `CONFIG_MEMSIZE` 2048 MB, 2 x 32-bit
channels (`MC_ARB_RAMCFG` `0x000012a5`). Memory controller as Linux
`evergreen_mc_program`: VRAM at GPU 0 (`MC_VM_FB_LOCATION` `0x007f0000`), HDP
non-surface aperture from 0, VGA aperture and renderer off. Pattern tests
through the aperture clean at 0, 1 MB, 128 MB and 256 MB - 64 KB; 1 MB write
plus read-back 794 ms. The GPU warms from 29 C (cold) to ~60 C within minutes
of POST (idle, default clocks) and stays there.

## Display (egmode, 2026-11-21)

Object table: HDMI (connector `0x310c`, UNIPHY1 link B, HPD1, DDC id `0x93`),
DVI-D (`0x3104`, UNIPHY link A, HPD4, DDC `0x91`), VGA (`0x3105`, DAC1, DDC
`0x90`). FirmwareInfo 2.1: reference 27 MHz, PLL out 600-1200 MHz, display
engine clock 600 MHz, max pixel clock 400 MHz. DDC by GPIO bit-bang reads the
LG monitor's EDID (`GSM` `0x4366`, preferred 1024x768 at 94.5 MHz).

| Mode | Format | PLL (fb.frac/ref/post) | Pixel clock | Frame rate measured / expected |
|---|---|---|---|---|
| 640x480 | 8, 16, 32-bit | 69.0/2/37 | 25.170 MHz | 59.98 / 59.94 Hz |
| 1024x768 | 16-bit | 53.0/2/11 | 65.040 MHz | 60.07 / 60.00 Hz |
| 1280x1024 | 32-bit | 88.0/2/11 | 108.000 MHz | 60.01 / 60.02 Hz |

All photographed on the VGA monitor: colour bars in the right order and
an 8-step grey ramp, written by the 68k as **native big-endian** pixels
(`A8R8G8B8` longs, `R5G6B5` words) with `GRPH_SWAP_CONTROL` 8IN32 / 8IN16.
The phone camera's HDR mode lifts blacks to grey and flattens smooth
gradients: use stepped patterns for photo checks.

DVI/HDMI: transmitters initialised (UNIPHYTransmitterControl INIT) without
errors; nothing attached, so HPD senses no and DDC gets no answer.
`egmode OUT=DVI` / `OUT=HDMI` at 640x480x32: AdjustDisplayPll asks for 50.34
MHz from the PLL for the digital encoders (twice the pixel clock, as on
Linux), DIGxEncoderControl and UNIPHYTransmitterControl run without errors,
the CRTC runs at 59.98 Hz. **Picture not yet seen: needs a DVI/HDMI display
(test with the user).**

## Command processor (egcp, 2026-11-21)

Ring test, IB test, EOP fence, 20000 packets with 315 fences through the
wrapping 64 KB ring in 167 ms. GPU init: no disabled render backends, SIMD
disable mask `0xfffc` (2 SIMDs).

## Picasso96 (2026-11-21)

`Prometheus.card` 7.604 + `Evergreen.chip` loaded through `eg-load` after a
cold boot: POST, VGA picked by DDC, 640x480 startup bars, acceleration and
hardware cursor on, 250 MB for Picasso96.

| Depth | p96screen checks | fill256 | copy256 | complete4096 | scatterfill4096 |
|---|---|---|---|---|---|
| 8-bit | 222 / 0 | 12 | 15 | 49 | 38 |
| 16-bit | 218 / 0 | 9 | 11 | 50 | 33 |
| 32-bit | 218 / 0 | 8 | 11 | 49 | 34 |

(ticks of 1/50 s, 4096 or 256 operations; text and templates are drawn by
rtg.library in software.) Each small operation costs ~86 us: the per-draw
state (vertex resource, draw packet, vertices) goes over a 6 MB/s bus.

- The rtg.library minterm arrives in the low nibble: ROP3 = nibble x 0x11
  (the high nibble gave ROP 0, every copy black).
- rtg.library's software routines may call FillRect and then write pixels
  at once: while one runs, engine operations complete before returning.
- Workbench on the card at 1024x768 in 8, 16 and 32-bit (32-bit modes are
  "24" in the mode list), Shell listings scrolled, drawers: screenshots and
  photos agree; blue title bars, no colour casts; the hardware pointer shows.
- Early DMA arena: `egdma` before the monitor loads gets CPU `0x4FE00000`
  (top 2 MB of the window), the monitor load keeps it, Picasso96 tests pass
  with it in place.

Text (BlitTemplate) stays in rtg.library's software routine on purpose: an
8-character call costs ~240 us in software; on the engine it would need the
glyph mask uploaded (CPU writes through the same 6 MB/s window) plus two
operations of ~86 us each (background fill, masked blend), about the same.
Worth revisiting only if the per-operation cost drops (e.g. batching several
operations per kick).

## Stale reads after engine writes (2026-11-21)

8-bit p96screen reference tests occasionally (2-3 runs in 10) read one pixel
with its previous value (always at x >= 256, background or foreground
missing), at any timing: making every engine operation synchronous
(`SYNC=YES`) did not remove it, nor did reading other VRAM before the
comparison (bridge read-ahead). Flushing the GPU's host data path after
every fence (`HDP_MEM_COHERENCY_FLUSH_CNTL`; `HDP_FLUSH_INVALIDATE_CACHE` is
set, so it also invalidates its read cache) brought it to 1 failure in ~52
runs, that one the first run after a boot. 16 and 32-bit never showed it.
Rule for 3D clients: after waiting for a fence, the driver has flushed the
HDP; anything else that reads engine output with the CPU must write
`HDP_MEM_COHERENCY_FLUSH_CNTL` first.

## Soak (2026-11-21, release build)

Three reboots in a row, each: driver loaded through `eg-load`, p96screen
test suite at 8 (twice), 16 and 32-bit, the 3D demo: every run passed
(222/222/218/218 checks, 52/52 texels).

## Full boot sequence step by step (Gate 7, 2026-11-21)

From the minimal boot (SetPatch, Mount, A314), with `LIBS:` assigned to
`PI0:evg/Libs` first in place of an install, every line of the saved
`S:startup-sequence.bak` and `S:User-Startup` run in order from the agent
(`LoadMonDrvs` = the Evergreen monitor; A314shd already running; console
patches left out):

- Before the monitor: `Copy tone3s.raw AUDIO:B/16/C/1/F/22050/T/SIGNED`
  (AHI unit 0 = CA0106 16-bit stereo, mode `0x00CA0002`) takes 3 s longer
  than other commands, i.e. the 3 s sample plays; `egdma` gets the early
  arena at CPU `0x4FE00000`.
- The monitor loads; IPrefs moves the Workbench onto the card (1024x768x8,
  user prefs, backdrop picture); `rtgpresent` returns 0.
- `Execute S:Network-Startup`: Roadshow brings up `openpci_8139.device`
  (MAC `00:0E:2E:B8:C9:FD`, link up, 2 packets sent, nothing received, no
  DHCP answer, as with g72).
- After LoadWB: the same sound copy plays again (3 s), `egdma` still gets
  arena memory.

Window moves (Gate 6): the System drawer dragged by its title bar across
icons and the backdrop picture, twice: the window content is pixel-identical
at all three positions (screenshots), the uncovered desktop is restored
(only the double-clicked icon is now drawn selected), the photo agrees.

800x600x32 (Gate 3): bars and grey steps photographed, 60.33 Hz (60.32
expected).

Installer: `Execute Install TARGET=RAM:t/inst/` from the unpacked zip, run
twice: versions 4.7 / 7.604 / 1.0 installed, the second run keeps
`.previous` copies of all three. The real install into `SYS:` is left to the
user.

## VGA photo matrix (Gate 3, complete 2026-11-21)

`egmode` bars + grey steps, photographed, measured refresh:

| | 8-bit | 16-bit | 32-bit |
|---|---|---|---|
| 640x480 | 59.98 Hz | 59.98 Hz | 59.98 Hz |
| 800x600 | 60.37 Hz | 60.33 Hz | 60.33 Hz |
| 1024x768 | Workbench | 60.0x Hz | 60.09 Hz |
| 1280x1024 | 60.07 Hz | 60.03 Hz | 60.0x Hz |

All pictures right. egmode draws at VRAM offset 0, where Picasso96 keeps the
front screen: run it without a Workbench, or the Workbench title-bar clock
redraws into the test picture (a strip at the top).

## Planar and template acceleration (2026-11-21)

Compared with Radeon9200.chip: the same Picasso96 hooks, but templates,
patterns, lines and planar blits were all software here. HippoPlayer's
scope windows are planar bitmaps blitted onto the screen every frame
(`BlitPlanar2Chunky` / `BlitPlanar2Direct`). Now both planar hooks and
`BlitTemplate` go through a 1-bit texture expanded by a pixel shader
(docs/04-endianness.md). `p2ctest` (from Radeon9200) 330x64 through a
window, ms per blit, software -> engine:

| Data planes | 8-bit screen | 16-bit screen |
|---|---|---|
| 1 | 18.4 -> 3.6 | 23.4 -> 3.2 |
| 2 | 20.1 -> 6.6 | 25.3 -> 9.7 |
| 3 | 21.6 -> 9.5 | software (7 passes do not pay) |
| 5 | 24.9 -> 15.4 | software |
| 8 | 17.8 (software) | software |

Plane rows are copied from Chip RAM to a 64 KB Fast RAM buffer once per
blit (byte reads from Chip RAM cost ~1/3 of the time). An engine operation
has a fixed cost of ~260 us (ring and stream writes over the bus, syncs),
so templates go to the engine only from 384 pixels (JAM2) / 1024 pixels
(JAM1, COMPLEMENT): 64x8 JAM2 430 -> 270 us; short text stays in
rtg.library (~60-240 us). ToolTypes `PLANAR=NO`, `TEXT=NO` turn them off.
`BlitPattern` and `DrawLine` remain software.

One boot hung before the A314 daemon started (before any driver code ran);
a power cycle through the smart socket recovered it.
