# Third-Party Notices

Wada Snap incorporates the following third-party software components:

## CUI 1.4.0

- **Source**: https://github.com/yappologistic/CUI
- **Location**: `vendor/cui/cui.h`, `vendor/cui/cui.c` in the
  [wada-c](https://github.com/xleotranx/wada-c) checkout
- **License**: MIT License
- **Notes**: The amalgamated CUI 1.4.0 sources include bundled `stb` single-file public-domain/MIT libraries, embedded UI fonts (Inter / Geist / Lucide icons), and Unicode tables as documented in `vendor/cui/cui.h`.

## SQLite

- **Source**: https://www.sqlite.org/
- **Location**: `vendor/sqlite/sqlite3.h`, `vendor/sqlite/sqlite3.c` in the
  [wada-c](https://github.com/xleotranx/wada-c) checkout
- **License**: Public Domain (author disclaims copyright)

## System Fonts (Runtime Fallback)

On macOS, Wada Snap loads system-installed fallback fonts (`/System/Library/Fonts/Supplemental/Arial.ttf` or `/Library/Fonts/Arial Unicode.ttf`) at runtime for extended Latin/Vietnamese diacritic rendering. No proprietary Apple system font files are bundled or redistributed by Wada Snap.
