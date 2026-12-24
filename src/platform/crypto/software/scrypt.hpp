/// @file
/// @brief Declares Scrypt, the RFC 7914 password stretching built on a
/// provider's HMAC-SHA-256.
#pragma once

#include <libchiaking/detail/expected.hpp>
#include <libchiaking/detail/wiping_allocator.hpp>
#include <libchiaking/platform/crypto/error.hpp>
#include <libchiaking/platform/crypto/provider.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace libchiaking::platform::software {

/// @brief One scrypt derivation and the memory it fills.
///
/// Everything it writes to memory is wiped when it is released.
class Scrypt {
 public:
  /// @brief Derives key material. See CryptoProvider::scrypt.
  ///
  /// @param crypto Supplies HMAC-SHA-256.
  /// @param password Secret to stretch.
  /// @param salt Salt for the derivation.
  /// @param parameters Work factors.
  /// @param output Destination for the derived bytes.
  /// @return Nothing on success.
  /// @retval CryptoError::invalid_argument @p output is empty or a work factor
  ///     is not acceptable.
  /// @retval CryptoError::backend_failure It would need more than 64 MiB, the
  ///     memory is not available, or HMAC failed.
  [[nodiscard]] static auto derive(CryptoProvider& crypto,
                                   std::span<const std::byte> password,
                                   std::span<const std::byte> salt,
                                   ScryptParameters parameters,
                                   std::span<std::byte> output)
      -> Expected<void, CryptoError>;

 private:
  /// @brief 32-bit words that are wiped when released.
  using Words =
      std::vector<std::uint32_t, memory::WipingAllocator<std::uint32_t>>;
  /// @brief Bytes that are wiped when released.
  using Bytes = std::vector<std::byte, memory::WipingAllocator<std::byte>>;

  /// @brief Words in one Salsa20 block.
  static constexpr std::size_t salsa_words = 16;
  /// @brief Most memory a derivation may take, in bytes.
  static constexpr std::uint64_t memory_limit = 64U * 1024U * 1024U;

  /// @brief Reserves the memory for one derivation.
  /// @param cost The cost N, a power of two.
  /// @param block_size The block size r.
  Scrypt(std::size_t cost, std::size_t block_size);

  /// @brief PBKDF2-HMAC-SHA-256 with one iteration.
  /// @param crypto Supplies HMAC-SHA-256.
  /// @param password The key.
  /// @param salt The salt.
  /// @param output Receives as many bytes as it holds.
  /// @return Nothing on success, or the provider's error.
  [[nodiscard]] static auto stretch(CryptoProvider& crypto,
                                    std::span<const std::byte> password,
                                    std::span<const std::byte> salt,
                                    std::span<std::byte> output)
      -> Expected<void, CryptoError>;
  /// @brief The Salsa20/8 core, in place.
  /// @param block The block to permute.
  static void salsa(std::span<std::uint32_t, salsa_words> block) noexcept;
  /// @brief Mixes the working block once.
  void mix_block() noexcept;
  /// @brief Runs the memory-hard mixing over one block of the derivation.
  /// @param block The block, replaced by the result.
  void mix(std::span<std::byte> block) noexcept;

  /// @brief The cost N.
  std::size_t cost_;
  /// @brief Words in one working block, 32 r.
  std::size_t block_words_;
  /// @brief The block being mixed.
  Words working_;
  /// @brief Where the next working block is built.
  Words shuffled_;
  /// @brief The N remembered blocks.
  Words remembered_;
};

}  // namespace libchiaking::platform::software
