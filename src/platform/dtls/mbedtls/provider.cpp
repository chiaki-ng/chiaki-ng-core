#include "src/core/utils/bytes/byte_io.hpp"
#include "src/core/utils/timing/saturating.hpp"
#include "src/platform/dtls/mbedtls/server_hello.hpp"

#include <libchiaking/platform/dtls/mbedtls/provider.hpp>

#include <libchiaking/detail/secret_array.hpp>

#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/ssl_ciphersuites.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace libchiaking::platform::mbedtls {

class MbedTlsSecureDatagramSession final : public SecureDatagramSession {
 public:
  [[nodiscard]] static auto create(const SecureDatagramProfile& profile)
      -> Expected<std::unique_ptr<SecureDatagramSession>, SecureDatagramError> {
    if (profile.alpn.empty() ||
        profile.alpn.size() > max_secure_datagram_alpn_size ||
        profile.alpn.find('\0') != std::string::npos ||
        profile.record_limit == 0 || profile.mtu == 0 ||
        profile.mtu > std::numeric_limits<std::uint16_t>::max() ||
        profile.max_certificate_size == 0 ||
        profile.handshake_deadline <= Instant::zero() ||
        profile.retransmit_first <= Instant::zero() ||
        profile.retransmit_max < profile.retransmit_first)
      return unexpected(SecureDatagramError::invalid_profile);
    try {
      auto session = std::unique_ptr<MbedTlsSecureDatagramSession>{
          new MbedTlsSecureDatagramSession(profile)};
      if (auto initialized = session->initialize(); !initialized)
        return unexpected(initialized.error());
      return std::unique_ptr<SecureDatagramSession>{std::move(session)};
    } catch (...) {
      return unexpected(SecureDatagramError::internal);
    }
  }

  auto certificate_digest() const noexcept -> const Digest& override {
    return digest_;
  }

  [[nodiscard]] auto start(const Digest& pinned_peer_digest, Instant now)
      -> Expected<void, SecureDatagramError> override {
    if (state_ == SecureDatagramState::failed) return unexpected(failure_);
    if (state_ != SecureDatagramState::idle)
      return unexpected(SecureDatagramError::invalid_state);
    peer_digest_ = pinned_peer_digest;
    handshake_deadline_ =
        timing::saturating_add(now, profile_.handshake_deadline);
    state_ = SecureDatagramState::handshaking;
    return drive(now);
  }

  [[nodiscard]] auto receive(std::span<const std::byte> datagram, Instant now)
      -> Expected<void, SecureDatagramError> override {
    if (auto polled = poll(now); !polled || !running()) return polled;
    if (datagram.empty() || datagram.size() > profile_.mtu) return {};
    received_ = datagram;
    auto driven = drive(now);
    received_ = {};
    return driven;
  }

  [[nodiscard]] auto poll(Instant now)
      -> Expected<void, SecureDatagramError> override {
    if (state_ == SecureDatagramState::failed) return unexpected(failure_);
    if (state_ != SecureDatagramState::handshaking) return {};
    if (now >= handshake_deadline_)
      return fail_with(SecureDatagramError::handshake_timeout);
    if (!retransmit_deadline_ || now < *retransmit_deadline_) return {};
    const auto next_interval = backed_off(retransmit_interval_);
    retransmit_due_ = true;
    auto driven = drive(now);
    retransmit_due_ = false;
    if (retransmit_deadline_) arm(now, next_interval);
    return driven;
  }

  auto take_datagram() -> std::optional<std::vector<std::byte>> override {
    return take_front(outbound_);
  }

  auto take_record() -> std::optional<SecretBytes> override {
    return take_front(inbound_);
  }

  [[nodiscard]] auto send(std::span<const std::byte> record)
      -> Expected<void, SecureDatagramError> override {
    if (state_ == SecureDatagramState::failed) return unexpected(failure_);
    if (state_ != SecureDatagramState::established)
      return unexpected(SecureDatagramError::invalid_state);
    if (record.empty() || record.size() > max_record_size_)
      return unexpected(SecureDatagramError::invalid_argument);
    if (sent_records_ >= profile_.record_limit)
      return fail_with(SecureDatagramError::record_limit);
    if (mbedtls_ssl_write(engine_->ssl.get(), octets(record), record.size()) !=
        static_cast<int>(record.size()))
      return fail_with(SecureDatagramError::internal);
    ++sent_records_;
    return {};
  }

