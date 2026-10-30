#include <libchiaking/platform/default.hpp>
#include <libchiaking/platform/webrtc/provider.hpp>

#include <gtest/gtest.h>
#include <juice/juice.h>
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#if OPENSSL_VERSION_NUMBER >= 0x30200000L

namespace platform_webrtc_sha1_test {
namespace {

namespace pf = libchiaking::platform;

pf::DefaultThreadingProvider threading;
pf::SteadyClock steady;
pf::Sleeper sleeper{threading, steady};

auto now() -> std::chrono::microseconds {
  return std::chrono::microseconds{
      static_cast<std::int64_t>(steady.now_microseconds())};
}

class Sha1OnlyPeer {
 public:
  Sha1OnlyPeer() {
    key_ = EVP_RSA_gen(2048);
    certificate_ = X509_new();
    ASN1_INTEGER_set(X509_get_serialNumber(certificate_), 1);
    X509_gmtime_adj(X509_getm_notBefore(certificate_), -3600);
    X509_gmtime_adj(X509_getm_notAfter(certificate_), 3600);
    X509_set_pubkey(certificate_, key_);
    X509_NAME* name = X509_get_subject_name(certificate_);
    X509_NAME_add_entry_by_txt(
        name, "CN", MBSTRING_ASC,
        reinterpret_cast<const unsigned char*>("sha1-peer"), -1, -1, 0);
    X509_set_issuer_name(certificate_, name);
    X509_sign(certificate_, key_, EVP_sha256());

    context_ = SSL_CTX_new(DTLS_server_method());
    SSL_CTX_set_security_level(context_, 0);
    SSL_CTX_set1_sigalgs_list(context_, "RSA+SHA1");
    SSL_CTX_use_certificate(context_, certificate_);
    SSL_CTX_use_PrivateKey(context_, key_);
    SSL_CTX_set_tlsext_use_srtp(context_, "SRTP_AES128_CM_SHA1_80");
    ssl_ = SSL_new(context_);
    BIO* in = BIO_new(BIO_s_dgram_mem());
    out_ = BIO_new(BIO_s_dgram_mem());
    SSL_set_bio(ssl_, in, out_);
    in_ = in;
    SSL_set_options(ssl_, SSL_OP_NO_QUERY_MTU);
    SSL_set_mtu(ssl_, 1200);
    SSL_set_accept_state(ssl_);

    juice_config_t config{};
    config.cb_state_changed = [](juice_agent_t*, juice_state_t state,
                                 void* user) {
      if (state != JUICE_STATE_CONNECTED && state != JUICE_STATE_COMPLETED)
        return;
      auto* peer = static_cast<Sha1OnlyPeer*>(user);
      peer->linked_ = true;
      peer->send_pending();
    };
    config.cb_gathering_done = [](juice_agent_t*, void* user) {
      static_cast<Sha1OnlyPeer*>(user)->gathered_ = true;
    };
    config.cb_recv = [](juice_agent_t*, const char* data, std::size_t size,
                        void* user) {
      static_cast<Sha1OnlyPeer*>(user)->incoming(data, size);
    };
    config.user_ptr = this;
    agent_ = juice_create(&config);
    juice_gather_candidates(agent_);
  }

  Sha1OnlyPeer(const Sha1OnlyPeer&) = delete;
  auto operator=(const Sha1OnlyPeer&) -> Sha1OnlyPeer& = delete;

  ~Sha1OnlyPeer() {
    juice_destroy(agent_);
    SSL_free(ssl_);
    SSL_CTX_free(context_);
    X509_free(certificate_);
    EVP_PKEY_free(key_);
  }

  auto offer() -> std::string {
    const auto deadline = now() + std::chrono::seconds{10};
    while (!gathered_ && now() < deadline)
      sleeper.sleep_for(std::chrono::milliseconds{10});
    EXPECT_TRUE(gathered_.load()) << "the peer did not gather candidates";
    std::array<char, 4096> ice{};
    juice_get_local_description(agent_, ice.data(), ice.size());
    return "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n"
           "a=group:BUNDLE 0\r\n"
           "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\nc=IN IP4 0.0.0.0\r\n"
           "a=mid:0\r\na=sendrecv\r\na=rtcp-mux\r\n"
           "a=rtpmap:111 opus/48000/2\r\n"
           "a=setup:passive\r\na=fingerprint:sha-256 " +
           fingerprint() + "\r\n" + std::string{ice.data()};
  }

  auto accept(const std::string& answer) -> void {
    juice_set_remote_description(agent_, answer.c_str());
    juice_set_remote_gathering_done(agent_);
  }

  auto pump() -> void {
    {
      const std::lock_guard lock{mutex_};
      DTLSv1_handle_timeout(ssl_);
      drain();
    }
    send_pending();
  }

  [[nodiscard]] auto finished() const -> bool { return finished_.load(); }

