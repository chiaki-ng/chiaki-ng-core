#include "src/core/party/adapters/voice_visit/voice_visit_core.hpp"

#include "libchiaking/platform/diagnostics/provider.hpp"
#include "src/core/net/deadline_stop_state.hpp"
#include "src/core/net/transport/http/status.hpp"
#include "src/core/party/model/audio_level.hpp"
#include "src/core/psn/party/member_channels.hpp"
#include "src/core/psn/party/member_presence.hpp"
#include "src/core/psn/party/party_sdp.hpp"
#include "src/core/users/ports/party_calls.hpp"
#include "src/core/utils/bytes/endian.hpp"
#include "src/core/utils/text/ascii.hpp"
#include "src/core/utils/text/hex.hpp"
#include "src/core/utils/text/uuid.hpp"
#include "src/core/utils/timing/deadline.hpp"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <limits>
#include <memory>
#include <utility>

namespace libchiaking::party {

namespace lifecycle = voice_lifecycle;
namespace party_wire = psn::party;
namespace rudp = net::transport::rudp;
namespace handshake = net::transport::rudp::channel_handshake;

VoiceChat::Core::Core(Ports ports, std::string party_id,
                      VoiceChatListener& listener)
    : ports_(ports),
      entry_(Entry::join),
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
               containers::BoundedQueue<Arrival>::WhenFull::shed_oldest) {
  data_.bridge_only = ports_.options.bridge_only;
}

VoiceChat::Core::Core(Ports ports, VoiceChatListener& listener)
    : Core(ports, std::string{}, listener) {
  entry_ = Entry::start;
}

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
  push_.reset();
}

auto VoiceChat::Core::start() -> bool {
  std::array<std::byte, party_wire::Signalling::peer_id_bytes> random_id{};
  if (!random(random_id)) return false;
  own_.emplace(party_wire::Signalling::peer_id(random_id));
  auto subscribed =
      users::PartyCalls{ports_.user}.listen_for_pushes(ports_.websocket, *this);
  if (!subscribed) {
    note("push channel refused, error " +
         std::to_string(static_cast<int>(subscribed.error())));
    return false;
  }
  push_.emplace(std::move(subscribed).value());
  auto visit = platform::Thread::start(ports_.threading, "party voice",
                                       platform::ThreadRole::unspecified,
                                       [this] { run(); });
  if (!visit) return false;
  visit_thread_ = std::move(visit).value();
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

void VoiceChat::Core::set_member_muted(std::uint64_t account_id, bool muted) {
  {
    platform::Lock lock{mutex_};
    commands_.emplace_back(MemberMuteCommand{account_id, muted});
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

void VoiceChat::Core::probe(const std::string& text) const {
  if (ports_.log == nullptr) return;
  ports_.log->write({platform::LogSeverity::debug, "[PARTY] probe: " + text});
}

auto VoiceChat::Core::hex_prefix(std::span<const std::byte> bytes)
    -> std::string {
  std::string shown;
  for (const auto byte : bytes.first(std::min(bytes.size(), probe_bytes))) {
    if (!shown.empty()) shown.push_back(' ');
    text::append_hex(shown, std::span{&byte, 1});
  }
  if (bytes.size() > probe_bytes) shown.append(" ...");
  return shown;
}

auto VoiceChat::Core::data_changes(const party_wire::MemberData& before,
                                   const party_wire::MemberData& after)
    -> std::string {
  std::string changed;
  const auto add = [&changed](bool differs, std::string_view name) {
    if (!differs) return;
    if (!changed.empty()) changed.append(", ");
    changed.append(name);
  };
  add(before.talking != after.talking, "talking");
  add(before.bridge_only != after.bridge_only, "bridge_only");
  add(before.version != after.version, "version");
  add(before.microphone_muted != after.microphone_muted,
      after.microphone_muted ? "microphone_muted (now 1)"
                             : "microphone_muted (now 0)");
  add(before.channel_muted != after.channel_muted, "channel_muted");
  add(before.transcription != after.transcription, "transcription");
  add(before.bridge_seat != after.bridge_seat, "bridge_seat");
  return changed;
}

auto VoiceChat::Core::random(std::span<std::byte> bytes) -> bool {
  return ports_.random.fill_bytes(bytes).has_value();
}

auto VoiceChat::Core::member_tag(std::uint64_t account_id) -> std::string {
  return "member ..." + std::to_string(account_id % 100000);
}

void VoiceChat::Core::run() {
  switch (entry_) {
    case Entry::join:
      static_cast<void>(lifecycle_.process(lifecycle::Start{attempt}));
      break;
    case Entry::start:
      static_cast<void>(lifecycle_.process(lifecycle::Create{attempt}));
      break;
  }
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
      for (int handled = 0; handled < most_events && connection_; ++handled) {
        auto event = connection_->next_event(
            stop_.token(),
            handled == 0 ? idle_wait : std::chrono::milliseconds::zero());
        if (!event || !*event) break;
        handle(std::move(**event));
        drive();
      }
    }
    poll_directs();
    if (reread_due_) {
      reread_due_ = false;
      feed(lifecycle::MembersChanged{attempt});
    }
    drive();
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

void VoiceChat::Core::on_push(const psn::rest::Notification& push) {
  const auto type = push.type();
  const bool acted_on =
      type == psn::rest::NotificationType::party_changed ||
      type == psn::rest::NotificationType::party_message_created ||
      type == psn::rest::NotificationType::party_deleted;
  {
    platform::Lock lock{mutex_};
    if (finished_ || party_id_.empty() ||
        !push.belongs_to_session(party_id_, true))
      return;
    if (acted_on) commands_.emplace_back(PushCommand{push.clone()});
  }
  if (!acted_on) {
    probe("push " + push.data_type() + ", " + std::to_string(push.size()) +
          " bytes, not acted on");
    return;
  }
  ready_.notify_all();
}

void VoiceChat::Core::on_news(const users::PushChannel::News& news) {
  using Kind = users::PushChannel::News::Kind;
  switch (news.kind) {
    case Kind::dropped:
      note("push connection dropped");
      push_closed();
      return;
    case Kind::open_failed:
      push_closed();
      return;
    case Kind::opened:
    case Kind::reopened:
      break;
  }
  {
    platform::Lock lock{mutex_};
    const auto before = std::exchange(push_state_, PushWait::open);
    if (!finished_ &&
        (news.kind == Kind::reopened || before == PushWait::gave_up))
      commands_.emplace_back(CatchUpCommand{});
  }
  ready_.notify_all();
}

void VoiceChat::Core::push_closed() {
  const platform::Lock lock{mutex_};
  if (push_state_ == PushWait::open) push_state_ = PushWait::waiting;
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
          if constexpr (std::is_same_v<Step, lifecycle::CreateParty>)
            create_party();
          else if constexpr (std::is_same_v<Step, lifecycle::JoinParty>)
            join_party();
          else if constexpr (std::is_same_v<Step, lifecycle::ReadParty>)
            read_party();
          else if constexpr (std::is_same_v<Step, lifecycle::CreateBridge>)
            create_bridge();
          else if constexpr (std::is_same_v<Step, lifecycle::PublishBridge>)
            publish_bridge();
          else if constexpr (std::is_same_v<Step, lifecycle::RemoveBridge>)
            remove_gone_bridge();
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
          else if constexpr (std::is_same_v<Step, lifecycle::Rejoin>)
            rejoin_party();
          else if constexpr (std::is_same_v<Step, lifecycle::Cleanup>)
            clean_up();
          else {
            platform::Lock lock{mutex_};
            finished_ = true;
          }
        },
        effect);
  }
  refresh_status();
}

