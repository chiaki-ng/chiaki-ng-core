/// @file
/// @brief Declares VoiceChat::Core, which runs one visit to a party's voice
/// chat: it drives the visit's lifecycle, talks to PSN, the bridge and
/// members over direct connections, and moves audio.
#pragma once

#include "libchiaking/detail/media/audio_decoder.hpp"
#include "libchiaking/detail/media/voice_encoder.hpp"
#include "libchiaking/detail/party/voice_chat.hpp"
#include "libchiaking/platform/runtime/clock_provider.hpp"
#include "libchiaking/platform/runtime/random_provider.hpp"
#include "libchiaking/platform/runtime/threading.hpp"
#include "libchiaking/platform/webrtc/provider.hpp"
#include "libchiaking/platform/websocket/provider.hpp"
#include "src/core/net/transport/http/client.hpp"
#include "src/core/net/transport/rudp/channel_frame_codec.hpp"
#include "src/core/net/transport/rudp/channel_handshake.hpp"
#include "src/core/party/model/bridge_seats.hpp"
#include "src/core/party/model/direct_link.hpp"
#include "src/core/party/model/member_greeting.hpp"
#include "src/core/party/model/own_peer.hpp"
#include "src/core/party/model/voice_lifecycle.hpp"
#include "src/core/psn/party/bridge_control.hpp"
#include "src/core/psn/party/division.hpp"
#include "src/core/psn/party/member_channels.hpp"
#include "src/core/psn/party/member_data.hpp"
#include "src/core/psn/party/member_mute.hpp"
#include "src/core/psn/party/session_message.hpp"
#include "src/core/psn/party/signalling.hpp"
#include "src/core/psn/rest/push/push.hpp"
#include "src/core/psn/rest/rtc_bridge/rtc_bridge.hpp"
#include "src/core/psn/rest/session_manager/party_sessions.hpp"
#include "src/core/users/ports/party_calls.hpp"
#include "src/core/utils/containers/bounded_queue.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace libchiaking::platform {
class DiagnosticsProvider;
class HttpProvider;
}  // namespace libchiaking::platform

namespace libchiaking::party {

/// @brief Runs one visit to a party's voice chat.
///
/// The visit thread owns the lifecycle machine, the direct-link machines
/// and everything the visit acquires; it carries out each effect and feeds
/// back the result. The visit listens on the account's users::PushChannel,
/// shared with the alerts watch and any other visit, whose thread hands the
/// party's notifications to the visit thread. A second thread, started once
/// live, plays the party and sends the microphone every frame. The public calls
/// only queue commands. Destroying the object asks the visit to leave, waits up
/// to leave_wait for it, then stops the threads; a visit stopped before it
/// left still asks to leave its seat and the party, each call cut off after
/// stopped_leave_wait; reading the party and taking an empty bridge off it
/// share one such wait between them.
class VoiceChat::Core final : private users::PushChannel::Listener {
 public:
  /// @brief The host's providers a visit uses. Every reference is borrowed
  /// and must outlive the visit.
  struct Ports {
    /// @brief The signed-in user.
    users::PsUser& user;
    /// @brief Sends PSN and bridge requests.
    platform::HttpProvider& http;
    /// @brief Opens the account's push channel when nothing holds it open
    /// yet.
    platform::WebSocketProvider& websocket;
    /// @brief Opens the connections to the bridge and to members.
    platform::PeerConnectionProvider& peers;
    /// @brief Starts the threads and makes the locks.
    platform::ThreadingProvider& threading;
    /// @brief The monotonic clock every time is read from.
    const platform::ClockProvider& clock;
    /// @brief Random bytes for the peer id, push context and RUDP counters.
    platform::SecureRandomProvider& random;
    /// @brief Receives log lines; may be null.
    platform::DiagnosticsProvider* log;
    /// @brief How long the direct path to each member waits at each step.
    direct_link::Timings direct_timings{};
    /// @brief How long joining or starting a party waits for the account's
    /// push connection to open before going ahead without it; as long as
    /// any step may take.
    std::chrono::milliseconds push_wait{std::chrono::seconds{30}};
    /// @brief What the user chose for the visit.
    VoiceChatOptions options{};
  };