  [[nodiscard]] auto signed_with() -> int {
    const std::lock_guard lock{mutex_};
    int digest = NID_undef;
    SSL_get_signature_nid(ssl_, &digest);
    return digest;
  }

  [[nodiscard]] auto failure() -> std::string {
    const std::lock_guard lock{mutex_};
    return failure_;
  }

 private:
  auto fingerprint() const -> std::string {
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int size = 0;
    X509_digest(certificate_, EVP_sha256(), digest.data(), &size);
    std::string text;
    for (unsigned int index = 0; index < size; ++index) {
      std::array<char, 4> part{};
      std::snprintf(part.data(), part.size(), index == 0 ? "%02X" : ":%02X",
                    static_cast<unsigned int>(digest[index]));
      text += part.data();
    }
    return text;
  }

  auto incoming(const char* data, std::size_t size) -> void {
    {
      const std::lock_guard lock{mutex_};
      process(data, size);
      drain();
    }
    send_pending();
  }

  auto process(const char* data, std::size_t size) -> void {
    BIO_write(in_, data, static_cast<int>(size));
    if (!finished_) {
      const int result = SSL_do_handshake(ssl_);
      if (result == 1) {
        finished_ = true;
      } else if (SSL_get_error(ssl_, result) == SSL_ERROR_SSL &&
                 failure_.empty()) {
        const char* reason = ERR_reason_error_string(ERR_peek_last_error());
        failure_ = reason ? reason : "unknown";
      }
    } else {
      std::array<char, 2048> plain{};
      while (SSL_read(ssl_, plain.data(), static_cast<int>(plain.size())) > 0) {
      }
    }
  }

  auto drain() -> void {
    std::array<char, 2048> datagram{};
    int size = 0;
    while ((size = BIO_read(out_, datagram.data(),
                            static_cast<int>(datagram.size()))) > 0)
      outgoing_.emplace_back(datagram.data(), static_cast<std::size_t>(size));
  }

  auto send_pending() -> void {
    if (!linked_) return;
    std::vector<std::string> datagrams;
    {
      const std::lock_guard lock{mutex_};
      datagrams = std::exchange(outgoing_, {});
    }
    for (const auto& datagram : datagrams)
      juice_send(agent_, datagram.data(), datagram.size());
  }

  EVP_PKEY* key_{};
  X509* certificate_{};
  SSL_CTX* context_{};
  SSL* ssl_{};
  BIO* in_{};
  BIO* out_{};
  juice_agent_t* agent_{};
  std::mutex mutex_;
  std::string failure_;
  std::vector<std::string> outgoing_;
  std::atomic<bool> linked_{};
  std::atomic<bool> gathered_{};
  std::atomic<bool> finished_{};
};

struct Outcome {
  bool connected{};
  bool handshake_finished{};
  int signed_with{NID_undef};
  std::string failure;
};

auto connect(bool accept_sha1_signatures) -> Outcome {
  auto provider = pf::make_peer_connection_provider(threading, steady);
  EXPECT_TRUE(provider);
  if (!provider) return {};
  auto opened = provider->open(pf::PeerConnectionProfile{
      .media_name = "chiaki",
      .accept_sha1_signatures = accept_sha1_signatures});
  EXPECT_TRUE(opened);
  if (!opened) return {};
  auto& connection = **opened;
  Sha1OnlyPeer peer;

  EXPECT_TRUE(connection.answer(peer.offer()));
  const auto deadline = now() + std::chrono::seconds{10};
  while (now() < deadline) {
    peer.pump();
    auto event = connection.next_event({}, std::chrono::milliseconds{20});
    if (!event || !*event) continue;
    if (auto* answer = std::get_if<pf::PeerAnswerReady>(&**event)) {
      peer.accept(answer->sdp);
    } else if (auto* state = std::get_if<pf::PeerStateChanged>(&**event)) {
      if (state->state == pf::PeerConnectionState::connected ||
          state->state == pf::PeerConnectionState::failed ||
          state->state == pf::PeerConnectionState::closed)
        return Outcome{
            .connected = state->state == pf::PeerConnectionState::connected,
            .handshake_finished = peer.finished(),
            .signed_with = peer.signed_with(),
            .failure = peer.failure()};
    }
  }
  ADD_FAILURE() << "the connection neither came up nor failed";
  return {};
}

TEST(Sha1Signatures, APeerThatSignsOnlyWithSha1NeedsTheProfileToAcceptIt) {
  const auto refused = connect(false);
  EXPECT_FALSE(refused.connected);
  EXPECT_FALSE(refused.handshake_finished);
  EXPECT_EQ(refused.failure, "no shared signature algorithms");

  const auto accepted = connect(true);
  EXPECT_TRUE(accepted.connected);
  EXPECT_TRUE(accepted.handshake_finished);
  EXPECT_EQ(accepted.signed_with, NID_sha1);
  EXPECT_EQ(accepted.failure, "");
}

}  // namespace
}  // namespace platform_webrtc_sha1_test

#endif
