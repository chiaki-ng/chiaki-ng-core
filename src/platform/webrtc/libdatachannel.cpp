#include "src/core/utils/containers/bounded_queue.hpp"

#include <libchiaking/platform/runtime/random_provider.hpp>
#include <libchiaking/platform/webrtc/provider.hpp>

#include <rtc/rtc.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <deque>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace libchiaking::platform {

class DataChannelPeerConnectionProvider final : public PeerConnectionProvider {
  static constexpr std::string_view opus_format = "opus";
  static constexpr std::uint32_t opus_clock_rate = 48000;
  static constexpr unsigned worker_threads = 2;

  class Inbox {
   public:
    Inbox(ThreadingProvider& threading, const ClockProvider& clock)
        : mutex_(threading),
          ready_(threading, clock),
          media_(peer_connection_media_capacity,
                 containers::BoundedQueue<
                     PeerMediaPacket>::WhenFull::shed_oldest) {}

    void post(PeerEvent event) {
      {
        Lock lock{mutex_};
        if (auto* packet = std::get_if<PeerMediaPacket>(&event))
          static_cast<void>(media_.push(std::move(*packet)));
        else
          control_.push_back(std::move(event));
      }
      ready_.notify_all();
    }

    void announce(const rtc::PeerConnection& peer) {
      {
        Lock lock{mutex_};
        if (announced_) return;
      }
      if (peer.gatheringState() !=
          rtc::PeerConnection::GatheringState::Complete)
        return;
      auto local = peer.localDescription();
      if (!local) return;
      {
        Lock lock{mutex_};
        if (announced_) return;
        announced_ = true;
        control_.push_back(PeerAnswerReady{.sdp = std::string(*local)});
      }
      ready_.notify_all();
    }

    void rearm() {
      Lock lock{mutex_};
      announced_ = false;
    }

    void interrupt() noexcept {
      {
        Lock lock{mutex_};
        interrupted_ = true;
      }
      ready_.notify_all();
    }

    auto take(const StopToken& stop, std::chrono::milliseconds timeout)
        -> Expected<std::optional<PeerEvent>, PeerConnectionError> {
      Lock lock{mutex_};
      const auto waiting = [&] {
        return !control_.empty() || !media_.empty() || interrupted_;
      };
      if (timeout > std::chrono::milliseconds::zero())
        static_cast<void>(ready_.wait_for(lock, timeout, stop, waiting));
      interrupted_ = false;
      if (stop.stop_requested())
        return unexpected(PeerConnectionError::cancelled);
      if (!control_.empty()) {
        auto event = std::move(control_.front());
        control_.pop_front();
        return std::optional<PeerEvent>{std::move(event)};
      }
      if (auto packet = media_.take())
        return std::optional<PeerEvent>{std::move(*packet)};
      return std::optional<PeerEvent>{};
    }

   private:
    Mutex mutex_;
    ConditionVariable ready_;
    std::deque<PeerEvent> control_;
    containers::BoundedQueue<PeerMediaPacket> media_;
    bool interrupted_{};
    bool announced_{};
  };

  struct SendingLine {
    std::shared_ptr<rtc::Track> track;
    std::shared_ptr<rtc::RtpPacketizationConfig> config;
  };

  class Channels : public std::enable_shared_from_this<Channels> {
   public:
    Channels(ThreadingProvider& threading, std::shared_ptr<Inbox> inbox)
        : inbox_(std::move(inbox)), mutex_(threading) {}

