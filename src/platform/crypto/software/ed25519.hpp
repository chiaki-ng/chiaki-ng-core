/// @file
/// @brief Declares Ed25519, the RFC 8032 signatures built on Monocypher's
/// curve arithmetic and SHA-512.
#pragma once

#include "src/platform/crypto/software/sha512.hpp"

#include <libchiaking/detail/expected.hpp>
#include <libchiaking/detail/secret_array.hpp>
#include <libchiaking/platform/crypto/error.hpp>
#include <libchiaking/platform/crypto/provider.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>

namespace libchiaking::platform::software {

/// @brief The secret half of an Ed25519 key, expanded from its seed.
///
/// The secrets are wiped when the object is destroyed.
class Ed25519 {
 public:
  /// @brief Derives a public key. See CryptoProvider::ed25519_public_key.
  /// @param seed Exactly ed25519_seed_size bytes.
  /// @param public_key Destination of exactly ed25519_public_key_size bytes.
  /// @return Nothing on success.
  /// @retval CryptoError::invalid_argument A span has the wrong size.
  [[nodiscard]] static auto public_key(std::span<const std::byte> seed,
                                       std::span<std::byte> public_key)
      -> Expected<void, CryptoError>;
  /// @brief Signs a message. See CryptoProvider::ed25519_sign.
  /// @param seed Exactly ed25519_seed_size bytes.
  /// @param message Message to sign, of any length.
  /// @param signature Destination of exactly ed25519_signature_size bytes.
  /// @return Nothing on success.
  /// @retval CryptoError::invalid_argument A span has the wrong size.
  [[nodiscard]] static auto sign(std::span<const std::byte> seed,
                                 std::span<const std::byte> message,
                                 std::span<std::byte> signature)
      -> Expected<void, CryptoError>;
  /// @brief Checks a signature. See CryptoProvider::ed25519_verify.
  /// @param public_key Exactly ed25519_public_key_size bytes.
  /// @param message Message the signature should cover.
  /// @param signature Exactly ed25519_signature_size bytes.
  /// @return Whether the signature is valid.
  /// @retval CryptoError::invalid_argument A span has the wrong size.
  [[nodiscard]] static auto verify(std::span<const std::byte> public_key,
                                   std::span<const std::byte> message,
                                   std::span<const std::byte> signature)
      -> Expected<bool, CryptoError>;

 private:
  /// @brief Size in bytes of a scalar and of an encoded point.
  static constexpr std::size_t half_size = 32;
  /// @brief A scalar that is wiped when destroyed.
  using Scalar = SecretArray<half_size>;
  /// @brief An encoded curve point.
  using Point = std::array<std::byte, half_size>;

  /// @brief Expands a seed.
  /// @param seed The seed.
  explicit Ed25519(std::span<const std::byte, ed25519_seed_size> seed) noexcept;

  /// @brief Multiplies the base point by a scalar.
  /// @param scalar The scalar.
  /// @return The encoded product.
  static auto base_multiply(const Scalar& scalar) noexcept -> Point;
  /// @brief Hashes several pieces to a scalar.
  /// @param pieces The input, in order.
  /// @return SHA-512 of the input, reduced by the group order.
  static auto hash_to_scalar(
      std::initializer_list<std::span<const std::byte>> pieces) noexcept
      -> Scalar;
  /// @brief Views bytes as Monocypher takes them.
  /// @param bytes The bytes.
  /// @return The same memory.
  static auto octets(std::span<const std::byte> bytes) noexcept
      -> const std::uint8_t*;
  /// @brief Views writable bytes as Monocypher takes them.
  /// @param bytes The bytes.
  /// @return The same memory.
  static auto writable_octets(std::span<std::byte> bytes) noexcept
      -> std::uint8_t*;

  /// @brief SHA-512 of the seed; the second half keys the nonces.
  Sha512::Digest expanded_;
  /// @brief The clamped secret scalar.
  Scalar scalar_;
  /// @brief The public key.
  Point public_key_;
};

}  // namespace libchiaking::platform::software
