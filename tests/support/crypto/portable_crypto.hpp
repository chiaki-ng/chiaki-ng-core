#pragma once

#include <libchiaking/platform/crypto/openssl/provider.hpp>
#include <libchiaking/platform/crypto/provider.hpp>

#include <cstddef>
#include <span>

namespace test_support {

class PortableCrypto final : public libchiaking::platform::CryptoProvider {
 public:
  template <class Value, class Error>
  using Expected = libchiaking::Expected<Value, Error>;
  using CryptoError = libchiaking::platform::CryptoError;
  using ScryptParameters = libchiaking::platform::ScryptParameters;

  [[nodiscard]] auto sha256(std::span<const std::byte> input,
                            std::span<std::byte> digest)
      -> Expected<void, CryptoError> override {
    return openssl_.sha256(input, digest);
  }
  [[nodiscard]] auto hmac_sha256(std::span<const std::byte> key,
                                 std::span<const std::byte> input,
                                 std::span<std::byte> digest)
      -> Expected<void, CryptoError> override {
    static constexpr std::byte no_key{};
    return openssl_.hmac_sha256(key.empty() ? std::span{&no_key, 0} : key,
                                input, digest);
  }
  [[nodiscard]] auto hmac_sha1(std::span<const std::byte> key,
                               std::span<const std::byte> input,
                               std::span<std::byte> digest)
      -> Expected<void, CryptoError> override {
    return openssl_.hmac_sha1(key, input, digest);
  }
  [[nodiscard]] auto aes128_encrypt_block(std::span<const std::byte> key,
                                          std::span<const std::byte> block,
                                          std::span<std::byte> output)
      -> Expected<void, CryptoError> override {
    return openssl_.aes128_encrypt_block(key, block, output);
  }
  [[nodiscard]] auto aes128_gmac(std::span<const std::byte> key,
                                 std::span<const std::byte> iv,
                                 std::span<const std::byte> aad,
                                 std::span<std::byte> tag)
      -> Expected<void, CryptoError> override {
    return openssl_.aes128_gmac(key, iv, aad, tag);
  }
  [[nodiscard]] auto sha512(std::span<const std::byte> input,
                            std::span<std::byte> digest)
      -> Expected<void, CryptoError> override;
  [[nodiscard]] auto hmac_sha512(std::span<const std::byte> key,
                                 std::span<const std::byte> input,
                                 std::span<std::byte> digest)
      -> Expected<void, CryptoError> override;
  [[nodiscard]] auto scrypt(std::span<const std::byte> password,
                            std::span<const std::byte> salt,
                            ScryptParameters parameters,
                            std::span<std::byte> output)
      -> Expected<void, CryptoError> override;
  [[nodiscard]] auto ed25519_public_key(std::span<const std::byte> seed,
                                        std::span<std::byte> public_key)
      -> Expected<void, CryptoError> override;
  [[nodiscard]] auto ed25519_sign(std::span<const std::byte> seed,
                                  std::span<const std::byte> message,
                                  std::span<std::byte> signature)
      -> Expected<void, CryptoError> override;
  [[nodiscard]] auto ed25519_verify(std::span<const std::byte> public_key,
                                    std::span<const std::byte> message,
                                    std::span<const std::byte> signature)
      -> Expected<bool, CryptoError> override;
  [[nodiscard]] auto p256_base_multiply(std::span<const std::byte> scalar,
                                        std::span<std::byte> point)
      -> Expected<void, CryptoError> override;
  [[nodiscard]] auto p256_multiply(std::span<const std::byte> scalar,
                                   std::span<const std::byte> point,
                                   std::span<std::byte> product)
      -> Expected<void, CryptoError> override;
  [[nodiscard]] auto p256_add(std::span<const std::byte> left,
                              std::span<const std::byte> right,
                              std::span<std::byte> sum)
      -> Expected<void, CryptoError> override;

 private:
  libchiaking::platform::openssl::OpenSslCryptoProvider openssl_;
};

}  // namespace test_support