  /// @brief The STUN server a party's members use.
  static constexpr std::string_view stun_server =
      "stun:stn.np.community.playstation.net:3478";
  /// @brief How long any step before going live may take.
  static constexpr std::chrono::seconds step_deadline{30};
  /// @brief How long the destructor waits for leaving to finish.
  static constexpr std::chrono::seconds leave_wait{5};
  /// @brief How long each call that leaves the seat or the party may take
  /// once the visit has been stopped.
  static constexpr std::chrono::seconds stopped_leave_wait{2};
  /// @brief The audio frame length.
  static constexpr std::chrono::milliseconds frame_length{20};
  /// @brief How long the visit thread waits for work when idle.
  static constexpr std::chrono::milliseconds idle_wait{5};
  /// @brief Microphone blocks queued before the oldest is dropped.
  static constexpr std::size_t microphone_capacity = 8;
  /// @brief Received packets queued for the audio thread before the oldest
  /// is dropped.
  static constexpr std::size_t most_arrived = 256;
  /// @brief Frames the audio thread may fall behind before it skips ahead.
  static constexpr int catch_up_frames = 5;
  /// @brief Frames a voice buffers before it starts playing.
  static constexpr std::size_t playout_depth = 3;
  /// @brief Frames a voice may buffer before the oldest are dropped.
  static constexpr std::size_t most_buffered = 25;
  /// @brief How long a voice may be silent before it is forgotten.
  static constexpr std::chrono::milliseconds voice_idle{1000};
  /// @brief How long a member shows as talking after a loud frame.
  static constexpr std::chrono::milliseconds talking_hold{400};
  /// @brief Bytes of a message a probe line shows.
  static constexpr std::size_t probe_bytes = 24;
  /// @brief The RTP payload type of the user's direct offers.
  static constexpr std::uint8_t direct_payload_type = 96;
  /// @brief The Opus clock rate of the user's direct offers.
  static constexpr std::uint32_t direct_clock_rate = 16000;
  /// @brief Connection events handled per connection and pass.
  static constexpr int most_events = 64;
  /// @brief Events handled per direct connection and pass.
  static constexpr int most_direct_events = 32;
  /// @brief The locale sent when the account states none.
  static constexpr std::string_view default_locale = "en-US";
  /// @brief The visit's only attempt id.
  static constexpr std::uint64_t attempt = 1;

  /// @brief How a visit becomes a member of its party.
  enum class Entry : std::uint8_t {
    /// @brief Joins an existing party by its id.
    join,
    /// @brief Starts a new party with the user as its first member.
    start,
  };

  /// @brief Prepares a visit to an existing party without starting it.
  ///
  /// @param ports The host's providers.
  /// @param party_id The party.
  /// @param listener Receives status and audio.
  Core(Ports ports, std::string party_id, VoiceChatListener& listener);
  /// @brief Prepares a visit that starts a new party, without starting it.
  ///
  /// @param ports The host's providers.
  /// @param listener Receives status and audio.
  Core(Ports ports, VoiceChatListener& listener);
  /// @brief Leaves the party, stops the threads and stops listening for
  /// pushes.
  ~Core() override;
  /// @brief Not copyable.
  Core(const Core&) = delete;
  /// @brief Not copy-assignable.
  auto operator=(const Core&) -> Core& = delete;

  /// @brief Starts listening for pushes and starts the visit thread.
  ///
  /// @return False when the thread could not be started.
  [[nodiscard]] auto start() -> bool;
  /// @brief Queues a request to leave.
  void leave();
  /// @brief Queues a mute change.
  ///
  /// @param muted Whether to mute.
  void set_microphone_muted(bool muted);
  /// @brief Queues muting or unmuting one member for the user only.
  ///
  /// @param account_id The member.
  /// @param muted Whether to mute them.
  void set_member_muted(std::uint64_t account_id, bool muted);
  /// @brief Queues a microphone block.
  ///
  /// @param samples The block.
  /// @return False when the visit is not live or is muted.
  auto send_microphone(std::span<const std::int16_t, samples_per_frame> samples)
      -> bool;
  /// @brief Reads the status.
  ///
  /// @return A copy.
  auto status() const -> VoiceChatStatus;

 private:
  /// @brief Command: leave the party.
  struct LeaveCommand {};
  /// @brief Command: mute or unmute.
  struct MuteCommand {
    /// @brief Whether to mute.
    bool muted{};
  };
  /// @brief Command: mute or unmute one member for the user only.
  struct MemberMuteCommand {
    /// @brief The member.
    std::uint64_t account_id{};
    /// @brief Whether to mute them.
    bool muted{};
  };
  /// @brief Command: a party notification arrived.
  struct PushCommand {
    /// @brief The notification.
    psn::rest::Notification notification;
  };
  /// @brief Command: the push connection opened again after it dropped, so
  /// pushes may have been missed.
  struct CatchUpCommand {};
  /// @brief Anything queued for the visit thread.
  using Command = std::variant<LeaveCommand, MuteCommand, MemberMuteCommand,
                               PushCommand, CatchUpCommand>;
  /// @brief One microphone block.
  using MicrophoneBlock = std::array<std::int16_t, samples_per_frame>;

