// SPDX-License-Identifier: AGPL-3.0-only
// pchat.proto.xmpp -- Pure C++26 sans-I/O XMPP (RFC 6120/6121 + XEPs) stanza
// parser and builder: messages, MAM (XEP-0313), Carbons (XEP-0280),
// Corrections (XEP-0308), Replies (XEP-0461), Reactions (XEP-0444),
// Retraction (XEP-0424), Stream Management (XEP-0198), and OMEMO detection.
export module pchat.proto.xmpp;

import std;
import pchat.core.xml;

export namespace pchat::proto::xmpp {

namespace xml = pchat::core::xml;

struct jid {
  std::string local;
  std::string domain;
  std::string resource;

  [[nodiscard]] std::string bare() const {
    return local.empty() ? domain : (local + "@" + domain);
  }

  [[nodiscard]] std::string full() const {
    const std::string b = bare();
    return resource.empty() ? b : (b + "/" + resource);
  }

  [[nodiscard]] static std::optional<jid> parse(std::string_view raw) {
    if (raw.empty())
      return std::nullopt;
    jid out;
    const std::size_t slash = raw.find('/');
    const std::string_view bare_part =
        slash == std::string_view::npos ? raw : raw.substr(0, slash);
    if (slash != std::string_view::npos)
      out.resource = std::string(raw.substr(slash + 1));
    const std::size_t at = bare_part.find('@');
    if (at == std::string_view::npos) {
      out.domain = std::string(bare_part);
    } else {
      out.local = std::string(bare_part.substr(0, at));
      out.domain = std::string(bare_part.substr(at + 1));
    }
    if (out.domain.empty())
      return std::nullopt;
    return out;
  }
};

struct parsed_message {
  std::string id;
  std::string from;
  std::string to;
  std::string type;  // chat, groupchat, normal, error
  std::string body;
  std::optional<std::string> replaces_id;   // XEP-0308
  std::optional<std::string> reply_to_id;   // XEP-0461
  std::optional<std::string> retract_id;    // XEP-0424
  std::vector<std::string> reactions;       // XEP-0444
  std::optional<std::string> reaction_to;   // XEP-0444 target id
  std::optional<std::string> occupant_id;   // XEP-0421 Anonymous Occupant ID
  std::optional<std::string> fasten_to_id;  // XEP-0422 Message Fastening target
  std::optional<std::string> moderated_id;  // XEP-0425 Moderated stanza ID
  std::string moderated_by;                 // XEP-0425 Moderator JID / occupant-id
  std::string moderated_reason;             // XEP-0425 Moderation reason
  bool omemo_encrypted = false;             // XEP-0384
  bool is_carbon = false;                   // XEP-0280
};

// XEP-0198 Stream Management sequence tracker.
struct stream_management_state {
  bool enabled = false;
  std::string resume_id;
  std::uint32_t inbound_handled = 0;
  std::uint32_t outbound_sent = 0;
  std::uint32_t outbound_acked = 0;

  void on_inbound_stanza() noexcept { ++inbound_handled; }
  void on_outbound_stanza() noexcept { ++outbound_sent; }
  void on_server_ack(std::uint32_t h) noexcept { outbound_acked = h; }

