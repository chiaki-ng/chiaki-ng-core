#include "src/core/users/adapters/push_channel.hpp"
#include "tests/support/live_providers.hpp"
#include "tests/support/process_threading.hpp"
#include "tests/support/psn/fakes.hpp"
#include "tests/support/users/signed_in.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace users_test {
namespace {

namespace pf = libchiaking::platform;
using libchiaking::users::PushChannel;
using NewsKind = PushChannel::News::Kind;
using test_support::psn::Reply;

constexpr std::uint64_t account = 4242424242ULL;
constexpr std::string_view server_address =
    "https://mobile-pushcl.np.communication.playstation.net/np/"
    "serveraddr?version=2.1&fields=keepAliveStatus&keepAliveStatusType=3";

auto party_push(std::string_view session) -> std::string {
  return R"({"dataType":"psn:sessionManager:sys:v2:ps:members:created",)"
         R"("body":{"data":{"sessionId":")" +
         std::string{session} + R"("}}})";
}

class Pipe {
 public:
  void push(std::string text) {
    const pf::Lock lock{mutex_};
    messages_.emplace_back(std::move(text));
    ready_.notify_all();
  }

  void drop() {
    const pf::Lock lock{mutex_};
    messages_.emplace_back(std::nullopt);
    ready_.notify_all();
  }

  auto take(const pf::StopToken& stop)
      -> libchiaking::Expected<pf::WebSocketMessage, pf::WebSocketError> {
    pf::Lock lock{mutex_};
    while (messages_.empty() && !stop.stop_requested())
      static_cast<void>(ready_.wait_for(lock, std::chrono::milliseconds{20},
                                        stop,
                                        [this] { return !messages_.empty(); }));
    if (messages_.empty())
      return libchiaking::unexpected(pf::WebSocketError::cancelled);
    auto text = std::move(messages_.front());
    messages_.pop_front();
    if (!text) return libchiaking::unexpected(pf::WebSocketError::disconnected);
    pf::WebSocketMessage message{};
    message.payload.assign(*text);
    return message;
  }

  std::atomic<int> closes{};
  std::atomic<bool> hold_close{};
  std::atomic<bool> closing{};

 private:
  pf::Mutex mutex_{test_support::process_threading()};
  pf::SteadyClock clock_;
  pf::ConditionVariable ready_{test_support::process_threading(), clock_};
  std::deque<std::optional<std::string>> messages_;
};

class Line final : public pf::WebSocketConnection {
 public:
  explicit Line(Pipe& pipe) : pipe_(pipe) {}

  auto receive(const pf::StopToken& stop)
      -> libchiaking::Expected<pf::WebSocketMessage,
                               pf::WebSocketError> override {
    return pipe_.take(stop);
  }

  auto close() -> libchiaking::Expected<void, pf::WebSocketError> override {
    pipe_.closing = true;
    while (pipe_.hold_close)
      test_support::LiveProviders::nap(std::chrono::milliseconds{1});
    ++pipe_.closes;
    return {};
  }

 private:
  Pipe& pipe_;
};

class Server final : public pf::WebSocketProvider {
 public:
  auto connect(const pf::WebSocketRequest& request, const pf::StopToken&)
      -> libchiaking::Expected<std::unique_ptr<pf::WebSocketConnection>,
                               pf::WebSocketFailure> override {
    ++connects;
    for (const auto& header : request.headers)
      if (header.name == "X-PSN-APP-TYPE")
        mobile = header.value.view() == "MOBILE_APP.PSAPP";
    if (!accepting)
      return libchiaking::unexpected(pf::WebSocketError::timed_out);
    return std::unique_ptr<pf::WebSocketConnection>{
        std::make_unique<Line>(pipe)};
  }

  Pipe pipe;
  std::atomic<bool> accepting{true};
  std::atomic<bool> mobile{};
  std::atomic<int> connects{};
};

class Ear final : public PushChannel::Listener {
 public:
  void on_push(const libchiaking::psn::rest::Notification& push) override {
    const pf::Lock lock{mutex_};
    pushes_.push_back(push.data_type());
  }

  void on_news(const PushChannel::News& news) override {
    const pf::Lock lock{mutex_};
    news_.push_back(news.kind);
  }

