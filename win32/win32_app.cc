// SPDX-License-Identifier: AGPL-3.0-only
// Native Windows x86_64 Win32 GUI shell hosting the full pure C++26
// Progressive Chat engine (Matrix/MatrixRTC, IRCv3, XMPP/OMEMO 2, 8 Agent
// Harnesses + Swarm + SSH/Code-Server/AgyRemote, Voyage theme, and Radio).
#ifndef UNICODE
#define UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "ios_bridge.h"

namespace {

constexpr UINT_PTR kPollTimerId = 101;
constexpr int kIdRoomList = 1001;
constexpr int kIdTimeline = 1002;
constexpr int kIdComposer = 1003;
constexpr int kIdSendBtn = 1004;
constexpr int kIdE2eeBtn = 1005;
constexpr int kIdThemeBtn = 1006;
constexpr int kIdAccentBtn = 1007;
constexpr int kIdRadioPlayBtn = 1008;
constexpr int kIdRadioNextBtn = 1009;
constexpr int kIdLangBtn = 1010;
constexpr int kIdStatusLbl = 1011;
constexpr int kIdRadioLbl = 1012;
constexpr int kIdProxyBtn = 1013;
constexpr int kIdSasBtn = 1014;
constexpr int kIdAgentsBtn = 1015;
constexpr int kIdAcctsBtn = 1016;
constexpr int kIdFindBtn = 1017;
constexpr int kIdHubBtn = 1018;
constexpr int kIdEqBtn = 1019;
constexpr int kIdAdBlockBtn = 1020;
constexpr int kIdPqBtn = 1021;
constexpr int kIdKeymapBtn = 1022;
constexpr int kIdVoiceBtn = 1023;
constexpr int kIdModeBtn = 1024;
constexpr int kIdEmojiBtn = 1025;
constexpr int kIdAttachBtn = 1026;
constexpr const char *kWinVaultKey = "pchat-win32-session-v4";

HWND g_rooms = nullptr;
HWND g_timeline = nullptr;
HWND g_composer = nullptr;
HWND g_status = nullptr;
HWND g_radio_lbl = nullptr;
HWND g_radio_play = nullptr;
HWND g_eq_btn = nullptr;
HWND g_adblock_btn = nullptr;
HWND g_keymap_btn = nullptr;
HWND g_voice_btn = nullptr;
HWND g_mode_btn = nullptr;
HWND g_emoji_btn = nullptr;
HWND g_attach_btn = nullptr;
int g_simulcast_idx = 1;
HFONT g_ui_font = nullptr;
HFONT g_mono_font = nullptr;
HBRUSH g_bg_brush = nullptr;
HBRUSH g_panel_brush = nullptr;
COLORREF g_bg_col = RGB(14, 17, 23);
COLORREF g_panel_col = RGB(22, 27, 34);
COLORREF g_fg_col = RGB(230, 237, 243);
COLORREF g_accent_col = RGB(0, 188, 212);
COLORREF g_green_col = RGB(129, 199, 132);
int g_lang_idx = 0;
int g_account_cycle_idx = 0;

// M194: Dynamic Windows 10/11 Immersive Dark Titlebar via dwmapi.dll (zero extra link libs).
void apply_immersive_dark_titlebar(HWND hwnd, bool dark_mode) {
  HMODULE dwm = ::LoadLibraryW(L"dwmapi.dll");
  if (!dwm)
    return;
  using fn_dwm_set_attr = HRESULT(WINAPI *)(HWND, DWORD, LPCVOID, DWORD);
  auto fn = reinterpret_cast<fn_dwm_set_attr>(::GetProcAddress(dwm, "DwmSetWindowAttribute"));
  if (fn) {
    BOOL val = dark_mode ? TRUE : FALSE;
    // Attribute 20 = DWMWA_USE_IMMERSIVE_DARK_MODE (Win10 20H1+/Win11); fallback 19 for 1903.
    if (FAILED(fn(hwnd, 20u, &val, sizeof(val))))
      (void)fn(hwnd, 19u, &val, sizeof(val));
  }
  ::FreeLibrary(dwm);
}

// Parse up to 16 float levels from `pchat_ios_spectrum_16_json()` without external JSON deps.
std::vector<float> parse_spectrum_bars(const char *json_raw) {
  std::vector<float> bars;
  if (!json_raw || !*json_raw)
    return bars;
  const std::string s(json_raw);
  const auto p = s.find("\"bars\":[");
  if (p == std::string::npos)
    return bars;
  std::size_t i = p + 8u;
  while (i < s.size() && s[i] != ']' && bars.size() < 16u) {
    while (i < s.size() && (s[i] == ' ' || s[i] == ','))
      ++i;
    char *endp = nullptr;
    const float v = std::strtof(s.c_str() + i, &endp);
    if (endp == s.c_str() + i)
      break;
    bars.push_back(v);
    i = static_cast<std::size_t>(endp - s.c_str());
  }
  return bars;
}

std::wstring utf8_to_wide(const char *s) {
  if (!s || !*s)
    return {};
  const int need = ::MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
  if (need <= 1)
    return {};
  std::wstring w(static_cast<std::size_t>(need - 1), L'\0');
  ::MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), need);
  return w;
}

