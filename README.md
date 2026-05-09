# neocron-rpos-bitmap-scale

ReShade Add-on Edition `.addon32` that enlarges Neocron 2's RPOS HUD frames
by overriding the per-draw vertex shader transform.

This is **Phase 2C** of the RPOS UI scaling tier in the Neocron remaster.
Phase 2A (`neocron-rpos-scale` font.ini) makes text larger; Phase 2B (same
addon's rpos.ini) repositions windows; this Phase 2C makes the bitmap UI
artwork itself larger.

## How it works

Neocron's HUD uses a single vertex shader (`2d.vs`, identified by CRC32
`0xcf3d7f97`, plus a one-quad always-on overlay `0x92e9b61d`) that
transforms NDC-space vertices through a `local_to_screen_matrix` at
constant registers `c8..c11`. At runtime the game uploads identity to that
register block — vertices arrive pre-projected.

This addon hooks D3D9 draw calls via the ReShade Add-on API. When it sees
a draw using a known HUD vertex shader with depth-test disabled and the
current matrix is identity (i.e. an HUD window in NDC space), it
overwrites `c8..c11` with a `diag(SCALE, SCALE, 1, 1)` matrix. The shader
then produces output positions scaled around screen centre.

Default scale: **1.2x**. Edit `HUD_SCALE` in `src/hud_scaler.cpp` and
rebuild for other values.

## Known limitation: edge clipping

Uniform scale around the screen centre always pushes elements at NDC
±0.95 (top menu bar, bottom HP/STA/PSI bars, weapon selector) past the
viewport edges. They get clipped out of view.

The `neocron-rpos-scale` addon (Phase 2B) compensates for this by
pre-dividing the X/Y values in `rpos.ini` by the same scale around the
screen centre — RPOS windows that the user repositioned end up at their
intended on-screen location after the in-engine scale. Edge HUD elements
that aren't in `rpos.ini` (because they're positioned by the engine) can't
be compensated this way.

We investigated two alternative approaches that don't have edge clipping:

- **Render-to-texture redirect + composite** (PoC v4): architecturally
  clean but a no-op visually — NDC-based geometry occupies the same
  screen-relative area regardless of intermediate RT size.
- **Per-element pivot scaling**: would scale each HUD element around its
  own bounding box centre. Requires intercepting and analyzing each
  draw's vertex buffer. Multi-week investment, deferred.

So 1.2x matrix scale + Phase 2B rpos.ini compensation is the practical
v0.1 solution. Read `src/hud_scaler.cpp`'s top-of-file comment block for
the full investigation log.

## Build (Linux/Manjaro)

Prerequisites:

```bash
sudo pacman -S mingw-w64-gcc p7zip git curl
```

Then:

```bash
# Reuses the ReShade SDK headers fetched by the _renodx_hello_stack/
# workspace in the parent project. If you don't have it, clone it first
# or adjust the Makefile's RESHADE_SDK path.
cd src && make
# → bin/neocron-rpos-bitmap.addon32 (~1 MB statically linked)
```

## Deploy

Manual (recommended for now — there's no launcher fetch yet):

```bash
cp bin/neocron-rpos-bitmap.addon32 ~/Neocron2/
```

Requires `neocron-renodx` (or equivalent) installed first so ReShade
Add-on Edition is loaded next to the game exe as `d3d9.dll`. Without
ReShade Add-on the `.addon32` does nothing.

## Compatibility

Validated on:

- Manjaro Linux + Wayland
- Wine 10.0 (staging) via GE-Proton 10-34
- DXVK 2.7.1 backend
- ReShade 6.7.3 Add-on Edition
- Neocron 2 Evolution client (i386, `neocronclient.exe`)

The validation harness lives at `_renodx_hello_stack/` in the parent
project — see `renodx_stack_validated.md` in the user's `memory/`
directory for the full stack-validation history.

## License

MIT — see LICENSE.