  [[nodiscard]] std::uint32_t unacked_count() const noexcept {
    return outbound_sent - outbound_acked;
  }
};

[[nodiscard]] inline std::optional<parsed_message> parse_message_stanza(const xml::element &el) {
  if (el.name != "message")
    return std::nullopt;

  // Unwrap XEP-0280 Carbon (<received><forwarded><message>...) if present.
  for (const auto &c : el.children) {
    if ((c.name == "received" || c.name == "sent") &&
        c.attr("xmlns") == "urn:xmpp:carbons:2") {
      if (const auto *fwd = c.child("forwarded")) {
        if (const auto *inner = fwd->child("message")) {
          auto parsed = parse_message_stanza(*inner);
          if (parsed)
            parsed->is_carbon = true;
          return parsed;
        }
      }
    }
  }

  parsed_message out;
  out.id = std::string(el.attr("id"));
  out.from = std::string(el.attr("from"));
  out.to = std::string(el.attr("to"));
  out.type = std::string(el.attr("type", "normal"));

  for (const auto &c : el.children) {
    if (c.name == "body") {
      out.body = c.text;
    } else if (c.name == "replace" && c.attr("xmlns") == "urn:xmpp:message-correct:0") {
      out.replaces_id = std::string(c.attr("id"));
    } else if (c.name == "reply" && c.attr("xmlns") == "urn:xmpp:reply:0") {
      out.reply_to_id = std::string(c.attr("id"));
    } else if (c.name == "retract" &&
               (c.attr("xmlns") == "urn:xmpp:message-retract:1" ||
                c.attr("xmlns") == "urn:xmpp:message-retract:0")) {
      out.retract_id = std::string(c.attr("id"));
      if (const auto *mod = c.child("moderated");
          mod && (mod->attr("xmlns") == "urn:xmpp:message-moderate:1" ||
                  mod->attr("xmlns") == "urn:xmpp:message-moderate:0")) {
        out.moderated_id = out.retract_id;
        out.moderated_by = std::string(mod->attr("by"));
      }
      if (const auto *rsn = c.child("reason"))
        out.moderated_reason = rsn->text;
    } else if (c.name == "apply-to" && c.attr("xmlns") == "urn:xmpp:fasten:0") {
      out.fasten_to_id = std::string(c.attr("id"));
      if (const auto *mod = c.child("moderated");
          mod && (mod->attr("xmlns") == "urn:xmpp:message-moderate:1" ||
                  mod->attr("xmlns") == "urn:xmpp:message-moderate:0")) {
        out.moderated_id = out.fasten_to_id;
        out.moderated_by = std::string(mod->attr("by"));
        if (const auto *rsn = mod->child("reason"))
          out.moderated_reason = rsn->text;
      }
    } else if (c.name == "occupant-id" && c.attr("xmlns") == "urn:xmpp:occupant-id:0") {
      out.occupant_id = std::string(c.attr("id"));
    } else if (c.name == "reactions" && c.attr("xmlns") == "urn:xmpp:reactions:0") {
      out.reaction_to = std::string(c.attr("id"));
      for (const auto &r : c.children)
        if (r.name == "reaction" && !r.text.empty())
          out.reactions.push_back(r.text);
    } else if (c.name == "encrypted" &&
               (c.attr("xmlns") == "urn:xmpp:omemo:2" ||
                c.attr("xmlns") == "eu.siacs.conversations.axolotl")) {
      out.omemo_encrypted = true;
    }
  }
  return out;
}

[[nodiscard]] inline std::string build_chat_stanza(
    std::string_view to_jid, std::string_view msg_id, std::string_view body,
    std::string_view type = "chat", std::optional<std::string_view> reply_to_id = std::nullopt,
    std::optional<std::string_view> replaces_id = std::nullopt) {
  xml::element msg;
  msg.name = "message";
  msg.attrs.insert_or_assign("to", std::string(to_jid));
  msg.attrs.insert_or_assign("id", std::string(msg_id));
  msg.attrs.insert_or_assign("type", std::string(type));

  xml::element body_el;
  body_el.name = "body";
  body_el.text = std::string(body);
  msg.children.push_back(std::move(body_el));

  if (reply_to_id && !reply_to_id->empty()) {
    xml::element rep;
    rep.name = "reply";
    rep.attrs.insert_or_assign("xmlns", "urn:xmpp:reply:0");
    rep.attrs.insert_or_assign("id", std::string(*reply_to_id));
    msg.children.push_back(std::move(rep));
  }
  if (replaces_id && !replaces_id->empty()) {
    xml::element corr;
    corr.name = "replace";
    corr.attrs.insert_or_assign("xmlns", "urn:xmpp:message-correct:0");
    corr.attrs.insert_or_assign("id", std::string(*replaces_id));
    msg.children.push_back(std::move(corr));
  }
  return xml::serialize(msg);
}

}  // namespace pchat::proto::xmpp
