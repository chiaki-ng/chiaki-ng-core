#include "tests/unit/platform/crypto/openssl/rig.hpp"

#include <libchiaking/platform/crypto/openssl/provider.hpp>
#include <libchiaking/platform/runtime/random_provider.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace platform_crypto_test {
namespace {

namespace platform = libchiaking::platform;

class PortableCryptoAgreement : public OpenSslCryptoTest {
 protected:
  using Point = std::array<std::byte, platform::p256_point_size>;

  [[nodiscard]] auto random_bytes(std::size_t size) -> std::vector<std::byte> {
    std::vector<std::byte> bytes(size);
    EXPECT_TRUE(random.fill_bytes(bytes));
    return bytes;
  }

  static auto near_order(std::uint8_t below) -> std::vector<std::byte> {
    auto bytes = unhex(
        "ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551");
    bytes.back() = static_cast<std::byte>(0x51U - below);
    return bytes;
  }

  void expect_same_products(std::span<const std::byte> factor,
                            const Point& base) {
    Point expected{};
    Point actual{};
    ASSERT_TRUE(openssl.p256_base_multiply(factor, expected));
    ASSERT_TRUE(crypto.p256_base_multiply(factor, actual)) << hex(factor);
    EXPECT_EQ(actual, expected) << hex(factor);
    ASSERT_TRUE(openssl.p256_multiply(factor, base, expected));
    ASSERT_TRUE(crypto.p256_multiply(factor, base, actual));
    EXPECT_EQ(actual, expected) << hex(factor);
  }

  platform::openssl::OpenSslCryptoProvider openssl;
  platform::SystemSecureRandom random;
};

TEST_F(PortableCryptoAgreement, MatchesOpenSslOnRandomP256Points) {
  for (int round = 0; round < 300; ++round) {
    Point first{};
    Point second{};
    ASSERT_TRUE(openssl.p256_base_multiply(random_bytes(32), first));
    ASSERT_TRUE(openssl.p256_base_multiply(random_bytes(32), second));
    expect_same_products(random_bytes(32), first);
    Point expected{};
    Point actual{};
    ASSERT_TRUE(openssl.p256_add(first, second, expected));
    ASSERT_TRUE(crypto.p256_add(first, second, actual));
    EXPECT_EQ(actual, expected);
    ASSERT_TRUE(openssl.p256_add(first, first, expected));
    ASSERT_TRUE(crypto.p256_add(first, first, actual));
    EXPECT_EQ(actual, expected);
  }
}

TEST_F(PortableCryptoAgreement, MatchesOpenSslOnScalarsAtTheEdges) {
  Point base{};
  ASSERT_TRUE(openssl.p256_base_multiply(random_bytes(32), base));
  for (std::uint8_t value = 1; value <= 32; ++value) {
    expect_same_products(scalar(value), base);
    expect_same_products(near_order(value), base);
  }
  expect_same_products(std::vector<std::byte>(32, std::byte{0xff}), base);
}

TEST_F(PortableCryptoAgreement, MatchesThePublishedP256Multiple) {
  Point point{};
  ASSERT_TRUE(crypto.p256_base_multiply(
      unhex("000000000000000000000000000000000000000000000000018ebbb95eed0e13"),
      point));
  EXPECT_EQ(hex(point),
            "04339150844ec15234807fe862a86be77977dbfb3ae3d96f4c22795513aeaab82f"
            "b1c14ddfdc8ec1b2583f51e85a5eb3a155840f2034730e9b5ada38b674336a21");
}

TEST_F(PortableCryptoAgreement, MatchesTheOtherRfc7914Vectors) {
  std::array<std::byte, 64> output{};
  ASSERT_TRUE(
      crypto.scrypt({}, {}, platform::ScryptParameters{16, 1, 1}, output));
  EXPECT_EQ(hex(output),
            "77d6576238657b203b19ca42c18a0497f16b4844e3074ae8dfdffa3fede21442"
            "fcd0069ded0948f8326a753a0fc81f17e8d3e0fb2e0d3628cf35e20c38d18906");
  ASSERT_TRUE(crypto.scrypt(text_bytes("pleaseletmein"),
                            text_bytes("SodiumChloride"),
                            platform::ScryptParameters{16384, 8, 1}, output));
  EXPECT_EQ(hex(output),
            "7023bdcb3afd7348461c06cd81fd38ebfda8fbba904f8e3ea9b543f6545da1f2"
            "d5432955613f0fcf62d49705242a9af9e61e85dc0d651e40dfcf017b45575887");
}

TEST_F(PortableCryptoAgreement, MatchesOpenSslAtTheCostPairingUses) {
  std::array<std::byte, 80> expected{};
  std::array<std::byte, 80> actual{};
  constexpr platform::ScryptParameters pairing{32768, 8, 1};
  ASSERT_TRUE(openssl.scrypt(text_bytes("1234"), text_bytes("salt"), pairing,
                             expected));
  ASSERT_TRUE(
      crypto.scrypt(text_bytes("1234"), text_bytes("salt"), pairing, actual));
  EXPECT_EQ(actual, expected);
}

TEST_F(PortableCryptoAgreement, RefusesScryptBeyondItsMemoryLimit) {
  std::array<std::byte, 32> output{};
  const auto refused = crypto.scrypt(
      {}, {}, platform::ScryptParameters{1U << 20U, 8, 1}, output);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error(), platform::CryptoError::backend_failure);
}

