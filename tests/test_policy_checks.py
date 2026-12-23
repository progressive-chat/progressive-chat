#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Unit tests for the multi-level English-only and SPDX policy validators."""

from __future__ import annotations

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import check_english_only as eo  # noqa: E402
import tidy  # noqa: E402


class PolicyChecksTest(unittest.TestCase):
    def test_ascii_and_latin_diacritics_allowed(self) -> None:
        self.assertEqual(eo.check_text("Hello world 123! Café, Müller, Łukasiewicz, Ångström.", "ok"), [])

    def test_cyrillic_and_cjk_rejected(self) -> None:
        bad_cyr = "\u041f\u0440\u0438\u0432\u0435\u0442"
        bad_cjk = "\u4f60\u597d"
        self.assertTrue(len(eo.check_text(bad_cyr, "cyr")) >= 1)
        self.assertTrue(len(eo.check_text(bad_cjk, "cjk")) >= 1)

    def test_non_ascii_path_rejected(self) -> None:
        bad_path = "docs/\u0444\u0430\u0439\u043b.md"
        self.assertTrue(len(eo.check_path_ascii(bad_path)) >= 1)
        self.assertEqual(eo.check_path_ascii("docs/architecture.md"), [])

    def test_l10n_isolation(self) -> None:
        self.assertFalse(eo.should_check_content("l10n/ui/de.json"))
        self.assertTrue(eo.should_check_content("l10n/ui/en.json"))
        self.assertTrue(eo.should_check_content("l10n/README.md"))
        self.assertTrue(eo.should_check_content("src/core/model.cc"))

    def test_commit_msg_hook_rejects_non_latin(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            bad_msg = Path(td) / "COMMIT_EDITMSG"
            bad_msg.write_text("feat: \u0442\u0435\u0441\u0442\n# comment\n", encoding="utf-8")
            proc = subprocess.run(
                [sys.executable, str(ROOT / "tools" / "check_english_only.py"), "--commit-msg-file", str(bad_msg)],
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(proc.returncode, 0)

            good_msg = Path(td) / "GOOD_MSG"
            good_msg.write_text("feat(core): add unified multi-protocol model\n", encoding="utf-8")
            proc_ok = subprocess.run(
                [sys.executable, str(ROOT / "tools" / "check_english_only.py"), "--commit-msg-file", str(good_msg)],
                capture_output=True,
                text=True,
            )
            self.assertEqual(proc_ok.returncode, 0)

    def test_tidy_spdx_enforcement(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            missing = root / "bad.cc"
            missing.write_text("int main() { return 0; }\n", encoding="utf-8")
            self.assertTrue(len(tidy.check_paths(root, ["bad.cc"])) == 1)

            present = root / "good.cc"
            present.write_text("// SPDX-License-Identifier: AGPL-3.0-only\nint main() { return 0; }\n", encoding="utf-8")
            self.assertEqual(tidy.check_paths(root, ["good.cc"]), [])


if __name__ == "__main__":
    unittest.main()
