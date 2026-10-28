#include "src/core/party/adapters/voice_visit/voice_visit_core.hpp"

#include "libchiaking/platform/diagnostics/provider.hpp"
#include "src/core/users/ports/party_calls.hpp"
#include "src/core/utils/text/ascii.hpp"
#include "src/core/utils/text/uuid.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

namespace libchiaking::party {

namespace lifecycle = voice_lifecycle;
namespace party_wire = psn::party;

VoiceChat::Core::Core(Ports ports, std::string party_id,
                      VoiceChatListener& listener)
    : ports_(ports),
      party_id_(std::move(party_id)),
      listener_(listener),
      language_(ports.user.account_context().locale().value_or(
          std::string{default_locale})),
      me_{.account_id = ports.user.account_id().value(),
          .platform = party_wire::party_platform_mobile_app},
      mutex_(ports.threading),
      ready_(ports.threading, ports.clock),
      microphone_(
          microphone_capacity,
          containers::BoundedQueue<MicrophoneBlock>::WhenFull::shed_oldest),
      audio_mutex_(ports.threading),
      arrived_(most_arrived,
               containers::BoundedQueue<
                   platform::PeerMediaPacket>::WhenFull::shed_oldest) {}

VoiceChat::Core::~Core() {
  leave();
  if (visit_thread_.joinable()) {
    platform::Lock lock{mutex_};
    static_cast<void>(
        ready_.wait_for(lock, leave_wait, [this] { return finished_; }));
  }
  stop_.request_stop();
  ready_.notify_all();
  if (visit_thread_.joinable()) static_cast<void>(visit_thread_.join());
  stop_audio();
  if (push_thread_.joinable()) static_cast<void>(push_thread_.join());
}

auto VoiceChat::Core::start() -> bool {
  std::array<std::byte, party_wire::Signalling::peer_id_bytes> random_id{};
  if (!random(random_id)) return false;
  peer_id_ = party_wire::Signalling::peer_id(random_id);
  auto visit = platform::Thread::start(ports_.threading, "party voice",
                                       platform::ThreadRole::unspecified,
                                       [this] { run(); });
  if (!visit) return false;
  visit_thread_ = std::move(visit).value();
  auto push = platform::Thread::start(ports_.threading, "party push",
                                      platform::ThreadRole::unspecified,
                                      [this] { listen(); });
  if (push) push_thread_ = std::move(push).value();
  return true;
}

void VoiceChat::Core::leave() {
  {
    platform::Lock lock{mutex_};
    commands_.emplace_back(LeaveCommand{});
  }
  ready_.notify_all();
}

void VoiceChat::Core::set_microphone_muted(bool muted) {
  {
    platform::Lock lock{mutex_};
    muted_ = muted;
    if (muted) microphone_.clear();
    commands_.emplace_back(MuteCommand{muted});
  }
  ready_.notify_all();
}

auto VoiceChat::Core::send_microphone(
    std::span<const std::int16_t, samples_per_frame> samples) -> bool {
  platform::Lock lock{mutex_};
  if (!audio_live_ || muted_) return false;
  MicrophoneBlock block{};
  std::ranges::copy(samples, block.begin());
  return microphone_.push(block);
}

auto VoiceChat::Core::status() const -> VoiceChatStatus {
  platform::Lock lock{mutex_};
  return status_;
}

auto VoiceChat::Core::now() const -> std::chrono::microseconds {
  return std::chrono::microseconds{
      static_cast<std::int64_t>(ports_.clock.now_microseconds())};
}

void VoiceChat::Core::note(const std::string& text) const {
  if (ports_.log == nullptr) return;
  ports_.log->write({platform::LogSeverity::info, "[PARTY] " + text});
}

auto VoiceChat::Core::random(std::span<std::byte> bytes) -> bool {
  return ports_.random.fill_bytes(bytes).has_value();
}

void VoiceChat::Core::run() {
  static_cast<void>(lifecycle_.process(lifecycle::Start{attempt}));
  refresh_status();
  drive();
  while (true) {
    {
      platform::Lock lock{mutex_};
      if (finished_) break;
    }
    std::deque<Command> commands;
    {
      platform::Lock lock{mutex_};
      if (commands_.empty() && !connection_)
        static_cast<void>(
            ready_.wait_for(lock, idle_wait, stop_.token(),
                            [this] { return !commands_.empty(); }));
      commands.swap(commands_);
    }
    for (auto& command : commands) {
      handle(std::move(command));
      drive();
    }
    if (connection_) {
      for (int handled = 0; handled < 64 && connection_; ++handled) {
        auto event = connection_->next_event(
            stop_.token(),
            handled == 0 ? idle_wait : std::chrono::milliseconds::zero());
        if (!event || !*event) break;
        handle(std::move(**event));
        drive();
      }
    }
    if (stop_.stop_requested() &&
        lifecycle_.state() != lifecycle::Step::leaving) {
      fail(lifecycle::Error::timeout);
      drive();
    }
    say_hellos();
    refresh_status();
    const auto step = lifecycle_.state();
    if (step != deadline_step_) {
      deadline_step_ = step;
      deadline_ = now() + step_deadline;
    } else if (step != lifecycle::Step::live &&
               step != lifecycle::Step::leaving && now() > deadline_) {
      note("step timed out");
      fail(lifecycle::Error::timeout);
    }
    drive();
  }
  ready_.notify_all();
}

void VoiceChat::Core::listen() {
  while (!stop_.stop_requested()) {
    {
      platform::Lock lock{mutex_};
      if (finished_) return;
    }
    net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                             ports_.log};
    auto server = users::PartyCalls{ports_.user}.push_server(client);
    std::unique_ptr<platform::WebSocketConnection> connection;
    if (server) {
      auto channel = psn::rest::PushChannelRequest::create(
          server->token, server->fqdn, psn::rest::PushApp::mobile);
      if (channel) {
        auto connected =
            ports_.websocket.connect(channel->request(), stop_.token());
        if (connected) connection = std::move(connected.value());
      }
    }
    if (connection) {
      note("listening for party pushes");
      while (!stop_.stop_requested()) {
        auto message = connection->receive(stop_.token());
        if (!message) break;
        auto push = psn::rest::Notification::parse(message->payload.bytes());
        const auto type = push.type();
        if (type != psn::rest::NotificationType::party_changed &&
            type != psn::rest::NotificationType::party_message_created &&
            type != psn::rest::NotificationType::party_deleted)
          continue;
        if (!push.belongs_to_session(party_id_, true)) continue;
        {
          platform::Lock lock{mutex_};
          commands_.emplace_back(PushCommand{std::move(push)});
        }
        ready_.notify_all();
      }
      static_cast<void>(connection->close());
    }
    platform::Lock lock{mutex_};
    static_cast<void>(ready_.wait_for(lock, std::chrono::seconds{3},
                                      stop_.token(),
                                      [this] { return finished_; }));
  }
}