std::string wide_to_utf8(const std::wstring &w) {
  if (w.empty())
    return {};
  const int need = ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                         nullptr, 0, nullptr, nullptr);
  if (need <= 0)
    return {};
  std::string out(static_cast<std::size_t>(need), '\0');
  ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), need,
                        nullptr, nullptr);
  return out;
}

COLORREF argb_to_colorref(uint32_t argb) {
  return RGB((argb >> 16) & 0xFFu, (argb >> 8) & 0xFFu, argb & 0xFFu);
}

std::wstring normalize_crlf(const std::wstring &in) {
  std::wstring out;
  out.reserve(in.size() + 64);
  for (std::size_t i = 0; i < in.size(); ++i) {
    if (in[i] == L'\n' && (i == 0 || in[i - 1] != L'\r'))
      out.push_back(L'\r');
    out.push_back(in[i]);
  }
  return out;
}

std::string session_vault_path() {
  wchar_t base[MAX_PATH]{};
  const DWORD n = ::GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
  std::wstring dir = (n > 0 && n < MAX_PATH) ? std::wstring(base, n) : std::wstring(L".");
  dir += L"\\ProgressiveChat";
  ::CreateDirectoryW(dir.c_str(), nullptr);
  return wide_to_utf8(dir + L"\\session.pcv1");
}

void apply_composer_autocomplete() {
  const int len = ::GetWindowTextLengthW(g_composer);
  if (len <= 0)
    return;
  std::wstring buf(static_cast<std::size_t>(len) + 1u, L'\0');
  ::GetWindowTextW(g_composer, buf.data(), len + 1);
  buf.resize(static_cast<std::size_t>(len));
  const std::string utf8 = wide_to_utf8(buf);
  const char *raw = pchat_ios_autocomplete_candidates_json(utf8.c_str());
  if (!raw || !*raw)
    return;
  const std::string json_s(raw);
  const std::size_t ins_k = json_s.find("\"insert\":\"");
  if (ins_k == std::string::npos)
    return;
  const std::size_t ins_v = ins_k + 10;
  const std::size_t ins_e = json_s.find('"', ins_v);
  if (ins_e == std::string::npos)
    return;
  const std::string ins = json_s.substr(ins_v, ins_e - ins_v);
  std::size_t start = utf8.size();
  while (start > 0 && utf8[start - 1] != ' ' && utf8[start - 1] != '\t')
    --start;
  const std::string next = utf8.substr(0, start) + ins + " ";
  const std::wstring wnext = utf8_to_wide(next.c_str());
  ::SetWindowTextW(g_composer, wnext.c_str());
  ::SendMessageW(g_composer, EM_SETSEL, wnext.size(), wnext.size());
}

void refresh_ui(HWND hwnd) {
  const pchat_ios_palette pal = pchat_ios_current_palette();
  g_bg_col = argb_to_colorref(pal.canvas);
  g_panel_col = argb_to_colorref(pal.toolbar);
  g_fg_col = argb_to_colorref(pal.text_primary);
  g_accent_col = argb_to_colorref(pal.accent);
  g_green_col = argb_to_colorref(pal.thought_green);
  const int canvas_luma = (GetRValue(g_bg_col) + GetGValue(g_bg_col) + GetBValue(g_bg_col)) / 3;
  apply_immersive_dark_titlebar(hwnd, canvas_luma < 128);
  if (g_bg_brush)
    ::DeleteObject(g_bg_brush);
  if (g_panel_brush)
    ::DeleteObject(g_panel_brush);
  g_bg_brush = ::CreateSolidBrush(g_bg_col);
  g_panel_brush = ::CreateSolidBrush(g_panel_col);

  const char *acct = pchat_ios_active_account_label();
  const char *typing = pchat_ios_typing_summary();
  const char *notif = pchat_ios_notifications_summary();
  const char *outbox = pchat_ios_outbox_summary();
  std::string status_line =
      std::string("[") + (acct ? acct : "All") + "] " +
      ((typing && typing[0] != '\0') ? std::string(typing) : std::string(pchat_ios_status_banner()));
  if (notif && std::strstr(notif, "[DND]") != nullptr)
    status_line += " | DND";
  if (outbox && std::strstr(outbox, "Outbox: 0") == nullptr)
    status_line += std::string(" | ") + outbox;
  ::SetWindowTextW(g_status, utf8_to_wide(status_line.c_str()).c_str());

  const std::string radio_line = std::string(pchat_ios_radio_station_name()) + " | " +
                                 pchat_ios_radio_now_playing() + " (" +
                                 std::to_string(pchat_ios_radio_volume_pct()) + "%)";
  ::SetWindowTextW(g_radio_lbl, utf8_to_wide(radio_line.c_str()).c_str());
  ::SetWindowTextW(g_radio_play, pchat_ios_radio_is_playing() ? L"Stop" : L"Play");
  if (g_eq_btn) {
    const std::string eq_lbl = std::string("EQ:") + pchat_ios_eq_preset_name();
    ::SetWindowTextW(g_eq_btn, utf8_to_wide(eq_lbl.c_str()).c_str());
  }
  if (g_adblock_btn) {
    const char *ab = pchat_ios_adblock_summary();
    ::SetWindowTextW(g_adblock_btn,
                     (ab && std::strstr(ab, "AdBlock ON") != nullptr) ? L"Shield:ON" : L"Shield:OFF");
  }
  if (g_keymap_btn) {
    ::SetWindowTextW(g_keymap_btn, utf8_to_wide(pchat_ios_keymap_label()).c_str());
  }
  if (g_mode_btn) {
    ::SetWindowTextW(g_mode_btn, utf8_to_wide(pchat_ios_agent_mode()).c_str());
  }

  const std::wstring tl = normalize_crlf(utf8_to_wide(pchat_ios_rich_timeline_text()));
  ::SetWindowTextW(g_timeline, tl.c_str());

  ::SendMessageW(g_rooms, LB_RESETCONTENT, 0, 0);
  const size_t n = pchat_ios_room_count();
  for (size_t i = 0; i < n; ++i) {
    const std::wstring lbl = utf8_to_wide(pchat_ios_room_label(i));
    ::SendMessageW(g_rooms, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(lbl.c_str()));
  }
  ::SendMessageW(g_rooms, LB_SETCURSEL, static_cast<WPARAM>(pchat_ios_active_room_index()), 0);
  ::InvalidateRect(hwnd, nullptr, TRUE);
}

