// SPDX-License-Identifier: AGPL-3.0-only
// pchat.agent.scheduler -- Pure C++26 Hermes Persistent Cron & One-Shot
// Heartbeat Scheduler (0% Rust) supporting 5-field standard cron expressions
// (`minute hour dom month dow`: *, */n, ranges, comma lists), one-shot timers,
// max-run caps, UTC civil calendar matching, and JSON vault serialization.
export module pchat.agent.scheduler;

import std;
import pchat.core.types;
import pchat.core.json;

export namespace pchat::agent::scheduler {

namespace json = pchat::core::json;

struct utc_calendar {
  int year = 1970;
  int month = 1;   // 1..12
  int day = 1;     // 1..31
  int hour = 0;    // 0..23
  int minute = 0;  // 0..59
  int dow = 4;     // 0=Sun..6=Sat
};

// Thread-safe UTC civil calendar conversion (Howard Hinnant algorithm).
[[nodiscard]] constexpr utc_calendar utc_from_epoch_ms(core::moment epoch_ms) noexcept {
  const std::int64_t total_sec = epoch_ms >= 0 ? (epoch_ms / 1000) : ((epoch_ms - 999) / 1000);
  const std::int64_t days = total_sec >= 0 ? (total_sec / 86400) : ((total_sec - 86399) / 86400);
  const std::int64_t rem_sec = total_sec - days * 86400;

  const std::int64_t z = days + 719468;
  const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const std::uint64_t doe = static_cast<std::uint64_t>(z - era * 146097);
  const std::uint64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  std::int64_t y = static_cast<std::int64_t>(yoe) + era * 400;
  const std::uint64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const std::uint64_t mp = (5 * doy + 2) / 153;
  const int d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
  const int m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
  y += (m <= 2 ? 1 : 0);

  // 1970-01-01 was Thursday (dow = 4).
  int dow = static_cast<int>((days + 4) % 7);
  if (dow < 0)
    dow += 7;

  return {static_cast<int>(y), m, d, static_cast<int>(rem_sec / 3600),
          static_cast<int>((rem_sec % 3600) / 60), dow};
}

class cron_field {
 public:
  [[nodiscard]] static std::optional<cron_field> parse(std::string_view expr, int min_v,
                                                       int max_v) {
    if (expr.empty())
      return std::nullopt;
    cron_field out;
    out.min_ = min_v;
    out.max_ = max_v;

    std::size_t pos = 0;
    while (pos <= expr.size()) {
      const std::size_t comma = expr.find(',', pos);
      const std::string_view part =
          comma == std::string_view::npos ? expr.substr(pos) : expr.substr(pos, comma - pos);
      if (part.empty())
        return std::nullopt;

      int step = 1;
      std::string_view range_part = part;
      if (const std::size_t slash = part.find('/'); slash != std::string_view::npos) {
        range_part = part.substr(0, slash);
        const std::string_view step_sv = part.substr(slash + 1);
        auto [p, ec] = std::from_chars(step_sv.data(), step_sv.data() + step_sv.size(), step);
        if (ec != std::errc{} || p != step_sv.data() + step_sv.size() || step <= 0)
          return std::nullopt;
      }

      int lo = min_v;
      int hi = max_v;
      if (range_part == "*") {
        lo = min_v;
        hi = max_v;
      } else if (const std::size_t dash = range_part.find('-'); dash != std::string_view::npos) {
        const std::string_view a = range_part.substr(0, dash);
        const std::string_view b = range_part.substr(dash + 1);
        auto [pa, eca] = std::from_chars(a.data(), a.data() + a.size(), lo);
        auto [pb, ecb] = std::from_chars(b.data(), b.data() + b.size(), hi);
        if (eca != std::errc{} || ecb != std::errc{} || pa != a.data() + a.size() ||
            pb != b.data() + b.size() || lo > hi || lo < min_v || hi > max_v) {
          return std::nullopt;
        }
      } else {
        auto [pv, ec] = std::from_chars(range_part.data(), range_part.data() + range_part.size(), lo);
        if (ec != std::errc{} || pv != range_part.data() + range_part.size() || lo < min_v ||
            lo > max_v) {
          return std::nullopt;
        }
        hi = (part.find('/') != std::string_view::npos) ? max_v : lo;
      }

      for (int v = lo; v <= hi; v += step)
        out.allowed_.set(static_cast<std::size_t>(v));

      if (comma == std::string_view::npos)
        break;
      pos = comma + 1;
    }
    return out;
  }