  /// @brief Where the account's push connection stands for the visit.
  enum class PushWait : std::uint8_t {
    /// @brief Not open yet, or closed again after it was open; a join or
    /// rejoin waits.
    waiting,
    /// @brief Open; pushes reach the visit.
    open,
    /// @brief It did not open within Ports::push_wait, so the party was
    /// joined without it; once it opens the party is read again.
    gave_up,
  };

  /// @brief A member as the visit knows them.
  struct Member {
    /// @brief The member.
    psn::party::PartyMember member;
    /// @brief Their online id.
    std::string online_id;
    /// @brief Their published properties.
    psn::party::MemberData data;
    /// @brief Their `customData4` as last read, so a change in an entry
    /// MemberData does not keep can still be noticed.
    std::string custom_data4;
    /// @brief Their party peer id, once their user table arrived.
    std::string peer_id;
    /// @brief Their signalling version from their user table.
    std::uint32_t signalling_version{};
    /// @brief Whether the user's table was sent to them through PSN.
    bool told{};
    /// @brief Whether they said they muted the user.
    bool muted_you{};
    /// @brief The sequence number of the last mute message taken from them;
    /// an older or repeated one is ignored.
    std::uint32_t mute_sequence{};
  };

  /// @brief A member greeting channel on the bridge connection.
  struct GreetingChannel {
    /// @brief Starts a greeting.
    ///
    /// @param owner The member's seat; empty until known.
    /// @param opener Which side opened the channel.
    GreetingChannel(std::string owner, member_greeting::Opener opener)
        : seat(std::move(owner)), greeting(opener) {}

    /// @brief The member's seat, once known.
    std::string seat;
    /// @brief Who says hello and when the user's table goes out.
    member_greeting::MemberGreeting greeting;
  };

  /// @brief The RUDP exchange on one member data channel.
  struct RudpChannel {
    /// @brief Starts an idle exchange.
    ///
    /// @param own_id The 4 bytes the user names its side by.
    /// @param counter The user's counter.
    /// @param pace When the user sends its init.
    RudpChannel(net::transport::rudp::ChannelHandshakeId own_id,
                std::uint16_t counter,
                net::transport::rudp::channel_handshake::Pace pace)
        : id(own_id), handshake(counter, pace) {}

    /// @brief The 4 bytes the user names its side by.
    net::transport::rudp::ChannelHandshakeId id;
    /// @brief The handshake.
    net::transport::rudp::channel_handshake::ChannelHandshake handshake;
    /// @brief Whether the member acknowledged on this channel that the user
    /// muted them; nothing until told either way, or after the member
    /// started the exchange over.
    std::optional<bool> told_muted;
    /// @brief The mute state of the data frame sent and not yet
    /// acknowledged on this channel, if any.
    std::optional<bool> telling;
  };
  /// @brief RUDP exchanges on one connection, by stream.
  using RudpChannels = std::map<std::uint16_t, RudpChannel>;

  /// @brief The direct path to one member, beside the bridge.
  struct DirectPath {
    /// @brief Starts an untried path.
    ///
    /// @param who The member.
    /// @param timings How long each step may take.
    /// @param first_seen When the member was first seen without a path.
    /// @param reach Whether the user may connect to the member directly.
    DirectPath(psn::party::PartyMember who, direct_link::Timings timings,
               std::chrono::microseconds first_seen, direct_link::Reach reach)
        : member(who), link(timings, first_seen, reach) {}

    /// @brief The member.
    psn::party::PartyMember member;
    /// @brief Where the path stands and what it decides.
    direct_link::DirectLink link;
    /// @brief The connection; null while none is open. Shared with the
    /// audio thread while it sends.
    std::shared_ptr<platform::PeerConnection> connection;
    /// @brief The line the user's audio goes out on, when the connection
    /// has one.
    std::optional<platform::PeerAudioLine> line;
    /// @brief The RUDP exchanges on the connection's channels.
    RudpChannels rudp;
    /// @brief The connection's open channels, by stream; when the last one
    /// closes the member has left.
    std::set<std::uint16_t> channels;
  };

  /// @brief Whose member channel a bridge connection stream is, and what it
  /// carries. Plain data.
  struct MemberStream {
    /// @brief The member's seat; empty until known.
    std::string seat;
    /// @brief What the channel carries.
    psn::party::ChannelLane lane{psn::party::ChannelLane::greeting};
  };

  /// @brief A received audio packet and where it came from.
  struct Arrival {
    /// @brief The packet.
    platform::PeerMediaPacket packet;
    /// @brief The member whose direct connection carried it; zero when the
    /// bridge forwarded it.
    std::uint64_t direct_from{};
    /// @brief The member's bridge seat when a direct connection carried it.
    std::string seat;
  };

