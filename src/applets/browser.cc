// SPDX-License-Identifier: AGPL-3.0-only
// pchat.applets.browser -- Pure C++26 compiled-in Progressive Browser ecosystem
// applet slot: privacy-first zero-JS HTML reader/DOM extractor, multi-tab history,
// bookmarks, relative link resolution, and Quasi-WM host contract ready to mount
// the standalone Progressive Browser rendering engine module.
export module pchat.applets.browser;

import std;
import pchat.core.types;
import pchat.net.url;
import pchat.net.http;

export namespace pchat::applets::browser {

struct page_link {
  std::string text;
  std::string url;
};

struct parsed_page {
  std::string url;
  std::string title;
  std::vector<std::string> paragraphs;
  std::vector<page_link> links;
  std::size_t raw_bytes = 0;
  bool is_https = false;
};

namespace detail {

[[nodiscard]] inline std::string lower_ascii(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    const unsigned char u = static_cast<unsigned char>(c);
    out.push_back((u >= 'A' && u <= 'Z') ? static_cast<char>(u - 'A' + 'a') : c);
  }
  return out;
}

[[nodiscard]] inline std::string decode_html_entities(std::string_view in) {
  std::string out;
  out.reserve(in.size());
  for (std::size_t i = 0; i < in.size(); ++i) {
    if (in[i] != '&') {
      out.push_back(in[i]);
      continue;
    }
    const std::size_t semi = in.find(';', i + 1);
    if (semi == std::string_view::npos || semi - i > 10) {
      out.push_back(in[i]);
      continue;
    }
    const std::string_view ent = in.substr(i + 1, semi - i - 1);
    if (ent == "amp")
      out.push_back('&');
    else if (ent == "lt")
      out.push_back('<');
    else if (ent == "gt")
      out.push_back('>');
    else if (ent == "quot")
      out.push_back('"');
    else if (ent == "apos" || ent == "#39")
      out.push_back('\'');
    else if (ent == "nbsp")
      out.push_back(' ');
    else {
      out.push_back('&');
      continue;
    }
    i = semi;
  }
  return out;
}

[[nodiscard]] inline std::string collapse_ws(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  bool prev_space = true;
  for (char c : s) {
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      if (!prev_space) {
        out.push_back(' ');
        prev_space = true;
      }
    } else {
      out.push_back(c);
      prev_space = false;
    }
  }
  if (!out.empty() && out.back() == ' ')
    out.pop_back();
  return out;
}

[[nodiscard]] inline std::string resolve_href(std::string_view base_url, std::string_view href) {
  if (href.empty() || href.starts_with("javascript:") || href.starts_with("data:"))
    return {};
  if (href.starts_with("http://") || href.starts_with("https://"))
    return std::string(href);
  const auto base = net::parse_url(base_url);
  if (!base.valid)
    return std::string(href);
  if (href.starts_with("//"))
    return base.scheme + ":" + std::string(href);
  const std::string origin = base.scheme + "://" + base.host_header();
  if (href.front() == '/')
    return origin + std::string(href);
  std::string dir = base.path;
  const std::size_t slash = dir.rfind('/');
  dir = (slash == std::string::npos) ? "/" : dir.substr(0, slash + 1);
  return origin + dir + std::string(href);
}

}  // namespace detail

