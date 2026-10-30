/// @file
/// @brief Declares BridgeControl, the JSON requests a party member sends
/// PSN's voice bridge over the `bridge` data channel, and the replies
/// and events it reads back.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace libchiaking::psn::party {

/// @brief One audio line of a bridge offer and whose voice it carries. Plain
/// data.
struct BridgeLine {
  /// @brief The line's media identifier.
  std::string mid;
  /// @brief The seat whose audio the line carries; this side's own seat for
  /// the line it sends on.
  std::string peer_id;
};

/// @brief An offer from the bridge. Plain data.
struct BridgeOffer {
  /// @brief The SDP text.
  std::string sdp;
  /// @brief Its audio lines, as the offer's `mids` names them.
  std::vector<BridgeLine> lines;
};

/// @brief The bridge's reply to one request. Plain data.
struct BridgeReply {
  /// @brief The id of the request it answers.
  std::uint64_t id{};
  /// @brief Whether the bridge carried the request out.
  bool accepted{};
  /// @brief The bridge's error code when it did not; empty otherwise.
  std::string code;
};

/// @brief A data channel another seat opened towards this one through the
/// bridge, which this side opens on the same stream. Plain data.
struct BridgeDataChannel {
  /// @brief The seat that opened it.
  std::string peer_id;
  /// @brief The SCTP stream it travels on.
  std::uint16_t stream{};
  /// @brief Its label.
  std::string label;
  /// @brief Its channel type, as a data channel open message numbers it:
  /// bit 0x80 unordered, low bits 0 reliable, 1 limited retransmits, 2
  /// limited lifetime.
  std::uint8_t channel_type{};
  /// @brief The retransmit count or lifetime in milliseconds its type limits.
  std::uint32_t reliability{};
};

/// @brief Something the bridge announces on its own. Plain data.
struct BridgeEvent {
  /// @brief The event's type, such as `peerCreated` or `bridgeDeleted`.
  std::string type;
  /// @brief The seat the event is about, as `payload.peer.peerId` names it;
  /// empty when it names none.
  std::string peer_id;
  /// @brief The new offer of an `offerUpdated` event that carries one.
  std::optional<BridgeOffer> offer;
  /// @brief The channel of a `dataChannelCreated` event.
  std::optional<BridgeDataChannel> data_channel;
};

/// @brief Anything read from the `bridge` channel.
using BridgeMessage = std::variant<BridgeReply, BridgeEvent>;

/// @brief Numbers and writes the bridge's control requests and reads its
/// replies and events.
///
/// Requests are `{"category":"request","type","id","payload"}` with ids
/// counting up from 1. Not for concurrent use.
class BridgeControl {
 public:
  /// @brief The label of the data channel the requests travel on.
  static constexpr std::string_view channel_label = "bridge";
  /// @brief The floor control algorithm this library asks for: who is heard
  /// follows each voice's level.
  static constexpr std::string_view floor_algorithm = "sieVadAudioLevelBased01";
  /// @brief The most voices the bridge forwards at once.
  static constexpr std::uint32_t most_audio_streams = 8;

  /// @brief A request ready to send, with the id its reply will carry.
  /// Plain data.
  struct Request {
    /// @brief The request's id.
    std::uint64_t id{};
    /// @brief The JSON text.
    std::string text;
  };

  /// @brief Asks the bridge to forward the loudest voices.
  ///
  /// @return `setFloorControlParameters` with floor_algorithm and
  ///     most_audio_streams.
  [[nodiscard]] auto floor_control() -> Request;
  /// @brief Tells the bridge which audio this side can receive.
  ///
  /// @return `setReceivingCapability` for CELT Opus at 40 kbps.
  [[nodiscard]] auto receiving_capability() -> Request;
  /// @brief Mutes or unmutes everyone towards this side.
  ///
  /// @param muted Whether to mute.
  /// @return `setAllMutedPeer`.
  [[nodiscard]] auto all_muted(bool muted) -> Request;
  /// @brief Names the seats this side exchanges audio with.
  ///
  /// @param peers The other members' seat peer ids; each is both published
  ///     to and subscribed from.
  /// @return `setMediaPubSubPeers`.
  [[nodiscard]] auto exchange_with(std::span<const std::string> peers)
      -> Request;

  /// @brief Reads the offer object the bridge sends in seat replies and
  /// events.
  ///
  /// @param json The object's JSON text.
  /// @return The offer, or nothing when it has no SDP.
  [[nodiscard]] static auto offer_of(std::string_view json)
      -> std::optional<BridgeOffer>;
  /// @brief Reads one message from the channel.
  ///
  /// @param text The message.
  /// @return A reply or an event, or nothing for anything else.
  [[nodiscard]] static auto read(std::string_view text)
      -> std::optional<BridgeMessage>;

 private:
  /// @brief The request envelope around a payload.
  ///
  /// @tparam Payload The payload's type.
  template <class Payload>
  struct Outgoing;
  /// @brief The payload of floor_control().
  struct FloorPayload;
  /// @brief The payload of receiving_capability().
  struct CapabilityPayload;
  /// @brief The payload of all_muted().
  struct MutedPayload;
  /// @brief The payload of exchange_with().
  struct PeersPayload;

  /// @brief Wraps a payload in the request envelope.
  ///
  /// @tparam Payload The payload's type.
  /// @param type The request type.
  /// @param payload The payload.
  /// @return The request with the next id.
  template <class Payload>
  [[nodiscard]] auto request(std::string_view type, Payload payload) -> Request;

  /// @brief The error inside a refused request's reply.
  struct Failure;
  /// @brief An offer as the bridge writes one.
  struct OfferData;
  /// @brief The fields every channel message is read for.
  struct Envelope;

  /// @brief Turns a read offer into a BridgeOffer.
  ///
  /// @param data The offer as read.
  /// @return The offer.
  [[nodiscard]] static auto converted(const OfferData& data) -> BridgeOffer;

  /// @brief The id of the last request made.
  std::uint64_t last_id_{};
};

}  // namespace libchiaking::psn::party
