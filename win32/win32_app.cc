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
#include <commdlg.h>
#include <shellapi.h>

#include <cstdlib>
#include <cstring>
#include <cwchar>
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
constexpr int kIdCtxLbl = 1027;
constexpr int kIdCtxSendFiles = 1028;
constexpr int kIdCtxCancel = 1029;
constexpr int kIdSpaceBtn = 1030;
constexpr int kIdUiModeBtn = 1031;
constexpr int kIdPalTopBtn = 1032;
constexpr int kIdConnectTopBtn = 1033;
constexpr int kIdRadioToggleBtn = 1034;
constexpr int kIdPrefsTopBtn = 1035;
constexpr int kIdRoomFilterEdit = 1036;
constexpr int kIdRoomHdrLbl = 1037;
constexpr int kIdHdrOlderBtn = 1038;
constexpr int kIdHdrSearchBtn = 1039;
constexpr int kIdHdrRoomBtn = 1040;
constexpr int kIdHdrWorkbenchBtn = 1041;
constexpr int kIdJumpLatestBtn = 1042;
constexpr int kIdAcChip0 = 1043;
constexpr int kIdStickerBtn = 1044;
constexpr int kCtxMenuReact = 3101;
constexpr int kCtxMenuReply = 3102;
constexpr int kCtxMenuEdit = 3103;
constexpr int kCtxMenuThread = 3104;
constexpr int kCtxMenuPin = 3105;
constexpr int kCtxMenuCopy = 3106;
constexpr int kCtxMenuSource = 3107;
constexpr int kCtxMenuRedact = 3108;
constexpr int kCtxMenuCopyCode = 3109;
constexpr int kCtxMenuThinking = 3110;
constexpr int kCtxMenuVote1 = 3111;
constexpr int kCtxMenuVote2 = 3112;
constexpr int kCtxMenuNewPoll = 3113;
constexpr int kCtxMenuPlayVoice = 3114;
constexpr int kCtxMenuHitlApprove = 3115;
constexpr int kCtxMenuHitlAlways = 3116;
constexpr int kCtxMenuHitlDeny = 3117;
constexpr int kCtxMenuDiffApply = 3118;
constexpr int kCtxMenuRetrySend = 3122;
constexpr int kCtxMenuDiscardSend = 3123;
constexpr int kCtxMenuDiffDiscard = 3119;
constexpr UINT kTrayCallbackMsg = WM_APP + 42;
constexpr UINT kTrayIconId = 7001;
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
HWND g_ctx_lbl = nullptr;
HWND g_ctx_send_files = nullptr;
HWND g_ctx_cancel = nullptr;
HWND g_space_btn = nullptr;
HWND g_ui_mode_btn = nullptr;
HWND g_radio_toggle_btn = nullptr;
HWND g_radio_next_btn = nullptr;
HWND g_room_filter = nullptr;
// M356: live autocomplete suggestion strip above the Win32 composer.
HWND g_ac_chips[4] = {nullptr, nullptr, nullptr, nullptr};
std::string g_ac_chip_inserts[4];
bool g_ac_chip_replace[4] = {false, false, false, false};
HWND g_room_hdr_lbl = nullptr;
HWND g_hdr_older_btn = nullptr;
HWND g_hdr_search_btn = nullptr;
HWND g_hdr_room_btn = nullptr;
HWND g_hdr_wb_btn = nullptr;
HWND g_jump_latest_btn = nullptr;
bool g_radio_visible = false;
size_t g_last_bubble_count = 0;
bool g_force_scroll_bottom = true;
size_t g_space_cycle_idx = 0;
int g_simulcast_idx = 1;
HFONT g_ui_font = nullptr;
HFONT g_bold_font = nullptr;
HFONT g_mono_font = nullptr;
HBRUSH g_bg_brush = nullptr;
HBRUSH g_panel_brush = nullptr;
COLORREF g_bg_col = RGB(14, 17, 23);
COLORREF g_panel_col = RGB(22, 27, 34);
COLORREF g_fg_col = RGB(230, 237, 243);
COLORREF g_accent_col = RGB(0, 188, 212);
COLORREF g_green_col = RGB(129, 199, 132);
int g_account_cycle_idx = 0;

// M285: Parsed native bubble cell row for Win32 owner-draw GDI message bubbles.
struct win_bubble_row {
  std::string sender_display_name;
  std::string avatar_initials;
  uint32_t avatar_argb = 0xFF00BCD4u;
  std::string body;
  std::string shield_badge;
  std::string delivery_badge;
  std::string time_hhmm;
  std::string date_divider;
  std::string footer;
  bool outgoing = false;
  bool compact = false;
  bool edited = false;
  bool unread_divider = false;
  bool is_voice_note = false;
  int shield_level = 3;
  std::string reply_preview_sender;
  std::string reply_preview_snippet;
  bool has_diff_card = false;
  std::string diff_header;
  bool diff_blocked = false;
  std::vector<std::string> diff_lines;
  std::vector<int> voice_bars;
};

std::vector<win_bubble_row> g_bubbles;
// M325: Parsed 2-line Voyage room cell row for Win32 LBS_OWNERDRAWFIXED room list.
struct win_room_row {
  std::string name;
  std::string avatar_initials;
  uint32_t avatar_argb = 0xFF00BCD4u;
  std::string last_preview;
  std::string time_hhmm;
  int unread_count = 0;
  bool encrypted = false;
  // M375: draft indicator parity with macOS and Voyage Skia room lists.
  bool has_draft = false;
};
std::vector<win_room_row> g_room_rows;
std::vector<uint8_t> g_active_wav_buf;
bool g_tray_added = false;
int g_last_tray_unread = -1;
HWND g_main_hwnd = nullptr;
HWND g_login_wnd = nullptr;
HWND g_login_hs = nullptr;
HWND g_login_user = nullptr;
HWND g_login_pass = nullptr;
constexpr int kLoginConnectBtn = 2301;
constexpr int kLoginOidcBtn = 2302;
constexpr int kLoginCancelBtn = 2303;
HWND g_prefs_wnd = nullptr;
HWND g_prefs_exif = nullptr;
HWND g_prefs_dnd = nullptr;
HWND g_prefs_blk = nullptr;
HWND g_prefs_nonfree = nullptr;
HWND g_prefs_lbl = nullptr;
constexpr int kPrefsExifChk = 2401;
constexpr int kPrefsDndChk = 2402;
constexpr int kPrefsBlkChk = 2403;
constexpr int kPrefsRrPrivBtn = 2404;
constexpr int kPrefsRrOffBtn = 2405;
constexpr int kPrefsVimBtn = 2406;
constexpr int kPrefsSaveBtn = 2407;
constexpr int kPrefsNonFreeChk = 2408;
constexpr int kPrefsLangBtn = 2409;
HWND g_pal_wnd = nullptr;
HWND g_pal_edit = nullptr;
HWND g_pal_list = nullptr;
std::vector<std::string> g_pal_targets;
constexpr int kPalEdit = 2501;
constexpr int kPalList = 2502;
constexpr int kPalJumpBtn = 2503;
HWND g_rtools_wnd = nullptr;
HWND g_rtools_lbl = nullptr;
constexpr int kRtCyclePinBtn = 2601;
constexpr int kRtUnpinBtn = 2602;
constexpr int kRtVerifySasBtn = 2603;
constexpr int kRtEncStateBtn = 2604;
constexpr int kRtJoinRuleBtn = 2605;
constexpr int kRtCallBtn = 2606;
HWND g_srch_wnd = nullptr;
HWND g_srch_edit = nullptr;
HWND g_srch_all_chk = nullptr;
HWND g_srch_list = nullptr;
std::vector<int> g_srch_bubble_idxs;
constexpr int kSrchEdit = 2701;
constexpr int kSrchAllChk = 2702;
constexpr int kSrchList = 2703;
constexpr int kSrchJumpBtn = 2704;
HWND g_conn_wnd = nullptr;
HWND g_conn_ep = nullptr;
HWND g_conn_id = nullptr;
HWND g_conn_sec = nullptr;
HWND g_conn_ext = nullptr;
HWND g_conn_lbl = nullptr;
std::string g_conn_proto = "matrix";
constexpr int kConnProtoBase = 2800;
constexpr int kConnApplyBtn = 2810;
HWND g_wb_wnd = nullptr;
HWND g_wb_edit = nullptr;
int g_wb_tab = 2;
constexpr int kWbTabBase = 2900;
constexpr int kWbApproveBtn = 2910;
constexpr int kWbAlwaysBtn = 2911;
constexpr int kWbDenyBtn = 2912;
constexpr int kWbRefreshBtn = 2913;

std::string json_extract_string(const std::string &json, const std::string &key) {
  const std::string pat = "\"" + key + "\":\"";
  const std::size_t p = json.find(pat);
  if (p == std::string::npos)
    return {};
  std::string out;
  for (std::size_t i = p + pat.size(); i < json.size(); ++i) {
    if (json[i] == '\\' && i + 1 < json.size()) {
      const char nx = json[++i];
      if (nx == 'n')
        out.push_back('\n');
      else if (nx == 't')
        out.push_back('\t');
      else
        out.push_back(nx);
    } else if (json[i] == '"') {
      break;
    } else {
      out.push_back(json[i]);
    }
  }
  return out;
}

bool json_extract_bool(const std::string &json, const std::string &key) {
  return json.find("\"" + key + "\":true") != std::string::npos;
}

long long json_extract_int(const std::string &json, const std::string &key, long long def_val = 0) {
  const std::string pat = "\"" + key + "\":";
  const std::size_t p = json.find(pat);
  if (p == std::string::npos)
    return def_val;
  char *endp = nullptr;
  const long long v = std::strtoll(json.c_str() + p + pat.size(), &endp, 10);
  return (endp == json.c_str() + p + pat.size()) ? def_val : v;
}

std::string wide_to_utf8(const std::wstring &w);

// M285: Dynamic shell32.dll hooks (DragAcceptFiles / DragQueryFileW / Shell_NotifyIconW)
// so progressive-chat-win32 requires ZERO extra link libraries beyond user32 & gdi32.
void enable_win32_drag_drop(HWND hwnd) {
  HMODULE sh = ::LoadLibraryW(L"shell32.dll");
  if (!sh)
    return;
  using fn_accept = void(WINAPI *)(HWND, BOOL);
  auto fn = reinterpret_cast<fn_accept>(::GetProcAddress(sh, "DragAcceptFiles"));
  if (fn)
    fn(hwnd, TRUE);
  ::FreeLibrary(sh);
}

void handle_win32_drop_files(HWND hwnd, HDROP hdrop) {
  HMODULE sh = ::LoadLibraryW(L"shell32.dll");
  if (!sh)
    return;
  using fn_query = UINT(WINAPI *)(HDROP, UINT, LPWSTR, UINT);
  using fn_finish = void(WINAPI *)(HDROP);
  auto qfn = reinterpret_cast<fn_query>(::GetProcAddress(sh, "DragQueryFileW"));
  auto ffn = reinterpret_cast<fn_finish>(::GetProcAddress(sh, "DragFinish"));
  if (qfn) {
    const UINT count = qfn(hdrop, 0xFFFFFFFFu, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
      wchar_t path_buf[MAX_PATH]{};
      if (qfn(hdrop, i, path_buf, MAX_PATH) > 0) {
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        uint64_t sz = 0;
        if (::GetFileAttributesExW(path_buf, GetFileExInfoStandard, &fad)) {
          sz = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        }
        (void)pchat_ios_drop_file(wide_to_utf8(path_buf).c_str(), sz);
      }
    }
  }
  if (ffn)
    ffn(hdrop);
  ::FreeLibrary(sh);
  (void)hwnd;
}