template <class Event>
void VoiceChat::Core::feed(const Event& event) {
  if (!lifecycle_.process(event)) note("event refused in this step");
  refresh_status();
}

void VoiceChat::Core::fail(lifecycle::Error error) {
  note("failed: " + std::to_string(static_cast<int>(error)));
  feed(lifecycle::Failed{attempt, error});
}

void VoiceChat::Core::drive() {
  while (!context_.effects.empty()) {
    auto effect = std::move(context_.effects.front());
    context_.effects.pop_front();
    std::visit(
        [this](const auto& step) {
          using Step = std::decay_t<decltype(step)>;
          if constexpr (std::is_same_v<Step, lifecycle::JoinParty>)
            join_party();
          else if constexpr (std::is_same_v<Step, lifecycle::ReadParty>)
            read_party();
          else if constexpr (std::is_same_v<Step, lifecycle::CreateBridge>)
            create_bridge();
          else if constexpr (std::is_same_v<Step, lifecycle::PublishBridge>)
            publish_bridge();
          else if constexpr (std::is_same_v<Step, lifecycle::TakeSeat>)
            take_seat();
          else if constexpr (std::is_same_v<Step, lifecycle::AnswerOffer>)
            answer_offer();
          else if constexpr (std::is_same_v<Step, lifecycle::Configure>)
            configure();
          else if constexpr (std::is_same_v<Step, lifecycle::StartAudio>)
            start_audio();
          else if constexpr (std::is_same_v<Step, lifecycle::SyncMembers>)
            sync_members();
          else if constexpr (std::is_same_v<Step, lifecycle::Cleanup>)
            clean_up();
          else if constexpr (std::is_same_v<Step, lifecycle::PublishLeft>) {
            platform::Lock lock{mutex_};
            finished_ = true;
          } else {
            platform::Lock lock{mutex_};
            finished_ = true;
          }
        },
        effect);
  }
  refresh_status();
}

void VoiceChat::Core::join_party() {
  std::array<std::byte, 16> random_context{};
  if (!random(random_context)) {
    fail(lifecycle::Error::join_refused);
    return;
  }
  const auto context = text::Uuid::version4(random_context);
  const auto encoded = data_.encoded();
  net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                           ports_.log};
  auto joined = users::PartyCalls{ports_.user}.party_join(
      client, party_id_, context.view(), encoded.value_or(""), language_);
  if (!joined) {
    note("join refused, HTTP " + std::to_string(joined.error().http_status));
    fail(lifecycle::Error::join_refused);
    return;
  }
  joined_ = true;
  note("joined the party");
  feed(lifecycle::Joined{attempt});
}

