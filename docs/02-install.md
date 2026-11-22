# Installing and using Evergreen.chip

## Requirements

- Amiga with a Prometheus or Firebird PCI bridge, 68020 or better.
- Picasso96 (rtg.library 40+), its `Prometheus` monitor file in
  `DEVS:Monitors`.
- A Radeon HD 5450 PCI card (any Cedar board: PCI `1002:68E0-68FF`).

## Installing

From the unpacked archive:

```
Execute Install                  ; installs to SYS:
Execute Install TARGET=RAM:t/    ; trial run into another directory (must exist)
```

Install copies `Libs/prometheus.library` (4.7),
`Libs/Picasso96/Prometheus.card` (7.604) and
`Libs/Picasso96/Evergreen.chip`, keeping the files it replaces as
`.previous`. It never changes your startup files; a minimal startup needs,
after the `Mount` line:

```
C:LoadMonDrvs        ; or: DEVS:Monitors/Prometheus
C:IPrefs
C:LoadWB
EndCLI >NIL:
```

Then pick a mode in `Prefs/ScreenMode` (the board's modes are `0x50xxxxxx`,
named by your Picasso96 settings file).

prometheus.library configures the PCI bus when it is first opened. 4.7 is
required: 4.6 leaves the card's PCIe bridge register BAR at PCI address 0,
under the framebuffer, and the driver refuses to start then.

## Trying it without installing

From a Shell right after a reboot (before anything opened
prometheus.library):

```
Execute <archive>/eg-load
```

It assigns `LIBS:` to the archive first (gone after a reboot) and starts the
monitor file. `C/wbmode <width> <height> <depth>` puts the Workbench on a
mode for this session only (32-bit modes are listed as depth 24); close all
Shell windows so the Workbench can move.

## ToolTypes (monitor icon)

| ToolType | Default | Effect |
|---|---|---|
| `BOARDTYPE=Prometheus` | | required by Picasso96 |
| `OUTPUT=AUTO\|VGA\|DVI\|HDMI` | AUTO | AUTO: VGA if a monitor answers on its DDC lines, else a plugged DVI, else HDMI |
| `MAXCLOCK=<MHz>` | 230 | highest pixel clock offered |
| `VRAMSIZE=<MB>` | 250 | limit the VRAM given to Picasso96 |
| `PCFORMATS=YES` | no | little-endian pixel formats (R5G6B5PC, R5G5B5PC, B8G8R8A8) instead of the native big-endian ones |
| `ACCEL=NO` | on | no engine acceleration |
| `SMALLFILL=<bytes>` | 0 | fills smaller than this stay in software |
| `PLANAR=NO` | on | planar-to-chunky blits stay in software |
| `TEXT=NO` | on | template (text) blits stay in software |
| `SYNC=YES` | no | every engine operation completes before returning (diagnostics) |
| `RESERVEVRAM=<MB>` | 0 | VRAM kept from Picasso96 for a 3D driver |
| `HWSPRITE=NO` | on | software mouse pointer (Prometheus.card ToolType) |
| `DMASIZE=<KB>` | | Prometheus.card: DMA memory for other PCI cards |

## Tools (`C/` in the archive)

| Tool | Purpose |
|---|---|
| `egprobe` | read-only PCI survey (all boards, BARs, windows) |
| `egrom <file>` | dump and check the VBIOS, parse it with the AtomBIOS interpreter |
| `egpost [DRYRUN]` | POST, memory controller, VRAM test; `DRYRUN` prints the interpreter trace checksum |
| `egmode` | connectors, EDID, set a mode with test bars, measured refresh |
| `egcp` | command processor: ring, indirect buffer, fences, stress |
| `eg2d` | 2D on the 3D engine with readback checks (the big-endian gate) |
| `egdma` | allocate DMA memory through prometheus.library and check it |
| `eg3ddemo` | 3D hand-off API: textured triangles through an indirect buffer |
| `p96screen <depth> <s> [test\|ref]` | Picasso96 screen; `test` runs all acceleration checks |
| `rtgpresent` | return code 5 if the Workbench is not on an RTG screen |
| `wbmode <w> <h> <d> \| LIST` | Workbench mode into `ENV:` only |

The hardware tools re-initialise the engine: run them without the monitor
loaded (or reboot afterwards).

## Recovery

- The driver changes nothing on disk. If a mode does not display, the
  previous `.previous` files restore the old setup; booting without the
  `LoadMonDrvs` line (boot menu, or another partition) gives the native
  Workbench back.
- A hung engine switches the driver to software drawing by itself (bounded
  waits everywhere); the display keeps working.
- The card is reset (PCI reset by prometheus.library) at every boot; the
  driver POSTs it again.
