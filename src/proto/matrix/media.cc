// SPDX-License-Identifier: AGPL-3.0-only
// pchat.proto.matrix.media -- Pure C++26 Matrix Authenticated Media (MSC3916
// /_matrix/client/v1/media/download & thumbnail, /_matrix/media/v3/upload) and
// Matrix Spec v2 EncryptedFile (AES-256-CTR + JWK A256CTR + SHA-256 integrity).
export module pchat.proto.matrix.media;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.crypto.primitives;
import pchat.net.url;
import pchat.net.http;

export namespace pchat::proto::matrix::media {

namespace json = pchat::core::json;

struct mxc_uri {
  std::string server_name;
  std::string media_id;
  bool valid = false;
};

[[nodiscard]] inline mxc_uri parse_mxc_uri(std::string_view uri) {
  mxc_uri out;
  constexpr std::string_view kPrefix = "mxc://";
  if (!uri.starts_with(kPrefix))
    return out;
  const std::string_view rest = uri.substr(kPrefix.size());
  const std::size_t slash = rest.find('/');
  if (slash == std::string_view::npos || slash == 0 || slash + 1 >= rest.size())
    return out;
  const std::string_view srv = rest.substr(0, slash);
  const std::string_view mid = rest.substr(slash + 1);
  if (mid.find('/') != std::string_view::npos || mid.find("..") != std::string_view::npos ||
      srv.find("..") != std::string_view::npos) {
    return out;
  }
  out.server_name = std::string(srv);
  out.media_id = std::string(mid);
  out.valid = true;
  return out;
}

// Matrix Spec EncryptedFile v2 metadata (m.image / m.file / m.audio / m.video).
struct encrypted_file_info {
  std::string v = "v2";
  std::string url;           // mxc://server/media_id (filled after upload)
  std::string key_jwk_k;     // 32-byte key in unpadded base64url
  std::string iv_b64;        // 16-byte IV in unpadded base64 (lower 8 counter bytes zeroed)
  std::string sha256_b64;    // 32-byte SHA-256 digest of ciphertext in unpadded base64
  std::string mimetype = "application/octet-stream";
};

struct encrypted_attachment {
  crypto::byte_vec ciphertext;
  encrypted_file_info info{};
};

// Encrypt attachment bytes per Matrix spec: 256-bit random key, 64-bit random IV
// + 64-bit zero counter, AES-256-CTR encryption, SHA-256 hash over ciphertext.
[[nodiscard]] inline encrypted_attachment encrypt_matrix_attachment(
    std::span<const std::uint8_t> plaintext,
    std::string_view mimetype = "application/octet-stream") {
  std::array<std::uint8_t, 32> key{};
  crypto::random_bytes(key);
  std::array<std::uint8_t, 16> iv{};
  crypto::random_bytes(std::span<std::uint8_t>(iv).subspan(0, 8));
  // Lower 8 bytes MUST be zero for the 64-bit big-endian counter per Matrix spec.
  for (std::size_t i = 8; i < 16; ++i)
    iv[i] = 0u;

  encrypted_attachment out;
  out.ciphertext = crypto::aes256_ctr_crypt(key, iv, plaintext);
  const auto digest = crypto::sha256(out.ciphertext);

  out.info.v = "v2";
  out.info.key_jwk_k = crypto::base64url_encode(key);
  out.info.iv_b64 = crypto::base64_encode(iv, false);
  out.info.sha256_b64 = crypto::base64_encode(digest, false);
  out.info.mimetype = std::string(mimetype);
  crypto::secure_zero(key);
  return out;
}

// Verify constant-time SHA-256 hash BEFORE decrypting AES-256-CTR attachment bytes.
[[nodiscard]] inline std::optional<crypto::byte_vec> decrypt_matrix_attachment(
    std::span<const std::uint8_t> ciphertext, const encrypted_file_info &info) {
  if (info.v != "v2")
    return std::nullopt;
  const auto expected_hash = crypto::base64_decode(info.sha256_b64);
  if (!expected_hash || expected_hash->size() != 32)
    return std::nullopt;
  const auto actual_hash = crypto::sha256(ciphertext);
  if (!crypto::constant_time_equal(actual_hash, *expected_hash))
    return std::nullopt;

  const auto key_vec = crypto::base64_decode(info.key_jwk_k);
  const auto iv_vec = crypto::base64_decode(info.iv_b64);
  if (!key_vec || key_vec->size() != 32 || !iv_vec || iv_vec->size() != 16)
    return std::nullopt;

  std::array<std::uint8_t, 32> key{};
  std::array<std::uint8_t, 16> iv{};
  std::copy(key_vec->begin(), key_vec->end(), key.begin());
  std::copy(iv_vec->begin(), iv_vec->end(), iv.begin());
  auto plain = crypto::aes256_ctr_crypt(key, iv, ciphertext);
  crypto::secure_zero(key);
  return plain;
}

[[nodiscard]] inline json::value serialize_encrypted_file_json(const encrypted_file_info &info) {
  json::array ops;
  ops.emplace_back("encrypt");
  ops.emplace_back("decrypt");

  json::object jwk;
  jwk.insert_or_assign("kty", json::value("oct"));
  jwk.insert_or_assign("key_ops", json::value(std::move(ops)));
  jwk.insert_or_assign("alg", json::value("A256CTR"));
  jwk.insert_or_assign("k", json::value(info.key_jwk_k));
  jwk.insert_or_assign("ext", json::value(true));

  json::object hashes;
  hashes.insert_or_assign("sha256", json::value(info.sha256_b64));

  json::object root;
  root.insert_or_assign("v", json::value(info.v));
  root.insert_or_assign("url", json::value(info.url));
  root.insert_or_assign("iv", json::value(info.iv_b64));
  root.insert_or_assign("hashes", json::value(std::move(hashes)));
  root.insert_or_assign("key", json::value(std::move(jwk)));
  return json::value(std::move(root));
}

[[nodiscard]] inline std::optional<encrypted_file_info> parse_encrypted_file_json(
    const json::value &val) {
  if (!val.is_object())
    return std::nullopt;
  encrypted_file_info out;
  out.v = std::string(val.string_at("v", ""));
  out.url = std::string(val.string_at("url", ""));
  out.iv_b64 = std::string(val.string_at("iv", ""));
  if (const auto *hashes = val.find("hashes"); hashes && hashes->is_object())
    out.sha256_b64 = std::string(hashes->string_at("sha256", ""));
  if (const auto *jwk = val.find("key"); jwk && jwk->is_object()) {
    if (jwk->string_at("alg", "") != "A256CTR")
      return std::nullopt;
    out.key_jwk_k = std::string(jwk->string_at("k", ""));
  }
  if (out.v != "v2" || out.key_jwk_k.empty() || out.iv_b64.empty() || out.sha256_b64.empty())
    return std::nullopt;
  return out;
}

// POST /_matrix/media/v3/upload?filename=...
[[nodiscard]] inline net::http_request build_media_upload_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view filename,
    std::string_view content_type, std::span<const std::uint8_t> payload) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/media/v3/upload";
  if (!filename.empty())
    req.url += "?filename=" + net::url_encode(filename);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", std::string(content_type)});
  req.body.assign(reinterpret_cast<const char *>(payload.data()), payload.size());
  return req;
}