void VoiceChat::Core::read_party() {
  net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                           ports_.log};
  auto read =
      users::PartyCalls{ports_.user}.party_read(client, party_id_, language_);
  if (!read) {
    note("party unreadable, HTTP " + std::to_string(read.error().http_status));
    if (lifecycle_.state() == lifecycle::Step::reading)
      fail(lifecycle::Error::party_unreadable);
    return;
  }
  std::map<std::uint64_t, Member> members;
  for (const auto& listed : read->members) {
    if (listed.member == me_) continue;
    auto& member = members[listed.member.account_id];
    if (const auto known = members_.find(listed.member.account_id);
        known != members_.end())
      member = known->second;
    member.member = listed.member;
    member.online_id = listed.online_id;
    if (!listed.custom_data4.empty())
      if (auto data = party_wire::MemberData::read(listed.custom_data4)) {
        auto seat = std::move(member.data.bridge_seat);
        member.data = std::move(*data);
        if (!member.data.bridge_seat) member.data.bridge_seat = std::move(seat);
      }
  }
  members_ = std::move(members);
  if (!bridge_ && read->bridge)
    bridge_ =
        psn::rest::CreatedBridge{.bridge_id = read->bridge->bridge_id,
                                 .bridge_token = read->bridge->bridge_token};
  note("party read: " + std::to_string(members_.size()) +
       " other members, bridge " + (bridge_ ? "present" : "absent"));
  if (lifecycle_.state() == lifecycle::Step::reading)
    feed(lifecycle::PartyRead{attempt, bridge_.has_value()});
}

void VoiceChat::Core::create_bridge() {
  net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                           ports_.log};
  users::PartyCalls calls{ports_.user};
  if (!base_url_) {
    auto base = calls.bridge_base_url(client);
    if (!base) {
      fail(lifecycle::Error::bridge_refused);
      return;
    }
    base_url_ = std::move(*base);
  }
  auto created = calls.bridge_create(client, *base_url_);
  if (!created) {
    note("bridge not created, HTTP " +
         std::to_string(created.error().http_status));
    fail(lifecycle::Error::bridge_refused);
    return;
  }
  bridge_ = std::move(*created);
  feed(lifecycle::BridgeCreated{attempt});
}

void VoiceChat::Core::publish_bridge() {
  net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                           ports_.log};
  auto published = users::PartyCalls{ports_.user}.party_publish_bridge(
      client, party_id_,
      psn::rest::PartySessionBridge{.bridge_id = bridge_->bridge_id,
                                    .bridge_token = bridge_->bridge_token},
      language_);
  if (!published) {
    fail(lifecycle::Error::bridge_refused);
    return;
  }
  if (*published == psn::rest::BridgePublication::taken) {
    bridge_.reset();
    feed(lifecycle::BridgeTaken{attempt});
    return;
  }
  feed(lifecycle::BridgePublished{attempt});
}

void VoiceChat::Core::take_seat() {
  net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                           ports_.log};
  users::PartyCalls calls{ports_.user};
  if (!base_url_) {
    auto base = calls.bridge_base_url(client);
    if (!base) {
      fail(lifecycle::Error::bridge_refused);
      return;
    }
    base_url_ = std::move(*base);
  }
  auto seat = calls.bridge_take_seat(client, *base_url_, *bridge_);
  if (!seat) {
    note("no seat, HTTP " + std::to_string(seat.error().http_status));
    fail(lifecycle::Error::bridge_refused);
    return;
  }
  seat_ = std::move(*seat);
  {
    platform::Lock lock{audio_mutex_};
    for (const auto& line : seat_->offer.lines)
      line_seats_[line.mid] = line.peer_id;
  }
  note("seated on the bridge");
  feed(lifecycle::SeatOffered{attempt});
}

void VoiceChat::Core::answer_offer() {
  auto opened = ports_.peers.open(
      platform::PeerConnectionProfile{.ice_servers = {std::string{stun_server}},
                                      .media_name = peer_id_,
                                      .track_name = track_name()});
  if (!opened) {
    fail(lifecycle::Error::offer_unusable);
    return;
  }
  connection_ = std::move(opened.value());
  auto channel =
      connection_->open_channel(party_wire::BridgeControl::channel_label, "");
  if (!channel) {
    fail(lifecycle::Error::offer_unusable);
    return;
  }
  bridge_stream_ = *channel;
  auto lines = connection_->answer(seat_->offer.sdp);
  if (!lines) {
    note("offer unusable");
    fail(lifecycle::Error::offer_unusable);
    return;
  }
  adopt_sending_line(*lines);
}

