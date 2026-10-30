/// @file
/// @brief Declares AudioLevel, how loud a block of the user's microphone is
/// and whether it counts as speech, as party members read it from each
/// audio packet.
#pragma once

#include <cstdint>
#include <span>

namespace libchiaking::party {

/// @brief The level of one block of samples. A value.
///
/// A block is speech when its loudest sample is above talking_peak. Its
/// level is the block's RMS in -dBov, from 0 for full scale to 127 for
/// silence, as the audio-level RTP header extension carries it.
class AudioLevel {
 public:
  /// @brief The loudest sample at or below which a block is not speech.
  static constexpr std::int32_t talking_peak = 1500;
  /// @brief The level of silence.
  static constexpr std::uint8_t silence = 127;
  /// @brief The bit the extension sets on a block of speech.
  static constexpr std::uint8_t voice_bit = 0x80;

  /// @brief Measures a block.
  ///
  /// @param samples The block; an empty block is silence.
  /// @return Its level.
  [[nodiscard]] static auto of(std::span<const std::int16_t> samples)
      -> AudioLevel;
  /// @brief Whether a loudest sample makes a block speech.
  ///
  /// @param peak The block's loudest sample, as a magnitude.
  /// @return True above talking_peak.
  [[nodiscard]] static constexpr auto speech(std::int32_t peak) noexcept
      -> bool {
    return peak > talking_peak;
  }

  /// @brief Whether the block is speech.
  ///
  /// @return True when its loudest sample is above talking_peak.
  [[nodiscard]] auto talking() const noexcept -> bool { return talking_; }
  /// @brief The block's level in -dBov.
  ///
  /// @return 0 to 127.
  [[nodiscard]] auto dbov() const noexcept -> std::uint8_t { return dbov_; }
  /// @brief The byte the audio-level header extension carries.
  ///
  /// @return dbov(), with voice_bit set when the block is speech.
  [[nodiscard]] auto extension_byte() const noexcept -> std::uint8_t {
    return static_cast<std::uint8_t>(talking_ ? dbov_ | voice_bit : dbov_);
  }

  /// @brief Compares two levels field by field.
  friend auto operator==(const AudioLevel&, const AudioLevel&)
      -> bool = default;

 private:
  /// @brief Makes a level.
  ///
  /// @param level The level in -dBov.
  /// @param speaking Whether the block is speech.
  constexpr AudioLevel(std::uint8_t level, bool speaking) noexcept
      : dbov_(level), talking_(speaking) {}

  /// @brief The level in -dBov.
  std::uint8_t dbov_{silence};
  /// @brief Whether the block is speech.
  bool talking_{};
};

}  // namespace libchiaking::party
