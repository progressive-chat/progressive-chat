<!-- SPDX-License-Identifier: AGPL-3.0-only -->
# Progressive Chat Localization (`l10n/`)

User-facing UI translation catalogs are isolated under `l10n/ui/<lang>.json`.

- `l10n/ui/en.json` is the canonical English source catalog and is enforced by
  `tools/check_english_only.py`.
- All five supported UI locales are bundled out of the box: `en` (English),
  `de` (German), `ru` (Russian), `es` (Spanish), and `fr` (French),
  matching the five languages offered on `maureranton.com`.
- Additional languages under `l10n/ui/<lang>.json` are loaded dynamically at
  runtime by `pchat.core.i18n::catalog` via `/lang` (cycles `en -> de -> ru ->
  es -> fr -> en`) or `/lang <code>`.
- All C++26 source files, headers, tests, build scripts, and commit messages
  remain strictly English-only.
