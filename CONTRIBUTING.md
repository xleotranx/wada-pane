# Contributing to Wada Snap

Thanks for taking the time to help. This document covers the practical parts: how to build and test both platforms, what to change in a pull request, and how to report problems.

## Report a bug

Open an [issue](https://github.com/xleotranx/wada-pane/issues/new/choose) and include:

- the platform and version (macOS 14+, Apple Silicon; or 64-bit Windows 10/11) and the Wada Snap version from the release page,
- what you did, what you expected, and what happened,
- whether the app runs with Accessibility permission (macOS) or as administrator (Windows), if relevant,
- the output of `--doctor` when the problem involves displays or storage.

Security problems should not be filed publicly; see [SECURITY.md](SECURITY.md).

## Set up

Both platforms are built with CMake and the shared platform in the `wada-c` submodule:

```bash
git clone https://github.com/xleotranx/wada-pane.git
cd wada-pane
git submodule update --init --recursive
```

- **macOS**: Xcode Command Line Tools, CMake 3.16+.
- **Windows**: [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw) (UCRT, x86_64), Ninja, CMake 3.16+. The `scripts/build-windows.ps1` helper finds a toolchain under `%LOCALAPPDATA%\Programs\wada-toolchain` or on `PATH`.

Exact configure and build commands are in the [README](README.md#build-from-source). `-DWADA_C_DIR=<path>` points the build at a wada-c checkout from somewhere else.

## Before opening a pull request

1. **Build what you touched.** The released app is Windows. The macOS app remains in the repository but is not shipped yet and is not in CI, so a change under `src/snap/macos/` needs a Mac to build and cannot be verified by the runners. A change in `src/snap/` (portable core) must compile and test on Windows, and should also build on a Mac if you have one.
2. **Run the tests.** `ctest --test-dir <build-dir> --output-on-failure` must pass on every platform you built. New portable behaviour belongs in `tests/test_snap_*.c`; storage changes belong in the platform storage tests.
3. **Keep the build clean.** The project compiles with `-Wall -Wextra` (`/W4` on MSVC-compatible toolchains) and no warnings are acceptable in new code. Do not add dependencies: the core is C99, and third-party code belongs to the wada-c submodule.
4. **Match the style.** C99 with 4-space indentation, `snake_case` for C functions and types, `wada_status`/`wada_err` for errors, and no Apple or Win32 types in `src/snap/` — the portable core must stay testable without a GUI framework.
5. **Update the docs.** User-visible changes go in [CHANGELOG.md](CHANGELOG.md) under **Unreleased**, and in the README if instructions or features changed.
6. **Keep commits focused.** One logical change per commit, with a message that says what changed and why. Reference the issue (`Fixes #123`) where one exists.

## Review checklist

Reviewers look for:

- behaviour differences between macOS and Windows that are intentional and documented,
- window geometry handled in global screen coordinates with negative-origin displays in mind,
- storage writes going through the SQLite provider in a transaction, and failures leaving live state untouched,
- new UI strings registered in `snap_i18n.c` with English **and** Vietnamese translations,
- no dead code, no debug output, and no commented-out experiments.

## License

By contributing, you agree that your contributions are licensed under the [MIT License](LICENSE).