auto VoiceChat::Core::push_context() -> std::optional<std::string> {
  bool without_push = false;
  {
    platform::Lock lock{mutex_};
    static_cast<void>(ready_.wait_for(
        lock, ports_.push_wait, stop_.token(),
        [this] { return push_state_ != PushWait::waiting || asked_to_end(); }));
    if (push_state_ == PushWait::waiting && !asked_to_end()) {
      push_state_ = PushWait::gave_up;
      without_push = true;
    }
  }
  if (without_push) note("going ahead without the push connection");
  std::array<std::byte, 16> random_context{};
  if (!random(random_context)) return std::nullopt;
  return std::string{text::Uuid::version4(random_context).view()};
}

auto VoiceChat::Core::asked_to_end() const -> bool {
  return finished_ || stop_.stop_requested() ||
         std::ranges::any_of(commands_, [](const Command& command) {
           return std::holds_alternative<LeaveCommand>(command);
         });
}

void VoiceChat::Core::create_party() {
  const auto context = push_context();
  if (!context) {
    fail(lifecycle::Error::create_refused);
    return;
  }
  bool ending = false;
  {
    platform::Lock lock{mutex_};
    ending = asked_to_end();
  }
  if (ending) {
    note("asked to leave before the party was started");
    feed(lifecycle::Leave{attempt});
    return;
  }
  const auto encoded = data_.encoded();
  net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                           ports_.log};
  auto created = users::PartyCalls{ports_.user}.party_create(
      client, *context, encoded.value_or(""), language_);
  if (!created) {
    note("party not started, HTTP " +
         std::to_string(created.error().http_status));
    fail(lifecycle::Error::create_refused);
    return;
  }
  {
    platform::Lock lock{mutex_};
    party_id_ = std::move(created->party_id);
  }
  joined_ = true;
  note("started party " + party_id_);
  if (stop_.stop_requested()) {
    auto leaving = leaving_client();
    const auto left = users::PartyCalls{ports_.user}.party_leave(
        leaving, party_id_, language_);
    note(left ? "stopped while starting the party, left it"
              : "stopped while starting the party, leaving it failed");
    joined_ = false;
    feed(lifecycle::Leave{attempt});
    return;
  }
  {
    platform::Lock lock{mutex_};
    ending = asked_to_end();
  }
  if (ending) {
    feed(lifecycle::Leave{attempt});
    return;
  }
  feed(lifecycle::PartyCreated{attempt});
}

void VoiceChat::Core::join_party() {
  const auto context = push_context();
  if (!context) {
    fail(lifecycle::Error::join_refused);
    return;
  }
  const auto encoded = data_.encoded();
  net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                           ports_.log};
  auto joined = users::PartyCalls{ports_.user}.party_join(
      client, party_id_, *context, encoded.value_or(""), language_);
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
  const bool live = lifecycle_.state() == lifecycle::Step::live;
  if (!read) {
    const net::HttpStatus http_status{read.error().http_status};
    note("party unreadable, HTTP " + std::to_string(http_status.code()));
    if (lifecycle_.state() == lifecycle::Step::reading)
      fail(lifecycle::Error::party_unreadable);
    else if (live && (http_status == net::HttpStatus::forbidden ||
                      http_status == net::HttpStatus::not_found))
      feed(lifecycle::Removed{attempt});
    return;
  }
  bool listed_me = false;
  std::map<std::uint64_t, Member> members;
  for (const auto& listed : read->members) {
    if (listed.member == me_) {
      listed_me = true;
      own_->listed_as(listed.device_unique_id);
      continue;
    }
    auto& member = members[listed.member.account_id];
    if (const auto known = members_.find(listed.member.account_id);
        known != members_.end())
      member = known->second;
    member.member = listed.member;
    member.online_id = listed.online_id;
    if (!listed.custom_data4.empty())
      if (auto data = party_wire::MemberData::read(listed.custom_data4)) {
        if (!member.custom_data4.empty() &&
            member.custom_data4 != listed.custom_data4) {
          const auto changed = data_changes(member.data, *data);
          probe(
              member_tag(listed.member.account_id) + " changed customData4: " +
              (changed.empty() ? "entries the visit does not read" : changed));
        }
        member.custom_data4 = listed.custom_data4;
        auto seat = std::move(member.data.bridge_seat);
        member.data = std::move(*data);
        if (!member.data.bridge_seat) member.data.bridge_seat = std::move(seat);
      }
  }
  std::vector<std::uint64_t> departed;
  for (const auto& [account, member] : members_)
    if (!members.contains(account)) departed.push_back(account);
  members_ = std::move(members);
  for (const auto account : departed)
    if (const auto path = directs_.find(account);
        path != directs_.end() && path->second.connection)
      feed_direct(path->second, direct_link::Departed{});
  if (live && !listed_me) {
    note("the party no longer lists us");
    feed(lifecycle::Removed{attempt});
    return;
  }
  if (!bridge_ && read->bridge)
    bridge_ =
        psn::rest::CreatedBridge{.bridge_id = read->bridge->bridge_id,
                                 .bridge_token = read->bridge->bridge_token};
  refresh_silenced();
  if (!presence_published_) publish_presence();
  if (lifecycle_.state() == lifecycle::Step::reading)
    feed(lifecycle::PartyRead{attempt, bridge_.has_value()});
}

void VoiceChat::Core::rejoin_party() {
  note("joining the party again");
  joined_ = false;
  const auto context = push_context();
  if (!context) {
    fail(lifecycle::Error::removed);
    return;
  }
  auto body = data_;
  body.bridge_seat.reset();
  const auto encoded = body.encoded();
  net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                           ports_.log};
  users::PartyCalls calls{ports_.user};
  auto joined = calls.party_join(client, party_id_, *context,
                                 encoded.value_or(""), language_);
  if (!joined) {
    note("joining again refused, HTTP " +
         std::to_string(joined.error().http_status));
    fail(lifecycle::Error::removed);
    return;
  }
  joined_ = true;
  publish_presence();
  auto read = calls.party_read(client, party_id_, language_);
  if (!read) {
    note("party unreadable after joining again, HTTP " +
         std::to_string(read.error().http_status));
    fail(lifecycle::Error::removed);
    return;
  }
  const bool seated = connection_ && seat_ && bridge_ && read->bridge &&
                      read->bridge->bridge_id == bridge_->bridge_id;
  if (seated) {
    if (!publish_member_data()) {
      fail(lifecycle::Error::removed);
      return;
    }
    note("joined the party again");
    feed(lifecycle::Rejoined{attempt, true});
    return;
  }
  note("joined the party again, taking a new seat");
  forget_bridge();
  feed(lifecycle::Rejoined{attempt, false});
}

