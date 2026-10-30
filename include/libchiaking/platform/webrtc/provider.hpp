/// @file
/// @brief Declares the peer connection port: a WebRTC connection with ICE,
/// DTLS-SRTP audio and SCTP data channels, answered from a remote offer.
#pragma once

#include <libchiaking/detail/expected.hpp>
#include <libchiaking/platform/runtime/clock_provider.hpp>
#include <libchiaking/platform/runtime/threading.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace libchiaking::platform {

/// @brief Most media packets a PeerConnection holds before it drops the
/// oldest to make room.
inline constexpr std::size_t peer_connection_media_capacity = 512;

/// @brief Reason a peer connection operation failed.
enum class PeerConnectionError : std::uint8_t {
  /// @brief The library was built without a WebRTC backend, or the backend
  /// cannot provide what the description asks for.
  unsupported,
  /// @brief A session description could not be parsed or applied.
  invalid_description,
  /// @brief The call is not valid in the connection's current state, such as
  /// sending on a channel that is not open.
  invalid_state,
  /// @brief An argument is empty, unknown or too large.
  invalid_argument,
  /// @brief The stop token was stopped during a wait.
  cancelled,
  /// @brief The backend failed for a reason unrelated to the peer.
  internal,
};

/// @brief Transport state of a PeerConnection, as ICE and DTLS report it.
enum class PeerConnectionState : std::uint8_t {
  /// @brief ICE checks or the DTLS handshake are in progress.
  connecting,
  /// @brief ICE found a path and DTLS completed; media and channels can flow.
  connected,
  /// @brief The path was lost; ICE may still recover it.
  disconnected,
  /// @brief ICE or DTLS failed for good.
  failed,
  /// @brief The connection was closed by either side.
  closed,
};

/// @brief Which way media may flow on a negotiated audio line, seen from this
/// host.
enum class PeerMediaDirection : std::uint8_t {
  /// @brief This host sends and receives.
  send_receive,
  /// @brief This host only sends.
  send_only,
  /// @brief This host only receives.
  receive_only,
  /// @brief Nothing flows.
  inactive,
};

/// @brief Parameters the library fixes when it opens a peer connection.
struct PeerConnectionProfile {
  /// @brief ICE servers as `stun:host:port` URLs. TURN is not used.
  std::vector<std::string> ice_servers;
  /// @brief Canonical name written into the answer's SSRC attributes for
  /// every audio line this host sends on, and the stream id of its msid.
  std::string media_name;
  /// @brief Track id of the msid of every audio line this host sends on, or
  /// empty to use the line's mid.
  std::string track_name;
  /// @brief Accept a peer that signs its DTLS key exchange with RSA and
  /// SHA-1, after the stronger algorithms, which are still preferred. Off
  /// unless the peer is known to need it.
  bool accept_sha1_signatures{false};
};

/// @brief An audio line negotiated by PeerConnection::answer.
struct PeerAudioLine {
  /// @brief The line's media identifier from the offer.
  std::string mid;
  /// @brief The direction this host answered with.
  PeerMediaDirection direction{PeerMediaDirection::inactive};
  /// @brief RTP payload type the offer assigned to Opus on this line.
  std::uint8_t payload_type{};
  /// @brief SSRC this host sends with, or 0 when it does not send on the
  /// line.
  std::uint32_t ssrc{};
  /// @brief The RTP clock rate the offer gave Opus on this line, in Hz.
  std::uint32_t clock_rate{48000};
};

/// @brief The connection's transport state changed.
struct PeerStateChanged {
  /// @brief The new state.
  PeerConnectionState state{PeerConnectionState::connecting};
};

/// @brief ICE gathering finished and the full local answer is ready to send to
/// the remote side.
struct PeerAnswerReady {
  /// @brief The answer as SDP text, with every gathered candidate in it.
  std::string sdp;
};

/// @brief A data channel opened, whichever side created it.
struct PeerChannelOpened {
  /// @brief SCTP stream id that names the channel in later calls.
  std::uint16_t stream{};
  /// @brief The channel's label.
  std::string label;
  /// @brief The channel's subprotocol, or empty.
  std::string protocol;
};

