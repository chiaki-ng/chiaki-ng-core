/// @file
/// @brief Declares Sha512, SHA-512 and HMAC-SHA-512 for platforms whose system
/// library has neither.
#pragma once

#include <libchiaking/detail/secret_array.hpp>
#include <libchiaking/platform/crypto/provider.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>

namespace libchiaking::platform::software {

/// @brief One SHA-512 computation, as FIPS 180-4 specifies it.
///
/// The working state is wiped when the object is destroyed.
class Sha512 {
 public:
  /// @brief A finished digest, wiped when destroyed.
  using Digest = SecretArray<sha512_digest_size>;

  /// @brief Starts an empty computation.
  Sha512() noexcept = default;
  /// @brief Wipes the state.
  ~Sha512();
  /// @brief Not copyable; the state may depend on a secret.
  Sha512(const Sha512&) = delete;
  /// @brief Not copy-assignable; the state may depend on a secret.
  auto operator=(const Sha512&) -> Sha512& = delete;

  /// @brief Hashes several pieces as if they were joined.
  ///
  /// @param pieces The input, in order.
  /// @return The digest.
  [[nodiscard]] static auto digest(
      std::initializer_list<std::span<const std::byte>> pieces) noexcept
      -> Digest;
  /// @brief Computes HMAC-SHA-512.
  ///
  /// @param key The key, of any length.
  /// @param input The message, of any length.
  /// @return The authentication code.
  [[nodiscard]] static auto hmac(std::span<const std::byte> key,
                                 std::span<const std::byte> input) noexcept
      -> Digest;

 private:
  /// @brief Size in bytes of the block the hash works on.
  static constexpr std::size_t block_size = 128;
  /// @brief One block.
  using Block = SecretArray<block_size>;

  /// @brief Adds input to the computation.
  /// @param input The bytes to hash.
  void update(std::span<const std::byte> input) noexcept;
  /// @brief Pads the input and reads the digest out.
  /// @return The digest.
  auto finish() noexcept -> Digest;
  /// @brief Runs the compression function over the pending block.
  void compress() noexcept;

  /// @brief The chaining value, starting from the standard's constants.
  std::array<std::uint64_t, 8> state_{0x6a09e667f3bcc908U, 0xbb67ae8584caa73bU,
                                      0x3c6ef372fe94f82bU, 0xa54ff53a5f1d36f1U,
                                      0x510e527fade682d1U, 0x9b05688c2b3e6c1fU,
                                      0x1f83d9abfb41bd6bU, 0x5be0cd19137e2179U};
  /// @brief Input that does not fill a block yet.
  Block pending_;
  /// @brief Bytes held in pending_.
  std::size_t used_{0};
  /// @brief Bytes hashed so far.
  std::uint64_t total_{0};
};

}  // namespace libchiaking::platform::software
