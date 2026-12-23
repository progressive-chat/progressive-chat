// SPDX-License-Identifier: AGPL-3.0-only
// Comprehensive pure C++26 E2EE & Milestone 3 test suite (0% Rust):
//   * FIPS 180-4 SHA-512, FIPS 197 AES-256 (CBC + CTR), PBKDF2-HMAC-SHA512
//   * RFC 7748 X25519 official test vectors & low-order rejection
//   * RFC 8032 Ed25519 official test vectors & tamper rejection
//   * Matrix Olm v1 3DH + bidirectional Double Ratchet + out-of-order skipped keys
//   * Matrix Megolm v1 group ratchet + 2^8 boundary jump + Ed25519 sig + replay defense
//   * Matrix Cross-Signing (MSK/SSK/USK), SAS v1 Emojis/Decimals, SSSS, Encrypted Media
//   * Matrix M3 OIDC PKCE (MSC3861), QR Login (MSC4108), Spaces Hierarchy, Pagination
module;
#include "tests.h"

export module pchat.test.e2ee;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.crypto.olm;
import pchat.crypto.verification;
import pchat.net.http;
import pchat.proto.matrix;
import pchat.proto.matrix.client;
import pchat.runtime.worker;

namespace {

std::vector<std::uint8_t> from_hex(std::string_view hex) {
  auto nib = [](char c) -> std::uint8_t {
    if (c >= '0' && c <= '9')
      return static_cast<std::uint8_t>(c - '0');
    if (c >= 'a' && c <= 'f')
      return static_cast<std::uint8_t>(c - 'a' + 10);
    return static_cast<std::uint8_t>(c - 'A' + 10);
  };
  std::vector<std::uint8_t> out;
  out.reserve(hex.size() / 2);
  for (std::size_t i = 0; i + 1 < hex.size(); i += 2)
    out.push_back(static_cast<std::uint8_t>((nib(hex[i]) << 4) | nib(hex[i + 1])));
  return out;
}

template <std::size_t N>
std::array<std::uint8_t, N> hex_array(std::string_view hex) {
  const auto v = from_hex(hex);
  std::array<std::uint8_t, N> a{};
  std::copy_n(v.begin(), std::min(N, v.size()), a.begin());
  return a;
}

}  // namespace