// Pure C++26 zero-JS HTML sanitizer and reader-mode DOM extractor.
[[nodiscard]] inline parsed_page parse_html_reader(std::string_view url, std::string_view html) {
  parsed_page page;
  page.url = std::string(url);
  page.raw_bytes = html.size();
  page.is_https = url.starts_with("https://");

  std::string current_para;
  std::string current_link_href;
  std::string current_link_text;
  bool in_title = false;
  bool in_link = false;
  std::string skip_until_close;  // "script", "style", "noscript"

  auto flush_para = [&] {
    std::string clean = detail::collapse_ws(detail::decode_html_entities(current_para));
    current_para.clear();
    if (!clean.empty() && page.paragraphs.size() < 48)
      page.paragraphs.push_back(std::move(clean));
  };

  std::size_t i = 0;
  while (i < html.size()) {
    if (html[i] == '<') {
      const std::size_t close = html.find('>', i + 1);
      if (close == std::string_view::npos)
        break;
      const std::string_view tag_inner = html.substr(i + 1, close - i - 1);
      i = close + 1;
      if (tag_inner.empty() || tag_inner.front() == '!')
        continue;

      const bool closing = (tag_inner.front() == '/');
      const std::string_view body = closing ? tag_inner.substr(1) : tag_inner;
      const std::size_t sp = body.find_first_of(" \t\r\n/");
      const std::string tag = detail::lower_ascii(sp == std::string_view::npos ? body : body.substr(0, sp));

      if (!skip_until_close.empty()) {
        if (closing && tag == skip_until_close)
          skip_until_close.clear();
        continue;
      }

      if (!closing && (tag == "script" || tag == "style" || tag == "noscript")) {
        skip_until_close = tag;
        continue;
      }
      if (tag == "title") {
        in_title = !closing;
        continue;
      }
      if (tag == "p" || tag == "div" || tag == "h1" || tag == "h2" || tag == "h3" || tag == "li" ||
          tag == "br" || tag == "article" || tag == "section") {
        flush_para();
      }
      if (tag == "a") {
        if (!closing) {
          const std::string lower_body = detail::lower_ascii(body);
          const std::size_t hp = lower_body.find("href=");
          if (hp != std::string::npos && hp + 5 < body.size()) {
            const char q = body[hp + 5];
            if (q == '"' || q == '\'') {
              const std::size_t endq = body.find(q, hp + 6);
              if (endq != std::string_view::npos) {
                current_link_href = detail::resolve_href(url, body.substr(hp + 6, endq - hp - 6));
                current_link_text.clear();
                in_link = !current_link_href.empty();
              }
            }
          }
        } else if (in_link) {
          const std::string label = detail::collapse_ws(detail::decode_html_entities(current_link_text));
          if (!current_link_href.empty() && page.links.size() < 64)
            page.links.push_back({label.empty() ? current_link_href : label, current_link_href});
          in_link = false;
          current_link_href.clear();
          current_link_text.clear();
        }
      }
      continue;
    }

    const std::size_t next_tag = html.find('<', i);
    const std::string_view text_chunk =
        next_tag == std::string_view::npos ? html.substr(i) : html.substr(i, next_tag - i);
    i = next_tag == std::string_view::npos ? html.size() : next_tag;
    if (!skip_until_close.empty())
      continue;
    if (in_title) {
      page.title += detail::collapse_ws(detail::decode_html_entities(text_chunk));
    } else {
      current_para.append(text_chunk);
      if (in_link)
        current_link_text.append(text_chunk);
    }
  }
  flush_para();
  if (page.title.empty())
    page.title = page.url;
  return page;
}

struct browser_tab {
  std::string url = "about:progressive";
  std::string title = "Progressive Browser";
  parsed_page page;
  std::vector<std::string> history;
  std::size_t history_index = 0;
  int status_code = 200;
  bool loading = false;
  std::string error;
};

// Embedded Progressive Browser controller mounted inside pchat.wm::applet_kind::progressive_browser.
class browser_controller {
 public:
  browser_controller() {
    bookmarks_ = {
        "https://progressive.chat",
        "https://spec.matrix.org",
        "https://ircv3.net",
        "https://xmpp.org/extensions/",
    };
    add_tab("about:progressive");
  }

  void add_tab(std::string url = "about:progressive") {
    browser_tab tab;
    tab.url = url;
    tab.history.push_back(url);
    tab.history_index = 0;
    if (url == "about:progressive")
      populate_start_page(tab);
    tabs_.push_back(std::move(tab));
    active_tab_ = tabs_.size() - 1;
  }

  bool close_tab(std::size_t idx) {
    if (tabs_.size() <= 1 || idx >= tabs_.size())
      return false;
    tabs_.erase(tabs_.begin() + static_cast<std::ptrdiff_t>(idx));
    if (active_tab_ >= tabs_.size())
      active_tab_ = tabs_.size() - 1;
    return true;
  }

  void select_tab(std::size_t idx) noexcept {
    if (idx < tabs_.size())
      active_tab_ = idx;
  }