  /// @brief One voice the bridge or a direct connection carries.
  struct Voice {
    /// @brief Decodes the voice.
    media::AudioDecoder decoder;
    /// @brief Frames waiting to play, by unwrapped sequence number.
    std::map<std::int64_t, std::vector<std::byte>> waiting;
    /// @brief The last sequence number received, unwrapped.
    std::optional<std::int64_t> last_sequence;
    /// @brief The next sequence number to play, once playing.
    std::optional<std::int64_t> next;
    /// @brief When the last packet arrived.
    std::chrono::microseconds heard{};
    /// @brief The seat whose audio this is, when known.
    std::string seat;
    /// @brief Decoded samples not yet played.
    std::deque<std::int16_t> pcm;
  };

  /// @brief The visit thread's body.
  void run();
  /// @brief Queues a notification of the visit's party for the visit
  /// thread; called on the push channel's thread. One of a kind the visit
  /// does not act on is written to the debug log.
  ///
  /// @param push The notification.
  void on_push(const psn::rest::Notification& push) override;
  /// @brief Marks the push connection open, and queues a catch-up when it
  /// opened again or only after the party was joined without it; marks it
  /// closed when it dropped or failed to open. Called on the push channel's
  /// thread, or on the visit's own while it subscribes.
  ///
  /// @param news What happened to the connection.
  void on_news(const users::PushChannel::News& news) override;
  /// @brief Makes the next join or rejoin wait for the push connection again
  /// after it was open, so no membership is made while it is down; a visit
  /// that already went ahead without it does not wait again.
  void push_closed();
  /// @brief Carries out queued lifecycle effects until none are left.
  void drive();
  /// @brief Feeds an event to the machine and refreshes the status.
  ///
  /// @tparam Event A lifecycle event type.
  /// @param event The event.
  template <class Event>
  void feed(const Event& event);
  /// @brief Ends the visit with a failure.
  ///
  /// @param error What failed.
  void fail(voice_lifecycle::Error error);

  /// @brief Waits up to Ports::push_wait for the push connection to open,
  /// or for leaving to be asked, then makes the push context a membership
  /// names.
  ///
  /// The membership is made only after the push connection is up: a push
  /// connection that comes up after the membership exists replaces the
  /// device's push session, and PSN drops the new membership with it.
  ///
  /// @return The push context, or nothing when no random bytes came.
  auto push_context() -> std::optional<std::string>;
  /// @brief Whether the visit was asked to end: a queued leave, a finished
  /// visit or a stop. The caller holds #mutex_.
  ///
  /// @return True when nothing more should be acquired.
  auto asked_to_end() const -> bool;
  /// @brief Starts a new party with the user as its first member and feeds
  /// PartyCreated; feeds Leave instead when the visit was asked to end
  /// before or while the party was started, leaving a party that was.
  void create_party();
  /// @brief Joins the party.
  void join_party();
  /// @brief Joins the party again after PSN stopped listing the user, with
  /// the same member properties, writes the presence and member data again
  /// and feeds Rejoined; fails with Error::removed when PSN refuses.
  void rejoin_party();
  /// @brief Lets go of the bridge connection, its seat and everything about
  /// its channels, so the normal path takes a new seat.
  void forget_bridge();
  /// @brief Reads the party and feeds PartyRead.
  void read_party();
  /// @brief Writes the user's `customData3` once, after the first read.
  void publish_presence();
  /// @brief Creates a bridge.
  void create_bridge();
  /// @brief Publishes the created bridge.
  void publish_bridge();
  /// @brief Takes the party's bridge, which is gone, off the party and
  /// forgets it, so a new one is created.
  void remove_gone_bridge();
  /// @brief Takes a seat on the bridge, feeding SeatGone when the bridge no
  /// longer exists.
  void take_seat();
  /// @brief Opens the connection and answers the seat's offer, holding the
  /// bridge's candidates back until the answer is posted.
  void answer_offer();
  /// @brief Sends the bridge its configuration.
  void configure();
  /// @brief Starts the audio.
  void start_audio();
  /// @brief Refreshes the party, tells members where the user sits,
  /// subscribes to the audio of those not heard directly, and opens the
  /// user's member channels to every seat.
  void sync_members();
  /// @brief Gives back everything acquired.
  void clean_up();
  /// @brief On leaving the seat, takes the user's bridge off the party when a
  /// fresh read of the party lists it and shows nobody else seated on it, and
  /// the bridge announced no other peer still on it.
  ///
  /// The read and the removal share one leaving client, so once the visit has
  /// been stopped they give up together after stopped_leave_wait. Any doubt,
  /// a failed read included, leaves the bridge listed: a later join replaces
  /// a bridge that is gone.
  ///
  /// @param calls The user's party calls.
  void take_bridge_off(users::PartyCalls& calls);
  /// @brief A client for one call that leaves the seat or the party.
  ///
  /// @return A client stopped with the visit while it runs; once the visit
  ///     has been stopped, one that goes ahead and gives up after
  ///     stopped_leave_wait.
  auto leaving_client() const -> net::http::Client;

