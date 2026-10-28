#pragma once

#include "libchiaking/party_types.hpp"
#include "src/core/party/adapters/voice_visit/voice_visit_core.hpp"
#include "src/core/utils/text/base64.hpp"
#include "tests/support/enum_printing.hpp"
#include "tests/support/psn/fakes.hpp"
#include "tests/support/users/signed_in.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace party_test {

namespace pf = libchiaking::platform;
using libchiaking::party::VoiceChat;
using libchiaking::party::VoiceChatListener;
using libchiaking::party::VoiceChatStage;
using libchiaking::party::VoiceChatStatus;
using test_support::psn::Reply;

constexpr std::uint64_t account = 1234567890123456789ULL;
constexpr std::string_view app_token = "SYNTHETIC_APP_TOKEN";
constexpr std::string_view sessions =
    "https://m.np.playstation.com/api/sessionManager/v2/partySessions";
constexpr std::string_view bridge_base = "https://rtc.example.net/rtcBridge";

class LockedHttp final : public pf::HttpProvider {
 public:
  LockedHttp(test_support::psn::FakeHttp& inner, pf::ThreadingProvider& threading)
      : inner_(inner), mutex_(threading) {}

  auto perform(const pf::HttpRequest& request, const pf::StopToken& stop)
      -> libchiaking::Expected<pf::HttpResponse, pf::HttpError> override {
    pf::Lock lock{mutex_};
    return inner_.perform(request, stop);
  }

  auto count(std::string_view fragment) -> int {
    pf::Lock lock{mutex_};
    return inner_.count(fragment);
  }

  auto body_of(std::string_view method, std::string_view fragment)
      -> std::string {
    pf::Lock lock{mutex_};
    for (const auto& seen : inner_.seen)
      if (seen.method == method && seen.url.find(fragment) != std::string::npos)
        return seen.body;
    return {};
  }

 private:
  test_support::psn::FakeHttp& inner_;
  pf::Mutex mutex_;
};

class NoPush final : public pf::WebSocketProvider {
 public:
  auto connect(const pf::WebSocketRequest&, const pf::StopToken&)
      -> libchiaking::Expected<std::unique_ptr<pf::WebSocketConnection>,
                               pf::WebSocketError> override {
    return libchiaking::unexpected(pf::WebSocketError::unsupported);
  }
};

class FakeConnection final : public pf::PeerConnection {
 public:
  FakeConnection(pf::ThreadingProvider& threading,
                 const pf::ClockProvider& clock)
      : mutex_(threading), ready_(threading, clock) {}

  auto answer(std::string_view sdp)
      -> libchiaking::Expected<std::vector<pf::PeerAudioLine>,
                               pf::PeerConnectionError> override {
    pf::Lock lock{mutex_};
    offers.emplace_back(sdp);
    events_.push_back(pf::PeerAnswerReady{.sdp = "answer-sdp"});
    if (offers.size() == 1)
      events_.push_back(
          pf::PeerChannelOpened{.stream = bridge_stream, .label = "bridge"});
    ready_.notify_all();
    return std::vector<pf::PeerAudioLine>{
        {.mid = "0",
         .direction = pf::PeerMediaDirection::send_receive,
         .payload_type = 111,
         .ssrc = own_ssrc},
        {.mid = "1",
         .direction = pf::PeerMediaDirection::receive_only,
         .payload_type = 111}};
  }

  auto send_audio(std::string_view mid, std::span<const std::byte> frame,
                  std::uint32_t timestamp)
      -> libchiaking::Expected<void, pf::PeerConnectionError> override {
    pf::Lock lock{mutex_};
    EXPECT_EQ(mid, "0");
    EXPECT_FALSE(frame.empty());
    timestamps.push_back(timestamp);
    return {};
  }

  auto open_channel(std::string_view label, std::string_view)
      -> libchiaking::Expected<std::uint16_t,
                               pf::PeerConnectionError> override {
    pf::Lock lock{mutex_};
    labels.emplace_back(label);
    return label == "bridge" ? bridge_stream
                             : static_cast<std::uint16_t>(bridge_stream + 2);
  }