void VoiceChat::Core::forget_bridge() {
  {
    platform::Lock lock{mutex_};
    audio_live_ = false;
    microphone_.clear();
  }
  stop_audio();
  if (connection_) connection_->close();
  connection_.reset();
  net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                           ports_.log};
  if (seat_ && bridge_ && base_url_)
    static_cast<void>(users::PartyCalls{ports_.user}.bridge_leave_seat(
        client, *base_url_, *bridge_, seat_->peer_id));
  {
    platform::Lock lock{audio_mutex_};
    audio_stopping_ = false;
    sending_line_.reset();
    line_seats_.clear();
  }
  std::erase_if(voices_,
                [](const auto& entry) { return entry.first.first == 0; });
  seat_.reset();
  bridge_.reset();
  data_.bridge_seat.reset();
  answered_ = false;
  bridge_candidates_.clear();
  bridge_stream_.reset();
  configuring_.clear();
  greetings_.clear();
  opened_towards_.clear();
  member_streams_.clear();
  departed_seats_.clear();
  bridge_peers_.clear();
  rudp_.clear();
  rudp_streams_.clear();
  for (auto& [account, member] : members_) member.told = false;
}

void VoiceChat::Core::publish_presence() {
  presence_published_ = true;
  net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                           ports_.log};
  if (!users::PartyCalls{ports_.user}.party_update_presence(
          client, party_id_,
          party_wire::MemberPresence::encoded(party_id_, me_.account_id),
          language_))
    note("customData3 refused");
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

void VoiceChat::Core::remove_gone_bridge() {
  net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                           ports_.log};
  if (!users::PartyCalls{ports_.user}.party_remove_bridge(
          client, party_id_, bridge_->bridge_id, language_)) {
    note("the party's bridge is gone and could not be taken off the party");
    fail(lifecycle::Error::bridge_refused);
    return;
  }
  note("the party's bridge was gone, creating a new one");
  bridge_.reset();
  feed(lifecycle::BridgeRemoved{attempt});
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
    if (net::HttpStatus{seat.error().http_status} ==
        net::HttpStatus::not_found)
      feed(lifecycle::SeatGone{attempt});
    else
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
  auto opened = ports_.peers.open(platform::PeerConnectionProfile{
      .ice_servers = {std::string{stun_server}},
      .media_name = own_->media_name(),
      .track_name = own_->track_name(me_.account_id),
      .accept_sha1_signatures = true});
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
  auto held = party_wire::PartySdp::held(seat_->offer.sdp);
  bridge_candidates_ = std::move(held.candidates);
  auto lines = connection_->answer(held.sdp);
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
  feed(lifecycle::Configured{attempt});
  note("live");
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
  refresh_direct_senders();
  const auto seats = bridge_seats();
  static_cast<void>(send_bridge(control_.exchange_with(seats.exchanged)));
  if (connection_ && seat_)
    for (const auto& seat : seats.all) {
      open_member_channel(party_wire::BridgeDataChannel{
          .peer_id = seat,
          .label = party_wire::MemberChannels::label(
              seat_->peer_id, party_wire::ChannelLane::greeting),
          .channel_type = party_wire::MemberChannels::greeting_type});
      open_member_channel(party_wire::BridgeDataChannel{
          .peer_id = seat,
          .label = party_wire::MemberChannels::label(
              seat_->peer_id, party_wire::ChannelLane::rudp),
          .channel_type = party_wire::MemberChannels::rudp_type});
    }
  open_control_channels();
}

auto VoiceChat::Core::own_user_table() -> std::string {
  std::optional<party_wire::MediaRecord> media;
  if (sending_line_)
    media =
        party_wire::MediaRecord{.mid = "", .media_identifier = "voice_chat"};
  return signalling_.user_table(own_->table_id(), seat_ ? seat_->peer_id : "",
                                me_, media);
}

void VoiceChat::Core::open_control_channels() {
  if (!connection_) return;
  for (const auto& [account, member] : members_) {
    if (member.peer_id.empty() || member.signalling_version == 0 ||
        !member.data.bridge_seat)
      continue;
    const auto& seat = member.data.bridge_seat->peer_id;
    if (opened_towards_.contains(seat) || departed_seats_.contains(seat))
      continue;
    if (text::casecmp(own_->media_name(), member.peer_id) >= 0) continue;
    auto stream =
        connection_->open_channel(party_wire::MemberChannels::label(
                                      seat, party_wire::ChannelLane::greeting),
                                  "");
    if (!stream) continue;
    opened_towards_.insert(seat);
    member_streams_[*stream] =
        MemberStream{.seat = seat, .lane = party_wire::ChannelLane::greeting};
    greetings_.erase(*stream);
    greetings_.try_emplace(*stream, seat, member_greeting::Opener::user);
  }
}

