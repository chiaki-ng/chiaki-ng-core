#include "tests/support/crypto/portable_crypto.hpp"

#include "src/platform/crypto/micro_ecc/p256_point.hpp"
#include "src/platform/crypto/software/ed25519.hpp"
#include "src/platform/crypto/software/scrypt.hpp"
#include "src/platform/crypto/software/sha512.hpp"

#include <algorithm>

namespace test_support {

namespace micro_ecc = libchiaking::platform::micro_ecc;
namespace software = libchiaking::platform::software;
using libchiaking::Expected;
using libchiaking::platform::CryptoError;
using libchiaking::platform::hmac_sha512_digest_size;
using libchiaking::platform::ScryptParameters;
using libchiaking::platform::sha512_digest_size;

auto PortableCrypto::sha512(std::span<const std::byte> input,
                            std::span<std::byte> digest)
    -> Expected<void, CryptoError> {
  if (digest.size() != sha512_digest_size)
    return libchiaking::unexpected(CryptoError::invalid_argument);
  std::ranges::copy(software::Sha512::digest({input}), digest.begin());
  return {};
}

auto PortableCrypto::hmac_sha512(std::span<const std::byte> key,
                                 std::span<const std::byte> input,
                                 std::span<std::byte> digest)
    -> Expected<void, CryptoError> {
  if (digest.size() != hmac_sha512_digest_size)
    return libchiaking::unexpected(CryptoError::invalid_argument);
  std::ranges::copy(software::Sha512::hmac(key, input), digest.begin());
  return {};
}

auto PortableCrypto::scrypt(std::span<const std::byte> password,
                            std::span<const std::byte> salt,
                            ScryptParameters parameters,
                            std::span<std::byte> output)
    -> Expected<void, CryptoError> {
  return software::Scrypt::derive(*this, password, salt, parameters, output);
}

auto PortableCrypto::ed25519_public_key(std::span<const std::byte> seed,
                                        std::span<std::byte> public_key)
    -> Expected<void, CryptoError> {
  return software::Ed25519::public_key(seed, public_key);
}

auto PortableCrypto::ed25519_sign(std::span<const std::byte> seed,
                                  std::span<const std::byte> message,
                                  std::span<std::byte> signature)
    -> Expected<void, CryptoError> {
  return software::Ed25519::sign(seed, message, signature);
}

auto PortableCrypto::ed25519_verify(std::span<const std::byte> public_key,
                                    std::span<const std::byte> message,
                                    std::span<const std::byte> signature)
    -> Expected<bool, CryptoError> {
  return software::Ed25519::verify(public_key, message, signature);
}

auto PortableCrypto::p256_base_multiply(std::span<const std::byte> scalar,
                                        std::span<std::byte> point)
    -> Expected<void, CryptoError> {
  const auto product = micro_ecc::P256Point::generator().multiplied_by(scalar);
  if (!product) return libchiaking::unexpected(product.error());
  return product->encode(point);
}

auto PortableCrypto::p256_multiply(std::span<const std::byte> scalar,
                                   std::span<const std::byte> point,
                                   std::span<std::byte> product)
    -> Expected<void, CryptoError> {
  const auto base = micro_ecc::P256Point::decode(point);
  if (!base) return libchiaking::unexpected(base.error());
  const auto multiplied = base->multiplied_by(scalar);
  if (!multiplied) return libchiaking::unexpected(multiplied.error());
  return multiplied->encode(product);
}

auto PortableCrypto::p256_add(std::span<const std::byte> left,
                              std::span<const std::byte> right,
                              std::span<std::byte> sum)
    -> Expected<void, CryptoError> {
  const auto first = micro_ecc::P256Point::decode(left);
  if (!first) return libchiaking::unexpected(first.error());
  const auto second = micro_ecc::P256Point::decode(right);
  if (!second) return libchiaking::unexpected(second.error());
  const auto added = first->plus(*second);
  if (!added) return libchiaking::unexpected(added.error());
  return added->encode(sum);
}

}  // namespace test_support
