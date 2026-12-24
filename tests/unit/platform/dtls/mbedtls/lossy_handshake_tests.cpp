#include "tests/unit/core/net/kakusan/datagram_security_rig.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <random>
#include <utility>

namespace net_kakusan_test {
namespace {

class LossySecureDatagram : public DatagramSecurityRig {
 protected:
  static constexpr std::uint64_t begin = 5 * sec;
  static constexpr std::uint64_t step = 50 * ms;

  class Loss {
   public:
    std::size_t client_datagrams{0};
    std::size_t server_datagrams{0};
  };

  static auto establish(Pair& pair, Loss loss) -> std::uint64_t {
    start(pair, begin);
    for (auto now = begin; now < begin + 14 * sec; now += step) {
      EXPECT_TRUE(pair.client->poll(now));
      EXPECT_TRUE(pair.server->poll(now));
      for (int round = 0; round < 8; ++round) {
        deliver(*pair.server,
                survivors(drain(*pair.client), loss.client_datagrams), now);
        deliver(*pair.client,
                survivors(drain(*pair.server), loss.server_datagrams), now);
      }
      if (pair.client->established() && pair.server->established()) return now;
    }
    ADD_FAILURE() << "the handshake never finished";
    return begin;
  }

  static auto survivors(Batch batch, std::size_t& lost) -> Batch {
    Batch kept;
    for (auto& datagram : batch) {
      if (lost > 0)
        --lost;
      else
        kept.push_back(std::move(datagram));
    }
    return kept;
  }

  static void expect_full_records_both_ways(Pair& pair, std::uint64_t now) {
    EXPECT_EQ(pair.server->max_record_size(), pair.client->max_record_size());
    const auto record = pattern(pair.server->max_record_size(), 9);
    EXPECT_TRUE(pair.server->send(record));
    deliver(*pair.client, drain(*pair.server), now);
    expect_record(*pair.client, record);
    EXPECT_TRUE(pair.client->send(record));
    deliver(*pair.server, drain(*pair.client), now);
    expect_record(*pair.server, record);
  }
};

TEST_F(LossySecureDatagram, KeepsFullRecordsAfterTheServerRepeatsItself) {
  auto pair = make_pair();
  const auto now = establish(pair, Loss{.server_datagrams = 5});
  expect_full_records_both_ways(pair, now);
}

TEST_F(LossySecureDatagram, KeepsFullRecordsAfterTheClientRepeatsItself) {
  auto pair = make_pair();
  const auto now = establish(pair, Loss{.client_datagrams = 4});
  expect_full_records_both_ways(pair, now);
}

TEST_F(LossySecureDatagram, SurvivesRandomLoss) {
  for (std::uint32_t seed = 1; seed <= 100; ++seed) {
    std::mt19937 random{seed};
    auto pair = make_pair();
    start(pair, begin);
    auto now = begin;
    bool clean = false;
    const auto thin = [&random, &clean](Batch batch) {
      std::erase_if(batch, [&random, &clean](const Datagram&) {
        return clean ? false : random() % 4U == 0U;
      });
      return batch;
    };
    while (now < begin + 14 * sec &&
           !(pair.client->established() && pair.server->established())) {
      EXPECT_TRUE(pair.client->poll(now)) << "seed " << seed;
      EXPECT_TRUE(pair.server->poll(now)) << "seed " << seed;
      deliver(*pair.server, thin(drain(*pair.client)), now);
      deliver(*pair.client, thin(drain(*pair.server)), now);
      now += step;
      clean = now > begin + 2 * sec;
    }
    ASSERT_TRUE(pair.client->established()) << "seed " << seed;
    ASSERT_TRUE(pair.server->established()) << "seed " << seed;
    deliver(*pair.server, drain(*pair.client), now);
    deliver(*pair.client, drain(*pair.server), now);
    expect_full_records_both_ways(pair, now);
  }
}

TEST_F(LossySecureDatagram, NeverEstablishesOnMangledHandshakes) {
  for (std::uint32_t seed = 1; seed <= 400; ++seed) {
    std::mt19937 random{seed};
    auto pair = make_pair();
    start(pair, begin);
    for (int round = 0; round < 6; ++round) {
      for (auto& datagram : drain(*pair.client)) {
        datagram[random() % datagram.size()] ^=
            static_cast<std::byte>(1U + random() % 255U);
        datagram.resize(1 + random() % datagram.size());
        static_cast<void>(pair.server->receive(datagram, begin));
      }
      for (auto& datagram : drain(*pair.server)) {
        datagram[random() % datagram.size()] ^=
            static_cast<std::byte>(1U + random() % 255U);
        static_cast<void>(pair.client->receive(datagram, begin));
      }
    }
    EXPECT_FALSE(pair.server->established()) << "seed " << seed;
  }
}

}  // namespace
}  // namespace net_kakusan_test
