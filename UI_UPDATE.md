# DjFila mobile performance layout update
Base: DjFila 0.3.4 (106). Interface-only source patch; not a signed build.

The supplied reference images were used for workflow and composition only. DjFila's own dark metallic platters, logo, cyan/amber deck identities, controls and data remain. No proprietary UI imagery is included.

## Install in PolyDev
1. Back up the existing project files. Do not overwrite native signing credentials.
2. Open the fila-dj project directory. If it still matches build 106, run the included patch from the project root: `git apply --check djfila-ui.patch`, then `git apply djfila-ui.patch`. Alternatively merge the changed files under `fila-dj/` into the project. Use the patch OR replacement files, not both. If the source has changed since build 106, inspect and merge changes instead of force applying them.
3. Run `node --test tests/browser.mjs` and the existing DOM test with its original linkedom setup; build native Qt 6.8 and run CTest. Validate the full-screen native and browser interface on real phone and desktop devices before signing.
4. Increment the release number only through the existing PolyDev release process after verification.

## Changes
- Two-deck portrait Live layout on supported phone sizes, stacked beat-aligned waveform area, both real platters, readable transport, two 8-pad banks, MT/PFL toggles, pinned crossfader.
- Preserve landscape mirrored decks, update hub sizing/scrolling and portrait hub controls.
- Browser orientation logic mirrors the native application; four-deck and full Studio mode remain available.
- Maintain existing audio commands, Link workflow, library, local storage and crossfader. No new cloud service or media assets.
- Browser service-worker cache invalidated (v9); merge against any newer cache revision.
- Additional regression tests for viewport selection. This does not correct earlier audio-engine issues (including true PFL) or rotate signing credentials.

## Test results / remaining acceptance checks
- Node browser suite: 9/9 passed.
- JavaScript syntax checks passed; QML/CSS delimiter check passed. Portrait layout geometry checked numerically at 320x580, 360x640, 390x844, 430x932, 550x860 with zero safe-area insets.
- Full browser rendering could not be run: Chromium launcher exists but its executable is absent; Qt 6.8 compilation/QML rendering also unavailable. The optional linkedom DOM suite has been updated but its installed dependency was absent.
- In PolyDev, capture portrait 360x640 and 390x844, landscape 640x320 and 852x393 and 1366x768 desktop screenshots, with both decks loaded and mixer hub open/closed. Check metadata truncation, safe area, touch targets, all pads, multitouch, sliders, crossfader, pad-mode controls, opening library, rotation, and separate two/four-deck workflows. Confirm no overflow or controls blocked by overlays. Verify QML warnings, audio playback and Link handoff.
- This is not an APK or a verified release. No signing credentials, private history or vault files are included.

