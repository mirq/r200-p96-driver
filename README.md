# Evergreen.chip - Picasso96 driver for the Radeon HD 5450

Picasso96 RTG driver for the AMD Radeon HD 5450 (Evergreen family, "Cedar",
PCI `1002:68E0-68FF`) on an Amiga with a Prometheus or Firebird (FireStorm)
Zorro III PCI bridge, developed and tested on an A4000 with a 68060.

- Cold card POSTed by the driver through the card's own AtomBIOS (the Linux
  interpreter, ported and proven byte-order clean on the 68k).
- VGA output with DDC/EDID; DVI and HDMI outputs coded (AtomBIOS DIG/UNIPHY),
  selected automatically by hot-plug or with `OUTPUT=`.
- 8, 15, 16 and 32-bit screens in the 68k's own byte order: the CRTC swaps
  while scanning out, so neither rtg.library nor programs swap anything.
- 2D acceleration on the 3D engine (Evergreen has no 2D engine): fills,
  inversions, copies and all minterms, after the X.Org EXA code; command ring,
  indirect buffers, vertices and textures all run big-endian
  (`docs/04-endianness.md`).
- 64x64 ARGB hardware mouse pointer.
- Early DMA arena for other PCI cards (sound, network) before the monitor
  loads, as with the Radeon 9200 and GeForce 7200 drivers.
- A small 3D hand-off API for a MiniGL/OpenGL driver (`docs/03-3d-handoff.md`).

Needs prometheus.library 4.7 (included; fixes the bridge register BAR that
4.6 left under the framebuffer) and Prometheus.card 7.604 (included).

## Documentation

| File | Contents |
|---|---|
| `docs/01-hardware.md` | measured facts: bus, POST, display, timings |
| `docs/02-install.md` | installing, ToolTypes, tools, recovery |
| `docs/03-3d-handoff.md` | what a 3D driver can rely on, the API |
| `docs/04-endianness.md` | the big-endian pipeline, measured |
| `Agents.md` | working rules for this repository |

## Building

`make` (m68k-amigaos-gcc 6.5.0b, path in `CROSS`), `make test` (host tests),
`make package`. The CP microcode comes from linux-firmware
(`FIRMWARE=/lib/firmware/radeon` by default); AMD's licence allows binary
redistribution only, so it is not in this repository.

## Licence

Driver code: MIT, as the ported Linux radeon, xf86-video-ati and Mesa code
(`THIRD_PARTY_NOTICES.txt`). Microcode: AMD, `RADEON_MICROCODE_LICENSE.txt`.