  auto send_message(std::uint16_t stream, std::span<const std::byte> data, bool)
      -> libchiaking::Expected<void, pf::PeerConnectionError> override {
    pf::Lock lock{mutex_};
    const std::string text(reinterpret_cast<const char*>(data.data()),
                           data.size());
    sent.push_back(text);
    if (stream == bridge_stream) {
      const auto at = text.find(R"("id":)");
      EXPECT_NE(at, std::string::npos);
      const auto id = text.substr(at + 5, text.find(',', at) - at - 5);
      events_.push_back(pf::PeerChannelMessage{
          .stream = bridge_stream,
          .data = bytes(R"({"category":"response","id":)" + id + "}")});
      ready_.notify_all();
    }
    return {};
  }

  auto next_event(const pf::StopToken& stop,
                  std::chrono::milliseconds timeout)
      -> libchiaking::Expected<std::optional<pf::PeerEvent>,
                               pf::PeerConnectionError> override {
    pf::Lock lock{mutex_};
    static_cast<void>(ready_.wait_for(lock, timeout, stop,
                                      [this] { return !events_.empty(); }));
    if (events_.empty()) return std::optional<pf::PeerEvent>{};
    auto event = std::move(events_.front());
    events_.pop_front();
    return std::optional<pf::PeerEvent>{std::move(event)};
  }

  void interrupt() noexcept override { ready_.notify_all(); }

  void close() noexcept override {
    pf::Lock lock{mutex_};
    closed = true;
  }

  void push(pf::PeerEvent event) {
    pf::Lock lock{mutex_};
    events_.push_back(std::move(event));
    ready_.notify_all();
  }

  static auto bytes(std::string_view text) -> std::vector<std::byte> {
    std::vector<std::byte> result(text.size());
    std::memcpy(result.data(), text.data(), text.size());
    return result;
  }

  static constexpr std::uint16_t bridge_stream = 1;
  static constexpr std::uint32_t own_ssrc = 99;
  std::vector<std::string> offers;
  std::vector<std::string> labels;
  std::vector<std::string> sent;
  std::vector<std::uint32_t> timestamps;
  bool closed{};

 private:
  pf::Mutex mutex_;
  pf::ConditionVariable ready_;
  std::deque<pf::PeerEvent> events_;
};

class FakePeers final : public pf::PeerConnectionProvider {
 public:
  FakePeers(pf::ThreadingProvider& threading, const pf::ClockProvider& clock)
      : threading_(threading), clock_(clock) {}

  auto open(const pf::PeerConnectionProfile& profile)
      -> libchiaking::Expected<std::unique_ptr<pf::PeerConnection>,
                               pf::PeerConnectionError> override {
    EXPECT_EQ(profile.ice_servers.size(), 1U);
    auto made = std::make_unique<FakeConnection>(threading_, clock_);
    connection = made.get();
    return std::unique_ptr<pf::PeerConnection>{std::move(made)};
  }

  FakeConnection* connection{};

 private:
  pf::ThreadingProvider& threading_;
  const pf::ClockProvider& clock_;
};

class Recorder final : public VoiceChatListener {
 public:
  Recorder(pf::ThreadingProvider& threading, const pf::ClockProvider& clock)
      : mutex_(threading), changed_(threading, clock) {}

  void on_status(const VoiceChatStatus& status) override {
    pf::Lock lock{mutex_};
    statuses.push_back(status);
    changed_.notify_all();
  }

  void on_playback(std::span<const std::int16_t> samples) override {
    pf::Lock lock{mutex_};
    EXPECT_EQ(samples.size(), VoiceChat::samples_per_frame);
    ++played;
    changed_.notify_all();
  }

  auto wait_for_stage(VoiceChatStage stage) -> bool {
    pf::Lock lock{mutex_};
    return changed_.wait_for(lock, std::chrono::seconds{10}, [&] {
      return !statuses.empty() && statuses.back().stage == stage;
    });
  }

  auto wait_for_playback() -> bool {
    pf::Lock lock{mutex_};
    return changed_.wait_for(lock, std::chrono::seconds{10},
                             [&] { return played > 0; });
  }