void update_win32_tray_icon(HWND hwnd, DWORD action, const std::wstring &tip,
                            const std::wstring &balloon_title = {},
                            const std::wstring &balloon_body = {}) {
  HMODULE sh = ::LoadLibraryW(L"shell32.dll");
  if (!sh)
    return;
  using fn_tray = BOOL(WINAPI *)(DWORD, PNOTIFYICONDATAW);
  auto fn = reinterpret_cast<fn_tray>(::GetProcAddress(sh, "Shell_NotifyIconW"));
  if (fn) {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kTrayCallbackMsg;
    nid.hIcon = ::LoadIconW(nullptr, IDI_APPLICATION);
    wcsncpy(nid.szTip, tip.c_str(), 127);
    if (!balloon_body.empty()) {
      nid.uFlags |= NIF_INFO;
      nid.dwInfoFlags = NIIF_INFO;
      wcsncpy(nid.szInfoTitle, balloon_title.c_str(), 63);
      wcsncpy(nid.szInfo, balloon_body.c_str(), 255);
    }
    (void)fn(action, &nid);
  }
  ::FreeLibrary(sh);
}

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
  // M370: flash the taskbar when unread messages arrive while the window is in the background.
  {
    static unsigned long long s_last_unread = 0;
    const std::string nj = pchat_ios_pending_notifications_json();
    const std::string uc = json_extract_string(nj, "unread_count");
    unsigned long long unread = 0ull;
    for (char ch : uc)
      if (ch >= '0' && ch <= '9')
        unread = unread * 10ull + static_cast<unsigned long long>(ch - '0');
    if (unread > s_last_unread && unread > 0ull && ::GetForegroundWindow() != hwnd) {
      FLASHWINFO fi{};
      fi.cbSize = sizeof(fi);
      fi.hwnd = hwnd;
      fi.dwFlags = FLASHW_TRAY | FLASHW_TIMERNOFG;
      fi.uCount = 3;
      ::FlashWindowEx(&fi);
    }
    s_last_unread = unread;
  }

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
  const std::string drop_json = pchat_ios_dropped_files_json();
  const std::string drop_sum = json_extract_string(drop_json, "summary");
  if (!drop_sum.empty())
    status_line += " | " + drop_sum;
  const char *sync_pill = pchat_ios_sync_pill_label();
  if (sync_pill && *sync_pill)
    status_line += std::string(" | ") + sync_pill;
  ::SetWindowTextW(g_status, utf8_to_wide(status_line.c_str()).c_str());

  // Sync Win32 System Tray balloon on unread notifications.
  const std::string notif_json = pchat_ios_pending_notifications_json();
  const int unread_n = static_cast<int>(json_extract_int(notif_json, "unread_count", 0));
  if (g_tray_added && unread_n != g_last_tray_unread) {
    g_last_tray_unread = unread_n;
    const std::wstring tip = L"Progressive Chat (" + std::to_wstring(unread_n) + L" unread)";
    if (unread_n > 0) {
      update_win32_tray_icon(hwnd, NIM_MODIFY, tip, L"Progressive Chat",
                             L"You have " + std::to_wstring(unread_n) + L" unread notification(s)");
    } else {
      update_win32_tray_icon(hwnd, NIM_MODIFY, tip);
    }
  }

  const std::string radio_line = std::string(pchat_ios_radio_station_name()) + " | " +
                                 pchat_ios_radio_now_playing() + " (" +
                                 std::to_string(pchat_ios_radio_volume_pct()) + "%)";
  ::SetWindowTextW(g_radio_lbl, utf8_to_wide(radio_line.c_str()).c_str());
  ::SetWindowTextW(g_radio_play, pchat_ios_radio_is_playing() ? L"Stop" : L"Play");
  if (HWND lang_btn = ::GetDlgItem(hwnd, kIdLangBtn)) {
    const char *cur_lang = pchat_ios_current_language();
    std::string up = (cur_lang && *cur_lang) ? std::string(cur_lang) : std::string("en");
    for (char &ch : up) {
      if (ch >= 'a' && ch <= 'z')
        ch = static_cast<char>(ch - 'a' + 'A');
    }
    ::SetWindowTextW(lang_btn, utf8_to_wide(up.c_str()).c_str());
    ::InvalidateRect(lang_btn, nullptr, FALSE);
  }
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
  if (g_ui_mode_btn) {
    const char *um = pchat_ios_ui_mode();
    const std::string ul = std::string("Mode: ") + (um && *um ? um : "clean");
    ::SetWindowTextW(g_ui_mode_btn, utf8_to_wide(ul.c_str()).c_str());
  }
  if (g_room_hdr_lbl) {
    const std::string hj = pchat_ios_active_room_header_json();
    const std::string ht = json_extract_string(hj, "title");
    const std::string hs = json_extract_string(hj, "subtitle");
    const char *pres = pchat_ios_presence_badge();
    const std::string pres_s = (pres && *pres) ? (std::string("  --  ") + pres) : std::string{};
    const std::string full = (ht.empty() ? std::string("Progressive Chat") : ht) +
                             (hs.empty() ? std::string{} : ("  --  " + hs)) + pres_s;
    ::SetWindowTextW(g_room_hdr_lbl, utf8_to_wide(full.c_str()).c_str());
  }

  // Smart non-jumping auto-scroll: preserve scroll position if user is reading older history!
  const LRESULT prev_top = ::SendMessageW(g_timeline, LB_GETTOPINDEX, 0, 0);
  const LRESULT prev_cnt = ::SendMessageW(g_timeline, LB_GETCOUNT, 0, 0);
  const bool was_near_bottom = (prev_cnt <= 4) || (prev_top >= prev_cnt - 5);

  // M285/M348: Rebuild Owner-Draw Native Message Bubble rows from shared C ABI.
  g_bubbles.clear();
  ::SendMessageW(g_timeline, LB_RESETCONTENT, 0, 0);
  const size_t bn = pchat_ios_bubble_count();
  g_bubbles.reserve(bn);
  for (size_t i = 0; i < bn; ++i) {
    const std::string bj = pchat_ios_bubble_json(i);
    win_bubble_row r;
    r.sender_display_name = json_extract_string(bj, "sender_display_name");
    r.avatar_initials = json_extract_string(bj, "avatar_initials");
    if (r.avatar_initials.empty())
      r.avatar_initials = "?";
    r.avatar_argb = static_cast<uint32_t>(json_extract_int(bj, "avatar_argb", 0xFF00BCD4LL));
    r.body = json_extract_string(bj, "body");
    r.shield_badge = json_extract_string(bj, "shield_badge");
    r.delivery_badge = json_extract_string(bj, "delivery_badge");
    r.time_hhmm = json_extract_string(bj, "time_hhmm");
    r.date_divider = json_extract_string(bj, "date_divider");
    r.outgoing = json_extract_bool(bj, "outgoing");
    r.compact = json_extract_bool(bj, "compact");
    r.edited = json_extract_bool(bj, "edited");
    r.unread_divider = json_extract_bool(bj, "unread_divider_before");
    r.is_voice_note = json_extract_bool(bj, "is_voice_note");
    r.shield_level = static_cast<int>(json_extract_int(bj, "shield_level", 3));
    r.reply_preview_sender = json_extract_string(bj, "reply_preview_sender");
    r.reply_preview_snippet = json_extract_string(bj, "reply_preview_snippet");
    r.has_diff_card = json_extract_bool(bj, "has_diff_card");
    if (r.has_diff_card) {
      const std::string dst = json_extract_string(bj, "diff_status");
      r.diff_blocked = (dst == "blocked");
      r.diff_header = json_extract_string(bj, "diff_file_path") + "  +" +
                      std::to_string(json_extract_int(bj, "diff_added_lines", 0)) + "/-" +
                      std::to_string(json_extract_int(bj, "diff_removed_lines", 0)) + "  [" +
                      dst + "]";
      if (const std::size_t dp = bj.find("\"diff_lines\":["); dp != std::string::npos) {
        std::size_t cur = dp + 14u;
        while (cur < bj.size() && bj[cur] != ']' && r.diff_lines.size() < 6u) {
          if (bj[cur] == '"') {
            ++cur;
            std::string line;
            while (cur < bj.size() && bj[cur] != '"') {
              if (bj[cur] == '\\' && cur + 1u < bj.size())
                line.push_back(bj[++cur]);
              else
                line.push_back(bj[cur]);
              ++cur;
            }
            if (!line.empty())
              r.diff_lines.push_back(std::move(line));
          }
          ++cur;
        }
      }
    }
    if (r.is_voice_note) {
      if (const std::size_t wp = bj.find("\"voice_waveform\":["); wp != std::string::npos) {
        std::size_t cur = wp + 18u;
        while (cur < bj.size() && bj[cur] != ']' && r.voice_bars.size() < 16u) {
          while (cur < bj.size() && (bj[cur] == ',' || bj[cur] == ' '))
            ++cur;
          char *ep = nullptr;
          const long v = std::strtol(bj.c_str() + cur, &ep, 10);
          if (ep == bj.c_str() + cur)
            break;
          int bh = static_cast<int>((v * 16) / 1024);
          if (bh < 3) bh = 3;
          if (bh > 18) bh = 18;
          r.voice_bars.push_back(bh);
          cur = static_cast<std::size_t>(ep - bj.c_str());
        }
      }
    }
    const long long thr = json_extract_int(bj, "thread_reply_count", 0);
    const std::string mfn = json_extract_string(bj, "media_filename");
    if (const std::size_t rp = bj.find("\"reaction_pills\":["); rp != std::string::npos) {
      const std::size_t re = bj.find(']', rp);
      if (re != std::string::npos && re > rp + 18u) {
        r.footer += bj.substr(rp + 18u, re - (rp + 18u));
      }
    }
    if (thr > 0) {
      if (!r.footer.empty())
        r.footer += " | ";
      r.footer += std::to_string(thr) + " replies";
    }
    if (!mfn.empty()) {
      if (!r.footer.empty())
        r.footer += " | ";
      r.footer += "[Media: " + mfn + "]";
    }
    if (json_extract_bool(bj, "is_poll")) {
      if (!r.footer.empty())
        r.footer += " | ";
      r.footer += "[Poll: " + std::to_string(json_extract_int(bj, "poll_total_votes", 0)) +
                  " votes - Right-click to Vote]";
    }
    if (json_extract_bool(bj, "has_code_block")) {
      if (!r.footer.empty())
        r.footer += " | ";
      r.footer += "[Code - Right-click to Copy]";
    }
    if (json_extract_bool(bj, "is_agent")) {
      if (!r.footer.empty())
        r.footer += " | ";
      r.footer += json_extract_bool(bj, "agent_thinking_expanded") ? "[AI Thinking: Open]"
                                                                  : "[AI Thinking: Folded]";
    }
    if (json_extract_bool(bj, "has_pending_hitl")) {
      if (!r.footer.empty())
        r.footer += " | ";
      r.footer += "[HITL PENDING: " + json_extract_string(bj, "hitl_tool_name") +
                  " - Right-click Approve/Deny]";
    }
    g_bubbles.push_back(r);
    const std::wstring wbody = utf8_to_wide(r.body.c_str());
    ::SendMessageW(g_timeline, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wbody.c_str()));
  }
  if (bn > 0) {
    if (g_force_scroll_bottom || (was_near_bottom && bn != g_last_bubble_count)) {
      ::SendMessageW(g_timeline, LB_SETTOPINDEX, static_cast<WPARAM>(bn - 1u), 0);
      if (g_jump_latest_btn) ::ShowWindow(g_jump_latest_btn, SW_HIDE);
    } else if (prev_top >= 0 && static_cast<size_t>(prev_top) < bn) {
      ::SendMessageW(g_timeline, LB_SETTOPINDEX, static_cast<WPARAM>(prev_top), 0);
      if (g_jump_latest_btn) ::ShowWindow(g_jump_latest_btn, was_near_bottom ? SW_HIDE : SW_SHOW);
    }
  }
  g_force_scroll_bottom = false;
  g_last_bubble_count = bn;

  g_room_rows.clear();
  ::SendMessageW(g_rooms, LB_RESETCONTENT, 0, 0);
  const size_t n = pchat_ios_room_count();
  g_room_rows.reserve(n);
  for (size_t i = 0; i < n; ++i) {
    const std::string rj = pchat_ios_room_row_json(i);
    win_room_row rr;
    rr.name = json_extract_string(rj, "name");
    if (rr.name.empty())
      rr.name = pchat_ios_room_label(i);
    rr.avatar_initials = json_extract_string(rj, "avatar_initials");
    if (rr.avatar_initials.empty())
      rr.avatar_initials = "?";
    rr.avatar_argb = static_cast<uint32_t>(json_extract_int(rj, "avatar_argb", 0xFF00BCD4LL));
    rr.last_preview = json_extract_string(rj, "last_preview");
    rr.time_hhmm = json_extract_string(rj, "time_hhmm");
    rr.unread_count = static_cast<int>(json_extract_int(rj, "unread_count", 0));
    rr.encrypted = json_extract_bool(rj, "encrypted");
    rr.has_draft = json_extract_bool(rj, "has_draft");
    g_room_rows.push_back(rr);
    const std::wstring lbl = utf8_to_wide(rr.name.c_str());
    ::SendMessageW(g_rooms, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(lbl.c_str()));
  }
  ::SendMessageW(g_rooms, LB_SETCURSEL, static_cast<WPARAM>(pchat_ios_active_room_index()), 0);

  // M293: Update Space Filter button, Composer Context Strip & Typing/Receipts bar.
  if (g_space_btn) {
    const size_t spn = pchat_ios_space_count();
    const char *sl = spn > 0 ? pchat_ios_space_label(g_space_cycle_idx % spn) : "All";
    const std::string slbl = std::string("Space: ") + (sl && *sl ? sl : "All");
    ::SetWindowTextW(g_space_btn, utf8_to_wide(slbl.c_str()).c_str());
  }
  if (g_ctx_lbl) {
    const std::string ctx_json = pchat_ios_composer_context_json();
    const bool ctx_active = json_extract_bool(ctx_json, "active");
    const std::string ctx_banner = json_extract_string(ctx_json, "banner");
    const bool has_drop = !drop_sum.empty();
    if (ctx_active && !ctx_banner.empty()) {
      ::SetWindowTextW(g_ctx_lbl, utf8_to_wide(ctx_banner.c_str()).c_str());
      if (g_ctx_cancel) ::ShowWindow(g_ctx_cancel, SW_SHOW);
      if (g_ctx_send_files) ::ShowWindow(g_ctx_send_files, has_drop ? SW_SHOW : SW_HIDE);
    } else if (has_drop) {
      ::SetWindowTextW(g_ctx_lbl, utf8_to_wide(drop_sum.c_str()).c_str());
      if (g_ctx_cancel) ::ShowWindow(g_ctx_cancel, SW_SHOW);
      if (g_ctx_send_files) ::ShowWindow(g_ctx_send_files, SW_SHOW);
    } else {
      const char *tb = pchat_ios_typing_receipts_bar();
      ::SetWindowTextW(g_ctx_lbl, utf8_to_wide(tb ? tb : "").c_str());
      if (g_ctx_cancel) ::ShowWindow(g_ctx_cancel, SW_HIDE);
      if (g_ctx_send_files) ::ShowWindow(g_ctx_send_files, SW_HIDE);
    }
  }
  ::InvalidateRect(hwnd, nullptr, TRUE);
}

void copy_text_to_win32_clipboard(HWND hwnd, const std::string &utf8) {
  const std::wstring w = utf8_to_wide(utf8.c_str());
  if (w.empty() || !::OpenClipboard(hwnd))
    return;
  ::EmptyClipboard();
  const SIZE_T bytes = (w.size() + 1u) * sizeof(wchar_t);
  HGLOBAL hmem = ::GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (hmem) {
    void *ptr = ::GlobalLock(hmem);
    if (ptr) {
      std::memcpy(ptr, w.c_str(), bytes);
      ::GlobalUnlock(hmem);
      ::SetClipboardData(CF_UNICODETEXT, hmem);
    }
  }
  ::CloseClipboard();
}

void pick_win32_disk_file(HWND hwnd) {
  HMODULE hmod = ::LoadLibraryW(L"comdlg32.dll");
  if (!hmod)
    return;
  using get_open_fn = BOOL(WINAPI *)(LPOPENFILENAMEW);
  auto fn = reinterpret_cast<get_open_fn>(::GetProcAddress(hmod, "GetOpenFileNameW"));
  if (fn) {
    wchar_t path_buf[MAX_PATH * 4]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"All Files\0*.*\0Images\0*.png;*.jpg;*.jpeg;*.webp\0\0";
    ofn.lpstrFile = path_buf;
    ofn.nMaxFile = static_cast<DWORD>(sizeof(path_buf) / sizeof(wchar_t));
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (fn(&ofn)) {
      const std::string utf8 = wide_to_utf8(path_buf);
      WIN32_FILE_ATTRIBUTE_DATA fad{};
      uint64_t fsz = 4096u;
      if (::GetFileAttributesExW(path_buf, GetFileExInfoStandard, &fad)) {
        fsz = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) |
              static_cast<uint64_t>(fad.nFileSizeLow);
      }
      (void)pchat_ios_drop_file(utf8.c_str(), fsz);
    }
  }
  ::FreeLibrary(hmod);
}

std::vector<uint8_t> decode_b64_simple(const char *s) {
  std::vector<uint8_t> out;
  if (!s)
    return out;
  static constexpr const char *kTbl =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  int val = 0;
  int valb = -8;
  for (const unsigned char *p = reinterpret_cast<const unsigned char *>(s); *p; ++p) {
    if (*p == '=')
      break;
    const char *f = std::strchr(kTbl, static_cast<char>(*p));
    if (!f)
      continue;
    val = (val << 6) + static_cast<int>(f - kTbl);
    valb += 6;
    if (valb >= 0) {
      out.push_back(static_cast<uint8_t>((val >> valb) & 0xFF));
      valb -= 8;
    }
  }
  return out;
}

void play_win32_wav_base64(const char *b64) {
  HMODULE hmod = ::LoadLibraryW(L"winmm.dll");
  if (!hmod)
    return;
  using play_fn = BOOL(WINAPI *)(LPCWSTR, HMODULE, DWORD);
  auto fn = reinterpret_cast<play_fn>(::GetProcAddress(hmod, "PlaySoundW"));
  if (fn) {
    if (!b64 || !*b64) {
      fn(nullptr, nullptr, 0);
    } else {
      g_active_wav_buf = decode_b64_simple(b64);
      if (g_active_wav_buf.size() >= 44u) {
        constexpr DWORD kSndAsync = 0x0001u;
        constexpr DWORD kSndNodefault = 0x0002u;
        constexpr DWORD kSndMemory = 0x0004u;
        fn(reinterpret_cast<LPCWSTR>(g_active_wav_buf.data()), nullptr,
           kSndMemory | kSndAsync | kSndNodefault);
      }
    }
  }
  ::FreeLibrary(hmod);
}

// M330: Dynamic winmm.dll waveIn live 16kHz mono PCM16 microphone capture (zero extra link libs).
#pragma pack(push, 1)
struct win_wave_format_ex {
  WORD wFormatTag;
  WORD nChannels;
  DWORD nSamplesPerSec;
  DWORD nAvgBytesPerSec;
  WORD nBlockAlign;
  WORD wBitsPerSample;
  WORD cbSize;
};
#pragma pack(pop)

struct win_wave_hdr {
  LPSTR lpData;
  DWORD dwBufferLength;
  DWORD dwBytesRecorded;
  DWORD_PTR dwUser;
  DWORD dwFlags;
  DWORD dwLoops;
  void *lpNext;
  DWORD_PTR reserved;
};