void submit_composer(HWND hwnd) {
  const int len = ::GetWindowTextLengthW(g_composer);
  if (len <= 0)
    return;
  std::wstring buf(static_cast<std::size_t>(len) + 1u, L'\0');
  ::GetWindowTextW(g_composer, buf.data(), len + 1);
  buf.resize(static_cast<std::size_t>(len));
  const std::string utf8 = wide_to_utf8(buf);
  const char *md_prev = pchat_ios_markdown_preview_json(utf8.c_str());
  if (md_prev && std::strstr(md_prev, "\"secret_warning\":true") != nullptr) {
    const int warn = ::MessageBoxW(
        hwnd,
        L"Secret-Leak Linter detected an API key or private key in your draft.\nSend anyway?",
        L"Progressive Chat Secret-Leak Guard", MB_YESNO | MB_ICONWARNING);
    if (warn != IDYES)
      return;
  }
  pchat_ios_submit_input(utf8.c_str());
  ::SetWindowTextW(g_composer, L"");
  refresh_ui(hwnd);
}

void layout_controls(HWND hwnd) {
  RECT rc{};
  ::GetClientRect(hwnd, &rc);
  const int w = rc.right - rc.left;
  const int h = rc.bottom - rc.top;
  const int side_w = 250;
  const int top_h = 74;
  const int bottom_h = 46;
  const int body_h = (h - top_h - bottom_h > 100) ? (h - top_h - bottom_h) : 100;

  ::MoveWindow(g_status, 12, 8, (w > 670 ? w - 658 : 120), 24, TRUE);
  ::MoveWindow(g_radio_lbl, 316, 42, (w > 860 ? w - 850 : 100), 24, TRUE);
  ::MoveWindow(g_eq_btn, 152, 38, 76, 26, TRUE);
  ::MoveWindow(g_adblock_btn, w - 526, 38, 68, 26, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdHubBtn), w - 452, 38, 54, 26, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdAcctsBtn), w - 392, 38, 62, 26, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdFindBtn), w - 324, 38, 62, 26, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdProxyBtn), w - 256, 38, 64, 26, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdSasBtn), w - 186, 38, 54, 26, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdAgentsBtn), w - 126, 38, 114, 26, TRUE);
  ::MoveWindow(g_rooms, 8, top_h, side_w, body_h, TRUE);
  ::MoveWindow(g_timeline, side_w + 16, top_h, (w - side_w - 24 > 120 ? w - side_w - 24 : 120),
               body_h, TRUE);
  ::MoveWindow(g_attach_btn, 8, top_h + body_h + 8, 30, 30, TRUE);
  ::MoveWindow(g_voice_btn, 42, top_h + body_h + 8, 48, 30, TRUE);
  ::MoveWindow(g_emoji_btn, 94, top_h + body_h + 8, 38, 30, TRUE);
  ::MoveWindow(g_composer, 138, top_h + body_h + 8, (w - 238 > 120 ? w - 238 : 120), 30, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdSendBtn), w - 92, top_h + body_h + 8, 84, 30, TRUE);
  ::MoveWindow(g_mode_btn, w - 634, 6, 66, 26, TRUE);
  ::MoveWindow(g_keymap_btn, w - 562, 6, 68, 26, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdPqBtn), w - 488, 6, 62, 26, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdE2eeBtn), w - 420, 6, 66, 26, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdThemeBtn), w - 348, 6, 74, 26, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdAccentBtn), w - 268, 6, 78, 26, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdLangBtn), w - 184, 6, 76, 26, TRUE);
}

// Milestone 115: Native Win32 5-Tab Workspace Inspector (zero comctl32 dependency, pure user32/gdi32).
HWND g_inspector_wnd = nullptr;
HWND g_inspector_edit = nullptr;
int g_inspector_tab = 0;

constexpr int kInspTabBase = 2100;
constexpr int kInspHitlApprove = 2110;
constexpr int kInspHitlAlways = 2111;
constexpr int kInspHitlDeny = 2112;
constexpr int kInspSnapshot = 2113;
constexpr int kInspRefresh = 2114;
constexpr int kInspClose = 2115;
constexpr int kInspQuickSwitch = 2116;