void VoiceChat::Core::renegotiate(const party_wire::BridgeOffer& offer) {
  if (!connection_) return;
  {
    platform::Lock lock{audio_mutex_};
    for (const auto& line : offer.lines) line_seats_[line.mid] = line.peer_id;
  }
  auto lines = connection_->answer(offer.sdp);
  if (!lines) {
    note("new offer unusable");
    return;
  }
  adopt_sending_line(*lines);
}

void VoiceChat::Core::adopt_sending_line(
    const std::vector<platform::PeerAudioLine>& lines) {
  if (sending_line_) return;
  for (const auto& line : lines) {
    if (line.ssrc == 0) continue;
    platform::Lock lock{audio_mutex_};
    sending_line_ = line;
    return;
  }
}

auto VoiceChat::Core::track_name() const -> std::string {
  return peer_id_ + "_" + std::to_string(me_.account_id) + "_CELT/40";
}

void VoiceChat::Core::configure() {
  configuring_.clear();
  for (auto request :
       {control_.floor_control(), control_.receiving_capability(),
        control_.all_muted(false)}) {
    if (!send_bridge(request)) {
      fail(lifecycle::Error::configuration_refused);
      return;
    }
    configuring_.insert(request.id);
  }
}

void VoiceChat::Core::finish_configuring() {
  data_.bridge_seat = party_wire::BridgeSeat{.bridge_id = bridge_->bridge_id,
                                             .peer_id = seat_->peer_id};
  if (!publish_member_data()) {
    fail(lifecycle::Error::configuration_refused);
    return;
  }
  note("configured");
  feed(lifecycle::Configured{attempt});
}

auto VoiceChat::Core::publish_member_data() -> bool {
  const auto encoded = data_.encoded();
  if (!encoded) return false;
  net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                           ports_.log};
  return users::PartyCalls{ports_.user}
      .party_update_member(client, party_id_, *encoded, language_)
      .has_value();
}

void VoiceChat::Core::start_audio() {
  auto encoder = media::VoiceEncoder::create();
  if (encoder) encoder_ = std::move(*encoder);
  {
    platform::Lock lock{mutex_};
    audio_live_ = true;
  }
  auto audio = platform::Thread::start(ports_.threading, "party audio",
                                       platform::ThreadRole::unspecified,
                                       [this] { play(); });
  if (audio) audio_thread_ = std::move(audio).value();
}

void VoiceChat::Core::stop_audio() {
  {
    platform::Lock lock{audio_mutex_};
    audio_stopping_ = true;
  }
  if (audio_thread_.joinable()) static_cast<void>(audio_thread_.join());
}

void VoiceChat::Core::play() {
  platform::Sleeper sleeper{ports_.threading, ports_.clock};
  auto due = now();
  while (true) {
    {
      platform::Lock lock{audio_mutex_};
      if (audio_stopping_) return;
    }
    const auto current = now();
    if (current < due) {
      static_cast<void>(sleeper.sleep_for(due - current, stop_.token()));
      continue;
    }
    absorb_arrivals();
    play_frame();
    send_microphone_frames();
    due += frame_length;
    if (now() - due > frame_length * catch_up_frames) due = now();
  }
}

void VoiceChat::Core::sync_members() {
  const auto state = lifecycle_.state();
  read_party();
  if (lifecycle_.state() != state) return;
  for (auto& [account, member] : members_) {
    if (member.told) continue;
    if (send_signalling(member.member,
                        party_wire::DivisionType::bridge_signalling,
                        own_user_table()))
      member.told = true;
  }
  std::vector<std::string> seats;
  for (const auto& [account, member] : members_)
    if (member.data.bridge_seat && bridge_ &&
        member.data.bridge_seat->bridge_id == bridge_->bridge_id)
      seats.push_back(member.data.bridge_seat->peer_id);
  static_cast<void>(send_bridge(control_.exchange_with(seats)));
  open_control_channels();
}

auto VoiceChat::Core::own_user_table() -> std::string {
  std::optional<party_wire::MediaRecord> media;
  if (sending_line_)
    media = party_wire::MediaRecord{.mid = sending_line_->mid,
                                    .media_identifier = track_name()};
  return signalling_.user_table(peer_id_, seat_ ? seat_->peer_id : "", me_,
                                media);
}

void VoiceChat::Core::open_control_channels() {
  if (!connection_) return;
  for (const auto& [account, member] : members_) {
    if (member.peer_id.empty() || member.signalling_version == 0 ||
        !member.data.bridge_seat)
      continue;
    const auto& seat = member.data.bridge_seat->peer_id;
    if (opened_towards_.contains(seat)) continue;
    if (text::casecmp(peer_id_, member.peer_id) >= 0) continue;
    auto stream = connection_->open_channel(seat + "_0", "");
    if (!stream) continue;
    opened_towards_.insert(seat);
    control_channels_[*stream] =
        ControlChannel{.seat = seat, .answers_hello = true};
    note("opened a control channel");
  }
}

