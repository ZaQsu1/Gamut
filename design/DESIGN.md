# Gamut design guide

Gamut changes your screen colors only while a chosen game is in front, and restores them the moment you leave. The identity follows that behavior: quiet, exact, tool like. It never competes with the game for attention.

## Name

**Gamut** is the range of colors a display can reproduce. It fits what the app edits, it is short, and it starts with the G that the mark is built from. "Gamut" is a common word, so run a trademark and domain search before any public release.

## Mark

A **G whose crossbar is a tone curve.** The open ring is the G and the display. The crossbar is the S shaped curve that brightness, contrast and gamma controls actually draw, and it ends in a control node, the point you drag. One idea, one colour, no gradient.

- Master: `assets/logo/gamut-symbol.svg` (256 unit grid, ring radius 96, stroke 24, node radius 24)
- Small size cut: `assets/logo/gamut-symbol-small.svg` (heavier stroke and node, use at 32 px and below)
- Wordmark: `assets/logo/gamut-wordmark.svg`, lowercase, monoline geometric, built from the same circle and stem as the mark, stroke 16 on a 96 unit x height
- Horizontal lockup: `assets/logo/gamut-horizontal.svg`
- App icon: `assets/logo/gamut-app-icon.svg` and `gamut.ico` (16 to 256 px, small sizes use the small cut)

Known risk: a G with a bar is a crowded space. The tone curve crossbar and the node are what make it ownable, so do not redraw the curve as a straight bar.

### Usage

| Rule | Value |
|---|---|
| Clear space | Half the ring diameter on every side (one "node diameter" is not enough) |
| Minimum size | Symbol 16 px with the small cut, 24 px with the master. Lockup 96 px wide |
| On dark | Sage `#86B7A3` or white |
| On light | Black or `#2F5A4A` |
| Never | Gradients, outlines, drop shadows, rotating, stretching, recoloring the node separately, replacing the curve with a straight bar |

## Color

Taken from the app itself (`namespace ui` in `Main.cpp`), so the brand and the interface are one system.

| Token | Hex | Use |
|---|---|---|
| `bg` | `#101113` | Window and icon tile |
| `sidebar` | `#0C0D0F` | Sidebar |
| `card` | `#16181B` | Panels |
| `cardBorder` | `#25282C` | Hairlines |
| `control` / `controlHover` | `#1E2125` / `#282C31` | Inputs, sliders |
| `text` | `#E7E8EA` | Primary text |
| `textDim` | `#9BA0A7` | Secondary text |
| `textFaint` | `#686D74` | Hints only (the mockup uses `#7C8189`, which has better contrast) |
| `accent` | `#86B7A3` | Logo, active state, focus (sage) |
| `accentHover` | `#9AC6B3` | Hover |
| `onAccent` | `#0D1411` | Text on accent |
| `warn` | `#D6A85A` | Caution |
| `danger` | `#C97B7B` | Destructive |

Measured contrast: `text` on `card` 14.5, `textDim` on `card` 6.8, `accent` on `bg` 8.4, `onAccent` on `accent` 8.3, `warn` on `card` 8.1, `danger` on `card` 5.6. **`textFaint` on `card` is 3.4, below 4.5**: keep it for non essential hints and never for labels or values. `cardBorder` is a 1.2 hairline, so state must never rely on a border alone.

Sage is deliberately the only accent. A saturated accent would shift how the user judges the colors they are tuning.

## Typography

- Interface: **Segoe UI** regular and bold (ships with Windows, no font file to embed). Base 15 px, headings 17 to 34 px bold.
- Wordmark: the geometric lowercase in `gamut-wordmark.svg`. It is drawn, not typeset, so it never depends on an installed font.
- Do not set the interface in the wordmark's style. Geometric forms are for the mark only.

## Interface principles

1. **Neutral surround.** Surfaces stay near neutral gray so they do not tint the user's perception of the adjustments.
2. **One accent, used for state.** Sage marks what is active or focused. Nothing decorative.
3. **Visible focus.** Every control needs a focus indicator of at least 2 px with 3:1 contrast against its surface.
4. **Hit targets.** At least 32 px tall on desktop at 100 percent scale, 8 px between neighbors. Scale everything with the existing DPI helper `S()`.
5. **Motion is feedback only.** 120 to 200 ms, ease out, and nothing that animates layout. Respect the system reduce motion setting where the platform exposes it.
6. **Show the value.** Every slider shows its numeric value, so state is never color alone.
7. **Honest status.** "Waiting for this game to come to the front" style messages say what the app is doing right now.

## Interface style

Flat and square. Zero corner radius on windows, buttons, sliders, toggles and tiles. Structure comes from 1 px hairlines (`cardBorder`, and `#3A3E44` for section rules), not from filled rounded cards.

- Tabs for Profile and Settings, the active tab marked by a 2 px sage line on top.
- Collapsible section headers (a filled bar with a small arrow) for Tone, Saturation and Channels.
- Sliders are a framed bar with a full height rectangular grip, the value sits in its own framed box in a monospace face.
- Toggles are 18 px checkboxes, not pills. Active state is a sage square.
- Small uppercase monospace labels for section titles.

Reference: `design/mockup.html`. To get this in the real app, set the ImGui rounding values (`WindowRounding`, `FrameRounding`, `GrabRounding`, `TabRounding`, `ChildRounding`, `PopupRounding`, `ScrollbarRounding`) to 0 and replace the pill toggle drawing.

## Files

```
assets/logo/        master SVGs, wordmark, lockup, icon, gamut.ico
assets/logo/variants/   black, white, sage, square, favicon SVGs
assets/logo/concepts/   the three explored directions
design/mockup.html    interface mockup using the real tokens
design/brand-board.svg    one page overview
```

## Directions that were explored

A. **Curve G** (chosen). B. **Lens**: a ring with a curve and a node, reads as a gauge or a dial. C. **Gamut triangle**: the CIE gamut shape with a white point, relevant but it also reads as the eye of providence and as a warning sign.
