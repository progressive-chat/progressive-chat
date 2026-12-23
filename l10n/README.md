<!-- SPDX-License-Identifier: AGPL-3.0-only -->
# Progressive Chat Localization (`l10n/`)

User-facing UI translation catalogs are isolated under `l10n/ui/<lang>.json`.

- `l10n/ui/en.json` is the canonical English source catalog and is enforced by
  `tools/check_english_only.py`.
- Additional languages (such as `l10n/ui/ru.json`) are loaded dynamically at
  runtime by `pchat.core.i18n::catalog` via `/lang <code>`.
- All C++26 source files, headers, tests, build scripts, and commit messages
  remain strictly English-only.