auto VoiceChat::Core::send_signalling(const party_wire::PartyMember& to,
                                      party_wire::DivisionType type,
                                      std::string_view text) -> bool {
  const auto pieces = party_wire::Division::split(type, text);
  if (!pieces) return false;
  net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                           ports_.log};
  users::PartyCalls calls{ports_.user};
  for (const auto& piece : *pieces) {
    auto packet = party_wire::SessionMessage::create(
        me_, sent_packets_[to.account_id],
        party_wire::SessionMessage::signalling_data_type,
        std::as_bytes(std::span{piece}));
    if (!packet) return false;
    const std::array recipients{to};
    if (!calls.party_send_packet(client, party_id_, recipients, *packet,
                                 language_))
      return false;
    ++sent_packets_[to.account_id];
  }
  return true;
}

auto VoiceChat::Core::send_bridge(
    const party_wire::BridgeControl::Request& request) -> bool {
  if (!connection_ || !bridge_stream_ || request.text.empty()) return false;
  return connection_
      ->send_message(*bridge_stream_, std::as_bytes(std::span{request.text}),
                     false)
      .has_value();
}

void VoiceChat::Core::send_text(std::uint16_t stream, std::string_view text) {
  if (!connection_) return;
  static_cast<void>(
      connection_->send_message(stream, std::as_bytes(std::span{text}), false));
}

void VoiceChat::Core::clean_up() {
  {
    platform::Lock lock{mutex_};
    audio_live_ = false;
    microphone_.clear();
  }
  stop_audio();
  if (connection_) connection_->close();
  connection_.reset();
  bool success = true;
  net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                           ports_.log};
  users::PartyCalls calls{ports_.user};
  if (seat_ && bridge_ && base_url_)
    if (!calls.bridge_leave_seat(client, *base_url_, *bridge_, seat_->peer_id))
      success = false;
  seat_.reset();
  if (joined_ && !calls.party_leave(client, party_id_, language_))
    success = false;
  joined_ = false;
  note(success ? "left the party" : "leaving the party failed");
  feed(lifecycle::Closed{attempt, success});
}

void VoiceChat::Core::handle(Command command) {
  if (std::holds_alternative<LeaveCommand>(command)) {
    feed(lifecycle::Leave{attempt});
    return;
  }
  if (const auto* mute = std::get_if<MuteCommand>(&command)) {
    {
      platform::Lock lock{mutex_};
      muted_ = mute->muted;
      if (muted_) microphone_.clear();
    }
    data_.microphone_muted = mute->muted;
    if (joined_) static_cast<void>(publish_member_data());
    refresh_status();
    return;
  }
  const auto& push = std::get<PushCommand>(command).notification;
  switch (push.type()) {
    case psn::rest::NotificationType::party_deleted:
      fail(lifecycle::Error::party_ended);
      return;
    case psn::rest::NotificationType::party_message_created: {
      auto message = push.party_message();
      if (!message) return;
      if (auto packet = psn::rest::PartySessions::packet_of(message->channel,
                                                            message->payload))
        handle_packet(*packet);
      return;
    }
    default:
      feed(lifecycle::MembersChanged{attempt});
      return;
  }
}

void VoiceChat::Core::handle_packet(const party_wire::SessionMessage& packet) {
  if (packet.data_type() != party_wire::SessionMessage::signalling_data_type)
    return;
  const std::string_view piece{
      reinterpret_cast<const char*>(packet.data().data()),
      packet.data().size()};
  auto whole = divisions_[packet.sender().account_id].join(piece);
  if (!whole) return;
  auto message = party_wire::Signalling::read(whole->text);
  if (!message) return;
  if (const auto* table = std::get_if<party_wire::UserTable>(&*message)) {
    handle_user_table(*table);
    return;
  }
  if (const auto* fallback =
          std::get_if<party_wire::BridgeFallback>(&*message)) {
    note("asked to fall back to the bridge");
    static_cast<void>(
        send_signalling(packet.sender(), party_wire::DivisionType::topology,
                        signalling_.bridge_fallback(fallback->retry_count)));
  }
}

void VoiceChat::Core::handle_user_table(const party_wire::UserTable& table) {
  for (const auto& user : table.users) {
    const auto found = members_.find(user.account_id);
    if (found == members_.end()) continue;
    found->second.peer_id = table.peer_id;
    found->second.signalling_version = table.signalling_version;
    if (!table.bridge_peer_id.empty() && !found->second.data.bridge_seat &&
        bridge_)
      found->second.data.bridge_seat = party_wire::BridgeSeat{
          .bridge_id = bridge_->bridge_id, .peer_id = table.bridge_peer_id};
  }
  note("user table from a member");
  feed(lifecycle::MembersChanged{attempt});
}