    void adopt(std::shared_ptr<rtc::DataChannel> channel) {
      const std::weak_ptr<Inbox> inbox = inbox_;
      const std::weak_ptr<rtc::DataChannel> weak = channel;
      const std::weak_ptr<Channels> self = weak_from_this();
      channel->onOpen([self, weak] {
        auto table = self.lock();
        auto open = weak.lock();
        if (table && open) table->announce(*open);
      });
      channel->onClosed([inbox, weak] {
        auto target = inbox.lock();
        auto closed = weak.lock();
        if (!target || !closed || !closed->stream()) return;
        target->post(PeerChannelClosed{.stream = *closed->stream()});
      });
      channel->onMessage([inbox, weak](rtc::message_variant message) {
        auto target = inbox.lock();
        auto open = weak.lock();
        if (!target || !open || !open->stream()) return;
        PeerChannelMessage received{.stream = *open->stream()};
        if (auto* bytes = std::get_if<rtc::binary>(&message)) {
          received.binary = true;
          received.data.assign(bytes->begin(), bytes->end());
        } else if (auto* text = std::get_if<std::string>(&message)) {
          received.data.resize(text->size());
          std::memcpy(received.data.data(), text->data(), text->size());
        } else {
          return;
        }
        target->post(std::move(received));
      });
      const auto stream = channel->stream();
      {
        Lock lock{mutex_};
        if (closed_ || !stream) return;
        open_.insert_or_assign(*stream, channel);
      }
      if (channel->isOpen()) announce(*channel);
    }

    void announce(rtc::DataChannel& channel) {
      const auto stream = channel.stream();
      if (!stream) return;
      {
        Lock lock{mutex_};
        if (closed_ || !announced_.insert(*stream).second) return;
      }
      inbox_->post(PeerChannelOpened{.stream = *stream,
                                     .label = channel.label(),
                                     .protocol = channel.protocol()});
    }

    auto find(std::uint16_t stream) -> std::shared_ptr<rtc::DataChannel> {
      Lock lock{mutex_};
      const auto found = open_.find(stream);
      return found == open_.end() ? nullptr : found->second;
    }

    void close() noexcept {
      std::map<std::uint16_t, std::shared_ptr<rtc::DataChannel>> channels;
      {
        Lock lock{mutex_};
        closed_ = true;
        channels.swap(open_);
      }
      try {
        for (auto& [stream, channel] : channels) channel->resetCallbacks();
      } catch (...) {
      }
    }

   private:
    std::shared_ptr<Inbox> inbox_;
    Mutex mutex_;
    std::map<std::uint16_t, std::shared_ptr<rtc::DataChannel>> open_;
    std::set<std::uint16_t> announced_;
    bool closed_{};
  };

  class Connection final : public PeerConnection {
   public:
    Connection(ThreadingProvider& threading, const ClockProvider& clock,
               PeerConnectionProfile profile)
        : profile_(std::move(profile)),
          inbox_(std::make_shared<Inbox>(threading, clock)),
          channels_(std::make_shared<Channels>(threading, inbox_)),
          mutex_(threading) {}

    Connection(const Connection&) = delete;
    auto operator=(const Connection&) -> Connection& = delete;

    ~Connection() override { close(); }

    [[nodiscard]] auto start() -> Expected<void, PeerConnectionError> {
      rtc::Configuration configuration;
      for (const auto& server : profile_.ice_servers) {
        if (!server.starts_with("stun:"))
          return unexpected(PeerConnectionError::invalid_argument);
        configuration.iceServers.emplace_back(server);
      }
      configuration.disableAutoNegotiation = true;
      try {
        peer_ = std::make_shared<rtc::PeerConnection>(configuration);
      } catch (const std::exception&) {
        return unexpected(PeerConnectionError::internal);
      }
      const std::weak_ptr<Inbox> inbox = inbox_;
      const std::weak_ptr<rtc::PeerConnection> weak_peer = peer_;
      peer_->onStateChange([inbox](rtc::PeerConnection::State state) {
        if (auto target = inbox.lock())
          target->post(PeerStateChanged{.state = translated(state)});
      });
      peer_->onGatheringStateChange(
          [inbox, weak_peer](rtc::PeerConnection::GatheringState state) {
            if (state != rtc::PeerConnection::GatheringState::Complete) return;
            auto target = inbox.lock();
            auto peer = weak_peer.lock();
            if (target && peer) target->announce(*peer);
          });
      const std::weak_ptr<Channels> channels = channels_;
      peer_->onDataChannel(
          [channels](std::shared_ptr<rtc::DataChannel> channel) {
            if (auto table = channels.lock()) table->adopt(std::move(channel));
          });
      return {};
    }

