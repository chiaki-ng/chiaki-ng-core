#include "src/core/net/protocol/remote_play/stream/video_reorder_queue.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace remote_play_test {
namespace {

namespace remote_play = libchiaking::net::protocol::remote_play;
namespace takion = libchiaking::net::protocol::takion;

class VideoReorderQueue : public ::testing::Test {
 protected:
  using Indices = std::vector<std::uint16_t>;

  void push(std::uint16_t index, std::uint64_t now_us, std::uint16_t unit = 0) {
    takion::AvPacketValues values{};
    values.type = takion::PacketType{0x02};
    values.packet_index = index;
    values.unit_index = unit;
    queue.push(values, now_us, ready);
  }

  void push_unit(std::uint16_t index, std::uint64_t now_us,
                 std::uint16_t frame, std::uint16_t unit, std::uint16_t total,
                 std::uint16_t fec) {
    takion::AvPacketValues values{};
    values.type = takion::PacketType{0x02};
    values.packet_index = index;
    values.frame_index = frame;
    values.unit_index = unit;
    values.units_in_frame_total = total;
    values.units_in_frame_fec = fec;
    queue.push(values, now_us, ready);
  }

  void flush(std::uint64_t now_us) { queue.flush(now_us, ready); }

  auto take() -> Indices {
    Indices out;
    for (const auto& values : ready) out.push_back(values.packet_index);
    ready.clear();
    return out;
  }