void VoiceChat::Core::handle(platform::PeerEvent event) {
  if (auto* state = std::get_if<platform::PeerStateChanged>(&event)) {
    if (state->state == platform::PeerConnectionState::failed ||
        state->state == platform::PeerConnectionState::closed) {
      note("connection to the bridge lost");
      fail(lifecycle::Error::connection_lost);
    }
    return;
  }
  if (auto* answer = std::get_if<platform::PeerAnswerReady>(&event)) {
    if (!seat_ || !bridge_ || !base_url_) return;
    net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                             ports_.log};
    auto sent = users::PartyCalls{ports_.user}.bridge_answer(
        client, *base_url_, *bridge_, seat_->peer_id, answer->sdp);
    if (!sent) {
      note("answer refused, HTTP " + std::to_string(sent.error().http_status));
      if (!answered_) fail(lifecycle::Error::offer_unusable);
      return;
    }
    if (!answered_) {
      answered_ = true;
      feed(lifecycle::Answered{attempt});
    }
    return;
  }
  if (auto* opened = std::get_if<platform::PeerChannelOpened>(&event)) {
    if (opened->stream == bridge_stream_ ||
        opened->label == party_wire::BridgeControl::channel_label) {
      bridge_stream_ = opened->stream;
      note("bridge channel open");
      feed(lifecycle::ControlOpened{attempt});
      return;
    }
    if (opened->label.ends_with("_0")) {
      auto& channel = control_channels_[opened->stream];
      if (channel.seat.empty()) channel.answers_hello = false;
      note("control channel open");
    }
    return;
  }
  if (auto* message = std::get_if<platform::PeerChannelMessage>(&event)) {
    const std::string_view text{
        reinterpret_cast<const char*>(message->data.data()),
        message->data.size()};
    if (message->stream == bridge_stream_)
      handle_bridge(text);
    else
      handle_control(message->stream, text);
    return;
  }
  if (auto* closed = std::get_if<platform::PeerChannelClosed>(&event)) {
    if (closed->stream == bridge_stream_) {
      fail(lifecycle::Error::connection_lost);
      return;
    }
    control_channels_.erase(closed->stream);
    return;
  }
  if (auto* packet = std::get_if<platform::PeerMediaPacket>(&event))
    receive_audio(std::move(*packet));
}

void VoiceChat::Core::handle_bridge(std::string_view text) {
  auto message = party_wire::BridgeControl::read(text);
  if (!message) return;
  if (const auto* reply = std::get_if<party_wire::BridgeReply>(&*message)) {
    if (!configuring_.erase(reply->id)) return;
    if (!reply->accepted) {
      note("bridge refused a request: " + reply->code);
      fail(lifecycle::Error::configuration_refused);
      return;
    }
    if (configuring_.empty() &&
        lifecycle_.state() == lifecycle::Step::configuring)
      finish_configuring();
    return;
  }
  const auto& bridge_event = std::get<party_wire::BridgeEvent>(*message);
  note("bridge event " + bridge_event.type);
  if (bridge_event.type == "bridgeDeleted") {
    fail(lifecycle::Error::connection_lost);
    return;
  }
  if (bridge_event.type == "offerUpdated") {
    if (bridge_event.offer) {
      renegotiate(*bridge_event.offer);
      return;
    }
    if (!seat_ || !bridge_ || !base_url_) return;
    net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                             ports_.log};
    auto renewed = users::PartyCalls{ports_.user}.bridge_renew_offer(
        client, *base_url_, *bridge_, seat_->peer_id);
    if (renewed) renegotiate(*renewed);
    return;
  }
  if (bridge_event.type == "peerCreated" ||
      bridge_event.type == "peerDeleted" ||
      bridge_event.type == "dataChannelCreated")
    feed(lifecycle::MembersChanged{attempt});
}

void VoiceChat::Core::handle_control(std::uint16_t stream,
                                     std::string_view text) {
  auto found = control_channels_.find(stream);
  if (found == control_channels_.end()) return;
  auto& channel = found->second;
  const bool first = !channel.established;
  channel.established = true;
  if (text == hello) {
    if (channel.answers_hello && first) send_text(stream, hello);
    if (first) send_text(stream, own_user_table());
    return;
  }
  if (first) send_text(stream, own_user_table());
  auto message = party_wire::Signalling::read(text);
  if (!message) return;
  if (const auto* table = std::get_if<party_wire::UserTable>(&*message)) {
    if (channel.seat.empty()) channel.seat = table->bridge_peer_id;
    handle_user_table(*table);
  }
}

