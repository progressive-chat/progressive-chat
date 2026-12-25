// SPDX-License-Identifier: AGPL-3.0-only
// pchat.core.media -- Pure C++26 Milestone 5 media utilities (0% Rust):
//   * Blurhash Base83 decoder producing RGBA8888 preview pixel buffers
//   * Lossless JPEG EXIF/GPS/XMP/COM metadata stripper
//   * Lossless PNG eXIf/tEXt/zTXt/iTXt/tIME ancillary chunk stripper
export module pchat.core.media;

import std;

namespace {

int base83_value(char c) noexcept {
  static constexpr std::string_view kAlphabet =
      "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz#$%*+,-.:;=?@[]^_{|}~";
  const std::size_t pos = kAlphabet.find(c);
  return pos == std::string_view::npos ? -1 : static_cast<int>(pos);
}

std::optional<std::uint32_t> decode_base83(std::string_view s) noexcept {
  std::uint32_t value = 0;
  for (char c : s) {
    const int d = base83_value(c);
    if (d < 0)
      return std::nullopt;
    value = value * 83u + static_cast<std::uint32_t>(d);
  }
  return value;
}

std::string encode_base83(std::uint32_t value, std::size_t length) {
  static constexpr std::string_view kAlphabet =
      "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz#$%*+,-.:;=?@[]^_{|}~";
  std::string out(length, '0');
  for (std::size_t i = 0; i < length; ++i) {
    out[length - 1u - i] = kAlphabet[value % 83u];
    value /= 83u;
  }
  return out;
}

float srgb_to_linear(std::uint8_t value) noexcept {
  const float v = static_cast<float>(value) / 255.0f;
  return v <= 0.04045f ? (v / 12.92f) : std::pow((v + 0.055f) / 1.055f, 2.4f);
}

std::uint8_t linear_to_srgb(float value) noexcept {
  const float v = std::clamp(value, 0.0f, 1.0f);
  const float s = v <= 0.0031308f ? (v * 12.92f) : (1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f);
  return static_cast<std::uint8_t>(std::clamp(static_cast<int>(s * 255.0f + 0.5f), 0, 255));
}

float sign_pow(float val, float exp) noexcept {
  return std::copysign(std::pow(std::fabs(val), exp), val);
}

}  // namespace

export namespace pchat::core::media {

struct rgba_image {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<std::uint8_t> pixels;  // RGBA8888, size == width * height * 4
};

// Decode a Blurhash string into a width x height RGBA8888 preview bitmap.
[[nodiscard]] inline std::optional<rgba_image> decode_blurhash(std::string_view hash,
                                                               std::uint32_t width,
                                                               std::uint32_t height,
                                                               float punch = 1.0f) {
  if (hash.size() < 6 || width == 0 || height == 0 || width > 256 || height > 256)
    return std::nullopt;
  const auto size_flag = decode_base83(hash.substr(0, 1));
  if (!size_flag)
    return std::nullopt;
  const std::uint32_t num_y = (*size_flag / 9u) + 1u;
  const std::uint32_t num_x = (*size_flag % 9u) + 1u;
  if (hash.size() != 4u + 2u * num_x * num_y)
    return std::nullopt;

  const auto quant_max = decode_base83(hash.substr(1, 1));
  const auto dc_val = decode_base83(hash.substr(2, 4));
  if (!quant_max || !dc_val)
    return std::nullopt;
  const float max_ac = static_cast<float>(*quant_max + 1u) / 166.0f * punch;

  std::vector<std::array<float, 3>> colors(num_x * num_y);
  colors[0] = {srgb_to_linear(static_cast<std::uint8_t>((*dc_val >> 16) & 0xFFu)),
               srgb_to_linear(static_cast<std::uint8_t>((*dc_val >> 8) & 0xFFu)),
               srgb_to_linear(static_cast<std::uint8_t>(*dc_val & 0xFFu))};

  for (std::size_t i = 1; i < colors.size(); ++i) {
    const auto ac = decode_base83(hash.substr(4 + i * 2, 2));
    if (!ac)
      return std::nullopt;
    const int q_r = static_cast<int>(*ac / (19u * 19u));
    const int q_g = static_cast<int>((*ac / 19u) % 19u);
    const int q_b = static_cast<int>(*ac % 19u);
    colors[i] = {sign_pow((static_cast<float>(q_r) - 9.0f) / 9.0f, 2.0f) * max_ac,
                 sign_pow((static_cast<float>(q_g) - 9.0f) / 9.0f, 2.0f) * max_ac,
                 sign_pow((static_cast<float>(q_b) - 9.0f) / 9.0f, 2.0f) * max_ac};
  }

  rgba_image img;
  img.width = width;
  img.height = height;
  img.pixels.resize(static_cast<std::size_t>(width) * height * 4u);

  constexpr float kPi = 3.14159265358979323846f;
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      float r = 0.0f, g = 0.0f, b = 0.0f;
      for (std::uint32_t j = 0; j < num_y; ++j) {
        const float cos_y = std::cos(kPi * static_cast<float>(y * j) / static_cast<float>(height));
        for (std::uint32_t i = 0; i < num_x; ++i) {
          const float basis =
              std::cos(kPi * static_cast<float>(x * i) / static_cast<float>(width)) * cos_y;
          const auto &c = colors[j * num_x + i];
          r += c[0] * basis;
          g += c[1] * basis;
          b += c[2] * basis;
        }
      }
      const std::size_t off = (static_cast<std::size_t>(y) * width + x) * 4u;
      img.pixels[off + 0] = linear_to_srgb(r);
      img.pixels[off + 1] = linear_to_srgb(g);
      img.pixels[off + 2] = linear_to_srgb(b);
      img.pixels[off + 3] = 0xFFu;
    }
  }
  return img;
}

