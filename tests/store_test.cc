// SPDX-License-Identifier: AGPL-3.0-only
// Unit tests for Milestone 2 storage: PCV1 encrypted vault seal/open/tamper,
// offline-first backdated outbox, Voyage structured search, and JSON/TXT export.
module;
#include "tests.h"

export module pchat.test.store;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.store.vault;

int main() {
  using namespace pchat;
  using namespace pchat::store;

  // PCV1 authenticated vault roundtrip + wrong passphrase & tamper rejection
  const std::string secret_str = "megolm-session-key-0123456789abcdef";
  const std::span<const std::uint8_t> plain(
      reinterpret_cast<const std::uint8_t *>(secret_str.data()), secret_str.size());
  const std::array<std::uint8_t, 16> salt = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  auto sealed = seal_vault(plain, "correct-horse-battery-staple", salt);
  const auto opened = open_vault(sealed, "correct-horse-battery-staple");
  PCHAT_EXPECT(opened.has_value() && opened->size() == plain.size());
  PCHAT_EXPECT(std::string(reinterpret_cast<const char *>(opened->data()), opened->size()) ==
               secret_str);
  PCHAT_EXPECT(!open_vault(sealed, "wrong-passphrase").has_value());
  sealed[22] ^= 0x01u;  // Flip 1 bit in ciphertext
  PCHAT_EXPECT(!open_vault(sealed, "correct-horse-battery-staple").has_value());

  // Offline-first backdated outbox deduplication & retry backoff
  outbox_queue q;
  PCHAT_EXPECT(q.enqueue({"txn-1", core::room_id{"!r:m"}, "Offline hello", 1000, 0, 1000}));
  PCHAT_EXPECT(!q.enqueue({"txn-1", core::room_id{"!r:m"}, "Duplicate", 1000, 0, 1000}));
  PCHAT_EXPECT(q.due_at(1000).size() == 1);
  q.mark_retry("txn-1", 1000, 5000);
  PCHAT_EXPECT(q.due_at(3000).empty());
  PCHAT_EXPECT(q.due_at(6000).size() == 1);
  PCHAT_EXPECT(q.acknowledge("txn-1") && q.size() == 0);

  // Voyage structured search (from:, has:link, has:code, "exact phrase")
  std::vector<core::timeline_event> events;
  events.push_back({.id = core::event_id{"$1"},
                    .sender = core::user_id{"@alice:matrix.org"},
                    .sender_display_name = "Alice",
                    .body = "Check https://progressive.chat for C++26 modules",
                    .origin_server_ts = 100});
  events.push_back({.id = core::event_id{"$2"},
                    .sender = core::user_id{"@bob:matrix.org"},
                    .sender_display_name = "Bob",
                    .body = "Here is `cmake --build build` snippet",
                    .origin_server_ts = 200});
  events.push_back({.id = core::event_id{"$3"},
                    .sender = core::user_id{"@alice:matrix.org"},
                    .sender_display_name = "Alice",
                    .kind = core::message_kind::redacted,
                    .body = "secret deleted",
                    .origin_server_ts = 300});

  const auto q1 = parse_search_query("from:alice has:link \"c++26 modules\"");
  const auto hits1 = search_timeline(events, q1);
  PCHAT_EXPECT(hits1.size() == 1 && hits1[0]->id.value == "$1");

  const auto q2 = parse_search_query("has:code cmake");
  const auto hits2 = search_timeline(events, q2);
  PCHAT_EXPECT(hits2.size() == 1 && hits2[0]->id.value == "$2");

  // Room export (JSON & Plain Text) with unified redacted wording
  core::room_summary room{.id = core::room_id{"!r:m"}, .name = "Dev Room"};
  const std::string exp_json = export_room_json(room, events);
  PCHAT_EXPECT(exp_json.find("\"Message redacted\"") != std::string::npos);
  PCHAT_EXPECT(exp_json.find("secret deleted") == std::string::npos);
  const std::string exp_txt = export_room_text(room, events);
  PCHAT_EXPECT(exp_txt.find("# Dev Room (!r:m)") != std::string::npos);

  return pchat::test::finish("pchat-store-test");
}