void VoiceChat::Core::say_hellos() {
  for (auto& [stream, channel] : control_channels_) {
    if (channel.answers_hello || channel.established) continue;
    if (channel.said_hello && now() - *channel.said_hello < hello_interval)
      continue;
    channel.said_hello = now();
    send_text(stream, hello);
  }
}

void VoiceChat::Core::receive_audio(platform::PeerMediaPacket packet) {
  if (packet.payload.empty()) return;
  platform::Lock lock{audio_mutex_};
  static_cast<void>(arrived_.push(std::move(packet)));
}

void VoiceChat::Core::absorb_arrivals() {
  std::vector<platform::PeerMediaPacket> packets;
  std::map<std::string, std::string> seats;
  std::uint32_t own_ssrc{};
  {
    platform::Lock lock{audio_mutex_};
    while (auto packet = arrived_.take()) packets.push_back(std::move(*packet));
    if (packets.empty()) return;
    seats = line_seats_;
    if (sending_line_) own_ssrc = sending_line_->ssrc;
  }
  const auto current = now();
  for (auto& packet : packets) {
    if (own_ssrc != 0 && packet.ssrc == own_ssrc) continue;
    auto found = voices_.find(packet.ssrc);
    if (found == voices_.end()) {
      auto decoder = media::AudioDecoder::create(media::AudioFormat{
          .channels = 1,
          .bits = 16,
          .rate = sample_rate,
          .frame_size = media::AudioDecoder::max_frame_size});
      if (!decoder) continue;
      const auto seat = seats.find(packet.mid);
      found = voices_
                  .emplace(packet.ssrc,
                           Voice{.decoder = std::move(*decoder),
                                 .seat = seat == seats.end() ? std::string{}
                                                             : seat->second})
                  .first;
    }
    auto& voice = found->second;
    voice.heard = current;
    const auto sequence =
        voice.last_sequence
            ? *voice.last_sequence +
                  static_cast<std::int16_t>(
                      packet.sequence -
                      static_cast<std::uint16_t>(*voice.last_sequence))
            : static_cast<std::int64_t>(packet.sequence);
    if (!voice.last_sequence || sequence > *voice.last_sequence)
      voice.last_sequence = sequence;
    if (voice.next && sequence < *voice.next) continue;
    voice.waiting.insert_or_assign(sequence, std::move(packet.payload));
    while (voice.waiting.size() > most_buffered) {
      voice.waiting.erase(voice.waiting.begin());
      voice.next.reset();
    }
  }
}

void VoiceChat::Core::fill(Voice& voice) {
  while (voice.pcm.size() < samples_per_frame) {
    if (!voice.next) {
      if (voice.waiting.size() < playout_depth) return;
      voice.next = voice.waiting.begin()->first;
    }
    const auto due = voice.waiting.find(*voice.next);
    if (due == voice.waiting.end()) {
      if (voice.waiting.empty()) {
        voice.next.reset();
        return;
      }
      voice.pcm.insert(voice.pcm.end(), samples_per_frame, std::int16_t{});
      voice.next = voice.waiting.begin()->first;
      continue;
    }
    auto decoded = voice.decoder.decode(due->second);
    voice.waiting.erase(due);
    ++*voice.next;
    if (decoded)
      voice.pcm.insert(voice.pcm.end(), decoded->begin(), decoded->end());
  }
}

void VoiceChat::Core::play_frame() {
  std::array<std::int32_t, samples_per_frame> mixed{};
  bool any = false;
  const auto current = now();
  std::vector<std::string> talking;
  for (auto voice = voices_.begin(); voice != voices_.end();) {
    if (current - voice->second.heard > voice_idle) {
      voice = voices_.erase(voice);
      continue;
    }
    auto& playing = voice->second;
    fill(playing);
    if (playing.pcm.empty()) {
      ++voice;
      continue;
    }
    const auto count = std::min(playing.pcm.size(), samples_per_frame);
    std::int32_t peak = 0;
    for (std::size_t sample = 0; sample < count; ++sample) {
      const auto value = static_cast<std::int32_t>(playing.pcm[sample]);
      mixed[sample] += value;
      peak = std::max(peak, std::abs(value));
    }
    playing.pcm.erase(playing.pcm.begin(),
                      playing.pcm.begin() + static_cast<std::ptrdiff_t>(count));
    any = true;
    if (peak > talking_peak && !playing.seat.empty())
      talking.push_back(playing.seat);
    ++voice;
  }
  if (!talking.empty()) {
    platform::Lock lock{audio_mutex_};
    for (const auto& seat : talking)
      talking_until_[seat] = current + talking_hold;
  }
  if (!any) return;
  std::array<std::int16_t, samples_per_frame> output{};
  for (std::size_t sample = 0; sample < samples_per_frame; ++sample)
    output[sample] = static_cast<std::int16_t>(std::clamp<std::int32_t>(
        mixed[sample], std::numeric_limits<std::int16_t>::min(),
        std::numeric_limits<std::int16_t>::max()));
  listener_.on_playback(output);
}

