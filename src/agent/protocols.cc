// SPDX-License-Identifier: AGPL-3.0-only
// pchat.agent.protocols -- Pure C++26 MCP (Model Context Protocol), LSP 3.17
// (Language Server Protocol), Hermes persistent episodic/semantic memory &
// self-evolving skills store, and VT100/ANSI terminal ring buffer.
export module pchat.agent.protocols;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.agent.harness;

export namespace pchat::agent::protocols {

namespace json = pchat::core::json;

// ---------------------------------------------------------------------------
// 1. JSON-RPC 2.0 Content-Length Framing (Shared by LSP 3.17 & MCP stdio)
// ---------------------------------------------------------------------------

[[nodiscard]] inline std::string encode_jsonrpc_frame(std::string_view json_body) {
  return "Content-Length: " + std::to_string(json_body.size()) + "\r\n\r\n" +
         std::string(json_body);
}

class jsonrpc_frame_decoder {
 public:
  [[nodiscard]] std::vector<std::string> feed(std::string_view chunk) {
    buf_.append(chunk);
    std::vector<std::string> frames;
    for (;;) {
      const std::size_t sep = buf_.find("\r\n\r\n");
      if (sep == std::string::npos)
        break;
      const std::string_view headers(buf_.data(), sep);
      std::size_t content_len = 0;
      bool found = false;
      std::size_t pos = 0;
      while (pos < headers.size()) {
        const std::size_t nl = headers.find("\r\n", pos);
        const std::string_view line =
            nl == std::string_view::npos ? headers.substr(pos) : headers.substr(pos, nl - pos);
        pos = nl == std::string_view::npos ? headers.size() : nl + 2;
        if (line.starts_with("Content-Length:") || line.starts_with("content-length:")) {
          std::string_view val = line.substr(15);
          while (!val.empty() && val.front() == ' ')
            val.remove_prefix(1);
          auto [ptr, ec] = std::from_chars(val.data(), val.data() + val.size(), content_len);
          if (ec == std::errc{})
            found = true;
        }
      }
      if (!found) {
        buf_.erase(0, sep + 4);
        continue;
      }
      if (buf_.size() < sep + 4 + content_len)
        break;
      frames.emplace_back(buf_.substr(sep + 4, content_len));
      buf_.erase(0, sep + 4 + content_len);
    }
    return frames;
  }

