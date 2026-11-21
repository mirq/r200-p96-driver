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
