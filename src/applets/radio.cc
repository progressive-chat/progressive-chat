// SPDX-License-Identifier: AGPL-3.0-only
// pchat.applets.radio -- Pure C++26 compiled-in Progressive Radio ecosystem
// applet (mirroring MaurerAnton/progressive-radio architecture: stations,
// favorites, live radio-browser.info directory client, ICY StreamTitle parser,
// shared Voyage theme, and adaptive wake_in_ms() render cadence).
export module pchat.applets.radio;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.net.url;
import pchat.net.http;

export namespace pchat::applets::radio {

namespace json = pchat::core::json;

struct station {
  std::string uuid;
  std::string name;
  std::string stream_url;
  std::string tags;
  std::string country;
  std::string codec = "MP3";
  std::uint32_t bitrate_kbps = 128;
  bool favorite = false;
};

struct track_meta {
  std::string artist;
  std::string title;
  std::string raw_stream_title;
};

enum class playback_state : std::uint8_t {
  stopped = 0,
  buffering = 1,
  playing = 2,
  error = 3,
};

[[nodiscard]] constexpr std::string_view state_label(playback_state s) noexcept {
  switch (s) {
    case playback_state::stopped: return "Stopped";
    case playback_state::buffering: return "Buffering";
    case playback_state::playing: return "Playing";
    case playback_state::error: return "Error";
  }
  return "Stopped";
}

// Parse Icecast/Shoutcast ICY metadata block (`StreamTitle='Artist - Song';StreamUrl='';`).
[[nodiscard]] inline track_meta parse_icy_metadata(std::string_view icy_raw) {
  track_meta m;
  const std::string_view needle = "StreamTitle='";
  const std::size_t pos = icy_raw.find(needle);
  if (pos == std::string_view::npos)
    return m;
  const std::size_t start = pos + needle.size();
  const std::size_t end = icy_raw.find("';", start);
  const std::string_view val =
      end == std::string_view::npos ? icy_raw.substr(start) : icy_raw.substr(start, end - start);
  m.raw_stream_title = std::string(val);
  if (const std::size_t sep = val.find(" - "); sep != std::string_view::npos) {
    m.artist = std::string(val.substr(0, sep));
    m.title = std::string(val.substr(sep + 3));
  } else {
    m.title = m.raw_stream_title;
  }
  return m;
}

// Build live radio-browser.info JSON station search request (same directory as progressive-radio).
[[nodiscard]] inline net::http_request build_directory_search_request(
    std::string_view query, std::uint32_t limit = 15,
    std::string_view mirror_base = "https://de1.api.radio-browser.info") {
  std::string base(mirror_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/json/stations/search?name=" + net::url_encode(query) +
            "&hidebroken=true&order=votes&reverse=true&limit=" + std::to_string(limit);
  req.headers.push_back({"Accept", "application/json"});
  return req;
}

[[nodiscard]] inline std::vector<station> parse_directory_stations(std::string_view raw_json) {
  std::vector<station> out;
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_array())
    return out;
  for (const auto &item : *doc->as_array()) {
    if (!item.is_object())
      continue;
    station s;
    s.uuid = std::string(item.string_at("stationuuid", ""));
    s.name = std::string(item.string_at("name", ""));
    s.stream_url = std::string(item.string_at("url_resolved", item.string_at("url", "")));
    s.tags = std::string(item.string_at("tags", ""));
    s.country = std::string(item.string_at("countrycode", ""));
    s.codec = std::string(item.string_at("codec", "MP3"));
    s.bitrate_kbps = static_cast<std::uint32_t>(std::max<std::int64_t>(0, item.int_at("bitrate", 128)));
    if (!s.name.empty() && !s.stream_url.empty())
      out.push_back(std::move(s));
  }
  return out;
}

// Embedded Progressive Radio controller mounted inside pchat.wm::applet_kind::progressive_radio.
class radio_controller {
 public:
  radio_controller() { load_curated_defaults(); }

  void load_curated_defaults() {
    stations_ = {
        {"soma-groove", "SomaFM Groove Salad", "https://ice1.somafm.com/groovesalad-128-aac",
         "ambient, chillout, downtempo", "US", "AAC", 128, true},
        {"soma-defcon", "SomaFM DEF CON Radio", "https://ice1.somafm.com/defcon-128-aac",
         "electronic, hacker, cyberpunk", "US", "AAC", 128, true},
        {"soma-drone", "SomaFM Drone Zone", "https://ice1.somafm.com/dronezone-128-aac",
         "atmospheric, deep space, ambient", "US", "AAC", 128, false},
        {"rp-main", "Radio Paradise Main Mix", "https://stream.radioparadise.com/aac-128",
         "eclectic, rock, indie", "US", "AAC", 128, false},
        {"nightride-synth", "Nightride FM Synthwave", "https://stream.nightride.fm/nightride.m4a",
         "synthwave, retrowave, coding", "EU", "AAC", 160, true},
    };
    active_index_ = 0;
    now_playing_ = {"SomaFM", "Ambient Coding Flow", "SomaFM - Ambient Coding Flow"};
  }