void VoiceChat::Core::send_microphone_frames() {
  std::optional<MicrophoneBlock> block;
  {
    platform::Lock lock{mutex_};
    block = microphone_.take();
  }
  std::optional<platform::PeerAudioLine> line;
  {
    platform::Lock lock{audio_mutex_};
    line = sending_line_;
  }
  if (!block || !encoder_ || !line || !connection_) return;
  std::int32_t peak = 0;
  for (const auto sample : *block)
    peak = std::max(peak, std::abs(static_cast<std::int32_t>(sample)));
  if (peak > talking_peak) {
    platform::Lock lock{audio_mutex_};
    talking_self_until_ = now() + talking_hold;
  }
  auto frame = encoder_->encode(*block);
  if (!frame) return;
  static_cast<void>(connection_->send_audio(line->mid, *frame, timestamp_));
  timestamp_ += static_cast<std::uint32_t>(samples_per_frame);
}

void VoiceChat::Core::refresh_status() {
  VoiceChatStatus next;
  switch (lifecycle_.state()) {
    case lifecycle::Step::idle:
    case lifecycle::Step::joining:
    case lifecycle::Step::reading:
    case lifecycle::Step::creating_bridge:
    case lifecycle::Step::seating:
      next.stage = VoiceChatStage::joining;
      break;
    case lifecycle::Step::answering:
    case lifecycle::Step::connecting:
    case lifecycle::Step::configuring:
      next.stage = VoiceChatStage::connecting;
      break;
    case lifecycle::Step::live:
      next.stage = VoiceChatStage::live;
      break;
    case lifecycle::Step::leaving:
      next.stage = VoiceChatStage::leaving;
      break;
    case lifecycle::Step::left:
      next.stage = VoiceChatStage::left;
      break;
    case lifecycle::Step::failed:
      next.stage = VoiceChatStage::failed;
      break;
  }
  if (next.stage == VoiceChatStage::failed && context_.error) {
    switch (*context_.error) {
      case lifecycle::Error::join_refused:
        next.problem = VoiceChatProblem::join_refused;
        break;
      case lifecycle::Error::party_unreadable:
        next.problem = VoiceChatProblem::party_unreadable;
        break;
      case lifecycle::Error::bridge_refused:
        next.problem = VoiceChatProblem::bridge_refused;
        break;
      case lifecycle::Error::offer_unusable:
      case lifecycle::Error::configuration_refused:
        next.problem = VoiceChatProblem::connection_failed;
        break;
      case lifecycle::Error::connection_lost:
        next.problem = VoiceChatProblem::connection_lost;
        break;
      case lifecycle::Error::timeout:
        next.problem = VoiceChatProblem::timeout;
        break;
      case lifecycle::Error::party_ended:
        next.problem = VoiceChatProblem::party_ended;
        break;
      case lifecycle::Error::cleanup_failure:
        next.problem = VoiceChatProblem::leave_incomplete;
        break;
    }
  }
  const auto current = now();
  bool muted = false;
  {
    platform::Lock lock{mutex_};
    muted = muted_;
  }
  next.microphone_muted = muted;
  std::map<std::string, std::chrono::microseconds> talking_until;
  std::chrono::microseconds talking_self_until{};
  {
    platform::Lock lock{audio_mutex_};
    talking_until = talking_until_;
    talking_self_until = talking_self_until_;
  }
  next.members.push_back(
      VoiceMember{.account_id = me_.account_id,
                  .online_id = std::string{ports_.user.online_id()},
                  .you = true,
                  .heard = next.stage == VoiceChatStage::live,
                  .talking = !muted && talking_self_until > current,
                  .muted = muted});
  for (const auto& [account, member] : members_) {
    const auto seat = member.data.bridge_seat;
    const bool talking = seat && talking_until.contains(seat->peer_id) &&
                         talking_until.at(seat->peer_id) > current;
    next.members.push_back(VoiceMember{
        .account_id = account,
        .online_id = member.online_id,
        .heard = next.stage == VoiceChatStage::live && seat.has_value(),
        .talking = talking,
        .muted = member.data.microphone_muted});
  }
  {
    platform::Lock lock{mutex_};
    if (next == status_) return;
    status_ = next;
  }
  listener_.on_status(next);
}

}  // namespace libchiaking::party
