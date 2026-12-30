# PHANTOM DJ — Development Workflow (PolyDev, OpenCode & GitHub)

This workflow keeps **PolyDev** (mobile Alpine Linux environment), **OpenCode on Windows**, and **GitHub** (`https://github.com/brady347-lang/djprogram`, branch `main`) synchronized without losing work or introducing merge corruption.

## 1. Source of Truth & Branch Rules

- **Shared source of truth:** `https://github.com/brady347-lang/djprogram` (`main`).
- **Never** force-push (`git push --force`), hard-reset (`git reset --hard`), or discard uncommitted work.
- **Never** commit secrets, signing keys (`*.jks`, `*.keystore`, `*.pem`, `*.key`), `.env` files, or generated `build/` and `dist/` binaries (enforced by [`.gitignore`](../.gitignore)).
- **Feature branches:** Create short-lived branches (`feat/<topic>`, `fix/<topic>`, `phase0/<topic>`) for non-trivial changes; merge to `main` only after relevant tests pass.

## 2. Synchronizing Safely Between PolyDev and Windows (OpenCode)

### On Windows (OpenCode / Git CLI)
Before starting work:
```powershell
git fetch origin
git status
# Create a safety recovery branch before any merge
git branch backup/pre-sync-$(Get-Date -Format yyyyMMdd-HHmm)
git switch main
git pull --ff-only origin main
```
If local Windows commits diverge from `origin/main`, inspect both sides and merge carefully (never overwrite newer Windows implementations with older snapshots):
```powershell
git log --oneline --graph --decorate --all -n 20
git merge origin/main
```

### In PolyDev
PolyDev manages commits through its built-in **Source Control** UI (the shell has no direct GitHub token).
1. Link `https://github.com/brady347-lang/djprogram` in PolyDev **Source Control**.
2. Pull/sync from `main` before editing.
3. Keep commits small and descriptive; run the supported Linux/Node tests before committing.
4. Avoid editing the exact same file simultaneously in PolyDev and OpenCode; split work cleanly (e.g., Windows WASAPI/hardware testing on OpenCode, cross-platform C++20 DSP/tests/docs in either environment).

## 3. Pre-Push Verification Checklist

- **Linux / PolyDev host:**
  - `ctest --test-dir build/native --output-on-failure`
  - `QT_QPA_PLATFORM=offscreen ctest --test-dir build/native_app_linux -R 'djfila_qt_integration|djfila_phantom_link|djfila_media' --output-on-failure`
  - `npm test && npm run test:dom && npm run test:smart`
- **Windows x64 host:**
  - `pwsh -File scripts\build-windows.ps1 -Config Release`
  - `pwsh -File scripts\test-windows.ps1`
  - Physical audio/MIDI smoke check when touching audio routing or MIDI code.
