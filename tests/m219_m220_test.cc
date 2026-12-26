// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 219 + Milestone 220 (118th Headless C++26 CTest Suite):
//   * M219: Interactive Rich Media Lightbox (`media_lightbox_model`: timeline gallery,
//           zoom clamp 50%..400%, 90-deg CW rotation, wrap-around prev/next, BlurHash & E2EE/EXIF)
//   * M220: MSC4095 Encrypted OpenGraph Link Preview Card Builder (`build_link_preview_card`
//           with UTF-8 RLO/bidi override stripping & fallback URL extraction) + C ABI
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m219_m220;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M219: Interactive Rich Media Lightbox Gallery + Zoom + Rotate + Navigation.
  {
    std::vector<core::timeline_event> tl;
    core::timeline_event e1;
    e1.id = core::event_id{"$img1"};
    core::media_attachment a1;
    a1.mxc_url = "mxc://progressive.chat/1";
    a1.filename = "diagram.png";
    a1.mimetype = "image/png";
    a1.width = 1920u;
    a1.height = 1080u;
    a1.encrypted = true;
    e1.attachment = a1;
    tl.push_back(e1);

    core::timeline_event e2;
    e2.id = core::event_id{"$img2"};
    core::media_attachment a2;
    a2.mxc_url = "mxc://progressive.chat/2";
    a2.filename = "photo.webp";
    a2.mimetype = "image/webp";
    a2.width = 800u;
    a2.height = 600u;
    a2.encrypted = false;
    e2.attachment = a2;
    tl.push_back(e2);

    wm::rich_canvas::media_lightbox_model lb;
    PCHAT_EXPECT(lb.open_from_timeline(tl, "$img1"));
    PCHAT_EXPECT(lb.is_open() && lb.total() == 2u && lb.index() == 0u);
    PCHAT_EXPECT(lb.current()->filename == "diagram.png");

    lb.zoom_in();
    lb.zoom_in();
    lb.rotate_cw();
    PCHAT_EXPECT(lb.rotation_deg() == 90);
    const std::string j1 = lb.serialize_json();
    PCHAT_EXPECT(j1.find("\"zoom_pct\":150") != std::string::npos);
    PCHAT_EXPECT(j1.find("\"rotation_deg\":90") != std::string::npos);
    PCHAT_EXPECT(j1.find("\"dimensions\":\"1920x1080\"") != std::string::npos);

    lb.step(1);
    PCHAT_EXPECT(lb.index() == 1u && lb.current()->filename == "photo.webp");
    PCHAT_EXPECT(lb.rotation_deg() == 0);
    lb.step(1);  // wrap around to 0
    PCHAT_EXPECT(lb.index() == 0u);
    lb.step(-1);  // wrap back to 1
    PCHAT_EXPECT(lb.index() == 1u);
    lb.close();
    PCHAT_EXPECT(!lb.is_open());
  }

  // 2. M220: MSC4095 Encrypted OpenGraph Link Preview Card + Bidi RLO Stripping.
  {
    core::timeline_event ev;
    ev.id = core::event_id{"$lp1"};
    ev.encrypted = true;
    core::link_preview lp;
    lp.url = "https://github.com/progressive-chat/progressive-chat";
    lp.title = std::string("Safe \xE2\x80\xAEgnikoops\xE2\x80\xAC Repo");
    lp.description = "Pure C++26 cross-platform super-client";
    lp.site_name = "GitHub";
    lp.embedded_encrypted = true;
    ev.previews.push_back(lp);

    const auto card = wm::rich_canvas::build_link_preview_card(ev);
    PCHAT_EXPECT(card.valid && card.embedded_encrypted);
    PCHAT_EXPECT(card.badge == "[E2EE Preview]");
    PCHAT_EXPECT(card.host == "github.com");
    // Bidi override bytes (E2 80 AE / E2 80 AC) must be stripped cleanly.
    PCHAT_EXPECT(card.title.find("\xE2\x80\xAE") == std::string::npos);
    PCHAT_EXPECT(card.serialize_json().find("\"site_name\":\"GitHub\"") != std::string::npos);

    // Fallback URL extraction when `ev.previews` is empty.
    core::timeline_event ev2;
    ev2.id = core::event_id{"$lp2"};
    ev2.body = "Check docs at https://matrix.org/docs/spec/ right now!";
    const auto card2 = wm::rich_canvas::build_link_preview_card(ev2);
    PCHAT_EXPECT(card2.valid && card2.host == "matrix.org" && card2.badge == "[OpenGraph]");
  }

  // 3. Shared C ABI Lightbox actions round-trip.
  {
    pchat_ios_engine_init();
    PCHAT_EXPECT(pchat_ios_open_media_lightbox("") == 1);
    const std::string zj = pchat_ios_lightbox_action("zoom_in");
    PCHAT_EXPECT(zj.find("\"open\":true") != std::string::npos);
    PCHAT_EXPECT(zj.find("\"zoom_pct\":125") != std::string::npos);
    const std::string rj = pchat_ios_lightbox_action("rotate");
    PCHAT_EXPECT(rj.find("\"rotation_deg\":90") != std::string::npos);
    const std::string cj = pchat_ios_lightbox_action("close");
    PCHAT_EXPECT(cj.find("\"open\":false") != std::string::npos);
  }

  return pchat::test::finish("m219_m220");
}
