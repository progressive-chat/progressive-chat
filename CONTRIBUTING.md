<!-- SPDX-License-Identifier: AGPL-3.0-only -->
# Contributing to Progressive Chat

Thank you for contributing to Progressive Chat!

## Mandatory Rules

1. **Strict English-Only Policy (4-Level Enforcement)**
   - All source code, comments, filenames, documentation, commit titles, commit bodies, pull requests, and GitHub issues MUST be written in English.
   - Localized UI strings belong solely in `l10n/ui/<lang>.json`.
   - Run `./tools/install_hooks.sh` immediately after cloning so `.githooks/pre-commit`, `.githooks/commit-msg`, and `.githooks/pre-push` protect every local commit.
2. **AGPL-3.0-only Licensing**
   - All contributions are licensed under `AGPL-3.0-only`.
   - Add `SPDX-License-Identifier: AGPL-3.0-only` to every new file.
   - Verify any new dependency against `docs/LICENSE_AUDIT.md`.
3. **Commit Format**
   - Use Conventional Commits in English, e.g.:
     - `feat(matrix): implement MSC4095 encrypted link preview parser`
     - `feat(wm): add horizontal and vertical pane split presets`
     - `fix(agent): enforce prompt-injection gate for human chat rooms`
     - `docs(research): update IRCv3 draft capability matrix`
4. **Local Verification Before Opening a PR**
   ```bash
   python3 tools/check_english_only.py --all
   python3 tools/tidy.py --all
   python3 tests/test_policy_checks.py -v
   ```
