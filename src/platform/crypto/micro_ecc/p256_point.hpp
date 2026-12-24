/// @file
/// @brief Declares P256Point, arithmetic on P-256 points with micro-ecc.
#pragma once

#include <libchiaking/detail/expected.hpp>
#include <libchiaking/platform/crypto/error.hpp>
#include <libchiaking/platform/crypto/provider.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace libchiaking::platform::micro_ecc {

/// @brief A point on P-256 other than the point at infinity.
///
/// The coordinates are wiped when the object is destroyed, because a product
/// may be as secret as the scalar that made it. Scalars go through micro-ecc's
/// regular ladder; adding points is not constant-time.
class P256Point {
 public:
  /// @brief Reads a point in uncompressed SEC1 form.
  /// @param encoded The encoding.
  /// @return The point.
  /// @retval CryptoError::invalid_argument The encoding has another size or
  ///     form, or names no point on the curve.
  [[nodiscard]] static auto decode(std::span<const std::byte> encoded)
      -> Expected<P256Point, CryptoError>;
  /// @brief The curve's generator.
  /// @return The point.
  [[nodiscard]] static auto generator() noexcept -> P256Point;

  /// @brief Wipes the coordinates.
  ~P256Point();
  /// @brief Copies the coordinates.
  P256Point(const P256Point&) noexcept = default;
  /// @brief Copies the coordinates.
  auto operator=(const P256Point&) noexcept -> P256Point& = default;

  /// @brief Multiplies the point by a scalar.
  /// @param scalar Big-endian scalar of exactly p256_scalar_size bytes,
  ///     reduced by the group order.
  /// @return The product.
  /// @retval CryptoError::invalid_argument The scalar has the wrong size, or
  ///     the product is the point at infinity.
  [[nodiscard]] auto multiplied_by(std::span<const std::byte> scalar) const
      -> Expected<P256Point, CryptoError>;
  /// @brief Adds another point.
  /// @param other The other point.
  /// @return The sum.
  /// @retval CryptoError::invalid_argument The sum is the point at infinity.
  [[nodiscard]] auto plus(const P256Point& other) const
      -> Expected<P256Point, CryptoError>;
  /// @brief Writes the point in uncompressed SEC1 form.
  /// @param output Destination of exactly p256_point_size bytes.
  /// @return Nothing on success.
  /// @retval CryptoError::invalid_argument @p output has the wrong size.
  [[nodiscard]] auto encode(std::span<std::byte> output) const
      -> Expected<void, CryptoError>;

 private:
  /// @brief 64-bit words in one coordinate.
  static constexpr std::size_t words = 4;
  /// @brief A field element or scalar, least significant word first.
  using Element = std::array<std::uint64_t, words>;
  /// @brief Both coordinates, X first, as micro-ecc keeps them.
  using Coordinates = std::array<std::uint64_t, 2 * words>;

  /// @brief Takes over coordinates already known to be on the curve.
  /// @param coordinates The coordinates.
  explicit P256Point(const Coordinates& coordinates) noexcept
      : coordinates_(coordinates) {}

  /// @brief Reads a scalar and reduces it by the group order without
  /// branching on it.
  /// @param scalar The big-endian scalar.
  /// @return The reduced scalar.
  static auto reduced(
      std::span<const std::byte, p256_scalar_size> scalar) noexcept -> Element;
  /// @brief Multiplies by doubling and adding.
  ///
  /// micro-ecc's ladder divides by zero for the scalars one and minus one,
  /// where it meets the point itself again. Only those reach this, so it may
  /// take time that depends on the scalar.
  /// @param factor The scalar, not zero and below the group order.
  /// @return The product.
  auto doubled_and_added(const Element& factor) const
      -> Expected<P256Point, CryptoError>;
  /// @brief The slope of the line through this point and another, or of the
  /// tangent when they are the same.
  /// @param other The other point, not this one's negation.
  /// @return The slope.
  auto slope_to(const P256Point& other) const noexcept -> Element;

  /// @brief X and Y.
  Coordinates coordinates_;
};

}  // namespace libchiaking::platform::micro_ecc