  /// @brief Handles one queued command.
  ///
  /// @param command The command.
  void handle(Command command);
  /// @brief Handles one bridge connection event.
  ///
  /// @param event The event.
  void handle(platform::PeerEvent event);
  /// @brief Handles a message on the bridge channel.
  ///
  /// @param text The message.
  void handle_bridge(std::string_view text);
  /// @brief Handles a text message on a greeting channel.
  ///
  /// @param stream The channel.
  /// @param text The message.
  void handle_greeting(std::uint16_t stream, std::string_view text);
  /// @brief Takes a member channel on the bridge connection closing as a
  /// sign the member may have left: forgets the stream and, once a lane or
  /// the whole seat has no open stream left, what was opened towards it, so
  /// it is opened again should the member stay; the party is read again
  /// once this pass of events is handled.
  ///
  /// @param stream The channel.
  void forget_member_channel(std::uint16_t stream);
  /// @brief Handles a party core packet from a member.
  ///
  /// @param packet The packet.
  void handle_packet(const psn::party::SessionMessage& packet);
  /// @brief Handles a member's user table.
  ///
  /// @param table The table.
  void handle_user_table(const psn::party::UserTable& table);
  /// @brief Handles a member's message in a data frame: a mute message
  /// about the user from the member the channel leads to, newer than the
  /// last one taken from them, changes whether they muted the user. Any
  /// other message is written to the debug log.
  ///
  /// @param message The frame's payload after its counter.
  /// @param account_id The member the channel leads to; zero while unknown.
  void handle_member_message(std::span<const std::byte> message,
                             std::uint64_t account_id);
  /// @brief The member whose seat a bridge connection stream leads to.
  ///
  /// @param stream The stream.
  /// @return The member's account id, or zero while unknown.
  auto member_on_stream(std::uint16_t stream) const -> std::uint64_t;
  /// @brief Tells a member on each established RUDP channel to them, on the
  /// bridge connection and directly, whether the user muted them, where the
  /// channel was told otherwise or, while muted, not at all.
  ///
  /// @param account_id The member.
  void tell_member_muted(std::uint64_t account_id);
  /// @brief Tells a member on one RUDP channel whether the user muted them,
  /// when the channel is established and was last told, or is being told,
  /// otherwise or, while muted, not at all. The channel counts as told once
  /// the member acknowledges the frame.
  ///
  /// @param connection The connection the channel is on.
  /// @param stream The channel.
  /// @param channel The exchange.
  /// @param account_id The member.
  void tell_member_muted_on(platform::PeerConnection& connection,
                            std::uint16_t stream, RudpChannel& channel,
                            std::uint64_t account_id);
  /// @brief Hands the audio thread the members the user muted and their
  /// bridge seats, whose audio is not played.
  void refresh_silenced();
  /// @brief Remembers the first line the user's audio can go out on.
  ///
  /// @param lines The lines as answered.
  void adopt_sending_line(const std::vector<platform::PeerAudioLine>& lines);
  /// @brief Answers a new offer from the bridge.
  ///
  /// @param offer The offer.
  void renegotiate(const psn::party::BridgeOffer& offer);
  /// @brief Finishes configuring once every request was accepted.
  void finish_configuring();

  /// @brief Sends a member a signalling message through PSN.
  ///
  /// @param to The member.
  /// @param type What the message carries.
  /// @param text The JSON text.
  /// @return False when it could not be sent.
  auto send_signalling(const psn::party::PartyMember& to,
                       psn::party::DivisionType type, std::string_view text)
      -> bool;
  /// @brief Writes the user's table.
  ///
  /// Over the bridge a member names its voice `voice_chat`, with no line or
  /// stream id; the bridge, not the description, ties it to the member's
  /// seat.
  ///
  /// @return The JSON text.
  auto own_user_table() -> std::string;
  /// @brief Publishes the user's properties.
  ///
  /// @return False when PSN refused them.
  auto publish_member_data() -> bool;
  /// @brief Opens a greeting channel to each member with a seat and a
  /// higher peer id that has none yet.
  void open_control_channels();
  /// @brief Opens the user's side of a member channel the bridge pairs by
  /// seat.
  ///
  /// @param channel The channel as the member announced it, labelled with
  ///     the user's seat.
  void open_member_channel(const psn::party::BridgeDataChannel& channel);
  /// @brief Sends a request on the bridge channel.
  ///
  /// @param request The request.
  /// @return False when it could not be sent.
  auto send_bridge(const psn::party::BridgeControl::Request& request) -> bool;
  /// @brief Sends text on a bridge connection data channel.
  ///
  /// @param stream The channel.
  /// @param text The text.
  void send_text(std::uint16_t stream, std::string_view text);
  /// @brief Carries out what a greeting asked for.
  ///
  /// @param stream The channel.
  /// @param channel The greeting.
  void run_greeting(std::uint16_t stream, GreetingChannel& channel);
  /// @brief Lets each member greeting channel say hello when due.
  void say_hellos();