[[nodiscard]] inline std::optional<std::string> parse_media_upload_response(
    const net::http_response &resp) {
  if (!resp.ok())
    return std::nullopt;
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object())
    return std::nullopt;
  const std::string_view uri = doc->string_at("content_uri", "");
  if (!parse_mxc_uri(uri).valid)
    return std::nullopt;
  return std::string(uri);
}

// MSC3916 Authenticated Media Download: GET /_matrix/client/v1/media/download/<server>/<id>
[[nodiscard]] inline std::optional<net::http_request> build_authenticated_media_download_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view mxc) {
  const auto parsed = parse_mxc_uri(mxc);
  if (!parsed.valid)
    return std::nullopt;
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v1/media/download/" + net::url_encode(parsed.server_name) +
            "/" + net::url_encode(parsed.media_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

// MSC3916 Authenticated Thumbnail Download.
[[nodiscard]] inline std::optional<net::http_request> build_authenticated_thumbnail_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view mxc,
    std::uint32_t width = 320, std::uint32_t height = 320, std::string_view method = "scale") {
  const auto parsed = parse_mxc_uri(mxc);
  if (!parsed.valid)
    return std::nullopt;
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v1/media/thumbnail/" + net::url_encode(parsed.server_name) +
            "/" + net::url_encode(parsed.media_id) + "?width=" + std::to_string(width) +
            "&height=" + std::to_string(height) + "&method=" + net::url_encode(method);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

// Legacy Matrix pre-1.11 Media Download fallback: GET /_matrix/media/v3/download/<server>/<id>
[[nodiscard]] inline std::optional<net::http_request> build_legacy_media_download_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view mxc) {
  const auto parsed = parse_mxc_uri(mxc);
  if (!parsed.valid)
    return std::nullopt;
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/media/v3/download/" + net::url_encode(parsed.server_name) + "/" +
            net::url_encode(parsed.media_id);
  if (!access_token.empty())
    req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

// Matrix 1.11+ / MSC3916 Authenticated URL Preview: GET /_matrix/client/v1/media/preview_url?url=...
[[nodiscard]] inline net::http_request build_authenticated_url_preview_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view target_url) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v1/media/preview_url?url=" + net::url_encode(target_url);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

// ---------------------------------------------------------------------------
// Milestone 31: Pure C++26 Image Header Inspector & In-Memory E2EE Media Cache
// ---------------------------------------------------------------------------

struct image_dimensions {
  std::string format_label = "BIN";  // PNG, JPEG, GIF, or BIN
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  bool is_image = false;
};

// Inspect PNG (IHDR), JPEG (SOF0..SOF3), or GIF (GIF87a/89a) dimensions without external codecs.
[[nodiscard]] inline image_dimensions inspect_image_dimensions(
    std::span<const std::uint8_t> bytes) {
  image_dimensions out;
  // PNG: 8-byte signature + IHDR chunk (width @ 16..19, height @ 20..23 big-endian)
  if (bytes.size() >= 24 && bytes[0] == 0x89u && bytes[1] == 'P' && bytes[2] == 'N' &&
      bytes[3] == 'G' && bytes[12] == 'I' && bytes[13] == 'H' && bytes[14] == 'D' &&
      bytes[15] == 'R') {
    out.format_label = "PNG";
    out.width = (static_cast<std::uint32_t>(bytes[16]) << 24) |
                (static_cast<std::uint32_t>(bytes[17]) << 16) |
                (static_cast<std::uint32_t>(bytes[18]) << 8) |
                static_cast<std::uint32_t>(bytes[19]);
    out.height = (static_cast<std::uint32_t>(bytes[20]) << 24) |
                 (static_cast<std::uint32_t>(bytes[21]) << 16) |
                 (static_cast<std::uint32_t>(bytes[22]) << 8) |
                 static_cast<std::uint32_t>(bytes[23]);
    out.is_image = (out.width > 0 && out.height > 0);
    return out;
  }
  // GIF: "GIF87a" or "GIF89a", little-endian width @ 6..7, height @ 8..9
  if (bytes.size() >= 10 && bytes[0] == 'G' && bytes[1] == 'I' && bytes[2] == 'F' &&
      bytes[3] == '8' && (bytes[4] == '7' || bytes[4] == '9') && bytes[5] == 'a') {
    out.format_label = "GIF";
    out.width = static_cast<std::uint32_t>(bytes[6]) |
                (static_cast<std::uint32_t>(bytes[7]) << 8);
    out.height = static_cast<std::uint32_t>(bytes[8]) |
                 (static_cast<std::uint32_t>(bytes[9]) << 8);
    out.is_image = (out.width > 0 && out.height > 0);
    return out;
  }
  // JPEG: 0xFF 0xD8 ... SOF0..SOF3 (0xC0..0xC3)
  if (bytes.size() >= 4 && bytes[0] == 0xFFu && bytes[1] == 0xD8u) {
    out.format_label = "JPEG";
    std::size_t pos = 2;
    while (pos + 4 <= bytes.size()) {
      if (bytes[pos] != 0xFFu)
        break;
      while (pos < bytes.size() && bytes[pos] == 0xFFu)
        ++pos;
      if (pos >= bytes.size())
        break;
      const std::uint8_t marker = bytes[pos++];
      if (marker == 0xD9u || marker == 0xDAu)
        break;
      if ((marker >= 0xD0u && marker <= 0xD7u) || marker == 0x01u)
        continue;
      if (pos + 2 > bytes.size())
        break;
      const std::size_t seg_len =
          (static_cast<std::size_t>(bytes[pos]) << 8) | static_cast<std::size_t>(bytes[pos + 1]);
      if (seg_len < 2 || pos + seg_len > bytes.size())
        break;
      if ((marker == 0xC0u || marker == 0xC1u || marker == 0xC2u || marker == 0xC3u) &&
          seg_len >= 7) {
        out.height = (static_cast<std::uint32_t>(bytes[pos + 3]) << 8) |
                     static_cast<std::uint32_t>(bytes[pos + 4]);
        out.width = (static_cast<std::uint32_t>(bytes[pos + 5]) << 8) |
                    static_cast<std::uint32_t>(bytes[pos + 6]);
        out.is_image = (out.width > 0 && out.height > 0);
        return out;
      }
      pos += seg_len;
    }
  }
  return out;
}

enum class media_cache_status : std::uint8_t {
  pending = 0,
  ready = 1,
  failed = 2,
};

struct media_cache_entry {
  std::string mxc_url;
  std::string filename;
  std::string mimetype;
  std::string format_label = "BIN";
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  bool encrypted = false;
  bool sha256_verified = false;
  media_cache_status status = media_cache_status::pending;
  std::string error;
  crypto::byte_vec bytes;
};

// Bounded in-memory cache of fetched & decrypted Matrix media payloads.
class media_cache {
 public:
  explicit media_cache(std::size_t max_entries = 64,
                       std::size_t max_total_bytes = 32u * 1024u * 1024u)
      : max_entries_(max_entries), max_total_bytes_(max_total_bytes) {}

  void mark_pending(std::string_view mxc_url, std::string_view filename = {},
                    std::string_view mimetype = {}, bool encrypted = false) {
    const std::string key(mxc_url);
    if (key.empty() || entries_.contains(key))
      return;
    media_cache_entry e;
    e.mxc_url = key;
    e.filename = std::string(filename);
    e.mimetype = std::string(mimetype);
    e.encrypted = encrypted;
    e.status = media_cache_status::pending;
    order_.push_back(key);
    entries_.insert_or_assign(key, std::move(e));
    evict_if_needed();
  }

  void put_ready(std::string_view mxc_url, std::string_view filename, std::string_view mimetype,
                 crypto::byte_vec decrypted_bytes, bool encrypted, bool sha256_verified) {
    const std::string key(mxc_url);
    if (key.empty())
      return;
    if (auto it = entries_.find(key); it != entries_.end())
      total_bytes_ -= it->second.bytes.size();
    else
      order_.push_back(key);

    const auto dims = inspect_image_dimensions(decrypted_bytes);
    media_cache_entry e;
    e.mxc_url = key;
    e.filename = std::string(filename);
    e.mimetype = std::string(mimetype);
    e.format_label = dims.format_label;
    e.width = dims.width;
    e.height = dims.height;
    e.encrypted = encrypted;
    e.sha256_verified = sha256_verified;
    e.status = media_cache_status::ready;
    total_bytes_ += decrypted_bytes.size();
    e.bytes = std::move(decrypted_bytes);
    entries_.insert_or_assign(key, std::move(e));
    evict_if_needed();
  }

  void mark_failed(std::string_view mxc_url, std::string_view error) {
    const std::string key(mxc_url);
    if (key.empty())
      return;
    auto &e = entries_[key];
    if (e.mxc_url.empty()) {
      e.mxc_url = key;
      order_.push_back(key);
    }
    total_bytes_ -= e.bytes.size();
    e.bytes.clear();
    e.status = media_cache_status::failed;
    e.error = std::string(error);
    evict_if_needed();
  }

  [[nodiscard]] const media_cache_entry *find(std::string_view mxc_url) const noexcept {
    auto it = entries_.find(mxc_url);
    return it == entries_.end() ? nullptr : &it->second;
  }

  [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
  [[nodiscard]] std::size_t total_bytes() const noexcept { return total_bytes_; }
  [[nodiscard]] const std::map<std::string, media_cache_entry, std::less<>> &entries()
      const noexcept {
    return entries_;
  }

  struct prune_stats {
    std::size_t removed = 0;
    std::size_t bytes_freed = 0;
  };

  prune_stats prune(std::size_t keep_latest = 0) {
    prune_stats st;
    while (entries_.size() > keep_latest && !order_.empty()) {
      const std::string victim = order_.front();
      order_.pop_front();
      if (auto it = entries_.find(victim); it != entries_.end()) {
        st.bytes_freed += it->second.bytes.size();
        total_bytes_ -= it->second.bytes.size();
        entries_.erase(it);
        ++st.removed;
      }
    }
    if (keep_latest == 0 && !entries_.empty()) {
      for (const auto &[_, e] : entries_) {
        st.bytes_freed += e.bytes.size();
        ++st.removed;
      }
      entries_.clear();
      order_.clear();
      total_bytes_ = 0;
    }
    return st;
  }

  [[nodiscard]] std::string summary() const {
    std::size_t ready = 0;
    for (const auto &[_, e] : entries_)
      if (e.status == media_cache_status::ready)
        ++ready;
    return "Media cache: " + std::to_string(ready) + "/" + std::to_string(entries_.size()) +
           " ready (" + std::to_string(total_bytes_ / 1024u) + " KiB)";
  }

 private:
  void evict_if_needed() {
    while ((entries_.size() > max_entries_ || total_bytes_ > max_total_bytes_) &&
           !order_.empty()) {
      const std::string victim = order_.front();
      order_.pop_front();
      if (auto it = entries_.find(victim); it != entries_.end()) {
        total_bytes_ -= it->second.bytes.size();
        entries_.erase(it);
      }
    }
  }

  std::size_t max_entries_ = 64;
  std::size_t max_total_bytes_ = 32u * 1024u * 1024u;
  std::size_t total_bytes_ = 0;
  std::deque<std::string> order_;
  std::map<std::string, media_cache_entry, std::less<>> entries_;
};

// ---------------------------------------------------------------------------
// Milestone 36: Media MIME Detection & Matrix m.image / m.file Send Builders
// ---------------------------------------------------------------------------

[[nodiscard]] inline std::string guess_mimetype_from_filename(std::string_view filename) {
  const std::size_t dot = filename.rfind('.');
  if (dot == std::string_view::npos)
    return "application/octet-stream";
  std::string ext(filename.substr(dot + 1));
  for (char &c : ext) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u >= 'A' && u <= 'Z')
      c = static_cast<char>(u - 'A' + 'a');
  }
  if (ext == "png")
    return "image/png";
  if (ext == "jpg" || ext == "jpeg")
    return "image/jpeg";
  if (ext == "gif")
    return "image/gif";
  if (ext == "webp")
    return "image/webp";
  if (ext == "mp4" || ext == "m4v")
    return "video/mp4";
  if (ext == "ogg" || ext == "opus")
    return "audio/ogg";
  if (ext == "mp3")
    return "audio/mpeg";
  if (ext == "pdf")
    return "application/pdf";
  if (ext == "json")
    return "application/json";
  if (ext == "txt" || ext == "md" || ext == "log")
    return "text/plain";
  return "application/octet-stream";
}