  [[nodiscard]] bool matches(int v) const noexcept {
    if (v < min_ || v > max_)
      return false;
    return allowed_.test(static_cast<std::size_t>(v));
  }

 private:
  int min_ = 0;
  int max_ = 59;
  std::bitset<64> allowed_{};
};

struct cron_schedule {
  cron_field minute;
  cron_field hour;
  cron_field dom;
  cron_field month;
  cron_field dow;

  [[nodiscard]] static std::optional<cron_schedule> parse(std::string_view expr) {
    std::vector<std::string_view> parts;
    std::size_t i = 0;
    while (i < expr.size()) {
      while (i < expr.size() && (expr[i] == ' ' || expr[i] == '\t'))
        ++i;
      if (i >= expr.size())
        break;
      const std::size_t start = i;
      while (i < expr.size() && expr[i] != ' ' && expr[i] != '\t')
        ++i;
      parts.push_back(expr.substr(start, i - start));
    }
    if (parts.size() != 5u)
      return std::nullopt;
    auto m = cron_field::parse(parts[0], 0, 59);
    auto h = cron_field::parse(parts[1], 0, 23);
    auto d = cron_field::parse(parts[2], 1, 31);
    auto mo = cron_field::parse(parts[3], 1, 12);
    auto w = cron_field::parse(parts[4], 0, 6);
    if (!m || !h || !d || !mo || !w)
      return std::nullopt;
    return cron_schedule{*m, *h, *d, *mo, *w};
  }

  [[nodiscard]] bool matches(const utc_calendar &c) const noexcept {
    return minute.matches(c.minute) && hour.matches(c.hour) && dom.matches(c.day) &&
           month.matches(c.month) && dow.matches(c.dow);
  }
};

struct scheduled_job {
  std::string id;
  std::string name;
  std::string cron_expr;  // Empty when one-shot timer
  std::string prompt;
  core::room_id target_room;
  core::moment one_shot_due_ms = 0;
  std::uint32_t max_runs = 0;  // 0 = unlimited for cron
  std::uint32_t runs_completed = 0;
  core::moment last_run_minute = -1;
  bool enabled = true;
  bool send_as_chat_message = false;
};

class hermes_scheduler {
 public:
  [[nodiscard]] std::optional<std::string> add_cron(std::string name, std::string cron_expr,
                                                    std::string prompt, core::room_id target_room,
                                                    std::uint32_t max_runs = 0) {
    const auto parsed = cron_schedule::parse(cron_expr);
    if (!parsed || name.empty() || prompt.empty())
      return std::nullopt;
    scheduled_job job;
    job.id = "cron-" + std::to_string(next_id_++);
    job.name = std::move(name);
    job.cron_expr = std::move(cron_expr);
    job.prompt = std::move(prompt);
    job.target_room = std::move(target_room);
    job.max_runs = max_runs;
    const std::string id = job.id;
    jobs_.push_back({std::move(job), *parsed});
    return id;
  }

  [[nodiscard]] std::string add_one_shot(std::string name, core::moment due_ms, std::string prompt,
                                         core::room_id target_room) {
    scheduled_job job;
    job.id = "timer-" + std::to_string(next_id_++);
    job.name = std::move(name);
    job.prompt = std::move(prompt);
    job.target_room = std::move(target_room);
    job.one_shot_due_ms = due_ms;
    job.max_runs = 1;
    const std::string id = job.id;
    jobs_.push_back({std::move(job), std::nullopt});
    return id;
  }

  [[nodiscard]] std::string add_scheduled_message(core::moment due_ms, std::string message,
                                                  core::room_id target_room) {
    scheduled_job job;
    job.id = "sched-" + std::to_string(next_id_++);
    job.name = "scheduled-msg";
    job.prompt = std::move(message);
    job.target_room = std::move(target_room);
    job.one_shot_due_ms = due_ms;
    job.max_runs = 1;
    job.send_as_chat_message = true;
    const std::string id = job.id;
    jobs_.push_back({std::move(job), std::nullopt});
    return id;
  }

  bool remove(std::string_view id_or_name) {
    const std::size_t before = jobs_.size();
    std::erase_if(jobs_, [&](const entry &e) {
      return e.job.id == id_or_name || e.job.name == id_or_name;
    });
    return jobs_.size() < before;
  }

