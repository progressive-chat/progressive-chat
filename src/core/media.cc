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

}  // namespace pchat::core::media