// Pure C++26 Blurhash Base83 encoder producing a compact placeholder hash from RGBA8888 pixels.
[[nodiscard]] inline std::optional<std::string> encode_blurhash(
    std::span<const std::uint8_t> rgba, std::uint32_t width, std::uint32_t height,
    std::uint32_t comp_x = 4, std::uint32_t comp_y = 3) {
  if (width == 0 || height == 0 || comp_x < 1 || comp_x > 9 || comp_y < 1 || comp_y > 9)
    return std::nullopt;
  if (rgba.size() < static_cast<std::size_t>(width) * height * 4u)
    return std::nullopt;

  constexpr float kPi = 3.14159265358979323846f;
  const std::size_t count = static_cast<std::size_t>(comp_x) * comp_y;
  std::vector<std::array<float, 3>> factors(count);

  // Precompute linear RGB pixels once for fast DCT projection.
  std::vector<std::array<float, 3>> lin(static_cast<std::size_t>(width) * height);
  for (std::size_t p = 0; p < lin.size(); ++p) {
    lin[p] = {srgb_to_linear(rgba[p * 4u + 0u]), srgb_to_linear(rgba[p * 4u + 1u]),
              srgb_to_linear(rgba[p * 4u + 2u])};
  }

  for (std::uint32_t j = 0; j < comp_y; ++j) {
    for (std::uint32_t i = 0; i < comp_x; ++i) {
      const float norm = (i == 0 && j == 0) ? 1.0f : 2.0f;
      const float scale = norm / static_cast<float>(width * height);
      float r = 0.0f, g = 0.0f, b = 0.0f;
      for (std::uint32_t y = 0; y < height; ++y) {
        const float cos_y = std::cos(kPi * static_cast<float>(j * y) / static_cast<float>(height));
        for (std::uint32_t x = 0; x < width; ++x) {
          const float basis =
              std::cos(kPi * static_cast<float>(i * x) / static_cast<float>(width)) * cos_y;
          const auto &px = lin[static_cast<std::size_t>(y) * width + x];
          r += basis * px[0];
          g += basis * px[1];
          b += basis * px[2];
        }
      }
      factors[static_cast<std::size_t>(j) * comp_x + i] = {r * scale, g * scale, b * scale};
    }
  }

  std::string out;
  out.reserve(4u + 2u * count);
  out += encode_base83((comp_x - 1u) + (comp_y - 1u) * 9u, 1);

  float actual_max = 0.0f;
  for (std::size_t k = 1; k < count; ++k) {
    actual_max = std::max(actual_max, std::fabs(factors[k][0]));
    actual_max = std::max(actual_max, std::fabs(factors[k][1]));
    actual_max = std::max(actual_max, std::fabs(factors[k][2]));
  }

  float max_ac = 1.0f;
  if (count > 1u && actual_max > 0.0f) {
    const int quant_max =
        std::clamp(static_cast<int>(std::floor(actual_max * 166.0f - 0.5f)), 0, 82);
    max_ac = static_cast<float>(quant_max + 1) / 166.0f;
    out += encode_base83(static_cast<std::uint32_t>(quant_max), 1);
  } else {
    out += encode_base83(0u, 1);
  }

  const std::uint32_t dc =
      (static_cast<std::uint32_t>(linear_to_srgb(factors[0][0])) << 16) |
      (static_cast<std::uint32_t>(linear_to_srgb(factors[0][1])) << 8) |
      static_cast<std::uint32_t>(linear_to_srgb(factors[0][2]));
  out += encode_base83(dc, 4);

  for (std::size_t k = 1; k < count; ++k) {
    const auto q = [&](float c) -> std::uint32_t {
      return static_cast<std::uint32_t>(
          std::clamp(static_cast<int>(std::floor(sign_pow(c / max_ac, 0.5f) * 9.0f + 9.5f)), 0,
                     18));
    };
    const std::uint32_t ac = q(factors[k][0]) * 19u * 19u + q(factors[k][1]) * 19u + q(factors[k][2]);
    out += encode_base83(ac, 2);
  }
  return out;
}