/// @brief A message arrived on an open data channel.
struct PeerChannelMessage {
  /// @brief SCTP stream id of the channel.
  std::uint16_t stream{};
  /// @brief True for a binary message, false for text.
  bool binary{};
  /// @brief The message bytes; text is UTF-8.
  std::vector<std::byte> data;
};

/// @brief A data channel closed.
struct PeerChannelClosed {
  /// @brief SCTP stream id of the channel.
  std::uint16_t stream{};
};

/// @brief One decrypted RTP packet arrived on an audio line.
struct PeerMediaPacket {
  /// @brief Media identifier of the line it arrived on.
  std::string mid;
  /// @brief The sender's synchronisation source.
  std::uint32_t ssrc{};
  /// @brief RTP payload type.
  std::uint8_t payload_type{};
  /// @brief RTP sequence number.
  std::uint16_t sequence{};
  /// @brief RTP timestamp, in units of the payload's clock rate.
  std::uint32_t timestamp{};
  /// @brief The RTP payload with every header and extension removed.
  std::vector<std::byte> payload;
};

/// @brief ICE gathering finished and the full local offer is ready to send to
/// the remote side.
struct PeerOfferReady {
  /// @brief The offer as SDP text, with every gathered candidate in it.
  std::string sdp;
};

/// @brief The audio line PeerConnection::offer puts in its offer.
struct PeerOfferLine {
  /// @brief RTP payload type for Opus.
  std::uint8_t payload_type{96};
  /// @brief RTP clock rate for Opus, in Hz.
  std::uint32_t clock_rate{48000};
  /// @brief The label of the data channel that makes the offer carry an
  /// application line.
  std::string channel_label;
};

/// @brief Anything a PeerConnection reports, in the order it happened.
using PeerEvent =
    std::variant<PeerStateChanged, PeerAnswerReady, PeerChannelOpened,
                 PeerChannelMessage, PeerChannelClosed, PeerMediaPacket,
                 PeerOfferReady>;

/// @brief One WebRTC connection to a single remote peer that made the offer.
///
/// Implemented by a PeerConnectionProvider. The backend runs its own network
/// threads; everything it observes is queued as a PeerEvent, and the library
/// reads the queue from its own thread with next_event(). No callback ever
/// runs library code. Media packets wait in their own queue of
/// peer_connection_media_capacity packets, which drops the oldest when full;
/// every other event is kept, and next_event() returns those first.
///
/// The library owns the connection through the pointer
/// PeerConnectionProvider::open returns. Destroying it closes the
/// connection without waiting.
class PeerConnection {
 public:
  /// @brief Closes the connection and releases its sockets and keys.
  virtual ~PeerConnection() = default;
  /// @brief Constructs the base of a provider's connection type.
  PeerConnection() = default;
  /// @brief Not copyable; a connection owns sockets and keys.
  PeerConnection(const PeerConnection&) = delete;
  /// @brief Not copy-assignable; a connection owns sockets and keys.
  auto operator=(const PeerConnection&) -> PeerConnection& = delete;

  /// @brief Starts an offer from this side: one send-and-receive Opus audio
  /// line and one data channel.
  ///
  /// ICE gathering starts at once and PeerOfferReady reports the finished
  /// offer. Channels this side opens afterwards take odd stream ids, as the
  /// side that answers the DTLS handshake does.
  ///
  /// @param line The audio line and the first channel's label.
  /// @return The audio line as offered.
  /// @retval PeerConnectionError::unsupported The backend cannot offer.
  /// @retval PeerConnectionError::invalid_state The connection is closed or
  ///     already negotiated.
  /// @retval PeerConnectionError::internal The backend failed.
  [[nodiscard]] virtual auto offer(const PeerOfferLine& line)
      -> Expected<PeerAudioLine, PeerConnectionError> {
    static_cast<void>(line);
    return unexpected(PeerConnectionError::unsupported);
  }

