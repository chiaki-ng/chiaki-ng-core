#include "libchiaking/detail/media/voice_encoder.hpp"

#include <utility>

#include <opus.h>

namespace libchiaking::media {

class VoiceEncoder::Impl {
 public:
  explicit Impl(OpusEncoder* encoder) noexcept : encoder_(encoder) {}
  Impl(const Impl&) = delete;
  auto operator=(const Impl&) -> Impl& = delete;
  ~Impl() { opus_encoder_destroy(encoder_); }

  auto configure() noexcept -> bool {
    return opus_encoder_ctl(
               encoder_, OPUS_SET_BITRATE(static_cast<opus_int32>(bitrate))) ==
               OPUS_OK &&
           opus_encoder_ctl(encoder_, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE)) ==
               OPUS_OK &&
           opus_encoder_ctl(encoder_, OPUS_SET_COMPLEXITY(5)) == OPUS_OK;
  }

  auto encode(Pcm pcm) -> Expected<std::vector<std::byte>, AudioError> {
    std::vector<std::byte> frame(most_frame_bytes);
    const auto written =
        opus_encode(encoder_, pcm.data(), static_cast<int>(samples_per_frame),
                    reinterpret_cast<unsigned char*>(frame.data()),
                    static_cast<opus_int32>(frame.size()));
    if (written <= 0) return unexpected(AudioError::encode_failed);
    frame.resize(static_cast<std::size_t>(written));
    return frame;
  }

 private:
  OpusEncoder* encoder_;
};

auto VoiceEncoder::create() -> Expected<VoiceEncoder, AudioError> {
  int error = OPUS_OK;
  auto* encoder =
      opus_encoder_create(static_cast<opus_int32>(sample_rate), 1,
                          OPUS_APPLICATION_RESTRICTED_LOWDELAY, &error);
  if (!encoder) return unexpected(AudioError::codec_unavailable);
  auto impl = std::make_unique<Impl>(encoder);
  if (error != OPUS_OK || !impl->configure())
    return unexpected(AudioError::codec_unavailable);
  return VoiceEncoder{std::move(impl)};
}

VoiceEncoder::VoiceEncoder(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}
VoiceEncoder::VoiceEncoder(VoiceEncoder&&) noexcept = default;
auto VoiceEncoder::operator=(VoiceEncoder&&) noexcept
    -> VoiceEncoder& = default;
VoiceEncoder::~VoiceEncoder() = default;

auto VoiceEncoder::encode(Pcm pcm)
    -> Expected<std::vector<std::byte>, AudioError> {
  return impl_->encode(pcm);
}

}  // namespace libchiaking::media
