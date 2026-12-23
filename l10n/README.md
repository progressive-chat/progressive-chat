<!-- SPDX-License-Identifier: AGPL-3.0-only -->
# Localization (`l10n/`)

All repository source code, comments, documentation, filenames, commit titles,
commit bodies, pull requests, and issues are strictly English-only (enforced by
local git hooks and CI).

Translated user-facing UI strings and translated user guides live exclusively
under `l10n/`:

- `l10n/ui/en.json` — canonical English UI string catalog (strictly English-only).
- Bundled UI locales matching `maureranton.com`: `en` (English), `de` (German),
  `ru` (Russian), `es` (Spanish), and `fr` (French) under `l10n/ui/<lang>.json`
  (exempt from the English-only content gate; paths must remain printable ASCII).