void refresh_inspector_body() {
  if (!g_inspector_edit)
    return;
  const char *txt = pchat_ios_inspector_tab_text(g_inspector_tab);
  const std::wstring wide = normalize_crlf(utf8_to_wide(txt ? txt : ""));
  ::SetWindowTextW(g_inspector_edit, wide.c_str());
}

LRESULT CALLBACK inspector_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE: {
      static constexpr const wchar_t *kTabTitles[7] = {
          L"Inbox", L"E2EE/MLS", L"Agent/HITL", L"Bridge/WAL", L"Radio/Web", L"VT100",
          L"Matrix SOTA"};
      for (int i = 0; i < 7; ++i) {
        HWND tb = ::CreateWindowExW(
            0, L"BUTTON", kTabTitles[i], WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            10 + i * 108, 10, 102, 28, hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kInspTabBase + i)), nullptr, nullptr);
        if (g_ui_font)
          ::SendMessageW(tb, WM_SETFONT, reinterpret_cast<WPARAM>(g_ui_font), TRUE);
      }
      g_inspector_edit = ::CreateWindowExW(
          WS_EX_CLIENTEDGE, L"EDIT", L"",
          WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY |
              ES_AUTOVSCROLL,
          10, 46, 720, 390, hwnd, nullptr, nullptr, nullptr);
      if (g_mono_font)
        ::SendMessageW(g_inspector_edit, WM_SETFONT, reinterpret_cast<WPARAM>(g_mono_font), TRUE);

      struct btn_spec {
        int id;
        const wchar_t *label;
      };
      static constexpr btn_spec kBtns[6] = {
          {kInspHitlApprove, L"Approve HITL"}, {kInspHitlAlways, L"Always"},
          {kInspHitlDeny, L"Deny HITL"},       {kInspQuickSwitch, L"Quick (Ctrl+K)"},
          {kInspRefresh, L"Refresh"},          {kInspClose, L"Close"}};
      for (int i = 0; i < 6; ++i) {
        HWND b = ::CreateWindowExW(
            0, L"BUTTON", kBtns[i].label, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            10 + i * 120, 444, 114, 28, hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBtns[i].id)), nullptr, nullptr);
        if (g_ui_font)
          ::SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(g_ui_font), TRUE);
      }
      refresh_inspector_body();
      return 0;
    }
    case WM_SIZE: {
      RECT rc{};
      ::GetClientRect(hwnd, &rc);
      const int w = rc.right - rc.left;
      const int h = rc.bottom - rc.top;
      if (g_inspector_edit)
        ::MoveWindow(g_inspector_edit, 10, 46, (w > 40 ? w - 20 : 20), (h > 100 ? h - 96 : 40),
                     TRUE);
      const int by = (h > 44 ? h - 38 : 50);
      static constexpr int kBtnIds[6] = {kInspHitlApprove, kInspHitlAlways, kInspHitlDeny,
                                         kInspQuickSwitch, kInspRefresh,    kInspClose};
      for (int i = 0; i < 6; ++i)
        ::MoveWindow(::GetDlgItem(hwnd, kBtnIds[i]), 10 + i * 120, by, 114, 28, TRUE);
      return 0;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wp);
      if (id >= kInspTabBase && id < kInspTabBase + 7) {
        g_inspector_tab = id - kInspTabBase;
        refresh_inspector_body();
      } else if (id == kInspHitlApprove) {
        (void)pchat_ios_hitl_decide(1);
        refresh_inspector_body();
      } else if (id == kInspHitlAlways) {
        (void)pchat_ios_hitl_decide(2);
        refresh_inspector_body();
      } else if (id == kInspHitlDeny) {
        (void)pchat_ios_hitl_decide(0);
        refresh_inspector_body();
      } else if (id == kInspQuickSwitch) {
        const char *qs = pchat_ios_quick_switch_json("");
        const std::wstring wqs = normalize_crlf(utf8_to_wide(qs ? qs : "{}"));
        ::SetWindowTextW(g_inspector_edit, wqs.c_str());
      } else if (id == kInspSnapshot) {
        (void)pchat_ios_create_snapshot("win32-inspector");
        refresh_inspector_body();
      } else if (id == kInspRefresh) {
        refresh_inspector_body();
      } else if (id == kInspClose) {
        ::ShowWindow(hwnd, SW_HIDE);
      }
      return 0;
    }
    case WM_CLOSE:
      ::ShowWindow(hwnd, SW_HIDE);
      return 0;
    case WM_DESTROY:
      g_inspector_wnd = nullptr;
      g_inspector_edit = nullptr;
      return 0;
    default:
      return ::DefWindowProcW(hwnd, msg, wp, lp);
  }
}

