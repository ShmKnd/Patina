# Patina 1.1.1 Release Inventory - 2026-12-13

This document records the current Dev/Public alignment point for the Patina library.

## Repository Roles

| Repository | Role | Notes |
|---|---|---|
| `AnalogDSP_kit` / Dev | Private development source | May contain internal implementation notes and local-only workspace history. |
| `ShmKnd/Patina` / Public | Public source | Receives the same usable C++17 library surface with public-facing comments and release notes. |

## Version

- Current library version: `1.1.1`
- Previous public baseline: `1.1.0`
- Reason for patch bump: dynamics parameter additions and detector fixes, the SIMD
  oversampling rework, and a public-tree cleanup. No public API was removed and no
  public class was renamed.

## Synced Implementation Since 1.1.0

| Area | Status | Notes |
|---|---|---|
| `FetCompressor` | Public API | `Params::driveDb` (0–18 dB) drives the JFET gain cell; peak-detection sidechain, continuous soft knee, attack-linked gain smoothing. |
| `PhotoCompressor` | Public API | `Params::releaseScale` (CdS release multiplier) and `getDetectorState(ch)`; photocell release follows the scale. |
| `VcaCompressor` | Public API | `Params::kneeDb` continuous knee width; documented ratio range corrected to 1.5:1–∞:1. |
| `VariableMuCompressor` | Public API | Linked-gain control for external gain application. |
| `Oversampler` | Performance | SIMD half-band stages; same response, lower per-sample cost. |
| `JFET_Primitive` / `PhotocellPrimitive` | Internal | Supporting changes for the detector work above. |
| `apps/power_amp_demo` | Cleanup | Developer-local JUCE path removed; resolves relative to the checkout. |

## Sanitization

- The 3-pole transistor ladder is published as `AcidLadderFilter` with generic
  transistor-ladder wording; the internal Dev filter name is not published.
- No local development paths, machine names or credentials are present in the
  public tree; the previous `apps/power_amp_demo/CMakeLists.txt` home-directory
  path was the last one and is removed in this release.
- Japanese implementation comments follow the existing public tree convention.

## Verification

- `cmake -DPATINA_BUILD_TESTS=ON` build succeeds.
- `./tests/Patina_tests`: 686 test cases / 1,003,518 assertions, all pass.

## Documentation Sync

- `CHANGELOG.md`: new `1.1.1` entry.
- `docs/API_REFERENCE.md`: `FetCompressor`, `PhotoCompressor` and `VcaCompressor`
  parameter tables updated; FetCompressor detector and knee behavior described.
- `docs/BINDINGS_STATUS.md`: Rust crate alignment updated to `1.1.1`.
- `bindings/rust/Cargo.toml`: version `1.1.1`.
