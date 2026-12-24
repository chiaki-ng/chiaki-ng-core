#include "src/platform/crypto/software/scrypt.hpp"

#include "src/core/utils/bytes/endian.hpp"

#include <libchiaking/detail/secret_array.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <utility>

namespace libchiaking::platform::software {

Scrypt::Scrypt(std::size_t cost, std::size_t block_size)
    : cost_(cost),
      block_words_(2 * salsa_words * block_size),
      working_(block_words_),
      shuffled_(block_words_),
      remembered_(cost * block_words_) {}

auto Scrypt::derive(CryptoProvider& crypto, std::span<const std::byte> password,
                    std::span<const std::byte> salt,
                    ScryptParameters parameters, std::span<std::byte> output)
    -> Expected<void, CryptoError> {
  constexpr std::uint64_t bytes_per_block_size = 128;
  if (output.empty() || parameters.cost < 2 ||
      !std::has_single_bit(parameters.cost) || parameters.block_size == 0 ||
      parameters.parallelization == 0)
    return unexpected(CryptoError::invalid_argument);
  const auto block_bytes = bytes_per_block_size * parameters.block_size;
  if (parameters.cost > memory_limit / block_bytes ||
      parameters.parallelization > memory_limit / block_bytes - parameters.cost)
    return unexpected(CryptoError::backend_failure);
  try {
    Bytes blocks(static_cast<std::size_t>(block_bytes) *
                 parameters.parallelization);
    if (auto spread = stretch(crypto, password, salt, blocks); !spread)
      return spread;
    Scrypt mixer{static_cast<std::size_t>(parameters.cost),
                 parameters.block_size};
    for (std::size_t offset = 0; offset < blocks.size(); offset += block_bytes)
      mixer.mix(std::span{blocks}.subspan(offset, block_bytes));
    return stretch(crypto, password, blocks, output);
  } catch (...) {
    return unexpected(CryptoError::backend_failure);
  }
}

auto Scrypt::stretch(CryptoProvider& crypto,
                     std::span<const std::byte> password,
                     std::span<const std::byte> salt,
                     std::span<std::byte> output)
    -> Expected<void, CryptoError> {
  Bytes numbered(salt.begin(), salt.end());
  numbered.resize(salt.size() + sizeof(std::uint32_t));
  SecretArray<hmac_sha256_digest_size> digest;
  for (std::uint32_t index = 1; !output.empty(); ++index) {
    bytes::store_be(std::span{numbered}.last(sizeof(index)), index);
    if (auto hashed = crypto.hmac_sha256(password, numbered, digest.span());
        !hashed)
      return hashed;
    const auto taken = std::min(output.size(), digest.size());
    std::ranges::copy(digest.span().first(taken), output.begin());
    output = output.subspan(taken);
  }
  return {};
}

void Scrypt::salsa(std::span<std::uint32_t, salsa_words> block) noexcept {
  static constexpr int double_rounds = 4;
  static constexpr std::array<std::array<std::size_t, 4>, 8> quarters{
      {{0, 4, 8, 12},
       {5, 9, 13, 1},
       {10, 14, 2, 6},
       {15, 3, 7, 11},
       {0, 1, 2, 3},
       {5, 6, 7, 4},
       {10, 11, 8, 9},
       {15, 12, 13, 14}}};
  std::array<std::uint32_t, salsa_words> x{};
  std::ranges::copy(block, x.begin());
  for (int round = 0; round < double_rounds; ++round) {
    for (const auto& [a, b, c, d] : quarters) {
      x[b] ^= std::rotl(x[a] + x[d], 7);
      x[c] ^= std::rotl(x[b] + x[a], 9);
      x[d] ^= std::rotl(x[c] + x[b], 13);
      x[a] ^= std::rotl(x[d] + x[c], 18);
    }
  }
  std::ranges::transform(block, x, block.begin(), std::plus{});
}

void Scrypt::mix_block() noexcept {
  const auto half = block_words_ / 2;
  std::array<std::uint32_t, salsa_words> x{};
  std::ranges::copy(std::span{working_}.last(salsa_words), x.begin());
  for (std::size_t offset = 0; offset < block_words_; offset += salsa_words) {
    std::ranges::transform(x, std::span{working_}.subspan(offset, salsa_words),
                           x.begin(), std::bit_xor{});
    salsa(x);
    const bool odd = (offset / salsa_words) % 2 != 0;
    const auto target = (offset - (odd ? salsa_words : 0)) / 2;
    std::ranges::copy(
        x, std::span{shuffled_}.subspan(target + (odd ? half : 0)).begin());
  }
  std::swap(working_, shuffled_);
}

void Scrypt::mix(std::span<std::byte> block) noexcept {
  constexpr std::size_t word_size = sizeof(std::uint32_t);
  for (std::size_t index = 0; index < block_words_; ++index)
    working_[index] =
        bytes::load_le<std::uint32_t>(block.subspan(index * word_size));
  const std::span remembered{remembered_};
  for (std::size_t step = 0; step < cost_; ++step) {
    std::ranges::copy(working_,
                      remembered.subspan(step * block_words_).begin());
    mix_block();
  }
  for (std::size_t step = 0; step < cost_; ++step) {
    const std::size_t chosen =
        working_[block_words_ - salsa_words] & (cost_ - 1);
    std::ranges::transform(
        working_, remembered.subspan(chosen * block_words_, block_words_),
        working_.begin(), std::bit_xor{});
    mix_block();
  }
  for (std::size_t index = 0; index < block_words_; ++index)
    bytes::store_le(block.subspan(index * word_size), working_[index]);
}

}  // namespace libchiaking::platform::software