HMODULE g_winmm_rec_mod = nullptr;
HANDLE g_wave_in = nullptr;
win_wave_hdr g_wave_hdr{};
std::vector<int16_t> g_wave_pcm;

bool start_win32_mic_capture() {
  if (g_wave_in)
    return true;
  g_winmm_rec_mod = ::LoadLibraryW(L"winmm.dll");
  if (!g_winmm_rec_mod)
    return false;
  using open_fn = UINT(WINAPI *)(HANDLE *, UINT, const void *, DWORD_PTR, DWORD_PTR, DWORD);
  using prep_fn = UINT(WINAPI *)(HANDLE, void *, UINT);
  using add_fn = UINT(WINAPI *)(HANDLE, void *, UINT);
  using start_fn = UINT(WINAPI *)(HANDLE);
  auto fn_open = reinterpret_cast<open_fn>(::GetProcAddress(g_winmm_rec_mod, "waveInOpen"));
  auto fn_prep = reinterpret_cast<prep_fn>(::GetProcAddress(g_winmm_rec_mod, "waveInPrepareHeader"));
  auto fn_add = reinterpret_cast<add_fn>(::GetProcAddress(g_winmm_rec_mod, "waveInAddBuffer"));
  auto fn_start = reinterpret_cast<start_fn>(::GetProcAddress(g_winmm_rec_mod, "waveInStart"));
  if (!fn_open || !fn_prep || !fn_add || !fn_start)
    return false;
  win_wave_format_ex wfx{1u, 1u, 16000u, 32000u, 2u, 16u, 0u};
  if (fn_open(&g_wave_in, static_cast<UINT>(-1), &wfx, 0, 0, 0) != 0 || !g_wave_in)
    return false;
  g_wave_pcm.assign(16000u * 10u, 0);
  g_wave_hdr = {};
  g_wave_hdr.lpData = reinterpret_cast<LPSTR>(g_wave_pcm.data());
  g_wave_hdr.dwBufferLength = static_cast<DWORD>(g_wave_pcm.size() * sizeof(int16_t));
  if (fn_prep(g_wave_in, &g_wave_hdr, sizeof(g_wave_hdr)) != 0 ||
      fn_add(g_wave_in, &g_wave_hdr, sizeof(g_wave_hdr)) != 0 || fn_start(g_wave_in) != 0) {
    g_wave_in = nullptr;
    return false;
  }
  return true;
}

bool stop_win32_mic_capture_and_send() {
  if (!g_wave_in || !g_winmm_rec_mod)
    return false;
  using simple_fn = UINT(WINAPI *)(HANDLE);
  using unprep_fn = UINT(WINAPI *)(HANDLE, void *, UINT);
  auto fn_stop = reinterpret_cast<simple_fn>(::GetProcAddress(g_winmm_rec_mod, "waveInStop"));
  auto fn_reset = reinterpret_cast<simple_fn>(::GetProcAddress(g_winmm_rec_mod, "waveInReset"));
  auto fn_unprep = reinterpret_cast<unprep_fn>(::GetProcAddress(g_winmm_rec_mod, "waveInUnprepareHeader"));
  auto fn_close = reinterpret_cast<simple_fn>(::GetProcAddress(g_winmm_rec_mod, "waveInClose"));
  if (fn_stop) fn_stop(g_wave_in);
  if (fn_reset) fn_reset(g_wave_in);
  const DWORD recorded_bytes = g_wave_hdr.dwBytesRecorded;
  if (fn_unprep) fn_unprep(g_wave_in, &g_wave_hdr, sizeof(g_wave_hdr));
  if (fn_close) fn_close(g_wave_in);
  g_wave_in = nullptr;
  ::FreeLibrary(g_winmm_rec_mod);
  g_winmm_rec_mod = nullptr;
  const size_t sample_n = std::min<size_t>(recorded_bytes / sizeof(int16_t), g_wave_pcm.size());
  if (sample_n >= 160u)
    return pchat_ios_send_recorded_pcm16_samples(g_wave_pcm.data(), sample_n, 16000u) != 0;
  return false;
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
  {
    const char *rid_now = pchat_ios_active_room_id();
    if (rid_now && *rid_now)
      pchat_ios_store_draft(rid_now, "");
  }
  g_force_scroll_bottom = true;
  refresh_ui(hwnd);
}

void refresh_ac_chips(HWND hwnd) {
  (void)hwnd;
  for (int i = 0; i < 4; ++i) {
    g_ac_chip_inserts[i].clear();
    g_ac_chip_replace[i] = false;
    if (g_ac_chips[i]) {
      ::SetWindowTextW(g_ac_chips[i], L"");
      ::ShowWindow(g_ac_chips[i], SW_HIDE);
    }
  }
  if (!g_ac_chips[0])
    return;
  const int len = ::GetWindowTextLengthW(g_composer);
  if (len <= 0) {
    // M358: empty composer in Agent mode offers one-tap coding prompts.
    const char *mode = pchat_ios_ui_mode();
    if (!mode || std::strcmp(mode, "agent") != 0)
      return;
    const char *prompt_raw = pchat_ios_quick_prompts_json();
    if (!prompt_raw || !*prompt_raw)
      return;
    const std::string prompts_json(prompt_raw);
    std::size_t ppos = 0;
    int pslot = 0;
    while (pslot < 4) {
      const std::size_t obj = prompts_json.find("{\"id\":\"", ppos);
      if (obj == std::string::npos)
        break;
      const std::size_t obj_end = prompts_json.find('}', obj);
      if (obj_end == std::string::npos)
        break;
      const std::string sub = prompts_json.substr(obj, obj_end - obj + 1u);
      const std::string lbl = json_extract_string(sub, "label");
      const std::string txt = json_extract_string(sub, "text");
      ppos = obj_end + 1u;
      if (lbl.empty() || txt.empty())
        continue;
      g_ac_chip_inserts[pslot] = txt;
      g_ac_chip_replace[pslot] = true;
      ::SetWindowTextW(g_ac_chips[pslot], utf8_to_wide(lbl.c_str()).c_str());
      ::ShowWindow(g_ac_chips[pslot], SW_SHOW);
      ++pslot;
    }
    return;
  }
  std::wstring buf(static_cast<std::size_t>(len) + 1u, L'\0');
  ::GetWindowTextW(g_composer, buf.data(), len + 1);
  buf.resize(static_cast<std::size_t>(len));
  const std::string utf8 = wide_to_utf8(buf);
  const char *raw = pchat_ios_autocomplete_candidates_json(utf8.c_str());
  if (!raw || !*raw)
    return;
  const std::string js(raw);
  const std::string marker = "{\"insert\":\"";
  std::size_t pos = 0;
  int slot = 0;
  while (slot < 4) {
    const std::size_t obj = js.find(marker, pos);
    if (obj == std::string::npos)
      break;
    const std::size_t obj_end = js.find('}', obj);
    if (obj_end == std::string::npos)
      break;
    const std::string sub = js.substr(obj, obj_end - obj + 1u);
    const std::string ins = json_extract_string(sub, "insert");
    std::string lbl = json_extract_string(sub, "label");
    if (lbl.empty())
      lbl = ins;
    pos = obj_end + 1u;
    if (ins.empty())
      continue;
    g_ac_chip_inserts[slot] = ins;
    const std::wstring wlbl = utf8_to_wide(lbl.c_str());
    ::SetWindowTextW(g_ac_chips[slot], wlbl.c_str());
    ::ShowWindow(g_ac_chips[slot], SW_SHOW);
    ++slot;
  }
}

void apply_ac_chip(HWND hwnd, int slot) {
  (void)hwnd;
  if (slot < 0 || slot >= 4 || g_ac_chip_inserts[slot].empty())
    return;
  if (g_ac_chip_replace[slot]) {
    const std::wstring full = utf8_to_wide(g_ac_chip_inserts[slot].c_str());
    ::SetWindowTextW(g_composer, full.c_str());
    ::SendMessageW(g_composer, EM_SETSEL, full.size(), full.size());
    refresh_ac_chips(nullptr);
    return;
  }
  std::string utf8;
  const int len = ::GetWindowTextLengthW(g_composer);
  if (len > 0) {
    std::wstring b(static_cast<std::size_t>(len) + 1u, L'\0');
    ::GetWindowTextW(g_composer, b.data(), len + 1);
    b.resize(static_cast<std::size_t>(len));
    utf8 = wide_to_utf8(b);
  }
  std::size_t start = utf8.size();
  while (start > 0 && utf8[start - 1] != ' ' && utf8[start - 1] != '\t')
    --start;
  const std::string next = utf8.substr(0, start) + g_ac_chip_inserts[slot] + " ";
  const std::wstring wnext = utf8_to_wide(next.c_str());
  ::SetWindowTextW(g_composer, wnext.c_str());
  ::SendMessageW(g_composer, EM_SETSEL, wnext.size(), wnext.size());
  refresh_ac_chips(nullptr);
}

void layout_controls(HWND hwnd) {
  RECT rc{};
  ::GetClientRect(hwnd, &rc);
  const int w = rc.right - rc.left;
  const int h = rc.bottom - rc.top;
  const int side_w = 258;
  const bool show_radio = g_radio_visible || (pchat_ios_radio_is_playing() != 0);
  const char *um = pchat_ios_ui_mode();
  const bool is_clean = (!um || std::strcmp(um, "clean") == 0);
  const int top_h = show_radio ? 74 : 40;
  const int hdr_h = 34;
  const int bottom_h = 102;
  const int body_h = (h - top_h - bottom_h > 100) ? (h - top_h - bottom_h) : 100;

  // M348: Clean single-row top bar (Mode + Palette + Connect + Radio + Prefs + Theme).
  ::MoveWindow(g_status, 12, 8, (w > 540 ? w - 532 : 120), 22, TRUE);
  if (g_ui_mode_btn) ::MoveWindow(g_ui_mode_btn, w - 512, 6, 94, 26, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdPalTopBtn), w - 412, 6, 86, 26, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdConnectTopBtn), w - 320, 6, 74, 26, TRUE);
  if (g_radio_toggle_btn) ::MoveWindow(g_radio_toggle_btn, w - 240, 6, 62, 26, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdPrefsTopBtn), w - 172, 6, 60, 26, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdThemeBtn), w - 106, 6, 64, 26, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdLangBtn), w - 36, 6, 28, 26, TRUE);

  // On-demand Radio Bar (hidden until opened or playing).
  const int r_vis = show_radio ? SW_SHOW : SW_HIDE;
  ::ShowWindow(g_radio_play, r_vis);
  if (g_radio_next_btn) ::ShowWindow(g_radio_next_btn, r_vis);
  ::ShowWindow(g_eq_btn, r_vis);
  ::ShowWindow(g_radio_lbl, r_vis);
  ::ShowWindow(g_adblock_btn, r_vis);
  ::ShowWindow(::GetDlgItem(hwnd, kIdHubBtn), r_vis);
  if (show_radio) {
    ::MoveWindow(g_radio_play, 12, 38, 60, 26, TRUE);
    if (g_radio_next_btn) ::MoveWindow(g_radio_next_btn, 78, 38, 60, 26, TRUE);
    ::MoveWindow(g_eq_btn, 144, 38, 74, 26, TRUE);
    ::MoveWindow(g_radio_lbl, 312, 42, (w > 540 ? w - 524 : 100), 22, TRUE);
    ::MoveWindow(g_adblock_btn, w - 200, 38, 78, 26, TRUE);
    ::MoveWindow(::GetDlgItem(hwnd, kIdHubBtn), w - 116, 38, 104, 26, TRUE);
  }

  // Left Sidebar: Filter chats + optional Space button (Pro/Agent) + 2-Line Rooms.
  int side_y = top_h;
  if (g_room_filter) {
    ::MoveWindow(g_room_filter, 8, side_y, side_w, 24, TRUE);
    side_y += 28;
  }
  if (g_space_btn) {
    ::ShowWindow(g_space_btn, is_clean ? SW_HIDE : SW_SHOW);
    if (!is_clean) {
      ::MoveWindow(g_space_btn, 8, side_y, side_w, 24, TRUE);
      side_y += 28;
    }
  }
  const int side_list_h = (top_h + body_h - side_y > 40) ? (top_h + body_h - side_y) : 40;
  ::MoveWindow(g_rooms, 8, side_y, side_w, side_list_h, TRUE);

  // Center Pane: Dedicated 34px Room Header + Bubble Timeline + Jump-to-Latest button.
  const int chat_x = side_w + 16;
  const int chat_w = (w - side_w - 24 > 160) ? (w - side_w - 24) : 160;
  if (g_room_hdr_lbl)
    ::MoveWindow(g_room_hdr_lbl, chat_x, top_h + 6, (chat_w > 320 ? chat_w - 314 : 80), 22, TRUE);
  if (g_hdr_older_btn) ::MoveWindow(g_hdr_older_btn, w - 310, top_h + 4, 62, 26, TRUE);
  if (g_hdr_search_btn) ::MoveWindow(g_hdr_search_btn, w - 242, top_h + 4, 68, 26, TRUE);
  if (g_hdr_room_btn) ::MoveWindow(g_hdr_room_btn, w - 168, top_h + 4, 62, 26, TRUE);
  if (g_hdr_wb_btn) ::MoveWindow(g_hdr_wb_btn, w - 100, top_h + 4, 90, 26, TRUE);
  ::MoveWindow(g_timeline, chat_x, top_h + hdr_h, chat_w,
               (body_h > hdr_h + 40 ? body_h - hdr_h : 40), TRUE);
  if (g_jump_latest_btn)
    ::MoveWindow(g_jump_latest_btn, w - 134, top_h + body_h - 32, 114, 26, TRUE);

  if (g_ac_chips[0]) {
    const int chip_w = (w > 420) ? ((w - 22) / 4) : 90;
    for (int i = 0; i < 4; ++i) {
      if (!g_ac_chips[i])
        continue;
      ::MoveWindow(g_ac_chips[i], 8 + i * (chip_w + 2), top_h + body_h + 2, chip_w, 24, TRUE);
    }
  }
  if (g_ctx_lbl)
    ::MoveWindow(g_ctx_lbl, 8, top_h + body_h + 30, (w > 220 ? w - 208 : 100), 20, TRUE);
  if (g_ctx_send_files)
    ::MoveWindow(g_ctx_send_files, w - 192, top_h + body_h + 28, 92, 24, TRUE);
  if (g_ctx_cancel)
    ::MoveWindow(g_ctx_cancel, w - 92, top_h + body_h + 28, 84, 24, TRUE);
  ::MoveWindow(g_attach_btn, 8, top_h + body_h + 58, 30, 30, TRUE);
  ::MoveWindow(g_voice_btn, 42, top_h + body_h + 58, 48, 30, TRUE);
  ::MoveWindow(g_emoji_btn, 94, top_h + body_h + 58, 32, 30, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdStickerBtn), 128, top_h + body_h + 58, 36, 30, TRUE);
  ::MoveWindow(g_composer, 168, top_h + body_h + 58, (w - 268 > 120 ? w - 268 : 120), 30, TRUE);
  ::MoveWindow(::GetDlgItem(hwnd, kIdSendBtn), w - 92, top_h + body_h + 58, 84, 30, TRUE);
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
// M360: patch navigation inside the Coding Agent Workbench.
constexpr int kWbPrevPatchBtn = 2120;
constexpr int kWbNextPatchBtn = 2121;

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
        // M353: zero raw JSON -- human-readable quick switch targets.
        const char *qs = pchat_ios_human_summary("quick_switch");
        const std::wstring wqs = normalize_crlf(utf8_to_wide(qs && *qs ? qs : "No rooms available"));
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

