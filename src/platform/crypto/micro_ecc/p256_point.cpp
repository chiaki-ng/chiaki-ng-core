#include "src/platform/crypto/micro_ecc/p256_point.hpp"

#include <libchiaking/detail/secure_zero.hpp>

#include <microecc/uECC.h>
#include <microecc/uECC_vli.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

namespace libchiaking::platform::micro_ecc {

static_assert(std::is_same_v<uECC_word_t, std::uint64_t>,
              "P256Point keeps micro-ecc's native 64-bit words");

auto P256Point::decode(std::span<const std::byte> encoded)
    -> Expected<P256Point, CryptoError> {
  if (encoded.size() != p256_point_size ||
      std::to_integer<std::uint8_t>(encoded.front()) != sec1_uncompressed_tag)
    return unexpected(CryptoError::invalid_argument);
  const auto* bytes = reinterpret_cast<const std::uint8_t*>(encoded.data()) + 1;
  Coordinates coordinates{};
  uECC_vli_bytesToNative(coordinates.data(), bytes, p256_scalar_size);
  uECC_vli_bytesToNative(coordinates.data() + words, bytes + p256_scalar_size,
                         p256_scalar_size);
  if (uECC_valid_point(coordinates.data(), uECC_secp256r1()) != 1)
    return unexpected(CryptoError::invalid_argument);
  return P256Point{coordinates};
}

auto P256Point::generator() noexcept -> P256Point {
  Coordinates coordinates{};
  std::ranges::copy(
      std::span{uECC_curve_G(uECC_secp256r1()), coordinates.size()},
      coordinates.begin());
  return P256Point{coordinates};
}

P256Point::~P256Point() {
  memory::secure_zero(std::as_writable_bytes(std::span{coordinates_}));
}

auto P256Point::multiplied_by(std::span<const std::byte> scalar) const
    -> Expected<P256Point, CryptoError> {
  if (scalar.size() != p256_scalar_size)
    return unexpected(CryptoError::invalid_argument);
  auto factor = reduced(scalar.first<p256_scalar_size>());
  if (uECC_vli_isZero(factor.data(), words) != 0)
    return unexpected(CryptoError::invalid_argument);
  Coordinates product{};
  uECC_point_mult(product.data(), coordinates_.data(), factor.data(),
                  uECC_secp256r1());
  auto multiplied = uECC_valid_point(product.data(), uECC_secp256r1()) == 1
                        ? Expected<P256Point, CryptoError>{P256Point{product}}
                        : doubled_and_added(factor);
  memory::secure_zero(std::as_writable_bytes(std::span{factor}));
  return multiplied;
}

auto P256Point::doubled_and_added(const Element& factor) const
    -> Expected<P256Point, CryptoError> {
  Expected<P256Point, CryptoError> product{*this};
  for (auto bit =
           static_cast<bitcount_t>(uECC_vli_numBits(factor.data(), words) - 1);
       bit > 0 && product; --bit) {
    product = product->plus(*product);
    if (product &&
        uECC_vli_testBit(factor.data(), static_cast<bitcount_t>(bit - 1)) != 0)
      product = product->plus(*this);
  }
  return product;
}

auto P256Point::plus(const P256Point& other) const
    -> Expected<P256Point, CryptoError> {
  const auto* prime = uECC_curve_p(uECC_secp256r1());
  const auto* x = coordinates_.data();
  const auto* y = x + words;
  const auto* other_x = other.coordinates_.data();
  if (uECC_vli_equal(x, other_x, words) != 0 &&
      uECC_vli_equal(y, other_x + words, words) == 0)
    return unexpected(CryptoError::invalid_argument);
  const auto slope = slope_to(other);
  Coordinates sum{};
  auto* sum_x = sum.data();
  auto* sum_y = sum_x + words;
  uECC_vli_modSquare_fast(sum_x, slope.data(), uECC_secp256r1());
  uECC_vli_modSub(sum_x, sum_x, x, prime, words);
  uECC_vli_modSub(sum_x, sum_x, other_x, prime, words);
  uECC_vli_modSub(sum_y, x, sum_x, prime, words);
  uECC_vli_modMult_fast(sum_y, sum_y, slope.data(), uECC_secp256r1());
  uECC_vli_modSub(sum_y, sum_y, y, prime, words);
  return P256Point{sum};
}

auto P256Point::encode(std::span<std::byte> output) const
    -> Expected<void, CryptoError> {
  if (output.size() != p256_point_size)
    return unexpected(CryptoError::invalid_argument);
  output.front() = std::byte{sec1_uncompressed_tag};
  auto* bytes = reinterpret_cast<std::uint8_t*>(output.data()) + 1;
  uECC_vli_nativeToBytes(bytes, p256_scalar_size, coordinates_.data());
  uECC_vli_nativeToBytes(bytes + p256_scalar_size, p256_scalar_size,
                         coordinates_.data() + words);
  return {};
}

auto P256Point::reduced(
    std::span<const std::byte, p256_scalar_size> scalar) noexcept -> Element {
  Element value{};
  Element lowered{};
  uECC_vli_bytesToNative(value.data(),
                         reinterpret_cast<const std::uint8_t*>(scalar.data()),
                         p256_scalar_size);
  const std::uint64_t below_order = uECC_vli_sub(
      lowered.data(), value.data(), uECC_curve_n(uECC_secp256r1()), words);
  const std::uint64_t keep = std::uint64_t{0} - below_order;
  std::ranges::transform(value, lowered, value.begin(),
                         [keep](std::uint64_t original, std::uint64_t less) {
                           return (original & keep) | (less & ~keep);
                         });
  memory::secure_zero(std::as_writable_bytes(std::span{lowered}));
  return value;
}

auto P256Point::slope_to(const P256Point& other) const noexcept -> Element {
  const auto* prime = uECC_curve_p(uECC_secp256r1());
  const auto* x = coordinates_.data();
  const auto* y = x + words;
  const auto* other_x = other.coordinates_.data();
  Element rise{};
  Element run{};
  if (uECC_vli_equal(x, other_x, words) != 0) {
    constexpr Element one{1};
    Element square{};
    uECC_vli_modSquare_fast(square.data(), x, uECC_secp256r1());
    uECC_vli_modSub(square.data(), square.data(), one.data(), prime, words);
    uECC_vli_modAdd(rise.data(), square.data(), square.data(), prime, words);
    uECC_vli_modAdd(rise.data(), rise.data(), square.data(), prime, words);
    uECC_vli_modAdd(run.data(), y, y, prime, words);
  } else {
    uECC_vli_modSub(rise.data(), other_x + words, y, prime, words);
    uECC_vli_modSub(run.data(), other_x, x, prime, words);
  }
  uECC_vli_modInv(run.data(), run.data(), prime, words);
  uECC_vli_modMult_fast(rise.data(), rise.data(), run.data(), uECC_secp256r1());
  return rise;
}

}  // namespace libchiaking::platform::micro_ecc
