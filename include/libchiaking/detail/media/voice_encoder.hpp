/// @file
/// @brief Declares VoiceEncoder, which turns captured speech into the Opus
/// frames a party's voice chat carries.
#pragma once

#include "libchiaking/detail/expected.hpp"
#include "libchiaking/detail/media/audio_error.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace libchiaking::media {

/// @brief Encodes 48 kHz mono speech into Opus frames as a party's voice
/// chat carries them: CELT only, 40 kbps, 20 ms a frame.
///
/// Keeps codec state between calls, so one encoder serves one continuous
/// capture. Not for concurrent use.
class VoiceEncoder {
 public:
  /// @brief Sample rate of the input, in hertz.
  static constexpr std::uint32_t sample_rate = 48000;
  /// @brief Samples in one input block (20 ms).
  static constexpr std::size_t samples_per_frame = 960;
  /// @brief Bit rate of the encoded stream, in bits per second.
  static constexpr std::uint32_t bitrate = 40000;
  /// @brief The largest frame the encoder writes, in bytes.
  static constexpr std::size_t most_frame_bytes = 400;

  /// @brief One input block of signed 16-bit samples.
  using Pcm = std::span<const std::int16_t, samples_per_frame>;

  /// @brief Creates an encoder.
  ///
  /// @return The encoder.
  /// @retval AudioError::codec_unavailable Opus could not be created or
  ///     configured.
  static auto create() -> Expected<VoiceEncoder, AudioError>;

  /// @brief Moves the encoder; the source may only be assigned to or
  /// destroyed.
  VoiceEncoder(VoiceEncoder&&) noexcept;
  /// @brief Replaces this encoder with another.
  ///
  /// @return This encoder.
  auto operator=(VoiceEncoder&&) noexcept -> VoiceEncoder&;
  /// @brief Releases the codec.
  ~VoiceEncoder();

  /// @brief Encodes one block.
  ///
  /// @param pcm The block.
  /// @return The frame, 1 to most_frame_bytes bytes.
  /// @retval AudioError::encode_failed The codec failed.
  auto encode(Pcm pcm) -> Expected<std::vector<std::byte>, AudioError>;

 private:
  /// @brief Owns the Opus encoder.
  class Impl;

  /// @brief Takes ownership of a configured codec.
  ///
  /// @param impl The codec.
  explicit VoiceEncoder(std::unique_ptr<Impl> impl) noexcept;

  /// @brief The codec.
  std::unique_ptr<Impl> impl_;
};

}  // namespace libchiaking::media