  /// @brief The RUDP exchange on a channel, made with a fresh counter and
  /// id on first use.
  ///
  /// @param channels The connection's exchanges.
  /// @param stream The channel.
  /// @param pace When the user sends its init on it.
  /// @return The exchange.
  auto rudp_channel(RudpChannels& channels, std::uint16_t stream,
                    net::transport::rudp::channel_handshake::Pace pace)
      -> RudpChannel&;
  /// @brief Answers an RUDP packet on a member channel, hands on a data
  /// frame's message and, once the exchange is established, tells the
  /// member whether the user muted them. A frame of a type
  /// ChannelFrameCodec does not know is written to the debug log.
  ///
  /// @param connection The connection the channel is on.
  /// @param channels The connection's exchanges.
  /// @param stream The channel.
  /// @param data The message.
  /// @param pace When the user sends its init on the channel.
  /// @param account_id The member the channel leads to; zero while unknown.
  /// @return Whether it was an RUDP packet.
  auto handle_rudp(platform::PeerConnection& connection, RudpChannels& channels,
                   std::uint16_t stream, std::span<const std::byte> data,
                   net::transport::rudp::channel_handshake::Pace pace,
                   std::uint64_t account_id) -> bool;
  /// @brief Sends the frames an RUDP exchange asked for.
  ///
  /// @param connection The connection the channel is on.
  /// @param stream The channel.
  /// @param channel The exchange.
  void send_rudp(platform::PeerConnection& connection, std::uint16_t stream,
                 RudpChannel& channel);
  /// @brief Feeds an event to every bridge RUDP exchange, or to the one on
  /// a seat's channel, and sends what they ask for.
  ///
  /// @tparam Event A handshake event type.
  /// @param event The event.
  /// @param seat The seat whose channel takes it; every channel when empty.
  template <class Event>
  void tell_rudp(const Event& event, std::string_view seat);

  /// @brief Stops the audio thread if it runs and waits for it.
  void stop_audio();
  /// @brief The audio thread's body: every frame it takes the received
  /// packets, plays the mix and sends the microphone.
  void play();
  /// @brief Hands a received audio packet to the audio thread.
  ///
  /// @param arrival The packet and where it came from.
  void receive_audio(Arrival arrival);
  /// @brief Moves the packets handed over into their voices' buffers,
  /// dropping the bridge's audio of members heard directly and all audio of
  /// members the user muted.
  void absorb_arrivals();
  /// @brief Decodes a voice's due packets until a frame of samples is ready,
  /// putting silence in place of a lost packet.
  ///
  /// @param voice The voice.
  void fill(Voice& voice);
  /// @brief Mixes one frame of every voice and hands it to the listener.
  void play_frame();
  /// @brief Encodes the next queued microphone block and sends it on the
  /// bridge line and every direct line, with its audio level.
  void send_microphone_frames();

  /// @brief The direct path to a member, made untried on first use.
  ///
  /// @param member The member.
  /// @return The path.
  auto direct_path(const psn::party::PartyMember& member) -> DirectPath&;
  /// @brief Makes paths for members newly seen, handles each direct
  /// connection's events and lets each path's deadlines and offer wait run.
  void poll_directs();
  /// @brief Handles one direct connection event.
  ///
  /// @param path The path.
  /// @param event The event.
  void handle_direct(DirectPath& path, platform::PeerEvent event);
  /// @brief Feeds an event to a path's machine and carries out its effects.
  ///
  /// @tparam Event A direct-link event type.
  /// @param path The path.
  /// @param event The event.
  template <class Event>
  void feed_direct(DirectPath& path, const Event& event);
  /// @brief Carries out a path's queued effects until none are left.
  ///
  /// @param path The path.
  void drive_direct(DirectPath& path);
  /// @brief Opens a direct connection and offers it.
  ///
  /// @param path The path.
  /// @param attempt_id The attempt the connection belongs to.
  void open_offer(DirectPath& path, std::uint64_t attempt_id);
  /// @brief Opens a direct connection and answers the member's offer.
  ///
  /// @param path The path.
  /// @param attempt_id The attempt the connection belongs to.
  /// @param sdp The member's offer.
  void open_answer(DirectPath& path, std::uint64_t attempt_id,
                   std::string_view sdp);
  /// @brief Hands the audio thread the direct lines the microphone also goes
  /// out on and the bridge seats of members heard directly.
  void refresh_direct_senders();
  /// @brief Works out the members' seats on the user's bridge.
  ///
  /// @return The seats.
  auto bridge_seats() const -> BridgeSeats;
  /// @brief Refreshes the direct senders and, when live, sends the bridge
  /// the seats to exchange audio with, without reading the party.
  void resend_exchange();
  /// @brief Names a member in the log by the end of their account id.
  ///
  /// @param account_id The member.
  /// @return `member ...` and the last five digits.
  static auto member_tag(std::uint64_t account_id) -> std::string;

