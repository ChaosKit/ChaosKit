# ChaosKit Brand Assets

ChaosKit's visual identity centers on a bottom-apex (`▼`) 3-fold **Fractal-Flame Trefoil** rendered natively in ChaosKit itself, paired with a flat monochrome vector mark distilled from the same swept curve.

## Directory Layout

- `sources/` — Reproducible ChaosKit project files (`.pbtxt` text protobuf + `.ck` binary project files that open directly in ChaosKit) across three optical sizes:
  - `chaoskit-logo-hero.{pbtxt,ck}` — Hero (`128px–1024px`, silky detail)
  - `chaoskit-logo-medium.{pbtxt,ck}` — Medium (`48px–64px`, fuller ribbons for dock/toolbars)
  - `chaoskit-logo-micro.{pbtxt,ck}` — Micro (`16px–32px`, bold continuous ribbons & open central aperture)
- `chaoskit-mark.svg` — Canonical simplified flat/monochrome vector mark (`currentColor`, `64×64` viewBox, Hybrid B smooth-shoulder flame silhouette). Works across all sizes (`16px+`) for menu bars, UI icons, monochrome wordmarks, and badges.
- `icons/` — Multi-resolution optical-size exports:
  - `chaoskit-icon-{16,24,32,48,64,128,256,512,1024}.png` — Obsidian squircle app icons (`Micro` for `16–32px`, `Medium` for `48–64px`, `Hero` for `128–1024px`)
  - `chaoskit-flame-{512,1024}.png` — Floating transparent alpha flame masters
  - `chaoskit.icns` — macOS multi-resolution icon bundle (Apple HIG padded for `≥ 64px`, full-bleed for `16–32px`)
  - `chaoskit.ico` — Windows multi-resolution icon (`16, 24, 32, 48, 64, 128, 256`)
- `chaoskit-logo-dark.png` / `chaoskit-logo-light.png` — 2× Retina dark/light README header lockups (monochrome `Inter SemiBold` wordmark)
- `chaoskit-social-preview.png` — `1280×640` GitHub social preview banner

## Palette

Aligned with `ui/ChaosKit/Theme.qml`:

| Role | Hex | Usage |
| --- | --- | --- |
| Obsidian Surface | `#121212` | App icon squircle backdrop & dark UI |
| Butter Gold (`primary200`) | `#FDE38A` | Additive caustic crossing highlights |
| ChaosKit Gold (`primary500`) | `#FCC62F` | Midtone ribbons & dark-mode accents |
| Tangerine Amber (`primary900`) | `#F8791C` | Translucent ribbon shadows |

## Re-rendering the Flame Sources

Each optical-size master can be re-rendered directly with `chaoskit-render`:

```bash
./build/release/cli/chaoskit-render --ipp 160 \
  assets/brand/sources/chaoskit-logo-hero.ck hero.png

./build/release/cli/chaoskit-render --ipp 260 \
  assets/brand/sources/chaoskit-logo-medium.ck medium.png

./build/release/cli/chaoskit-render --ipp 260 \
  assets/brand/sources/chaoskit-logo-micro.ck micro.png
```