    auto answer(std::string_view sdp)
        -> Expected<std::vector<PeerAudioLine>, PeerConnectionError> override {
      Lock lock{mutex_};
      if (!peer_ || closed_)
        return unexpected(PeerConnectionError::invalid_state);
      std::optional<rtc::Description> offer;
      try {
        offer.emplace(std::string(sdp), rtc::Description::Type::Offer);
      } catch (const std::exception&) {
        return unexpected(PeerConnectionError::invalid_description);
      }
      std::vector<PeerAudioLine> lines;
      try {
        for (int index = 0; index < offer->mediaCount(); ++index) {
          auto entry = offer->media(index);
          auto* const* media = std::get_if<rtc::Description::Media*>(&entry);
          if (media == nullptr || (*media)->type() != "audio") continue;
          if (const auto known = lines_.find((*media)->mid());
              known != lines_.end()) {
            lines.push_back(known->second);
            continue;
          }
          auto line = accept(**media);
          if (!line) continue;
          lines_.emplace(line->mid, *line);
          lines.push_back(std::move(*line));
        }
        if (lines.empty() && !offer->hasApplication())
          return unexpected(PeerConnectionError::invalid_description);
        inbox_->rearm();
        peer_->setRemoteDescription(*offer);
        peer_->setLocalDescription(rtc::Description::Type::Answer);
        inbox_->announce(*peer_);
      } catch (const std::exception&) {
        return unexpected(PeerConnectionError::invalid_description);
      }
      answered_ = true;
      return lines;
    }

    auto send_audio(std::string_view mid, std::span<const std::byte> frame,
                    std::uint32_t timestamp)
        -> Expected<void, PeerConnectionError> override {
      if (frame.empty())
        return unexpected(PeerConnectionError::invalid_argument);
      std::shared_ptr<rtc::Track> track;
      {
        Lock lock{mutex_};
        const auto found = sending_.find(std::string(mid));
        if (found == sending_.end())
          return unexpected(PeerConnectionError::invalid_argument);
        track = found->second.track;
      }
      if (!track->isOpen())
        return unexpected(PeerConnectionError::invalid_state);
      try {
        track->sendFrame(reinterpret_cast<const rtc::byte*>(frame.data()),
                         frame.size(), rtc::FrameInfo{timestamp});
      } catch (const std::exception&) {
        return unexpected(PeerConnectionError::internal);
      }
      return {};
    }

    auto open_channel(std::string_view label, std::string_view protocol)
        -> Expected<std::uint16_t, PeerConnectionError> override {
      if (label.empty())
        return unexpected(PeerConnectionError::invalid_argument);
      std::shared_ptr<rtc::PeerConnection> peer;
      {
        Lock lock{mutex_};
        if (!peer_ || closed_)
          return unexpected(PeerConnectionError::invalid_state);
        peer = peer_;
      }
      std::shared_ptr<rtc::DataChannel> channel;
      std::uint16_t chosen{};
      {
        Lock lock{mutex_};
        do {
          chosen = next_stream_;
          next_stream_ = static_cast<std::uint16_t>(next_stream_ + 2);
        } while (channels_->find(chosen) != nullptr);
      }
      try {
        rtc::DataChannelInit init;
        init.protocol = std::string(protocol);
        init.id = chosen;
        channel = peer->createDataChannel(std::string(label), init);
      } catch (const std::exception&) {
        return unexpected(PeerConnectionError::internal);
      }
      const auto stream = channel->stream();
      if (!stream) return unexpected(PeerConnectionError::internal);
      channels_->adopt(std::move(channel));
      return *stream;
    }

    auto send_message(std::uint16_t stream, std::span<const std::byte> data,
                      bool binary)
        -> Expected<void, PeerConnectionError> override {
      if (data.empty())
        return unexpected(PeerConnectionError::invalid_argument);
      const auto channel = channels_->find(stream);
      if (!channel) return unexpected(PeerConnectionError::invalid_argument);
      if (!channel->isOpen())
        return unexpected(PeerConnectionError::invalid_state);
      try {
        if (binary) {
          rtc::binary bytes(data.size());
          std::memcpy(bytes.data(), data.data(), data.size());
          static_cast<void>(channel->send(std::move(bytes)));
        } else {
          static_cast<void>(channel->send(std::string(
              reinterpret_cast<const char*>(data.data()), data.size())));
        }
      } catch (const std::exception&) {
        return unexpected(PeerConnectionError::internal);
      }
      return {};
    }