  auto last() -> VoiceChatStatus {
    pf::Lock lock{mutex_};
    return statuses.back();
  }

  std::vector<VoiceChatStatus> statuses;
  int played{};

 private:
  pf::Mutex mutex_;
  pf::ConditionVariable changed_;
};

template <class Ready>
inline auto eventually(pf::ThreadingProvider& threading,
                const pf::ClockProvider& clock, Ready ready) -> bool {
  pf::Sleeper sleeper{threading, clock};
  for (int tries = 0; tries < 500 && !ready(); ++tries)
    static_cast<void>(sleeper.sleep_for(std::chrono::milliseconds{10}));
  return ready();
}

inline auto member_data(std::string_view text) -> std::string {
  return libchiaking::text::base64::encode(
      std::as_bytes(std::span{text}),
      libchiaking::text::base64::Alphabet::standard);
}

struct Rig {
  Rig() {
    const auto ps5_data =
        member_data(R"(["","","1","0","6.2.0","0","0","0","b-1\np-ps5",""])");
    fake.on("POST", std::string{sessions} + "/party-1/members",
            {Reply{200, "{}"}});
    fake.on(
        "GET", std::string{sessions} + "?view=v2",
        {Reply{
            200,
            R"({"v2PartySessions":[{"sessionId":"party-1","members":[)"
            R"({"accountId":"1234567890123456789","platform":"MOBILE_APP","onlineId":"player"},)"
            R"({"accountId":"42","platform":"PS5","onlineId":"host","customData4":")" +
                ps5_data +
                R"("}],"bridges":[{"bridgeId":"b-1","bridgeToken":"tok"}]}]})"}});
    fake.on("GET",
            "https://asm.np.community.playstation.net/asm/v1/apps/me/baseUrls/"
            "rtcBridge",
            {Reply{200, R"({"url":"https://rtc.example.net/rtcBridge"})"}});
    fake.on(
        "POST",
        std::string{bridge_base} +
            "/v1/bridges/b-1/peers?allow_duid_duplication=true&g=2",
        {Reply{
            200,
            R"({"peer":{"peerId":"p-me","offer":{"sdp":"offer-sdp","mids":[)"
            R"({"mid":"0","peerId":"p-me"},{"mid":"1","peerId":"p-ps5"}]}}})"}});
    fake.on("POST",
            std::string{bridge_base} + "/v1/bridges/b-1/peers/p-me/answer",
            {Reply{204, ""}});
    fake.on("DELETE", std::string{bridge_base} + "/v1/bridges/b-1/peers/p-me",
            {Reply{204, ""}});
    fake.on("PATCH", std::string{sessions} + "/party-1/members/me",
            {Reply{204, ""}});
    fake.on("POST", std::string{sessions} + "/party-1/customMessage",
            {Reply{204, ""}});
    fake.on("DELETE",
            std::string{sessions} + "/party-1/members/1234567890123456789",
            {Reply{204, ""}});
    user = signed_in.as(
        "np", app_token,
        std::chrono::system_clock::time_point{std::chrono::microseconds{
            static_cast<std::int64_t>(signed_in.wall.now_microseconds())}} +
            std::chrono::hours{24},
        account);
  }

  test_support::psn::FakeHttp fake;
  test_support::users::SignedIn signed_in{fake};
  LockedHttp http{fake, signed_in.threading};
  NoPush push;
  FakePeers peers{signed_in.threading, signed_in.steady};
  Recorder recorder{signed_in.threading, signed_in.steady};
  std::shared_ptr<libchiaking::users::PsUser> user;

  auto ports() -> VoiceChat::Core::Ports {
    return VoiceChat::Core::Ports{.user = *user,
                                  .http = http,
                                  .websocket = push,
                                  .peers = peers,
                                  .threading = signed_in.threading,
                                  .clock = signed_in.steady,
                                  .random = signed_in.random,
                                  .log = nullptr};
  }

  auto visit() -> std::unique_ptr<VoiceChat::Core> {
    return std::make_unique<VoiceChat::Core>(ports(), "party-1", recorder);
  }
};

}  // namespace party_test