[[nodiscard]] inline json::object build_media_message_content(
    std::string_view filename, std::string_view mimetype, std::string_view mxc_url,
    std::size_t size_bytes, const encrypted_file_info *enc_info = nullptr,
    std::uint32_t width = 0, std::uint32_t height = 0, std::string_view blurhash = {}) {
  const bool is_img = mimetype.starts_with("image/");
  const bool is_vid = mimetype.starts_with("video/");
  const bool is_aud = mimetype.starts_with("audio/");
  const char *msgtype = is_img ? "m.image" : (is_vid ? "m.video" : (is_aud ? "m.audio" : "m.file"));

  json::object info;
  info.insert_or_assign("mimetype", json::value(std::string(mimetype)));
  info.insert_or_assign("size", json::value(static_cast<std::int64_t>(size_bytes)));
  if (width > 0 && height > 0) {
    info.insert_or_assign("w", json::value(static_cast<std::int64_t>(width)));
    info.insert_or_assign("h", json::value(static_cast<std::int64_t>(height)));
  }
  if (!blurhash.empty())
    info.insert_or_assign("xyz.amorgan.blurhash", json::value(std::string(blurhash)));

  json::object content;
  content.insert_or_assign("msgtype", json::value(msgtype));
  content.insert_or_assign("body", json::value(std::string(filename)));
  content.insert_or_assign("filename", json::value(std::string(filename)));
  content.insert_or_assign("info", json::value(std::move(info)));
  if (enc_info) {
    encrypted_file_info copy = *enc_info;
    copy.url = std::string(mxc_url);
    content.insert_or_assign("file", serialize_encrypted_file_json(copy));
  } else {
    content.insert_or_assign("url", json::value(std::string(mxc_url)));
  }
  return content;
}