  // Navigate active tab to URL; returns normalized URL ready for HTTP fetch (empty for about:).
  [[nodiscard]] std::string begin_navigate(std::string_view raw_url) {
    if (tabs_.empty())
      add_tab();
    auto &tab = tabs_[active_tab_];
    std::string url(raw_url);
    if (!url.starts_with("about:") && url.find("://") == std::string::npos)
      url = "https://" + url;

    if (tab.history.empty() || tab.history[tab.history_index] != url) {
      if (tab.history_index + 1 < tab.history.size())
        tab.history.resize(tab.history_index + 1);
      tab.history.push_back(url);
      tab.history_index = tab.history.size() - 1;
    }
    tab.url = url;
    tab.error.clear();
    if (url == "about:progressive") {
      populate_start_page(tab);
      return {};
    }
    tab.loading = true;
    tab.title = "Loading " + url + "...";
    return url;
  }

  [[nodiscard]] std::string go_back() {
    if (tabs_.empty())
      return {};
    auto &tab = tabs_[active_tab_];
    if (tab.history_index == 0)
      return {};
    --tab.history_index;
    tab.url = tab.history[tab.history_index];
    if (tab.url == "about:progressive") {
      populate_start_page(tab);
      return {};
    }
    tab.loading = true;
    return tab.url;
  }

  [[nodiscard]] std::string go_forward() {
    if (tabs_.empty())
      return {};
    auto &tab = tabs_[active_tab_];
    if (tab.history_index + 1 >= tab.history.size())
      return {};
    ++tab.history_index;
    tab.url = tab.history[tab.history_index];
    if (tab.url == "about:progressive") {
      populate_start_page(tab);
      return {};
    }
    tab.loading = true;
    return tab.url;
  }

  void on_http_loaded(std::string_view url, int status, std::string_view html,
                      std::string_view err = {}) {
    if (tabs_.empty())
      return;
    auto &tab = tabs_[active_tab_];
    tab.loading = false;
    tab.status_code = status;
    tab.url = std::string(url);
    if (!err.empty()) {
      tab.error = std::string(err);
      tab.title = "Load Error";
      return;
    }
    tab.error.clear();
    tab.page = parse_html_reader(url, html);
    tab.title = tab.page.title;
  }

  void toggle_bookmark() {
    if (tabs_.empty())
      return;
    const std::string &u = tabs_[active_tab_].url;
    if (u.empty() || u.starts_with("about:"))
      return;
    const auto it = std::ranges::find(bookmarks_, u);
    if (it != bookmarks_.end())
      bookmarks_.erase(it);
    else
      bookmarks_.push_back(u);
  }

  [[nodiscard]] bool is_bookmarked(std::string_view url) const noexcept {
    return std::ranges::find(bookmarks_, url) != bookmarks_.end();
  }

  [[nodiscard]] const browser_tab *active_tab() const noexcept {
    return active_tab_ < tabs_.size() ? &tabs_[active_tab_] : nullptr;
  }
  [[nodiscard]] const std::vector<browser_tab> &tabs() const noexcept { return tabs_; }
  [[nodiscard]] std::size_t active_tab_index() const noexcept { return active_tab_; }
  [[nodiscard]] const std::vector<std::string> &bookmarks() const noexcept { return bookmarks_; }
  void set_bookmarks(std::vector<std::string> bms) { bookmarks_ = std::move(bms); }

 private:
  std::vector<browser_tab> tabs_;
  std::size_t active_tab_ = 0;
  std::vector<std::string> bookmarks_;

  static void populate_start_page(browser_tab &tab) {
    tab.loading = false;
    tab.status_code = 200;
    tab.error.clear();
    tab.title = "Progressive Browser (C++26 Reader Slot)";
    tab.page = {};
    tab.page.url = "about:progressive";
    tab.page.title = tab.title;
    tab.page.is_https = false;
    tab.page.paragraphs = {
        "Progressive Browser ecosystem applet slot mounted inside Progressive Chat Quasi-WM.",
        "Zero-JS privacy reader mode ready over Tor, I2P, SOCKS5h, or Direct TLS 1.3.",
        "Use /browse <url> in the composer or click Quick Open below to fetch any page.",
    };
    tab.page.links = {
        {"Progressive Chat", "https://progressive.chat"},
        {"Matrix Spec", "https://spec.matrix.org"},
        {"IRCv3 Working Group", "https://ircv3.net"},
        {"XMPP XEPs", "https://xmpp.org/extensions/"},
    };
  }
};

}  // namespace pchat::applets::browser