// Losslessly strip EXIF, GPS, XMP, and COM metadata segments from a JPEG image.
[[nodiscard]] inline std::optional<std::vector<std::uint8_t>> strip_jpeg_metadata(
    std::span<const std::uint8_t> jpeg) {
  if (jpeg.size() < 4 || jpeg[0] != 0xFFu || jpeg[1] != 0xD8u)
    return std::nullopt;
  std::vector<std::uint8_t> out;
  out.reserve(jpeg.size());
  out.push_back(0xFFu);
  out.push_back(0xD8u);

  std::size_t pos = 2;
  while (pos + 1 < jpeg.size()) {
    if (jpeg[pos] != 0xFFu)
      return std::nullopt;
    while (pos < jpeg.size() && jpeg[pos] == 0xFFu)
      ++pos;
    if (pos >= jpeg.size())
      break;
    const std::uint8_t marker = jpeg[pos++];
    // Standalone markers (EOI, RST0..7, TEM)
    if (marker == 0xD9u) {
      out.push_back(0xFFu);
      out.push_back(0xD9u);
      return out;
    }
    if ((marker >= 0xD0u && marker <= 0xD7u) || marker == 0x01u) {
      out.push_back(0xFFu);
      out.push_back(marker);
      continue;
    }
    if (pos + 2 > jpeg.size())
      return std::nullopt;
    const std::size_t seg_len =
        (static_cast<std::size_t>(jpeg[pos]) << 8) | static_cast<std::size_t>(jpeg[pos + 1]);
    if (seg_len < 2 || pos + seg_len > jpeg.size())
      return std::nullopt;

    // SOS (Start of Scan): copy header + entire compressed entropy stream through EOI verbatim.
    if (marker == 0xDAu) {
      out.push_back(0xFFu);
      out.push_back(marker);
      out.insert(out.end(), jpeg.begin() + static_cast<std::ptrdiff_t>(pos), jpeg.end());
      return out;
    }

    // Strip APP1..APP15 (EXIF/GPS/XMP/IPTC/Adobe) and COM (0xFE); keep APP0 (JFIF) and image tables.
    const bool strip = (marker >= 0xE1u && marker <= 0xEFu) || marker == 0xFEu;
    if (!strip) {
      out.push_back(0xFFu);
      out.push_back(marker);
      out.insert(out.end(), jpeg.begin() + static_cast<std::ptrdiff_t>(pos),
                 jpeg.begin() + static_cast<std::ptrdiff_t>(pos + seg_len));
    }
    pos += seg_len;
  }
  return out;
}