  /// @brief Rebuilds the status from what the visit knows and reports it
  /// when it changed.
  void refresh_status();
  /// @brief The current time.
  ///
  /// @return Microseconds on the monotonic clock.
  auto now() const -> std::chrono::microseconds;
  /// @brief Writes a log line.
  ///
  /// @param text The line.
  void note(const std::string& text) const;
  /// @brief Writes a debug line about traffic the visit does not act on, so
  /// a capture can show what a member sent.
  ///
  /// @param text The line.
  void probe(const std::string& text) const;
  /// @brief The start of a message for a probe line.
  ///
  /// @param bytes The message.
  /// @return Its first probe_bytes bytes in hex, one space between bytes.
  static auto hex_prefix(std::span<const std::byte> bytes) -> std::string;
  /// @brief Names the properties that differ between two readings of a
  /// member's `customData4`.
  ///
  /// @param before The earlier reading.
  /// @param after The later reading.
  /// @return The changed fields' names, separated by commas; empty when
  ///     none differ.
  static auto data_changes(const psn::party::MemberData& before,
                           const psn::party::MemberData& after) -> std::string;
  /// @brief Fills a buffer with random bytes.
  ///
  /// @param bytes The buffer.
  /// @return False when the source failed.
  auto random(std::span<std::byte> bytes) -> bool;

  /// @brief The host's providers.
  Ports ports_;
  /// @brief How the visit becomes a member of its party.
  Entry entry_;
  /// @brief The party; empty until a started party is created. Written only
  /// by the visit thread, under #mutex_ once the push thread runs.
  std::string party_id_;
  /// @brief Receives status and audio.
  VoiceChatListener& listener_;
  /// @brief The locale requests are sent with.
  std::string language_;
  /// @brief The user as the party core names them.
  psn::party::PartyMember me_;
  /// @brief Cancels requests and stops the threads.
  platform::StopSource stop_;

  /// @brief Guards the commands, the microphone queue and the status.
  mutable platform::Mutex mutex_;
  /// @brief Wakes the visit thread.
  platform::ConditionVariable ready_;
  /// @brief Commands not yet handled.
  std::deque<Command> commands_;
  /// @brief Microphone blocks not yet sent.
  containers::BoundedQueue<MicrophoneBlock> microphone_;
  /// @brief The status last reported.
  VoiceChatStatus status_;
  /// @brief Whether the visit thread has finished.
  bool finished_{};
  /// @brief Whether the microphone is muted, as last asked.
  bool muted_{};
  /// @brief Whether the audio is running.
  bool audio_live_{};
  /// @brief Where the push connection stands for the join. Set by the push
  /// channel's thread and by the join's wait.
  PushWait push_state_{PushWait::waiting};

  /// @brief The lifecycle's effects and counters.
  voice_lifecycle::LifecycleContext context_;
  /// @brief The lifecycle machine.
  voice_lifecycle::Lifecycle lifecycle_{context_};
  /// @brief The step the deadline was set for.
  voice_lifecycle::Step deadline_step_{voice_lifecycle::Step::idle};
  /// @brief When the current step must have finished.
  std::chrono::microseconds deadline_{};

