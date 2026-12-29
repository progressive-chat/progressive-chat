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
  static constexpr std::array<std::string_view, 5> kSupportedLanguages = {
      "en", "de", "ru", "es", "fr"};

  catalog() { load_english_defaults(); }

  [[nodiscard]] static constexpr const std::array<std::string_view, 5> &
  supported_languages() noexcept {
    return kSupportedLanguages;
  }

  [[nodiscard]] static std::string normalize_language(std::string_view code) {
    std::string out;
    out.reserve(code.size());
    for (char c : code) {
      if (c == '-' || c == '_')
        break;
      if (c >= 'A' && c <= 'Z')
        out.push_back(static_cast<char>(c - 'A' + 'a'));
      else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
        out.push_back(c);
    }
    return out;
  }

  [[nodiscard]] static constexpr bool is_supported_language(std::string_view code) noexcept {
    for (const auto lang : kSupportedLanguages) {
      if (lang == code)
        return true;
    }
    return false;
  }

  [[nodiscard]] static constexpr std::string_view next_language(std::string_view current) noexcept {
    for (std::size_t i = 0; i < kSupportedLanguages.size(); ++i) {
      if (kSupportedLanguages[i] == current)
        return kSupportedLanguages[(i + 1u) % kSupportedLanguages.size()];
    }
    return kSupportedLanguages[0];
  }

  [[nodiscard]] static constexpr std::string_view language_display_name(
      std::string_view code) noexcept {
    if (code == "en") return "English";
    if (code == "de") return "German";
    if (code == "ru") return "Russian";
    if (code == "es") return "Spanish";
    if (code == "fr") return "French";
    return "English";
  }

  [[nodiscard]] static constexpr std::string_view language_short_code(
      std::string_view code) noexcept {
    if (code == "de") return "DE";
    if (code == "ru") return "RU";
    if (code == "es") return "ES";
    if (code == "fr") return "FR";
    return "EN";
  }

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
        {"btn.lang", "Lang"},
        {"radio.play", "Play"},
        {"radio.stop", "Stop"},
        {"radio.prev", "Prev"},
        {"radio.next", "Next"},
        {"composer.placeholder", "Message or /help..."},
        {"status.typing", "is typing..."},
        {"push.unifiedpush", "UnifiedPush"},
    };
    active_ = defaults_;
  }

  // Built-in pure-ASCII JSON fallback catalogs matching `l10n/ui/{en,de,ru,es,fr}.json`
  // (the five languages of `maureranton.com`) so localization works even when
  // launched outside the source tree or inside sandboxed mobile/WASM bundles.
  bool load_builtin(std::string_view lang_code) {
    const std::string norm = normalize_language(lang_code);
    if (norm == "en") {
      load_english_defaults();
      return true;
    }
    if (norm == "de") {
      return load_json(
          "de",
          R"({"app.title":"Progressive Chat","nav.all_chats":"ALLE CHATS","btn.e2ee":"E2EE","btn.call":"Anruf","btn.pip":"PiP","btn.eq":"EQ","btn.voyage":"Voyage","btn.tri_preset":"Chat+KI+Radio","btn.accent":"Akzent","btn.web":"Web","btn.lang":"Sprache","radio.play":"Abspielen","radio.stop":"Stopp","radio.prev":"Zur\u00fcck","radio.next":"Weiter","composer.placeholder":"Nachricht oder /help...","status.typing":"tippt...","push.unifiedpush":"UnifiedPush"})");
    }
    if (norm == "ru") {
      return load_json(
          "ru",
          R"({"app.title":"\u041f\u0440\u043e\u0433\u0440\u0435\u0441\u0441\u0438\u0432 \u0427\u0430\u0442","nav.all_chats":"\u0412\u0421\u0415 \u0427\u0410\u0422\u042b","btn.e2ee":"\u0428\u0438\u0444\u0440","btn.call":"\u0417\u0432\u043e\u043d\u043e\u043a","btn.pip":"PiP","btn.eq":"\u0412\u044b\u0440\u043e\u0432\u043d","btn.voyage":"\u0412\u043e\u044f\u0436","btn.tri_preset":"\u0427\u0430\u0442+\u0418\u0418+\u0420\u0430\u0434\u0438\u043e","btn.accent":"\u0410\u043a\u0446\u0435\u043d\u0442","btn.web":"\u0412\u0435\u0431","btn.lang":"\u042f\u0437\u044b\u043a","radio.play":"\u0418\u0433\u0440\u0430\u0442\u044c","radio.stop":"\u0421\u0442\u043e\u043f","radio.prev":"\u041f\u0440\u0435\u0434","radio.next":"\u0421\u043b\u0435\u0434","composer.placeholder":"\u0421\u043e\u043e\u0431\u0449\u0435\u043d\u0438\u0435 \u0438\u043b\u0438 /help...","status.typing":"\u043f\u0435\u0447\u0430\u0442\u0430\u0435\u0442...","push.unifiedpush":"UnifiedPush"})");
    }
    if (norm == "es") {
      return load_json(
          "es",
          R"({"app.title":"Progressive Chat","nav.all_chats":"TODOS LOS CHATS","btn.e2ee":"E2EE","btn.call":"Llamar","btn.pip":"PiP","btn.eq":"Ecual.","btn.voyage":"Voyage","btn.tri_preset":"Chat+IA+Radio","btn.accent":"Acento","btn.web":"Web","btn.lang":"Idioma","radio.play":"Reproducir","radio.stop":"Detener","radio.prev":"Ant.","radio.next":"Sig.","composer.placeholder":"Mensaje o /help...","status.typing":"est\u00e1 escribiendo...","push.unifiedpush":"UnifiedPush"})");
    }
    if (norm == "fr") {
      return load_json(
          "fr",
          R"({"app.title":"Progressive Chat","nav.all_chats":"TOUTES LES DISCUSSIONS","btn.e2ee":"Chiffr\u00e9","btn.call":"Appeler","btn.pip":"PiP","btn.eq":"\u00c9q.","btn.voyage":"Voyage","btn.tri_preset":"Chat+IA+Radio","btn.accent":"Accent","btn.web":"Web","btn.lang":"Langue","radio.play":"Lecture","radio.stop":"Arr\u00eat","radio.prev":"Pr\u00e9c.","radio.next":"Suiv.","composer.placeholder":"Message ou /help...","status.typing":"est en train d'\u00e9crire...","push.unifiedpush":"UnifiedPush"})");
    }
    return false;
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

  bool load_language(std::string_view lang_code) {
    const std::string norm = normalize_language(lang_code);
    if (norm.empty())
      return false;
    const std::filesystem::path rel = std::filesystem::path("l10n") / "ui" / (norm + ".json");
    if (load_file(norm, rel) || load_file(norm, ".." / rel) ||
        load_file(norm, std::filesystem::path("..") / ".." / rel)) {
      return true;
    }
    return load_builtin(norm);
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