// Losslessly strip eXIf, tEXt, zTXt, iTXt, and tIME metadata chunks from a PNG image.
[[nodiscard]] inline std::optional<std::vector<std::uint8_t>> strip_png_metadata(
    std::span<const std::uint8_t> png) {
  static constexpr std::array<std::uint8_t, 8> kPngSig = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  if (png.size() < 8 || !std::equal(kPngSig.begin(), kPngSig.end(), png.begin()))
    return std::nullopt;
  std::vector<std::uint8_t> out(png.begin(), png.begin() + 8);
  std::size_t pos = 8;
  while (pos + 12 <= png.size()) {
    const std::size_t len = (static_cast<std::size_t>(png[pos]) << 24) |
                            (static_cast<std::size_t>(png[pos + 1]) << 16) |
                            (static_cast<std::size_t>(png[pos + 2]) << 8) |
                            static_cast<std::size_t>(png[pos + 3]);
    if (pos + 12 + len > png.size())
      return std::nullopt;
    const std::string_view type(reinterpret_cast<const char *>(png.data() + pos + 4), 4);
    const bool strip = (type == "eXIf" || type == "tEXt" || type == "zTXt" || type == "iTXt" ||
                        type == "tIME");
    if (!strip) {
      out.insert(out.end(), png.begin() + static_cast<std::ptrdiff_t>(pos),
                 png.begin() + static_cast<std::ptrdiff_t>(pos + 12 + len));
    }
    pos += 12 + len;
    if (type == "IEND")
      break;
  }
  return out;
}

// ---------------------------------------------------------------------------
// Milestone 42: MSC3246 Voice Waveform Analyzer & MSC4095 OpenGraph Extractor
// ---------------------------------------------------------------------------

struct voice_waveform_info {
  std::uint32_t sample_rate = 0;
  std::uint16_t channels = 0;
  std::uint32_t duration_ms = 0;
  std::vector<std::uint16_t> samples;  // MSC3246 amplitudes in [0..1024]
  bool valid = false;
};

// Compute MSC3246 normalized [0..1024] RMS amplitude waveform from signed 16-bit PCM.
[[nodiscard]] inline std::vector<std::uint16_t> compute_msc3246_waveform(
    std::span<const std::int16_t> pcm, std::size_t target_points = 48) {
  const std::size_t pts = std::clamp<std::size_t>(target_points, 30u, 120u);
  std::vector<std::uint16_t> out(pts, 0u);
  if (pcm.empty())
    return out;
  const std::size_t total = pcm.size();
  for (std::size_t i = 0; i < pts; ++i) {
    const std::size_t lo = (i * total) / pts;
    const std::size_t hi = std::max(lo + 1u, ((i + 1u) * total) / pts);
    double sum_sq = 0.0;
    std::size_t cnt = 0;
    for (std::size_t j = lo; j < hi && j < total; ++j) {
      const double norm = static_cast<double>(pcm[j]) / 32768.0;
      sum_sq += norm * norm;
      ++cnt;
    }
    const double rms = cnt > 0 ? std::sqrt(sum_sq / static_cast<double>(cnt)) : 0.0;
    out[i] = static_cast<std::uint16_t>(std::clamp(static_cast<int>(rms * 1024.0 + 0.5), 0, 1024));
  }
  return out;
}

// Parse standard uncompressed 16-bit PCM RIFF/WAVE file into MSC3246 duration & waveform.
[[nodiscard]] inline voice_waveform_info analyze_wav_voice_message(
    std::span<const std::uint8_t> wav, std::size_t target_points = 48) {
  voice_waveform_info info;
  if (wav.size() < 44u || wav[0] != 'R' || wav[1] != 'I' || wav[2] != 'F' || wav[3] != 'F' ||
      wav[8] != 'W' || wav[9] != 'A' || wav[10] != 'V' || wav[11] != 'E') {
    return info;
  }
  auto rd16 = [&](std::size_t off) -> std::uint16_t {
    return static_cast<std::uint16_t>(wav[off] | (static_cast<std::uint16_t>(wav[off + 1]) << 8));
  };
  auto rd32 = [&](std::size_t off) -> std::uint32_t {
    return static_cast<std::uint32_t>(wav[off]) | (static_cast<std::uint32_t>(wav[off + 1]) << 8) |
           (static_cast<std::uint32_t>(wav[off + 2]) << 16) |
           (static_cast<std::uint32_t>(wav[off + 3]) << 24);
  };

  std::uint16_t audio_fmt = 0;
  std::uint16_t bits_per_sample = 0;
  std::size_t data_off = 0;
  std::size_t data_len = 0;
  std::size_t pos = 12;
  while (pos + 8 <= wav.size()) {
    const std::string_view cid(reinterpret_cast<const char *>(wav.data() + pos), 4);
    const std::uint32_t clen = rd32(pos + 4);
    pos += 8;
    if (pos + clen > wav.size())
      break;
    if (cid == "fmt " && clen >= 16) {
      audio_fmt = rd16(pos);
      info.channels = rd16(pos + 2);
      info.sample_rate = rd32(pos + 4);
      bits_per_sample = rd16(pos + 14);
    } else if (cid == "data") {
      data_off = pos;
      data_len = clen;
    }
    pos += clen + (clen & 1u);
  }
  if (audio_fmt != 1u || bits_per_sample != 16u || info.channels == 0 || info.sample_rate == 0 ||
      data_len < 2u) {
    return info;
  }
  const std::size_t sample_count = data_len / 2u;
  std::vector<std::int16_t> pcm;
  pcm.reserve(sample_count / info.channels + 1u);
  for (std::size_t i = 0; i + info.channels <= sample_count; i += info.channels) {
    std::int32_t acc = 0;
    for (std::uint16_t ch = 0; ch < info.channels; ++ch) {
      const std::size_t boff = data_off + (i + ch) * 2u;
      acc += static_cast<std::int16_t>(rd16(boff));
    }
    pcm.push_back(static_cast<std::int16_t>(acc / info.channels));
  }
  info.duration_ms = static_cast<std::uint32_t>(
      (static_cast<std::uint64_t>(pcm.size()) * 1000ULL) / info.sample_rate);
  info.samples = compute_msc3246_waveform(pcm, target_points);
  info.valid = !info.samples.empty();
  return info;
}

