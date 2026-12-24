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

}  // namespace pchat::proto::matrix::media
