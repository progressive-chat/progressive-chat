// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 297 + Milestone 298 (157th Headless C++26 CTest Suite):
//   * M297: Real Disk File Upload with Lossless EXIF/GPS/tEXt Metadata Stripping,
//           Interactive MSC3381 Poll Bubble Cells & Voting C ABI, Agent Thinking Toggle,
//           and Fenced Code Block Extraction (`copy_code`)
//   * M298: Native OS File Pickers (`NSOpenPanel` on macOS, dynamic `comdlg32.dll`
//           `GetOpenFileNameW` on Win32), Clickable Poll Bubbles & Inline Code/Agent Actions
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m297_m298;

import std;
import pchat.crypto.primitives;

using namespace pchat;

namespace {

// Build a valid 1x1 Cyan PNG containing an ancillary tEXt metadata chunk (GPS/camera tag)
// so we verify real end-to-end disk file ingestion + lossless PNG metadata stripping!
std::vector<std::uint8_t> build_png_with_text_metadata() {
  static constexpr std::array<std::uint8_t, 69> kBase = {
      0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48,
      0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00, 0x00,
      0x00, 0x90, 0x77, 0x53, 0xDE, 0x00, 0x00, 0x00, 0x0C, 0x49, 0x44, 0x41, 0x54, 0x78,
      0x9C, 0x63, 0x60, 0xD8, 0x73, 0x05, 0x00, 0x02, 0x50, 0x01, 0x91, 0xDD, 0x57, 0x0E,
      0x45, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
  // Insert a tEXt chunk right after IHDR (byte offset 33).
  const std::string payload = std::string("Comment") + '\0' + "GPS=52.52,13.40;SecretCam";
  const std::uint32_t plen = static_cast<std::uint32_t>(payload.size());
  std::vector<std::uint8_t> out(kBase.begin(), kBase.begin() + 33);
  out.push_back(static_cast<std::uint8_t>((plen >> 24) & 0xFFu));
  out.push_back(static_cast<std::uint8_t>((plen >> 16) & 0xFFu));
  out.push_back(static_cast<std::uint8_t>((plen >> 8) & 0xFFu));
  out.push_back(static_cast<std::uint8_t>(plen & 0xFFu));
  out.push_back('t');
  out.push_back('E');
  out.push_back('X');
  out.push_back('t');
  out.insert(out.end(), payload.begin(), payload.end());
  // 4-byte placeholder CRC (strip_png_metadata strips by chunk length + type).
  out.push_back(0x11u);
  out.push_back(0x22u);
  out.push_back(0x33u);
  out.push_back(0x44u);
  out.insert(out.end(), kBase.begin() + 33, kBase.end());
  return out;
}

}  // namespace

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. M297: Real file on disk -> Drop -> EXIF/tEXt Strip -> AES-256-CTR Encrypt -> Cache!
  {
    const auto png_bytes = build_png_with_text_metadata();
    const auto tmp_file = std::filesystem::temp_directory_path() / "pchat_m297_exif_test.png";
    {
      std::ofstream out(tmp_file, std::ios::binary | std::ios::trunc);
      PCHAT_EXPECT(out.good());
      out.write(reinterpret_cast<const char *>(png_bytes.data()),
                static_cast<std::streamsize>(png_bytes.size()));
    }
    PCHAT_EXPECT(pchat_ios_drop_file(tmp_file.string().c_str(), png_bytes.size()) == 1);
    const std::string res = pchat_ios_send_staged_files("Real disk file upload");
    PCHAT_EXPECT(res.find("\"sent_count\":1") != std::string::npos);
    PCHAT_EXPECT(res.find("\"exif_stripped_files\":1") != std::string::npos);
    PCHAT_EXPECT(res.find("\"exif_bytes_removed\":0") == std::string::npos);

    const std::size_t idx = pchat_ios_bubble_count() - 1u;
    const std::string bj = pchat_ios_bubble_json(idx);
    const auto pm = bj.find("\"media_mxc_url\":\"");
    PCHAT_EXPECT(pm != std::string::npos);
    const auto em = bj.find('"', pm + 17u);
    const std::string mxc = bj.substr(pm + 17u, em - (pm + 17u));
    const std::string b64 = pchat_ios_media_bytes_base64(mxc.c_str());
    const auto decoded = crypto::base64_decode(b64);
    PCHAT_EXPECT(decoded.has_value() && decoded->size() == 69u);
    const std::string decoded_str(decoded->begin(), decoded->end());
    PCHAT_EXPECT(decoded_str.find("SecretCam") == std::string::npos);
    PCHAT_EXPECT(decoded_str.find("tEXt") == std::string::npos);

    std::error_code ec;
    std::filesystem::remove(tmp_file, ec);
  }

  // 2. M297-M298: Interactive MSC3381 Poll Bubble Creation & Live Vote Tallying!
  {
    const std::string eid = pchat_ios_create_poll("Which protocol first?", "Matrix E2EE",
                                                  "IRCv3 SASL", "XMPP OMEMO 2");
    PCHAT_EXPECT(eid.starts_with("$poll-"));
    const std::size_t idx = pchat_ios_bubble_count() - 1u;
    const std::string b0 = pchat_ios_bubble_json(idx);
    PCHAT_EXPECT(b0.find("\"is_poll\":true") != std::string::npos);
    PCHAT_EXPECT(b0.find("\"poll_total_votes\":0") != std::string::npos);

    PCHAT_EXPECT(std::string(pchat_ios_bubble_action(idx, "vote:opt2")) == "voted:opt2");
    const std::string b1 = pchat_ios_bubble_json(idx);
    PCHAT_EXPECT(b1.find("\"poll_total_votes\":1") != std::string::npos);
    PCHAT_EXPECT(b1.find("\"pct\":100") != std::string::npos);
  }

  // 3. M297-M298: Fenced Code Block Extraction (`copy_code`) inside Native Bubble!
  {
    pchat_ios_submit_input("Check this snippet:\n```cpp\nint answer = 42;\n```\nDone.");
    const std::size_t idx = pchat_ios_bubble_count() - 1u;
    const std::string bj = pchat_ios_bubble_json(idx);
    PCHAT_EXPECT(bj.find("\"has_code_block\":true") != std::string::npos);
    PCHAT_EXPECT(bj.find("\"code_block_lang\":\"cpp\"") != std::string::npos);
    PCHAT_EXPECT(std::string(pchat_ios_bubble_action(idx, "copy_code")) == "int answer = 42;");
  }

  return pchat::test::finish("m297_m298");
}
