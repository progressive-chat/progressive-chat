#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
chmod +x \
  "${ROOT}/.githooks/pre-commit" \
  "${ROOT}/.githooks/commit-msg" \
  "${ROOT}/.githooks/pre-push" \
  "${ROOT}/tools/check_english_only.py" \
  "${ROOT}/tools/tidy.py"
git -C "${ROOT}" config core.hooksPath .githooks
echo "Installed multi-level English-only and SPDX git hooks (.githooks)."