[[nodiscard]] inline std::string render_waveform_ascii(std::span<const std::uint16_t> samples,
                                                       std::size_t width = 24) {
  static constexpr std::string_view kLevels = "._-=+*#%@";
  if (samples.empty() || width == 0)
    return {};
  std::string out;
  out.reserve(width);
  for (std::size_t i = 0; i < width; ++i) {
    const std::size_t idx = (i * samples.size()) / width;
    const std::uint16_t amp = std::min<std::uint16_t>(1024u, samples[idx]);
    const std::size_t lvl = (static_cast<std::size_t>(amp) * (kLevels.size() - 1u)) / 1024u;
    out.push_back(kLevels[lvl]);
  }
  return out;
}

struct og_preview {
  std::string url;
  std::string title;
  std::string description;
  std::string site_name;
  std::string image_url;
  bool valid = false;
};

// Zero-dependency HTML OpenGraph (og:*) metadata extractor for MSC4095 client-side link previews.
[[nodiscard]] inline og_preview extract_opengraph_preview(std::string_view page_url,
                                                          std::string_view html) {
  auto to_lower = [](std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
      const unsigned char u = static_cast<unsigned char>(c);
      out.push_back((u >= 'A' && u <= 'Z') ? static_cast<char>(u - 'A' + 'a') : c);
    }
    return out;
  };
  auto unescape = [](std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
      if (s[i] == '&') {
        if (s.substr(i).starts_with("&amp;")) { out.push_back('&'); i += 4; continue; }
        if (s.substr(i).starts_with("&lt;")) { out.push_back('<'); i += 3; continue; }
        if (s.substr(i).starts_with("&gt;")) { out.push_back('>'); i += 3; continue; }
        if (s.substr(i).starts_with("&quot;")) { out.push_back('"'); i += 5; continue; }
        if (s.substr(i).starts_with("&#39;")) { out.push_back('\''); i += 4; continue; }
      }
      out.push_back(s[i]);
    }
    return out;
  };
  auto find_attr = [&](std::string_view tag_raw, std::string_view tag_low,
                       std::string_view attr) -> std::string {
    const std::string pat = std::string(attr) + "=";
    std::size_t p = tag_low.find(pat);
    if (p == std::string_view::npos)
      return {};
    p += pat.size();
    while (p < tag_raw.size() && (tag_raw[p] == ' ' || tag_raw[p] == '\t'))
      ++p;
    if (p >= tag_raw.size())
      return {};
    if (tag_raw[p] == '"' || tag_raw[p] == '\'') {
      const char q = tag_raw[p++];
      const std::size_t end = tag_raw.find(q, p);
      if (end == std::string_view::npos)
        return {};
      return unescape(tag_raw.substr(p, end - p));
    }
    const std::size_t end = tag_raw.find_first_of(" \t\r\n/>", p);
    return unescape(end == std::string_view::npos ? tag_raw.substr(p) : tag_raw.substr(p, end - p));
  };

  og_preview out;
  out.url = std::string(page_url);
  const std::string low = to_lower(html);

  std::size_t pos = 0;
  while ((pos = low.find("<meta", pos)) != std::string::npos) {
    const std::size_t gt = html.find('>', pos);
    if (gt == std::string_view::npos)
      break;
    const std::string_view raw_tag = html.substr(pos, gt - pos + 1);
    const std::string_view low_tag = std::string_view(low).substr(pos, gt - pos + 1);
    std::string prop = to_lower(find_attr(raw_tag, low_tag, "property"));
    if (prop.empty())
      prop = to_lower(find_attr(raw_tag, low_tag, "name"));
    const std::string content = find_attr(raw_tag, low_tag, "content");
    if (!content.empty()) {
      if (prop == "og:title" && out.title.empty())
        out.title = content;
      else if ((prop == "og:description" || prop == "description") && out.description.empty())
        out.description = content;
      else if (prop == "og:site_name" && out.site_name.empty())
        out.site_name = content;
      else if (prop == "og:image" && out.image_url.empty())
        out.image_url = content;
      else if (prop == "og:url")
        out.url = content;
    }
    pos = gt + 1;
  }

  if (out.title.empty()) {
    if (const std::size_t ts = low.find("<title"); ts != std::string::npos) {
      const std::size_t gt = html.find('>', ts);
      const std::size_t te = gt == std::string_view::npos ? std::string::npos
                                                          : low.find("</title>", gt + 1);
      if (gt != std::string_view::npos && te != std::string::npos) {
        std::string t = unescape(html.substr(gt + 1, te - (gt + 1)));
        const auto f = t.find_first_not_of(" \t\r\n");
        const auto l = t.find_last_not_of(" \t\r\n");
        if (f != std::string::npos)
          out.title = t.substr(f, l - f + 1);
      }
    }
  }
  out.valid = !out.title.empty() || !out.description.empty();
  return out;
}

