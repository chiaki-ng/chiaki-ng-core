#pragma once

#include "libchiaking/party_types.hpp"
#include "src/core/party/adapters/voice_visit/voice_visit_core.hpp"
#include "src/core/psn/party/division.hpp"
#include "src/core/psn/party/session_message.hpp"
#include "src/core/psn/rest/session_manager/party_sessions.hpp"
#include "src/core/users/adapters/push_channel.hpp"
#include "src/core/utils/text/base64.hpp"
#include "tests/support/enum_printing.hpp"
#include "tests/support/psn/fakes.hpp"
#include "tests/support/users/signed_in.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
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
constexpr std::string_view bridge_base =
    "https://m.np.playstation.com/api/rtcBridge";

class LockedHttp final : public pf::HttpProvider {
 public:
  LockedHttp(test_support::psn::FakeHttp& inner,
             pf::ThreadingProvider& threading)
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

  template <class Change>
  void locked(Change change) {
    pf::Lock lock{mutex_};
    change(inner_);
  }

  auto requests_to(std::string_view url) -> int {
    pf::Lock lock{mutex_};
    return inner_.requests_to(url);
  }

  auto request_to(std::string_view method, std::string_view url)
      -> std::optional<test_support::psn::Seen> {
    pf::Lock lock{mutex_};
    for (const auto& seen : inner_.seen)
      if (seen.method == method && seen.url == url) return seen;
    return std::nullopt;
  }

