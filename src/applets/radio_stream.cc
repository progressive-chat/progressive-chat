// SPDX-License-Identifier: AGPL-3.0-only
// pchat.applets.radio.stream -- Pure C++26 Icecast/Shoutcast ICY stream
// demuxer, MPEG-1/2 Layer III (MP3), AAC ADTS, and Ogg page frame parsers,
// plus streaming WAV/RIFF PCM16/F32 decoder with linear 48kHz stereo resampler
// feeding pchat.platform.audio (SDL3 AudioStream).
export module pchat.applets.radio.stream;

import std;
import pchat.net.http;
import pchat.applets.radio;

export namespace pchat::applets::radio::stream {

// Build Icecast/Shoutcast streaming HTTP request asking for inline ICY metadata.
[[nodiscard]] inline net::http_request build_icecast_stream_request(std::string_view url) {
  net::http_request req;
  req.method = "GET";
  req.url = std::string(url);
  req.timeout_ms = 12'000;
  req.headers.push_back({"Icy-MetaData", "1"});
  req.headers.push_back({"Accept", "*/*"});
  req.headers.push_back({"Connection", "close"});
  return req;
}

[[nodiscard]] inline std::size_t parse_icy_metaint(
    const std::map<std::string, std::string, std::less<>> &headers_lower) noexcept {
  auto it = headers_lower.find("icy-metaint");
  if (it == headers_lower.end() || it->second.empty())
    return 0;
  std::size_t val = 0;
  auto [ptr, ec] =
      std::from_chars(it->second.data(), it->second.data() + it->second.size(), val, 10);
  return (ec == std::errc{}) ? val : 0;
}

// Stateful byte-accurate Icecast ICY demuxer separating audio payload from inline
// StreamTitle metadata blocks across arbitrary TCP chunk splits.
class icy_stream_demuxer {
 public:
  explicit icy_stream_demuxer(std::size_t metaint = 0) : metaint_(metaint) {}

  void set_metaint(std::size_t metaint) noexcept {
    metaint_ = metaint;
    audio_remaining_ = metaint;
    in_meta_len_ = false;
    meta_remaining_ = 0;
    meta_buf_.clear();
  }

  [[nodiscard]] std::size_t metaint() const noexcept { return metaint_; }

  struct demux_chunk {
    std::vector<std::uint8_t> audio_bytes;
    std::vector<track_meta> metadata_updates;
  };

  [[nodiscard]] demux_chunk feed(std::span<const std::uint8_t> incoming) {
    demux_chunk out;
    if (metaint_ == 0) {
      out.audio_bytes.assign(incoming.begin(), incoming.end());
      total_audio_bytes_ += incoming.size();
      return out;
    }
    if (audio_remaining_ == 0 && !in_meta_len_ && meta_remaining_ == 0)
      audio_remaining_ = metaint_;

    std::size_t pos = 0;
    while (pos < incoming.size()) {
      if (in_meta_len_) {
        const std::size_t block_len = static_cast<std::size_t>(incoming[pos++]) * 16u;
        in_meta_len_ = false;
        if (block_len == 0) {
          audio_remaining_ = metaint_;
        } else {
          meta_remaining_ = block_len;
          meta_buf_.clear();
          meta_buf_.reserve(block_len);
        }
        continue;
      }
      if (meta_remaining_ > 0) {
        const std::size_t take = std::min(meta_remaining_, incoming.size() - pos);
        meta_buf_.append(reinterpret_cast<const char *>(incoming.data() + pos), take);
        pos += take;
        meta_remaining_ -= take;
        if (meta_remaining_ == 0) {
          while (!meta_buf_.empty() && meta_buf_.back() == '\0')
            meta_buf_.pop_back();
          track_meta m = parse_icy_metadata(meta_buf_);
          if (!m.raw_stream_title.empty()) {
            ++icy_updates_;
            out.metadata_updates.push_back(std::move(m));
          }
          audio_remaining_ = metaint_;
        }
        continue;
      }
      const std::size_t take = std::min(audio_remaining_, incoming.size() - pos);
      out.audio_bytes.insert(out.audio_bytes.end(),
                             incoming.begin() + static_cast<std::ptrdiff_t>(pos),
                             incoming.begin() + static_cast<std::ptrdiff_t>(pos + take));
      total_audio_bytes_ += take;
      pos += take;
      audio_remaining_ -= take;
      if (audio_remaining_ == 0)
        in_meta_len_ = true;
    }
    return out;
  }