// ---------------------------------------------------------------------------
// Milestone 85: O(1) BlurHash DC Average RGB Extractor & Unified EXIF/GPS Sanitizer
// ---------------------------------------------------------------------------

struct rgb_color {
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
};

// Extract the DC average color of a BlurHash string in O(1) time without decoding pixels.
[[nodiscard]] inline std::optional<rgb_color> decode_blurhash_average_rgb(
    std::string_view hash) noexcept {
  if (hash.size() < 6)
    return std::nullopt;
  const auto size_flag = decode_base83(hash.substr(0, 1));
  if (!size_flag)
    return std::nullopt;
  const std::uint32_t num_y = (*size_flag / 9u) + 1u;
  const std::uint32_t num_x = (*size_flag % 9u) + 1u;
  if (hash.size() != 4u + 2u * num_x * num_y)
    return std::nullopt;
  const auto quant_max = decode_base83(hash.substr(1, 1));
  const auto dc_val = decode_base83(hash.substr(2, 4));
  if (!quant_max || !dc_val)
    return std::nullopt;
  return rgb_color{static_cast<std::uint8_t>((*dc_val >> 16) & 0xFFu),
                   static_cast<std::uint8_t>((*dc_val >> 8) & 0xFFu),
                   static_cast<std::uint8_t>(*dc_val & 0xFFu)};
}

struct sanitized_media_result {
  std::vector<std::uint8_t> data;
  std::size_t bytes_removed = 0;
  bool stripped = false;
  std::string format = "BIN";
};

// Unified lossless privacy sanitizer removing JPEG EXIF/GPS/XMP/COM and PNG eXIf/tEXt/iTXt/zTXt.
[[nodiscard]] inline sanitized_media_result sanitize_image_metadata(
    std::span<const std::uint8_t> bytes) {
  sanitized_media_result out;
  if (auto jpg = strip_jpeg_metadata(bytes)) {
    out.format = "JPEG";
    out.bytes_removed = bytes.size() > jpg->size() ? (bytes.size() - jpg->size()) : 0u;
    out.stripped = out.bytes_removed > 0u;
    out.data = std::move(*jpg);
    return out;
  }
  if (auto png = strip_png_metadata(bytes)) {
    out.format = "PNG";
    out.bytes_removed = bytes.size() > png->size() ? (bytes.size() - png->size()) : 0u;
    out.stripped = out.bytes_removed > 0u;
    out.data = std::move(*png);
    return out;
  }
  out.data.assign(bytes.begin(), bytes.end());
  return out;
}

}  // namespace pchat::core::media
