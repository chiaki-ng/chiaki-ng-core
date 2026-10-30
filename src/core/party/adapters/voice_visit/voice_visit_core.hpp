/// @file
/// @brief Declares VoiceChat::Core, which runs one visit to a party's voice
/// chat: it drives the visit's lifecycle, talks to PSN and the bridge, keeps
/// the peer connection and moves audio.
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
#include "src/core/party/model/voice_lifecycle.hpp"
#include "src/core/psn/party/bridge_control.hpp"
#include "src/core/psn/party/division.hpp"
#include "src/core/psn/party/member_data.hpp"
#include "src/core/psn/party/session_message.hpp"
#include "src/core/psn/party/signalling.hpp"
#include "src/core/psn/rest/push/push.hpp"
#include "src/core/psn/rest/rtc_bridge/rtc_bridge.hpp"
#include "src/core/psn/rest/session_manager/party_sessions.hpp"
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
/// The visit thread owns the lifecycle machine and everything the visit
/// acquires; it carries out each effect and feeds back the result. A second
/// thread listens on a push channel opened as the mobile app and hands the
/// party's notifications to the visit thread. The public calls only queue
/// commands. Destroying the object asks the visit to leave, waits up to
/// leave_wait for it, then stops both threads.
class VoiceChat::Core {
 public:
  /// @brief The host's providers a visit uses. Every reference is borrowed
  /// and must outlive the visit.
  struct Ports {
    /// @brief The signed-in user.
    users::PsUser& user;
    /// @brief Sends PSN and bridge requests.
    platform::HttpProvider& http;
    /// @brief Opens the push channel.
    platform::WebSocketProvider& websocket;
    /// @brief Opens the connection to the bridge.
    platform::PeerConnectionProvider& peers;
    /// @brief Starts the threads and makes the locks.
    platform::ThreadingProvider& threading;
    /// @brief The monotonic clock every time is read from.
    const platform::ClockProvider& clock;
    /// @brief Random bytes for the peer id and push context.
    platform::SecureRandomProvider& random;
    /// @brief Receives log lines; may be null.
    platform::DiagnosticsProvider* log;
    /// @brief EXPERIMENT: how long the direct path waits at each step.
    struct DirectTimings {
      /// @brief How long to wait for a member's own offer before offering
      /// to them.
      std::chrono::milliseconds offer_wait{std::chrono::seconds{5}};
      /// @brief How long an interrupted direct connection may take to
      /// recover before the member goes back to the bridge.
      std::chrono::milliseconds recovery{std::chrono::seconds{5}};
    };
    /// @brief EXPERIMENT: the direct path's waits.
    DirectTimings direct_timings{};
  };

  /// @brief The STUN server a party's members use.
  static constexpr std::string_view stun_server =
      "stun:stn.np.community.playstation.net:3478";
  /// @brief How long any step before going live may take.
  static constexpr std::chrono::seconds step_deadline{30};
  /// @brief How long the destructor waits for leaving to finish.
  static constexpr std::chrono::seconds leave_wait{5};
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
  /// @brief The peak sample above which a frame counts as speech.
  static constexpr std::int32_t talking_peak = 1500;
  /// @brief How often a control channel's waiting side says hello.
  static constexpr std::chrono::seconds hello_interval{3};
  /// @brief What both sides of a control channel say first.
  static constexpr std::string_view hello = "hello";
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
  /// @brief Leaves the party and stops both threads.
  ~Core();
  /// @brief Not copyable.
  Core(const Core&) = delete;
  /// @brief Not copy-assignable.
  auto operator=(const Core&) -> Core& = delete;