 private:
  std::string buf_;
};

// ---------------------------------------------------------------------------
// 2. Model Context Protocol (MCP) Client Request Builders & Parsers
// ---------------------------------------------------------------------------

struct mcp_tool_info {
  std::string name;
  std::string description;
  std::string input_schema_json;
};

[[nodiscard]] inline std::string build_mcp_initialize(std::int64_t id,
                                                      std::string_view client_name = "progressive-chat") {
  json::object info;
  info.insert_or_assign("name", json::value(std::string(client_name)));
  info.insert_or_assign("version", json::value("0.1.0"));
  json::object params;
  params.insert_or_assign("protocolVersion", json::value("2025-03-26"));
  params.insert_or_assign("clientInfo", json::value(std::move(info)));
  params.insert_or_assign("capabilities", json::value(json::object{}));
  json::object req;
  req.insert_or_assign("jsonrpc", json::value("2.0"));
  req.insert_or_assign("id", json::value(id));
  req.insert_or_assign("method", json::value("initialize"));
  req.insert_or_assign("params", json::value(std::move(params)));
  return json::dump_canonical(json::value(std::move(req)));
}

[[nodiscard]] inline std::string build_mcp_tools_list(std::int64_t id) {
  json::object req;
  req.insert_or_assign("jsonrpc", json::value("2.0"));
  req.insert_or_assign("id", json::value(id));
  req.insert_or_assign("method", json::value("tools/list"));
  req.insert_or_assign("params", json::value(json::object{}));
  return json::dump_canonical(json::value(std::move(req)));
}

[[nodiscard]] inline std::vector<mcp_tool_info> parse_mcp_tools_list_response(
    std::string_view raw_json) {
  std::vector<mcp_tool_info> out;
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  const json::value *res = doc->find("result");
  const json::value *tools = res ? res->find("tools") : nullptr;
  if (!tools || !tools->is_array())
    return out;
  for (const auto &t : *tools->as_array()) {
    if (!t.is_object())
      continue;
    mcp_tool_info info;
    info.name = std::string(t.string_at("name", ""));
    info.description = std::string(t.string_at("description", ""));
    if (const json::value *sc = t.find("inputSchema"))
      info.input_schema_json = json::dump_canonical(*sc);
    if (!info.name.empty())
      out.push_back(std::move(info));
  }
  return out;
}

struct mcp_call_result {
  bool ok = false;
  bool is_error = false;
  std::string text;
};

[[nodiscard]] inline std::string build_mcp_tools_call(std::int64_t id, std::string_view tool_name,
                                                      std::string_view arguments_json = "{}") {
  json::object params;
  params.insert_or_assign("name", json::value(std::string(tool_name)));
  if (auto args = json::parse(arguments_json.empty() ? "{}" : arguments_json);
      args && args->is_object()) {
    params.insert_or_assign("arguments", std::move(*args));
  } else {
    params.insert_or_assign("arguments", json::value(json::object{}));
  }
  json::object req;
  req.insert_or_assign("jsonrpc", json::value("2.0"));
  req.insert_or_assign("id", json::value(id));
  req.insert_or_assign("method", json::value("tools/call"));
  req.insert_or_assign("params", json::value(std::move(params)));
  return json::dump_canonical(json::value(std::move(req)));
}

[[nodiscard]] inline mcp_call_result parse_mcp_tool_call_result(std::string_view raw_json) {
  mcp_call_result out;
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  if (const json::value *err = doc->find("error"); err && err->is_object()) {
    out.ok = false;
    out.is_error = true;
    out.text = std::string(err->string_at("message", "MCP JSON-RPC error"));
    return out;
  }
  const json::value *res = doc->find("result");
  if (!res || !res->is_object())
    return out;
  out.is_error = res->bool_at("isError", false);
  if (const json::value *content = res->find("content"); content && content->is_array()) {
    for (const auto &item : *content->as_array()) {
      if (!item.is_object())
        continue;
      const std::string_view txt = item.string_at("text", "");
      if (!txt.empty()) {
        if (!out.text.empty())
          out.text.push_back('\n');
        out.text.append(txt);
      }
    }
  }
  if (out.text.empty())
    out.text = json::dump_canonical(*res);
  out.ok = !out.is_error;
  return out;
}

// ---------------------------------------------------------------------------
// 3. Language Server Protocol (LSP 3.17) Builders & Diagnostics Parser
// ---------------------------------------------------------------------------

struct lsp_diagnostic {
  std::string uri;
  std::int64_t line = 0;
  std::int64_t character = 0;
  std::int64_t severity = 1;  // 1=Error, 2=Warning, 3=Info, 4=Hint
  std::string message;
};

[[nodiscard]] inline std::string build_lsp_initialize(std::int64_t id, std::string_view root_uri) {
  json::object params;
  params.insert_or_assign("rootUri", json::value(std::string(root_uri)));
  params.insert_or_assign("capabilities", json::value(json::object{}));
  json::object req;
  req.insert_or_assign("jsonrpc", json::value("2.0"));
  req.insert_or_assign("id", json::value(id));
  req.insert_or_assign("method", json::value("initialize"));
  req.insert_or_assign("params", json::value(std::move(params)));
  return encode_jsonrpc_frame(json::dump_canonical(json::value(std::move(req))));
}

[[nodiscard]] inline std::string build_lsp_definition(std::int64_t id, std::string_view uri,
                                                      std::int64_t line, std::int64_t character) {
  json::object td;
  td.insert_or_assign("uri", json::value(std::string(uri)));
  json::object pos;
  pos.insert_or_assign("line", json::value(line));
  pos.insert_or_assign("character", json::value(character));
  json::object params;
  params.insert_or_assign("textDocument", json::value(std::move(td)));
  params.insert_or_assign("position", json::value(std::move(pos)));
  json::object req;
  req.insert_or_assign("jsonrpc", json::value("2.0"));
  req.insert_or_assign("id", json::value(id));
  req.insert_or_assign("method", json::value("textDocument/definition"));
  req.insert_or_assign("params", json::value(std::move(params)));
  return encode_jsonrpc_frame(json::dump_canonical(json::value(std::move(req))));
}

[[nodiscard]] inline std::vector<lsp_diagnostic> parse_lsp_publish_diagnostics(
    std::string_view raw_json) {
  std::vector<lsp_diagnostic> out;
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object() || doc->string_at("method", "") != "textDocument/publishDiagnostics")
    return out;
  const json::value *params = doc->find("params");
  if (!params || !params->is_object())
    return out;
  const std::string uri(params->string_at("uri", ""));
  const json::value *diags = params->find("diagnostics");
  if (!diags || !diags->is_array())
    return out;
  for (const auto &d : *diags->as_array()) {
    lsp_diagnostic item;
    item.uri = uri;
    item.severity = d.int_at("severity", 1);
    item.message = std::string(d.string_at("message", ""));
    if (const json::value *range = d.find("range")) {
      if (const json::value *start = range->find("start")) {
        item.line = start->int_at("line", 0);
        item.character = start->int_at("character", 0);
      }
    }
    out.push_back(std::move(item));
  }
  return out;
}