// M285: Native Win32 Matrix Login Dialog (Homeserver, Username, ES_PASSWORD + OIDC PKCE).
LRESULT CALLBACK login_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE: {
      auto mk = [&](const wchar_t *cls, const wchar_t *txt, DWORD st, int x, int y, int w, int h,
                    int id) {
        HWND c = ::CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | st, x, y, w, h, hwnd,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr,
                                   nullptr);
        if (g_ui_font)
          ::SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_ui_font), TRUE);
        return c;
      };
      mk(L"STATIC", L"Homeserver URL:", SS_LEFT, 14, 14, 120, 22, 0);
      g_login_hs = mk(L"EDIT", L"https://matrix.org", WS_BORDER | ES_AUTOHSCROLL, 140, 12, 260, 24, 0);
      mk(L"STATIC", L"Matrix User ID:", SS_LEFT, 14, 48, 120, 22, 0);
      g_login_user = mk(L"EDIT", L"@user:matrix.org", WS_BORDER | ES_AUTOHSCROLL, 140, 46, 260, 24, 0);
      mk(L"STATIC", L"Password:", SS_LEFT, 14, 82, 120, 22, 0);
      g_login_pass =
          mk(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | ES_PASSWORD, 140, 80, 260, 24, 0);
      mk(L"BUTTON", L"Connect", BS_DEFPUSHBUTTON, 14, 122, 120, 28, kLoginConnectBtn);
      mk(L"BUTTON", L"OIDC PKCE", BS_PUSHBUTTON, 144, 122, 120, 28, kLoginOidcBtn);
      mk(L"BUTTON", L"Cancel", BS_PUSHBUTTON, 280, 122, 120, 28, kLoginCancelBtn);
      return 0;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wp);
      auto get_u8 = [](HWND h) {
        const int len = ::GetWindowTextLengthW(h);
        if (len <= 0)
          return std::string{};
        std::wstring b(static_cast<std::size_t>(len) + 1u, L'\0');
        ::GetWindowTextW(h, b.data(), len + 1);
        b.resize(static_cast<std::size_t>(len));
        return wide_to_utf8(b);
      };
      if (id == kLoginConnectBtn) {
        const std::string hs = get_u8(g_login_hs);
        const std::string u = get_u8(g_login_user);
        const std::string p = get_u8(g_login_pass);
        (void)pchat_ios_login_modal_action("open", hs.c_str());
        (void)pchat_ios_login_modal_action("mode_password", "");
        (void)pchat_ios_login_modal_action("set_homeserver", hs.c_str());
        (void)pchat_ios_login_modal_action("set_username", u.c_str());
        (void)pchat_ios_login_modal_action("set_password", p.c_str());
        if (!hs.empty() && !u.empty() && !p.empty()) {
          const std::string cmd = "/login " + hs + " " + u + " " + p;
          pchat_ios_submit_input(cmd.c_str());
        }
        ::SetWindowTextW(g_login_pass, L"");
        ::ShowWindow(hwnd, SW_HIDE);
      } else if (id == kLoginOidcBtn) {
        const std::string hs = get_u8(g_login_hs);
        (void)pchat_ios_login_modal_action("open", hs.c_str());
        (void)pchat_ios_login_modal_action("mode_oidc", "");
        const std::string cmd = "/oidc " + hs;
        pchat_ios_submit_input(cmd.c_str());
        ::ShowWindow(hwnd, SW_HIDE);
      } else if (id == kLoginCancelBtn) {
        (void)pchat_ios_login_modal_action("close", "");
        ::ShowWindow(hwnd, SW_HIDE);
      }
      return 0;
    }
    case WM_CLOSE:
      ::ShowWindow(hwnd, SW_HIDE);
      return 0;
    default:
      return ::DefWindowProcW(hwnd, msg, wp, lp);
  }
}

void show_login_dialog(HWND owner) {
  static bool registered = false;
  if (!registered) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = login_wnd_proc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"ProgressiveChatLoginWin32";
    ::RegisterClassW(&wc);
    registered = true;
  }
  if (!g_login_wnd) {
    g_login_wnd = ::CreateWindowExW(
        0, L"ProgressiveChatLoginWin32", L"Matrix Live Login (Password / OIDC PKCE | Ctrl+O)",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT, 430, 196, owner,
        nullptr, ::GetModuleHandleW(nullptr), nullptr);
  }
  ::ShowWindow(g_login_wnd, SW_SHOW);
  ::SetForegroundWindow(g_login_wnd);
}

// M325: Real non-blocking Win32 Preferences window with native BS_AUTOCHECKBOX controls.
void sync_prefs_dialog_controls() {
  if (!g_prefs_wnd)
    return;
  const std::string pj = pchat_ios_preferences_json();
  if (g_prefs_exif)
    ::SendMessageW(g_prefs_exif, BM_SETCHECK, json_extract_bool(pj, "strip_exif") ? BST_CHECKED : BST_UNCHECKED, 0);
  if (g_prefs_dnd)
    ::SendMessageW(g_prefs_dnd, BM_SETCHECK, json_extract_bool(pj, "dnd") ? BST_CHECKED : BST_UNCHECKED, 0);
  if (g_prefs_blk)
    ::SendMessageW(g_prefs_blk, BM_SETCHECK, json_extract_bool(pj, "block_unverified") ? BST_CHECKED : BST_UNCHECKED, 0);
  if (g_prefs_nonfree)
    ::SendMessageW(g_prefs_nonfree, BM_SETCHECK, json_extract_bool(pj, "allow_nonfree_push") ? BST_CHECKED : BST_UNCHECKED, 0);
  if (g_prefs_lbl)
    ::SetWindowTextW(g_prefs_lbl, utf8_to_wide(pchat_ios_human_summary("preferences")).c_str());
}

LRESULT CALLBACK prefs_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE: {
      auto mk = [&](const wchar_t *cls, const wchar_t *txt, DWORD st, int x, int y, int w, int h,
                    int id) {
        HWND c = ::CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | st, x, y, w, h, hwnd,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr,
                                   nullptr);
        if (g_ui_font)
          ::SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_ui_font), TRUE);
        return c;
      };
      g_prefs_lbl = mk(L"STATIC", L"", SS_LEFT, 14, 12, 434, 92, 0);
      g_prefs_exif = mk(L"BUTTON", L"Strip EXIF/GPS Metadata on Image Upload", BS_AUTOCHECKBOX,
                        14, 110, 420, 22, kPrefsExifChk);
      g_prefs_dnd = mk(L"BUTTON", L"Do Not Disturb (Silence Notifications)", BS_AUTOCHECKBOX,
                       14, 136, 420, 22, kPrefsDndChk);
      g_prefs_blk = mk(L"BUTTON", L"Block Unverified Devices (Strict E2EE)", BS_AUTOCHECKBOX,
                       14, 162, 420, 22, kPrefsBlkChk);
      g_prefs_nonfree = mk(L"BUTTON",
                           L"Allow Optional Non-Free Push (WNS/APNs/FCM; Off = UnifiedPush)",
                           BS_AUTOCHECKBOX, 14, 188, 434, 22, kPrefsNonFreeChk);
      mk(L"BUTTON", L"RR Private", BS_PUSHBUTTON, 14, 220, 84, 26, kPrefsRrPrivBtn);
      mk(L"BUTTON", L"RR Off", BS_PUSHBUTTON, 104, 220, 68, 26, kPrefsRrOffBtn);
      mk(L"BUTTON", L"Vim", BS_PUSHBUTTON, 178, 220, 64, 26, kPrefsVimBtn);
      mk(L"BUTTON", L"Language", BS_PUSHBUTTON, 248, 220, 92, 26, kPrefsLangBtn);
      mk(L"BUTTON", L"Save Vault", BS_PUSHBUTTON, 346, 220, 98, 26, kPrefsSaveBtn);
      sync_prefs_dialog_controls();
      return 0;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wp);
      if (id == kPrefsExifChk) {
        const bool on = (::SendMessageW(g_prefs_exif, BM_GETCHECK, 0, 0) == BST_CHECKED);
        (void)pchat_ios_preferences_set("strip_exif", on ? "true" : "false");
      } else if (id == kPrefsDndChk) {
        const bool on = (::SendMessageW(g_prefs_dnd, BM_GETCHECK, 0, 0) == BST_CHECKED);
        (void)pchat_ios_preferences_set("dnd", on ? "true" : "false");
      } else if (id == kPrefsBlkChk) {
        const bool on = (::SendMessageW(g_prefs_blk, BM_GETCHECK, 0, 0) == BST_CHECKED);
        (void)pchat_ios_preferences_set("block_unverified", on ? "true" : "false");
      } else if (id == kPrefsNonFreeChk) {
        const bool on = (::SendMessageW(g_prefs_nonfree, BM_GETCHECK, 0, 0) == BST_CHECKED);
        (void)pchat_ios_preferences_set("allow_nonfree_push", on ? "true" : "false");
      } else if (id == kPrefsRrPrivBtn) {
        (void)pchat_ios_preferences_set("read_receipt_mode", "private");
      } else if (id == kPrefsRrOffBtn) {
        (void)pchat_ios_preferences_set("read_receipt_mode", "off");
      } else if (id == kPrefsVimBtn) {
        (void)pchat_ios_preferences_set("keymap", "vim");
      } else if (id == kPrefsLangBtn) {
        (void)pchat_ios_cycle_language();
      } else if (id == kPrefsSaveBtn) {
        (void)pchat_ios_save_session(session_vault_path().c_str(), kWinVaultKey);
      }
      sync_prefs_dialog_controls();
      if (g_main_hwnd)
        refresh_ui(g_main_hwnd);
      return 0;
    }
    case WM_CLOSE:
      ::ShowWindow(hwnd, SW_HIDE);
      return 0;
    default:
      return ::DefWindowProcW(hwnd, msg, wp, lp);
  }
}

void show_prefs_dialog(HWND owner) {
  static bool reg = false;
  if (!reg) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = prefs_wnd_proc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"ProgressiveChatPrefsWin32";
    ::RegisterClassW(&wc);
    reg = true;
  }
  if (!g_prefs_wnd) {
    g_prefs_wnd = ::CreateWindowExW(
        0, L"ProgressiveChatPrefsWin32", L"Preferences & Privacy (Ctrl+,)",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT, 472, 296, owner,
        nullptr, ::GetModuleHandleW(nullptr), nullptr);
  }
  sync_prefs_dialog_controls();
  ::ShowWindow(g_prefs_wnd, SW_SHOW);
  ::SetForegroundWindow(g_prefs_wnd);
}

// M325: Real non-blocking Win32 Command Palette (Ctrl+K) with live fuzzy filtering.
void reload_palette_list() {
  if (!g_pal_list || !g_pal_edit)
    return;
  const int len = ::GetWindowTextLengthW(g_pal_edit);
  std::string query;
  if (len > 0) {
    std::wstring buf(static_cast<std::size_t>(len) + 1u, L'\0');
    ::GetWindowTextW(g_pal_edit, buf.data(), len + 1);
    buf.resize(static_cast<std::size_t>(len));
    query = wide_to_utf8(buf);
  }
  const std::string raw = pchat_ios_quick_switch_json(query.c_str());
  g_pal_targets.clear();
  ::SendMessageW(g_pal_list, LB_RESETCONTENT, 0, 0);
  std::size_t pos = 0;
  while (pos < raw.size() && g_pal_targets.size() < 24u) {
    const std::size_t obj_pos = raw.find("{\"id\":", pos);
    if (obj_pos == std::string::npos)
      break;
    const std::size_t obj_end = raw.find('}', obj_pos);
    if (obj_end == std::string::npos)
      break;
    const std::string sub = raw.substr(obj_pos, obj_end - obj_pos + 1u);
    const std::string id = json_extract_string(sub, "id");
    const std::string kind = json_extract_string(sub, "kind");
    const std::string title = json_extract_string(sub, "title");
    const std::string target = !id.empty() ? id : title;
    if (!target.empty()) {
      g_pal_targets.push_back(target);
      const std::string line = "[" + kind + "] " + (title.empty() ? id : title);
      const std::wstring wline = utf8_to_wide(line.c_str());
      ::SendMessageW(g_pal_list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wline.c_str()));
    }
    pos = obj_end + 1u;
  }
  if (!g_pal_targets.empty())
    ::SendMessageW(g_pal_list, LB_SETCURSEL, 0, 0);
}

LRESULT CALLBACK palette_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE: {
      auto mk = [&](const wchar_t *cls, const wchar_t *txt, DWORD st, int x, int y, int w, int h,
                    int id) {
        HWND c = ::CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | st, x, y, w, h, hwnd,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr,
                                   nullptr);
        if (g_ui_font)
          ::SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_ui_font), TRUE);
        return c;
      };
      g_pal_edit = mk(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 12, 12, 354, 26, kPalEdit);
      mk(L"BUTTON", L"Jump", BS_DEFPUSHBUTTON, 374, 12, 74, 26, kPalJumpBtn);
      g_pal_list = mk(L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | LBS_NOTIFY, 12, 46, 436, 232, kPalList);
      reload_palette_list();
      return 0;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wp);
      const int code = HIWORD(wp);
      if (id == kPalEdit && code == EN_CHANGE) {
        reload_palette_list();
      } else if (id == kPalJumpBtn || (id == kPalList && code == LBN_DBLCLK)) {
        const LRESULT sel = ::SendMessageW(g_pal_list, LB_GETCURSEL, 0, 0);
        if (sel >= 0 && static_cast<size_t>(sel) < g_pal_targets.size()) {
          (void)pchat_ios_quick_switch(g_pal_targets[static_cast<size_t>(sel)].c_str());
        }
        ::ShowWindow(hwnd, SW_HIDE);
        if (g_main_hwnd)
          refresh_ui(g_main_hwnd);
      }
      return 0;
    }
    case WM_CLOSE:
      ::ShowWindow(hwnd, SW_HIDE);
      return 0;
    default:
      return ::DefWindowProcW(hwnd, msg, wp, lp);
  }
}

void show_palette_dialog(HWND owner) {
  static bool reg = false;
  if (!reg) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = palette_wnd_proc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"ProgressiveChatPaletteWin32";
    ::RegisterClassW(&wc);
    reg = true;
  }
  if (!g_pal_wnd) {
    g_pal_wnd = ::CreateWindowExW(
        0, L"ProgressiveChatPaletteWin32", L"Command Palette (Live Fuzzy Search | Ctrl+K)",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT, 474, 326, owner,
        nullptr, ::GetModuleHandleW(nullptr), nullptr);
  }
  ::SetWindowTextW(g_pal_edit, L"");
  reload_palette_list();
  ::ShowWindow(g_pal_wnd, SW_SHOW);
  ::SetForegroundWindow(g_pal_wnd);
  ::SetFocus(g_pal_edit);
}

// M334: Real non-blocking Win32 Room Tools window (Pinned/Members + Room Settings + RTC Call).
void sync_room_tools_dialog() {
  if (!g_rtools_lbl)
    return;
  const std::string body = std::string(pchat_ios_human_summary("room_settings")) + "\n\n" +
                           pchat_ios_human_summary("pinned_members");
  ::SetWindowTextW(g_rtools_lbl, utf8_to_wide(body.c_str()).c_str());
}