  /// @brief Starts the visit and push threads.
  ///
  /// @return False when a thread could not be started.
  [[nodiscard]] auto start() -> bool;
  /// @brief Queues a request to leave.
  void leave();
  /// @brief Queues a mute change.
  ///
  /// @param muted Whether to mute.
  void set_microphone_muted(bool muted);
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
  /// @brief Command: a party notification arrived.
  struct PushCommand {
    /// @brief The notification.
    psn::rest::Notification notification;
  };
  /// @brief Anything queued for the visit thread.
  using Command = std::variant<LeaveCommand, MuteCommand, PushCommand>;
  /// @brief One microphone block.
  using MicrophoneBlock = std::array<std::int16_t, samples_per_frame>;

  /// @brief A member as the visit knows them.
  struct Member {
    /// @brief The member.
    psn::party::PartyMember member;
    /// @brief Their online id.
    std::string online_id;
    /// @brief Their published properties.
    psn::party::MemberData data;
    /// @brief Their party core peer id, once their user table arrived.
    std::string peer_id;
    /// @brief Their signalling version from their user table.
    std::uint32_t signalling_version{};
    /// @brief Whether this side's user table was sent to them.
    bool told{};
  };

  /// @brief A control channel to one member through the bridge.
  struct ControlChannel {
    /// @brief The member's seat, once known.
    std::string seat;
    /// @brief Whether this side waits for a hello rather than sending them.
    bool answers_hello{};
    /// @brief Whether anything arrived on it.
    bool established{};
    /// @brief When this side last said hello.
    std::optional<std::chrono::microseconds> said_hello;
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
    /// @brief The seat whose audio this is, when the offer named it.
    std::string seat;
    /// @brief Decoded samples not yet played.
    std::deque<std::int16_t> pcm;
  };

  /// @brief The visit thread's body.
  void run();
  /// @brief The push thread's body.
  void listen();
  /// @brief Carries out queued effects until none are left.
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

  /// @brief Waits for the push connection, or for leaving to be asked,
  /// then makes the push context a membership names.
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
  /// @brief Reads the party and feeds PartyRead.
  void read_party();
  /// @brief Creates a bridge.
  void create_bridge();
  /// @brief Publishes the created bridge.
  void publish_bridge();
  /// @brief Takes a seat on the bridge.
  void take_seat();
  /// @brief Opens the connection and answers the seat's offer.
  void answer_offer();
  /// @brief Sends the bridge its configuration.
  void configure();
  /// @brief Starts the audio.
  void start_audio();
  /// @brief Refreshes the party, tells members where the user sits and
  /// subscribes to their audio.
  void sync_members();
  /// @brief Gives back everything acquired.
  void clean_up();

  /// @brief Handles one queued command.
  ///
  /// @param command The command.
  void handle(Command command);
  /// @brief Handles one connection event.
  ///
  /// @param event The event.
  void handle(platform::PeerEvent event);
  /// @brief Handles a message on the bridge channel.
  ///
  /// @param text The message.
  void handle_bridge(std::string_view text);
  /// @brief Handles a message on a control channel.
  ///
  /// @param stream The channel.
  /// @param text The message.
  void handle_control(std::uint16_t stream, std::string_view text);
  /// @brief Handles a party core packet from a member.
  ///
  /// @param packet The packet.
  void handle_packet(const psn::party::SessionMessage& packet);
  /// @brief Handles a member's user table.
  ///
  /// @param table The table.
  void handle_user_table(const psn::party::UserTable& table);
  /// @brief Remembers the first line the user's audio can go out on.
  ///
  /// @param lines The lines as answered.
  void adopt_sending_line(const std::vector<platform::PeerAudioLine>& lines);
  /// @brief The track id the user's audio is sent and announced with.
  ///
  /// @return `<peer id>_<account id>_CELT/40`.
  auto track_name() const -> std::string;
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
  /// @brief Writes this side's user table.
  ///
  /// @return The JSON text.
  auto own_user_table() -> std::string;
  /// @brief Publishes the user's properties.
  ///
  /// @return False when PSN refused them.
  auto publish_member_data() -> bool;
  /// @brief Opens the control channels this side is to open.
  void open_control_channels();
  /// @brief Sends a request on the bridge channel.
  ///
  /// @param request The request.
  /// @return False when it could not be sent.
  auto send_bridge(const psn::party::BridgeControl::Request& request) -> bool;
  /// @brief Sends text on a data channel.
  ///
  /// @param stream The channel.
  /// @param text The text.
  void send_text(std::uint16_t stream, std::string_view text);