  remote_play::VideoReorderQueue queue;
  std::vector<takion::AvPacketValues> ready;
};

TEST_F(VideoReorderQueue, DeliversInOrderPacketsImmediately) {
  push(10, 0);
  push(11, 0);
  push(12, 0);
  EXPECT_EQ(take(), (Indices{10, 11, 12}));
  EXPECT_FALSE(queue.waiting());
}

TEST_F(VideoReorderQueue, ReordersPacketsThatArriveWithinTheTimeout) {
  push(20, 0);
  EXPECT_EQ(take(), Indices{20});
  push(22, 1'000);
  EXPECT_TRUE(ready.empty());
  EXPECT_TRUE(queue.waiting());
  push(21, 6'000);
  EXPECT_EQ(take(), (Indices{21, 22}));
  EXPECT_EQ(queue.skipped(), 0U);
  EXPECT_EQ(queue.dropped(), 0U);
}

TEST_F(VideoReorderQueue, SkipsALostHeadAfterTheTimeoutAndDeliversItWhenLate) {
  push(30, 0);
  EXPECT_EQ(take(), Indices{30});
  push(33, 100);
  EXPECT_TRUE(ready.empty());
  flush(16'100);
  EXPECT_TRUE(ready.empty());
  flush(16'101);
  EXPECT_EQ(take(), Indices{33});
  EXPECT_EQ(queue.skipped(), 2U);
  EXPECT_FALSE(queue.waiting());
  push(31, 16'200);
  EXPECT_EQ(take(), Indices{31});
  EXPECT_EQ(queue.dropped(), 0U);
}

TEST_F(VideoReorderQueue, DropsDuplicatesInsideTheWindow) {
  push(40, 0);
  push(42, 0);
  push(42, 0);
  push(40, 0);
  EXPECT_EQ(take(), (Indices{40, 40}));
  EXPECT_EQ(queue.dropped(), 1U);
}

TEST_F(VideoReorderQueue, StartsAtTheFirstUnitOfAFrame) {
  push(50, 0, 2);
  EXPECT_TRUE(ready.empty());
  EXPECT_TRUE(queue.waiting());
  push(48, 1'000, 0);
  EXPECT_EQ(take(), Indices{48});
  flush(17'001);
  EXPECT_EQ(take(), Indices{50});
  EXPECT_EQ(queue.skipped(), 1U);
}

TEST_F(VideoReorderQueue, ReleasesHeldUnitsWhenTheWindowIsExceeded) {
  constexpr auto capacity =
      static_cast<std::uint16_t>(remote_play::VideoReorderQueue::capacity);
  push(100, 0);
  EXPECT_EQ(take(), Indices{100});
  push(102, 0);
  EXPECT_TRUE(ready.empty());
  push(101 + capacity, 0);
  EXPECT_EQ(take(), Indices{102});
  EXPECT_TRUE(queue.waiting());
  EXPECT_EQ(queue.skipped(), 1U);
  push(103 + 2 * capacity, 0);
  EXPECT_EQ(take(), (Indices{static_cast<std::uint16_t>(101 + capacity),
                             static_cast<std::uint16_t>(103 + 2 * capacity)}));
  EXPECT_EQ(queue.skipped(), 2U * capacity);
  EXPECT_EQ(queue.dropped(), 0U);
  EXPECT_FALSE(queue.waiting());
}

TEST_F(VideoReorderQueue, KeepsUnitsBehindAGapWhenAFarUnitArrives) {
  constexpr auto capacity =
      static_cast<std::uint16_t>(remote_play::VideoReorderQueue::capacity);
  push(0, 0);
  EXPECT_EQ(take(), Indices{0});
  for (std::uint16_t index = 2; index <= 40; ++index) push(index, 0);
  EXPECT_TRUE(ready.empty());
  push(30 + capacity, 0);
  Indices expected;
  for (std::uint16_t index = 2; index <= 40; ++index) expected.push_back(index);
  EXPECT_EQ(take(), expected);
  EXPECT_EQ(queue.dropped(), 0U);
  EXPECT_EQ(queue.skipped(), 1U);
  EXPECT_TRUE(queue.waiting());
}

TEST_F(VideoReorderQueue, WrapsSequenceNumbers) {
  push(65534, 0);
  push(0, 0);
  EXPECT_EQ(take(), Indices{65534});
  push(65535, 0);
  EXPECT_EQ(take(), (Indices{65535, 0}));
}

TEST_F(VideoReorderQueue, GivesANewGapAfterProgressAFreshTimeout) {
  push(300, 0);
  push(302, 0);
  push(301, 5'000);
  EXPECT_EQ(take(), (Indices{300, 301, 302}));
  push(304, 20'000);
  flush(36'000);
  EXPECT_TRUE(ready.empty());
  flush(36'001);
  EXPECT_EQ(take(), Indices{304});
}

TEST_F(VideoReorderQueue, RestartsFromTheNextPacketAfterAReset) {
  push(400, 0);
  push(402, 0);
  queue.reset();
  EXPECT_FALSE(queue.waiting());
  ready.clear();
  push(7, 0);
  EXPECT_EQ(take(), Indices{7});
}

TEST_F(VideoReorderQueue, SkipsAGapAtOnceWhenItsFrameCanBeRebuilt) {
  push_unit(100, 0, 1, 0, 4, 1);
  EXPECT_EQ(take(), Indices{100});
  push_unit(102, 1'000, 1, 2, 4, 1);
  EXPECT_TRUE(ready.empty());
  push_unit(103, 2'000, 1, 3, 4, 1);
  EXPECT_EQ(take(), (Indices{102, 103}));
  EXPECT_EQ(queue.skipped(), 1U);
  EXPECT_FALSE(queue.waiting());
}

TEST_F(VideoReorderQueue, WaitsForAGapItsFrameCannotRebuild) {
  push_unit(100, 0, 1, 0, 4, 1);
  EXPECT_EQ(take(), Indices{100});
  push_unit(103, 0, 1, 3, 4, 1);
  EXPECT_TRUE(ready.empty());
  flush(16'000);
  EXPECT_TRUE(ready.empty());
  flush(16'001);
  EXPECT_EQ(take(), Indices{103});
  EXPECT_EQ(queue.skipped(), 2U);
}

TEST_F(VideoReorderQueue, SkipsTheTailOfAFrameAlreadyComplete) {
  push_unit(100, 0, 1, 0, 3, 1);
  push_unit(101, 0, 1, 1, 3, 1);
  EXPECT_EQ(take(), (Indices{100, 101}));
  push_unit(103, 1'000, 2, 0, 3, 1);
  EXPECT_EQ(take(), Indices{103});
  EXPECT_EQ(queue.skipped(), 1U);
}

TEST_F(VideoReorderQueue, WaitsForTheTailOfAFrameStillShort) {
  push_unit(100, 0, 1, 0, 3, 0);
  push_unit(101, 0, 1, 1, 3, 0);
  EXPECT_EQ(take(), (Indices{100, 101}));
  push_unit(103, 1'000, 2, 0, 3, 0);
  EXPECT_TRUE(ready.empty());
  push_unit(102, 2'000, 1, 2, 3, 0);
  EXPECT_EQ(take(), (Indices{102, 103}));
  EXPECT_EQ(queue.skipped(), 0U);
}

TEST_F(VideoReorderQueue, SkipsALostFirstUnitOnceParityCoversIt) {
  push_unit(100, 0, 1, 0, 2, 0);
  push_unit(101, 0, 1, 1, 2, 0);
  EXPECT_EQ(take(), (Indices{100, 101}));
  push_unit(103, 1'000, 2, 1, 4, 1);
  EXPECT_TRUE(ready.empty());
  push_unit(104, 2'000, 2, 2, 4, 1);
  EXPECT_TRUE(ready.empty());
  push_unit(105, 3'000, 2, 3, 4, 1);
  EXPECT_EQ(take(), (Indices{103, 104, 105}));
  EXPECT_EQ(queue.skipped(), 1U);
}

TEST_F(VideoReorderQueue, SkipsARebuildableGapAcrossTheIndexWrap) {
  push_unit(65534, 0, 9, 0, 4, 1);
  EXPECT_EQ(take(), Indices{65534});
  push_unit(0, 1'000, 9, 2, 4, 1);
  EXPECT_TRUE(ready.empty());
  push_unit(1, 2'000, 9, 3, 4, 1);
  EXPECT_EQ(take(), (Indices{0, 1}));
  EXPECT_EQ(queue.skipped(), 1U);
}

}  // namespace
}  // namespace remote_play_test
