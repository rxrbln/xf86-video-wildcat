# xf86-video-wildcat

An Xorg (`xf86-video-*`) driver for the 3Dlabs Wildcat Realizm workstation
graphics family — P20, P25 and the scalable U21/U22 parts, as found on the
Realizm 100, 200, 400, 500, 600 and 800 boards.

There has never been any open-source support for this hardware: `xf86-video-glint`
stops at Permedia 3, no DRM driver has ever existed, and no community
reverse-engineering effort preceded this one. There is no public register
documentation. The driver is built from a reverse engineering of the vendor's
Linux driver binaries, cross-checked against 3Dlabs' own P9/P10 documentation —
the analysis under [`docs/`](docs/) is the specification.

## Status

Early bring-up, **not yet tested on hardware**. The driver:

- matches 3d3d:002c (P20), 3d3d:0030 (U21/U22) and 3d3d:0032 (P25) and
  identifies the board from its subsystem id;
- maps BAR0 (512 KiB control aperture), BAR2 (framebuffer) and reports BAR4
  (direct-burst), decoding `CFGBusConfig` at PCI config 0xf0;
- enumerates display heads per unit — a dual-VPU Realizm 800 presents **four**;
- does **native mode setting**: PLL solve and program, CRTC timing, main-channel
  format and stride, scanout address;
- implements **RandR 1.2** with one CRTC and one output per head, and per-head
  DPMS through the documented sync-override fields;
- reads **EDID natively** per head over the head's own bit-banged DDC lines;
- drives the external **DVI transmitters** — TFP410 / SiI164 single-link, SiI1178
  dual-link — over the board serial bus, including the PCA9557 head mux and the
  165 MHz dual-link switch;
- provides a **hardware cursor**, 64×64, including **ARGB** cursors — ARGB is
  the hardware's native form here, not a special case;
- accelerates 2D through **EXA** (solid fill, screen-to-screen copy) or **XAA**
  (solid fill, copy, clipping), selected with `Option "AccelMethod"`;
- provides **XVideo** on the hardware overlay channel (YUY2, UYVY, double
  buffered).

Everything is a faithful transcription of the reverse-engineered register
sequences and command-stream encodings. Nothing has run on a real card yet.

## Building

```sh
./autogen.sh --prefix=/usr/X11R7
make
make install
```

XAA is only built where the X server still ships `<xaa.h>` — it was removed
upstream in Xorg 1.13. `configure` detects this.

## Configuration

The card is **32 bits per pixel only**; `DefaultDepth` must be 24.

```
Section "Device"
	Identifier	"Wildcat"
	Driver		"wildcat"
	Option		"AccelMethod"	"exa"
EndSection
```

| Option | Values | Default |
| --- | --- | --- |
| `AccelMethod` | `exa`, `xaa` | `exa` |
| `NoAccel` | boolean | off |
| `HWCursor` | boolean | on |
| `SWCursor` | boolean | off |
| `NoXv` | boolean | off |
| `VideoKey` | integer | `0x000101fe` |

## How the hardware works

Three facts shape the whole driver, and none of them are obvious:

**Registers are unit-relative.** A board carries one or more units — VPU 0 at
`0x00000`, VPU 1 at `0x10000`, the U21/U22 bridge at `0x20000` — and each unit
repeats the same sub-region map (bus interface `0x0000`, interrupt `0x1000`,
video head 0 `0x2000`, memory `0x3000`, bypass `0x6000`, video head 1 `0x8000`).
That is why a dual-VPU board has four heads. Each head's 0x400-byte video block
is aliased three times: plain write, `+0x400` ORs bits in, `+0x800` ANDs them.

**There is no 2D engine in the usual sense.** The chip consumes a tagged command
stream from a 64 KiB ring in graphics memory. Every 2D operation — fill, copy,
pattern, glyph — is the *same* primitive, `RenderRectangle2DWide`, with a
different pixel program bound underneath. There is no blend register and no ROP
register: the raster op is microcode.

**Nothing is linear.** Every engine surface is tiled, 16×4 pixels per 64-byte
tile, and each tile holds a single 8-bit component plane — so a 32 bpp pixel is
scattered across four consecutive tiles. The pitch identity
`pitchBytes == ceil(w/16) * bpp * 64` has no slack, which is why the driver lays
pixmaps out itself rather than letting EXA do it.

## Documentation

The reverse-engineering analysis this driver implements:

| Document | Contents |
| --- | --- |
| [`docs/00-overview.md`](docs/00-overview.md) | Device table, structural model, ground rules |
| [`docs/findings/02-register-map.md`](docs/findings/02-register-map.md) | BARs, aperture and unit model, 374 registers, interrupts |
| [`docs/findings/03-command-stream.md`](docs/findings/03-command-stream.md) | Packet encoding, ring protocol, fencing |
| [`docs/findings/04-display-modesetting.md`](docs/findings/04-display-modesetting.md) | Mode-set sequence, PLL, TMDS, DDC, LUT, cursor |
| [`docs/findings/07-2d-engine-core.md`](docs/findings/07-2d-engine-core.md) | The render-rectangle primitive, surface binding, clipping |
| [`docs/findings/08-fragment-shader-isa.md`](docs/findings/08-fragment-shader-isa.md) | Pixel Unit and fragment shader instruction sets |
| [`docs/findings/09-xaa.md`](docs/findings/09-xaa.md) | XAA hook specification |
| [`docs/findings/10-exa-render.md`](docs/findings/10-exa-render.md) | EXA and Render capability map |
| [`docs/findings/11-surface-layout.md`](docs/findings/11-surface-layout.md) | Tiling, pixel formats, pitch and alignment |
| [`docs/findings/12-modeset-ddx.md`](docs/findings/12-modeset-ddx.md) | DDX modesetting: VGA handoff, DPMS, LUT, multi-head |
| [`docs/findings/13-3d-pipeline-state.md`](docs/findings/13-3d-pipeline-state.md) | 3D pipeline state (for a future Mesa driver) |
| [`docs/findings/14-vertex-path.md`](docs/findings/14-vertex-path.md) | Vertex ISA and submission paths |
| [`docs/findings/15-texture.md`](docs/findings/15-texture.md) | Texture object model and formats |
| [`docs/findings/16-dri-gl-stack.md`](docs/findings/16-dri-gl-stack.md) | DRI/GL stack, shader compiler, GL extension list |
| [`docs/ENDIANNESS.md`](docs/ENDIANNESS.md) | Host byte order: what is handled, what is neutral, what is open |
| [`docs/data/`](docs/data/) | Machine-readable register map, tag tables, format tables |

Every claim in those documents is marked by evidence source — derived from the
vendor binaries, from the P9/P10 documentation, or confirmed by both — and open
questions carry the test that would settle them. See
[`docs/SOURCES.md`](docs/SOURCES.md) for documentation provenance.

## Big-endian hosts

The chip is little-endian; register access goes through the server's `MMIO_*`
accessors and command-ring dwords are byte-swapped at commit, so the driver is
intended to work on big-endian hosts such as sparc64. The framebuffer's pixel
component order is the one part that cannot be settled without hardware — see
[`docs/ENDIANNESS.md`](docs/ENDIANNESS.md).

## Known gaps

- **The board ROM is not parsed.** The vendor reads record 3 and re-seeds
  `VideoDigitalControl1[31:22]` — the board's output configuration — every time
  it takes a head from the VGA core. The driver carries the fields
  (`romOutputConfig`) and applies them if set, but nothing populates them yet,
  so the top ten bits of that register keep whatever POST left. On a board whose
  output wiring differs from the reset default this will matter.
- The PLL reference is rounded to 14318 kHz rather than 14318.2 kHz — about
  14 ppm, harmless for a pixel clock but wrong if anyone genlocks.
- Analog outputs are driven, but there is no way to *detect* an analog monitor
  that will not answer DDC: the hardware has no DAC load sensing.

- **Nothing is hardware-tested.** Timing field packing, the PLL lock wait and
  the scanout address encoding are the first things to verify on a real card.
- `PrepareAccess` refuses CPU access to pixmaps, so EXA falls back to software
  for anything needing it. The de-tiling path through the bypass aperture is the
  intended fix.
- EXA `Composite` is not wired up. The fragment ISA needed for it is recovered
  (see `docs/findings/08`), and a masked Composite is a four-instruction program,
  but it is not implemented.
- The board ROM register tables are not replayed at init. The vendor applies a
  board-specific register/value list from EEPROM; we rely on POST state instead.
- Xv runs on head 0 only, does not clip against the CRTC viewport, and has no
  hardware scaler wired up — the overlay region extent does the scaling, so
  non-integer ratios are untested.
- The transmitter vendor id 0x5448 is what the vendor driver matches on, but
  published SiI164 documentation gives 0x0001. If DVI stays dark, dump registers
  0x00..0x0f at slaves 0x70/0x72 and check.
- Only head 0 has a cursor.

## License

GPL-2. See [LICENSE](LICENSE).

Copyright 2026 René Rebe &lt;rene@exactco.de&gt;