  /// @brief Stops the audio thread if it runs and waits
  /// for it.
  void stop_audio();
  /// @brief The audio thread's body: every frame it takes the received
  /// packets, plays the mix and sends the microphone.
  void play();
  /// @brief Hands a received audio packet to the audio thread.
  ///
  /// @param arrival The packet and where it came from.
  void receive_audio(Arrival arrival);
  /// @brief Moves the packets handed over into their voices' buffers.
  void absorb_arrivals();
  /// @brief Decodes a voice's due packets until a frame of samples is ready,
  /// putting silence in place of a lost packet.
  ///
  /// @param voice The voice.
  void fill(Voice& voice);
  /// @brief Mixes one frame of every voice and hands it to the listener.
  void play_frame();
  /// @brief Encodes and sends the queued microphone blocks.
  void send_microphone_frames();
  /// @brief Says hello on control channels whose turn it is.
  void say_hellos();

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
  /// @brief Cancels requests and stops both threads.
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

  /// @brief The lifecycle's effects and counters.
  voice_lifecycle::LifecycleContext context_;
  /// @brief The lifecycle machine.
  voice_lifecycle::Lifecycle lifecycle_{context_};
  /// @brief The step the deadline was set for.
  voice_lifecycle::Step deadline_step_{voice_lifecycle::Step::idle};
  /// @brief When the current step must have finished.
  std::chrono::microseconds deadline_{};

  /// @brief This side's party core peer id.
  std::string peer_id_;
  /// @brief The user's published properties.
  psn::party::MemberData data_;
  /// @brief Whether PSN lists the user in the party.
  bool joined_{};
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
  /// @brief Control channels, by stream.
  std::map<std::uint16_t, ControlChannel> control_channels_;
  /// @brief Seats a control channel was opened towards.
  std::set<std::string> opened_towards_;
  /// @brief Writes signalling messages.
  psn::party::Signalling signalling_;
  /// @brief Packets sent to each member, by account id.
  std::map<std::uint64_t, std::uint32_t> sent_packets_;
  /// @brief Joins each member's divided messages, by account id.
  std::map<std::uint64_t, psn::party::Division> divisions_;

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