LRESULT CALLBACK room_tools_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE: {
      auto mk = [&](const wchar_t *cls, const wchar_t *txt, DWORD st, int x, int y, int w, int h,
                    int id) {
        HWND c = ::CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | st, x, y, w, h, hwnd,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr,
                                   nullptr);
        if (g_ui_font)
          ::SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_ui_font), TRUE);
        return c;
      };
      g_rtools_lbl = mk(L"STATIC", L"", SS_LEFT, 14, 12, 480, 176, 0);
      mk(L"BUTTON", L"Cycle Pin", BS_PUSHBUTTON, 14, 198, 112, 28, kRtCyclePinBtn);
      mk(L"BUTTON", L"Unpin", BS_PUSHBUTTON, 134, 198, 112, 28, kRtUnpinBtn);
      mk(L"BUTTON", L"Verify Peer SAS", BS_PUSHBUTTON, 254, 198, 120, 28, kRtVerifySasBtn);
      mk(L"BUTTON", L"MSC3414 Enc", BS_PUSHBUTTON, 14, 234, 112, 28, kRtEncStateBtn);
      mk(L"BUTTON", L"Cycle Join Rule", BS_PUSHBUTTON, 134, 234, 112, 28, kRtJoinRuleBtn);
      mk(L"BUTTON", L"Join/Rekey Call", BS_PUSHBUTTON, 254, 234, 120, 28, kRtCallBtn);
      sync_room_tools_dialog();
      return 0;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wp);
      if (id == kRtCyclePinBtn) {
        (void)pchat_ios_pinned_bar_action("cycle", "");
      } else if (id == kRtUnpinBtn) {
        (void)pchat_ios_pinned_bar_action("unpin", "");
      } else if (id == kRtVerifySasBtn) {
        (void)pchat_ios_member_action("@peer:matrix.org", "verify_sas");
      } else if (id == kRtEncStateBtn) {
        (void)pchat_ios_room_settings_action("toggle_enc_state", "");
      } else if (id == kRtJoinRuleBtn) {
        (void)pchat_ios_room_settings_action("cycle_join_rule", "");
      } else if (id == kRtCallBtn) {
        const std::string cur = pchat_ios_rtc_bar_json();
        if (cur.find("\"active\":true") != std::string::npos)
          (void)pchat_ios_rtc_bar_action("ratchet", "");
        else
          (void)pchat_ios_rtc_bar_action("join", "");
      }
      sync_room_tools_dialog();
      if (g_main_hwnd)
        refresh_ui(g_main_hwnd);
      return 0;
    }
    case WM_CLOSE:
      ::ShowWindow(hwnd, SW_HIDE);
      return 0;
    default:
      return ::DefWindowProcW(hwnd, msg, wp, lp);
  }
}

void show_room_tools_dialog(HWND owner) {
  static bool reg = false;
  if (!reg) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = room_tools_wnd_proc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"ProgressiveChatRoomToolsWin32";
    ::RegisterClassW(&wc);
    reg = true;
  }
  if (!g_rtools_wnd) {
    g_rtools_wnd = ::CreateWindowExW(
        0, L"ProgressiveChatRoomToolsWin32",
        L"Pinned Messages, Members & Room Settings (Ctrl+P / Ctrl+R)",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT, 514, 312, owner,
        nullptr, ::GetModuleHandleW(nullptr), nullptr);
  }
  sync_room_tools_dialog();
  ::ShowWindow(g_rtools_wnd, SW_SHOW);
  ::SetForegroundWindow(g_rtools_wnd);
}

// M348: Real non-blocking Win32 Live Search & Jump window (replaces raw JSON MessageBox!).
void reload_search_dialog_hits() {
  if (!g_srch_list || !g_srch_edit)
    return;
  const int len = ::GetWindowTextLengthW(g_srch_edit);
  std::string q;
  if (len > 0) {
    std::wstring buf(static_cast<size_t>(len) + 1u, L'\0');
    ::GetWindowTextW(g_srch_edit, buf.data(), len + 1);
    buf.resize(static_cast<size_t>(len));
    q = wide_to_utf8(buf);
  }
  const int all_r = (g_srch_all_chk && ::SendMessageW(g_srch_all_chk, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
  const std::string raw = pchat_ios_search_global_json(q.c_str(), all_r);
  g_srch_bubble_idxs.clear();
  ::SendMessageW(g_srch_list, LB_RESETCONTENT, 0, 0);
  size_t pos = 0;
  while (g_srch_bubble_idxs.size() < 25u) {
    const size_t ob = raw.find("{\"bubble_index\":", pos);
    if (ob == std::string::npos)
      break;
    const size_t ce = raw.find('}', ob);
    if (ce == std::string::npos)
      break;
    const std::string item = raw.substr(ob, ce - ob + 1u);
    const int bidx = static_cast<int>(json_extract_int(item, "bubble_index", 0));
    const std::string snd = json_extract_string(item, "sender");
    const std::string snp = json_extract_string(item, "snippet");
    g_srch_bubble_idxs.push_back(bidx);
    const std::string line = "[#" + std::to_string(bidx) + "] " + snd + ": " + snp;
    ::SendMessageW(g_srch_list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(utf8_to_wide(line.c_str()).c_str()));
    pos = ce + 1u;
  }
}

LRESULT CALLBACK search_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE: {
      auto mk = [&](const wchar_t *cls, const wchar_t *txt, DWORD st, int x, int y, int w, int h, int id) {
        HWND c = ::CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | st, x, y, w, h, hwnd,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
        if (g_ui_font) ::SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_ui_font), TRUE);
        return c;
      };
      g_srch_edit = mk(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 12, 12, 340, 24, kSrchEdit);
      g_srch_all_chk = mk(L"BUTTON", L"All Rooms", BS_AUTOCHECKBOX, 360, 14, 100, 20, kSrchAllChk);
      g_srch_list = mk(L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | LBS_NOTIFY, 12, 44, 448, 210, kSrchList);
      mk(L"BUTTON", L"Jump to Message", BS_DEFPUSHBUTTON, 12, 260, 140, 28, kSrchJumpBtn);
      reload_search_dialog_hits();
      return 0;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wp);
      const int code = HIWORD(wp);
      if ((id == kSrchEdit && code == EN_CHANGE) || id == kSrchAllChk) {
        reload_search_dialog_hits();
      } else if (id == kSrchJumpBtn || (id == kSrchList && code == LBN_DBLCLK)) {
        const LRESULT sel = ::SendMessageW(g_srch_list, LB_GETCURSEL, 0, 0);
        if (sel >= 0 && static_cast<size_t>(sel) < g_srch_bubble_idxs.size()) {
          const int bidx = g_srch_bubble_idxs[static_cast<size_t>(sel)];
          if (bidx >= 0 && static_cast<size_t>(bidx) < g_bubbles.size()) {
            ::SendMessageW(g_timeline, LB_SETCURSEL, static_cast<WPARAM>(bidx), 0);
            ::SendMessageW(g_timeline, LB_SETTOPINDEX, static_cast<WPARAM>(bidx), 0);
          }
          ::ShowWindow(hwnd, SW_HIDE);
        }
      }
      return 0;
    }
    case WM_CLOSE:
      ::ShowWindow(hwnd, SW_HIDE);
      return 0;
    default:
      return ::DefWindowProcW(hwnd, msg, wp, lp);
  }
}

void show_search_dialog(HWND owner) {
  static bool reg = false;
  if (!reg) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = search_wnd_proc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"ProgressiveChatSearchWin32";
    ::RegisterClassW(&wc);
    reg = true;
  }
  if (!g_srch_wnd) {
    g_srch_wnd = ::CreateWindowExW(0, L"ProgressiveChatSearchWin32",
                                   L"Live Search & Jump (Ctrl+F)",
                                   WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT,
                                   CW_USEDEFAULT, 486, 336, owner, nullptr,
                                   ::GetModuleHandleW(nullptr), nullptr);
  }
  reload_search_dialog_hits();
  ::ShowWindow(g_srch_wnd, SW_SHOW);
  ::SetForegroundWindow(g_srch_wnd);
  ::SetFocus(g_srch_edit);
}

// M348: Real non-blocking Win32 Multi-Protocol Live Connect window (Matrix/IRC/XMPP/AI/Proxy).
void sync_connect_dialog_status() {
  if (g_conn_lbl)
    ::SetWindowTextW(g_conn_lbl, utf8_to_wide(pchat_ios_human_summary("connect")).c_str());
}

LRESULT CALLBACK connect_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE: {
      auto mk = [&](const wchar_t *cls, const wchar_t *txt, DWORD st, int x, int y, int w, int h, int id) {
        HWND c = ::CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | st, x, y, w, h, hwnd,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
        if (g_ui_font) ::SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_ui_font), TRUE);
        return c;
      };
      static constexpr const wchar_t *kProtos[5] = {L"Matrix", L"IRCv3", L"XMPP", L"AI Agent", L"Proxy"};
      for (int i = 0; i < 5; ++i)
        mk(L"BUTTON", kProtos[i], BS_PUSHBUTTON, 12 + i * 88, 10, 82, 26, kConnProtoBase + i);
      mk(L"STATIC", L"Endpoint / URL:", SS_LEFT, 12, 48, 110, 20, 0);
      g_conn_ep = mk(L"EDIT", L"https://matrix.org", WS_BORDER | ES_AUTOHSCROLL, 128, 46, 316, 24, 0);
      mk(L"STATIC", L"User / Nick / Prov:", SS_LEFT, 12, 80, 110, 20, 0);
      g_conn_id = mk(L"EDIT", L"@user:matrix.org", WS_BORDER | ES_AUTOHSCROLL, 128, 78, 316, 24, 0);
      mk(L"STATIC", L"Password / Key:", SS_LEFT, 12, 112, 110, 20, 0);
      g_conn_sec = mk(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | ES_PASSWORD, 128, 110, 316, 24, 0);
      mk(L"STATIC", L"Channel / Model:", SS_LEFT, 12, 144, 110, 20, 0);
      g_conn_ext = mk(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 128, 142, 316, 24, 0);
      mk(L"BUTTON", L"Connect Live", BS_DEFPUSHBUTTON, 12, 178, 130, 28, kConnApplyBtn);
      g_conn_lbl = mk(L"STATIC", L"", SS_LEFT, 12, 214, 432, 72, 0);
      sync_connect_dialog_status();
      return 0;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wp);
      if (id >= kConnProtoBase && id < kConnProtoBase + 5) {
        const int idx = id - kConnProtoBase;
        static constexpr const char *kP[5] = {"matrix", "irc", "xmpp", "ai", "proxy"};
        static constexpr const wchar_t *kDefEp[5] = {L"https://matrix.org", L"irc.libera.chat",
                                                     L"conversations.im", L"https://api.openai.com/v1",
                                                     L"127.0.0.1"};
        static constexpr const wchar_t *kDefId[5] = {L"@user:matrix.org", L"pchat_win",
                                                     L"user@conversations.im", L"openai", L"tor"};
        static constexpr const wchar_t *kDefEx[5] = {L"", L"#progressive",
                                                     L"dev@conference.conversations.im", L"gpt-5",
                                                     L"9050"};
        g_conn_proto = kP[idx];
        ::SetWindowTextW(g_conn_ep, kDefEp[idx]);
        ::SetWindowTextW(g_conn_id, kDefId[idx]);
        ::SetWindowTextW(g_conn_ext, kDefEx[idx]);
      } else if (id == kConnApplyBtn) {
        auto rd = [](HWND h) {
          const int l = ::GetWindowTextLengthW(h);
          if (l <= 0) return std::string{};
          std::wstring b(static_cast<size_t>(l) + 1u, L'\0');
          ::GetWindowTextW(h, b.data(), l + 1);
          b.resize(static_cast<size_t>(l));
          return wide_to_utf8(b);
        };
        const std::string ep = rd(g_conn_ep), uid = rd(g_conn_id), sec = rd(g_conn_sec), ext = rd(g_conn_ext);
        if (g_conn_proto == "matrix") {
          if (!ep.empty() && !uid.empty() && !sec.empty()) {
            const std::string cmd = "/login " + ep + " " + uid + " " + sec;
            pchat_ios_submit_input(cmd.c_str());
          }
        } else {
          (void)pchat_ios_multi_connect_apply(g_conn_proto.c_str(), ep.c_str(), uid.c_str(),
                                              sec.c_str(), ext.c_str());
        }
        ::SetWindowTextW(g_conn_sec, L"");
        sync_connect_dialog_status();
        if (g_main_hwnd) refresh_ui(g_main_hwnd);
      }
      return 0;
    }
    case WM_CLOSE:
      ::ShowWindow(hwnd, SW_HIDE);
      return 0;
    default:
      return ::DefWindowProcW(hwnd, msg, wp, lp);
  }
}

void show_connect_dialog(HWND owner) {
  static bool reg = false;
  if (!reg) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = connect_wnd_proc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"ProgressiveChatConnectWin32";
    ::RegisterClassW(&wc);
    reg = true;
  }
  if (!g_conn_wnd) {
    g_conn_wnd = ::CreateWindowExW(0, L"ProgressiveChatConnectWin32",
                                   L"Multi-Protocol Live Connect (Matrix / IRCv3 / XMPP / AI / Proxy)",
                                   WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT,
                                   CW_USEDEFAULT, 472, 336, owner, nullptr,
                                   ::GetModuleHandleW(nullptr), nullptr);
  }
  sync_connect_dialog_status();
  ::ShowWindow(g_conn_wnd, SW_SHOW);
  ::SetForegroundWindow(g_conn_wnd);
}

// M348: Real non-blocking Win32 4-Tab Coding Agent Workbench (Files | Diff | Agent | Room).
void refresh_workbench_dialog() {
  if (!g_wb_edit)
    return;
  static constexpr const char *kTabs[4] = {"files", "diff", "agent", "room"};
  const int ti = (g_wb_tab >= 0 && g_wb_tab < 4) ? g_wb_tab : 2;
  const char *txt = pchat_ios_agent_workbench_text(kTabs[ti]);
  ::SetWindowTextW(g_wb_edit, normalize_crlf(utf8_to_wide(txt ? txt : "")).c_str());
}

LRESULT CALLBACK workbench_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE: {
      static constexpr const wchar_t *kT[4] = {L"Files", L"Diff Review", L"Coding Agent", L"Room Info"};
      for (int i = 0; i < 4; ++i) {
        HWND b = ::CreateWindowExW(0, L"BUTTON", kT[i], WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                   10 + i * 124, 10, 118, 28, hwnd,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(kWbTabBase + i)),
                                   nullptr, nullptr);
        if (g_ui_font) ::SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(g_ui_font), TRUE);
      }
      g_wb_edit = ::CreateWindowExW(
          WS_EX_CLIENTEDGE, L"EDIT", L"",
          WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
          10, 46, 520, 340, hwnd, nullptr, nullptr, nullptr);
      if (g_mono_font) ::SendMessageW(g_wb_edit, WM_SETFONT, reinterpret_cast<WPARAM>(g_mono_font), TRUE);
      struct wb_btn { int id; const wchar_t *lbl; };
      static constexpr wb_btn kB[6] = {
          {kWbApproveBtn, L"Approve HITL"}, {kWbAlwaysBtn, L"Always"},
          {kWbDenyBtn, L"Deny HITL"},       {kWbRefreshBtn, L"Refresh"},
          {kWbPrevPatchBtn, L"< Patch"},    {kWbNextPatchBtn, L"Patch >"}};
      for (int i = 0; i < 6; ++i) {
        HWND b = ::CreateWindowExW(0, L"BUTTON", kB[i].lbl, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                   10 + i * 86, 396, 80, 28, hwnd,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(kB[i].id)),
                                   nullptr, nullptr);
        if (g_ui_font) ::SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(g_ui_font), TRUE);
      }
      refresh_workbench_dialog();
      return 0;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wp);
      if (id >= kWbTabBase && id < kWbTabBase + 4) {
        g_wb_tab = id - kWbTabBase;
      } else if (id == kWbApproveBtn) {
        (void)pchat_ios_hitl_decide(1);
      } else if (id == kWbAlwaysBtn) {
        (void)pchat_ios_hitl_decide(2);
      } else if (id == kWbDenyBtn) {
        (void)pchat_ios_hitl_decide(0);
      } else if (id == kWbPrevPatchBtn || id == kWbNextPatchBtn) {
        const int patch_idx = pchat_ios_diff_nav(id == kWbNextPatchBtn ? 1 : -1);
        g_wb_tab = 1;
        if (patch_idx >= 0 && g_main_hwnd) {
          ::SendMessageW(g_timeline, LB_SETCURSEL, static_cast<WPARAM>(patch_idx), 0);
          ::SendMessageW(g_timeline, LB_SETTOPINDEX, static_cast<WPARAM>(patch_idx), 0);
          refresh_ui(g_main_hwnd);
        }
      }
      refresh_workbench_dialog();
      if (g_main_hwnd) refresh_ui(g_main_hwnd);
      return 0;
    }
    case WM_CLOSE:
      ::ShowWindow(hwnd, SW_HIDE);
      return 0;
    default:
      return ::DefWindowProcW(hwnd, msg, wp, lp);
  }
}