// ---------------------------------------------------------------------------
// 4. Hermes Persistent Memory & Self-Evolving Skills Store
// ---------------------------------------------------------------------------

class hermes_memory_store {
 public:
  void upsert(std::string scope, std::string key, std::string content, core::moment now_ms) {
    for (auto &m : entries_) {
      if (m.scope == scope && m.key == key) {
        m.content = std::move(content);
        m.updated_at = now_ms;
        return;
      }
    }
    entries_.push_back({"mem-" + std::to_string(next_id_++), std::move(scope), std::move(key),
                        std::move(content), now_ms, 0});
  }

  [[nodiscard]] std::vector<const memory_entry *> recall(std::string_view query,
                                                         std::size_t limit = 5) {
    auto lower = [](std::string_view s) {
      std::string o;
      o.reserve(s.size());
      for (char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        o.push_back((u >= 'A' && u <= 'Z') ? static_cast<char>(u - 'A' + 'a') : c);
      }
      return o;
    };
    const std::string ql = lower(query);
    std::vector<const memory_entry *> hits;
    for (auto &m : entries_) {
      if (ql.empty() || lower(m.key).find(ql) != std::string::npos ||
          lower(m.content).find(ql) != std::string::npos ||
          lower(m.scope).find(ql) != std::string::npos) {
        ++m.recall_count;
        hits.push_back(&m);
        if (hits.size() >= limit)
          break;
      }
    }
    return hits;
  }

  void register_skill(skill_descriptor skill) {
    for (auto &s : skills_) {
      if (s.name == skill.name) {
        s = std::move(skill);
        return;
      }
    }
    skills_.push_back(std::move(skill));
  }

  [[nodiscard]] const skill_descriptor *find_skill(std::string_view name) const noexcept {
    for (const auto &s : skills_)
      if (s.name == name)
        return &s;
    return nullptr;
  }

  [[nodiscard]] skill_descriptor *find_skill_mut(std::string_view name) noexcept {
    for (auto &s : skills_)
      if (s.name == name)
        return &s;
    return nullptr;
  }

  bool remove_skill(std::string_view name) {
    const auto old = skills_.size();
    std::erase_if(skills_, [&](const skill_descriptor &s) { return s.name == name; });
    return skills_.size() < old;
  }

