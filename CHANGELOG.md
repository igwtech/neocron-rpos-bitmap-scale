# Changelog

## [0.1.1] — 2026-05-09

Launcher distribution polish — no functional changes.

- `addon.json` now fetches `neocron-rpos-bitmap.addon32` from the v0.1.0
  GitHub release artifact instead of expecting a locally-built copy
  in `bin/`. End users can install via the launcher by pasting the
  repo URL — no mingw-w64 build step required.
- `bin/` stays in `.gitignore` (binaries live in the GitHub release).

## [0.1.0] — 2026-05-09

Initial release. Phase 2C of the RPOS UI scaling tier.

### How it works

Hooks D3D9 draw calls via ReShade Add-on Edition. Identifies HUD draws by
vertex-shader CRC32 (`0xcf3d7f97` = `2d.vs`, `0x92e9b61d` = always-on
overlay) plus depth-test disabled. When the current `local_to_screen_matrix`
at `c8..c11` is identity, overrides it with `diag(1.2, 1.2, 1, 1)` so the
HUD geometry renders 1.2x larger around the screen centre.

### Investigation history (kept as in-source comments)

- v1: Z-disabled draw counting. Noted ~100 HUD draws/frame baseline.
- v2: per-shader CRC histogram. Identified `0xcf3d7f97` as `2d.vs`.
- v3: matrix override at c8..c11 — works for windows, edge HUD clipped.
- v4: render-to-texture redirect + composite — architecturally clean but
  no-op visually because NDC-based HUD occupies the same screen-relative
  area regardless of RT size.

The v0.1 release ships v3 with a 1.2x scale, paired with Phase 2B's
`rpos.ini` compensation to keep RPOS windows on-screen. Edge HUD
elements (top menu bar, bottom HP/STA/PSI bars, weapon selector) remain
clipped — documented limitation.

### Build

`cd src && make` (requires mingw-w64 i686 + ReShade SDK headers via
`_renodx_hello_stack/`).