  [[nodiscard]] auto export_secret(std::string_view label,
                                   std::span<const std::byte> context,
                                   std::size_t size)
      -> Expected<SecretBytes, SecureDatagramError> override {
    if (state_ == SecureDatagramState::failed) return unexpected(failure_);
    if (state_ != SecureDatagramState::established)
      return unexpected(SecureDatagramError::invalid_state);
    if (size == 0) return unexpected(SecureDatagramError::invalid_argument);
    if (context.size() > std::numeric_limits<std::uint16_t>::max() ||
        label.find('\0') != std::string_view::npos)
      return unexpected(SecureDatagramError::internal);
    try {
      std::vector<std::byte> seed;
      bytes::Appender input{seed};
      input.bytes(client_random_);
      input.bytes(server_random_);
      input.u16_be(static_cast<std::uint16_t>(context.size()));
      input.bytes(context);
      SecretBytes secret;
      if (!secret.try_resize(size) ||
          mbedtls_ssl_tls_prf(
              MBEDTLS_SSL_TLS_PRF_SHA256, octets(master_secret_.span()),
              master_secret_.size(), std::string{label}.c_str(), octets(seed),
              seed.size(), writable_octets(secret.span()), size) != 0)
        return unexpected(SecureDatagramError::internal);
      return secret;
    } catch (...) {
      return unexpected(SecureDatagramError::internal);
    }
  }

  auto state() const noexcept -> SecureDatagramState override { return state_; }

  auto max_record_size() const noexcept -> std::size_t override {
    return state_ == SecureDatagramState::established ? max_record_size_ : 0;
  }

  auto next_deadline() const noexcept -> std::optional<Instant> override {
    if (state_ != SecureDatagramState::handshaking) return std::nullopt;
    return std::min(retransmit_deadline_.value_or(handshake_deadline_),
                    handshake_deadline_);
  }

  void close() noexcept override {
    if (state_ == SecureDatagramState::established)
      static_cast<void>(mbedtls_ssl_close_notify(engine_->ssl.get()));
    if (state_ != SecureDatagramState::failed)
      state_ = SecureDatagramState::closed;
    inbound_.clear();
    release();
  }

 private:
  static_assert(MBEDTLS_VERSION_NUMBER >= 0x04000000,
                "the Mbed TLS secure datagram provider needs Mbed TLS 4.0 or "
                "newer");

  static constexpr std::size_t key_bits = 256;

  template <class Value, auto Init, auto Free>
  class Owned {
   public:
    Owned() noexcept { Init(&value_); }
    ~Owned() { static_cast<void>(Free(&value_)); }
    Owned(const Owned&) = delete;
    auto operator=(const Owned&) -> Owned& = delete;

    [[nodiscard]] auto get() noexcept -> Value* { return &value_; }

   private:
    Value value_{};
  };

  using Certificate =
      Owned<mbedtls_x509_crt, mbedtls_x509_crt_init, mbedtls_x509_crt_free>;
  using CertificateWriter =
      Owned<mbedtls_x509write_cert, mbedtls_x509write_crt_init,
            mbedtls_x509write_crt_free>;
  using Key = Owned<mbedtls_pk_context, mbedtls_pk_init, mbedtls_pk_free>;
  using Config = Owned<mbedtls_ssl_config, mbedtls_ssl_config_init,
                       mbedtls_ssl_config_free>;
  using Ssl = Owned<mbedtls_ssl_context, mbedtls_ssl_init, mbedtls_ssl_free>;

