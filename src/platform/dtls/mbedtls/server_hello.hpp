/// @file
/// @brief Declares ServerHello, the part of a DTLS 1.2 server's answer that
/// Mbed TLS does not report: whether it agreed to the extended master secret.
#pragma once

#include "src/core/utils/bytes/byte_io.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace libchiaking::platform::mbedtls {

/// @brief A ServerHello found in a plaintext handshake datagram.
///
/// The bytes come from the network and are not authenticated when they are
/// read. A session trusts the result only after the handshake has finished
/// and random() matches the server random the finished handshake used.
class ServerHello {
 public:
  /// @brief The server random, which ties the message to one handshake.
  using Random = std::array<std::byte, 32>;

  /// @brief Looks for an unfragmented ServerHello among a datagram's records.
  ///
  /// @param datagram One datagram of a handshake, in either direction.
  /// @return The first ServerHello, or std::nullopt when there is none or it
  ///     is malformed.
  [[nodiscard]] static auto find(std::span<const std::byte> datagram)
      -> std::optional<ServerHello>;

  /// @brief The server random.
  /// @return The 32 bytes as sent.
  auto random() const noexcept -> const Random& { return random_; }
  /// @brief Whether the server agreed to the extended master secret.
  /// @return True when the message carries the RFC 7627 extension.
  auto extended_master_secret() const noexcept -> bool {
    return extended_master_secret_;
  }

 private:
  /// @brief Makes the value once a message has been read in full.
  /// @param random The server random.
  /// @param extended_master_secret Whether the extension was present.
  ServerHello(const Random& random, bool extended_master_secret) noexcept
      : random_(random), extended_master_secret_(extended_master_secret) {}

  /// @brief Reads one handshake record's payload.
  /// @param record The payload, starting at the handshake header.
  /// @return The ServerHello, or std::nullopt for any other message.
  static auto parse(std::span<const std::byte> record)
      -> std::optional<ServerHello>;
  /// @brief Walks the extension list for the extended master secret.
  /// @param reader Positioned after the compression method.
  /// @return Whether it is present, or std::nullopt when the list is
  ///     malformed.
  static auto offers_extended_master_secret(bytes::Reader& reader)
      -> std::optional<bool>;

  /// @brief The server random.
  Random random_;
  /// @brief Whether the extension was present.
  bool extended_master_secret_;
};

}  // namespace libchiaking::platform::mbedtls