  auto news() -> std::vector<NewsKind> {
    const pf::Lock lock{mutex_};
    return news_;
  }

  auto pushes() -> std::size_t {
    const pf::Lock lock{mutex_};
    return pushes_.size();
  }

 private:
  pf::Mutex mutex_{test_support::process_threading()};
  std::vector<NewsKind> news_;
  std::vector<std::string> pushes_;
};

auto eventually(const std::function<bool()>& done) -> bool {
  for (int tries = 0; tries < 8000; ++tries) {
    if (done()) return true;
    test_support::LiveProviders::nap(std::chrono::milliseconds{1});
  }
  return done();
}

class PushChannelSharing : public ::testing::Test {
 protected:
  PushChannelSharing() {
    fake.on("GET", std::string{server_address},
            {Reply{200, R"({"fqdn":"push.example.net"})"}});
    user = signed_in.as(
        "np", "SYNTHETIC_APP_TOKEN",
        std::chrono::system_clock::time_point{std::chrono::microseconds{
            static_cast<std::int64_t>(signed_in.wall.now_microseconds())}} +
            std::chrono::hours{24},
        account);
    rest_for(std::chrono::milliseconds{20});
  }

  void rest_for(std::chrono::milliseconds pause) {
    PushChannel::of(*user).use_timings(
        {.first_pause = pause,
         .longest_pause = pause * 4,
         .steady_after = std::chrono::seconds{60}});
  }

  auto subscribe(Ear& ear) -> PushChannel::Subscription {
    auto subscription = PushChannel::subscribe(*user, server, ear);
    EXPECT_TRUE(subscription);
    return std::move(subscription).value();
  }

  test_support::psn::FakeHttp fake;
  test_support::users::SignedIn signed_in{fake};
  std::shared_ptr<libchiaking::users::PsUser> user;
  Server server;
};

TEST_F(PushChannelSharing, OpensOneConnectionAndHandsEveryListenerEachPush) {
  Ear alerts;
  Ear visit;
  auto first = subscribe(alerts);
  ASSERT_TRUE(
      eventually([&] { return alerts.news() == std::vector{NewsKind::opened}; }));
  EXPECT_TRUE(server.mobile);

  auto second = subscribe(visit);
  EXPECT_EQ(visit.news(), std::vector{NewsKind::opened});
  server.pipe.push(party_push("party-1"));
  ASSERT_TRUE(
      eventually([&] { return alerts.pushes() == 1 && visit.pushes() == 1; }));
  EXPECT_EQ(server.connects, 1);
  EXPECT_EQ(alerts.news(), std::vector{NewsKind::opened});
}

TEST_F(PushChannelSharing, AListenerHearsNothingOnceItsSubscriptionEnds) {
  Ear alerts;
  Ear visit;
  auto first = subscribe(alerts);
  ASSERT_TRUE(eventually([&] { return !alerts.news().empty(); }));
  {
    auto second = subscribe(visit);
  }
  EXPECT_EQ(server.pipe.closes, 0);
  server.pipe.push(party_push("party-1"));
  ASSERT_TRUE(eventually([&] { return alerts.pushes() == 1; }));
  EXPECT_EQ(visit.pushes(), 0U);
  EXPECT_EQ(server.connects, 1);
}

TEST_F(PushChannelSharing,
       ClosesAfterTheLastSubscriptionAndOpensAfreshForTheNext) {
  Ear alerts;
  {
    auto first = subscribe(alerts);
    ASSERT_TRUE(eventually([&] { return !alerts.news().empty(); }));
  }
  EXPECT_EQ(server.pipe.closes, 1);
  Ear visit;
  auto again = subscribe(visit);
  ASSERT_TRUE(
      eventually([&] { return visit.news() == std::vector{NewsKind::opened}; }));
  EXPECT_EQ(server.connects, 2);
}

