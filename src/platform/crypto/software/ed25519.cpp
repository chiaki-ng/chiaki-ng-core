#include "src/platform/crypto/software/ed25519.hpp"

#include <monocypher/monocypher.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>

namespace libchiaking::platform::software {

namespace monocypher = MONOCYPHER_CPP_NAMESPACE;

Ed25519::Ed25519(std::span<const std::byte, ed25519_seed_size> seed) noexcept
    : expanded_(Sha512::digest({seed})) {
  monocypher::crypto_eddsa_trim_scalar(writable_octets(scalar_.span()),
                                       octets(expanded_.span()));
  public_key_ = base_multiply(scalar_);
}

auto Ed25519::public_key(std::span<const std::byte> seed,
                         std::span<std::byte> public_key)
    -> Expected<void, CryptoError> {
  if (seed.size() != ed25519_seed_size ||
      public_key.size() != ed25519_public_key_size)
    return unexpected(CryptoError::invalid_argument);
  const Ed25519 key{seed.first<ed25519_seed_size>()};
  std::ranges::copy(key.public_key_, public_key.begin());
  return {};
}

auto Ed25519::sign(std::span<const std::byte> seed,
                   std::span<const std::byte> message,
                   std::span<std::byte> signature)
    -> Expected<void, CryptoError> {
  if (seed.size() != ed25519_seed_size ||
      signature.size() != ed25519_signature_size)
    return unexpected(CryptoError::invalid_argument);
  const Ed25519 key{seed.first<ed25519_seed_size>()};
  const auto nonce =
      hash_to_scalar({key.expanded_.span().subspan(half_size), message});
  const auto commitment = base_multiply(nonce);
  const auto challenge = hash_to_scalar({commitment, key.public_key_, message});
  Scalar response;
  monocypher::crypto_eddsa_mul_add(
      writable_octets(response.span()), octets(challenge.span()),
      octets(key.scalar_.span()), octets(nonce.span()));
  std::ranges::copy(commitment, signature.begin());
  std::ranges::copy(response, signature.subspan(half_size).begin());
  return {};
}

auto Ed25519::verify(std::span<const std::byte> public_key,
                     std::span<const std::byte> message,
                     std::span<const std::byte> signature)
    -> Expected<bool, CryptoError> {
  if (public_key.size() != ed25519_public_key_size ||
      signature.size() != ed25519_signature_size)
    return unexpected(CryptoError::invalid_argument);
  const auto challenge =
      hash_to_scalar({signature.first(half_size), public_key, message});
  return monocypher::crypto_eddsa_check_equation(octets(signature),
                                                 octets(public_key),
                                                 octets(challenge.span())) == 0;
}

auto Ed25519::base_multiply(const Scalar& scalar) noexcept -> Point {
  Point point{};
  monocypher::crypto_eddsa_scalarbase(writable_octets(point),
                                      octets(scalar.span()));
  return point;
}

auto Ed25519::hash_to_scalar(
    std::initializer_list<std::span<const std::byte>> pieces) noexcept
    -> Scalar {
  const auto digest = Sha512::digest(pieces);
  Scalar scalar;
  monocypher::crypto_eddsa_reduce(writable_octets(scalar.span()),
                                  octets(digest.span()));
  return scalar;
}

auto Ed25519::octets(std::span<const std::byte> bytes) noexcept
    -> const std::uint8_t* {
  return reinterpret_cast<const std::uint8_t*>(bytes.data());
}

auto Ed25519::writable_octets(std::span<std::byte> bytes) noexcept
    -> std::uint8_t* {
  return reinterpret_cast<std::uint8_t*>(bytes.data());
}

}  // namespace libchiaking::platform::software