void show_workspace_inspector(HWND owner) {
  static bool registered = false;
  if (!registered) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = inspector_wnd_proc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"ProgressiveChatInspectorWin32";
    ::RegisterClassW(&wc);
    registered = true;
  }
  if (!g_inspector_wnd) {
    g_inspector_wnd = ::CreateWindowExW(
        0, L"ProgressiveChatInspectorWin32",
        L"Workspace Inspector (7 Tabs + Matrix SOTA + VT100 + HITL + WAL)",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 800, 520, owner, nullptr,
        ::GetModuleHandleW(nullptr), nullptr);
  }
  refresh_inspector_body();
  ::ShowWindow(g_inspector_wnd, SW_SHOW);
  ::SetForegroundWindow(g_inspector_wnd);
}

LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE: {
      pchat_ios_engine_init();
      (void)pchat_ios_restore_session(session_vault_path().c_str(), kWinVaultKey);
      g_ui_font = ::CreateFontW(16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
      g_mono_font = ::CreateFontW(16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                  FIXED_PITCH | FF_MODERN, L"Consolas");

      auto mk = [&](const wchar_t *cls, const wchar_t *txt, DWORD style, int x, int y, int w,
                    int h, int id, HFONT font) {
        HWND c = ::CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style, x, y, w, h, hwnd,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr,
                                   nullptr);
        if (font)
          ::SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        return c;
      };

      g_status = mk(L"STATIC", L"Progressive Chat", SS_LEFT, 12, 8, 430, 24, kIdStatusLbl, g_ui_font);
      g_mode_btn = mk(L"BUTTON", L"build", BS_PUSHBUTTON, 486, 6, 66, 26, kIdModeBtn, g_ui_font);
      g_keymap_btn = mk(L"BUTTON", L"DEFAULT", BS_PUSHBUTTON, 558, 6, 68, 26, kIdKeymapBtn, g_ui_font);
      mk(L"BUTTON", L"PQ Test", BS_PUSHBUTTON, 632, 6, 62, 26, kIdPqBtn, g_ui_font);
      mk(L"BUTTON", L"E2EE", BS_PUSHBUTTON, 700, 6, 66, 26, kIdE2eeBtn, g_ui_font);
      mk(L"BUTTON", L"Theme", BS_PUSHBUTTON, 772, 6, 74, 26, kIdThemeBtn, g_ui_font);
      mk(L"BUTTON", L"Accent", BS_PUSHBUTTON, 852, 6, 78, 26, kIdAccentBtn, g_ui_font);
      mk(L"BUTTON", L"Lang", BS_PUSHBUTTON, 936, 6, 76, 26, kIdLangBtn, g_ui_font);

      g_radio_play = mk(L"BUTTON", L"Play", BS_PUSHBUTTON, 12, 38, 64, 26, kIdRadioPlayBtn, g_ui_font);
      mk(L"BUTTON", L"Next", BS_PUSHBUTTON, 82, 38, 64, 26, kIdRadioNextBtn, g_ui_font);
      g_eq_btn = mk(L"BUTTON", L"EQ:flat", BS_PUSHBUTTON, 152, 38, 76, 26, kIdEqBtn, g_ui_font);
      g_radio_lbl = mk(L"STATIC", L"Progressive Radio", SS_LEFT, 316, 42, 300, 24, kIdRadioLbl,
                       g_ui_font);
      g_adblock_btn = mk(L"BUTTON", L"Shield:ON", BS_PUSHBUTTON, 594, 38, 68, 26, kIdAdBlockBtn, g_ui_font);
      mk(L"BUTTON", L"Hub", BS_PUSHBUTTON, 668, 38, 54, 26, kIdHubBtn, g_ui_font);
      mk(L"BUTTON", L"Accts", BS_PUSHBUTTON, 728, 38, 62, 26, kIdAcctsBtn, g_ui_font);
      mk(L"BUTTON", L"Find", BS_PUSHBUTTON, 796, 38, 62, 26, kIdFindBtn, g_ui_font);
      mk(L"BUTTON", L"Proxy", BS_PUSHBUTTON, 864, 38, 64, 26, kIdProxyBtn, g_ui_font);
      mk(L"BUTTON", L"SAS", BS_PUSHBUTTON, 934, 38, 54, 26, kIdSasBtn, g_ui_font);
      mk(L"BUTTON", L"AGENTS.md", BS_PUSHBUTTON, 994, 38, 114, 26, kIdAgentsBtn, g_ui_font);

      g_rooms = mk(L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | LBS_NOTIFY, 8, 74, 250, 560,
                   kIdRoomList, g_ui_font);
      g_timeline = mk(L"EDIT", L"", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                      266, 74, 830, 560, kIdTimeline, g_mono_font);
      g_attach_btn = mk(L"BUTTON", L"+", BS_PUSHBUTTON, 8, 642, 30, 30, kIdAttachBtn, g_ui_font);
      g_voice_btn = mk(L"BUTTON", L"Mic", BS_PUSHBUTTON, 42, 642, 48, 30, kIdVoiceBtn, g_ui_font);
      g_emoji_btn = mk(L"BUTTON", L":)", BS_PUSHBUTTON, 94, 642, 38, 30, kIdEmojiBtn, g_ui_font);
      g_composer = mk(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 138, 642, 860, 30, kIdComposer,
                      g_ui_font);
      mk(L"BUTTON", L"Send", BS_DEFPUSHBUTTON, 1006, 642, 84, 30, kIdSendBtn, g_ui_font);

      ::SetTimer(hwnd, kPollTimerId, 150, nullptr);
      layout_controls(hwnd);
      refresh_ui(hwnd);
      return 0;
    }
    case WM_SIZE:
      layout_controls(hwnd);
      return 0;
    case WM_TIMER:
      if (wp == kPollTimerId && (pchat_ios_poll_worker() || pchat_ios_radio_is_playing()))
        refresh_ui(hwnd);
      return 0;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC hdc = ::BeginPaint(hwnd, &ps);
      // M194: Render live 8-bar GDI FFT audio spectrum visualizer between EQ button and Radio label.
      const auto bars = parse_spectrum_bars(pchat_ios_spectrum_16_json());
      HBRUSH br_accent = ::CreateSolidBrush(g_accent_col);
      HBRUSH br_green = ::CreateSolidBrush(g_green_col);
      for (std::size_t bi = 0; bi < 8u; ++bi) {
        const float lvl = (bi * 2u < bars.size()) ? bars[bi * 2u] : 0.12f;
        int bh = static_cast<int>(lvl * 22.0f);
        if (bh < 3) bh = 3;
        if (bh > 22) bh = 22;
        RECT r{static_cast<LONG>(236 + bi * 9), static_cast<LONG>(62 - bh),
               static_cast<LONG>(242 + bi * 9), 62};
        ::FillRect(hdc, &r, (lvl > 0.55f) ? br_accent : br_green);
      }
      ::DeleteObject(br_accent);
      ::DeleteObject(br_green);
      ::EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
      HDC hdc = reinterpret_cast<HDC>(wp);
      ::SetTextColor(hdc, g_fg_col);
      ::SetBkColor(hdc, g_panel_col);
      return reinterpret_cast<LRESULT>(g_panel_brush ? g_panel_brush
                                                     : ::GetStockObject(BLACK_BRUSH));
    }
    case WM_ERASEBKGND: {
      HDC hdc = reinterpret_cast<HDC>(wp);
      RECT rc{};
      ::GetClientRect(hwnd, &rc);
      ::FillRect(hdc, &rc, g_bg_brush ? g_bg_brush : static_cast<HBRUSH>(::GetStockObject(BLACK_BRUSH)));
      return 1;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wp);
      const int code = HIWORD(wp);
      if (id == kIdSendBtn) {
        submit_composer(hwnd);
      } else if (id == kIdRoomList && code == LBN_SELCHANGE) {
        const LRESULT idx = ::SendMessageW(g_rooms, LB_GETCURSEL, 0, 0);
        if (idx >= 0) {
          pchat_ios_select_room(static_cast<size_t>(idx));
          refresh_ui(hwnd);
        }
      } else if (id == kIdE2eeBtn) {
        const std::wstring diag = utf8_to_wide(pchat_ios_run_e2ee_diagnostics());
        ::MessageBoxW(hwnd, diag.c_str(), L"E2EE & Transport Security (0% Rust)", MB_OK);
        refresh_ui(hwnd);
      } else if (id == kIdThemeBtn) {
        pchat_ios_cycle_theme();
        refresh_ui(hwnd);
      } else if (id == kIdAccentBtn) {
        pchat_ios_cycle_accent();
        refresh_ui(hwnd);
      } else if (id == kIdRadioPlayBtn) {
        pchat_ios_radio_toggle_play();
        refresh_ui(hwnd);
      } else if (id == kIdRadioNextBtn) {
        pchat_ios_radio_next();
        refresh_ui(hwnd);
      } else if (id == kIdLangBtn) {
        static constexpr const char *kLangCmds[5] = {
            "/lang en", "/lang de", "/lang ru", "/lang es", "/lang fr"};
        g_lang_idx = (g_lang_idx + 1) % 5;
        pchat_ios_submit_input(kLangCmds[g_lang_idx]);
        refresh_ui(hwnd);
      } else if (id == kIdProxyBtn) {
        pchat_ios_cycle_proxy();
        refresh_ui(hwnd);
      } else if (id == kIdSasBtn) {
        (void)pchat_ios_sas_modal_action("open_sas", "@peer:matrix.org");
        const std::wstring preview = utf8_to_wide(pchat_ios_run_sas_step(-1));
        const std::wstring msg =
            L"Compare these SAS v1 emojis and decimals with peer:\n\n" + preview +
            L"\n\nYes = They Match (Cross-Sign)\nNo = Mismatch (Blacklist)";
        const int ans = ::MessageBoxW(hwnd, msg.c_str(), L"Matrix SAS v1 & 4S Verification",
                                      MB_YESNOCANCEL | MB_ICONQUESTION);
        if (ans == IDYES)
          (void)pchat_ios_sas_modal_action("confirm_match", "");
        else if (ans == IDNO)
          (void)pchat_ios_sas_modal_action("cancel_mismatch", "");
        refresh_ui(hwnd);
      } else if (id == kIdAgentsBtn) {
        pchat_ios_init_agents_workspace();
        refresh_ui(hwnd);
      } else if (id == kIdAcctsBtn) {
        static constexpr const char *kAccts[] = {"all", "matrix-main", "irc-libera", "xmpp-main"};
        g_account_cycle_idx = (g_account_cycle_idx + 1) % 4;
        pchat_ios_select_account(kAccts[g_account_cycle_idx]);
        refresh_ui(hwnd);
      } else if (id == kIdFindBtn) {
        const int len = ::GetWindowTextLengthW(g_composer);
        std::string query;
        if (len > 0) {
          std::wstring buf(static_cast<std::size_t>(len) + 1u, L'\0');
          ::GetWindowTextW(g_composer, buf.data(), len + 1);
          buf.resize(static_cast<std::size_t>(len));
          query = wide_to_utf8(buf);
        }
        const std::string res_json = pchat_ios_search_timeline_json(query.c_str());
        const std::string exp_txt = pchat_ios_export_active_room(1);
        std::string preview = "Query: '" + (query.empty() ? std::string("all") : query) +
                              "'\n\nSearch JSON:\n" + res_json.substr(0, 420) +
                              "\n\nExport TXT preview:\n" + exp_txt.substr(0, 360);
        const std::wstring wmsg = utf8_to_wide(preview.c_str());
        ::MessageBoxW(hwnd, wmsg.c_str(), L"Timeline Search & Room Export", MB_OK);
      } else if (id == kIdHubBtn) {
        show_workspace_inspector(hwnd);
        refresh_ui(hwnd);
      } else if (id == kIdEqBtn) {
        (void)pchat_ios_eq_cycle_preset();
        refresh_ui(hwnd);
      } else if (id == kIdAdBlockBtn) {
        (void)pchat_ios_adblock_toggle();
        refresh_ui(hwnd);
      } else if (id == kIdKeymapBtn) {
        (void)pchat_ios_keymap_cycle();
        refresh_ui(hwnd);
      } else if (id == kIdVoiceBtn) {
        const int rec = pchat_ios_voice_record_toggle();
        ::SetWindowTextW(g_voice_btn, rec ? L"REC" : L"Mic");
        refresh_ui(hwnd);
      } else if (id == kIdPqBtn) {
        const std::wstring pq = utf8_to_wide(pchat_ios_pq_run_self_test());
        ::MessageBoxW(hwnd, pq.c_str(), L"Post-Quantum Hybrid E2EE Self-Test", MB_OK);
        refresh_ui(hwnd);
      } else if (id == kIdModeBtn) {
        (void)pchat_ios_cycle_agent_mode();
        refresh_ui(hwnd);
      } else if (id == kIdEmojiBtn) {
        (void)pchat_ios_pick_emoji(":rocket:");
        refresh_ui(hwnd);
      } else if (id == kIdAttachBtn) {
        (void)pchat_ios_stage_attachment("capture_win32.png", 58000, 1);
        const std::wstring tray = utf8_to_wide(pchat_ios_attachment_tray_json());
        ::MessageBoxW(hwnd, tray.c_str(), L"E2EE Attachment Staging Tray (Ctrl+U)", MB_OK);
        refresh_ui(hwnd);
      }
      return 0;
    }
    case WM_DESTROY:
      (void)pchat_ios_save_session(session_vault_path().c_str(), kWinVaultKey);
      ::KillTimer(hwnd, kPollTimerId);
      if (g_bg_brush) ::DeleteObject(g_bg_brush);
      if (g_panel_brush) ::DeleteObject(g_panel_brush);
      if (g_ui_font) ::DeleteObject(g_ui_font);
      if (g_mono_font) ::DeleteObject(g_mono_font);
      ::PostQuitMessage(0);
      return 0;
    default:
      return ::DefWindowProcW(hwnd, msg, wp, lp);
  }
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
  WNDCLASSW wc{};
  wc.lpfnWndProc = main_wnd_proc;
  wc.hInstance = hInst;
  wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = L"ProgressiveChatWin32";
  ::RegisterClassW(&wc);

  HWND hwnd = ::CreateWindowExW(
      0, wc.lpszClassName, L"Progressive Chat (Pure C++26 | Windows x86_64)",
      WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1120, 720, nullptr, nullptr, hInst,
      nullptr);
  if (!hwnd)
    return 1;
  ::ShowWindow(hwnd, nCmdShow);
  ::UpdateWindow(hwnd);

  MSG msg{};
  while (::GetMessageW(&msg, nullptr, 0, 0)) {
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN && ::GetFocus() == g_composer) {
      submit_composer(hwnd);
      continue;
    }
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB && ::GetFocus() == g_composer) {
      apply_composer_autocomplete();
      continue;
    }
    if (msg.message == WM_KEYDOWN && (::GetKeyState(VK_CONTROL) & 0x8000) != 0) {
      if (msg.wParam == 'K') {
        const std::size_t n = pchat_ios_room_count();
        if (n > 0) {
          pchat_ios_select_room((pchat_ios_active_room_index() + 1u) % n);
          refresh_ui(hwnd);
        }
        continue;
      }
      if (msg.wParam == 'T') {
        pchat_ios_cycle_theme();
        refresh_ui(hwnd);
        continue;
      }
      if (msg.wParam == 'E') {
        (void)pchat_ios_eq_cycle_preset();
        refresh_ui(hwnd);
        continue;
      }
      if (msg.wParam == 'H') {
        show_workspace_inspector(hwnd);
        continue;
      }
      if (msg.wParam == 'M') {
        (void)pchat_ios_cycle_agent_mode();
        refresh_ui(hwnd);
        continue;
      }
      if (msg.wParam == 'U') {
        (void)pchat_ios_stage_attachment("capture_win32.png", 58000, 1);
        const std::wstring tray = utf8_to_wide(pchat_ios_attachment_tray_json());
        ::MessageBoxW(hwnd, tray.c_str(), L"E2EE Attachment Staging Tray (Ctrl+U)", MB_OK);
        refresh_ui(hwnd);
        continue;
      }
      if (msg.wParam == 'G') {
        static constexpr const char *kLayers[3] = {"q", "h", "f"};
        g_simulcast_idx = (g_simulcast_idx + 1) % 3;
        (void)pchat_ios_call_set_simulcast(kLayers[g_simulcast_idx]);
        const std::string msg_s = std::string("Spaces:\n") + pchat_ios_space_tree_json() +
                                  "\n\nCall Grid:\n" + pchat_ios_call_grid_json();
        const std::wstring wmsg = utf8_to_wide(msg_s.c_str());
        ::MessageBoxW(hwnd, wmsg.c_str(), L"Nested Spaces & MatrixRTC Simulcast (Ctrl+G)", MB_OK);
        refresh_ui(hwnd);
        continue;
      }
      if (msg.wParam == 'N') {
        const std::string wiz = pchat_ios_connect_wizard_json("matrix");
        const int ans = ::MessageBoxW(
            hwnd,
            utf8_to_wide(("Multi-Protocol & AI Connect Wizard (Ctrl+N)\n\n" + wiz.substr(0, 420) +
                          "\n\nYes = Apply DeepSeek Reasoner Harness\nNo = Enable Tor SOCKS5h Proxy")
                             .c_str())
                .c_str(),
            L"Progressive Chat Connect Wizard", MB_YESNOCANCEL | MB_ICONINFORMATION);
        if (ans == IDYES)
          (void)pchat_ios_connect_wizard_apply("ai_deepseek");
        else if (ans == IDNO)
          (void)pchat_ios_connect_wizard_apply("proxy_tor");
        refresh_ui(hwnd);
        continue;
      }
      if (msg.wParam == 'L') {
        (void)pchat_ios_open_media_lightbox("");
        const std::string lb = pchat_ios_media_lightbox_json();
        const std::string sbs = pchat_ios_side_by_side_diff_json();
        const std::string body = "Media Lightbox:\n" + lb.substr(0, 260) +
                                 "\n\nSide-by-Side Diff:\n" + sbs.substr(0, 320);
        ::MessageBoxW(hwnd, utf8_to_wide(body.c_str()).c_str(),
                      L"Media Lightbox & Side-by-Side Diff (Ctrl+L)", MB_OK);
        (void)pchat_ios_lightbox_action("close");
        continue;
      }
      if (msg.wParam == 'R') {
        const std::string rs = pchat_ios_room_settings_json("");
        const int ans = ::MessageBoxW(
            hwnd,
            utf8_to_wide(("Room Settings & E2EE Shield (Ctrl+R)\n\n" + rs.substr(0, 420) +
                          "\n\nYes = Toggle MSC3414 Encrypted State\nNo = Cycle Join Rule")
                             .c_str())
                .c_str(),
            L"Matrix Room Settings & E2EE Shield", MB_YESNOCANCEL | MB_ICONINFORMATION);
        if (ans == IDYES)
          (void)pchat_ios_room_settings_action("toggle_enc_state", "");
        else if (ans == IDNO)
          (void)pchat_ios_room_settings_action("cycle_join_rule", "");
        refresh_ui(hwnd);
        continue;
      }
      if (msg.wParam == 'B') {
        const std::string cur = pchat_ios_rtc_bar_json();
        const int ans = ::MessageBoxW(
            hwnd,
            utf8_to_wide(("MatrixRTC SFrame Call Bar (Ctrl+B)\n\n" + cur.substr(0, 420) +
                          "\n\nYes = Join / Ratchet SFrame Epoch\nNo = Leave Call")
                             .c_str())
                .c_str(),
            L"MatrixRTC Live Call Bar", MB_YESNOCANCEL | MB_ICONINFORMATION);
        if (ans == IDYES) {
          if (cur.find("\"active\":true") != std::string::npos)
            (void)pchat_ios_rtc_bar_action("ratchet", "");
          else
            (void)pchat_ios_rtc_bar_action("join", "");
        } else if (ans == IDNO) {
          (void)pchat_ios_rtc_bar_action("leave", "");
        }
        refresh_ui(hwnd);
        continue;
      }
      if (msg.wParam == 'J') {
        const std::string td = pchat_ios_open_thread("", "$root");
        const std::string sp = pchat_ios_space_hierarchy_json();
        const std::string body =
            "Thread Drawer:\n" + td.substr(0, 260) + "\n\nSpace Hierarchy:\n" + sp.substr(0, 260);
        ::MessageBoxW(hwnd, utf8_to_wide(body.c_str()).c_str(),
                      L"Thread Drawer & Spaces Hierarchy (Ctrl+J)", MB_OK);
        refresh_ui(hwnd);
        continue;
      }
    }
    ::TranslateMessage(&msg);
    ::DispatchMessageW(&msg);
  }
  return static_cast<int>(msg.wParam);
}