  /// @brief The visit thread.
  platform::Thread visit_thread_;
  /// @brief The push thread.
  platform::Thread push_thread_;
  /// @brief EXPERIMENT: reads the party every 250 ms after joining.
  platform::Thread watch_thread_;
  /// @brief EXPERIMENT: the watch loop.
  void watch_membership();
  /// @brief EXPERIMENT: this side's RUDP state on one channel.
  struct RudpState {
    /// @brief This side's counter.
    std::uint16_t counter{};
    /// @brief This side's 12-byte handshake.
    std::array<std::byte, 12> handshake{};
    /// @brief Whether the handshake completed.
    bool established{};
    /// @brief Whether the member's init arrived.
    bool their_init{};
    /// @brief The member's counter from its init.
    std::uint16_t their_counter{};
    /// @brief Whether this side sent its init.
    bool sent_init{};
  };
  /// @brief EXPERIMENT: microphone level over the last second.
  std::int32_t mic_peak_{};
  /// @brief EXPERIMENT: microphone blocks in the last second.
  int mic_blocks_{};
  /// @brief EXPERIMENT: encoded bytes in the last second.
  std::size_t mic_bytes_{};
  /// @brief EXPERIMENT: the RUDP channel to each member's seat.
  std::map<std::string, std::uint16_t> rudp_streams_;
  /// @brief Whether the party push connection was tried, so the join can
  /// follow it. Guarded by mutex_.
  bool push_ready_{};
  /// @brief EXPERIMENT: whether customData3 was written.
  bool presence_published_{};
  /// @brief EXPERIMENT: writes customData3 as the PS App does.
  void publish_presence();
  /// @brief EXPERIMENT: this side's device id as the party lists it.
  std::string device_peer_id_;
  /// @brief EXPERIMENT: whether a member's user table arrived.
  bool members_have_table_{};
  /// @brief EXPERIMENT: answers a member's RUDP handshake.
  ///
  /// @param connection The connection the channel is on.
  /// @param states This side's RUDP state on the connection's channels.
  /// @param stream The channel.
  /// @param data The message.
  /// @param greet_at_once Whether to send this side's init as soon as the
  ///     member's arrives, as on a direct connection, rather than once user
  ///     tables are exchanged.
  /// @return Whether it was an RUDP packet.
  auto answer_rudp(platform::PeerConnection& connection,
                   std::map<std::uint16_t, RudpState>& states,
                   std::uint16_t stream, std::span<const std::byte> data,
                   bool greet_at_once) -> bool;
  /// @brief EXPERIMENT: the RUDP state of a channel, seeded on first use.
  auto rudp_state(std::map<std::uint16_t, RudpState>& states,
                  std::uint16_t stream) -> RudpState&;
  /// @brief EXPERIMENT: sends one RUDP frame on a channel.
  void send_rudp(platform::PeerConnection& connection, std::uint16_t stream,
                 unsigned frame_type, std::vector<std::byte> payload,
                 std::string_view what);
  /// @brief EXPERIMENT: sends this side's RUDP init once the member's arrived.
  void start_rudp(platform::PeerConnection& connection,
                  std::map<std::uint16_t, RudpState>& states,
                  std::uint16_t stream);
  /// @brief EXPERIMENT: this side's RUDP state on each channel.
  std::map<std::uint16_t, RudpState> rudp_;
  /// @brief Opens a channel another seat set up through the bridge.
  ///
  /// @param channel The channel the bridge announced.
  void open_member_channel(const psn::party::BridgeDataChannel& channel);

  /// @brief EXPERIMENT: where the direct path to one member stands.
  enum class DirectStage : std::uint8_t {
    /// @brief Offering or answering; the member is still heard through the
    /// bridge.
    connecting,
    /// @brief ICE and DTLS completed. Once the member's audio arrives on a
    /// connection with a line of the user's, the member is heard on the
    /// direct line only and left out of the bridge exchange.
    connected,
    /// @brief The connection lost ICE after connecting; the member is heard
    /// through the bridge again until it recovers or the recovery wait ends.
    interrupted,
    /// @brief No direct connection; the member is heard through the bridge.
    bridged,
  };