  /// @brief Applies the remote answer to this side's offer.
  ///
  /// @param sdp The answer as SDP text.
  /// @return Nothing on success.
  /// @retval PeerConnectionError::unsupported The backend cannot offer.
  /// @retval PeerConnectionError::invalid_state No offer was made, or the
  ///     connection is closed.
  /// @retval PeerConnectionError::invalid_description The answer could not
  ///     be parsed or applied.
  [[nodiscard]] virtual auto accept_answer(std::string_view sdp)
      -> Expected<void, PeerConnectionError> {
    static_cast<void>(sdp);
    return unexpected(PeerConnectionError::unsupported);
  }

  /// @brief Applies a remote offer and starts answering it.
  ///
  /// Every audio line in the offer that carries Opus is accepted; this host
  /// sends on each line the offer lets it send on. Data channels in the offer
  /// are accepted. ICE gathering starts at once and PeerAnswerReady reports
  /// the finished answer. A later offer renegotiates the connection: lines
  /// answered before keep their direction and SSRC, new lines are accepted,
  /// and another PeerAnswerReady follows.
  ///
  /// @param sdp The offer as SDP text.
  /// @return Every audio line in the offer as answered.
  /// @retval PeerConnectionError::invalid_state The connection is closed.
  /// @retval PeerConnectionError::invalid_description The offer could not be
  ///     parsed or has no usable line.
  /// @retval PeerConnectionError::internal The backend failed.
  [[nodiscard]] virtual auto answer(std::string_view sdp)
      -> Expected<std::vector<PeerAudioLine>, PeerConnectionError> = 0;
  /// @brief Adds a candidate of the remote side after its offer.
  ///
  /// Checks toward it start at once. A host that sends an offer's candidates
  /// only once the other side has its answer keeps its first checks from
  /// arriving before it can answer them.
  ///
  /// @param candidate The candidate as an SDP `a=candidate:` line, with or
  ///     without the `a=` prefix.
  /// @return Nothing on success.
  /// @retval PeerConnectionError::invalid_state No offer has been answered,
  ///     or the connection is closed.
  /// @retval PeerConnectionError::invalid_description The candidate could
  ///     not be parsed.
  [[nodiscard]] virtual auto add_candidate(std::string_view candidate)
      -> Expected<void, PeerConnectionError> = 0;
  /// @brief Sends one encoded Opus frame on an audio line this host sends on.
  ///
  /// The backend wraps it in RTP with the line's payload type and SSRC,
  /// numbers it and protects it with SRTP. It only queues the packet.
  ///
  /// @param mid Media identifier of the line.
  /// @param frame One Opus frame. It is not retained.
  /// @param timestamp RTP timestamp at 48 kHz.
  /// @param audio_level The frame's level for the RTP audio level header
  ///     extension (RFC 6464): bit 0x80 voice activity, low 7 bits the level
  ///     in -dBov, 127 for silence.
  /// @return Nothing on success.
  /// @retval PeerConnectionError::invalid_argument @p mid names no line this
  ///     host sends on, or @p frame is empty.
  /// @retval PeerConnectionError::invalid_state The line is not open yet.
  /// @retval PeerConnectionError::internal The backend failed.
  [[nodiscard]] virtual auto send_audio(std::string_view mid,
                                        std::span<const std::byte> frame,
                                        std::uint32_t timestamp,
                                        std::uint8_t audio_level)
      -> Expected<void, PeerConnectionError> = 0;
  /// @brief Opens a reliable, ordered data channel from this side.
  ///
  /// The channel can be opened before or after answer(); PeerChannelOpened
  /// reports when it can carry messages. The stock provider gives channels
  /// even stream ids from 0, as the answering side of the DTLS handshake
  /// does.
  ///
  /// @param label The channel's label.
  /// @param protocol The channel's subprotocol, or empty.
  /// @return The SCTP stream id that names the channel.
  /// @retval PeerConnectionError::invalid_argument @p label is empty.
  /// @retval PeerConnectionError::invalid_state The connection is closed.
  /// @retval PeerConnectionError::internal The backend failed.
  [[nodiscard]] virtual auto open_channel(std::string_view label,
                                          std::string_view protocol)
      -> Expected<std::uint16_t, PeerConnectionError> = 0;
  /// @brief Opens a data channel from this side, as open_channel() does,
  /// with the delivery it asks for.
  ///
  /// @param label The channel's label.
  /// @param ordered Whether messages arrive in order.
  /// @param max_retransmits The most retransmissions of a message, for a
  ///     channel that limits them; nothing for a reliable one.
  /// @return The SCTP stream id that names the channel.
  /// @retval PeerConnectionError::invalid_argument @p label is empty.
  /// @retval PeerConnectionError::invalid_state The connection is closed.
  /// @retval PeerConnectionError::internal The backend failed.
  [[nodiscard]] virtual auto open_channel_with(
      std::string_view label, bool ordered,
      std::optional<std::uint32_t> max_retransmits)
      -> Expected<std::uint16_t, PeerConnectionError> = 0;
  /// @brief Sends one message on an open data channel. It only queues the
  /// message; SCTP delivers it reliably and in order.
  ///
  /// @param stream SCTP stream id from PeerChannelOpened.
  /// @param data The message bytes. It is not retained.
  /// @param binary True to send a binary message, false for UTF-8 text.
  /// @return Nothing on success.
  /// @retval PeerConnectionError::invalid_argument @p stream names no open
  ///     channel, or @p data is empty.
  /// @retval PeerConnectionError::invalid_state The channel is not open.
  /// @retval PeerConnectionError::internal The backend failed.
  [[nodiscard]] virtual auto send_message(std::uint16_t stream,
                                          std::span<const std::byte> data,
                                          bool binary)
      -> Expected<void, PeerConnectionError> = 0;
  /// @brief Removes the next event, waiting for one if the queue is empty.
  ///
  /// @param stop Ends the wait when stopped.
  /// @param timeout Longest time to wait. Zero checks without waiting.
  /// @return The oldest event, or std::nullopt when none arrived in time.
  /// @retval PeerConnectionError::cancelled @p stop was stopped.
  [[nodiscard]] virtual auto next_event(const StopToken& stop,
                                        std::chrono::milliseconds timeout)
      -> Expected<std::optional<PeerEvent>, PeerConnectionError> = 0;
  /// @brief Wakes a thread blocked in next_event() so it can observe a stop.
  ///
  /// When no thread is waiting, the next call to next_event() returns at
  /// once instead.
  virtual void interrupt() noexcept = 0;
  /// @brief Closes every channel and the transport without waiting. A
  /// PeerStateChanged with PeerConnectionState::closed follows.
  virtual void close() noexcept = 0;
};