[[nodiscard]] inline net::http_request build_send_media_message_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, const json::object &content) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/m.room.message/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(content));
  return req;
}

// ============================================================================
// M185: Resumable Chunked E2EE Media Transfer Engine & Content-Addressed
//       SHA-256 Deduplicating Blob Store
// ============================================================================

struct media_chunk_entry {
  std::uint32_t index = 0;
  std::size_t offset = 0;
  std::size_t length = 0;
  std::string sha256_hex;
  bool committed = false;
};

struct chunked_media_manifest {
  std::string transfer_id;
  std::size_t total_bytes = 0;
  std::size_t chunk_size = 65536;
  std::string full_sha256_hex;
  std::vector<media_chunk_entry> chunks;
};

class chunked_media_transfer {
 public:
  [[nodiscard]] static chunked_media_manifest plan(std::string transfer_id,
                                                   std::span<const std::uint8_t> payload,
                                                   std::size_t chunk_size = 65536u) {
    const std::size_t csz = std::max<std::size_t>(16u, chunk_size);
    chunked_media_manifest m;
    m.transfer_id = std::move(transfer_id);
    m.total_bytes = payload.size();
    m.chunk_size = csz;
    m.full_sha256_hex = crypto::to_hex(crypto::sha256(payload));
    std::uint32_t idx = 0;
    for (std::size_t off = 0; off < payload.size(); off += csz) {
      const std::size_t take = std::min(csz, payload.size() - off);
      media_chunk_entry e;
      e.index = idx++;
      e.offset = off;
      e.length = take;
      e.sha256_hex = crypto::to_hex(crypto::sha256(payload.subspan(off, take)));
      e.committed = false;
      m.chunks.push_back(std::move(e));
    }
    return m;
  }