  // Evaluate all scheduled jobs at `now_ms`; returns jobs triggered on this tick.
  [[nodiscard]] std::vector<scheduled_job> tick(core::moment now_ms) {
    std::vector<scheduled_job> fired;
    const core::moment epoch_min = now_ms / 60'000;
    const utc_calendar cal = utc_from_epoch_ms(now_ms);
    for (auto &e : jobs_) {
      if (!e.job.enabled)
        continue;
      bool due = false;
      if (e.parsed) {
        if (e.job.last_run_minute != epoch_min && e.parsed->matches(cal))
          due = true;
      } else if (e.job.one_shot_due_ms > 0 && now_ms >= e.job.one_shot_due_ms) {
        due = true;
      }
      if (!due)
        continue;
      e.job.last_run_minute = epoch_min;
      ++e.job.runs_completed;
      if (e.job.max_runs > 0 && e.job.runs_completed >= e.job.max_runs)
        e.job.enabled = false;
      fired.push_back(e.job);
    }
    return fired;
  }

  [[nodiscard]] std::string serialize_json() const {
    json::array arr;
    for (const auto &e : jobs_) {
      json::object o;
      o.insert_or_assign("id", json::value(e.job.id));
      o.insert_or_assign("name", json::value(e.job.name));
      o.insert_or_assign("cron_expr", json::value(e.job.cron_expr));
      o.insert_or_assign("prompt", json::value(e.job.prompt));
      o.insert_or_assign("room", json::value(e.job.target_room.value));
      o.insert_or_assign("one_shot_due_ms", json::value(e.job.one_shot_due_ms));
      o.insert_or_assign("max_runs", json::value(static_cast<std::int64_t>(e.job.max_runs)));
      o.insert_or_assign("runs_completed",
                         json::value(static_cast<std::int64_t>(e.job.runs_completed)));
      o.insert_or_assign("enabled", json::value(e.job.enabled));
      o.insert_or_assign("send_as_chat_message", json::value(e.job.send_as_chat_message));
      arr.emplace_back(std::move(o));
    }
    return json::dump_canonical(json::value(std::move(arr)));
  }

  std::size_t restore_json(std::string_view raw) {
    auto doc = json::parse(raw);
    if (!doc || !doc->is_array())
      return 0;
    jobs_.clear();
    std::size_t loaded = 0;
    for (const auto &item : *doc->as_array()) {
      if (!item.is_object())
        continue;
      scheduled_job j;
      j.id = std::string(item.string_at("id", ""));
      j.name = std::string(item.string_at("name", ""));
      j.cron_expr = std::string(item.string_at("cron_expr", ""));
      j.prompt = std::string(item.string_at("prompt", ""));
      j.target_room = core::room_id{std::string(item.string_at("room", ""))};
      j.one_shot_due_ms = item.int_at("one_shot_due_ms", 0);
      j.max_runs = static_cast<std::uint32_t>(std::max<std::int64_t>(0, item.int_at("max_runs", 0)));
      j.runs_completed =
          static_cast<std::uint32_t>(std::max<std::int64_t>(0, item.int_at("runs_completed", 0)));
      j.enabled = item.bool_at("enabled", true);
      j.send_as_chat_message = item.bool_at("send_as_chat_message", false);
      std::optional<cron_schedule> parsed;
      if (!j.cron_expr.empty()) {
        parsed = cron_schedule::parse(j.cron_expr);
        if (!parsed)
          continue;
      }
      jobs_.push_back({std::move(j), std::move(parsed)});
      ++loaded;
    }
    return loaded;
  }

  [[nodiscard]] std::size_t size() const noexcept { return jobs_.size(); }

  [[nodiscard]] std::string list_summary() const {
    if (jobs_.empty())
      return "Hermes scheduler: 0 jobs configured.";
    std::string out = "Hermes scheduler (" + std::to_string(jobs_.size()) + " job(s)):";
    for (const auto &e : jobs_) {
      out += " " + e.job.id + "[" + e.job.name + ":" +
             (e.job.cron_expr.empty() ? "oneshot" : e.job.cron_expr) +
             (e.job.enabled ? ":on" : ":done") + "]";
    }
    return out;
  }

 private:
  struct entry {
    scheduled_job job;
    std::optional<cron_schedule> parsed;
  };
  std::vector<entry> jobs_;
  std::uint64_t next_id_ = 1;
};

}  // namespace pchat::agent::scheduler