  auto bodies_of(std::string_view method, std::string_view fragment)
      -> std::vector<std::string> {
    pf::Lock lock{mutex_};
    std::vector<std::string> bodies;
    for (const auto& seen : inner_.seen)
      if (seen.method == method && seen.url.find(fragment) != std::string::npos)
        bodies.push_back(seen.body);
    return bodies;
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

class PushInbox {
 public:
  PushInbox(pf::ThreadingProvider& threading, const pf::ClockProvider& clock)
      : mutex_(threading), ready_(threading, clock) {}

  void push(std::string text) {
    pf::Lock lock{mutex_};
    messages_.emplace_back(std::move(text));
    ready_.notify_all();
  }

  void drop() {
    pf::Lock lock{mutex_};
    messages_.emplace_back(std::nullopt);
    ready_.notify_all();
  }

  auto take(const pf::StopToken& stop)
      -> libchiaking::Expected<std::string, pf::WebSocketError> {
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
    return std::move(*text);
  }

 private:
  pf::Mutex mutex_;
  pf::ConditionVariable ready_;
  std::deque<std::optional<std::string>> messages_;
};

class PushLine final : public pf::WebSocketConnection {
 public:
  explicit PushLine(PushInbox& inbox) : inbox_(inbox) {}

  auto receive(const pf::StopToken& stop)
      -> libchiaking::Expected<pf::WebSocketMessage,
                               pf::WebSocketError> override {
    auto text = inbox_.take(stop);
    if (!text) return libchiaking::unexpected(text.error());
    pf::WebSocketMessage message{};
    message.payload.assign(*text);
    return message;
  }

  auto close() -> libchiaking::Expected<void, pf::WebSocketError> override {
    return {};
  }

 private:
  PushInbox& inbox_;
};

class FakePush final : public pf::WebSocketProvider {
 public:
  explicit FakePush(PushInbox& inbox) : inbox_(inbox) {}

  auto connect(const pf::WebSocketRequest&, const pf::StopToken&)
      -> libchiaking::Expected<std::unique_ptr<pf::WebSocketConnection>,
                               pf::WebSocketFailure> override {
    ++connects;
    if (!enabled)
      return libchiaking::unexpected(pf::WebSocketError::unsupported);
    return std::unique_ptr<pf::WebSocketConnection>{
        std::make_unique<PushLine>(inbox_)};
  }

  std::atomic<bool> enabled{};
  std::atomic<int> connects{};

 private:
  PushInbox& inbox_;
};

class FakeConnection final : public pf::PeerConnection {
 public:
  FakeConnection(pf::ThreadingProvider& threading,
                 const pf::ClockProvider& clock)
      : mutex_(threading), ready_(threading, clock) {}

  ~FakeConnection() override { *gone = true; }

  FakeConnection(const FakeConnection&) = delete;
  auto operator=(const FakeConnection&) -> FakeConnection& = delete;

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
         .direction = lineless ? pf::PeerMediaDirection::receive_only
                               : pf::PeerMediaDirection::send_receive,
         .payload_type = 111,
         .ssrc = lineless ? 0U : own_ssrc},
        {.mid = "1",
         .direction = pf::PeerMediaDirection::receive_only,
         .payload_type = 111}};
  }

  auto offer(const pf::PeerOfferLine& line)
      -> libchiaking::Expected<pf::PeerAudioLine,
                               pf::PeerConnectionError> override {
    pf::Lock lock{mutex_};
    labels.push_back(line.channel_label);
    events_.push_back(pf::PeerOfferReady{.sdp = "direct-offer-sdp"});
    ready_.notify_all();
    return pf::PeerAudioLine{.mid = "0",
                             .direction = pf::PeerMediaDirection::send_receive,
                             .payload_type = line.payload_type,
                             .ssrc = direct_ssrc,
                             .clock_rate = line.clock_rate};
  }

  auto accept_answer(std::string_view sdp)
      -> libchiaking::Expected<void, pf::PeerConnectionError> override {
    pf::Lock lock{mutex_};
    answers.emplace_back(sdp);
    return {};
  }

  auto add_candidate(std::string_view candidate)
      -> libchiaking::Expected<void, pf::PeerConnectionError> override {
    pf::Lock lock{mutex_};
    candidates.emplace_back(candidate);
    return {};
  }

  auto send_audio(std::string_view mid, std::span<const std::byte> frame,
                  std::uint32_t timestamp, std::uint8_t)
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

  auto open_channel_with(std::string_view label, bool,
                         std::optional<std::uint32_t>)
      -> libchiaking::Expected<std::uint16_t,
                               pf::PeerConnectionError> override {
    pf::Lock lock{mutex_};
    labels.emplace_back(label);
    return static_cast<std::uint16_t>(bridge_stream + 2 * labels.size());
  }

  auto send_message(std::uint16_t stream, std::span<const std::byte> data,
                    bool binary)
      -> libchiaking::Expected<void, pf::PeerConnectionError> override {
    pf::Lock lock{mutex_};
    const std::string text(reinterpret_cast<const char*>(data.data()),
                           data.size());
    sent.push_back(text);
    messages.push_back(Sent{.stream = stream, .binary = binary, .text = text});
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

  auto next_event(const pf::StopToken& stop, std::chrono::milliseconds timeout)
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
    *gone = true;
  }

  void push_all(std::vector<pf::PeerEvent> events) {
    pf::Lock lock{mutex_};
    for (auto& event : events) events_.push_back(std::move(event));
    ready_.notify_all();
  }

  void push(pf::PeerEvent event) {
    pf::Lock lock{mutex_};
    events_.push_back(std::move(event));
    ready_.notify_all();
  }

  auto sent_copy() -> std::vector<std::string> {
    pf::Lock lock{mutex_};
    return sent;
  }

  struct Sent {
    std::uint16_t stream{};
    bool binary{};
    std::string text;
  };

  auto messages_on(std::uint16_t stream) -> std::vector<Sent> {
    pf::Lock lock{mutex_};
    std::vector<Sent> found;
    for (const auto& message : messages)
      if (message.stream == stream) found.push_back(message);
    return found;
  }

  auto answer_count() -> std::size_t {
    pf::Lock lock{mutex_};
    return answers.size();
  }

  auto labels_copy() -> std::vector<std::string> {
    pf::Lock lock{mutex_};
    return labels;
  }

  auto audio_sent() -> std::size_t {
    pf::Lock lock{mutex_};
    return timestamps.size();
  }

  static auto bytes(std::string_view text) -> std::vector<std::byte> {
    std::vector<std::byte> result(text.size());
    std::memcpy(result.data(), text.data(), text.size());
    return result;
  }

  static constexpr std::uint16_t bridge_stream = 1;
  static constexpr std::uint32_t own_ssrc = 99;
  static constexpr std::uint32_t direct_ssrc = 77;
  std::vector<std::string> offers;
  std::vector<std::string> answers;
  std::vector<std::string> candidates;
  std::vector<std::string> labels;
  std::vector<std::string> sent;
  std::vector<Sent> messages;
  std::vector<std::uint32_t> timestamps;
  bool closed{};
  bool lineless{};
  std::shared_ptr<std::atomic<bool>> gone =
      std::make_shared<std::atomic<bool>>(false);

 private:
  pf::Mutex mutex_;
  pf::ConditionVariable ready_;
  std::deque<pf::PeerEvent> events_;
};

class FakePeers final : public pf::PeerConnectionProvider {
 public:
  FakePeers(pf::ThreadingProvider& threading, const pf::ClockProvider& clock)
      : threading_(threading), clock_(clock), mutex_(threading) {}

