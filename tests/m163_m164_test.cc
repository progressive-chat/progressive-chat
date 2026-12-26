// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 163 + Milestone 164 (90th Headless C++26 CTest Suite):
//   * M163: Pure C++26 Okapi BM25 Relevance Search Engine & Rich Query DSL (`from:`, `in:`,
//           `before:`, `after:`, `has:media|e2ee|code|link|voice`, `"exact phrase"`, `-exclude`)
//   * M164: Multi-Room Local Analytics (`compute_store_analytics`) & Storage Quota Manager with
//           Automatic LRU Media/WAL Cache Eviction (`storage_quota_manager`, pinned protection),
//           `/search-bm25`, `/storage`, `/doctor`, `/` autocomplete & C ABI
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m163_m164;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.store.vault;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  core::chat_store store;
  const core::room_id r1{"!dev:progressive.chat"};
  const core::room_id r2{"!ops:progressive.chat"};
  {
    core::room_summary s1;
    s1.id = r1;
    s1.name = "Dev";
    store.rooms.push_back(s1);
    core::room_summary s2;
    s2.id = r2;
    s2.name = "Ops";
    store.rooms.push_back(s2);
    store.active_room = r1;
  }
  auto add_ev = [&](const core::room_id &r, std::string id, std::string sender, std::string body,
                    core::moment ts, bool e2ee = false, bool with_voice = false) {
    core::timeline_event ev;
    ev.id = core::event_id{std::move(id)};
    ev.room = r;
    ev.sender = core::user_id{std::move(sender)};
    ev.body = std::move(body);
    ev.origin_server_ts = ts;
    ev.encrypted = e2ee;
    if (with_voice) {
      core::media_attachment att;
      att.waveform = {100, 500, 900};
      ev.attachment = std::move(att);
    }
    store.append_event(std::move(ev));
  };

  add_ev(r1, "$e1", "@alice:ex", "FIPS 203 ML-KEM-768 post quantum lattice key exchange", 1000, true);
  add_ev(r1, "$e2", "@alice:ex", "ML-KEM-768 ML-KEM-768 benchmark `code` https://spec.ex", 2000, true);
  add_ev(r1, "$e3", "@bob:ex", "Ignore legacy rust wrapper for lattice crypto", 3000, false);
  add_ev(r2, "$e4", "@alice:ex", "Voice note about ML-KEM-768 deployment", 4000, true, true);

  // -------------------------------------------------------------------------
  // 1. M163: Okapi BM25 Ranking & Rich Query DSL
  // -------------------------------------------------------------------------
  {
    // Higher term frequency ($e2 has ML-KEM-768 twice) ranks above $e1/$e4
    const auto h1 = store::search::search_store_bm25(store, "ML-KEM-768");
    PCHAT_EXPECT(h1.size() == 3u && h1[0].event_id == "$e2");

    // Exact phrase + negation
    const auto h2 = store::search::search_store_bm25(store, "\"post quantum\" -rust");
    PCHAT_EXPECT(h2.size() == 1u && h2[0].event_id == "$e1");

    // Negation excludes $e3
    const auto h3 = store::search::search_store_bm25(store, "lattice -rust");
    PCHAT_EXPECT(h3.size() == 1u && h3[0].event_id == "$e1");

    // Structured filters: from:, in:, has:voice, has:code, has:link, after:/before:
    const auto h_voice = store::search::search_store_bm25(store, "in:!ops has:voice has:e2ee");
    PCHAT_EXPECT(h_voice.size() == 1u && h_voice[0].event_id == "$e4");

    const auto h_code = store::search::search_store_bm25(store, "from:@alice has:code has:link");
    PCHAT_EXPECT(h_code.size() == 1u && h_code[0].event_id == "$e2");

    const auto h_win = store::search::search_store_bm25(store, "after:1500 before:3500");
    PCHAT_EXPECT(h_win.size() == 2u);
  }

  // -------------------------------------------------------------------------
  // 2. M164: Multi-Room Analytics & Storage Quota LRU Eviction
  // -------------------------------------------------------------------------
  {
    const auto a = store::search::compute_store_analytics(store);
    PCHAT_EXPECT(a.rooms == 2u && a.events == 4u && a.encrypted_events == 3u &&
                 a.media_events == 1u && a.voice_events == 1u && a.unique_senders == 2u);

    store::search::storage_quota_manager qm(4096u);
    qm.put("blob-pinned", "wal", 2048u, 100, true);
    qm.put("blob-old", "media", 2048u, 200, false);
    qm.put("blob-new", "media", 2048u, 300, false);
    PCHAT_EXPECT(qm.total_bytes() == 6144u);
    const auto rep = qm.evict_lru_to_quota();
    PCHAT_EXPECT(rep.evicted_count == 1u && rep.bytes_freed == 2048u &&
                 rep.remaining_bytes == 4096u && qm.entry_count() == 2u);
    // Pinned blob must survive even if quota is reduced further
    qm.set_quota_bytes(1024u);
    const auto rep2 = qm.evict_lru_to_quota();
    PCHAT_EXPECT(rep2.evicted_count == 1u && rep2.remaining_bytes == 2048u && qm.entry_count() == 1u);
  }

  // -------------------------------------------------------------------------
  // 3. Slash Commands, `/doctor`, Autocomplete & C ABI
  // -------------------------------------------------------------------------
  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(r1.value);
  runtime::runtime_state rt;
  runtime::live_worker worker;

  PCHAT_EXPECT(runtime::handle_slash_command("/search-bm25 ML-KEM-768 has:e2ee", r1, store, rt,
                                             worker, &wm_mgr)
                   .message.find("3 hit(s)") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/storage quota 256", r1, store, rt, worker, &wm_mgr)
                   .message.find("256 MiB") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/storage gc", r1, store, rt, worker, &wm_mgr)
                   .message.find("Storage LRU GC") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"storage_quota_bytes\"") != std::string::npos);

  const auto ac = core::autocomplete::complete_composer_input("/search-bm", store, &r1, {}, 8);
  PCHAT_EXPECT(!ac.items.empty() && ac.items.front().insert_text == "/search-bm25");

  pchat_ios_engine_init();
  const std::string sj = pchat_ios_storage_bm25_json();
  PCHAT_EXPECT(sj.find("\"quota_bytes\"") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m163_m164");
}