    auto next_event(const StopToken& stop,
                    std::chrono::milliseconds timeout)
        -> Expected<std::optional<PeerEvent>, PeerConnectionError> override {
      std::shared_ptr<rtc::PeerConnection> peer;
      {
        Lock lock{mutex_};
        if (answered_) peer = peer_;
      }
      if (peer) inbox_->announce(*peer);
      return inbox_->take(stop, timeout);
    }

    void interrupt() noexcept override { inbox_->interrupt(); }

    void close() noexcept override {
      std::shared_ptr<rtc::PeerConnection> peer;
      std::map<std::string, SendingLine> sending;
      std::vector<std::shared_ptr<rtc::Track>> receiving;
      {
        Lock lock{mutex_};
        if (closed_) return;
        closed_ = true;
        peer = std::move(peer_);
        sending.swap(sending_);
        receiving.swap(receiving_);
      }
      channels_->close();
      try {
        for (auto& [mid, line] : sending) line.track->resetCallbacks();
        for (auto& track : receiving) track->resetCallbacks();
        if (peer) {
          peer->resetCallbacks();
          peer->close();
        }
      } catch (...) {
      }
      inbox_->post(PeerStateChanged{.state = PeerConnectionState::closed});
    }

   private:
    static auto translated(rtc::PeerConnection::State state) noexcept
        -> PeerConnectionState {
      switch (state) {
        case rtc::PeerConnection::State::New:
        case rtc::PeerConnection::State::Connecting:
          return PeerConnectionState::connecting;
        case rtc::PeerConnection::State::Connected:
          return PeerConnectionState::connected;
        case rtc::PeerConnection::State::Disconnected:
          return PeerConnectionState::disconnected;
        case rtc::PeerConnection::State::Failed:
          return PeerConnectionState::failed;
        case rtc::PeerConnection::State::Closed:
          return PeerConnectionState::closed;
      }
      return PeerConnectionState::failed;
    }

    static auto opus_payload_type(const rtc::Description::Media& media)
        -> std::optional<int> {
      for (const auto type : media.payloadTypes()) {
        const auto* map = media.rtpMap(type);
        if (map == nullptr) continue;
        auto format = map->format;
        std::ranges::transform(format, format.begin(), [](unsigned char c) {
          return static_cast<char>(std::tolower(c));
        });
        if (format == opus_format &&
            map->clockRate == static_cast<int>(opus_clock_rate))
          return type;
      }
      return std::nullopt;
    }

    static auto direction_of(rtc::Description::Direction direction) noexcept
        -> PeerMediaDirection {
      switch (direction) {
        case rtc::Description::Direction::SendRecv:
          return PeerMediaDirection::send_receive;
        case rtc::Description::Direction::SendOnly:
          return PeerMediaDirection::send_only;
        case rtc::Description::Direction::RecvOnly:
          return PeerMediaDirection::receive_only;
        case rtc::Description::Direction::Inactive:
        case rtc::Description::Direction::Unknown:
          return PeerMediaDirection::inactive;
      }
      return PeerMediaDirection::inactive;
    }

    auto accept(const rtc::Description::Media& remote)
        -> std::optional<PeerAudioLine> {
      const auto payload_type = opus_payload_type(remote);
      if (!payload_type) return std::nullopt;
      auto local = remote.reciprocate();
      for (const auto type : local.payloadTypes())
        if (type != *payload_type) local.removeRtpMap(type);
      const auto direction = direction_of(local.direction());
      const bool sends = direction == PeerMediaDirection::send_receive ||
                         direction == PeerMediaDirection::send_only;
      PeerAudioLine line{
          .mid = local.mid(),
          .direction = direction,
          .payload_type = static_cast<std::uint8_t>(*payload_type)};
      if (sends) {
        line.ssrc = fresh_ssrc();
        local.addSSRC(
            line.ssrc, profile_.media_name, profile_.media_name,
            profile_.track_name.empty() ? local.mid() : profile_.track_name);
      }
      auto track = peer_->addTrack(std::move(local));
      if (sends) {
        auto config = std::make_shared<rtc::RtpPacketizationConfig>(
            line.ssrc, profile_.media_name, line.payload_type, opus_clock_rate);
        auto packetizer = std::make_shared<rtc::OpusRtpPacketizer>(config);
        packetizer->addToChain(std::make_shared<rtc::RtcpSrReporter>(config));
        track->setMediaHandler(packetizer);
        sending_.emplace(line.mid,
                         SendingLine{.track = track, .config = config});
      }
      listen(track, line.mid);
      receiving_.push_back(std::move(track));
      return line;
    }

