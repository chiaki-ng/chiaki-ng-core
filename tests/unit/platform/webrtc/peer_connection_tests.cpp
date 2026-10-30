#include "tests/support/enum_printing.hpp"

#include <libchiaking/platform/default.hpp>
#include <libchiaking/platform/webrtc/provider.hpp>

#include <gtest/gtest.h>
#include <rtc/rtc.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace platform_webrtc_test {
namespace {

namespace pf = libchiaking::platform;

pf::DefaultThreadingProvider threading;
pf::SteadyClock steady;
pf::Sleeper sleeper{threading, steady};

auto now() -> std::chrono::microseconds {
  return std::chrono::microseconds{
      static_cast<std::int64_t>(steady.now_microseconds())};
}

constexpr std::uint32_t offerer_ssrc = 0x1234u;
constexpr int opus_type = 111;

auto bytes(std::string_view text) -> std::vector<std::byte> {
  std::vector<std::byte> result(text.size());
  std::memcpy(result.data(), text.data(), text.size());
  return result;
}

template <class Wanted>
auto wait_for(pf::PeerConnection& connection) -> Wanted {
  const auto deadline = now() + std::chrono::seconds{10};
  while (now() < deadline) {
    auto event = connection.next_event({}, std::chrono::milliseconds{100});
    EXPECT_TRUE(event);
    if (!event || !*event) continue;
    if (auto* wanted = std::get_if<Wanted>(&**event)) return std::move(*wanted);
  }
  ADD_FAILURE() << "the event did not arrive";
  return {};
}

auto wait_connected(pf::PeerConnection& connection) -> void {
  const auto deadline = now() + std::chrono::seconds{10};
  while (now() < deadline) {
    auto event = connection.next_event({}, std::chrono::milliseconds{100});
    EXPECT_TRUE(event);
    if (!event || !*event) continue;
    if (auto* state = std::get_if<pf::PeerStateChanged>(&**event);
        state && state->state == pf::PeerConnectionState::connected)
      return;
  }
  ADD_FAILURE() << "the connection did not come up";
}

template <class Ready>
auto wait_until(Ready ready, const char* what) -> void {
  const auto deadline = now() + std::chrono::seconds{10};
  while (!ready() && now() < deadline)
    sleeper.sleep_for(std::chrono::milliseconds{10});
  EXPECT_TRUE(ready()) << "timed out waiting for " << what;
}

struct Offerer {
  std::shared_ptr<rtc::PeerConnection> peer =
      std::make_shared<rtc::PeerConnection>(rtc::Configuration{});
  std::shared_ptr<rtc::Track> track;
  std::shared_ptr<rtc::DataChannel> channel;
  std::atomic<bool> gathered{};
  std::atomic<bool> got_message{};
  std::atomic<bool> got_audio{};
  std::atomic<std::uint32_t> audio_ssrc{};
  std::string message;
  std::vector<std::byte> audio;
  std::shared_ptr<rtc::DataChannel> answered_channel;
  std::atomic<bool> got_answered_channel{};

  Offerer() {
    rtc::Description::Audio media{"0", rtc::Description::Direction::SendRecv};
    media.addOpusCodec(opus_type);
    media.addSSRC(offerer_ssrc, "offerer", "theirs", "their-track");
    track = peer->addTrack(media);
    auto config = std::make_shared<rtc::RtpPacketizationConfig>(
        offerer_ssrc, "offerer", opus_type, 48000);
    track->setMediaHandler(std::make_shared<rtc::OpusRtpPacketizer>(config));
    track->onMessage(
        [this](rtc::binary packet) {
          if (rtc::IsRtcp(packet) || packet.size() <= sizeof(rtc::RtpHeader))
            return;
          const auto* header =
              reinterpret_cast<const rtc::RtpHeader*>(packet.data());
          const auto offset = static_cast<std::size_t>(
              header->getBody() - reinterpret_cast<const char*>(packet.data()));
          audio.assign(packet.begin() + static_cast<std::ptrdiff_t>(offset),
                       packet.end());
          audio_ssrc = header->ssrc();
          got_audio = true;
        },
        nullptr);
    channel = peer->createDataChannel("bridge");
    channel->onMessage([this](rtc::message_variant received) {
      if (auto* text = std::get_if<std::string>(&received)) {
        message = *text;
        got_message = true;
      }
    });
    peer->onDataChannel([this](std::shared_ptr<rtc::DataChannel> incoming) {
      answered_channel = std::move(incoming);
      got_answered_channel = true;
    });
    peer->onGatheringStateChange(
        [this](rtc::PeerConnection::GatheringState state) {
          if (state == rtc::PeerConnection::GatheringState::Complete)
            gathered = true;
        });
    peer->setLocalDescription();
  }