void VoiceChat::Core::open_member_channel(
    const party_wire::BridgeDataChannel& channel) {
  const auto label =
      party_wire::MemberChannels::paired(channel, seat_->peer_id);
  if (!label || opened_towards_.contains(*label) ||
      departed_seats_.contains(channel.peer_id))
    return;
  const auto delivery = party_wire::MemberChannels::delivery(
      channel.channel_type, channel.reliability);
  auto stream = connection_->open_channel_with(*label, delivery.ordered,
                                               delivery.retransmits);
  if (!stream) {
    note("member channel unusable");
    return;
  }
  opened_towards_.insert(*label);
  const auto lane = party_wire::MemberChannels::lane_of(*label);
  if (lane)
    member_streams_[*stream] =
        MemberStream{.seat = channel.peer_id, .lane = *lane};
  if (lane == party_wire::ChannelLane::rudp)
    rudp_streams_[channel.peer_id] = *stream;
  if (lane == party_wire::ChannelLane::greeting) {
    opened_towards_.insert(channel.peer_id);
    greetings_.erase(*stream);
    greetings_.try_emplace(*stream, channel.peer_id,
                           member_greeting::Opener::user);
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
  for (auto& [account, path] : directs_)
    feed_direct(path, direct_link::Leave{});
  if (connection_) connection_->close();
  connection_.reset();
  bool success = true;
  users::PartyCalls calls{ports_.user};
  const bool seated = seat_ && bridge_ && base_url_;
  if (seated) {
    auto leaving = leaving_client();
    if (!calls.bridge_leave_seat(leaving, *base_url_, *bridge_, seat_->peer_id))
      success = false;
  }
  seat_.reset();
  if (seated && joined_) take_bridge_off(calls);
  if (joined_) {
    auto leaving = leaving_client();
    if (!calls.party_leave(leaving, party_id_, language_)) success = false;
  }
  joined_ = false;
  note(success ? "left the party" : "leaving the party failed");
  feed(lifecycle::Closed{attempt, success});
}

void VoiceChat::Core::take_bridge_off(users::PartyCalls& calls) {
  if (!bridge_peers_.empty()) {
    note("the bridge still has other peers, leaving it on the party");
    return;
  }
  auto leaving = leaving_client();
  const auto read = calls.party_read(leaving, party_id_, language_);
  if (!read) {
    note("the party could not be read, leaving its bridge on it");
    return;
  }
  if (!read->bridge || read->bridge->bridge_id != bridge_->bridge_id) return;
  for (const auto& listed : read->members) {
    if (listed.member == me_ || listed.custom_data4.empty()) continue;
    const auto data = party_wire::MemberData::read(listed.custom_data4);
    if (data && data->bridge_seat &&
        data->bridge_seat->bridge_id == bridge_->bridge_id) {
      note("another member sits on the bridge, leaving it on the party");
      return;
    }
  }
  note(calls.party_remove_bridge(leaving, party_id_, bridge_->bridge_id,
                                 language_)
           ? "took the bridge off the party, nobody else sat on it"
           : "taking the bridge off the party failed");
}

auto VoiceChat::Core::leaving_client() const -> net::http::Client {
  if (!stop_.stop_requested())
    return net::http::Client{ports_.http, ports_.clock, stop_.token(),
                             ports_.log};
  const auto limit =
      std::chrono::duration_cast<std::chrono::microseconds>(stopped_leave_wait);
  const auto deadline =
      timing::Deadline::after_us(ports_.clock.now_microseconds(),
                                 static_cast<std::uint64_t>(limit.count()));
  return net::http::Client{
      ports_.http, ports_.clock,
      platform::StopToken{std::make_shared<net::DeadlineStopState>(
          platform::StopToken{}, ports_.clock, deadline)},
      ports_.log};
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
    const bool published = !joined_ || publish_member_data();
    note(std::string{mute->muted ? "microphone muted" : "microphone unmuted"} +
         (published ? "" : ", but the party did not take the change"));
    refresh_status();
    return;
  }
  if (const auto* member = std::get_if<MemberMuteCommand>(&command)) {
    if (member->account_id == me_.account_id || member->account_id == 0) return;
    const bool changed = member->muted
                             ? muted_members_.insert(member->account_id).second
                             : muted_members_.erase(member->account_id) > 0;
    if (!changed) return;
    note((member->muted ? "muted " : "unmuted ") +
         member_tag(member->account_id));
    refresh_silenced();
    tell_member_muted(member->account_id);
    refresh_status();
    return;
  }
  if (std::holds_alternative<CatchUpCommand>(command)) {
    note("push connection opened again, reading the party");
    feed(lifecycle::MembersChanged{attempt});
    return;
  }
  const auto& push = std::get<PushCommand>(command).notification;
  switch (push.type()) {
    case psn::rest::NotificationType::party_deleted:
      fail(lifecycle::Error::party_ended);
      return;
    case psn::rest::NotificationType::party_message_created: {
      const auto message = push.party_message();
      if (!message) return;
      if (auto packet = psn::rest::PartySessions::packet_of(message->channel,
                                                            message->payload))
        handle_packet(*packet);
      return;
    }
    default:
      probe("push " + push.data_type() + ", " + std::to_string(push.size()) +
            " bytes, reading the party");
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
  const auto sender = packet.sender();
  if (const auto* table = std::get_if<party_wire::UserTable>(&*message)) {
    handle_user_table(*table);
    return;
  }
  if (const auto* exchange = std::get_if<party_wire::SdpExchange>(&*message)) {
    if (exchange->kind == party_wire::SdpKind::offer) {
      auto& path = direct_path(exchange->from);
      path.member = exchange->from;
      const auto known = members_.find(exchange->from.account_id);
      const bool keep_ours =
          known != members_.end() && !known->second.peer_id.empty() &&
          text::casecmp(own_->table_id(), known->second.peer_id) > 0;
      feed_direct(path, direct_link::OfferArrived{.now = now(),
                                                  .sdp = exchange->sdp,
                                                  .keep_ours = keep_ours});
      return;
    }
    const auto found = directs_.find(sender.account_id);
    if (found != directs_.end())
      feed_direct(found->second,
                  direct_link::AnswerArrived{.sdp = exchange->sdp});
    return;
  }
  if (const auto* reconnect =
          std::get_if<party_wire::StartReconnection>(&*message)) {
    auto& path = direct_path(sender);
    if (path.link.context().retry_count <= reconnect->retry_count)
      path.member = sender;
    feed_direct(path, direct_link::ReconnectAsked{
                          .now = now(), .retry_count = reconnect->retry_count});
    return;
  }
  if (const auto* fallback =
          std::get_if<party_wire::BridgeFallback>(&*message)) {
    if (!directs_.contains(sender.account_id) &&
        !members_.contains(sender.account_id))
      return;
    auto& path = direct_path(sender);
    if (!path.connection) path.member = sender;
    feed_direct(
        path, direct_link::FallbackAsked{.retry_count = fallback->retry_count});
  }
}

void VoiceChat::Core::handle_user_table(const party_wire::UserTable& table) {
  tables_heard_ = true;
  tell_rudp(handshake::Ready{}, "");
  if (!table.bridge_peer_id.empty())
    tell_rudp(handshake::Greet{}, table.bridge_peer_id);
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
  refresh_silenced();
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
    const auto posted = party_wire::PartySdp::laid_out(answer->sdp);
    net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                             ports_.log};
    auto sent = users::PartyCalls{ports_.user}.bridge_answer(
        client, *base_url_, *bridge_, seat_->peer_id, posted);
    if (!sent) {
      note("answer refused, HTTP " + std::to_string(sent.error().http_status));
      if (!answered_) fail(lifecycle::Error::offer_unusable);
      return;
    }
    if (!answered_) {
      answered_ = true;
      for (const auto& candidate : bridge_candidates_)
        static_cast<void>(connection_->add_candidate(candidate));
      bridge_candidates_.clear();
      feed(lifecycle::Answered{attempt});
    }
    return;
  }
  if (auto* opened = std::get_if<platform::PeerChannelOpened>(&event)) {
    if (opened->label == party_wire::BridgeControl::channel_label &&
        (!bridge_stream_ || opened->stream == bridge_stream_)) {
      bridge_stream_ = opened->stream;
      feed(lifecycle::ControlOpened{attempt});
      return;
    }
    if (auto found = greetings_.find(opened->stream);
        found != greetings_.end()) {
      static_cast<void>(
          found->second.greeting.process(member_greeting::Opened{}));
      run_greeting(opened->stream, found->second);
    } else if (const auto lane =
                   party_wire::MemberChannels::lane_of(opened->label)) {
      member_streams_.try_emplace(opened->stream,
                                  MemberStream{.seat = "", .lane = *lane});
      if (lane == party_wire::ChannelLane::greeting)
        greetings_.try_emplace(opened->stream, std::string{},
                               member_greeting::Opener::member);
    }
    return;
  }
  if (auto* message = std::get_if<platform::PeerChannelMessage>(&event)) {
    if (message->stream == bridge_stream_) {
      handle_bridge({reinterpret_cast<const char*>(message->data.data()),
                     message->data.size()});
      return;
    }
    if (connection_ && handle_rudp(*connection_, rudp_, message->stream,
                                   message->data, handshake::Pace::when_ready,
                                   member_on_stream(message->stream)))
      return;
    handle_greeting(message->stream,
                    {reinterpret_cast<const char*>(message->data.data()),
                     message->data.size()});
    return;
  }
  if (auto* closed = std::get_if<platform::PeerChannelClosed>(&event)) {
    if (closed->stream == bridge_stream_) {
      fail(lifecycle::Error::connection_lost);
      return;
    }
    forget_member_channel(closed->stream);
    return;
  }
  if (auto* packet = std::get_if<platform::PeerMediaPacket>(&event))
    receive_audio(Arrival{.packet = std::move(*packet)});
}