  [[nodiscard]] std::string serialize_skills_json() const {
    json::object root;
    json::array sarr;
    for (const auto &s : skills_) {
      json::object o;
      o.insert_or_assign("name", json::value(s.name));
      o.insert_or_assign("description", json::value(s.description));
      o.insert_or_assign("source_path", json::value(s.source_path));
      o.insert_or_assign("self_evolved", json::value(s.self_evolved));
      o.insert_or_assign("instructions", json::value(s.instructions));
      o.insert_or_assign("usage_count", json::value(static_cast<std::int64_t>(s.usage_count)));
      sarr.emplace_back(std::move(o));
    }
    root.insert_or_assign("count", json::value(static_cast<std::int64_t>(sarr.size())));
    root.insert_or_assign("skills", json::value(std::move(sarr)));
    return json::dump_canonical(json::value(std::move(root)));
  }

  [[nodiscard]] std::size_t memory_count() const noexcept { return entries_.size(); }
  [[nodiscard]] std::size_t skill_count() const noexcept { return skills_.size(); }
  [[nodiscard]] const std::vector<memory_entry> &entries() const noexcept { return entries_; }
  [[nodiscard]] const std::vector<skill_descriptor> &skills() const noexcept { return skills_; }

  bool set_pinned(std::string_view key, bool pinned) {
    for (auto &m : entries_) {
      if (m.key == key) {
        m.pinned = pinned;
        return true;
      }
    }
    return false;
  }

  bool remove(std::string_view key) {
    const auto old = entries_.size();
    std::erase_if(entries_, [&](const memory_entry &m) { return m.key == key; });
    return entries_.size() < old;
  }

  [[nodiscard]] std::vector<const memory_entry *> pinned_entries() const {
    std::vector<const memory_entry *> out;
    for (const auto &m : entries_)
      if (m.pinned)
        out.push_back(&m);
    return out;
  }

  [[nodiscard]] std::string format_pinned_context(std::size_t max_bytes = 2048) const {
    std::string out;
    for (const auto &m : entries_) {
      if (!m.pinned)
        continue;
      const std::string line = "- [" + m.scope + "] " + m.key + ": " + m.content + "\n";
      if (out.size() + line.size() > max_bytes)
        break;
      out += line;
    }
    return out;
  }

  [[nodiscard]] std::string export_markdown() const {
    std::string out = "# Hermes Persistent Memory (" + std::to_string(entries_.size()) +
                      " entries)\n\n";
    for (const auto &m : entries_) {
      out += "- " + std::string(m.pinned ? "[PINNED] " : "") + "**" + m.key + "** (`" + m.scope +
             "`): " + m.content + "\n";
    }
    return out;
  }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    root.insert_or_assign("next_id", json::value(static_cast<std::int64_t>(next_id_)));
    json::array earr;
    for (const auto &m : entries_) {
      json::object o;
      o.insert_or_assign("id", json::value(m.id));
      o.insert_or_assign("scope", json::value(m.scope));
      o.insert_or_assign("key", json::value(m.key));
      o.insert_or_assign("content", json::value(m.content));
      o.insert_or_assign("updated_at", json::value(m.updated_at));
      o.insert_or_assign("recall_count", json::value(static_cast<std::int64_t>(m.recall_count)));
      o.insert_or_assign("pinned", json::value(m.pinned));
      earr.emplace_back(std::move(o));
    }
    root.insert_or_assign("entries", json::value(std::move(earr)));

