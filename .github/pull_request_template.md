## What changed

<!-- One or two sentences: what behaviour changed and why. -->

## Platforms tested

- [ ] Windows 10/11 (x64) — built and tests pass (required)
- [ ] macOS — built on a Mac (optional; the macOS app is in development and not in CI)
- [ ] Not applicable (docs/CI only)

## Tests

<!-- Paste the ctest summary or describe the manual checks you ran. -->

## Checklist

- [ ] The portable core (`src/snap/`) still builds on Windows, or the change does not touch it
- [ ] `ctest` passes on every platform built
- [ ] New or changed UI strings are translated in `snap_i18n.c` (English and Tiếng Việt)
- [ ] `CHANGELOG.md` has an entry under **Unreleased** for user-visible changes
- [ ] New behaviour is covered by a test, or I have explained why it cannot be
- [ ] No new dependencies were added; third-party code stays in the `wada-c` submodule
