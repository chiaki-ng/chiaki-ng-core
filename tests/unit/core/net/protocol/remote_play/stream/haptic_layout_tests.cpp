#include "tests/unit/core/net/protocol/remote_play/stream/cloud_stream_media_rig.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace remote_play_test {
namespace {

using Rig = CloudStreamMediaRig;
using remote_play::HapticLayout;

constexpr std::size_t side = HapticLayout::period / 2;

// One frame of samples, each the value given for its place in the stream.
auto frame_of(std::uint16_t frame,
              const std::function<std::int16_t(std::uint32_t)>& value)
    -> std::vector<std::byte> {
  std::vector<std::byte> bytes;
  const std::uint32_t start = (frame - 1U) * HapticLayout::frame_samples;
  for (std::uint32_t sample = 0; sample < HapticLayout::frame_samples;
       ++sample) {
    const auto bits = static_cast<std::uint16_t>(value(start + sample));
    bytes.push_back(static_cast<std::byte>(bits & 0xff));
    bytes.push_back(static_cast<std::byte>(bits >> 8));
  }
  return bytes;
}

auto sample_at(const std::vector<std::byte>& stereo, std::size_t frame,
               std::size_t channel) -> std::int16_t {
  const std::size_t at = (frame * 2 + channel) * 2;
  return static_cast<std::int16_t>(
      std::to_integer<std::uint16_t>(stereo[at]) |
      (std::to_integer<std::uint16_t>(stereo[at + 1]) << 8));
}

auto counting(std::size_t position) -> std::int16_t {
  return static_cast<std::int16_t>(position + 1);
}

TEST(HapticLayout, SplitsEachRunPairIntoLeftAndRight) {
  HapticLayout layout;
  const auto first = layout.reorder(1, frame_of(1, counting), 0);
  ASSERT_EQ(first.size(), side * 4);
  for (std::size_t frame = 0; frame < side; ++frame) {
    EXPECT_EQ(sample_at(first, frame, 0), counting(frame)) << frame;
    EXPECT_EQ(sample_at(first, frame, 1), counting(side + frame)) << frame;
  }
  const auto second = layout.reorder(2, frame_of(2, counting), 10'000);
  ASSERT_EQ(second.size(), 2 * side * 4);
  for (std::size_t frame = 0; frame < 2 * side; ++frame) {
    const std::size_t pair = 1 + frame / side;
    const std::size_t place = frame % side;
    EXPECT_EQ(sample_at(second, frame, 0),
              counting(pair * HapticLayout::period + place))
        << frame;
    EXPECT_EQ(sample_at(second, frame, 1),
              counting(pair * HapticLayout::period + side + place))
        << frame;
  }
}

TEST(HapticLayout, DropsTheHeldRunsAfterAPause) {
  HapticLayout layout;
  static_cast<void>(layout.reorder(1, frame_of(1, counting), 0));
  const auto after =
      layout.reorder(2, frame_of(2, counting), HapticLayout::pause_us + 1);
  ASSERT_EQ(after.size(), 2 * side * 4);
  const std::size_t carried = HapticLayout::frame_samples - HapticLayout::period;
  for (std::size_t frame = 0; frame < side; ++frame) {
    EXPECT_EQ(sample_at(after, frame, 0), 0) << frame;
    const std::size_t slot = side + frame;
    EXPECT_EQ(sample_at(after, frame, 1),
              slot < carried ? 0 : counting(HapticLayout::period + slot))
        << frame;
  }
}

TEST(HapticLayout, HoldsARunsOnlySampleForTheWholeRun) {
  HapticLayout layout;
  const auto stereo = layout.reorder(
      1,
      frame_of(1,
               [](std::uint32_t position) -> std::int16_t {
                 const auto slot = position % HapticLayout::period;
                 if (slot < side) return static_cast<std::int16_t>(slot + 1);
                 return slot == side ? std::int16_t{-9000} : std::int16_t{0};
               }),
      0);
  ASSERT_EQ(stereo.size(), side * 4);
  for (std::size_t frame = 0; frame < side; ++frame) {
    EXPECT_EQ(sample_at(stereo, frame, 0), static_cast<std::int16_t>(frame + 1))
        << frame;
    EXPECT_EQ(sample_at(stereo, frame, 1), -9000) << frame;
  }
}

TEST(HapticLayout, DoesNotHoldARunCutShortByALostFrame) {
  HapticLayout layout;
  const auto right_start = [](std::uint32_t position) -> std::int16_t {
    return position % HapticLayout::period == side ? std::int16_t{-9000}
                                                   : std::int16_t{0};
  };
  static_cast<void>(layout.reorder(1, frame_of(1, right_start), 0));
  const auto after = layout.reorder(3, frame_of(3, right_start), 20'000);
  ASSERT_GE(after.size(), side * 4);
  EXPECT_EQ(sample_at(after, 0, 1), -9000);
  for (std::size_t frame = 1; frame < side; ++frame)
    EXPECT_EQ(sample_at(after, frame, 1), 0) << frame;
}

TEST(HapticLayout, LeavesFramesOfAnotherSizeAlone) {
  HapticLayout layout;
  const auto bytes = Rig::bytes({1, 2, 3, 4});
  EXPECT_EQ(layout.reorder(1, bytes, 0), bytes);
}

TEST(ConsoleAudioAssembly, TakesOneNewHapticsFrameAndRecoversALostOne) {
  remote_play::ConsoleAudioAssembler haptics;
  const auto packet = [](std::uint16_t frame) {
    // The new frame, then copies of the two before it.
    auto values = Rig::counted_audio_unit(
        frame, 0, 3, 2,
        Rig::bytes({static_cast<std::uint8_t>(frame),
                    static_cast<std::uint8_t>(frame - 2),
                    static_cast<std::uint8_t>(frame - 1)}));
    values.is_haptics = true;
    return values;
  };
  for (std::uint16_t frame = 1; frame <= 3; ++frame) {
    const auto frames = haptics.consume(packet(frame), true);
    ASSERT_TRUE(frames);
    ASSERT_EQ(frames.value().size(), 1U) << frame;
    EXPECT_EQ(frames.value().front().index, frame);
    EXPECT_EQ(frames.value().front().bytes,
              Rig::bytes({static_cast<std::uint8_t>(frame)}));
  }
  auto none = packet(4);
  none.units_in_frame_fec = 0;
  EXPECT_FALSE(haptics.consume(none, true));
  const auto frames = haptics.consume(packet(5), true);
  ASSERT_TRUE(frames);
  ASSERT_EQ(frames.value().size(), 2U);
  EXPECT_EQ(frames.value()[0].index, 4U);
  EXPECT_EQ(frames.value()[0].bytes, Rig::bytes({4}));
  EXPECT_EQ(frames.value()[1].index, 5U);
  EXPECT_EQ(frames.value()[1].bytes, Rig::bytes({5}));
}

}  // namespace
}  // namespace remote_play_test