void VoiceChat::Core::forget_member_channel(std::uint16_t stream) {
  const auto found = member_streams_.find(stream);
  const bool known = found != member_streams_.end() ||
                     greetings_.contains(stream) || rudp_.contains(stream);
  greetings_.erase(stream);
  rudp_.erase(stream);
  if (!known) return;
  reread_due_ = true;
  if (found == member_streams_.end()) return;
  const auto closed = found->second;
  member_streams_.erase(found);
  if (closed.seat.empty()) return;
  if (const auto rudp_stream = rudp_streams_.find(closed.seat);
      rudp_stream != rudp_streams_.end() && rudp_stream->second == stream)
    rudp_streams_.erase(rudp_stream);
  const auto still_open =
      [this, &closed](std::optional<party_wire::ChannelLane> lane) {
        return std::ranges::any_of(member_streams_, [&](const auto& entry) {
          return entry.second.seat == closed.seat &&
                 (!lane || entry.second.lane == *lane);
        });
      };
  if (!still_open(closed.lane))
    opened_towards_.erase(
        party_wire::MemberChannels::label(closed.seat, closed.lane));
  if (!still_open(std::nullopt)) opened_towards_.erase(closed.seat);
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
  if (bridge_event.type == "bridgeDeleted") {
    note("the bridge was deleted");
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
  if ((bridge_event.type == "peerDeleted" ||
       bridge_event.type == "dataChannelDeleted") &&
      !bridge_event.peer_id.empty() &&
      (!seat_ || bridge_event.peer_id != seat_->peer_id)) {
    departed_seats_.insert(bridge_event.peer_id);
    bridge_peers_.erase(bridge_event.peer_id);
  }
  if (bridge_event.type == "peerCreated" && !bridge_event.peer_id.empty() &&
      (!seat_ || bridge_event.peer_id != seat_->peer_id))
    bridge_peers_.insert(bridge_event.peer_id);
  if (bridge_event.data_channel && seat_ &&
      bridge_event.data_channel->peer_id != seat_->peer_id &&
      !departed_seats_.contains(bridge_event.data_channel->peer_id))
    bridge_peers_.insert(bridge_event.data_channel->peer_id);
  if (bridge_event.data_channel && connection_ && seat_ &&
      bridge_event.data_channel->peer_id != seat_->peer_id)
    open_member_channel(*bridge_event.data_channel);
  if (bridge_event.type == "peerCreated" ||
      bridge_event.type == "peerDeleted" ||
      bridge_event.type == "dataChannelCreated")
    reread_due_ = true;
  else if (bridge_event.type != "dataChannelDeleted")
    probe("bridge event " + bridge_event.type);
}

void VoiceChat::Core::handle_greeting(std::uint16_t stream,
                                      std::string_view text) {
  auto found = greetings_.find(stream);
  if (found == greetings_.end()) return;
  auto& channel = found->second;
  const bool hello = text == party_wire::MemberChannels::hello;
  static_cast<void>(
      channel.greeting.process(member_greeting::Arrived{.hello = hello}));
  run_greeting(stream, channel);
  if (hello) return;
  auto message = party_wire::Signalling::read(text);
  if (!message) return;
  if (const auto* table = std::get_if<party_wire::UserTable>(&*message)) {
    if (channel.seat.empty()) {
      channel.seat = table->bridge_peer_id;
      if (const auto found_stream = member_streams_.find(stream);
          found_stream != member_streams_.end() &&
          found_stream->second.seat.empty())
        found_stream->second.seat = table->bridge_peer_id;
    }
    handle_user_table(*table);
  }
}

void VoiceChat::Core::run_greeting(std::uint16_t stream,
                                   GreetingChannel& channel) {
  for (const auto& effect : channel.greeting.take_effects()) {
    if (std::holds_alternative<member_greeting::SayHello>(effect))
      send_text(stream, party_wire::MemberChannels::hello);
    else
      send_text(stream, own_user_table());
  }
}

void VoiceChat::Core::say_hellos() {
  const auto current = now();
  for (auto& [stream, channel] : greetings_) {
    static_cast<void>(
        channel.greeting.process(member_greeting::Tick{.now = current}));
    run_greeting(stream, channel);
  }
}

auto VoiceChat::Core::rudp_channel(RudpChannels& channels, std::uint16_t stream,
                                   handshake::Pace pace) -> RudpChannel& {
  if (const auto found = channels.find(stream); found != channels.end())
    return found->second;
  std::array<std::byte, 6> seed{};
  if (!random(seed)) seed[0] = std::byte{0x01};
  auto counter =
      static_cast<std::uint16_t>((std::to_integer<unsigned>(seed[0]) << 8U) |
                                 std::to_integer<unsigned>(seed[1]));
  if (counter == 0) counter = 1;
  return channels
      .try_emplace(stream,
                   rudp::ChannelHandshakeId{seed[2], seed[3], seed[4], seed[5]},
                   counter, pace)
      .first->second;
}

auto VoiceChat::Core::handle_rudp(platform::PeerConnection& connection,
                                  RudpChannels& channels, std::uint16_t stream,
                                  std::span<const std::byte> data,
                                  handshake::Pace pace,
                                  std::uint64_t account_id) -> bool {
  const auto frame = rudp::ChannelFrameCodec::decode(data);
  if (!frame) return false;
  auto& channel = rudp_channel(channels, stream, pace);
  if (!rudp::ChannelFrameCodec::known(frame->type))
    probe(std::format("frame type 0x{:04x}", frame->type) + " on channel " +
          std::to_string(stream) + " from " + member_tag(account_id) + ", " +
          std::to_string(data.size()) + " bytes: " + hex_prefix(data));
  if (frame->type == std::to_underlying(rudp::ChannelFrameType::init) &&
      channel.handshake.stage() == handshake::Stage::established) {
    channel.told_muted.reset();
    channel.telling.reset();
    if (const auto member = members_.find(account_id); member != members_.end())
      member->second.mute_sequence = 0;
  }
  switch (static_cast<rudp::ChannelFrameType>(frame->type)) {
    case rudp::ChannelFrameType::init:
      static_cast<void>(channel.handshake.process(handshake::TheirInit{
          .counter = frame->counter, .ready = tables_heard_}));
      break;
    case rudp::ChannelFrameType::init_reply:
      static_cast<void>(channel.handshake.process(
          handshake::TheirReply{.counter = frame->counter}));
      break;
    case rudp::ChannelFrameType::ack:
      static_cast<void>(channel.handshake.process(handshake::TheirAck{}));
      break;
    case rudp::ChannelFrameType::keepalive:
      static_cast<void>(channel.handshake.process(
          handshake::TheirKeepalive{.counter = frame->counter}));
      break;
    case rudp::ChannelFrameType::data:
      static_cast<void>(channel.handshake.process(
          handshake::TheirData{.counter = frame->counter}));
      break;
    case rudp::ChannelFrameType::data_ack:
      if (frame->payload.size() >= 4)
        static_cast<void>(channel.handshake.process(handshake::TheirDataAck{
            .acknowledged = bytes::load_be<std::uint16_t>(
                std::span{frame->payload}.subspan(2, 2))}));
      if (channel.telling && !channel.handshake.context().unacked)
        channel.told_muted = std::exchange(channel.telling, std::nullopt);
      break;
    case rudp::ChannelFrameType::keepalive_ack:
      break;
  }
  send_rudp(connection, stream, channel);
  if (frame->type == std::to_underlying(rudp::ChannelFrameType::data))
    handle_member_message(std::span{frame->payload}.subspan(2), account_id);
  if (account_id != 0)
    tell_member_muted_on(connection, stream, channel, account_id);
  return true;
}

void VoiceChat::Core::handle_member_message(std::span<const std::byte> message,
                                            std::uint64_t account_id) {
  const auto mute = party_wire::MemberMute::read(message);
  if (!mute) {
    probe("data message from " + member_tag(account_id) + " that is no mute (" +
          std::to_string(std::to_underlying(mute.error())) + "), " +
          std::to_string(message.size()) + " bytes: " + hex_prefix(message));
    return;
  }
  if (account_id == 0 || mute->muter().account_id != account_id ||
      mute->member().account_id != me_.account_id ||
      mute->party_id() != party_id_) {
    probe("mute message from " + member_tag(account_id) + " by " +
          member_tag(mute->muter().account_id) + " about " +
          (mute->member().account_id == me_.account_id
               ? std::string{"the user"}
               : member_tag(mute->member().account_id)) +
          (mute->muted() ? ", muted" : ", unmuted") + ", sequence " +
          std::to_string(mute->sequence()) +
          (mute->party_id() == party_id_ ? "" : ", another party"));
    return;
  }
  const auto found = members_.find(account_id);
  if (found == members_.end() ||
      mute->sequence() <= found->second.mute_sequence)
    return;
  found->second.mute_sequence = mute->sequence();
  if (found->second.muted_you == mute->muted()) return;
  found->second.muted_you = mute->muted();
  note(member_tag(found->first) +
       (mute->muted() ? " muted you" : " unmuted you"));
  refresh_status();
}

auto VoiceChat::Core::member_on_stream(std::uint16_t stream) const
    -> std::uint64_t {
  std::string seat;
  if (const auto found = member_streams_.find(stream);
      found != member_streams_.end())
    seat = found->second.seat;
  if (seat.empty())
    for (const auto& [rudp_seat, rudp_stream] : rudp_streams_)
      if (rudp_stream == stream) seat = rudp_seat;
  if (seat.empty()) return 0;
  for (const auto& [account, member] : members_)
    if (member.data.bridge_seat && member.data.bridge_seat->peer_id == seat)
      return account;
  return 0;
}

void VoiceChat::Core::tell_member_muted(std::uint64_t account_id) {
  if (connection_)
    for (auto& [stream, channel] : rudp_)
      if (member_on_stream(stream) == account_id)
        tell_member_muted_on(*connection_, stream, channel, account_id);
  if (const auto path = directs_.find(account_id);
      path != directs_.end() && path->second.connection)
    for (auto& [stream, channel] : path->second.rudp)
      tell_member_muted_on(*path->second.connection, stream, channel,
                           account_id);
}

void VoiceChat::Core::tell_member_muted_on(platform::PeerConnection& connection,
                                           std::uint16_t stream,
                                           RudpChannel& channel,
                                           std::uint64_t account_id) {
  const bool muted = muted_members_.contains(account_id);
  const auto current = channel.telling ? channel.telling : channel.told_muted;
  if (current ? *current == muted : !muted) return;
  if (channel.handshake.stage() != handshake::Stage::established) return;
  const auto member = members_.find(account_id);
  if (member == members_.end()) return;
  auto& sent = sent_messages_[account_id];
  const auto message = party_wire::MemberMute::create(
      me_, member->second.member, sent + 1, party_id_, muted);
  if (!message) return;
  if (!channel.handshake.process(handshake::OwnData{message->bytes()})) return;
  ++sent;
  channel.telling = muted;
  send_rudp(connection, stream, channel);
}

void VoiceChat::Core::refresh_silenced() {
  std::set<std::string> seats;
  for (const auto account : muted_members_)
    if (const auto member = members_.find(account);
        member != members_.end() && member->second.data.bridge_seat)
      seats.insert(member->second.data.bridge_seat->peer_id);
  platform::Lock lock{audio_mutex_};
  silenced_accounts_ = muted_members_;
  silenced_seats_ = std::move(seats);
}

void VoiceChat::Core::send_rudp(platform::PeerConnection& connection,
                                std::uint16_t stream, RudpChannel& channel) {
  for (const auto& effect : channel.handshake.take_effects()) {
    const auto packet = std::visit(
        [&channel](const auto& frame) -> std::vector<std::byte> {
          using Frame = std::decay_t<decltype(frame)>;
          if constexpr (std::is_same_v<Frame, handshake::SendInit>)
            return rudp::ChannelFrameCodec::init(frame.counter, channel.id);
          else if constexpr (std::is_same_v<Frame, handshake::SendInitReply>)
            return rudp::ChannelFrameCodec::init_reply(
                frame.counter, frame.acknowledged, channel.id);
          else if constexpr (std::is_same_v<Frame, handshake::SendAck>)
            return rudp::ChannelFrameCodec::ack(frame.counter,
                                                frame.acknowledged);
          else if constexpr (std::is_same_v<Frame, handshake::SendKeepalive>)
            return rudp::ChannelFrameCodec::keepalive(frame.counter);
          else if constexpr (std::is_same_v<Frame, handshake::SendData>)
            return rudp::ChannelFrameCodec::data(frame.counter, frame.message);
          else if constexpr (std::is_same_v<Frame, handshake::SendDataAck>)
            return rudp::ChannelFrameCodec::data_ack(frame.counter,
                                                     frame.acknowledged, 0);
          else
            return rudp::ChannelFrameCodec::keepalive_ack(frame.counter,
                                                          frame.acknowledged);
        },
        effect);
    static_cast<void>(connection.send_message(stream, packet, true));
  }
}

template <class Event>
void VoiceChat::Core::tell_rudp(const Event& event, std::string_view seat) {
  if (!connection_) return;
  if (seat.empty()) {
    for (auto& [stream, channel] : rudp_) {
      static_cast<void>(channel.handshake.process(event));
      send_rudp(*connection_, stream, channel);
    }
    return;
  }
  const auto found = rudp_streams_.find(std::string{seat});
  if (found == rudp_streams_.end()) return;
  auto& channel =
      rudp_channel(rudp_, found->second, handshake::Pace::when_ready);
  static_cast<void>(channel.handshake.process(event));
  send_rudp(*connection_, found->second, channel);
}

void VoiceChat::Core::receive_audio(Arrival arrival) {
  if (arrival.packet.payload.empty()) return;
  platform::Lock lock{audio_mutex_};
  static_cast<void>(arrived_.push(std::move(arrival)));
}

void VoiceChat::Core::absorb_arrivals() {
  std::vector<Arrival> arrivals;
  std::map<std::string, std::string> seats;
  std::set<std::string> direct_seats;
  std::set<std::uint64_t> silenced_accounts;
  std::set<std::string> silenced_seats;
  std::uint32_t own_ssrc{};
  {
    platform::Lock lock{audio_mutex_};
    while (auto arrival = arrived_.take())
      arrivals.push_back(std::move(*arrival));
    seats = line_seats_;
    direct_seats = direct_seats_;
    silenced_accounts = silenced_accounts_;
    silenced_seats = silenced_seats_;
    if (sending_line_) own_ssrc = sending_line_->ssrc;
  }
  const auto silenced = [&](std::uint64_t direct_from,
                            const std::string& seat) {
    return (direct_from != 0 && silenced_accounts.contains(direct_from)) ||
           (!seat.empty() && silenced_seats.contains(seat));
  };
  std::erase_if(voices_, [&](const auto& entry) {
    return (entry.first.first == 0 && !entry.second.seat.empty() &&
            direct_seats.contains(entry.second.seat)) ||
           silenced(entry.first.first, entry.second.seat);
  });
  if (arrivals.empty()) return;
  const auto current = now();
  for (auto& [packet, direct_from, direct_seat] : arrivals) {
    std::string seat = direct_seat;
    if (direct_from == 0) {
      if (own_ssrc != 0 && packet.ssrc == own_ssrc) continue;
      const auto line = seats.find(packet.mid);
      if (line != seats.end()) seat = line->second;
      if (!seat.empty() && direct_seats.contains(seat)) continue;
    }
    if (silenced(direct_from, seat)) continue;
    const auto key = std::pair{direct_from, packet.ssrc};
    auto found = voices_.find(key);
    if (found == voices_.end()) {
      auto decoder = media::AudioDecoder::create(media::AudioFormat{
          .channels = 1,
          .bits = 16,
          .rate = sample_rate,
          .frame_size = media::AudioDecoder::max_frame_size});
      if (!decoder) continue;
      found = voices_
                  .emplace(key, Voice{.decoder = std::move(*decoder),
                                      .seat = std::move(seat)})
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
    if (AudioLevel::speech(peak) && !playing.seat.empty())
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
  const auto level = AudioLevel::of(*block);
  if (level.talking()) {
    platform::Lock lock{audio_mutex_};
    talking_self_until_ = now() + talking_hold;
  }
  auto frame = encoder_->encode(*block);
  if (!frame) return;
  static_cast<void>(connection_->send_audio(line->mid, *frame, timestamp_,
                                            level.extension_byte()));
  decltype(direct_senders_) senders;
  {
    platform::Lock lock{audio_mutex_};
    senders = direct_senders_;
  }
  for (const auto& [direct, direct_line] : senders)
    static_cast<void>(direct->send_audio(direct_line.mid, *frame, timestamp_,
                                         level.extension_byte()));
  timestamp_ += static_cast<std::uint32_t>(
      samples_per_frame * static_cast<std::uint64_t>(line->clock_rate) / 48000);
}

void VoiceChat::Core::refresh_status() {
  VoiceChatStatus next;
  switch (lifecycle_.state()) {
    case lifecycle::Step::idle:
    case lifecycle::Step::creating_party:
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
    case lifecycle::Step::rejoining:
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
      case lifecycle::Error::create_refused:
        next.problem = VoiceChatProblem::start_refused;
        break;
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
      case lifecycle::Error::removed:
        next.problem = VoiceChatProblem::removed;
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
  next.party_id = party_id_;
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
                  .muted = muted,
                  .muted_by_you = false,
                  .muted_you = false});
  for (const auto& [account, member] : members_) {
    const auto seat = member.data.bridge_seat;
    const bool talking = seat && talking_until.contains(seat->peer_id) &&
                         talking_until.at(seat->peer_id) > current;
    next.members.push_back(VoiceMember{
        .account_id = account,
        .online_id = member.online_id,
        .heard = next.stage == VoiceChatStage::live && seat.has_value(),
        .talking = talking,
        .muted = member.data.microphone_muted,
        .muted_by_you = muted_members_.contains(account),
        .muted_you = member.muted_you});
  }
  {
    platform::Lock lock{mutex_};
    if (next == status_) return;
    status_ = next;
  }
  listener_.on_status(next);
}

auto VoiceChat::Core::direct_path(const party_wire::PartyMember& member)
    -> DirectPath& {
  return directs_
      .try_emplace(member.account_id, member, ports_.direct_timings, now(),
                   ports_.options.bridge_only ? direct_link::Reach::bridge_only
                                              : direct_link::Reach::direct)
      .first->second;
}

void VoiceChat::Core::poll_directs() {
  if (joined_)
    for (const auto& [account, member] : members_)
      if (!member.data.bridge_only && !directs_.contains(account))
        static_cast<void>(direct_path(member.member));
  for (auto& [account, path] : directs_) {
    for (int handled = 0; handled < most_direct_events && path.connection;
         ++handled) {
      auto event = path.connection->next_event(
          stop_.token(), std::chrono::milliseconds::zero());
      if (!event || !*event) break;
      handle_direct(path, std::move(**event));
    }
    const auto member = members_.find(account);
    feed_direct(path, direct_link::Tick{
                          .now = now(),
                          .may_offer = joined_ && member != members_.end() &&
                                       !member->second.data.bridge_only});
  }
}

void VoiceChat::Core::handle_direct(DirectPath& path,
                                    platform::PeerEvent event) {
  const auto attempt_id = path.link.context().attempt_id;
  if (auto* offer = std::get_if<platform::PeerOfferReady>(&event)) {
    const auto posted = party_wire::PartySdp::laid_out(offer->sdp);
    if (!send_signalling(path.member, party_wire::DivisionType::peer_signalling,
                         signalling_.sdp_exchange(party_wire::SdpKind::offer,
                                                  me_, path.member, posted)))
      feed_direct(path, direct_link::Unsent{attempt_id});
    return;
  }
  if (auto* answer = std::get_if<platform::PeerAnswerReady>(&event)) {
    if (!send_signalling(
            path.member, party_wire::DivisionType::peer_signalling,
            signalling_.sdp_exchange(party_wire::SdpKind::answer, me_,
                                     path.member, answer->sdp)))
      feed_direct(path, direct_link::Unsent{attempt_id});
    return;
  }
  if (auto* state = std::get_if<platform::PeerStateChanged>(&event)) {
    switch (state->state) {
      case platform::PeerConnectionState::connecting:
        return;
      case platform::PeerConnectionState::connected:
        if (path.link.stage() == direct_link::Stage::connecting)
          note("direct link to " + member_tag(path.member.account_id) +
               " connected");
        feed_direct(path, direct_link::Connected{attempt_id});
        return;
      case platform::PeerConnectionState::disconnected:
        feed_direct(path, direct_link::Disconnected{attempt_id, now()});
        return;
      case platform::PeerConnectionState::failed:
      case platform::PeerConnectionState::closed:
        feed_direct(path, direct_link::Lost{attempt_id});
        return;
    }
    return;
  }
  if (auto* message = std::get_if<platform::PeerChannelMessage>(&event)) {
    if (message->binary && path.connection)
      static_cast<void>(handle_rudp(
          *path.connection, path.rudp, message->stream, message->data,
          handshake::Pace::at_once, path.member.account_id));
    return;
  }
  if (const auto* opened = std::get_if<platform::PeerChannelOpened>(&event)) {
    path.channels.insert(opened->stream);
    return;
  }
  if (const auto* closed = std::get_if<platform::PeerChannelClosed>(&event)) {
    const bool was_open = path.channels.erase(closed->stream) > 0;
    feed_direct(path, direct_link::ChannelClosed{attempt_id});
    if (was_open && path.channels.empty())
      feed_direct(path, direct_link::Departed{});
    return;
  }
  if (auto* media = std::get_if<platform::PeerMediaPacket>(&event)) {
    feed_direct(path, direct_link::Heard{.attempt_id = attempt_id,
                                         .has_line = path.line.has_value()});
    if (!path.line && !path.link.carries()) return;
    std::string seat;
    if (const auto member = members_.find(path.member.account_id);
        member != members_.end() && member->second.data.bridge_seat)
      seat = member->second.data.bridge_seat->peer_id;
    receive_audio(Arrival{.packet = std::move(*media),
                          .direct_from = path.member.account_id,
                          .seat = std::move(seat)});
  }
}

template <class Event>
void VoiceChat::Core::feed_direct(DirectPath& path, const Event& event) {
  static_cast<void>(path.link.process(event));
  drive_direct(path);
}

void VoiceChat::Core::drive_direct(DirectPath& path) {
  for (auto effects = path.link.take_effects(); !effects.empty();
       effects = path.link.take_effects())
    for (const auto& effect : effects)
      std::visit(
          [this, &path](const auto& step) {
            using Step = std::decay_t<decltype(step)>;
            if constexpr (std::is_same_v<Step, direct_link::OpenOffer>) {
              open_offer(path, step.attempt_id);
            } else if constexpr (std::is_same_v<Step,
                                                direct_link::OpenAnswer>) {
              open_answer(path, step.attempt_id, step.sdp);
            } else if constexpr (std::is_same_v<Step,
                                                direct_link::AcceptAnswer>) {
              if (!path.connection || !path.connection->accept_answer(step.sdp))
                static_cast<void>(path.link.process(
                    direct_link::AnswerRefused{step.attempt_id}));
            } else if constexpr (std::is_same_v<Step, direct_link::Close>) {
              if (path.connection) path.connection->close();
              path.connection.reset();
              path.line.reset();
              path.channels.clear();
            } else if constexpr (std::is_same_v<Step,
                                                direct_link::ResendExchange>) {
              resend_exchange();
            } else if constexpr (std::is_same_v<Step,
                                                direct_link::RefreshSenders>) {
              refresh_direct_senders();
            } else if constexpr (std::is_same_v<Step,
                                                direct_link::SendFallback>) {
              note(step.reason == direct_link::FallbackReason::bridge_only
                       ? "keeping to the bridge for " +
                             member_tag(path.member.account_id)
                       : "direct link to " +
                             member_tag(path.member.account_id) +
                             " fell back to the bridge");
              static_cast<void>(send_signalling(
                  path.member, party_wire::DivisionType::topology,
                  signalling_.bridge_fallback(
                      step.retry_count,
                      step.reason == direct_link::FallbackReason::not_connected
                          ? party_wire::Signalling::unanswered_offer_code
                          : party_wire::Signalling::bridge_fallback_code)));
            } else {
              reread_due_ = true;
            }
          },
          effect);
}

void VoiceChat::Core::open_offer(DirectPath& path, std::uint64_t attempt_id) {
  path.rudp.clear();
  path.channels.clear();
  path.line.reset();
  auto opened = ports_.peers.open(platform::PeerConnectionProfile{
      .ice_servers = {std::string{stun_server}},
      .media_name = own_->media_name(),
      .track_name = own_->track_name(me_.account_id)});
  if (!opened) {
    static_cast<void>(path.link.process(direct_link::OpenFailed{attempt_id}));
    return;
  }
  path.connection = std::move(opened.value());
  auto line = path.connection->offer(platform::PeerOfferLine{
      .payload_type = direct_payload_type,
      .clock_rate = direct_clock_rate,
      .channel_label = party_wire::MemberChannels::label(
          own_->table_id(), party_wire::ChannelLane::greeting)});
  if (!line) {
    path.connection.reset();
    static_cast<void>(path.link.process(direct_link::OpenFailed{attempt_id}));
    return;
  }
  path.line = *line;
}

void VoiceChat::Core::open_answer(DirectPath& path, std::uint64_t attempt_id,
                                  std::string_view sdp) {
  path.rudp.clear();
  path.channels.clear();
  path.line.reset();
  auto opened = ports_.peers.open(platform::PeerConnectionProfile{
      .ice_servers = {std::string{stun_server}},
      .media_name = own_->media_name(),
      .track_name = own_->track_name(me_.account_id)});
  if (!opened) {
    static_cast<void>(path.link.process(direct_link::OpenFailed{attempt_id}));
    return;
  }
  path.connection = std::move(opened.value());
  auto lines = path.connection->answer(sdp);
  if (!lines) {
    path.connection.reset();
    static_cast<void>(path.link.process(direct_link::OpenFailed{attempt_id}));
    return;
  }
  for (const auto& answered : *lines)
    if (answered.ssrc != 0) {
      path.line = answered;
      break;
    }
}

void VoiceChat::Core::refresh_direct_senders() {
  decltype(direct_senders_) senders;
  std::set<std::string> seats;
  for (const auto& [account, path] : directs_) {
    if (!path.connection || !path.link.sends()) continue;
    if (path.line) senders.emplace_back(path.connection, *path.line);
    if (!path.link.carries()) continue;
    if (const auto member = members_.find(account);
        member != members_.end() && member->second.data.bridge_seat)
      seats.insert(member->second.data.bridge_seat->peer_id);
  }
  platform::Lock lock{audio_mutex_};
  direct_senders_ = std::move(senders);
  direct_seats_ = std::move(seats);
}

auto VoiceChat::Core::bridge_seats() const -> BridgeSeats {
  std::vector<SeatedMember> seated;
  seated.reserve(members_.size());
  for (const auto& [account, member] : members_) {
    SeatedMember entry;
    if (member.data.bridge_seat) {
      entry.bridge_id = member.data.bridge_seat->bridge_id;
      entry.seat = member.data.bridge_seat->peer_id;
    }
    const auto path = directs_.find(account);
    entry.heard_directly = path != directs_.end() && path->second.connection &&
                           path->second.link.carries();
    seated.push_back(std::move(entry));
  }
  return BridgeSeats::of(seated, bridge_ ? bridge_->bridge_id : "");
}

void VoiceChat::Core::resend_exchange() {
  refresh_direct_senders();
  if (lifecycle_.state() != lifecycle::Step::live) return;
  const auto seats = bridge_seats();
  static_cast<void>(send_bridge(control_.exchange_with(seats.exchanged)));
}

}  // namespace libchiaking::party