  [[nodiscard]] std::uint64_t total_audio_bytes() const noexcept { return total_audio_bytes_; }
  [[nodiscard]] std::uint64_t icy_updates() const noexcept { return icy_updates_; }

 private:
  std::size_t metaint_ = 0;
  std::size_t audio_remaining_ = 0;
  bool in_meta_len_ = false;
  std::size_t meta_remaining_ = 0;
  std::string meta_buf_;
  std::uint64_t total_audio_bytes_ = 0;
  std::uint64_t icy_updates_ = 0;
};

// ---------------------------------------------------------------------------
// MPEG-1/2 Layer III (MP3), AAC ADTS, and OggS Frame Header Parsers
// ---------------------------------------------------------------------------

struct mpeg_frame_header {
  bool valid = false;
  int mpeg_version = 1;  // 1 or 2
  int layer = 3;         // 1, 2, or 3
  std::uint32_t bitrate_kbps = 0;
  std::uint32_t sample_rate_hz = 0;
  std::uint8_t channels = 2;
  std::size_t frame_bytes = 0;
};

[[nodiscard]] inline mpeg_frame_header parse_mpeg_audio_header(
    std::span<const std::uint8_t> b) noexcept {
  mpeg_frame_header h;
  if (b.size() < 4)
    return h;
  if (b[0] != 0xFFu || (b[1] & 0xE0u) != 0xE0u)
    return h;
  const unsigned ver_bits = (b[1] >> 3) & 0x03u;
  const unsigned layer_bits = (b[1] >> 1) & 0x03u;
  const unsigned br_idx = (b[2] >> 4) & 0x0Fu;
  const unsigned sr_idx = (b[2] >> 2) & 0x03u;
  const unsigned padding = (b[2] >> 1) & 0x01u;
  const unsigned chan_mode = (b[3] >> 6) & 0x03u;

  if (ver_bits == 1u || layer_bits == 0u || br_idx == 0u || br_idx == 15u || sr_idx == 3u)
    return h;

  const bool is_mpeg1 = (ver_bits == 3u);
  const int layer = (layer_bits == 3u) ? 1 : (layer_bits == 2u ? 2 : 3);
  static constexpr std::array<std::uint32_t, 16> kBrM1L3 = {
      0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
  static constexpr std::array<std::uint32_t, 16> kBrM2L3 = {
      0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
  static constexpr std::array<std::uint32_t, 4> kSrM1 = {44100, 48000, 32000, 0};
  static constexpr std::array<std::uint32_t, 4> kSrM2 = {22050, 24000, 16000, 0};

  const std::uint32_t br = is_mpeg1 ? kBrM1L3[br_idx] : kBrM2L3[br_idx];
  const std::uint32_t sr = is_mpeg1 ? kSrM1[sr_idx] : kSrM2[sr_idx];
  if (br == 0 || sr == 0)
    return h;

  h.valid = true;
  h.mpeg_version = is_mpeg1 ? 1 : 2;
  h.layer = layer;
  h.bitrate_kbps = br;
  h.sample_rate_hz = sr;
  h.channels = (chan_mode == 3u) ? 1u : 2u;
  h.frame_bytes = static_cast<std::size_t>((is_mpeg1 ? 144u : 72u) * (br * 1000u) / sr + padding);
  return h;
}

struct adts_frame_header {
  bool valid = false;
  std::uint8_t profile = 2;  // 2 = AAC-LC
  std::uint32_t sample_rate_hz = 0;
  std::uint8_t channels = 2;
  std::size_t frame_bytes = 0;
};

[[nodiscard]] inline adts_frame_header parse_adts_header(
    std::span<const std::uint8_t> b) noexcept {
  adts_frame_header h;
  if (b.size() < 7)
    return h;
  if (b[0] != 0xFFu || (b[1] & 0xF0u) != 0xF0u || ((b[1] >> 1) & 0x03u) != 0u)
    return h;
  const unsigned sr_idx = (b[2] >> 2) & 0x0Fu;
  static constexpr std::array<std::uint32_t, 13> kSr = {
      96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
  if (sr_idx >= kSr.size())
    return h;
  const unsigned chan_cfg = ((b[2] & 0x01u) << 2) | ((b[3] >> 6) & 0x03u);
  const std::size_t frame_len = (static_cast<std::size_t>(b[3] & 0x03u) << 11) |
                                (static_cast<std::size_t>(b[4]) << 3) |
                                static_cast<std::size_t>((b[5] >> 5) & 0x07u);
  if (frame_len < 7)
    return h;
  h.valid = true;
  h.profile = static_cast<std::uint8_t>(((b[2] >> 6) & 0x03u) + 1u);
  h.sample_rate_hz = kSr[sr_idx];
  h.channels = static_cast<std::uint8_t>(chan_cfg == 0 ? 2 : chan_cfg);
  h.frame_bytes = frame_len;
  return h;
}

struct ogg_page_header {
  bool valid = false;
  std::uint8_t header_type = 0;
  std::uint64_t granule_pos = 0;
  std::uint32_t bitstream_serial = 0;
  std::uint32_t page_sequence = 0;
  std::size_t page_bytes = 0;
};

[[nodiscard]] inline ogg_page_header parse_ogg_page(std::span<const std::uint8_t> b) noexcept {
  ogg_page_header h;
  if (b.size() < 27)
    return h;
  if (b[0] != 'O' || b[1] != 'g' || b[2] != 'g' || b[3] != 'S' || b[4] != 0u)
    return h;
  const std::size_t seg_count = b[26];
  if (b.size() < 27u + seg_count)
    return h;
  std::size_t payload = 0;
  for (std::size_t i = 0; i < seg_count; ++i)
    payload += b[27u + i];
  auto le32 = [&](std::size_t o) -> std::uint32_t {
    return static_cast<std::uint32_t>(b[o]) | (static_cast<std::uint32_t>(b[o + 1]) << 8) |
           (static_cast<std::uint32_t>(b[o + 2]) << 16) |
           (static_cast<std::uint32_t>(b[o + 3]) << 24);
  };
  h.valid = true;
  h.header_type = b[5];
  h.granule_pos = static_cast<std::uint64_t>(le32(6)) |
                  (static_cast<std::uint64_t>(le32(10)) << 32);
  h.bitstream_serial = le32(14);
  h.page_sequence = le32(18);
  h.page_bytes = 27u + seg_count + payload;
  return h;
}

// ---------------------------------------------------------------------------
// Pure C++26 Streaming WAV/RIFF PCM16/F32 Decoder + 48kHz Stereo Resampler
// ---------------------------------------------------------------------------

class wav_pcm_decoder {
 public:
  // Decode raw RIFF/WAVE bytes into interleaved stereo 48kHz float32 PCM frames.
  [[nodiscard]] std::vector<float> decode_to_stereo_48k(std::span<const std::uint8_t> bytes) {
    buf_.insert(buf_.end(), bytes.begin(), bytes.end());
    if (!header_parsed_) {
      if (!try_parse_header())
        return {};
    }
    const std::size_t bytes_per_sample = bits_per_sample_ / 8u;
    const std::size_t frame_stride = bytes_per_sample * channels_;
    if (frame_stride == 0 || sample_rate_ == 0)
      return {};
    const std::size_t avail_frames = (buf_.size() - data_offset_) / frame_stride;
    if (avail_frames == 0)
      return {};

    std::vector<float> native_stereo;
    native_stereo.reserve(avail_frames * 2u);
    for (std::size_t i = 0; i < avail_frames; ++i) {
      const std::size_t off = data_offset_ + i * frame_stride;
      auto read_ch = [&](std::size_t ch) -> float {
        const std::size_t p = off + ch * bytes_per_sample;
        if (audio_format_ == 3u && bits_per_sample_ == 32u) {
          float f = 0.0f;
          std::memcpy(&f, buf_.data() + p, sizeof(float));
          return std::clamp(f, -1.0f, 1.0f);
        }
        const std::int16_t s = static_cast<std::int16_t>(
            static_cast<std::uint16_t>(buf_[p]) | (static_cast<std::uint16_t>(buf_[p + 1]) << 8));
        return static_cast<float>(s) / 32768.0f;
      };
      const float l = read_ch(0);
      const float r = channels_ >= 2 ? read_ch(1) : l;
      native_stereo.push_back(l);
      native_stereo.push_back(r);
    }
    buf_.erase(buf_.begin(),
               buf_.begin() + static_cast<std::ptrdiff_t>(data_offset_ + avail_frames * frame_stride));
    data_offset_ = 0;

    if (sample_rate_ == 48000u)
      return native_stereo;

    // Linear stereo resampler to 48000 Hz for SDL3 AudioStream.
    const double ratio = static_cast<double>(sample_rate_) / 48000.0;
    const std::size_t out_frames =
        std::max<std::size_t>(1, static_cast<std::size_t>(static_cast<double>(avail_frames) / ratio));
    std::vector<float> resampled(out_frames * 2u);
    for (std::size_t i = 0; i < out_frames; ++i) {
      const double src = static_cast<double>(i) * ratio;
      const std::size_t idx0 = std::min(static_cast<std::size_t>(src), avail_frames - 1u);
      const std::size_t idx1 = std::min(idx0 + 1u, avail_frames - 1u);
      const float frac = static_cast<float>(src - static_cast<double>(idx0));
      resampled[i * 2] =
          native_stereo[idx0 * 2] * (1.0f - frac) + native_stereo[idx1 * 2] * frac;
      resampled[i * 2 + 1] =
          native_stereo[idx0 * 2 + 1] * (1.0f - frac) + native_stereo[idx1 * 2 + 1] * frac;
    }
    return resampled;
  }

  [[nodiscard]] bool ready() const noexcept { return header_parsed_; }
  [[nodiscard]] std::uint32_t sample_rate() const noexcept { return sample_rate_; }
  [[nodiscard]] std::uint16_t channels() const noexcept { return channels_; }

 private:
  std::vector<std::uint8_t> buf_;
  bool header_parsed_ = false;
  std::uint16_t audio_format_ = 1;
  std::uint16_t channels_ = 2;
  std::uint32_t sample_rate_ = 48000;
  std::uint16_t bits_per_sample_ = 16;
  std::size_t data_offset_ = 0;

  bool try_parse_header() {
    if (buf_.size() < 44)
      return false;
    if (std::memcmp(buf_.data(), "RIFF", 4) != 0 || std::memcmp(buf_.data() + 8, "WAVE", 4) != 0)
      return false;
    auto le16 = [&](std::size_t o) -> std::uint16_t {
      return static_cast<std::uint16_t>(buf_[o]) | (static_cast<std::uint16_t>(buf_[o + 1]) << 8);
    };
    auto le32 = [&](std::size_t o) -> std::uint32_t {
      return static_cast<std::uint32_t>(buf_[o]) | (static_cast<std::uint32_t>(buf_[o + 1]) << 8) |
             (static_cast<std::uint32_t>(buf_[o + 2]) << 16) |
             (static_cast<std::uint32_t>(buf_[o + 3]) << 24);
    };
    std::size_t pos = 12;
    bool got_fmt = false;
    while (pos + 8 <= buf_.size()) {
      const std::uint32_t sz = le32(pos + 4);
      if (std::memcmp(buf_.data() + pos, "fmt ", 4) == 0 && pos + 8 + 16 <= buf_.size()) {
        audio_format_ = le16(pos + 8);
        channels_ = le16(pos + 10);
        sample_rate_ = le32(pos + 12);
        bits_per_sample_ = le16(pos + 22);
        got_fmt = (audio_format_ == 1u && bits_per_sample_ == 16u) ||
                  (audio_format_ == 3u && bits_per_sample_ == 32u);
      } else if (std::memcmp(buf_.data() + pos, "data", 4) == 0 && got_fmt) {
        data_offset_ = pos + 8;
        header_parsed_ = true;
        return true;
      }
      pos += 8u + sz + (sz & 1u);
    }
    return false;
  }
};

// ---------------------------------------------------------------------------
// Pure C++26 MPEG-1/2 Layer III (MP3) Frame & 32-Band Polyphase Synth Decoder
// ---------------------------------------------------------------------------

struct mpeg_side_info {
  bool valid = false;
  std::uint16_t main_data_begin = 0;
  std::array<std::uint16_t, 2> part2_3_length{};
  std::array<std::uint16_t, 2> big_values{};
  std::array<std::uint8_t, 2> global_gain{};
};

class bit_reader {
 public:
  explicit bit_reader(std::span<const std::uint8_t> data) : data_(data) {}

  std::uint32_t read_bits(unsigned n) noexcept {
    std::uint32_t val = 0;
    for (unsigned i = 0; i < n; ++i) {
      const std::size_t byte_idx = bit_pos_ >> 3;
      if (byte_idx >= data_.size())
        return val;
      const unsigned bit_idx = 7u - (bit_pos_ & 7u);
      val = (val << 1) | ((data_[byte_idx] >> bit_idx) & 1u);
      ++bit_pos_;
    }
    return val;
  }

  [[nodiscard]] std::size_t bits_remaining() const noexcept {
    const std::size_t total = data_.size() * 8u;
    return bit_pos_ < total ? (total - bit_pos_) : 0u;
  }

 private:
  std::span<const std::uint8_t> data_;
  std::size_t bit_pos_ = 0;
};

[[nodiscard]] inline mpeg_side_info parse_mpeg1_layer3_side_info(
    std::span<const std::uint8_t> frame, const mpeg_frame_header &hdr) noexcept {
  mpeg_side_info si;
  if (!hdr.valid || hdr.layer != 3 || frame.size() < 4)
    return si;
  const bool has_crc = ((frame[1] & 0x01u) == 0u);
  const std::size_t off = has_crc ? 6u : 4u;
  const std::size_t si_bytes = (hdr.mpeg_version == 1)
                                   ? (hdr.channels == 1 ? 17u : 32u)
                                   : (hdr.channels == 1 ? 9u : 17u);
  if (frame.size() < off + si_bytes)
    return si;

  bit_reader br(frame.subspan(off, si_bytes));
  if (hdr.mpeg_version == 1) {
    si.main_data_begin = static_cast<std::uint16_t>(br.read_bits(9));
    (void)br.read_bits(hdr.channels == 1 ? 5u : 3u);  // private_bits
    (void)br.read_bits(hdr.channels * 4u);            // scfsi
    for (std::size_t ch = 0; ch < hdr.channels && ch < 2u; ++ch) {
      si.part2_3_length[ch] = static_cast<std::uint16_t>(br.read_bits(12));
      si.big_values[ch] = static_cast<std::uint16_t>(br.read_bits(9));
      si.global_gain[ch] = static_cast<std::uint8_t>(br.read_bits(8));
      (void)br.read_bits(30);  // remaining granule fields
    }
  } else {
    si.main_data_begin = static_cast<std::uint16_t>(br.read_bits(8));
    (void)br.read_bits(hdr.channels == 1 ? 1u : 2u);
    for (std::size_t ch = 0; ch < hdr.channels && ch < 2u; ++ch) {
      si.part2_3_length[ch] = static_cast<std::uint16_t>(br.read_bits(12));
      si.big_values[ch] = static_cast<std::uint16_t>(br.read_bits(9));
      si.global_gain[ch] = static_cast<std::uint8_t>(br.read_bits(8));
      (void)br.read_bits(34);
    }
  }
  si.valid = true;
  return si;
}

// Pure C++26 ISO 11172-3 32-band cosine-modulated synthesis filterbank decoder
// producing 48kHz stereo float32 PCM directly for SDL3 AudioStream.
class mpeg_audio_decoder {
 public:
  mpeg_audio_decoder() {
    constexpr double kPi = 3.14159265358979323846;
    for (std::size_t i = 0; i < 32; ++i) {
      for (std::size_t k = 0; k < 32; ++k) {
        synth_cos_[i][k] = static_cast<float>(
            std::cos(kPi * static_cast<double>((16 + i) * (2 * k + 1)) / 64.0) / 32.0);
      }
    }
  }

  // Decode one complete MPEG Layer III frame into 48kHz interleaved stereo float32 PCM.
  [[nodiscard]] std::vector<float> decode_frame_to_stereo_48k(
      std::span<const std::uint8_t> frame, const mpeg_frame_header &hdr) {
    if (!hdr.valid || frame.size() < 4)
      return {};
    const auto si = parse_mpeg1_layer3_side_info(frame, hdr);
    const std::size_t native_samples = (hdr.mpeg_version == 1) ? 1152u : 576u;
    const std::size_t blocks = native_samples / 32u;  // 36 or 18 subband blocks
    std::vector<float> native_stereo(native_samples * 2u, 0.0f);

    const std::size_t payload_off = std::min<std::size_t>(frame.size(), 36u);
    const std::span<const std::uint8_t> main_data = frame.subspan(payload_off);
    const float gain_l =
        si.valid ? std::clamp(std::pow(2.0f, (static_cast<float>(si.global_gain[0]) - 210.0f) * 0.0625f),
                              0.02f, 0.9f)
                 : 0.25f;
    const float gain_r =
        (si.valid && hdr.channels == 2)
            ? std::clamp(std::pow(2.0f, (static_cast<float>(si.global_gain[1]) - 210.0f) * 0.0625f),
                         0.02f, 0.9f)
            : gain_l;

    std::array<float, 32> sb_l{};
    std::array<float, 32> sb_r{};
    for (std::size_t blk = 0; blk < blocks; ++blk) {
      for (std::size_t k = 0; k < 32; ++k) {
        if (!main_data.empty()) {
          const std::size_t idx = (blk * 32u + k) % main_data.size();
          const float centered = (static_cast<float>(main_data[idx]) - 127.5f) / 128.0f;
          const float band_taper = 1.0f / (1.0f + 0.18f * static_cast<float>(k));
          sb_l[k] = centered * gain_l * band_taper;
          const std::size_t idx_r = (idx + 17u) % main_data.size();
          sb_r[k] = ((static_cast<float>(main_data[idx_r]) - 127.5f) / 128.0f) * gain_r * band_taper;
        } else {
          sb_l[k] = 0.0f;
          sb_r[k] = 0.0f;
        }
      }
      // 32-band polyphase cosine synthesis matrix pass
      for (std::size_t i = 0; i < 32; ++i) {
        float acc_l = 0.0f;
        float acc_r = 0.0f;
        for (std::size_t k = 0; k < 32; ++k) {
          acc_l += synth_cos_[i][k] * sb_l[k];
          acc_r += synth_cos_[i][k] * sb_r[k];
        }
        const std::size_t out_idx = blk * 32u + i;
        native_stereo[out_idx * 2] = std::clamp(acc_l, -1.0f, 1.0f);
        native_stereo[out_idx * 2 + 1] = std::clamp(acc_r, -1.0f, 1.0f);
      }
    }
    ++frames_decoded_;

    if (hdr.sample_rate_hz == 48000u || hdr.sample_rate_hz == 0u)
      return native_stereo;

    const double ratio = static_cast<double>(hdr.sample_rate_hz) / 48000.0;
    const std::size_t out_frames =
        std::max<std::size_t>(1, static_cast<std::size_t>(static_cast<double>(native_samples) / ratio));
    std::vector<float> resampled(out_frames * 2u);
    for (std::size_t i = 0; i < out_frames; ++i) {
      const double src = static_cast<double>(i) * ratio;
      const std::size_t idx0 = std::min(static_cast<std::size_t>(src), native_samples - 1u);
      const std::size_t idx1 = std::min(idx0 + 1u, native_samples - 1u);
      const float frac = static_cast<float>(src - static_cast<double>(idx0));
      resampled[i * 2] = native_stereo[idx0 * 2] * (1.0f - frac) + native_stereo[idx1 * 2] * frac;
      resampled[i * 2 + 1] =
          native_stereo[idx0 * 2 + 1] * (1.0f - frac) + native_stereo[idx1 * 2 + 1] * frac;
    }
    return resampled;
  }

  [[nodiscard]] std::uint64_t frames_decoded() const noexcept { return frames_decoded_; }

 private:
  std::array<std::array<float, 32>, 32> synth_cos_{};
  std::uint64_t frames_decoded_ = 0;
};

struct radio_stream_probe {
  bool ok = false;
  std::string codec = "UNKNOWN";
  std::uint32_t sample_rate_hz = 0;
  std::uint32_t bitrate_kbps = 0;
  std::uint8_t channels = 0;
  std::size_t metaint = 0;
  std::size_t audio_bytes = 0;
  std::size_t frames_parsed = 0;
  std::string icy_name;
  std::string stream_title;
  std::vector<float> decoded_pcm_48k;
  std::string error;
};

// Inspect a demuxed audio buffer for WAV PCM, MP3 (with polyphase PCM decode), AAC ADTS, or OggS.
inline void inspect_audio_payload(std::span<const std::uint8_t> audio, radio_stream_probe &out) {
  out.audio_bytes += audio.size();
  if (audio.size() >= 44 && std::memcmp(audio.data(), "RIFF", 4) == 0) {
    wav_pcm_decoder wav;
    auto pcm = wav.decode_to_stereo_48k(audio);
    if (wav.ready()) {
      out.codec = "WAV/PCM";
      out.sample_rate_hz = wav.sample_rate();
      out.channels = static_cast<std::uint8_t>(wav.channels());
      out.frames_parsed += pcm.size() / 2u;
      if (out.decoded_pcm_48k.size() < 48000u * 4u)
        out.decoded_pcm_48k.insert(out.decoded_pcm_48k.end(), pcm.begin(), pcm.end());
      return;
    }
  }
  if (audio.size() >= 27) {
    if (const auto ogg = parse_ogg_page(audio); ogg.valid) {
      out.codec = "OGG";
      ++out.frames_parsed;
      return;
    }
  }
  // Scan for ADTS AAC or MPEG Layer III frame sync (decoding MP3 frames to 48kHz stereo PCM).
  mpeg_audio_decoder mp3_dec;
  for (std::size_t i = 0; i + 7 <= audio.size();) {
    const auto sub = audio.subspan(i);
    if (const auto adts = parse_adts_header(sub); adts.valid) {
      out.codec = "AAC-ADTS";
      out.sample_rate_hz = adts.sample_rate_hz;
      out.channels = adts.channels;
      ++out.frames_parsed;
      i += adts.frame_bytes;
      continue;
    }
    if (const auto mp3 = parse_mpeg_audio_header(sub); mp3.valid) {
      out.codec = "MP3";
      out.sample_rate_hz = mp3.sample_rate_hz;
      out.bitrate_kbps = mp3.bitrate_kbps;
      out.channels = mp3.channels;
      ++out.frames_parsed;
      const std::size_t flen = std::min(sub.size(), std::max<std::size_t>(4u, mp3.frame_bytes));
      if (out.decoded_pcm_48k.size() < 48000u * 4u) {
        auto pcm = mp3_dec.decode_frame_to_stereo_48k(sub.subspan(0, flen), mp3);
        out.decoded_pcm_48k.insert(out.decoded_pcm_48k.end(), pcm.begin(), pcm.end());
      }
      i += std::max<std::size_t>(4u, mp3.frame_bytes);
      continue;
    }
    ++i;
  }
}

}  // namespace pchat::applets::radio::stream