  /// @brief The names the user goes by; set by start().
  std::optional<OwnPeer> own_;
  /// @brief The user's published properties.
  psn::party::MemberData data_;
  /// @brief Whether PSN lists the user in the party.
  bool joined_{};
  /// @brief Whether `customData3` was written.
  bool presence_published_{};
  /// @brief The other members, by account id.
  std::map<std::uint64_t, Member> members_;
  /// @brief The bridge service's base URL, once looked up.
  std::optional<std::string> base_url_;
  /// @brief The party's bridge.
  std::optional<psn::rest::CreatedBridge> bridge_;
  /// @brief The user's seat on it.
  std::optional<psn::rest::BridgeSeatOffer> seat_;
  /// @brief Whether the first answer reached the bridge.
  bool answered_{};
  /// @brief The bridge's candidates from its first offer, held back until
  /// the bridge has the answer so no check reaches it before it can reply.
  std::vector<std::string> bridge_candidates_;
  /// @brief The connection to the bridge.
  std::unique_ptr<platform::PeerConnection> connection_;
  /// @brief The bridge channel.
  std::optional<std::uint16_t> bridge_stream_;
  /// @brief The line the user's audio goes out on.
  std::optional<platform::PeerAudioLine> sending_line_;
  /// @brief Whose audio each line carries, by mid.
  std::map<std::string, std::string> line_seats_;
  /// @brief Writes bridge requests.
  psn::party::BridgeControl control_;
  /// @brief Configuration requests not yet answered.
  std::set<std::uint64_t> configuring_;
  /// @brief Greeting channels on the bridge connection, by stream.
  std::map<std::uint16_t, GreetingChannel> greetings_;
  /// @brief Labels and seats a member channel was opened towards. A lane's
  /// label is forgotten once none of its streams is open, and the seat once
  /// none of the seat's streams is.
  std::set<std::string> opened_towards_;
  /// @brief The open member channels on the bridge connection, by stream.
  std::map<std::uint16_t, MemberStream> member_streams_;
  /// @brief Seats the bridge reported deleted, or whose channels it deleted;
  /// no channel is opened towards them again.
  std::set<std::string> departed_seats_;
  /// @brief Other peers the bridge announced on the user's bridge and has not
  /// reported deleted, so a member seated before their customData4 shows it
  /// still counts on leaving.
  std::set<std::string> bridge_peers_;
  /// @brief Whether the party is to be read again once this pass of events
  /// is handled, so several closing channels cause one read.
  bool reread_due_{};
  /// @brief RUDP exchanges on the bridge connection's member channels.
  RudpChannels rudp_;
  /// @brief The RUDP channel to each member's seat, by seat.
  std::map<std::string, std::uint16_t> rudp_streams_;
  /// @brief Whether any member's user table arrived, after which the user
  /// answers a member's RUDP init with its own.
  bool tables_heard_{};
  /// @brief Writes signalling messages.
  psn::party::Signalling signalling_;
  /// @brief Packets sent to each member, by account id.
  std::map<std::uint64_t, std::uint32_t> sent_packets_;
  /// @brief Messages sent to each member in data frames, by account id.
  std::map<std::uint64_t, std::uint32_t> sent_messages_;
  /// @brief The members the user muted for the rest of the visit.
  std::set<std::uint64_t> muted_members_;
  /// @brief Joins each member's divided messages, by account id.
  std::map<std::uint64_t, psn::party::Division> divisions_;
  /// @brief The direct path to each member, by account id. A path stays
  /// after its connection is dropped, so it keeps its attempt count and is
  /// not offered again until the member asks.
  std::map<std::uint64_t, DirectPath> directs_;

  /// @brief Encodes the microphone.
  std::optional<media::VoiceEncoder> encoder_;
  /// @brief The RTP timestamp of the next microphone frame.
  std::uint32_t timestamp_{};
  /// @brief Guards what the visit and audio threads share: the packets
  /// handed over, the line seats, the sending line, the talking times and
  /// the direct lines and seats.
  mutable platform::Mutex audio_mutex_;
  /// @brief Packets the visit thread received, for the audio thread.
  containers::BoundedQueue<Arrival> arrived_;
  /// @brief Whether the audio thread is to stop.
  bool audio_stopping_{};
  /// @brief The audio thread.
  platform::Thread audio_thread_;
  /// @brief The voices playing, by the direct member's account id (zero for
  /// the bridge) and SSRC.
  std::map<std::pair<std::uint64_t, std::uint32_t>, Voice> voices_;
  /// @brief Until when each seat shows as talking.
  std::map<std::string, std::chrono::microseconds> talking_until_;
  /// @brief Until when the user shows as talking.
  std::chrono::microseconds talking_self_until_{};
  /// @brief The connected direct lines the microphone also goes out on.
  /// Guarded by #audio_mutex_.
  std::vector<std::pair<std::shared_ptr<platform::PeerConnection>,
                        platform::PeerAudioLine>>
      direct_senders_;
  /// @brief The bridge seats of members heard directly, whose bridge audio
  /// is not played. Guarded by #audio_mutex_.
  std::set<std::string> direct_seats_;
  /// @brief The members the user muted, whose direct audio is not played.
  /// Guarded by #audio_mutex_.
  std::set<std::uint64_t> silenced_accounts_;
  /// @brief The bridge seats of the members the user muted, whose bridge
  /// audio is not played. Guarded by #audio_mutex_.
  std::set<std::string> silenced_seats_;

  /// @brief The visit thread.
  platform::Thread visit_thread_;
  /// @brief The visit's place on the account's push channel; empty when
  /// the channel refused it.
  std::optional<users::PushChannel::Subscription> push_;
};

}  // namespace libchiaking::party
