#include "src/core/party/model/audio_level.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace libchiaking::party {

auto AudioLevel::of(std::span<const std::int16_t> samples) -> AudioLevel {
  if (samples.empty()) return AudioLevel{silence, false};
  std::int32_t peak = 0;
  double energy = 0;
  for (const auto sample : samples) {
    peak = std::max(peak, std::abs(static_cast<std::int32_t>(sample)));
    energy += static_cast<double>(sample) * static_cast<double>(sample);
  }
  const double rms = std::sqrt(energy / static_cast<double>(samples.size()));
  const double level = rms <= 0 ? -127.0 : 20.0 * std::log10(rms / 32768.0);
  return AudioLevel{static_cast<std::uint8_t>(std::clamp(
                        static_cast<int>(std::lround(-level)), 0, 127)),
                    speech(peak)};
}

}  // namespace libchiaking::party