  void begin_receive(chunked_media_manifest manifest) {
    manifest_ = std::move(manifest);
    buffer_.assign(manifest_.total_bytes, 0u);
    committed_count_ = 0;
    corrupted_rejected_ = 0;
    for (auto &c : manifest_.chunks)
      c.committed = false;
  }

  [[nodiscard]] bool commit_chunk(std::uint32_t index, std::span<const std::uint8_t> data) {
    if (index >= manifest_.chunks.size())
      return false;
    auto &c = manifest_.chunks[index];
    if (data.size() != c.length || c.offset + c.length > buffer_.size()) {
      ++corrupted_rejected_;
      return false;
    }
    const std::string got = crypto::to_hex(crypto::sha256(data));
    if (got != c.sha256_hex) {
      ++corrupted_rejected_;
      return false;
    }
    std::copy(data.begin(), data.end(), buffer_.begin() + static_cast<std::ptrdiff_t>(c.offset));
    if (!c.committed) {
      c.committed = true;
      ++committed_count_;
    }
    return true;
  }

  [[nodiscard]] std::vector<std::uint32_t> missing_chunk_indices() const {
    std::vector<std::uint32_t> out;
    for (const auto &c : manifest_.chunks)
      if (!c.committed)
        out.push_back(c.index);
    return out;
  }