    json::array sarr;
    for (const auto &s : skills_) {
      json::object o;
      o.insert_or_assign("name", json::value(s.name));
      o.insert_or_assign("description", json::value(s.description));
      o.insert_or_assign("source_path", json::value(s.source_path));
      o.insert_or_assign("self_evolved", json::value(s.self_evolved));
      o.insert_or_assign("instructions", json::value(s.instructions));
      o.insert_or_assign("usage_count", json::value(static_cast<std::int64_t>(s.usage_count)));
      sarr.emplace_back(std::move(o));
    }
    root.insert_or_assign("skills", json::value(std::move(sarr)));
    return json::dump_canonical(json::value(std::move(root)));
  }

  std::size_t restore_json(std::string_view raw) {
    auto doc = json::parse(raw);
    if (!doc || !doc->is_object())
      return 0;
    entries_.clear();
    skills_.clear();
    next_id_ = static_cast<std::uint64_t>(std::max<std::int64_t>(1, doc->int_at("next_id", 1)));
    std::size_t restored = 0;
    if (const auto *earr = doc->find("entries"); earr && earr->is_array()) {
      for (const auto &v : *earr->as_array()) {
        if (!v.is_object())
          continue;
        memory_entry m;
        m.id = std::string(v.string_at("id", ""));
        m.scope = std::string(v.string_at("scope", "workspace"));
        m.key = std::string(v.string_at("key", ""));
        m.content = std::string(v.string_at("content", ""));
        m.updated_at = v.int_at("updated_at", 0);
        m.recall_count = static_cast<std::uint32_t>(std::max<std::int64_t>(0, v.int_at("recall_count", 0)));
        m.pinned = v.bool_at("pinned", false);
        if (!m.key.empty()) {
          if (m.id.empty())
            m.id = "mem-" + std::to_string(next_id_++);
          entries_.push_back(std::move(m));
          ++restored;
        }
      }
    }
    if (const auto *sarr = doc->find("skills"); sarr && sarr->is_array()) {
      for (const auto &v : *sarr->as_array()) {
        if (!v.is_object())
          continue;
        skill_descriptor s;
        s.name = std::string(v.string_at("name", ""));
        s.description = std::string(v.string_at("description", ""));
        s.source_path = std::string(v.string_at("source_path", ""));
        s.self_evolved = v.bool_at("self_evolved", false);
        s.instructions = std::string(v.string_at("instructions", ""));
        s.usage_count =
            static_cast<std::uint32_t>(std::max<std::int64_t>(0, v.int_at("usage_count", 0)));
        if (!s.name.empty()) {
          skills_.push_back(std::move(s));
          ++restored;
        }
      }
    }
    return restored;
  }

 private:
  std::vector<memory_entry> entries_;
  std::vector<skill_descriptor> skills_;
  std::uint64_t next_id_ = 1;
};

// ---------------------------------------------------------------------------
// 5. VT100 / ANSI Terminal Scrollback Buffer (Cross-Platform PTY Surface)
// ---------------------------------------------------------------------------

class terminal_buffer {
 public:
  explicit terminal_buffer(std::size_t max_lines = 500) : max_lines_(max_lines) {
    lines_.emplace_back();
  }

  // Feed raw PTY bytes; strips ANSI CSI escape sequences cleanly into visible lines.
  void feed(std::string_view raw) {
    for (char c : raw) {
      if (in_esc_) {
        if (in_csi_) {
          const unsigned char u = static_cast<unsigned char>(c);
          if (u >= 0x40u && u <= 0x7Eu) {
            in_esc_ = false;
            in_csi_ = false;
          }
          continue;
        }
        if (c == '[') {
          in_csi_ = true;
          continue;
        }
        in_esc_ = false;
        continue;
      }
      if (c == '\x1b') {
        in_esc_ = true;
        in_csi_ = false;
        continue;
      }
      if (c == '\r') {
        col_ = 0;
        continue;
      }
      if (c == '\n') {
        lines_.emplace_back();
        col_ = 0;
        if (lines_.size() > max_lines_)
          lines_.erase(lines_.begin());
        continue;
      }
      if (c == '\b') {
        if (col_ > 0)
          --col_;
        continue;
      }
      const unsigned char u = static_cast<unsigned char>(c);
      if (u >= 0x20u || c == '\t') {
        auto &line = lines_.back();
        if (col_ < line.size()) {
          line[col_++] = c;
        } else {
          line.push_back(c);
          col_ = line.size();
        }
      }
    }
  }

  [[nodiscard]] const std::vector<std::string> &lines() const noexcept { return lines_; }
  [[nodiscard]] std::string text() const {
    std::string out;
    for (std::size_t i = 0; i < lines_.size(); ++i) {
      if (i > 0)
        out.push_back('\n');
      out += lines_[i];
    }
    return out;
  }

 private:
  std::size_t max_lines_ = 500;
  std::vector<std::string> lines_;
  std::size_t col_ = 0;
  bool in_esc_ = false;
  bool in_csi_ = false;
};

}  // namespace pchat::agent::protocols
