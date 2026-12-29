#include "src/core/net/protocol/remote_play/stream/cauchy_fec8.hpp"

#include "src/core/net/protocol/remote_play/stream/limits.hpp"

#include <galois.h>

#include <algorithm>
#include <array>
#include <span>
#include <utility>

namespace libchiaking::net::protocol::remote_play {

namespace {

/// @brief Logarithm and power tables for GF(2^8) with the polynomial 0x11d.
struct FieldTables {
  /// @brief Powers of the generator, doubled so sums of logarithms index it.
  std::array<std::uint8_t, 512> power{};
  /// @brief The logarithm of each nonzero element.
  std::array<int, 256> log{};
};

auto field_tables() noexcept -> const FieldTables& {
  static const FieldTables tables = [] {
    FieldTables built;
    unsigned value = 1;
    for (int exponent = 0; exponent < 255; ++exponent) {
      built.power[static_cast<std::size_t>(exponent)] =
          static_cast<std::uint8_t>(value);
      built.log[value] = exponent;
      value <<= 1U;
      if ((value & 0x100U) != 0) value ^= 0x11dU;
    }
    for (std::size_t exponent = 255; exponent < built.power.size(); ++exponent)
      built.power[exponent] = built.power[exponent - 255];
    return built;
  }();
  return tables;
}

auto multiply(std::uint8_t a, std::uint8_t b) noexcept -> std::uint8_t {
  if (a == 0 || b == 0) return 0;
  const auto& tables = field_tables();
  return tables.power[static_cast<std::size_t>(tables.log[a] + tables.log[b])];
}

auto inverse(std::uint8_t value) noexcept -> std::uint8_t {
  const auto& tables = field_tables();
  return tables.power[static_cast<std::size_t>(255 - tables.log[value])];
}

/// @brief Adds `factor` times `from` to `to`, element by element.
void add_scaled(std::span<std::uint8_t> to, std::span<const std::uint8_t> from,
                std::uint8_t factor) noexcept {
  if (factor == 0) return;
  for (std::size_t index = 0; index < to.size(); ++index)
    to[index] ^= multiply(factor, from[index]);
}

void add_region(std::span<std::byte> to, std::span<std::byte> from,
                std::uint8_t factor) noexcept {
  // gf-complete can require matching alignment modulo 16. Small regions
  // may also be shorter than the prefix before the first aligned byte.
  if constexpr (__STDCPP_DEFAULT_NEW_ALIGNMENT__ < 16) {
    if (reinterpret_cast<std::uintptr_t>(from.data()) % 16 != 0 ||
        reinterpret_cast<std::uintptr_t>(to.data()) % 16 != 0) {
      add_scaled({reinterpret_cast<std::uint8_t*>(to.data()), to.size()},
                 {reinterpret_cast<const std::uint8_t*>(from.data()),
                  from.size()},
                 factor);
      return;
    }
  }
  galois_w08_region_multiply(reinterpret_cast<char*>(from.data()), factor,
                             static_cast<int>(from.size()),
                             reinterpret_cast<char*>(to.data()), 1);
}

}  // namespace

auto CauchyFec8Decoder::field_ready() noexcept -> bool {
  static const bool ready = galois_init_default_field(word_size) == 0;
  return ready;
}

auto CauchyFec8Decoder::coefficient(std::size_t row, std::size_t source,
                                    std::size_t parity) noexcept
    -> std::uint8_t {
  const auto denominator =
      static_cast<std::uint8_t>((row ^ ((parity + source) & 0xffU)) & 0xffU);
  return denominator == 0 ? std::uint8_t{255} : inverse(denominator);
}

auto CauchyFec8Decoder::invert(const std::vector<std::size_t>& lost,
                               const std::vector<std::size_t>& rows,
                               std::size_t m) -> bool {
  const std::size_t count = lost.size();
  picked_.clear();
  // Each kept row is reduced by the ones before it and scaled so its pivot
  // is 1, so a row reduced by all of them is zero only when it adds nothing
  std::vector<std::uint8_t> basis;
  std::vector<std::size_t> pivots;
  std::vector<std::uint8_t> candidate(count);
  for (const auto row : rows) {
    for (std::size_t column = 0; column < count; ++column)
      candidate[column] = coefficient(row, lost[column], m);
    for (std::size_t kept = 0; kept < pivots.size(); ++kept)
      add_scaled(
          candidate,
          std::span<const std::uint8_t>{basis}.subspan(kept * count, count),
          candidate[pivots[kept]]);
    std::size_t pivot = 0;
    while (pivot < count && candidate[pivot] == 0) ++pivot;
    if (pivot == count) continue;
    const std::uint8_t scale = inverse(candidate[pivot]);
    for (auto& value : candidate) value = multiply(value, scale);
    basis.insert(basis.end(), candidate.begin(), candidate.end());
    pivots.push_back(pivot);
    picked_.push_back(row);
    if (picked_.size() == count) break;
  }
  if (picked_.size() != count) return false;

  // Gauss-Jordan on the picked rows' coefficients beside the identity
  const std::size_t width = 2 * count;
  std::vector<std::uint8_t> work(count * width);
  for (std::size_t row = 0; row < count; ++row) {
    for (std::size_t column = 0; column < count; ++column)
      work[row * width + column] = coefficient(picked_[row], lost[column], m);
    work[row * width + count + row] = 1;
  }
  const std::span<std::uint8_t> all{work};
  for (std::size_t column = 0; column < count; ++column) {
    std::size_t pivot = column;
    while (pivot < count && work[pivot * width + column] == 0) ++pivot;
    if (pivot == count) return false;
    if (pivot != column)
      std::swap_ranges(all.subspan(pivot * width, width).begin(),
                       all.subspan(pivot * width, width).end(),
                       all.subspan(column * width, width).begin());
    const auto pivot_row = all.subspan(column * width, width);
    const std::uint8_t scale = inverse(pivot_row[column]);
    for (auto& value : pivot_row) value = multiply(value, scale);
    for (std::size_t row = 0; row < count; ++row) {
      if (row == column) continue;
      const auto target = all.subspan(row * width, width);
      add_scaled(target, pivot_row, target[column]);
    }
  }
  inverse_.assign(count * count, 0);
  for (std::size_t row = 0; row < count; ++row)
    for (std::size_t column = 0; column < count; ++column)
      inverse_[row * count + column] = work[row * width + count + column];
  return true;
}

auto CauchyFec8Decoder::solvable(const std::vector<std::size_t>& lost,
                                 const std::vector<std::size_t>& rows,
                                 std::size_t m) -> bool {
  if (lost.empty()) return true;
  if (rows.size() < lost.size()) return false;
  // Sources 256 apart are alike in every row: losing both is unsolvable, and
  // is caught here without a solve
  for (std::size_t index = 0; index < lost.size(); ++index)
    if (std::ranges::binary_search(lost, lost[index] + 256)) return false;
  if (solved_ && solved_->lost == lost && solved_->rows == rows &&
      solved_->m == m)
    return true;
  solved_.reset();
  if (!invert(lost, rows, m)) return false;
  solved_ = Solved{lost, rows, m};
  return true;
}

auto CauchyFec8Decoder::recover(
    std::vector<std::optional<std::vector<std::byte>>> slots, std::size_t k,
    std::size_t m)
    -> Expected<std::vector<std::vector<std::byte>>, CauchyFec8Error> {
  if (k == 0 || m == 0 || k > max_units || m > max_units || k + m > max_units)
    return unexpected(CauchyFec8Error::invalid_counts);
  if (slots.size() != k + m) return unexpected(CauchyFec8Error::invalid_size);

  std::size_t unit_size = 0;
  std::size_t received = 0;
  for (const auto& slot : slots) {
    if (!slot) continue;
    if (slot->empty() || (unit_size != 0 && slot->size() != unit_size))
      return unexpected(CauchyFec8Error::invalid_size);
    unit_size = slot->size();
    ++received;
  }
  if (received < k) return unexpected(CauchyFec8Error::insufficient_units);

  std::vector<std::size_t> lost;
  std::vector<std::size_t> rows;
  for (std::size_t source = 0; source < k; ++source)
    if (!slots[source]) lost.push_back(source);
  for (std::size_t row = 0; row < m; ++row)
    if (slots[k + row]) rows.push_back(row);

  if (!lost.empty()) {
    if (!std::in_range<int>(unit_size))
      return unexpected(CauchyFec8Error::invalid_size);
    if (rows.size() < lost.size())
      return unexpected(CauchyFec8Error::insufficient_units);
    if (!field_ready() || !solvable(lost, rows, m))
      return unexpected(CauchyFec8Error::singular);
    // Each picked parity row less its received sources leaves the sum of the
    // lost sources alone
    std::vector<std::vector<std::byte>> remainders;
    remainders.reserve(picked_.size());
    for (const auto row : picked_) {
      auto& remainder = remainders.emplace_back(*slots[k + row]);
      for (std::size_t source = 0; source < k; ++source) {
        if (!slots[source]) continue;
        add_region(remainder, *slots[source], coefficient(row, source, m));
      }
    }
    for (std::size_t index = 0; index < lost.size(); ++index) {
      auto& rebuilt = slots[lost[index]].emplace(unit_size);
      for (std::size_t row = 0; row < picked_.size(); ++row) {
        const std::uint8_t factor = inverse_[index * lost.size() + row];
        if (factor == 0) continue;
        add_region(rebuilt, remainders[row], factor);
      }
    }
    // Past 256 units, where the coefficients come from captured frames, a
    // parity unit recovery did not use checks the whole frame
    const auto spare = std::ranges::find_if(rows, [this](std::size_t row) {
      return std::ranges::find(picked_, row) == picked_.end();
    });
    if (k + m > field_size && spare != rows.end()) {
      std::vector<std::byte> check(unit_size);
      for (std::size_t source = 0; source < k; ++source)
        add_region(check, *slots[source], coefficient(*spare, source, m));
      if (check != *slots[k + *spare])
        return unexpected(CauchyFec8Error::inconsistent);
    }
  }

  std::vector<std::vector<std::byte>> sources;
  sources.reserve(k);
  for (std::size_t source = 0; source < k; ++source)
    sources.push_back(std::move(*slots[source]));
  return sources;
}

}  // namespace libchiaking::net::protocol::remote_play