  class SigningKey {
   public:
    SigningKey() noexcept {
      psa_key_attributes_t attributes = psa_key_attributes_init();
      psa_set_key_type(&attributes,
                       PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
      psa_set_key_bits(&attributes, key_bits);
      psa_set_key_algorithm(&attributes, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
      psa_set_key_usage_flags(&attributes,
                              PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_EXPORT);
      generated_ = psa_generate_key(&attributes, &id_) == PSA_SUCCESS;
    }
    ~SigningKey() {
      if (generated_) static_cast<void>(psa_destroy_key(id_));
    }
    SigningKey(const SigningKey&) = delete;
    auto operator=(const SigningKey&) -> SigningKey& = delete;

    [[nodiscard]] auto copy_to(Key& key) const noexcept -> bool {
      return generated_ && mbedtls_pk_copy_from_psa(id_, key.get()) == 0;
    }

   private:
    mbedtls_svc_key_id_t id_ = MBEDTLS_SVC_KEY_ID_INIT;
    bool generated_{false};
  };

  class Engine {
   public:
    Key key;
    Certificate certificate;
    Config config;
    Ssl ssl;
  };

  static constexpr const char* certificate_name = "CN=rcp";
  static constexpr const char* certificate_not_before = "20000101000000";
  static constexpr const char* certificate_not_after = "20491231235959";
  static constexpr std::size_t certificate_buffer_size = 1024;
  static constexpr std::size_t serial_size = 16;
  static constexpr std::size_t master_secret_size = 48;
  static constexpr Instant::rep retransmit_backoff_factor = 2;
  static constexpr std::uint32_t library_timeout_min_ms = 0;
  static constexpr std::uint32_t library_timeout_max_ms = 1;
  static constexpr int library_timer_running = 0;
  static constexpr int library_timer_expired = 2;
  static constexpr std::array<int, 2> cipher_suites{
      MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256, 0};
  static constexpr std::array<std::uint16_t, 2> groups{
      MBEDTLS_SSL_IANA_TLS_GROUP_SECP256R1, MBEDTLS_SSL_IANA_TLS_GROUP_NONE};
  static constexpr std::array<std::uint16_t, 2> signature_algorithms{
      MBEDTLS_TLS1_3_SIG_ECDSA_SECP256R1_SHA256, MBEDTLS_TLS1_3_SIG_NONE};

  explicit MbedTlsSecureDatagramSession(const SecureDatagramProfile& profile)
      : profile_(profile),
        protocols_{profile_.alpn.c_str(), nullptr},
        engine_(std::make_unique<Engine>()) {}

  static auto octets(std::span<const std::byte> bytes) noexcept -> const
      unsigned char* {
    return reinterpret_cast<const unsigned char*>(bytes.data());
  }

  static auto writable_octets(std::span<std::byte> bytes) noexcept
      -> unsigned char* {
    return reinterpret_cast<unsigned char*>(bytes.data());
  }

  template <class Item>
  static auto take_front(std::deque<Item>& queue) -> std::optional<Item> {
    if (queue.empty()) return std::nullopt;
    auto item = std::move(queue.front());
    queue.pop_front();
    return item;
  }

  static auto digest_of(const mbedtls_x509_crt& certificate) noexcept
      -> std::optional<Digest> {
    Digest digest{};
    std::size_t written = 0;
    if (psa_hash_compute(PSA_ALG_SHA_256, certificate.raw.p,
                         certificate.raw.len, writable_octets(digest),
                         digest.size(), &written) != PSA_SUCCESS ||
        written != digest.size())
      return std::nullopt;
    return digest;
  }

  [[nodiscard]] auto create_identity() -> Expected<void, SecureDatagramError> {
    if (!SigningKey{}.copy_to(engine_->key))
      return unexpected(SecureDatagramError::unsupported);
    std::array<unsigned char, serial_size> serial{};
    if (psa_generate_random(serial.data(), serial.size()) != PSA_SUCCESS)
      return unexpected(SecureDatagramError::internal);
    serial.front() =
        static_cast<unsigned char>((serial.front() & 0x7fU) | 0x40U);

    CertificateWriter writer;
    mbedtls_x509write_crt_set_version(writer.get(), MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(writer.get(), MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(writer.get(), engine_->key.get());
    mbedtls_x509write_crt_set_issuer_key(writer.get(), engine_->key.get());
    std::array<unsigned char, certificate_buffer_size> buffer{};
    if (mbedtls_x509write_crt_set_serial_raw(writer.get(), serial.data(),
                                             serial.size()) != 0 ||
        mbedtls_x509write_crt_set_validity(writer.get(), certificate_not_before,
                                           certificate_not_after) != 0 ||
        mbedtls_x509write_crt_set_subject_name(writer.get(),
                                               certificate_name) != 0 ||
        mbedtls_x509write_crt_set_issuer_name(writer.get(), certificate_name) !=
            0)
      return unexpected(SecureDatagramError::internal);
    const int written =
        mbedtls_x509write_crt_der(writer.get(), buffer.data(), buffer.size());
    if (written <= 0) return unexpected(SecureDatagramError::internal);
    const auto der = std::span{buffer}.last(static_cast<std::size_t>(written));
    if (mbedtls_x509_crt_parse_der(engine_->certificate.get(), der.data(),
                                   der.size()) != 0)
      return unexpected(SecureDatagramError::internal);
    const auto digest = digest_of(*engine_->certificate.get());
    if (!digest) return unexpected(SecureDatagramError::internal);
    digest_ = *digest;
    return {};
  }

  [[nodiscard]] auto initialize() -> Expected<void, SecureDatagramError> {
    if (psa_crypto_init() != PSA_SUCCESS)
      return unexpected(SecureDatagramError::internal);
    if (auto created = create_identity(); !created) return created;

    auto* config = engine_->config.get();
    if (mbedtls_ssl_config_defaults(
            config,
            profile_.role == SecureDatagramRole::client ? MBEDTLS_SSL_IS_CLIENT
                                                        : MBEDTLS_SSL_IS_SERVER,
            MBEDTLS_SSL_TRANSPORT_DATAGRAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0)
      return unexpected(SecureDatagramError::internal);
    mbedtls_ssl_conf_min_tls_version(config, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(config, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_ciphersuites(config, cipher_suites.data());
    mbedtls_ssl_conf_groups(config, groups.data());
    mbedtls_ssl_conf_sig_algs(config, signature_algorithms.data());
    mbedtls_ssl_conf_extended_master_secret(config,
                                            MBEDTLS_SSL_EXTENDED_MS_ENABLED);
    mbedtls_ssl_conf_legacy_renegotiation(config,
                                          MBEDTLS_SSL_LEGACY_BREAK_HANDSHAKE);
    mbedtls_ssl_conf_authmode(config, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_verify(config, &MbedTlsSecureDatagramSession::verify_peer,
                            this);
    mbedtls_ssl_conf_ca_chain(config, engine_->certificate.get(), nullptr);
    mbedtls_ssl_conf_handshake_timeout(config, library_timeout_min_ms,
                                       library_timeout_max_ms);
    if (profile_.role == SecureDatagramRole::client) {
      mbedtls_ssl_conf_session_tickets(config,
                                       MBEDTLS_SSL_SESSION_TICKETS_DISABLED);
    } else {
      mbedtls_ssl_conf_dtls_cookies(config, nullptr, nullptr, nullptr);
      mbedtls_ssl_conf_cert_req_ca_list(config,
                                        MBEDTLS_SSL_CERT_REQ_CA_LIST_DISABLED);
    }
    if (mbedtls_ssl_conf_own_cert(config, engine_->certificate.get(),
                                  engine_->key.get()) != 0 ||
        mbedtls_ssl_conf_alpn_protocols(config, protocols_.data()) != 0)
      return unexpected(SecureDatagramError::internal);

    auto* ssl = engine_->ssl.get();
    if (mbedtls_ssl_setup(ssl, config) != 0 ||
        mbedtls_ssl_set_hostname(ssl, nullptr) != 0)
      return unexpected(SecureDatagramError::internal);
    mbedtls_ssl_set_mtu(ssl, static_cast<std::uint16_t>(profile_.mtu));
    mbedtls_ssl_set_bio(ssl, this, &MbedTlsSecureDatagramSession::emit,
                        &MbedTlsSecureDatagramSession::fetch, nullptr);
    mbedtls_ssl_set_export_keys_cb(
        ssl, &MbedTlsSecureDatagramSession::keep_secrets, this);
    mbedtls_ssl_set_timer_cb(ssl, this,
                             &MbedTlsSecureDatagramSession::ignore_timer,
                             &MbedTlsSecureDatagramSession::read_timer);
    return {};
  }

  static auto emit(void* session, const unsigned char* bytes, std::size_t size)
      -> int {
    auto* self = static_cast<MbedTlsSecureDatagramSession*>(session);
    try {
      const auto datagram = std::as_bytes(std::span{bytes, size});
      self->watch_for_server_hello(SecureDatagramRole::server, datagram);
      self->outbound_.emplace_back(datagram.begin(), datagram.end());
    } catch (...) {
      return MBEDTLS_ERR_SSL_ALLOC_FAILED;
    }
    self->emitted_ = true;
    return static_cast<int>(size);
  }

  static auto fetch(void* session, unsigned char* buffer, std::size_t capacity)
      -> int {
    auto* self = static_cast<MbedTlsSecureDatagramSession*>(session);
    const auto datagram = std::exchange(self->received_, {});
    if (datagram.empty() || datagram.size() > capacity)
      return MBEDTLS_ERR_SSL_WANT_READ;
    self->watch_for_server_hello(SecureDatagramRole::client, datagram);
    std::ranges::copy(datagram, reinterpret_cast<std::byte*>(buffer));
    return static_cast<int>(datagram.size());
  }

  static void keep_secrets(void* session, mbedtls_ssl_key_export_type type,
                           const unsigned char* secret, std::size_t size,
                           const unsigned char* client_random,
                           const unsigned char* server_random,
                           mbedtls_tls_prf_types) {
    auto* self = static_cast<MbedTlsSecureDatagramSession*>(session);
    if (type != MBEDTLS_SSL_KEY_EXPORT_TLS12_MASTER_SECRET ||
        size != self->master_secret_.size())
      return;
    std::ranges::copy(std::as_bytes(std::span{secret, size}),
                      self->master_secret_.begin());
    std::ranges::copy(
        std::as_bytes(std::span{client_random, self->client_random_.size()}),
        self->client_random_.begin());
    std::ranges::copy(
        std::as_bytes(std::span{server_random, self->server_random_.size()}),
        self->server_random_.begin());
    self->secrets_kept_ = true;
  }

  void watch_for_server_hello(SecureDatagramRole receiver,
                              std::span<const std::byte> datagram) {
    if (state_ == SecureDatagramState::handshaking &&
        profile_.role == receiver && !server_hello_)
      server_hello_ = ServerHello::find(datagram);
  }

  static void ignore_timer(void*, std::uint32_t, std::uint32_t) {}

  static auto read_timer(void* session) -> int {
    auto* self = static_cast<MbedTlsSecureDatagramSession*>(session);
    return std::exchange(self->retransmit_due_, false) ? library_timer_expired
                                                       : library_timer_running;
  }

  static auto verify_peer(void* session, mbedtls_x509_crt* certificate,
                          int depth, std::uint32_t* flags) -> int {
    auto* self = static_cast<MbedTlsSecureDatagramSession*>(session);
    const bool sole_p256 =
        depth == 0 && certificate->next == nullptr && is_p256(certificate->pk);
    const bool matches = sole_p256 && self->pinned(*certificate);
    self->pin_rejected_ = sole_p256 && !matches;
    *flags = matches ? 0 : MBEDTLS_X509_BADCERT_CN_MISMATCH;
    return 0;
  }

  static auto is_p256(const mbedtls_pk_context& key) noexcept -> bool {
    return mbedtls_pk_get_key_type(&key) ==
               PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1) &&
           mbedtls_pk_get_bitlen(&key) == key_bits;
  }

  auto pinned(const mbedtls_x509_crt& certificate) const noexcept -> bool {
    return certificate.raw.len <= profile_.max_certificate_size &&
           digest_of(certificate) == peer_digest_;
  }

  auto backed_off(Instant interval) const noexcept -> Instant {
    return interval > profile_.retransmit_max / retransmit_backoff_factor
               ? profile_.retransmit_max
               : interval * retransmit_backoff_factor;
  }

  void arm(Instant now, Instant interval) noexcept {
    retransmit_interval_ = interval;
    retransmit_deadline_ = timing::saturating_add(now, interval);
  }

  [[nodiscard]] auto drive(Instant now) -> Expected<void, SecureDatagramError> {
    if (state_ == SecureDatagramState::handshaking) {
      emitted_ = false;
      const int result = mbedtls_ssl_handshake(engine_->ssl.get());
      if (emitted_) arm(now, profile_.retransmit_first);
      if (result == MBEDTLS_ERR_SSL_WANT_READ) return {};
      if (result != 0) {
        if (!emitted_ && result != MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE)
          static_cast<void>(mbedtls_ssl_send_alert_message(
              engine_->ssl.get(), MBEDTLS_SSL_ALERT_LEVEL_FATAL,
              MBEDTLS_SSL_ALERT_MSG_HANDSHAKE_FAILURE));
        return fail_with(handshake_error(result));
      }
      if (!agreed()) {
        static_cast<void>(mbedtls_ssl_close_notify(engine_->ssl.get()));
        return fail_with(SecureDatagramError::handshake_failed);
      }
      state_ = SecureDatagramState::established;
      retransmit_deadline_.reset();
    }
    return read_records();
  }

  auto handshake_error(int result) const noexcept -> SecureDatagramError {
    if (pin_rejected_) return SecureDatagramError::peer_not_pinned;
    if (result == MBEDTLS_ERR_SSL_ALLOC_FAILED ||
        result == MBEDTLS_ERR_SSL_INTERNAL_ERROR)
      return SecureDatagramError::internal;
    return SecureDatagramError::handshake_failed;
  }

  [[nodiscard]] auto agreed() -> bool {
    auto* ssl = engine_->ssl.get();
    const char* protocol = mbedtls_ssl_get_alpn_protocol(ssl);
    const int payload = mbedtls_ssl_get_max_out_record_payload(ssl);
    if (mbedtls_ssl_get_version_number(ssl) != MBEDTLS_SSL_VERSION_TLS1_2 ||
        mbedtls_ssl_get_ciphersuite_id_from_ssl(ssl) != cipher_suites.front() ||
        !secrets_kept_ || !server_hello_ ||
        server_hello_->random() != server_random_ ||
        !server_hello_->extended_master_secret() || protocol == nullptr ||
        profile_.alpn != protocol || payload <= 0)
      return false;
    max_record_size_ = static_cast<std::size_t>(payload);
    return read_buffer_.try_resize(profile_.mtu).has_value();
  }

  [[nodiscard]] auto read_records() -> Expected<void, SecureDatagramError> {
    while (true) {
      const int read = mbedtls_ssl_read(engine_->ssl.get(),
                                        writable_octets(read_buffer_.span()),
                                        read_buffer_.size());
      if (read == MBEDTLS_ERR_SSL_WANT_READ) return {};
      if (read == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
        state_ = SecureDatagramState::closed;
        release();
        return {};
      }
      if (read <= 0)
        return fail_with(read == MBEDTLS_ERR_SSL_ALLOC_FAILED ||
                                 read == MBEDTLS_ERR_SSL_INTERNAL_ERROR
                             ? SecureDatagramError::internal
                             : SecureDatagramError::peer_violation);
      if (received_records_ >= profile_.record_limit)
        return fail_with(SecureDatagramError::record_limit);
      ++received_records_;
      auto record = SecretBytes::from_bytes(
          read_buffer_.span().first(static_cast<std::size_t>(read)));
      if (!record) return fail_with(SecureDatagramError::internal);
      try {
        inbound_.emplace_back(std::move(record).value());
      } catch (...) {
        return fail_with(SecureDatagramError::internal);
      }
    }
  }

  auto running() const noexcept -> bool {
    return state_ == SecureDatagramState::handshaking ||
           state_ == SecureDatagramState::established;
  }

  auto fail_with(SecureDatagramError error) -> Unexpected<SecureDatagramError> {
    state_ = SecureDatagramState::failed;
    failure_ = error;
    inbound_.clear();
    release();
    return unexpected(error);
  }

  void release() noexcept {
    engine_.reset();
    read_buffer_ = SecretBytes{};
    master_secret_.clear();
    retransmit_deadline_.reset();
    max_record_size_ = 0;
  }

  SecureDatagramProfile profile_;
  std::array<const char*, 2> protocols_;
  std::unique_ptr<Engine> engine_;
  Digest digest_{};
  Digest peer_digest_{};
  SecureDatagramState state_{SecureDatagramState::idle};
  SecureDatagramError failure_{SecureDatagramError::internal};
  std::span<const std::byte> received_;
  std::deque<std::vector<std::byte>> outbound_;
  std::deque<SecretBytes> inbound_;
  SecretBytes read_buffer_;
  SecretArray<master_secret_size> master_secret_;
  ServerHello::Random client_random_{};
  ServerHello::Random server_random_{};
  std::optional<ServerHello> server_hello_;
  std::optional<Instant> retransmit_deadline_;
  Instant retransmit_interval_{};
  Instant handshake_deadline_{};
  std::uint64_t sent_records_{0};
  std::uint64_t received_records_{0};
  std::size_t max_record_size_{0};
  bool secrets_kept_{false};
  bool emitted_{false};
  bool retransmit_due_{false};
  bool pin_rejected_{false};
};

auto MbedTlsSecureDatagramProvider::open(const SecureDatagramProfile& profile)
    -> Expected<std::unique_ptr<SecureDatagramSession>, SecureDatagramError> {
  return MbedTlsSecureDatagramSession::create(profile);
}

}  // namespace libchiaking::platform::mbedtls