  auto open(const pf::PeerConnectionProfile& profile)
      -> libchiaking::Expected<std::unique_ptr<pf::PeerConnection>,
                               pf::PeerConnectionError> override {
    EXPECT_EQ(profile.ice_servers.size(), 1U);
    auto made = std::make_unique<FakeConnection>(threading_, clock_);
    pf::Lock lock{mutex_};
    made->lineless = lineless_answers;
    connection = made.get();
    opened.push_back(made.get());
    gone_.push_back(made->gone);
    return std::unique_ptr<pf::PeerConnection>{std::move(made)};
  }

  auto count() -> std::size_t {
    pf::Lock lock{mutex_};
    return opened.size();
  }

  auto at(std::size_t index) -> FakeConnection* {
    pf::Lock lock{mutex_};
    return index < opened.size() ? opened[index] : nullptr;
  }

  auto closed(std::size_t index) -> bool {
    pf::Lock lock{mutex_};
    return index < gone_.size() && *gone_[index];
  }

  FakeConnection* connection{};
  std::vector<FakeConnection*> opened;
  bool lineless_answers{};

 private:
  pf::ThreadingProvider& threading_;
  const pf::ClockProvider& clock_;
  pf::Mutex mutex_;
  std::vector<std::shared_ptr<std::atomic<bool>>> gone_;
};

class LockedLog final : public pf::DiagnosticsProvider {
 public:
  explicit LockedLog(pf::ThreadingProvider& threading) : mutex_(threading) {}

  void write(pf::LogRecord record) noexcept override {
    try {
      pf::Lock lock{mutex_};
      lines_.emplace_back(record.message);
    } catch (...) {
    }
  }

  auto contains(std::string_view needle) -> bool {
    pf::Lock lock{mutex_};
    return std::ranges::any_of(lines_, [needle](const std::string& line) {
      return line.find(needle) != std::string::npos;
    });
  }

 private:
  pf::Mutex mutex_;
  std::vector<std::string> lines_;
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
    int peak = 0;
    for (const auto sample : samples)
      peak = std::max(peak, std::abs(static_cast<int>(sample)));
    peaks.push_back(peak);
    ++played;
    changed_.notify_all();
  }

  auto wait_for_stage(VoiceChatStage stage) -> bool {
    pf::Lock lock{mutex_};
    return changed_.wait_for(lock, std::chrono::seconds{10}, [&] {
      return !statuses.empty() && statuses.back().stage == stage;
    });
  }

  auto wait_for_playback(int after = 0) -> bool {
    pf::Lock lock{mutex_};
    return changed_.wait_for(lock, std::chrono::seconds{10},
                             [&] { return played > after; });
  }

  auto played_count() -> int {
    pf::Lock lock{mutex_};
    return played;
  }

  auto peaks_copy() -> std::vector<int> {
    pf::Lock lock{mutex_};
    return peaks;
  }

  std::vector<int> peaks;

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

inline auto signalling_sent(LockedHttp& http) -> std::vector<std::string> {
  std::vector<std::string> texts;
  for (const auto& body : http.bodies_of("POST", "/party-1/customMessage")) {
    const auto start = body.find("ver=");
    if (start == std::string::npos) continue;
    const auto end = body.find('"', start);
    const auto packet = libchiaking::psn::rest::PartySessions::packet_of(
        "miranda:12", std::string_view{body}.substr(start, end - start));
    if (!packet) continue;
    texts.emplace_back(reinterpret_cast<const char*>(packet->data().data()),
                       packet->data().size());
  }
  return texts;
}

inline auto party_push(std::uint64_t from, std::uint32_t sequence,
                       libchiaking::psn::party::DivisionType type,
                       std::string_view text) -> std::string {
  namespace wire = libchiaking::psn::party;
  const auto pieces = wire::Division::split(type, text);
  EXPECT_TRUE(pieces && pieces->size() == 1U);
  if (!pieces || pieces->empty()) return {};
  const auto& piece = pieces->front();
  auto packet = wire::SessionMessage::create(
      wire::PartyMember{.account_id = from,
                        .platform = wire::party_platform_ps5},
      sequence, wire::SessionMessage::signalling_data_type,
      std::as_bytes(std::span{piece}));
  EXPECT_TRUE(packet);
  if (!packet) return {};
  const auto bytes = packet->bytes();
  return R"({"dataType":"psn:sessionManager:sys:v2:ps:customMessage:noSeq:created",)"
         R"("body":{"data":{"sessionId":"party-1","customMessage":{)"
         R"("channel":"miranda:12","payload":"ver=1.0, type=binary, body=)" +
         libchiaking::text::base64::encode(
             bytes, libchiaking::text::base64::Alphabet::standard) +
         R"("}}}})";
}

