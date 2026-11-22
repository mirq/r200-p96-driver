# Changelog

## 1.1 (22.11.2026)

- Evergreen.chip 1.1: planar-to-chunky blits (BlitPlanar2Chunky,
  BlitPlanar2Direct) on the engine through a 1-bit texture expansion, e.g.
  a 330x64 one-plane blit 18.4 -> 3.6 ms at 8 bits; large templates
  (BlitTemplate, from 384 px JAM2 / 1024 px JAM1) on the engine too.
  ToolTypes `PLANAR=NO` and `TEXT=NO` keep them in software.
- Host data path flushed after fences: fixes rare stale pixels read back
  after engine operations. `SYNC=YES` ToolType (diagnostics): every engine
  operation completes before returning.

## 1.0 (21.11.2026)

- First release: Radeon HD 5450 (Cedar) on Prometheus/Firebird.
- prometheus.library 4.7: bridge register BARs placed, bus-0 cards kept out
  of bridge windows.
- Prometheus.card 7.604: Evergreen probe, early DMA arena.
- Evergreen.chip 1.0: AtomBIOS POST, VGA (DVI/HDMI coded, picture test
  pending), big-endian 8/15/16/32-bit scanout, 2D on the 3D engine, hardware
  cursor, 3D hand-off API.