/// @brief Factory for peer connections.
///
/// Implemented by the host frontend, or by the libdatachannel provider that
/// make_peer_connection_provider() returns. The host passes it in
/// PlatformProviders::peer_connection. Party voice chat is unavailable when
/// PlatformFactory::peer_connection returns null.
class PeerConnectionProvider {
 public:
  /// @brief Destroys the provider. The library never deletes a provider it
  /// was given.
  virtual ~PeerConnectionProvider() = default;

  /// @brief Creates a connection that waits for an offer.
  ///
  /// @param profile ICE servers and media name. It is copied.
  /// @return The connection, owned by the caller. It must not be null.
  /// @retval PeerConnectionError::invalid_argument An ICE server URL is not
  ///     a `stun:` URL.
  /// @retval PeerConnectionError::internal The backend failed to set the
  ///     connection up.
  [[nodiscard]] virtual auto open(const PeerConnectionProfile& profile)
      -> Expected<std::unique_ptr<PeerConnection>, PeerConnectionError> = 0;
};

/// @brief Creates the stock peer connection provider.
///
/// @param threading Makes the provider's locks and waits; must outlive the
///     provider and every connection it creates.
/// @param clock The monotonic clock waits are measured on; must outlive the
///     provider and every connection it creates.
/// @return A provider backed by libdatachannel, or null when the library was
///     built without it. The provider starts no thread, socket or timer until
///     its first connection opens; while any is open it runs two network
///     workers plus libdatachannel's SCTP and ICE threads, all of which stop
///     after the last connection is destroyed. A null result means there is no
///     peer connection port to give to PlatformProviders::peer_connection.
auto make_peer_connection_provider(ThreadingProvider& threading,
                                   const ClockProvider& clock)
    -> std::unique_ptr<PeerConnectionProvider>;

}  // namespace libchiaking::platform