    void listen(const std::shared_ptr<rtc::Track>& track, std::string mid) {
      const std::weak_ptr<Inbox> inbox = inbox_;
      track->onMessage(
          [inbox, mid](rtc::binary packet) {
            auto target = inbox.lock();
            if (!target || packet.size() < sizeof(rtc::RtpHeader) ||
                rtc::IsRtcp(packet))
              return;
            const auto* header =
                reinterpret_cast<const rtc::RtpHeader*>(packet.data());
            const auto fixed = sizeof(rtc::RtpHeader) +
                               sizeof(rtc::SSRC) * header->csrcCount();
            if (packet.size() < fixed + (header->extension() ? 4u : 0u)) return;
            const auto offset = static_cast<std::size_t>(
                header->getBody() -
                reinterpret_cast<const char*>(packet.data()));
            if (offset >= packet.size()) return;
            auto end = packet.size();
            if ((std::to_integer<std::uint8_t>(packet[0]) & 0x20u) != 0) {
              const auto padding = std::to_integer<std::size_t>(packet.back());
              if (padding >= end - offset) return;
              end -= padding;
            }
            PeerMediaPacket media{.mid = mid,
                                  .ssrc = header->ssrc(),
                                  .payload_type = header->payloadType(),
                                  .sequence = header->seqNumber(),
                                  .timestamp = header->timestamp()};
            media.payload.resize(end - offset);
            std::memcpy(media.payload.data(), packet.data() + offset,
                        media.payload.size());
            target->post(std::move(media));
          },
          nullptr);
    }

    auto fresh_ssrc() -> std::uint32_t {
      std::array<std::byte, sizeof(std::uint32_t)> bytes{};
      std::uint32_t ssrc{};
      do {
        if (!random_.fill_bytes(bytes)) return 1;
        std::memcpy(&ssrc, bytes.data(), bytes.size());
      } while (ssrc == 0);
      return ssrc;
    }

    PeerConnectionProfile profile_;
    std::shared_ptr<Inbox> inbox_;
    std::shared_ptr<Channels> channels_;
    Mutex mutex_;
    SystemSecureRandom random_;
    std::shared_ptr<rtc::PeerConnection> peer_;
    std::map<std::string, SendingLine> sending_;
    std::map<std::string, PeerAudioLine> lines_;
    std::vector<std::shared_ptr<rtc::Track>> receiving_;
    std::uint16_t next_stream_{};
    bool answered_{};
    bool closed_{};
  };

 public:
  DataChannelPeerConnectionProvider(ThreadingProvider& threading,
                                    const ClockProvider& clock)
      : threading_(threading), clock_(clock) {
    rtc::SetThreadPoolSize(worker_threads);
  }

  auto open(const PeerConnectionProfile& profile)
      -> Expected<std::unique_ptr<PeerConnection>,
                  PeerConnectionError> override {
    try {
      auto connection =
          std::make_unique<Connection>(threading_, clock_, profile);
      auto started = connection->start();
      if (!started) return unexpected(started.error());
      return std::unique_ptr<PeerConnection>{std::move(connection)};
    } catch (...) {
      return unexpected(PeerConnectionError::internal);
    }
  }

 private:
  ThreadingProvider& threading_;
  const ClockProvider& clock_;
};

auto make_peer_connection_provider(ThreadingProvider& threading,
                                   const ClockProvider& clock)
    -> std::unique_ptr<PeerConnectionProvider> {
  return std::make_unique<DataChannelPeerConnectionProvider>(threading, clock);
}

}  // namespace libchiaking::platform