TEST_F(PushChannelSharing,
       TellsAFailedAttemptAndCutsAnHourLongRestShortForANewListener) {
  rest_for(std::chrono::hours{1});
  server.accepting = false;
  Ear alerts;
  auto first = subscribe(alerts);
  ASSERT_TRUE(eventually(
      [&] { return alerts.news() == std::vector{NewsKind::open_failed}; }));
  server.accepting = true;
  Ear visit;
  auto second = subscribe(visit);
  ASSERT_TRUE(
      eventually([&] { return visit.news() == std::vector{NewsKind::opened}; }));
  EXPECT_EQ(alerts.news(), (std::vector{NewsKind::open_failed, NewsKind::reopened}));
  EXPECT_EQ(server.connects, 2);
}

TEST_F(PushChannelSharing, ListenersComingAndGoingDoNotUndoTheBackoff) {
  rest_for(std::chrono::hours{1});
  server.accepting = false;
  Ear visit;
  auto held = subscribe(visit);
  ASSERT_TRUE(eventually([&] { return visit.news().size() == 1; }));
  Ear alerts;
  {
    auto watch = subscribe(alerts);
    ASSERT_TRUE(eventually([&] { return visit.news().size() == 2; }));
  }
  EXPECT_EQ(server.connects, 2);
  for (int rewatch = 0; rewatch < 3; ++rewatch) {
    Ear again;
    auto watch = subscribe(again);
  }
  test_support::LiveProviders::nap(std::chrono::milliseconds{200});
  EXPECT_EQ(server.connects, 2);
  EXPECT_EQ(visit.news(), (std::vector{NewsKind::open_failed, NewsKind::open_failed}));
}

TEST_F(PushChannelSharing, AListenerArrivingWhileADropIsClosedIsNotToldOpen) {
  rest_for(std::chrono::hours{1});
  Ear alerts;
  auto first = subscribe(alerts);
  ASSERT_TRUE(eventually([&] { return !alerts.news().empty(); }));
  server.pipe.hold_close = true;
  server.pipe.drop();
  ASSERT_TRUE(eventually([&] { return server.pipe.closing.load(); }));
  Ear visit;
  auto second = subscribe(visit);
  EXPECT_TRUE(visit.news().empty());
  server.pipe.hold_close = false;
  ASSERT_TRUE(eventually([&] {
    return visit.news() == std::vector{NewsKind::dropped, NewsKind::reopened};
  }));
  EXPECT_EQ(alerts.news(),
            (std::vector{NewsKind::opened, NewsKind::dropped, NewsKind::reopened}));
  EXPECT_EQ(server.connects, 2);
}

TEST_F(PushChannelSharing, ReopensAfterADropAndSaysPushesMayHaveBeenMissed) {
  Ear alerts;
  Ear visit;
  auto first = subscribe(alerts);
  ASSERT_TRUE(eventually([&] { return !alerts.news().empty(); }));
  auto second = subscribe(visit);
  server.pipe.drop();
  ASSERT_TRUE(eventually([&] { return visit.news().size() == 3; }));
  EXPECT_EQ(visit.news(),
            (std::vector{NewsKind::opened, NewsKind::dropped, NewsKind::reopened}));
  EXPECT_EQ(alerts.news(),
            (std::vector{NewsKind::opened, NewsKind::dropped, NewsKind::reopened}));
  EXPECT_EQ(server.connects, 2);
}

TEST_F(PushChannelSharing, RefusesAListenerOnAnotherProviderWhileOpen) {
  Ear alerts;
  auto first = subscribe(alerts);
  ASSERT_TRUE(eventually([&] { return !alerts.news().empty(); }));
  Server other;
  Ear visit;
  const auto refused = PushChannel::subscribe(*user, other, visit);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error(), PushChannel::Refusal::other_provider);
  EXPECT_EQ(other.connects, 0);
  EXPECT_TRUE(visit.news().empty());
}

TEST_F(PushChannelSharing, IsTheSameChannelForEveryLookupOfTheUser) {
  EXPECT_EQ(&PushChannel::of(*user), &PushChannel::of(*user));
  auto other = signed_in.as(
      "np2", "SYNTHETIC_APP_TOKEN_2",
      std::chrono::system_clock::time_point{std::chrono::microseconds{
          static_cast<std::int64_t>(signed_in.wall.now_microseconds())}} +
          std::chrono::hours{24},
      account + 1);
  EXPECT_NE(&PushChannel::of(*user), &PushChannel::of(*other));
}

}  // namespace
}  // namespace users_test
