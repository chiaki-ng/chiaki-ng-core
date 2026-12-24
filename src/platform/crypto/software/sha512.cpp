#include "src/platform/crypto/software/sha512.hpp"

#include "src/core/utils/bytes/endian.hpp"

#include <libchiaking/detail/secure_zero.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>

namespace libchiaking::platform::software {

Sha512::~Sha512() {
  memory::secure_zero(std::as_writable_bytes(std::span{state_}));
}

auto Sha512::digest(
    std::initializer_list<std::span<const std::byte>> pieces) noexcept
    -> Digest {
  Sha512 hash;
  for (const auto piece : pieces) hash.update(piece);
  return hash.finish();
}

auto Sha512::hmac(std::span<const std::byte> key,
                  std::span<const std::byte> input) noexcept -> Digest {
  constexpr std::byte inner_padding{0x36};
  constexpr std::byte outer_padding{0x5c};
  Block inner;
  if (key.size() > block_size)
    std::ranges::copy(digest({key}), inner.begin());
  else
    std::ranges::copy(key, inner.begin());
  Block outer = inner.clone();
  for (auto& value : inner) value ^= inner_padding;
  for (auto& value : outer) value ^= outer_padding;
  const auto message = digest({inner.span(), input});
  return digest({outer.span(), message.span()});
}

void Sha512::update(std::span<const std::byte> input) noexcept {
  total_ += input.size();
  while (!input.empty()) {
    const auto taken = std::min(input.size(), block_size - used_);
    std::ranges::copy(input.first(taken), pending_.begin() + used_);
    used_ += taken;
    input = input.subspan(taken);
    if (used_ == block_size) compress();
  }
}

auto Sha512::finish() noexcept -> Digest {
  constexpr std::size_t length_offset = block_size - sizeof(std::uint64_t);
  constexpr std::size_t wide_length_offset =
      block_size - 2 * sizeof(std::uint64_t);
  const auto bits = total_ * 8U;
  pending_[used_++] = std::byte{0x80};
  if (used_ > wide_length_offset) {
    std::ranges::fill(pending_.span().subspan(used_), std::byte{0});
    compress();
  }
  std::ranges::fill(pending_.span().subspan(used_), std::byte{0});
  bytes::store_be(pending_.span().subspan(length_offset), bits);
  compress();
  Digest result;
  for (std::size_t index = 0; index < state_.size(); ++index)
    bytes::store_be(result.span().subspan(index * sizeof(std::uint64_t)),
                    state_[index]);
  return result;
}

void Sha512::compress() noexcept {
  static constexpr std::array<std::uint64_t, 80> round_constants{
      0x428a2f98d728ae22U, 0x7137449123ef65cdU, 0xb5c0fbcfec4d3b2fU,
      0xe9b5dba58189dbbcU, 0x3956c25bf348b538U, 0x59f111f1b605d019U,
      0x923f82a4af194f9bU, 0xab1c5ed5da6d8118U, 0xd807aa98a3030242U,
      0x12835b0145706fbeU, 0x243185be4ee4b28cU, 0x550c7dc3d5ffb4e2U,
      0x72be5d74f27b896fU, 0x80deb1fe3b1696b1U, 0x9bdc06a725c71235U,
      0xc19bf174cf692694U, 0xe49b69c19ef14ad2U, 0xefbe4786384f25e3U,
      0x0fc19dc68b8cd5b5U, 0x240ca1cc77ac9c65U, 0x2de92c6f592b0275U,
      0x4a7484aa6ea6e483U, 0x5cb0a9dcbd41fbd4U, 0x76f988da831153b5U,
      0x983e5152ee66dfabU, 0xa831c66d2db43210U, 0xb00327c898fb213fU,
      0xbf597fc7beef0ee4U, 0xc6e00bf33da88fc2U, 0xd5a79147930aa725U,
      0x06ca6351e003826fU, 0x142929670a0e6e70U, 0x27b70a8546d22ffcU,
      0x2e1b21385c26c926U, 0x4d2c6dfc5ac42aedU, 0x53380d139d95b3dfU,
      0x650a73548baf63deU, 0x766a0abb3c77b2a8U, 0x81c2c92e47edaee6U,
      0x92722c851482353bU, 0xa2bfe8a14cf10364U, 0xa81a664bbc423001U,
      0xc24b8b70d0f89791U, 0xc76c51a30654be30U, 0xd192e819d6ef5218U,
      0xd69906245565a910U, 0xf40e35855771202aU, 0x106aa07032bbd1b8U,
      0x19a4c116b8d2d0c8U, 0x1e376c085141ab53U, 0x2748774cdf8eeb99U,
      0x34b0bcb5e19b48a8U, 0x391c0cb3c5c95a63U, 0x4ed8aa4ae3418acbU,
      0x5b9cca4f7763e373U, 0x682e6ff3d6b2b8a3U, 0x748f82ee5defb2fcU,
      0x78a5636f43172f60U, 0x84c87814a1f0ab72U, 0x8cc702081a6439ecU,
      0x90befffa23631e28U, 0xa4506cebde82bde9U, 0xbef9a3f7b2c67915U,
      0xc67178f2e372532bU, 0xca273eceea26619cU, 0xd186b8c721c0c207U,
      0xeada7dd6cde0eb1eU, 0xf57d4f7fee6ed178U, 0x06f067aa72176fbaU,
      0x0a637dc5a2c898a6U, 0x113f9804bef90daeU, 0x1b710b35131c471bU,
      0x28db77f523047d84U, 0x32caab7b40c72493U, 0x3c9ebe0a15c9bebcU,
      0x431d67c49c100d4cU, 0x4cc5d4becb3e42b6U, 0x597f299cfc657e2aU,
      0x5fcb6fab3ad6faecU, 0x6c44198c4a475817U,
  };
  std::array<std::uint64_t, round_constants.size()> schedule{};
  for (std::size_t index = 0; index < 16; ++index)
    schedule[index] = bytes::load_be<std::uint64_t>(
        pending_.span().subspan(index * sizeof(std::uint64_t)));
  for (std::size_t index = 16; index < schedule.size(); ++index) {
    const auto early = schedule[index - 15];
    const auto late = schedule[index - 2];
    schedule[index] =
        schedule[index - 16] + schedule[index - 7] +
        (std::rotr(early, 1) ^ std::rotr(early, 8) ^ (early >> 7U)) +
        (std::rotr(late, 19) ^ std::rotr(late, 61) ^ (late >> 6U));
  }
  auto [a, b, c, d, e, f, g, h] = state_;
  for (std::size_t index = 0; index < schedule.size(); ++index) {
    const auto first =
        h + (std::rotr(e, 14) ^ std::rotr(e, 18) ^ std::rotr(e, 41)) +
        ((e & f) ^ (~e & g)) + round_constants[index] + schedule[index];
    const auto second =
        (std::rotr(a, 28) ^ std::rotr(a, 34) ^ std::rotr(a, 39)) +
        ((a & b) ^ (a & c) ^ (b & c));
    h = g;
    g = f;
    f = e;
    e = d + first;
    d = c;
    c = b;
    b = a;
    a = first + second;
  }
  const std::array<std::uint64_t, 8> mixed{a, b, c, d, e, f, g, h};
  std::ranges::transform(state_, mixed, state_.begin(), std::plus{});
  memory::secure_zero(std::as_writable_bytes(std::span{schedule}));
  used_ = 0;
}

}  // namespace libchiaking::platform::software
