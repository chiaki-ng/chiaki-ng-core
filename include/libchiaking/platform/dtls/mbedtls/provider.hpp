/// @file
/// @brief Declares the SecureDatagramProvider built on Mbed TLS.
#pragma once

#include <libchiaking/platform/dtls/provider.hpp>

namespace libchiaking::platform::mbedtls {

/// @brief SecureDatagramProvider that runs DTLS 1.2 with Mbed TLS.
///
/// It depends on Mbed TLS 4.0 or newer and speaks to
/// openssl::OpenSslSecureDatagramProvider in either role. Each session
/// generates its own self-signed P-256 certificate, accepts only the
/// ECDHE-ECDSA-AES128-GCM-SHA256 cipher suite on P-256, and authenticates the
/// peer solely by the pinned SHA-256 digest of its certificate. A handshake
/// without the extended master secret is refused. The provider itself holds no
/// state.
class MbedTlsSecureDatagramProvider final : public SecureDatagramProvider {
 public:
  /// @brief Opens an Mbed TLS-backed session. See
  /// SecureDatagramProvider::open.
  ///
  /// Blocks briefly while Mbed TLS generates the key and certificate; nothing
  /// is sent. Safe to call from several threads at once when Mbed TLS was
  /// built with threading support.
  ///
  /// @param profile Role, protocol name, sizes, timers and record limit.
  ///     Copied.
  /// @return An idle session owned by the caller.
  /// @retval SecureDatagramError::invalid_profile A profile field is out of
  ///     range, for example an empty protocol name, an MTU beyond 65535 or a
  ///     zero handshake deadline.
  /// @retval SecureDatagramError::unsupported Mbed TLS could not create a
  ///     P-256 signing key.
  /// @retval SecureDatagramError::internal Mbed TLS failed to set up the
  ///     context or the certificate.
  [[nodiscard]] auto open(const SecureDatagramProfile& profile)
      -> Expected<std::unique_ptr<SecureDatagramSession>,
                  SecureDatagramError> override;
};

}  // namespace libchiaking::platform::mbedtls
