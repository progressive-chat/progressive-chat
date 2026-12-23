<!-- SPDX-License-Identifier: AGPL-3.0-only -->
# Code Style & Engineering Conventions

1. **Pure C++26 Modules**: All first-party code uses C++26 named modules (`export module pchat.*;`) and `import std;`. Third-party C/system headers belong exclusively in the global module fragment (`module; #include <...>`).
2. **Strict English-Only Repository**: Every identifier, comment, string in code, filename, documentation page, commit title, commit body, PR, and issue MUST use English (enforced by a positive Latin allowlist in `tools/check_english_only.py`). Translated UI catalogs live exclusively under `l10n/`.
3. **SPDX License Header**: Every first-party text/source/CMake/script/workflow/doc file carries `SPDX-License-Identifier: AGPL-3.0-only` within its first 8 lines.
4. **Typed Boundaries & Zero Hidden I/O**: Parse JSON, XML, Matrix, IRCv3, XMPP, and SSE wire payloads once at module boundaries into strongly typed structs/enums/variants. Core, crypto, protocol, agent, and WM modules perform no blocking I/O.
5. **No `#ifdef` Sprawl**: Platform differences live in `src/platform/` overlay files selected by CMake rather than scattered preprocessor conditionals in UI or domain modules.
6. **Deterministic Tests**: Every new parser, state machine, cryptographic primitive, layout algorithm, or permission policy ships with offline unit tests under `tests/`.
