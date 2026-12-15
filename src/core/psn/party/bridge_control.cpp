#include "src/core/psn/party/bridge_control.hpp"

#include "src/core/utils/json/ps_reply.hpp"

#include <array>
#include <utility>

namespace libchiaking::psn::party {

namespace ps = json::ps;

struct BridgeControl::Failure {
  ps::Tolerant<ps::LenientNumber<std::uint64_t>> id;
  ps::Text code;
};

struct BridgeControl::OfferData {
  struct Line {
    using keys = ps::CamelCaseKeys;
    ps::Text mid;
    ps::Text peer_id;
  };
  ps::Text sdp;
  ps::Tolerant<std::vector<ps::Tolerant<Line>>> mids;
};

struct BridgeControl::Envelope {
  struct Channel {
    using keys = ps::CamelCaseKeys;
    ps::Tolerant<ps::LenientNumber<std::uint16_t>> sid;
    ps::Text label;
    ps::Tolerant<ps::LenientNumber<std::uint8_t>> channel_type;
    ps::Tolerant<ps::LenientNumber<std::uint32_t>> reliability_parameter;
  };
  struct Peer {
    using keys = ps::CamelCaseKeys;
    ps::Text peer_id;
    ps::Tolerant<Channel> data_channel;
  };
  struct Payload {
    ps::Tolerant<OfferData> offer;
    ps::Tolerant<Peer> peer;
  };
  ps::Text category;
  ps::Text type;
  ps::Tolerant<ps::LenientNumber<std::uint64_t>> id;
  ps::Tolerant<Failure> error;
  ps::Tolerant<Payload> payload;
};

template <class Payload>
struct BridgeControl::Outgoing {
  std::string_view category{"request"};
  std::string_view type;
  std::uint64_t id{};
  Payload payload;
};

struct BridgeControl::FloorPayload {
  struct Parameters {
    using keys = ps::CamelCaseKeys;
    std::uint32_t max_audio_streams{most_audio_streams};
  };
  std::string_view algorithm{floor_algorithm};
  Parameters parameters;
};

struct BridgeControl::CapabilityPayload {
  struct Codec {
    std::string_view codec{"CELT"};
    std::uint32_t bitrate{40};
  };
  struct Audio {
    std::array<Codec, 1> opus{};
  };
  struct Capability {
    Audio audio;
  };
  using keys = ps::CamelCaseKeys;
  Capability receiving_capability;
};

struct BridgeControl::MutedPayload {
  bool muted{};
};

struct BridgeControl::PeersPayload {
  using keys = ps::CamelCaseKeys;
  std::vector<std::string_view> media_subscription_peers;
  std::vector<std::string_view> media_publishment_peers;
};

template <class Payload>
auto BridgeControl::request(std::string_view type, Payload payload) -> Request {
  const auto id = ++last_id_;
  auto text = ps::write(
      Outgoing<Payload>{.type = type, .id = id, .payload = std::move(payload)});
  return Request{.id = id, .text = text ? std::string{text->view()} : ""};
}

auto BridgeControl::floor_control() -> Request {
  return request("setFloorControlParameters", FloorPayload{});
}

auto BridgeControl::receiving_capability() -> Request {
  return request("setReceivingCapability", CapabilityPayload{});
}

auto BridgeControl::all_muted(bool muted) -> Request {
  return request("setAllMutedPeer", MutedPayload{.muted = muted});
}

auto BridgeControl::exchange_with(std::span<const std::string> peers)
    -> Request {
  std::vector<std::string_view> ids(peers.begin(), peers.end());
  return request("setMediaPubSubPeers",
                 PeersPayload{.media_subscription_peers = ids,
                              .media_publishment_peers = ids});
}

auto BridgeControl::converted(const OfferData& data) -> BridgeOffer {
  BridgeOffer offer{.sdp = std::string{data.sdp.view()}};
  if (data.mids)
    for (const auto& line : *data.mids)
      if (line && !line->mid.view().empty())
        offer.lines.push_back({.mid = std::string{line->mid.view()},
                               .peer_id = std::string{line->peer_id.view()}});
  return offer;
}

auto BridgeControl::offer_of(std::string_view json)
    -> std::optional<BridgeOffer> {
  auto data = ps::read_reply<OfferData>(json);
  if (!data || data->sdp.view().empty()) return std::nullopt;
  return converted(*data);
}

auto BridgeControl::read(std::string_view text)
    -> std::optional<BridgeMessage> {
  auto envelope = ps::read_reply<Envelope>(text);
  if (!envelope) return std::nullopt;
  const auto category = envelope->category.view();
  if (envelope->error) {
    const auto& error = *envelope->error;
    const auto id = error.id ? error.id->value()
                             : (envelope->id ? envelope->id->value() : 0);
    return BridgeReply{
        .id = id, .accepted = false, .code = std::string{error.code.view()}};
  }
  if (category == "response" && envelope->id)
    return BridgeReply{.id = envelope->id->value(), .accepted = true};
  if (category == "response" || category == "request" ||
      envelope->type.view().empty())
    return std::nullopt;
  BridgeEvent event{.type = std::string{envelope->type.view()}};
  if (envelope->payload && envelope->payload->peer)
    event.peer_id = std::string{envelope->payload->peer->peer_id.view()};
  if (envelope->payload && envelope->payload->offer &&
      !envelope->payload->offer->sdp.view().empty())
    event.offer = converted(*envelope->payload->offer);
  if (envelope->payload && envelope->payload->peer &&
      envelope->payload->peer->data_channel &&
      envelope->payload->peer->data_channel->sid) {
    const auto& peer = *envelope->payload->peer;
    const auto& channel = *peer.data_channel;
    event.data_channel = BridgeDataChannel{
        .peer_id = std::string{peer.peer_id.view()},
        .stream = channel.sid->value(),
        .label = std::string{channel.label.view()},
        .channel_type = channel.channel_type ? channel.channel_type->value()
                                             : std::uint8_t{},
        .reliability = channel.reliability_parameter
                           ? channel.reliability_parameter->value()
                           : std::uint32_t{}};
  }
  return event;
}

}  // namespace libchiaking::psn::party
