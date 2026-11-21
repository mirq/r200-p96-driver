# Working rules

Rules for anyone (human or agent) changing this repository.

## Target and safety

- The target is a real A4000/TF4060 with a Radeon HD 5450 (Cedar, PCI
  `1002:68F9`) behind a PLX PEX8112 on a Firebird (Prometheus, FireStorm
  firmware) bridge. Facts: `docs/01-hardware.md`.
- Never edit `S:Startup-Sequence` or `S:User-Startup` on the Amiga. The user
  owns them; give the user the exact lines instead.
- No writes to the Amiga system partition during development. Everything runs
  from `PI0:evg/` (the Pi share); use transient assigns, which a reboot removes.
- prometheus.library 4.7 (submodule branch `evergreen`) is required: 4.6 leaves
  the bridge's register BAR under the framebuffer. `eg_pci_check()` refuses to
  touch the card otherwise.
- Never access CPU `0x5FC00000-0x5FFFFFFF` as memory (FireStorm config/I-O).
  All VRAM sizes and loops are clamped by `EgHw.ApertureLimit`.
- Do not touch VRAM before POST has run and the memory controller is set up.
- Never use MOVE16 (or CopyMemQuick) on VRAM: line bursts are corrupted on
  the way through the bridges.
- Monitor safety: first mode 640x480@60, clocks inside the VBIOS limits,
  outputs enabled only after the timing is programmed.
- Every hardware wait is bounded; `0xFFFFFFFF` means "device gone". All GPU
  interrupt enables stay 0.

## Architecture

- `src/hw/`: OS-free hardware core, built three ways (chip, CLI tools, host
  tests with a mock in `host/`). No library bases, no printf; log and delay go
  through `struct EgHw` callbacks.
- `src/hw/atom/`: the Linux AtomBIOS interpreter (MIT), unchanged in logic;
  kernel APIs come from `atom_compat.h`. `make test` and `egpost DRYRUN` must
  print the same access count and CRC.
- `src/hw/xati/`: xf86-video-ati's Evergreen state code and shaders (MIT),
  built against `xati_compat.h` (batch macros write into our ring, addresses
  are absolute). Keep changes to the copied files minimal and marked.
- `src/chip/`: `Evergreen.chip`, loaded by `Prometheus.card`.
- `tools/`: CLI bring-up tools. Prove hardware behaviour in a tool before the
  chip uses it: tools can be debugged and need no reboot.
- Registers are little-endian and swapped on every access. Bulk data never is:
  scanout, CP ring, colour buffers, textures and vertices use the GPU's own
  swappers (`docs/04-endianness.md`).

## Workflow

- Build: `make` (chip, card, tools), `make test` (host), `make deploy`
  (copies `build/dist` to `PI0:evg/`).
- Run on the Amiga: `python3 tools/amiga.py run "PI0:evg/C/<tool> ..."`.
  Works when the `amiga` MCP server is disconnected.
- After a reboot: `Assign LIBS: PI0:evg/Libs SYS:Libs` before anything opens
  prometheus.library, so 4.7 configures the bus.
- `rtg.library` cannot expunge a driver: each chip iteration needs a reboot.
- Commit in small steps; update `docs/` in the same commit. Push only when asked.

## Sources

Reference code, in order: Linux `drivers/gpu/drm/radeon` (MIT), xf86-video-ati
(MIT), Mesa `r600` (MIT); local copies in `ref/` (gitignored). Record every
ported piece in `THIRD_PARTY_NOTICES.txt`.