void show_workbench_dialog(HWND owner) {
  static bool reg = false;
  if (!reg) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = workbench_wnd_proc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"ProgressiveChatWorkbenchWin32";
    ::RegisterClassW(&wc);
    reg = true;
  }
  if (!g_wb_wnd) {
    g_wb_wnd = ::CreateWindowExW(0, L"ProgressiveChatWorkbenchWin32",
                                 L"Coding Agent Workbench (Files | Diff | Agent | Room | Ctrl+W)",
                                 WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT,
                                 CW_USEDEFAULT, 556, 472, owner, nullptr,
                                 ::GetModuleHandleW(nullptr), nullptr);
  }
  refresh_workbench_dialog();
  ::ShowWindow(g_wb_wnd, SW_SHOW);
  ::SetForegroundWindow(g_wb_wnd);
}

LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE: {
      pchat_ios_engine_init();
      (void)pchat_ios_auto_restore_session(session_vault_path().c_str(), kWinVaultKey);
      g_ui_font = ::CreateFontW(16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
      g_bold_font = ::CreateFontW(15, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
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

      // M348: Clean single-row top bar + on-demand Radio bar + Room Header + Live Sidebar Filter.
      g_status = mk(L"STATIC", L"Progressive Chat", SS_LEFT, 12, 8, 430, 22, kIdStatusLbl, g_ui_font);
      g_ui_mode_btn = mk(L"BUTTON", L"Mode: clean", BS_OWNERDRAW, 580, 6, 94, 26, kIdUiModeBtn, g_ui_font);
      mk(L"BUTTON", L"Cmd+K", BS_OWNERDRAW, 680, 6, 86, 26, kIdPalTopBtn, g_ui_font);
      mk(L"BUTTON", L"Connect", BS_OWNERDRAW, 772, 6, 74, 26, kIdConnectTopBtn, g_ui_font);
      g_radio_toggle_btn = mk(L"BUTTON", L"Radio", BS_OWNERDRAW, 852, 6, 62, 26, kIdRadioToggleBtn, g_ui_font);
      mk(L"BUTTON", L"Prefs", BS_OWNERDRAW, 920, 6, 60, 26, kIdPrefsTopBtn, g_ui_font);
      mk(L"BUTTON", L"Theme", BS_OWNERDRAW, 986, 6, 64, 26, kIdThemeBtn, g_ui_font);
      mk(L"BUTTON", L"EN", BS_OWNERDRAW, 1056, 6, 28, 26, kIdLangBtn, g_ui_font);

      // On-demand Radio Bar (hidden until Radio clicked or stream playing).
      g_radio_play = mk(L"BUTTON", L"Play", BS_PUSHBUTTON, 12, 38, 60, 26, kIdRadioPlayBtn, g_ui_font);
      g_radio_next_btn = mk(L"BUTTON", L"Next", BS_PUSHBUTTON, 78, 38, 60, 26, kIdRadioNextBtn, g_ui_font);
      g_eq_btn = mk(L"BUTTON", L"EQ:flat", BS_PUSHBUTTON, 144, 38, 74, 26, kIdEqBtn, g_ui_font);
      g_radio_lbl = mk(L"STATIC", L"Progressive Radio", SS_LEFT, 312, 42, 300, 22, kIdRadioLbl, g_ui_font);
      g_adblock_btn = mk(L"BUTTON", L"Shield:ON", BS_PUSHBUTTON, 594, 38, 78, 26, kIdAdBlockBtn, g_ui_font);
      mk(L"BUTTON", L"Inspector", BS_PUSHBUTTON, 678, 38, 104, 26, kIdHubBtn, g_ui_font);

      g_main_hwnd = hwnd;
      g_room_filter = mk(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 8, 40, 258, 24, kIdRoomFilterEdit, g_ui_font);
      g_space_btn = mk(L"BUTTON", L"Space: All", BS_PUSHBUTTON, 8, 68, 258, 24, kIdSpaceBtn, g_ui_font);
      g_rooms = mk(L"LISTBOX", L"",
                   WS_BORDER | WS_VSCROLL | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOTIFY,
                   8, 96, 258, 510, kIdRoomList, g_ui_font);

      g_room_hdr_lbl = mk(L"STATIC", L"Progressive Chat", SS_LEFT, 274, 46, 480, 22, kIdRoomHdrLbl, g_bold_font);
      g_hdr_older_btn = mk(L"BUTTON", L"Older", BS_OWNERDRAW, 760, 44, 62, 26, kIdHdrOlderBtn, g_ui_font);
      g_hdr_search_btn = mk(L"BUTTON", L"Search", BS_OWNERDRAW, 828, 44, 68, 26, kIdHdrSearchBtn, g_ui_font);
      g_hdr_room_btn = mk(L"BUTTON", L"Room", BS_OWNERDRAW, 902, 44, 62, 26, kIdHdrRoomBtn, g_ui_font);
      g_hdr_wb_btn = mk(L"BUTTON", L"Workbench", BS_OWNERDRAW, 970, 44, 90, 26, kIdHdrWorkbenchBtn, g_ui_font);

      g_timeline = mk(L"LISTBOX", L"",
                      WS_BORDER | WS_VSCROLL | LBS_OWNERDRAWVARIABLE | LBS_HASSTRINGS | LBS_NOTIFY,
                      274, 74, 820, 532, kIdTimeline, g_ui_font);
      g_jump_latest_btn = mk(L"BUTTON", L"Jump Latest", BS_OWNERDRAW, 960, 570, 114, 26, kIdJumpLatestBtn, g_bold_font);
      ::ShowWindow(g_jump_latest_btn, SW_HIDE);
      g_ctx_lbl = mk(L"STATIC", L"", SS_LEFT, 8, 612, 860, 20, kIdCtxLbl, g_ui_font);
      g_ctx_send_files =
          mk(L"BUTTON", L"Send Files", BS_PUSHBUTTON, 880, 610, 92, 24, kIdCtxSendFiles, g_ui_font);
      g_ctx_cancel =
          mk(L"BUTTON", L"Cancel", BS_PUSHBUTTON, 980, 610, 84, 24, kIdCtxCancel, g_ui_font);
      ::ShowWindow(g_ctx_send_files, SW_HIDE);
      ::ShowWindow(g_ctx_cancel, SW_HIDE);
      g_attach_btn = mk(L"BUTTON", L"+", BS_PUSHBUTTON, 8, 642, 30, 30, kIdAttachBtn, g_ui_font);
      g_voice_btn = mk(L"BUTTON", L"Mic", BS_PUSHBUTTON, 42, 642, 48, 30, kIdVoiceBtn, g_ui_font);
      g_emoji_btn = mk(L"BUTTON", L":)", BS_PUSHBUTTON, 94, 642, 32, 30, kIdEmojiBtn, g_ui_font);
      mk(L"BUTTON", L"Stk", BS_PUSHBUTTON, 128, 642, 36, 30, kIdStickerBtn, g_ui_font);
      g_composer = mk(L"EDIT", L"", WS_BORDER | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                      138, 642, 860, 30, kIdComposer, g_ui_font);
      mk(L"BUTTON", L"Send", BS_OWNERDRAW, 1006, 642, 84, 30, kIdSendBtn, g_ui_font);
      // M356: live autocomplete suggestion strip above the composer.
      for (int i = 0; i < 4; ++i) {
        g_ac_chips[i] = mk(L"BUTTON", L"", BS_PUSHBUTTON, 8 + i * 120, 610, 118, 24,
                           kIdAcChip0 + i, g_ui_font);
        ::ShowWindow(g_ac_chips[i], SW_HIDE);
      }

      enable_win32_drag_drop(hwnd);
      update_win32_tray_icon(hwnd, NIM_ADD, L"Progressive Chat (Pure C++26)");
      g_tray_added = true;
      ::SetTimer(hwnd, kPollTimerId, 150, nullptr);
      layout_controls(hwnd);
      refresh_ui(hwnd);
      return 0;
    }
    case WM_DROPFILES: {
      handle_win32_drop_files(hwnd, reinterpret_cast<HDROP>(wp));
      refresh_ui(hwnd);
      return 0;
    }
    case WM_CONTEXTMENU: {
      if (reinterpret_cast<HWND>(wp) == g_timeline && !g_bubbles.empty()) {
        LRESULT sel = ::SendMessageW(g_timeline, LB_GETCURSEL, 0, 0);
        if (sel < 0)
          sel = static_cast<LRESULT>(g_bubbles.size() - 1u);
        POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
        if (pt.x == -1 && pt.y == -1)
          ::GetCursorPos(&pt);
        HMENU pop = ::CreatePopupMenu();
        ::AppendMenuW(pop, MF_STRING, kCtxMenuReact, L"React +1");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuReply, L"Reply");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuEdit, L"Edit Message");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuThread, L"Open Thread");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuPin, L"Pin Event");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuCopy, L"Copy Text");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuCopyCode, L"Copy Code Block");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuThinking, L"Toggle Agent Thinking");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuVote1, L"Vote Poll Option 1");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuVote2, L"Vote Poll Option 2");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuNewPoll, L"Create Quick Poll");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuPlayVoice, L"Play / Pause Voice Note");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuHitlApprove, L"Approve Agent HITL Tool");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuHitlAlways, L"Always Allow HITL Tool");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuHitlDeny, L"Deny Agent HITL Tool");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuRetrySend, L"Retry Send");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuDiscardSend, L"Discard Failed Send");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuDiffApply, L"Apply Agent Patch");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuDiffDiscard, L"Discard Agent Patch");
        ::AppendMenuW(pop, MF_STRING, kCtxMenuSource, L"View Event JSON");
        ::AppendMenuW(pop, MF_SEPARATOR, 0, nullptr);
        ::AppendMenuW(pop, MF_STRING, kCtxMenuRedact, L"Redact Message");
        const UINT cmd = static_cast<UINT>(
            ::TrackPopupMenu(pop, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr));
        ::DestroyMenu(pop);
        const size_t idx = static_cast<size_t>(sel);
        if (cmd == kCtxMenuReact) {
          (void)pchat_ios_bubble_action(idx, "react_plus1");
        } else if (cmd == kCtxMenuReply) {
          (void)pchat_ios_bubble_action(idx, "reply");
        } else if (cmd == kCtxMenuEdit) {
          (void)pchat_ios_bubble_action(idx, "edit");
          const char *orig = pchat_ios_bubble_action(idx, "copy_body");
          if (orig && *orig)
            ::SetWindowTextW(g_composer, utf8_to_wide(orig).c_str());
        } else if (cmd == kCtxMenuThread) {
          (void)pchat_ios_bubble_action(idx, "open_thread");
        } else if (cmd == kCtxMenuPin) {
          (void)pchat_ios_bubble_action(idx, "pin");
        } else if (cmd == kCtxMenuCopy) {
          const char *txt = pchat_ios_bubble_action(idx, "copy_body");
          if (txt && *txt)
            copy_text_to_win32_clipboard(hwnd, txt);
        } else if (cmd == kCtxMenuCopyCode) {
          const char *code = pchat_ios_bubble_action(idx, "copy_code");
          if (code && *code)
            copy_text_to_win32_clipboard(hwnd, code);
        } else if (cmd == kCtxMenuThinking) {
          (void)pchat_ios_bubble_action(idx, "toggle_thinking");
        } else if (cmd == kCtxMenuVote1) {
          (void)pchat_ios_bubble_action(idx, "vote:opt1");
        } else if (cmd == kCtxMenuVote2) {
          (void)pchat_ios_bubble_action(idx, "vote:opt2");
        } else if (cmd == kCtxMenuNewPoll) {
          (void)pchat_ios_create_poll("Ship Release Candidate?", "Yes, ship now",
                                      "Run extra audit", "Wait");
        } else if (cmd == kCtxMenuPlayVoice) {
          const char *st = pchat_ios_bubble_action(idx, "play_voice");
          if (st && std::strncmp(st, "playing:", 8) == 0) {
            play_win32_wav_base64(pchat_ios_voice_audio_base64(st + 8));
          } else {
            play_win32_wav_base64(nullptr);
          }
        } else if (cmd == kCtxMenuHitlApprove) {
          (void)pchat_ios_bubble_action(idx, "hitl_approve");
        } else if (cmd == kCtxMenuHitlAlways) {
          (void)pchat_ios_bubble_action(idx, "hitl_always");
        } else if (cmd == kCtxMenuHitlDeny) {
          (void)pchat_ios_bubble_action(idx, "hitl_deny");
        } else if (cmd == kCtxMenuRetrySend) {
          (void)pchat_ios_bubble_action(idx, "retry_send");
        } else if (cmd == kCtxMenuDiscardSend) {
          (void)pchat_ios_bubble_action(idx, "discard_send");
        } else if (cmd == kCtxMenuDiffApply) {
          (void)pchat_ios_bubble_action(idx, "diff_apply");
        } else if (cmd == kCtxMenuDiffDiscard) {
          (void)pchat_ios_bubble_action(idx, "diff_discard");
        } else if (cmd == kCtxMenuSource) {
          const char *src = pchat_ios_bubble_action(idx, "view_source");
          ::MessageBoxW(hwnd, utf8_to_wide(src ? src : "{}").c_str(),
                        L"Matrix Event Source JSON", MB_OK);
        } else if (cmd == kCtxMenuRedact) {
          (void)pchat_ios_bubble_action(idx, "redact");
        }
        if (cmd != 0)
          refresh_ui(hwnd);
        return 0;
      }
      return ::DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_MEASUREITEM: {
      auto *mis = reinterpret_cast<MEASUREITEMSTRUCT *>(lp);
      if (mis && mis->CtlID == kIdRoomList) {
        mis->itemHeight = 52u;
        return TRUE;
      }
      if (mis && mis->CtlID == kIdTimeline && mis->itemID < g_bubbles.size()) {
        const auto &b = g_bubbles[mis->itemID];
        const int lines = static_cast<int>((b.body.size() + 68u) / 68u);
        int h = (b.compact ? 42 : 60) + (lines > 1 ? (lines - 1) * 18 : 0);
        if (!b.date_divider.empty())
          h += 22;
        if (b.unread_divider)
          h += 20;
        if (!b.reply_preview_snippet.empty())
          h += 22;
        if (b.has_diff_card)
          h += 26 + static_cast<int>(b.diff_lines.size()) * 15;
        if (!b.footer.empty())
          h += 18;
        if (h > 300)
          h = 300;
        mis->itemHeight = static_cast<UINT>(h);
        return TRUE;
      }
      return 0;
    }
    case WM_DRAWITEM: {
      auto *dis = reinterpret_cast<DRAWITEMSTRUCT *>(lp);
      if (!dis)
        return 0;
      // M366: owner-drawn dark controls so Win32 matches the Voyage dark palette.
      const bool themed_btn =
          dis->CtlID == kIdUiModeBtn || dis->CtlID == kIdPalTopBtn ||
          dis->CtlID == kIdConnectTopBtn || dis->CtlID == kIdRadioToggleBtn ||
          dis->CtlID == kIdPrefsTopBtn || dis->CtlID == kIdThemeBtn ||
          dis->CtlID == kIdLangBtn || dis->CtlID == kIdHdrOlderBtn ||
          dis->CtlID == kIdHdrSearchBtn || dis->CtlID == kIdHdrRoomBtn ||
          dis->CtlID == kIdHdrWorkbenchBtn || dis->CtlID == kIdSendBtn ||
          dis->CtlID == kIdJumpLatestBtn;
      if (themed_btn) {
        HDC hdc = dis->hDC;
        RECT rc = dis->rcItem;
        const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
        const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
        const COLORREF fill = pressed ? g_accent_col : g_panel_col;
        HBRUSH br = ::CreateSolidBrush(fill);
        HPEN pen = ::CreatePen(PS_SOLID, 1, pressed ? g_accent_col : RGB(58, 74, 88));
        HGDIOBJ ob = ::SelectObject(hdc, br);
        HGDIOBJ op = ::SelectObject(hdc, pen);
        ::RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 8, 8);
        ::SelectObject(hdc, ob);
        ::SelectObject(hdc, op);
        ::DeleteObject(br);
        ::DeleteObject(pen);
        wchar_t label[128] = {};
        ::GetWindowTextW(::GetDlgItem(hwnd, dis->CtlID), label, 128);
        ::SetBkMode(hdc, TRANSPARENT);
        ::SetTextColor(hdc, pressed ? RGB(0, 0, 0)
                                    : (disabled ? RGB(120, 130, 140) : g_fg_col));
        if (g_ui_font)
          ::SelectObject(hdc, g_ui_font);
        ::DrawTextW(hdc, label, -1, &rc,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        return TRUE;
      }
      if (dis->CtlID == kIdRoomList && dis->itemID < g_room_rows.size()) {
        const auto &r = g_room_rows[dis->itemID];
        HDC hdc = dis->hDC;
        RECT rc = dis->rcItem;
        const bool sel = (dis->itemState & ODS_SELECTED) != 0;
        HBRUSH rbg = ::CreateSolidBrush(sel ? RGB(28, 45, 56) : g_panel_col);
        ::FillRect(hdc, &rc, rbg);
        ::DeleteObject(rbg);

        const COLORREF av_col = argb_to_colorref(r.avatar_argb);
        HBRUSH av_br = ::CreateSolidBrush(av_col);
        HPEN av_pen = ::CreatePen(PS_SOLID, 1, av_col);
        HGDIOBJ ob = ::SelectObject(hdc, av_br);
        HGDIOBJ op = ::SelectObject(hdc, av_pen);
        ::Ellipse(hdc, rc.left + 8, rc.top + 9, rc.left + 42, rc.top + 43);
        ::SelectObject(hdc, ob);
        ::SelectObject(hdc, op);
        ::DeleteObject(av_br);
        ::DeleteObject(av_pen);

        ::SetBkMode(hdc, TRANSPARENT);
        ::SetTextColor(hdc, RGB(255, 255, 255));
        if (g_bold_font) ::SelectObject(hdc, g_bold_font);
        RECT arc{rc.left + 8, rc.top + 9, rc.left + 42, rc.top + 43};
        const std::wstring winit = utf8_to_wide(r.avatar_initials.c_str());
        ::DrawTextW(hdc, winit.c_str(), -1, &arc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        ::SetTextColor(hdc, g_fg_col);
        const std::string title = r.encrypted ? (r.name + " [E2EE]") : r.name;
        RECT trc{rc.left + 48, rc.top + 6, rc.right - 46, rc.top + 24};
        const std::wstring wtitle = utf8_to_wide(title.c_str());
        ::DrawTextW(hdc, wtitle.c_str(), -1, &trc, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

        if (!r.time_hhmm.empty()) {
          ::SetTextColor(hdc, RGB(148, 163, 184));
          if (g_ui_font) ::SelectObject(hdc, g_ui_font);
          RECT tmrc{rc.right - 44, rc.top + 6, rc.right - 6, rc.top + 22};
          const std::wstring wt = utf8_to_wide(r.time_hhmm.c_str());
          ::DrawTextW(hdc, wt.c_str(), -1, &tmrc, DT_RIGHT | DT_SINGLELINE);
        }

        ::SetTextColor(hdc, RGB(148, 163, 184));
        if (g_ui_font) ::SelectObject(hdc, g_ui_font);
        RECT prc{rc.left + 48, rc.top + 26, rc.right - (r.unread_count > 0 ? 40 : 8), rc.bottom - 4};
        const std::string prev_txt =
            r.has_draft
                ? (r.last_preview.empty() ? std::string("Draft in progress")
                                          : ("Draft: " + r.last_preview))
                : (r.last_preview.empty() ? std::string("No messages yet") : r.last_preview);
        const std::wstring wprev = utf8_to_wide(prev_txt.c_str());
        ::DrawTextW(hdc, wprev.c_str(), -1, &prc, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

        if (r.unread_count > 0) {
          HBRUSH bbr = ::CreateSolidBrush(g_accent_col);
          HPEN bpen = ::CreatePen(PS_SOLID, 1, g_accent_col);
          HGDIOBJ ob2 = ::SelectObject(hdc, bbr);
          HGDIOBJ op2 = ::SelectObject(hdc, bpen);
          ::RoundRect(hdc, rc.right - 34, rc.top + 26, rc.right - 6, rc.top + 44, 14, 14);
          ::SelectObject(hdc, ob2);
          ::SelectObject(hdc, op2);
          ::DeleteObject(bbr);
          ::DeleteObject(bpen);
          ::SetTextColor(hdc, RGB(0, 0, 0));
          if (g_bold_font) ::SelectObject(hdc, g_bold_font);
          RECT urc{rc.right - 34, rc.top + 26, rc.right - 6, rc.top + 44};
          const std::wstring wu = utf8_to_wide(std::to_string(r.unread_count).c_str());
          ::DrawTextW(hdc, wu.c_str(), -1, &urc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        return TRUE;
      }
      if (dis->CtlID != kIdTimeline || dis->itemID >= g_bubbles.size())
        return 0;
      const auto &b = g_bubbles[dis->itemID];
      HDC hdc = dis->hDC;
      RECT rc = dis->rcItem;
      HBRUSH bg_br = ::CreateSolidBrush(g_bg_col);
      ::FillRect(hdc, &rc, bg_br);
      ::DeleteObject(bg_br);

      ::SetBkMode(hdc, TRANSPARENT);
      int top_y = rc.top;
      if (!b.date_divider.empty()) {
        ::SetTextColor(hdc, RGB(148, 163, 184));
        if (g_bold_font) ::SelectObject(hdc, g_bold_font);
        RECT drc{rc.left + 16, top_y + 2, rc.right - 16, top_y + 20};
        const std::wstring wd = utf8_to_wide(("--- " + b.date_divider + " ---").c_str());
        ::DrawTextW(hdc, wd.c_str(), -1, &drc, DT_CENTER | DT_SINGLELINE);
        top_y += 22;
      }
      if (b.unread_divider) {
        ::SetTextColor(hdc, g_accent_col);
        if (g_bold_font) ::SelectObject(hdc, g_bold_font);
        RECT urc{rc.left + 16, top_y + 1, rc.right - 16, top_y + 19};
        ::DrawTextW(hdc, L"--- New Messages ---", -1, &urc, DT_CENTER | DT_SINGLELINE);
        top_y += 20;
      }

      const COLORREF av_col = argb_to_colorref(b.avatar_argb);
      if (!b.compact) {
        HBRUSH av_br = ::CreateSolidBrush(av_col);
        HPEN av_pen = ::CreatePen(PS_SOLID, 1, av_col);
        HGDIOBJ old_b = ::SelectObject(hdc, av_br);
        HGDIOBJ old_p = ::SelectObject(hdc, av_pen);
        ::Ellipse(hdc, rc.left + 8, top_y + 6, rc.left + 36, top_y + 34);
        ::SelectObject(hdc, old_b);
        ::SelectObject(hdc, old_p);
        ::DeleteObject(av_br);
        ::DeleteObject(av_pen);
        RECT arc{rc.left + 8, top_y + 6, rc.left + 36, top_y + 34};
        ::SetTextColor(hdc, RGB(255, 255, 255));
        if (g_bold_font) ::SelectObject(hdc, g_bold_font);
        const std::wstring wi = utf8_to_wide(b.avatar_initials.c_str());
        ::DrawTextW(hdc, wi.c_str(), -1, &arc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      }

      const int bx = rc.left + (b.outgoing ? 88 : 44);
      const int br = rc.right - 12;
      const COLORREF bub_col = b.outgoing ? RGB(22, 59, 66) : g_panel_col;
      HBRUSH bub_br = ::CreateSolidBrush(bub_col);
      HPEN bub_pen = ::CreatePen(PS_SOLID, 1, b.shield_level == 2 ? RGB(230, 79, 122) : bub_col);
      HGDIOBJ old_b = ::SelectObject(hdc, bub_br);
      HGDIOBJ old_p = ::SelectObject(hdc, bub_pen);
      ::RoundRect(hdc, bx, top_y + 3, br, rc.bottom - 3, 12, 12);
      ::SelectObject(hdc, old_b);
      ::SelectObject(hdc, old_p);
      ::DeleteObject(bub_br);
      ::DeleteObject(bub_pen);

      std::string hdr = b.compact ? b.shield_badge : (b.sender_display_name + "  " + b.shield_badge);
      if (b.edited)
        hdr += " (edited)";
      if (!b.time_hhmm.empty())
        hdr += "  " + b.time_hhmm;
      if (!b.delivery_badge.empty())
        hdr += " " + b.delivery_badge;
      COLORREF hdr_col = b.outgoing ? g_accent_col : av_col;
      if (b.shield_level == 2)
        hdr_col = RGB(230, 79, 122);
      else if (b.shield_level == 0)
        hdr_col = g_green_col;
      ::SetTextColor(hdc, hdr_col);
      if (g_bold_font) ::SelectObject(hdc, g_bold_font);
      int y_cur = top_y + 7;
      RECT hrc{bx + 10, y_cur, br - 10, y_cur + 18};
      const std::wstring whdr = utf8_to_wide(hdr.c_str());
      ::DrawTextW(hdc, whdr.c_str(), -1, &hrc, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
      y_cur += 19;

      if (!b.reply_preview_snippet.empty()) {
        HBRUSH qbr = ::CreateSolidBrush(g_accent_col);
        RECT qbar{bx + 10, y_cur + 1, bx + 13, y_cur + 18};
        ::FillRect(hdc, &qbar, qbr);
        ::DeleteObject(qbr);
        ::SetTextColor(hdc, RGB(148, 163, 184));
        if (g_ui_font) ::SelectObject(hdc, g_ui_font);
        const std::string qt =
            (b.reply_preview_sender.empty() ? "Reply" : b.reply_preview_sender) + ": " +
            b.reply_preview_snippet;
        RECT qrc{bx + 18, y_cur, br - 10, y_cur + 19};
        ::DrawTextW(hdc, utf8_to_wide(qt.c_str()).c_str(), -1, &qrc,
                    DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        y_cur += 21;
      }

      const int diff_h = b.has_diff_card ? (24 + static_cast<int>(b.diff_lines.size()) * 15) : 0;
      const int foot_h = b.footer.empty() ? 0 : 18;
      ::SetTextColor(hdc, g_fg_col);
      if (g_ui_font) ::SelectObject(hdc, g_ui_font);
      RECT brc{bx + 10, y_cur, br - 10, rc.bottom - 6 - foot_h - diff_h};
      const std::wstring wbody = utf8_to_wide(b.body.c_str());
      ::DrawTextW(hdc, wbody.c_str(), -1, &brc, DT_LEFT | DT_WORDBREAK);

      if (b.has_diff_card) {
        const int dy = rc.bottom - 6 - foot_h - diff_h;
        HBRUSH dbr = ::CreateSolidBrush(RGB(13, 18, 26));
        RECT drc{bx + 10, dy, br - 10, dy + diff_h - 2};
        ::FillRect(hdc, &drc, dbr);
        ::DeleteObject(dbr);
        if (g_mono_font) ::SelectObject(hdc, g_mono_font);
        ::SetTextColor(hdc, b.diff_blocked ? RGB(230, 79, 122) : g_green_col);
        RECT dhrc{bx + 16, dy + 3, br - 14, dy + 20};
        ::DrawTextW(hdc, utf8_to_wide(b.diff_header.c_str()).c_str(), -1, &dhrc,
                    DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        for (size_t li = 0; li < b.diff_lines.size(); ++li) {
          const std::string &dl = b.diff_lines[li];
          COLORREF lc = RGB(148, 163, 184);
          if (!dl.empty() && dl[0] == '+') lc = g_green_col;
          else if (!dl.empty() && dl[0] == '-') lc = RGB(248, 113, 113);
          ::SetTextColor(hdc, lc);
          RECT lrc{bx + 16, dy + 20 + static_cast<int>(li) * 15, br - 14,
                   dy + 35 + static_cast<int>(li) * 15};
          ::DrawTextW(hdc, utf8_to_wide(dl.c_str()).c_str(), -1, &lrc,
                      DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
      }

      if (!b.footer.empty()) {
        if (g_ui_font) ::SelectObject(hdc, g_ui_font);
        ::SetTextColor(hdc, g_accent_col);
        RECT frc{bx + 10, rc.bottom - 22, br - 10, rc.bottom - 5};
        const std::wstring wfoot = utf8_to_wide(b.footer.c_str());
        ::DrawTextW(hdc, wfoot.c_str(), -1, &frc, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
      }
      if (b.is_voice_note) {
        static constexpr int kFallback[16] = {4, 8, 12, 16, 11, 7, 14, 17, 13, 9, 15, 12, 8, 11, 6, 4};
        HBRUSH wb = ::CreateSolidBrush(g_accent_col);
        for (int bi = 0; bi < 16; ++bi) {
          const int bh = (static_cast<size_t>(bi) < b.voice_bars.size()) ? b.voice_bars[static_cast<size_t>(bi)] : kFallback[bi];
          const int x0 = br - 96 + bi * 5;
          RECT bbar{x0, rc.bottom - 8 - bh, x0 + 3, rc.bottom - 8};
          ::FillRect(hdc, &bbar, wb);
        }
        ::DeleteObject(wb);
      }
      return TRUE;
    }
    case WM_MOUSEWHEEL: {
      // M356: keep the Jump-to-Latest pill in sync while the user wheels through history.
      if (g_timeline && g_jump_latest_btn) {
        const LRESULT top = ::SendMessageW(g_timeline, LB_GETTOPINDEX, 0, 0);
        const LRESULT cnt = ::SendMessageW(g_timeline, LB_GETCOUNT, 0, 0);
        const bool near_bottom = (cnt <= 0) || (top + 14 >= cnt);
        ::ShowWindow(g_jump_latest_btn, near_bottom ? SW_HIDE : SW_SHOW);
      }
      return ::DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_SIZE:
      layout_controls(hwnd);
      return 0;
    case WM_TIMER:
      if (wp == kPollTimerId) {
        (void)pchat_ios_enqueue_async_sync();
        if (pchat_ios_poll_worker() || pchat_ios_radio_is_playing())
          refresh_ui(hwnd);
      }
      return 0;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC hdc = ::BeginPaint(hwnd, &ps);
      if (g_radio_visible || pchat_ios_radio_is_playing() != 0) {
        const auto bars = parse_spectrum_bars(pchat_ios_spectrum_16_json());
        HBRUSH br_accent = ::CreateSolidBrush(g_accent_col);
        HBRUSH br_green = ::CreateSolidBrush(g_green_col);
        for (std::size_t bi = 0; bi < 8u; ++bi) {
          const float lvl = (bi * 2u < bars.size()) ? bars[bi * 2u] : 0.12f;
          int bh = static_cast<int>(lvl * 22.0f);
          if (bh < 3) bh = 3;
          if (bh > 22) bh = 22;
          RECT r{static_cast<LONG>(226 + bi * 9), static_cast<LONG>(62 - bh),
                 static_cast<LONG>(232 + bi * 9), 62};
          ::FillRect(hdc, &r, (lvl > 0.55f) ? br_accent : br_green);
        }
        ::DeleteObject(br_accent);
        ::DeleteObject(br_green);
      }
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
      } else if (id >= kIdAcChip0 && id < kIdAcChip0 + 4) {
        apply_ac_chip(hwnd, id - kIdAcChip0);
      } else if (id == kIdComposer && code == EN_CHANGE) {
        static ULONGLONG s_last_typing = 0;
        const ULONGLONG now = ::GetTickCount64();
        if (::GetWindowTextLengthW(g_composer) > 0 && (now - s_last_typing) > 4000u) {
          s_last_typing = now;
          (void)pchat_ios_send_typing(1);
        }
        {
          const char *rid_now = pchat_ios_active_room_id();
          if (rid_now && *rid_now) {
            const int dlen = ::GetWindowTextLengthW(g_composer);
            std::string draft_text;
            if (dlen > 0) {
              std::wstring db(static_cast<std::size_t>(dlen) + 1u, L'\0');
              ::GetWindowTextW(g_composer, db.data(), dlen + 1);
              db.resize(static_cast<std::size_t>(dlen));
              draft_text = wide_to_utf8(db);
            }
            pchat_ios_store_draft(rid_now, draft_text.c_str());
          }
        }
        refresh_ac_chips(hwnd);
      } else if (id == kIdRoomFilterEdit && code == EN_CHANGE) {
        const int flen = ::GetWindowTextLengthW(g_room_filter);
        std::string fq;
        if (flen > 0) {
          std::wstring fbuf(static_cast<size_t>(flen) + 1u, L'\0');
          ::GetWindowTextW(g_room_filter, fbuf.data(), flen + 1);
          fbuf.resize(static_cast<size_t>(flen));
          fq = wide_to_utf8(fbuf);
        }
        pchat_ios_set_sidebar_filter(fq.c_str());
        refresh_ui(hwnd);
      } else if (id == kIdRoomList && code == LBN_SELCHANGE) {
        const LRESULT idx = ::SendMessageW(g_rooms, LB_GETCURSEL, 0, 0);
        if (idx >= 0) {
          // M367: persist the draft of the room we are leaving, restore the new one.
          const char *prev_rid = pchat_ios_active_room_id();
          if (prev_rid && *prev_rid) {
            const int clen = ::GetWindowTextLengthW(g_composer);
            std::string prev_text;
            if (clen > 0) {
              std::wstring cb(static_cast<std::size_t>(clen) + 1u, L'\0');
              ::GetWindowTextW(g_composer, cb.data(), clen + 1);
              cb.resize(static_cast<std::size_t>(clen));
              prev_text = wide_to_utf8(cb);
            }
            pchat_ios_store_draft(prev_rid, prev_text.c_str());
          }
          pchat_ios_select_room(static_cast<size_t>(idx));
          const char *new_rid = pchat_ios_active_room_id();
          const char *saved = (new_rid && *new_rid) ? pchat_ios_draft_for_room(new_rid) : "";
          ::SetWindowTextW(g_composer, utf8_to_wide(saved ? saved : "").c_str());
          g_force_scroll_bottom = true;
          refresh_ui(hwnd);
        }
      } else if (id == kIdUiModeBtn) {
        const char *next_m = pchat_ios_cycle_ui_mode();
        layout_controls(hwnd);
        if (next_m && std::strcmp(next_m, "agent") == 0)
          show_workbench_dialog(hwnd);
        refresh_ui(hwnd);
      } else if (id == kIdPalTopBtn) {
        show_palette_dialog(hwnd);
      } else if (id == kIdConnectTopBtn) {
        show_connect_dialog(hwnd);
      } else if (id == kIdRadioToggleBtn) {
        g_radio_visible = !g_radio_visible;
        layout_controls(hwnd);
        refresh_ui(hwnd);
      } else if (id == kIdPrefsTopBtn) {
        show_prefs_dialog(hwnd);
      } else if (id == kIdHdrOlderBtn) {
        (void)pchat_ios_load_older_messages(30);
        refresh_ui(hwnd);
      } else if (id == kIdHdrSearchBtn) {
        show_search_dialog(hwnd);
      } else if (id == kIdHdrRoomBtn) {
        show_room_tools_dialog(hwnd);
      } else if (id == kIdHdrWorkbenchBtn) {
        show_workbench_dialog(hwnd);
      } else if (id == kIdJumpLatestBtn) {
        (void)pchat_ios_jump_to_latest();
        g_force_scroll_bottom = true;
        refresh_ui(hwnd);
      } else if (id == kIdTimeline && code == LBN_DBLCLK) {
        const LRESULT idx = ::SendMessageW(g_timeline, LB_GETCURSEL, 0, 0);
        if (idx >= 0) {
          (void)pchat_ios_bubble_action(static_cast<size_t>(idx), "react_plus1");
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
        layout_controls(hwnd);
        refresh_ui(hwnd);
      } else if (id == kIdRadioNextBtn) {
        pchat_ios_radio_next();
        refresh_ui(hwnd);
      } else if (id == kIdLangBtn) {
        (void)pchat_ios_cycle_language();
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
        show_search_dialog(hwnd);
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
        if (rec) {
          (void)start_win32_mic_capture();
        } else {
          (void)stop_win32_mic_capture_and_send();
        }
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
      } else if (id == kIdStickerBtn) {
        HMENU sm = ::CreatePopupMenu();
        for (int si = 0; si < 6; ++si) {
          static constexpr const wchar_t *kStkNames[6] = {L"Party", L"Rocket", L"Approved",
                                                          L"Bugfix", L"Ship It", L"Coffee"};
          ::AppendMenuW(sm, MF_STRING, 3300 + si, kStkNames[si]);
        }
        POINT spt{};
        ::GetCursorPos(&spt);
        const UINT scmd = static_cast<UINT>(::TrackPopupMenu(
            sm, TPM_RETURNCMD | TPM_RIGHTBUTTON, spt.x, spt.y, 0, hwnd, nullptr));
        ::DestroyMenu(sm);
        if (scmd >= 3300 && scmd < 3306) {
          static constexpr const char *kStkCodes[6] = {"party", "rocket", "approved",
                                                       "bugfix", "shipit", "coffee"};
          static constexpr const char *kStkLabels[6] = {"Party", "Rocket", "Approved",
                                                        "Bugfix", "Ship It", "Coffee"};
          const int k = static_cast<int>(scmd - 3300);
          (void)pchat_ios_send_sticker(kStkCodes[k], kStkLabels[k]);
          refresh_ui(hwnd);
        }
      } else if (id == kIdAttachBtn) {
        pick_win32_disk_file(hwnd);
        refresh_ui(hwnd);
      } else if (id == kIdCtxSendFiles) {
        (void)pchat_ios_send_staged_files("");
        refresh_ui(hwnd);
      } else if (id == kIdCtxCancel) {
        pchat_ios_cancel_composer_context();
        pchat_ios_clear_dropped_files();
        refresh_ui(hwnd);
      } else if (id == kIdSpaceBtn) {
        const size_t spn = pchat_ios_space_count();
        if (spn > 0) {
          g_space_cycle_idx = (g_space_cycle_idx + 1u) % spn;
          pchat_ios_select_space(g_space_cycle_idx);
        }
        refresh_ui(hwnd);
      }
      return 0;
    }
    case WM_DESTROY:
      (void)pchat_ios_save_session(session_vault_path().c_str(), kWinVaultKey);
      if (g_tray_added) {
        update_win32_tray_icon(hwnd, NIM_DELETE, L"");
        g_tray_added = false;
      }
      ::KillTimer(hwnd, kPollTimerId);
      if (g_bg_brush) ::DeleteObject(g_bg_brush);
      if (g_panel_brush) ::DeleteObject(g_panel_brush);
      if (g_ui_font) ::DeleteObject(g_ui_font);
      if (g_bold_font) ::DeleteObject(g_bold_font);
      if (g_mono_font) ::DeleteObject(g_mono_font);
      ::PostQuitMessage(0);
      return 0;
    default:
      return ::DefWindowProcW(hwnd, msg, wp, lp);
  }
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
  // M319: Enable Per-Monitor DPIv2 awareness dynamically from user32.dll (crisp HiDPI rendering).
  if (HMODULE u32 = ::GetModuleHandleW(L"user32.dll")) {
    using set_dpi_ctx_fn = BOOL(WINAPI *)(void *);
    if (auto fn = reinterpret_cast<set_dpi_ctx_fn>(
            ::GetProcAddress(u32, "SetProcessDpiAwarenessContext"))) {
      (void)fn(reinterpret_cast<void *>(static_cast<INT_PTR>(-4)));
    } else {
      using set_dpi_old_fn = BOOL(WINAPI *)(void);
      if (auto old_fn = reinterpret_cast<set_dpi_old_fn>(
              ::GetProcAddress(u32, "SetProcessDPIAware"))) {
        (void)old_fn();
      }
    }
  }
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
      if ((::GetKeyState(VK_SHIFT) & 0x8000) == 0) {
        submit_composer(hwnd);
        continue;
      }
    }
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB && ::GetFocus() == g_composer) {
      apply_composer_autocomplete();
      continue;
    }
    if (msg.message == WM_KEYDOWN && (::GetKeyState(VK_CONTROL) & 0x8000) != 0) {
      if (msg.wParam == 'K') {
        show_palette_dialog(hwnd);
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
        pick_win32_disk_file(hwnd);
        refresh_ui(hwnd);
        continue;
      }
      if (msg.wParam == 'G') {
        static constexpr const char *kLayers[3] = {"q", "h", "f"};
        g_simulcast_idx = (g_simulcast_idx + 1) % 3;
        (void)pchat_ios_call_set_simulcast(kLayers[g_simulcast_idx]);
        const std::string msg_s = std::string(pchat_ios_human_summary("space_tree")) + "\n" +
                                  pchat_ios_human_summary("call");
        ::MessageBoxW(hwnd, utf8_to_wide(msg_s.c_str()).c_str(),
                      L"Spaces Hierarchy & Call Simulcast (Ctrl+G)", MB_OK);
        refresh_ui(hwnd);
        continue;
      }
      if (msg.wParam == 'N') {
        show_connect_dialog(hwnd);
        continue;
      }
      if (msg.wParam == 'L') {
        g_wb_tab = 1;
        show_workbench_dialog(hwnd);
        continue;
      }
      if (msg.wParam == 'W') {
        show_workbench_dialog(hwnd);
        continue;
      }
      if (msg.wParam == 'R') {
        show_room_tools_dialog(hwnd);
        continue;
      }
      if (msg.wParam == 'B') {
        const std::string cur = pchat_ios_rtc_bar_json();
        const std::string call_sum = pchat_ios_human_summary("call");
        const int ans = ::MessageBoxW(
            hwnd,
            utf8_to_wide(("MatrixRTC Live Call Window (Ctrl+B)\n\n" + call_sum +
                          "\n\nYes = Join / Ratchet SFrame Epoch (HD 720p)\nNo = Toggle Deafen / Leave")
                             .c_str())
                .c_str(),
            L"MatrixRTC Live E2EE SFrame Call", MB_YESNOCANCEL | MB_ICONINFORMATION);
        if (ans == IDYES) {
          if (cur.find("\"active\":true") != std::string::npos) {
            (void)pchat_ios_rtc_bar_action("simulcast", "f");
            (void)pchat_ios_rtc_bar_action("ratchet", "");
          } else {
            (void)pchat_ios_rtc_bar_action("join", "");
          }
        } else if (ans == IDNO) {
          if (cur.find("\"deafened\":true") != std::string::npos)
            (void)pchat_ios_rtc_bar_action("leave", "");
          else
            (void)pchat_ios_rtc_bar_action("toggle_deafen", "");
        }
        refresh_ui(hwnd);
        continue;
      }
      if (msg.wParam == 'J') {
        g_wb_tab = 3;
        show_workbench_dialog(hwnd);
        continue;
      }
      if (msg.wParam == 'O') {
        show_login_dialog(hwnd);
        continue;
      }
      if (msg.wParam == 'F') {
        show_search_dialog(hwnd);
        continue;
      }
      if (msg.wParam == 'P') {
        show_room_tools_dialog(hwnd);
        continue;
      }
      if (msg.wParam == VK_END) {
        const int last_row = pchat_ios_jump_to_latest();
        refresh_ui(hwnd);
        if (last_row >= 0 && static_cast<size_t>(last_row) < g_bubbles.size())
          ::SendMessageW(g_timeline, LB_SETTOPINDEX, static_cast<WPARAM>(last_row), 0);
        continue;
      }
      if (msg.wParam == VK_PRIOR) {
        (void)pchat_ios_load_older_messages(30);
        refresh_ui(hwnd);
        continue;
      }
      if (msg.wParam == 'V' && (::GetKeyState(VK_SHIFT) & 0x8000) != 0) {
        const UINT cf_png = ::RegisterClipboardFormatW(L"PNG");
        if (cf_png && ::IsClipboardFormatAvailable(cf_png) && ::OpenClipboard(hwnd)) {
          if (HANDLE h = ::GetClipboardData(cf_png)) {
            const SIZE_T sz = ::GlobalSize(h);
            const auto *ptr = static_cast<const unsigned char *>(::GlobalLock(h));
            if (ptr && sz >= 24 && sz <= 25u * 1024u * 1024u) {
              static constexpr char kB64[] =
                  "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
              std::string b64;
              b64.reserve(((sz + 2u) / 3u) * 4u);
              for (SIZE_T i = 0; i < sz; i += 3u) {
                const unsigned v = (static_cast<unsigned>(ptr[i]) << 16) |
                                   (i + 1u < sz ? static_cast<unsigned>(ptr[i + 1u]) << 8 : 0u) |
                                   (i + 2u < sz ? static_cast<unsigned>(ptr[i + 2u]) : 0u);
                b64.push_back(kB64[(v >> 18) & 63u]);
                b64.push_back(kB64[(v >> 12) & 63u]);
                b64.push_back(i + 1u < sz ? kB64[(v >> 6) & 63u] : '=');
                b64.push_back(i + 2u < sz ? kB64[v & 63u] : '=');
              }
              (void)pchat_ios_stage_clipboard_png_base64(b64.c_str(), "clipboard_win32.png");
            }
            if (ptr)
              ::GlobalUnlock(h);
          }
          ::CloseClipboard();
          refresh_ui(hwnd);
        }
        continue;
      }
      if (msg.wParam == VK_OEM_COMMA) {
        show_prefs_dialog(hwnd);
        continue;
      }
    }
    ::TranslateMessage(&msg);
    ::DispatchMessageW(&msg);
  }
  return static_cast<int>(msg.wParam);
}