  auto offer() -> std::string {
    wait_until(
        [this] {
          return peer->gatheringState() ==
                 rtc::PeerConnection::GatheringState::Complete;
        },
        "the offer");
    return std::string(*peer->localDescription());
  }
};

TEST(PeerConnection, AnswersAnOfferAndCarriesAudioAndMessages) {
  auto provider = pf::make_peer_connection_provider(threading, steady);
  ASSERT_TRUE(provider);
  auto opened =
      provider->open(pf::PeerConnectionProfile{.media_name = "chiaki"});
  ASSERT_TRUE(opened);
  auto& connection = **opened;
  Offerer offerer;

  const auto own = connection.open_channel("own", "");
  ASSERT_TRUE(own);
  EXPECT_EQ(*own % 2, 0);
  auto lines = connection.answer(offerer.offer());
  ASSERT_TRUE(lines);
  ASSERT_EQ(lines->size(), 1U);
  const auto line = lines->front();
  EXPECT_EQ(line.mid, "0");
  EXPECT_EQ(line.direction, pf::PeerMediaDirection::send_receive);
  EXPECT_EQ(line.payload_type, opus_type);
  EXPECT_NE(line.ssrc, 0U);
  EXPECT_EQ(connection.answer("v=0").error(),
            pf::PeerConnectionError::invalid_description);

  const auto answer = wait_for<pf::PeerAnswerReady>(connection);
  EXPECT_NE(answer.sdp.find("a=ssrc:" + std::to_string(line.ssrc)),
            std::string::npos);
  EXPECT_EQ(answer.sdp.find("their-track"), std::string::npos);
  offerer.peer->setRemoteDescription(rtc::Description(answer.sdp, "answer"));
  wait_connected(connection);

  auto opened_first = wait_for<pf::PeerChannelOpened>(connection);
  auto opened_second = wait_for<pf::PeerChannelOpened>(connection);
  if (opened_first.label != "bridge") std::swap(opened_first, opened_second);
  const auto channel = opened_first;
  EXPECT_EQ(channel.label, "bridge");
  EXPECT_EQ(opened_second.label, "own");
  EXPECT_EQ(opened_second.stream, *own);
  wait_until([&] { return offerer.got_answered_channel.load(); },
             "the answered channel");
  ASSERT_NE(offerer.answered_channel, nullptr);
  EXPECT_EQ(offerer.answered_channel->label(), "own");
  wait_until([&] { return offerer.channel->isOpen(); }, "the offered channel");
  offerer.channel->send(std::string{"hello"});
  const auto received = wait_for<pf::PeerChannelMessage>(connection);
  EXPECT_EQ(received.stream, channel.stream);
  EXPECT_FALSE(received.binary);
  EXPECT_EQ(received.data, bytes("hello"));
  EXPECT_TRUE(connection.send_message(channel.stream, bytes("world"), false));
  wait_until([&] { return offerer.got_message.load(); }, "the reply");
  EXPECT_EQ(offerer.message, "world");

  wait_until([&] { return offerer.track->isOpen(); }, "the offered track");
  const auto frame = bytes("opus");
  offerer.track->sendFrame(reinterpret_cast<const rtc::byte*>(frame.data()),
                           frame.size(), rtc::FrameInfo{960});
  const auto packet = wait_for<pf::PeerMediaPacket>(connection);
  EXPECT_EQ(packet.mid, "0");
  EXPECT_EQ(packet.ssrc, offerer_ssrc);
  EXPECT_EQ(packet.payload_type, opus_type);
  EXPECT_EQ(packet.timestamp, 960U);
  EXPECT_EQ(packet.payload, frame);

  const auto reply = bytes("voice");
  const auto deadline = now() + std::chrono::seconds{10};
  while (!offerer.got_audio && now() < deadline) {
    const auto sent = connection.send_audio("0", reply, 1920, 0x7F);
    EXPECT_TRUE(sent || sent.error() == pf::PeerConnectionError::invalid_state);
    sleeper.sleep_for(std::chrono::milliseconds{20});
  }
  ASSERT_TRUE(offerer.got_audio);
  EXPECT_EQ(offerer.audio_ssrc, line.ssrc);
  EXPECT_EQ(offerer.audio, reply);
  EXPECT_EQ(connection.send_audio("9", reply, 0, 0x7F).error(),
            pf::PeerConnectionError::invalid_argument);

  rtc::Description::Audio second{"2", rtc::Description::Direction::SendOnly};
  second.addOpusCodec(opus_type);
  second.addSSRC(offerer_ssrc + 1, "offerer");
  auto added = offerer.peer->addTrack(second);
  offerer.peer->setLocalDescription(rtc::Description::Type::Offer);
  wait_until(
      [&] {
        const auto local = offerer.peer->localDescription();
        return local &&
               std::string(*local).find("a=mid:2") != std::string::npos;
      },
      "the second offer");
  const auto renegotiated =
      connection.answer(std::string(*offerer.peer->localDescription()));
  ASSERT_TRUE(renegotiated);
  ASSERT_EQ(renegotiated->size(), 2U);
  EXPECT_EQ(renegotiated->front().ssrc, line.ssrc);
  EXPECT_EQ(renegotiated->back().mid, "2");
  EXPECT_EQ(renegotiated->back().direction,
            pf::PeerMediaDirection::receive_only);
  EXPECT_EQ(renegotiated->back().ssrc, 0U);
  const auto second_answer = wait_for<pf::PeerAnswerReady>(connection);
  offerer.peer->setRemoteDescription(
      rtc::Description(second_answer.sdp, "answer"));
  wait_until([&] { return added->isOpen(); }, "the second track");

  connection.close();
  const auto closed = wait_for<pf::PeerStateChanged>(connection);
  static_cast<void>(closed);
  EXPECT_EQ(connection.send_message(channel.stream, reply, true).error(),
            pf::PeerConnectionError::invalid_argument);
}

TEST(PeerConnection, AnnouncesAChannelReopenedOnTheStreamOfAClosedOne) {
  auto provider = pf::make_peer_connection_provider(threading, steady);
  ASSERT_TRUE(provider);
  auto opened =
      provider->open(pf::PeerConnectionProfile{.media_name = "chiaki"});
  ASSERT_TRUE(opened);
  auto& connection = **opened;
  Offerer offerer;
  ASSERT_TRUE(connection.answer(offerer.offer()));
  const auto answer = wait_for<pf::PeerAnswerReady>(connection);
  offerer.peer->setRemoteDescription(rtc::Description(answer.sdp, "answer"));
  wait_connected(connection);
  const auto bridge = wait_for<pf::PeerChannelOpened>(connection);
  EXPECT_EQ(bridge.label, "bridge");

  rtc::DataChannelInit init;
  init.id = 11;
  auto first = offerer.peer->createDataChannel("seat_0", init);
  const auto announced = wait_for<pf::PeerChannelOpened>(connection);
  EXPECT_EQ(announced.label, "seat_0");
  EXPECT_EQ(announced.stream, 11);
  first->close();
  EXPECT_EQ(wait_for<pf::PeerChannelClosed>(connection).stream, 11);
  wait_until([&] { return first->isClosed(); }, "the first channel to close");
  sleeper.sleep_for(std::chrono::milliseconds{200});

  auto again = offerer.peer->createDataChannel("seat_0", init);
  const auto reopened = wait_for<pf::PeerChannelOpened>(connection);
  EXPECT_EQ(reopened.label, "seat_0");
  EXPECT_EQ(reopened.stream, 11);
  wait_until([&] { return again->isOpen(); }, "the reopened channel");
  again->send(std::string{"hello"});
  const auto received = wait_for<pf::PeerChannelMessage>(connection);
  EXPECT_EQ(received.stream, 11);
  EXPECT_EQ(received.data, bytes("hello"));
  connection.close();
}

TEST(PeerConnection, OffersAndCarriesAudioAndMessages) {
  auto provider = pf::make_peer_connection_provider(threading, steady);
  ASSERT_TRUE(provider);
  auto offering = provider->open(pf::PeerConnectionProfile{.media_name = "a"});
  auto answering = provider->open(pf::PeerConnectionProfile{.media_name = "b"});
  ASSERT_TRUE(offering && answering);
  auto& offerer = **offering;
  auto& answerer = **answering;

  EXPECT_EQ(offerer.offer(pf::PeerOfferLine{}).error(),
            pf::PeerConnectionError::invalid_argument);
  const auto line = offerer.offer(pf::PeerOfferLine{
      .payload_type = 96, .clock_rate = 16000, .channel_label = "me_0"});
  ASSERT_TRUE(line);
  EXPECT_EQ(line->mid, "0");
  EXPECT_EQ(line->direction, pf::PeerMediaDirection::send_receive);
  EXPECT_NE(line->ssrc, 0U);
  EXPECT_EQ(offerer.offer(pf::PeerOfferLine{.channel_label = "x"}).error(),
            pf::PeerConnectionError::invalid_state);
  const auto offer = wait_for<pf::PeerOfferReady>(offerer);
  EXPECT_NE(offer.sdp.find("opus/16000/2"), std::string::npos);
  EXPECT_NE(offer.sdp.find("ssrc-audio-level"), std::string::npos);
  EXPECT_NE(offer.sdp.find("m=application"), std::string::npos);
  EXPECT_NE(offer.sdp.find("a=candidate:"), std::string::npos);

  const auto answered = answerer.answer(offer.sdp);
  ASSERT_TRUE(answered);
  ASSERT_EQ(answered->size(), 1U);
  EXPECT_EQ(answered->front().payload_type, 96);
  EXPECT_EQ(answered->front().clock_rate, 16000U);
  const auto answer = wait_for<pf::PeerAnswerReady>(answerer);
  ASSERT_TRUE(offerer.accept_answer(answer.sdp));
  EXPECT_EQ(offerer.accept_answer(answer.sdp).error(),
            pf::PeerConnectionError::invalid_state);
  wait_connected(offerer);
  wait_connected(answerer);

  const auto theirs = wait_for<pf::PeerChannelOpened>(answerer);
  EXPECT_EQ(theirs.label, "me_0");
  EXPECT_EQ(theirs.stream % 2, 1);
  const auto ours = wait_for<pf::PeerChannelOpened>(offerer);
  EXPECT_EQ(ours.stream, theirs.stream);
  const auto more = offerer.open_channel("me_1", "");
  ASSERT_TRUE(more);
  EXPECT_EQ(*more % 2, 1);
  EXPECT_NE(*more, ours.stream);
  EXPECT_TRUE(offerer.send_message(ours.stream, bytes("hello"), false));
  const auto received = wait_for<pf::PeerChannelMessage>(answerer);
  EXPECT_EQ(received.data, bytes("hello"));

  const auto voice = bytes("voice");
  const auto deadline = now() + std::chrono::seconds{10};
  std::optional<pf::PeerMediaPacket> heard;
  while (!heard && now() < deadline) {
    const auto sent = offerer.send_audio("0", voice, 960, 0x7F);
    EXPECT_TRUE(sent || sent.error() == pf::PeerConnectionError::invalid_state);
    auto event = answerer.next_event({}, std::chrono::milliseconds{20});
    if (event && *event)
      if (auto* packet = std::get_if<pf::PeerMediaPacket>(&**event))
        heard = std::move(*packet);
  }
  ASSERT_TRUE(heard);
  EXPECT_EQ(heard->ssrc, line->ssrc);
  EXPECT_EQ(heard->payload_type, 96);
  EXPECT_EQ(heard->payload, voice);
}

struct QuietLogger {
  QuietLogger() = default;
  QuietLogger(const QuietLogger&) = delete;
  auto operator=(const QuietLogger&) -> QuietLogger& = delete;
  ~QuietLogger() { rtc::InitLogger(rtc::LogLevel::None); }
};

TEST(PeerConnection, AcceptsSha1SignaturesOnlyOnTheConnectionThatAsks) {
  auto provider = pf::make_peer_connection_provider(threading, steady);
  ASSERT_TRUE(provider);
  static std::atomic<int> accepting{0};
  accepting = 0;
  rtc::InitLogger(rtc::LogLevel::Debug, [](rtc::LogLevel,
                                           const std::string& message) {
    if (message.find("Accepting SHA-1 DTLS signatures") != std::string::npos)
      ++accepting;
  });
  const QuietLogger quiet;
  auto offering = provider->open(pf::PeerConnectionProfile{
      .media_name = "a", .accept_sha1_signatures = true});
  auto answering = provider->open(pf::PeerConnectionProfile{.media_name = "b"});
  ASSERT_TRUE(offering && answering);
  auto& offerer = **offering;
  auto& answerer = **answering;

  ASSERT_TRUE(offerer.offer(pf::PeerOfferLine{
      .payload_type = 96, .clock_rate = 16000, .channel_label = "me_0"}));
  const auto offer = wait_for<pf::PeerOfferReady>(offerer);
  ASSERT_TRUE(answerer.answer(offer.sdp));
  const auto answer = wait_for<pf::PeerAnswerReady>(answerer);
  ASSERT_TRUE(offerer.accept_answer(answer.sdp));
  wait_connected(offerer);
  wait_connected(answerer);
  const auto opened = wait_for<pf::PeerChannelOpened>(answerer);
  EXPECT_EQ(opened.label, "me_0");
  EXPECT_EQ(accepting.load(), 1);
}

TEST(PeerConnection, RefusesBadProfilesAndOffers) {
  auto provider = pf::make_peer_connection_provider(threading, steady);
  ASSERT_TRUE(provider);
  auto refused = provider->open(pf::PeerConnectionProfile{
      .ice_servers = {"turn:relay.example:3478"}, .media_name = "chiaki"});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error(), pf::PeerConnectionError::invalid_argument);
  auto opened = provider->open(pf::PeerConnectionProfile{
      .ice_servers = {"stun:stn.np.community.playstation.net:3478"},
      .media_name = "chiaki"});
  ASSERT_TRUE(opened);
  auto unusable = (*opened)->answer("not a session description");
  ASSERT_FALSE(unusable);
  EXPECT_EQ(unusable.error(), pf::PeerConnectionError::invalid_description);
  auto idle = (*opened)->next_event({}, std::chrono::milliseconds{0});
  EXPECT_TRUE(idle);
}

TEST(PeerConnection, InterruptWakesAWaiter) {
  auto provider = pf::make_peer_connection_provider(threading, steady);
  ASSERT_TRUE(provider);
  auto opened =
      provider->open(pf::PeerConnectionProfile{.media_name = "chiaki"});
  ASSERT_TRUE(opened);
  auto& connection = **opened;
  auto waiter = pf::Thread::start(
      threading, "webrtc test", pf::ThreadRole::unspecified, [&connection] {
        auto woken = connection.next_event({}, std::chrono::seconds{30});
        EXPECT_TRUE(woken && !*woken);
      });
  ASSERT_TRUE(waiter);
  sleeper.sleep_for(std::chrono::milliseconds{50});
  const auto started = now();
  connection.interrupt();
  static_cast<void>(waiter->join());
  EXPECT_LT(now() - started, std::chrono::seconds{5});
}

}  // namespace
}  // namespace platform_webrtc_test