TEST_F(PortableCryptoAgreement, MatchesOpenSslOnDigestsAndSignatures) {
  for (std::size_t size = 0; size < 400; ++size) {
    const auto message = random_bytes(size);
    const auto key = random_bytes(size % 200);
    const auto seed = random_bytes(platform::ed25519_seed_size);
    std::array<std::byte, 64> expected{};
    std::array<std::byte, 64> actual{};
    ASSERT_TRUE(openssl.sha512(message, expected));
    ASSERT_TRUE(crypto.sha512(message, actual));
    ASSERT_EQ(actual, expected) << "size " << size;
    ASSERT_TRUE(openssl.hmac_sha512(key, message, expected));
    ASSERT_TRUE(crypto.hmac_sha512(key, message, actual));
    ASSERT_EQ(actual, expected) << "size " << size;
    ASSERT_TRUE(openssl.ed25519_sign(seed, message, expected));
    ASSERT_TRUE(crypto.ed25519_sign(seed, message, actual));
    ASSERT_EQ(actual, expected) << "size " << size;
    std::array<std::byte, platform::ed25519_public_key_size> public_key{};
    ASSERT_TRUE(crypto.ed25519_public_key(seed, public_key));
    const auto accepted = crypto.ed25519_verify(public_key, message, expected);
    ASSERT_TRUE(accepted);
    EXPECT_TRUE(*accepted) << "size " << size;
    expected[size % expected.size()] ^= std::byte{1};
    const auto altered = crypto.ed25519_verify(public_key, message, expected);
    ASSERT_TRUE(altered);
    EXPECT_FALSE(*altered) << "size " << size;
  }
}

TEST_F(PortableCryptoAgreement, MatchesRfc8032SecondAndThirdVectors) {
  class Vector {
   public:
    std::string_view seed;
    std::string_view message;
    std::string_view signature;
  };
  constexpr std::array vectors{
      Vector{
          "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
          "72",
          "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
          "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"},
      Vector{
          "c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
          "af82",
          "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
          "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a"}};
  for (const auto& vector : vectors) {
    std::array<std::byte, platform::ed25519_signature_size> signature{};
    ASSERT_TRUE(crypto.ed25519_sign(unhex(vector.seed), unhex(vector.message),
                                    signature));
    EXPECT_EQ(hex(signature), vector.signature);
  }
}

}  // namespace
}  // namespace platform_crypto_test