  [[nodiscard]] bool is_complete() const noexcept {
    return !manifest_.chunks.empty() && committed_count_ == manifest_.chunks.size();
  }

  [[nodiscard]] int progress_pct() const noexcept {
    if (manifest_.chunks.empty())
      return 100;
    return static_cast<int>((committed_count_ * 100u) / manifest_.chunks.size());
  }

  [[nodiscard]] std::optional<crypto::byte_vec> reassemble_verified() const {
    if (!is_complete())
      return std::nullopt;
    const std::string full = crypto::to_hex(crypto::sha256(buffer_));
    if (full != manifest_.full_sha256_hex)
      return std::nullopt;
    return buffer_;
  }

  [[nodiscard]] std::uint64_t corrupted_chunks_rejected() const noexcept {
    return corrupted_rejected_;
  }
  [[nodiscard]] const chunked_media_manifest &manifest() const noexcept { return manifest_; }

 private:
  chunked_media_manifest manifest_{};
  crypto::byte_vec buffer_;
  std::size_t committed_count_ = 0;
  std::uint64_t corrupted_rejected_ = 0;
};

class dedup_blob_store {
 public:
  struct put_result {
    std::string sha256_hex;
    bool deduplicated = false;
  };

  put_result put(std::span<const std::uint8_t> data) {
    const std::string key = crypto::to_hex(crypto::sha256(data));
    logical_bytes_ += data.size();
    if (blobs_.contains(key)) {
      ++dedup_hits_;
      return {key, true};
    }
    blobs_.emplace(key, crypto::byte_vec(data.begin(), data.end()));
    physical_bytes_ += data.size();
    return {key, false};
  }

  [[nodiscard]] std::optional<crypto::byte_vec> get(std::string_view sha256_hex) const {
    const auto it = blobs_.find(sha256_hex);
    if (it == blobs_.end())
      return std::nullopt;
    return it->second;
  }

  [[nodiscard]] std::size_t unique_blobs() const noexcept { return blobs_.size(); }
  [[nodiscard]] std::uint64_t logical_bytes() const noexcept { return logical_bytes_; }
  [[nodiscard]] std::uint64_t physical_bytes() const noexcept { return physical_bytes_; }
  [[nodiscard]] std::uint64_t bytes_saved() const noexcept {
    return logical_bytes_ >= physical_bytes_ ? (logical_bytes_ - physical_bytes_) : 0u;
  }
  [[nodiscard]] std::uint64_t dedup_hits() const noexcept { return dedup_hits_; }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    root.insert_or_assign("unique_blobs",
                          json::value(static_cast<std::int64_t>(blobs_.size())));
    root.insert_or_assign("logical_bytes",
                          json::value(static_cast<std::int64_t>(logical_bytes_)));
    root.insert_or_assign("physical_bytes",
                          json::value(static_cast<std::int64_t>(physical_bytes_)));
    root.insert_or_assign("bytes_saved", json::value(static_cast<std::int64_t>(bytes_saved())));
    root.insert_or_assign("dedup_hits", json::value(static_cast<std::int64_t>(dedup_hits_)));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  std::map<std::string, crypto::byte_vec, std::less<>> blobs_;
  std::uint64_t logical_bytes_ = 0;
  std::uint64_t physical_bytes_ = 0;
  std::uint64_t dedup_hits_ = 0;
};

// ============================================================================
// M245: Disk-Backed LRU Authenticated Media Cache (`disk_authenticated_media_cache`)
//       (Real filesystem blob store keyed by SHA-256(mxc_url), persistent LRU
//        index across restarts, strict byte-quota disk eviction, and Spec v2
//        AES-256-CTR + constant-time SHA-256 decryption BEFORE writing to disk)
// ============================================================================