  void play_current() {
    if (stations_.empty())
      return;
    state_ = playback_state::playing;
    if (now_playing_.title.empty())
      now_playing_ = {stations_[active_index_].name, "Live Stream", stations_[active_index_].name};
  }

  void toggle_play_pause() {
    if (state_ == playback_state::playing || state_ == playback_state::buffering)
      state_ = playback_state::stopped;
    else
      play_current();
  }

  void next_station() {
    if (stations_.empty())
      return;
    active_index_ = (active_index_ + 1u) % stations_.size();
    now_playing_ = {stations_[active_index_].name, "Tuned (" + stations_[active_index_].codec + ")",
                    stations_[active_index_].name};
    if (state_ != playback_state::stopped)
      state_ = playback_state::playing;
  }

  void prev_station() {
    if (stations_.empty())
      return;
    active_index_ = (active_index_ + stations_.size() - 1u) % stations_.size();
    now_playing_ = {stations_[active_index_].name, "Tuned (" + stations_[active_index_].codec + ")",
                    stations_[active_index_].name};
    if (state_ != playback_state::stopped)
      state_ = playback_state::playing;
  }

  void toggle_favorite() {
    if (active_index_ < stations_.size())
      stations_[active_index_].favorite = !stations_[active_index_].favorite;
  }

  bool select_station(std::size_t idx) {
    if (idx >= stations_.size())
      return false;
    active_index_ = idx;
    now_playing_ = {stations_[active_index_].name, "Tuned (" + stations_[active_index_].codec + ")",
                    stations_[active_index_].name};
    if (state_ != playback_state::stopped)
      state_ = playback_state::playing;
    return true;
  }

  [[nodiscard]] std::optional<std::size_t> jump_to_station(std::string_view query) {
    if (query.empty() || stations_.empty())
      return std::nullopt;
    std::size_t idx = 0;
    auto [ptr, ec] = std::from_chars(query.data(), query.data() + query.size(), idx);
    if (ec == std::errc{} && ptr == query.data() + query.size()) {
      if (select_station(idx))
        return idx;
      return std::nullopt;
    }
    auto lower = [](std::string_view s) {
      std::string out;
      out.reserve(s.size());
      for (char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        out.push_back((u >= 'A' && u <= 'Z') ? static_cast<char>(u - 'A' + 'a') : c);
      }
      return out;
    };
    const std::string needle = lower(query);
    for (std::size_t i = 0; i < stations_.size(); ++i) {
      if (lower(stations_[i].name).find(needle) != std::string::npos ||
          lower(stations_[i].tags).find(needle) != std::string::npos ||
          lower(stations_[i].uuid).find(needle) != std::string::npos) {
        (void)select_station(i);
        return i;
      }
    }
    return std::nullopt;
  }

  [[nodiscard]] std::vector<std::size_t> favorite_indices() const {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < stations_.size(); ++i)
      if (stations_[i].favorite)
        out.push_back(i);
    return out;
  }

  void toggle_mute() noexcept { muted_ = !muted_; }

  void set_volume(int percent) noexcept {
    volume_pct_ = std::clamp(percent, 0, 100);
    if (volume_pct_ > 0)
      muted_ = false;
  }

  void adjust_volume(int delta) noexcept { set_volume(volume_pct_ + delta); }

  void apply_icy_metadata(std::string_view raw) {
    track_meta m = parse_icy_metadata(raw);
    if (!m.raw_stream_title.empty())
      now_playing_ = std::move(m);
  }

  void merge_directory_results(std::vector<station> discovered) {
    if (discovered.empty())
      return;
    stations_ = std::move(discovered);
    active_index_ = 0;
  }

  // Adaptive wake cadence matching MaurerAnton/progressive-radio.
  [[nodiscard]] double next_wake_ms(bool visualizer_visible = true) const noexcept {
    if (state_ == playback_state::buffering)
      return 250.0;
    if (state_ == playback_state::playing)
      return visualizer_visible ? 95.0 : 1000.0;
    return std::numeric_limits<double>::infinity();
  }

  [[nodiscard]] const station *current_station() const noexcept {
    return active_index_ < stations_.size() ? &stations_[active_index_] : nullptr;
  }
  [[nodiscard]] const std::vector<station> &stations() const noexcept { return stations_; }
  [[nodiscard]] playback_state state() const noexcept { return state_; }
  [[nodiscard]] const track_meta &now_playing() const noexcept { return now_playing_; }
  [[nodiscard]] int volume_pct() const noexcept { return muted_ ? 0 : volume_pct_; }
  [[nodiscard]] bool muted() const noexcept { return muted_; }

 private:
  std::vector<station> stations_;
  std::size_t active_index_ = 0;
  playback_state state_ = playback_state::stopped;
  track_meta now_playing_{};
  int volume_pct_ = 75;
  bool muted_ = false;
};

}  // namespace pchat::applets::radio