  /// @brief EXPERIMENT: the direct path to one member, beside the bridge.
  struct DirectLink {
    /// @brief The member.
    psn::party::PartyMember member;
    /// @brief The connection; null once dropped. Shared with the audio thread
    /// while it sends.
    std::shared_ptr<platform::PeerConnection> connection;
    /// @brief The line the user's audio goes out on.
    std::optional<platform::PeerAudioLine> line;
    /// @brief Whether this side made the offer.
    bool offering{};
    /// @brief Where the path stands.
    DirectStage stage{DirectStage::bridged};
    /// @brief When the attempt started.
    std::chrono::microseconds started{};
    /// @brief When the connection was interrupted, while it is.
    std::chrono::microseconds interrupted_at{};
    /// @brief Whether the member's audio arrived on this connection.
    bool heard{};
    /// @brief The attempt count both sides repeat in topology messages: the
    /// current attempt's while one runs, the next one's after falling back.
    /// A topology message with a lower count is stale and ignored; a higher
    /// one is adopted.
    std::int32_t retry_count{};
    /// @brief RTP packets received.
    std::size_t media_packets{};
    /// @brief This side's RUDP state on the connection's channels.
    std::map<std::uint16_t, RudpState> rudp;
  };
  /// @brief EXPERIMENT: how long a direct attempt may take to connect.
  static constexpr std::chrono::seconds direct_deadline{18};
  /// @brief EXPERIMENT: when each member was first seen without a direct
  /// connection, by account id.
  std::map<std::uint64_t, std::chrono::microseconds> direct_seen_;
  /// @brief EXPERIMENT: the connected direct lines the microphone also goes
  /// out on. Guarded by audio_mutex_.
  std::vector<std::pair<std::shared_ptr<platform::PeerConnection>,
                        platform::PeerAudioLine>>
      direct_senders_;
  /// @brief EXPERIMENT: the bridge seats of members connected directly, whose
  /// bridge audio is not played. Guarded by audio_mutex_.
  std::set<std::string> direct_seats_;
  /// @brief EXPERIMENT: hands the audio thread the connected direct lines and
  /// the bridge seats they replace.
  void refresh_direct_senders();
  /// @brief EXPERIMENT: whether a link carries its member's audio both ways,
  /// so the bridge is not to.
  ///
  /// @param link The link.
  /// @return True while connected with a line of the user's and the
  ///     member's audio arrived on it.
  static auto carries(const DirectLink& link) -> bool;
  /// @brief EXPERIMENT: whether a member is heard directly.
  ///
  /// @param account_id The member.
  /// @return True while their link carries them.
  auto connected_directly(std::uint64_t account_id) const -> bool;
  /// @brief EXPERIMENT: the lowest attempt count a member's topology message
  /// may carry to be acted on.
  ///
  /// @param account_id The member.
  /// @return Their path's count, or zero before any attempt.
  auto expected_retry_count(std::uint64_t account_id) const -> std::int32_t;
  /// @brief EXPERIMENT: the members' seats on the user's bridge.
  struct BridgeSeats {
    /// @brief Every known seat, for the member channels.
    std::vector<std::string> all;
    /// @brief The seats the bridge is to exchange audio with: those of
    /// members not heard directly.
    std::vector<std::string> exchanged;
  };
  /// @brief EXPERIMENT: works out the members' seats on the user's bridge.
  ///
  /// @return The seats.
  auto bridge_seats() const -> BridgeSeats;
  /// @brief EXPERIMENT: hands the audio thread the direct lines and seats and
  /// sends the bridge the seats to exchange with, without reading the party.
  void resend_exchange();
  /// @brief EXPERIMENT: direct connections, by account id. An entry stays
  /// after its connection is dropped, so a member is offered to once until
  /// they ask to reconnect.
  std::map<std::uint64_t, DirectLink> directs_;
  /// @brief EXPERIMENT: starts a direct connection by offering.
  ///
  /// @param member The member.
  /// @param retry_count The attempt count.
  void offer_direct(const psn::party::PartyMember& member,
                    std::int32_t retry_count);
  /// @brief EXPERIMENT: answers a member's direct offer.
  ///
  /// @param offer The offer.
  void answer_direct(const psn::party::SdpExchange& offer);
  /// @brief EXPERIMENT: handles each direct connection's events and drops
  /// those that missed their deadline.
  void poll_directs();
  /// @brief EXPERIMENT: handles one direct connection event.
  ///
  /// @param link The connection.
  /// @param event The event.
  void handle_direct(DirectLink& link, platform::PeerEvent event);
  /// @brief EXPERIMENT: closes a direct connection and goes back to the
  /// bridge for the member, resending the bridge exchange when the link
  /// carried them.
  ///
  /// @param link The connection.
  /// @param why Logged.
  /// @param fallback_code When set, tells the member to use the bridge with
  ///     this failure code and moves the path to its next attempt count.
  void drop_direct(DirectLink& link, std::string_view why,
                   std::optional<std::int32_t> fallback_code);
  /// @brief EXPERIMENT: tells a member to use the bridge with the path's
  /// attempt count, then moves the path to its next count.
  ///
  /// @param link The path.
  /// @param code The failure code.
  void send_bridge_fallback(DirectLink& link, std::int32_t code);
};

}  // namespace libchiaking::party