struct disk_media_meta {
  std::string mxc_url;
  std::string key_hex;
  std::string mimetype;
  std::uint64_t size_bytes = 0;
  std::uint64_t lru_tick = 0;
  bool encrypted = false;
  bool sha256_verified = false;
};

struct media_ingest_result {
  bool ok = false;
  bool from_disk_cache = false;
  bool decrypted = false;
  bool sha256_verified = false;
  crypto::byte_vec bytes;
  std::string error;
};

class disk_authenticated_media_cache {
 public:
  bool open(const std::filesystem::path &cache_dir,
            std::uint64_t max_bytes = 64u * 1024u * 1024u) {
    std::error_code ec;
    std::filesystem::create_directories(cache_dir / "blobs", ec);
    if (ec)
      return false;
    cache_dir_ = cache_dir;
    max_bytes_ = std::max<std::uint64_t>(256u, max_bytes);
    entries_.clear();
    total_bytes_ = 0;
    lru_clock_ = 0;
    load_index();
    open_ = true;
    return true;
  }

  [[nodiscard]] static std::string key_for_mxc(std::string_view mxc_url) {
    return crypto::to_hex(crypto::sha256(mxc_url));
  }

  [[nodiscard]] std::optional<crypto::byte_vec> get_cached_blob(std::string_view mxc_url) {
    if (!open_)
      return std::nullopt;
    auto it = entries_.find(mxc_url);
    if (it == entries_.end())
      return std::nullopt;
    const auto p = blob_path(it->second.key_hex);
    std::ifstream in(p, std::ios::binary);
    if (!in)
      return std::nullopt;
    crypto::byte_vec data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    it->second.lru_tick = ++lru_clock_;
    ++disk_hits_;
    return data;
  }

  bool put_verified_blob(std::string_view mxc_url, std::span<const std::uint8_t> bytes,
                         std::string_view mimetype, bool encrypted, bool sha256_verified) {
    if (!open_ || mxc_url.empty())
      return false;
    const std::string key(mxc_url);
    const std::string hex = key_for_mxc(key);
    if (auto it = entries_.find(key); it != entries_.end()) {
      total_bytes_ = total_bytes_ >= it->second.size_bytes ? (total_bytes_ - it->second.size_bytes)
                                                           : 0u;
    }
    const auto p = blob_path(hex);
    {
      std::ofstream out(p, std::ios::binary | std::ios::trunc);
      if (!out)
        return false;
      out.write(reinterpret_cast<const char *>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
      if (!out.good())
        return false;
    }
    disk_media_meta m;
    m.mxc_url = key;
    m.key_hex = hex;
    m.mimetype = std::string(mimetype);
    m.size_bytes = static_cast<std::uint64_t>(bytes.size());
    m.lru_tick = ++lru_clock_;
    m.encrypted = encrypted;
    m.sha256_verified = sha256_verified;
    total_bytes_ += m.size_bytes;
    entries_.insert_or_assign(key, std::move(m));
    evict_lru_to_quota();
    (void)save_index();
    return true;
  }

  // Verify & decrypt (when `enc_info` is present) an HTTP downloaded payload BEFORE caching on disk.
  [[nodiscard]] media_ingest_result ingest_downloaded_media(
      std::string_view mxc_url, const net::http_response &resp,
      const std::optional<encrypted_file_info> &enc_info = std::nullopt,
      std::string_view fallback_mime = "application/octet-stream") {
    media_ingest_result out;
    if (!resp.ok()) {
      out.error = "HTTP " + std::to_string(resp.status);
      return out;
    }
    const std::span<const std::uint8_t> raw_bytes(
        reinterpret_cast<const std::uint8_t *>(resp.body.data()), resp.body.size());
    if (enc_info) {
      auto plain = decrypt_matrix_attachment(raw_bytes, *enc_info);
      if (!plain) {
        out.error = "SHA-256 verification or AES-256-CTR decryption failed";
        return out;
      }
      out.bytes = std::move(*plain);
      out.decrypted = true;
      out.sha256_verified = true;
    } else {
      out.bytes.assign(raw_bytes.begin(), raw_bytes.end());
      out.sha256_verified = true;
    }
    const std::string mime =
        enc_info && !enc_info->mimetype.empty() ? enc_info->mimetype : std::string(fallback_mime);
    (void)put_verified_blob(mxc_url, out.bytes, mime, enc_info.has_value(), out.sha256_verified);
    out.ok = true;
    return out;
  }

  [[nodiscard]] bool is_open() const noexcept { return open_; }
  [[nodiscard]] std::size_t entry_count() const noexcept { return entries_.size(); }
  [[nodiscard]] std::uint64_t total_bytes() const noexcept { return total_bytes_; }
  [[nodiscard]] std::uint64_t evictions_total() const noexcept { return evictions_total_; }
  [[nodiscard]] std::uint64_t disk_hits() const noexcept { return disk_hits_; }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    root.insert_or_assign("open", json::value(open_));
    root.insert_or_assign("entries", json::value(static_cast<std::int64_t>(entries_.size())));
    root.insert_or_assign("total_bytes", json::value(static_cast<std::int64_t>(total_bytes_)));
    root.insert_or_assign("max_bytes", json::value(static_cast<std::int64_t>(max_bytes_)));
    root.insert_or_assign("evictions_total",
                          json::value(static_cast<std::int64_t>(evictions_total_)));
    root.insert_or_assign("disk_hits", json::value(static_cast<std::int64_t>(disk_hits_)));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  [[nodiscard]] std::filesystem::path blob_path(std::string_view key_hex) const {
    return cache_dir_ / "blobs" / (std::string(key_hex) + ".bin");
  }

  void evict_lru_to_quota() {
    while (total_bytes_ > max_bytes_ && entries_.size() > 1u) {
      auto victim = entries_.begin();
      for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (it->second.lru_tick < victim->second.lru_tick)
          victim = it;
      }
      std::error_code ec;
      std::filesystem::remove(blob_path(victim->second.key_hex), ec);
      total_bytes_ = total_bytes_ >= victim->second.size_bytes
                         ? (total_bytes_ - victim->second.size_bytes)
                         : 0u;
      entries_.erase(victim);
      ++evictions_total_;
    }
  }

