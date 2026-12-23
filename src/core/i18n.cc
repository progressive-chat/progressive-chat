// SPDX-License-Identifier: AGPL-3.0-only
// pchat.core.i18n -- Pure C++26 runtime UI localization catalog loader reading
// isolated JSON string bundles from `l10n/ui/<lang>.json` while keeping all
// source code strictly English-only.
export module pchat.core.i18n;

import std;
import pchat.core.json;

export namespace pchat::core::i18n {

class catalog {
 public:
  catalog() { load_english_defaults(); }

  void load_english_defaults() {
    lang_ = "en";
    defaults_ = {
        {"app.title", "Progressive Chat"},
        {"nav.all_chats", "ALL CHATS"},
        {"btn.e2ee", "E2EE"},
        {"btn.call", "Call"},
        {"btn.pip", "PiP"},
        {"btn.eq", "Eq"},
        {"btn.voyage", "Voyage"},
        {"btn.tri_preset", "Chat+AI+Radio"},
        {"btn.accent", "Accent"},
        {"btn.web", "Web"},
        {"radio.play", "Play"},
        {"radio.stop", "Stop"},
        {"radio.prev", "Prev"},
        {"radio.next", "Next"},
        {"composer.placeholder", "Message or /help..."},
        {"status.typing", "is typing..."},
    };
    active_ = defaults_;
  }

  bool load_json(std::string_view lang_code, std::string_view raw_json) {
    auto doc = json::parse(raw_json);
    if (!doc || !doc->is_object())
      return false;
    active_ = defaults_;
    for (const auto &[k, v] : *doc->as_object()) {
      if (v.is_string() && !v.as_string().empty())
        active_.insert_or_assign(k, std::string(v.as_string()));
    }
    lang_ = std::string(lang_code);
    return true;
  }

  bool load_file(std::string_view lang_code, const std::filesystem::path &path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs)
      return false;
    std::string raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    return load_json(lang_code, raw);
  }

  [[nodiscard]] std::string_view tr(std::string_view key,
                                    std::string_view fallback = {}) const noexcept {
    if (auto it = active_.find(key); it != active_.end())
      return it->second;
    if (auto it = defaults_.find(key); it != defaults_.end())
      return it->second;
    return fallback.empty() ? key : fallback;
  }

  [[nodiscard]] const std::string &language() const noexcept { return lang_; }
  [[nodiscard]] std::size_t entry_count() const noexcept { return active_.size(); }

 private:
  std::string lang_ = "en";
  std::map<std::string, std::string, std::less<>> defaults_;
  std::map<std::string, std::string, std::less<>> active_;
};

}  // namespace pchat::core::i18n