int main() {
  using namespace pchat;
  using namespace pchat::crypto;

  // 1. FIPS 180-4 SHA-512("abc")
  const auto d512 = sha512("abc");
  PCHAT_EXPECT(
      to_hex(d512) ==
      "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
      "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");

  // 2. FIPS 197 Appendix C.3 AES-256 single-block vector + CBC/CTR roundtrip
  {
    const auto key =
        hex_array<32>("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
    const auto pt = hex_array<16>("00112233445566778899aabbccddeeff");
    std::array<std::uint8_t, 16> ct{};
    std::array<std::uint8_t, 16> dec{};
    aes256_cipher aes(key);
    aes.encrypt_block(pt, ct);
    PCHAT_EXPECT(to_hex(ct) == "8ea2b7ca516745bfeafc49904b496089");
    aes.decrypt_block(ct, dec);
    PCHAT_EXPECT(constant_time_equal(pt, dec));

    const auto iv = hex_array<16>("0102030405060708090a0b0c0d0e0f10");
    const std::string msg = "Pure C++26 Matrix E2EE with 0% Rust!";
    const std::span<const std::uint8_t> msg_b(
        reinterpret_cast<const std::uint8_t *>(msg.data()), msg.size());
    auto cbc_ct = aes256_cbc_encrypt(key, iv, msg_b);
    const auto cbc_pt = aes256_cbc_decrypt(key, iv, cbc_ct);
    PCHAT_EXPECT(cbc_pt.has_value() && constant_time_equal(*cbc_pt, msg_b));
    cbc_ct.back() ^= 0xFFu;
    PCHAT_EXPECT(!aes256_cbc_decrypt(key, iv, cbc_ct).has_value());

    const auto ctr_ct = aes256_ctr_crypt(key, iv, msg_b);
    const auto ctr_pt = aes256_ctr_crypt(key, iv, ctr_ct);
    PCHAT_EXPECT(constant_time_equal(ctr_pt, msg_b));
  }

  // 3. RFC 7748 X25519 official test vectors (Section 5.2 & Section 6.1)
  {
    const auto s1 =
        hex_array<32>("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4");
    const auto u1 =
        hex_array<32>("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c");
    PCHAT_EXPECT(to_hex(x25519_scalarmult(s1, u1)) ==
                 "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552");

    const auto alice_priv =
        hex_array<32>("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
    const auto bob_priv =
        hex_array<32>("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
    const auto alice_pub = x25519_public_from_secret(alice_priv);
    const auto bob_pub = x25519_public_from_secret(bob_priv);
    PCHAT_EXPECT(to_hex(alice_pub) ==
                 "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a");
    PCHAT_EXPECT(to_hex(bob_pub) ==
                 "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
    const auto sh_ab = x25519_ecdh(alice_priv, bob_pub);
    const auto sh_ba = x25519_ecdh(bob_priv, alice_pub);
    PCHAT_EXPECT(sh_ab.has_value() && sh_ba.has_value() && constant_time_equal(*sh_ab, *sh_ba));
    PCHAT_EXPECT(to_hex(*sh_ab) ==
                 "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742");
    const key32 zero_point{};
    PCHAT_EXPECT(!x25519_ecdh(alice_priv, zero_point).has_value());
  }

  // 4. RFC 8032 Section 7.1 Ed25519 Test Vectors 1 (empty) & 2 (0x72)
  {
    const auto seed1 =
        hex_array<32>("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60");
    const auto pk1 = ed25519_public_from_seed(seed1);
    PCHAT_EXPECT(to_hex(pk1) ==
                 "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a");
    const auto sig1 = ed25519_sign(seed1, {});
    PCHAT_EXPECT(
        to_hex(sig1) ==
        "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
        "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b");
    PCHAT_EXPECT(ed25519_verify(pk1, {}, sig1));
    auto bad_sig = sig1;
    bad_sig[0] ^= 0x01u;
    PCHAT_EXPECT(!ed25519_verify(pk1, {}, bad_sig));

    const auto seed2 =
        hex_array<32>("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb");
    const auto pk2 = ed25519_public_from_seed(seed2);
    PCHAT_EXPECT(to_hex(pk2) ==
                 "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c");
    static constexpr std::array<std::uint8_t, 1> kMsg2 = {0x72u};
    const auto sig2 = ed25519_sign(seed2, kMsg2);
    PCHAT_EXPECT(
        to_hex(sig2) ==
        "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
        "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00");
    PCHAT_EXPECT(ed25519_verify(pk2, kMsg2, sig2));
  }

  // 5. Matrix Olm v1: 3DH + bidirectional Double Ratchet + out-of-order skipped keys
  {
    auto alice = olm::olm_account::create();
    auto bob = olm::olm_account::create();
    const auto bob_otks = bob.generate_one_time_keys(2);
    PCHAT_EXPECT(bob_otks.size() == 2);
    const key32 bob_otk_pub = bob.one_time_keys.begin()->second.public_key;

    auto alice_s = olm::olm_session::create_outbound(alice, bob.identity_x25519.public_key, bob_otk_pub);
    PCHAT_EXPECT(alice_s.has_value());

    const auto m1 = alice_s->encrypt_text("Hello Bob #1");
    const auto m2 = alice_s->encrypt_text("Hello Bob #2");
    const auto m3 = alice_s->encrypt_text("Hello Bob #3");
    PCHAT_EXPECT(m1.type == 0);

    // Bob receives m1 (PreKey), then m3 BEFORE m2 (out-of-order skipped key test!)
    auto bob_in = olm::olm_session::create_inbound_and_decrypt(bob, m1);
    PCHAT_EXPECT(bob_in.has_value());
    auto &[bob_s, p1] = *bob_in;
    PCHAT_EXPECT(std::string(reinterpret_cast<const char *>(p1.data()), p1.size()) == "Hello Bob #1");

    const auto p3 = bob_s.decrypt(m3);
    PCHAT_EXPECT(p3.has_value() &&
                 std::string(reinterpret_cast<const char *>(p3->data()), p3->size()) == "Hello Bob #3");
    const auto p2 = bob_s.decrypt(m2);
    PCHAT_EXPECT(p2.has_value() &&
                 std::string(reinterpret_cast<const char *>(p2->data()), p2->size()) == "Hello Bob #2");

    // Bidirectional DH ratchet ping-pong: Bob -> Alice -> Bob
    const auto r1 = bob_s.encrypt_text("Reply from Bob");
    PCHAT_EXPECT(r1.type == 1);
    const auto rp1 = alice_s->decrypt(r1);
    PCHAT_EXPECT(rp1.has_value() &&
                 std::string(reinterpret_cast<const char *>(rp1->data()), rp1->size()) == "Reply from Bob");

    const auto m4 = alice_s->encrypt_text("Post-ratchet normal message");
    PCHAT_EXPECT(m4.type == 1);
    const auto p4 = bob_s.decrypt(m4);
    PCHAT_EXPECT(p4.has_value() &&
                 std::string(reinterpret_cast<const char *>(p4->data()), p4->size()) ==
                     "Post-ratchet normal message");
  }

  // 6. Matrix Megolm v1 + 2^8 ratchet boundary jump + Matrix m.room.encrypted + replay defense
  {
    auto out_sess = olm::megolm_outbound_session::create();
    const auto in_sess = olm::megolm_inbound_session::import_session_key(out_sess.session_key_b64());
    PCHAT_EXPECT(in_sess.has_value() && in_sess->session_id() == out_sess.session_id());

    // Advance across the 256-message (2^8) ratchet boundary!
    std::string ct_0 = out_sess.encrypt_text("msg-0");
    for (int i = 1; i < 260; ++i)
      (void)out_sess.encrypt_text("skip");
    std::string ct_260 = out_sess.encrypt_text("msg-260-across-boundary");

    const auto d260 = in_sess->decrypt(ct_260);
    PCHAT_EXPECT(d260.has_value() && d260->message_index == 260 &&
                 std::string(reinterpret_cast<const char *>(d260->plaintext.data()),
                             d260->plaintext.size()) == "msg-260-across-boundary");
    const auto d0 = in_sess->decrypt(ct_0);
    PCHAT_EXPECT(d0.has_value() && d0->message_index == 0);

    // Export at index 260 cannot decrypt index 0 (forward secrecy!)
    const auto exported_260 = olm::megolm_inbound_session::import_session_key(in_sess->export_at_index(260));
    PCHAT_EXPECT(exported_260.has_value());
    PCHAT_EXPECT(!exported_260->decrypt(ct_0).has_value());
    PCHAT_EXPECT(exported_260->decrypt(ct_260).has_value());

    // Full Matrix m.room.encrypted send + decrypt + cross-room replay attack rejection
    auto dev = olm::olm_account::create();
    const auto enc_req = proto::matrix::build_encrypted_room_message_request(
        "https://progressive.chat", "tok", "!secret:progressive.chat", "tx-e2ee",
        dev.curve25519_b64(), "DEV1", out_sess, "Top secret C++26 message");
    const auto outer_content = core::json::parse(enc_req.body);
    PCHAT_EXPECT(outer_content.has_value());
    core::json::object wire_ev;
    wire_ev.insert_or_assign("type", core::json::value("m.room.encrypted"));
    wire_ev.insert_or_assign("event_id", core::json::value("$e2ee1"));
    wire_ev.insert_or_assign("sender", core::json::value("@anton:progressive.chat"));
    wire_ev.insert_or_assign("origin_server_ts", core::json::value(123456));
    wire_ev.insert_or_assign("content", *outer_content);

    const auto dec_ev = proto::matrix::decrypt_megolm_event(
        core::room_id{"!secret:progressive.chat"}, core::json::value(wire_ev),
        "@anton:progressive.chat", *in_sess);
    PCHAT_EXPECT(dec_ev.has_value() && dec_ev->encrypted &&
                 dec_ev->body == "Top secret C++26 message");
    // Cross-room replay must be rejected!
    const auto replay = proto::matrix::decrypt_megolm_event(
        core::room_id{"!wrong:progressive.chat"}, core::json::value(wire_ev),
        "@anton:progressive.chat", *in_sess);
    PCHAT_EXPECT(!replay.has_value());
  }

  // 7. Cross-Signing, SAS v1, SSSS, Recovery Key roundtrip, Encrypted Attachments v2
  {
    auto bundle = e2ee::cross_signing_bundle::create("@anton:progressive.chat");
    const std::string dev_canon = "{\"device_id\":\"IPAD1\",\"user_id\":\"@anton:progressive.chat\"}";
    const std::string dev_sig = bundle.sign_own_device(dev_canon);
    PCHAT_EXPECT(bundle.verify_device_chain("@anton:progressive.chat", dev_canon, dev_sig));

    const auto a = generate_x25519_keypair();
    const auto b = generate_x25519_keypair();
    const auto sh = x25519_ecdh(a.secret, b.public_key);
    PCHAT_EXPECT(sh.has_value());
    const auto sas = e2ee::derive_sas(*sh, "MATRIX_KEY_VERIFICATION_SAS|A|B");
    for (int i = 0; i < 3; ++i)
      PCHAT_EXPECT(sas.decimals[static_cast<std::size_t>(i)] >= 1000 &&
                   sas.decimals[static_cast<std::size_t>(i)] <= 9191);
    PCHAT_EXPECT(!e2ee::compute_sas_mac_v2(*sh, "info", "keys").empty());

    const key32 ssss_key = e2ee::derive_ssss_key_from_passphrase("hunter2-pchat", "salt1234", 100);
    const std::string rec_str = format_matrix_recovery_key(ssss_key);
    const auto parsed_rec = parse_matrix_recovery_key(rec_str);
    PCHAT_EXPECT(parsed_rec.has_value() && constant_time_equal(*parsed_rec, ssss_key));

    auto ssss_ct = e2ee::ssss_encrypt(ssss_key, "m.cross_signing.master", "master-seed-b64");
    const auto ssss_pt = e2ee::ssss_decrypt(ssss_key, "m.cross_signing.master", ssss_ct);
    PCHAT_EXPECT(ssss_pt.has_value() && *ssss_pt == "master-seed-b64");
    ssss_ct.mac_b64[0] = (ssss_ct.mac_b64[0] == 'A') ? 'B' : 'A';
    PCHAT_EXPECT(!e2ee::ssss_decrypt(ssss_key, "m.cross_signing.master", ssss_ct).has_value());

    const byte_vec media = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 1, 2, 3, 4};
    auto enc_media = e2ee::encrypt_matrix_attachment(media);
    const auto dec_media = e2ee::decrypt_matrix_attachment(
        enc_media.ciphertext, enc_media.key_b64url, enc_media.iv_b64, enc_media.sha256_b64);
    PCHAT_EXPECT(dec_media.has_value() && constant_time_equal(*dec_media, media));
    enc_media.ciphertext[0] ^= 0x01u;
    PCHAT_EXPECT(!e2ee::decrypt_matrix_attachment(enc_media.ciphertext, enc_media.key_b64url,
                                                  enc_media.iv_b64, enc_media.sha256_b64)
                      .has_value());
  }

  // 8. Milestone 3: OIDC PKCE (MSC3861), QR Login (MSC4108), Spaces Hierarchy, Pagination, /keys/upload
  {
    const auto meta = proto::matrix::parse_oidc_metadata(
        R"({"issuer":"https://auth.progressive.chat","authorization_endpoint":"https://auth.progressive.chat/authorize","token_endpoint":"https://auth.progressive.chat/token"})");
    PCHAT_EXPECT(meta.valid);
    const auto pkce = proto::matrix::generate_pkce_s256();
    const std::string auth_url = proto::matrix::build_oidc_authorize_url(
        meta, "https://progressive.chat/client.json", "chat.progressive.app://cb", pkce, "IPAD1");
    PCHAT_EXPECT(auth_url.find("code_challenge_method=S256") != std::string::npos);

    const auto qr_kp = generate_x25519_keypair();
    const auto qr_bytes = proto::matrix::encode_qr_login_payload(
        {0x03u, qr_kp.public_key, "https://progressive.chat/rendezvous/abc", true});
    const auto qr_dec = proto::matrix::decode_qr_login_payload(qr_bytes);
    PCHAT_EXPECT(qr_dec.valid && qr_dec.mode == 0x03u &&
                 constant_time_equal(qr_dec.ephemeral_public, qr_kp.public_key) &&
                 qr_dec.rendezvous_url == "https://progressive.chat/rendezvous/abc");

    auto acc = olm::olm_account::create();
    const auto otks = acc.generate_one_time_keys(1);
    const auto upload_req = proto::matrix::build_keys_upload_request(
        "https://progressive.chat", "tok", "@anton:progressive.chat", "DEV1", acc, otks);
    const auto upload_doc = core::json::parse(upload_req.body);
    PCHAT_EXPECT(upload_doc.has_value() && upload_doc->find("device_keys") != nullptr &&
                 upload_doc->find("one_time_keys") != nullptr);

    core::chat_store store;
    const std::size_t linked = proto::matrix::ingest_space_hierarchy(
        store, core::space_id{"!space:progressive.chat"},
        R"({"rooms":[{"room_id":"!space:progressive.chat","name":"Root"},{"room_id":"!r1:progressive.chat","name":"Core Dev"}]})");
    PCHAT_EXPECT(linked == 1 && store.find_room("!r1:progressive.chat") != nullptr);

    const auto pag = proto::matrix::ingest_messages_response(
        store, core::room_id{"!r1:progressive.chat"}, "@anton:progressive.chat",
        R"({"start":"s1","end":"e1","chunk":[{"type":"m.room.message","event_id":"$2","sender":"@a:x","origin_server_ts":20,"content":{"msgtype":"m.text","body":"Newer"}},{"type":"m.room.message","event_id":"$1","sender":"@a:x","origin_server_ts":10,"content":{"msgtype":"m.text","body":"Older"}}]})",
        true);
    PCHAT_EXPECT(pag.ok && pag.events_added == 2);
    const auto *tl = store.timeline_of("!r1:progressive.chat");
    PCHAT_EXPECT(tl != nullptr && tl->size() == 2 && (*tl)[0].body == "Older" &&
                 (*tl)[1].body == "Newer");

    runtime::runtime_state rt;
    runtime::live_worker worker;
    const auto e2ee_test = runtime::handle_slash_command(
        "/e2ee test", core::room_id{"!r1:progressive.chat"}, store, rt, worker);
    PCHAT_EXPECT(e2ee_test.handled && e2ee_test.message.find("PASS") != std::string::npos);
  }

  return pchat::test::finish("pchat-e2ee-test");
}