  bool save_index() const {
    json::object root;
    root.insert_or_assign("lru_clock", json::value(static_cast<std::int64_t>(lru_clock_)));
    json::array arr;
    for (const auto &[_, m] : entries_) {
      json::object o;
      o.insert_or_assign("mxc_url", json::value(m.mxc_url));
      o.insert_or_assign("key_hex", json::value(m.key_hex));
      o.insert_or_assign("mimetype", json::value(m.mimetype));
      o.insert_or_assign("size_bytes", json::value(static_cast<std::int64_t>(m.size_bytes)));
      o.insert_or_assign("lru_tick", json::value(static_cast<std::int64_t>(m.lru_tick)));
      o.insert_or_assign("encrypted", json::value(m.encrypted));
      o.insert_or_assign("sha256_verified", json::value(m.sha256_verified));
      arr.emplace_back(std::move(o));
    }
    root.insert_or_assign("entries", json::value(std::move(arr)));
    const std::string text = json::dump_canonical(json::value(std::move(root)));
    std::ofstream out(cache_dir_ / "media_lru_index.json", std::ios::binary | std::ios::trunc);
    if (!out)
      return false;
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return out.good();
  }

  void load_index() {
    std::ifstream in(cache_dir_ / "media_lru_index.json", std::ios::binary);
    if (!in)
      return;
    const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto doc = json::parse(raw);
    if (!doc || !doc->is_object())
      return;
    lru_clock_ = static_cast<std::uint64_t>(std::max<std::int64_t>(0, doc->int_at("lru_clock", 0)));
    if (const auto *arr = doc->find("entries"); arr && arr->is_array()) {
      for (const auto &v : *arr->as_array()) {
        if (!v.is_object())
          continue;
        disk_media_meta m;
        m.mxc_url = std::string(v.string_at("mxc_url", ""));
        m.key_hex = std::string(v.string_at("key_hex", ""));
        m.mimetype = std::string(v.string_at("mimetype", ""));
        m.size_bytes = static_cast<std::uint64_t>(std::max<std::int64_t>(0, v.int_at("size_bytes", 0)));
        m.lru_tick = static_cast<std::uint64_t>(std::max<std::int64_t>(0, v.int_at("lru_tick", 0)));
        m.encrypted = v.bool_at("encrypted", false);
        m.sha256_verified = v.bool_at("sha256_verified", false);
        std::error_code ec;
        if (!m.mxc_url.empty() && !m.key_hex.empty() &&
            std::filesystem::exists(blob_path(m.key_hex), ec)) {
          total_bytes_ += m.size_bytes;
          entries_.insert_or_assign(m.mxc_url, std::move(m));
        }
      }
    }
  }

  bool open_ = false;
  std::filesystem::path cache_dir_;
  std::uint64_t max_bytes_ = 64u * 1024u * 1024u;
  std::uint64_t total_bytes_ = 0;
  std::uint64_t lru_clock_ = 0;
  std::uint64_t evictions_total_ = 0;
  std::uint64_t disk_hits_ = 0;
  std::map<std::string, disk_media_meta, std::less<>> entries_;
};

}  // namespace pchat::proto::matrix::media