inline auto party_event(std::string_view data_type) -> std::string {
  return R"({"dataType":")" + std::string{data_type} +
         R"(","body":{"data":{"sessionId":"party-1"}}})";
}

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
        "GET", std::string{sessions} + "?view=v3",
        {Reply{
            200,
            R"({"v2PartySessions":[{"sessionId":"party-1","members":[)"
            R"({"accountId":"1234567890123456789","platform":"MOBILE_APP","onlineId":"player"},)"
            R"({"accountId":"42","platform":"PS5","onlineId":"host","customData4":")" +
                ps5_data +
                R"("}],"bridges":[{"bridgeId":"b-1","bridgeToken":"tok"}]}]})"}});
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
    libchiaking::users::PushChannel::of(*user).use_timings(
        {.first_pause = std::chrono::milliseconds{20},
         .longest_pause = std::chrono::milliseconds{80},
         .steady_after = std::chrono::seconds{60}});
    enable_push();
  }

  test_support::psn::FakeHttp fake;
  LockedHttp http{fake, test_support::process_threading()};
  test_support::users::SignedIn signed_in{http};
  PushInbox inbox{signed_in.threading, signed_in.steady};
  FakePush push{inbox};
  FakePeers peers{signed_in.threading, signed_in.steady};
  Recorder recorder{signed_in.threading, signed_in.steady};
  LockedLog log{signed_in.threading};
  std::shared_ptr<libchiaking::users::PsUser> user;
  libchiaking::party::direct_link::Timings timings{.offer_wait =
                                                       std::chrono::hours{1}};
  std::chrono::milliseconds push_wait{std::chrono::seconds{30}};
  libchiaking::party::VoiceChatOptions options{};

  auto ports() -> VoiceChat::Core::Ports {
    return VoiceChat::Core::Ports{.user = *user,
                                  .http = http,
                                  .websocket = push,
                                  .peers = peers,
                                  .threading = signed_in.threading,
                                  .clock = signed_in.steady,
                                  .random = signed_in.random,
                                  .log = &log,
                                  .direct_timings = timings,
                                  .push_wait = push_wait,
                                  .options = options};
  }

  void enable_push() {
    answer("GET",
           "https://mobile-pushcl.np.communication.playstation.net/np/"
           "serveraddr?version=2.1&fields=keepAliveStatus&"
           "keepAliveStatusType=3",
           {Reply{200, R"({"fqdn":"push.example.net"})"}});
    push.enabled = true;
  }

  auto visit() -> std::unique_ptr<VoiceChat::Core> {
    return std::make_unique<VoiceChat::Core>(ports(), "party-1", recorder);
  }

  void accept_new_party(std::function<void()> during = {}) {
    Reply created{
        201,
        R"({"v2PartySessions":[{"sessionId":"party-1","createdTimestamp":"1",)"
        R"("members":[{"accountId":"1234567890123456789","onlineId":"player",)"
        R"("platform":"MOBILE_APP","deviceUniqueId":"d-me","joinOrder":1}],)"
        R"("bottiEnabled":false}]})"};
    created.during = std::move(during);
    fake.on("POST", std::string{sessions}, {std::move(created)});
  }

  void answer(std::string_view method, const std::string& url,
              std::vector<Reply> replies) {
    http.locked([&](test_support::psn::FakeHttp& inner) {
      for (auto& rule : inner.rules)
        if (rule.method == method && rule.url == url) {
          rule.replies = {replies.begin(), replies.end()};
          return;
        }
      inner.on(std::string{method}, url, std::move(replies));
    });
  }

  void enable_push_with(std::function<void()> during) {
    Reply server{200, R"({"fqdn":"push.example.net"})"};
    server.during = std::move(during);
    answer("GET",
           "https://mobile-pushcl.np.communication.playstation.net/np/"
           "serveraddr?version=2.1&fields=keepAliveStatus&"
           "keepAliveStatusType=3",
           {std::move(server)});
    push.enabled = true;
  }

  auto new_party() -> std::unique_ptr<VoiceChat::Core> {
    return std::make_unique<VoiceChat::Core>(ports(), recorder);
  }
};

}  // namespace party_test
