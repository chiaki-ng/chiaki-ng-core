#include "src/core/party/adapters/voice_visit/voice_visit_core.hpp"

#include "libchiaking/platform/diagnostics/provider.hpp"
#include "src/core/net/transport/rudp/rudp_frame_codec.hpp"
#include "src/core/users/ports/party_calls.hpp"
#include "src/core/utils/text/ascii.hpp"
#include "src/core/utils/text/base64.hpp"
#include "src/core/utils/text/hex.hpp"
#include "src/core/utils/text/uuid.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <utility>

namespace libchiaking::party {

namespace lifecycle = voice_lifecycle;
namespace party_wire = psn::party;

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
               containers::BoundedQueue<Arrival>::WhenFull::shed_oldest) {}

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
  if (push_thread_.joinable()) static_cast<void>(push_thread_.join());
  if (watch_thread_.joinable()) static_cast<void>(watch_thread_.join());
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
      for (int handled = 0; handled < 64 && connection_; ++handled) {
        auto event = connection_->next_event(
            stop_.token(),
            handled == 0 ? idle_wait : std::chrono::milliseconds::zero());
        if (!event || !*event) break;
        handle(std::move(**event));
        drive();
      }
    }
    poll_directs();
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
    {
      // The join waits for this: a push connection that comes up after the
      // membership exists replaces the device's push session, and PSN drops
      // the new membership with it.
      platform::Lock lock{mutex_};
      push_ready_ = true;
    }
    ready_.notify_all();
    if (connection) {
      note("listening for party pushes");
      while (!stop_.stop_requested()) {
        auto message = connection->receive(stop_.token());
        if (!message) break;
        auto push = psn::rest::Notification::parse(message->payload.bytes());
        const auto type = push.type();
        // EXPERIMENT: every push's data type.
        {
          const auto bytes = message->payload.bytes();
          const std::string_view raw{reinterpret_cast<const char*>(bytes.data()),
                                     bytes.size()};
          const auto at = raw.find("dataType");
          note("push " + (at == std::string_view::npos
                              ? std::string{"without a dataType"}
                              : std::string{raw.substr(at, 90)}));
          if (raw.find("members:deleted") != std::string_view::npos)
            note("member removed push: " + std::string{raw.substr(0, 900)});
        }
        if (type != psn::rest::NotificationType::party_changed &&
            type != psn::rest::NotificationType::party_message_created &&
            type != psn::rest::NotificationType::party_deleted)
          continue;
        {
          platform::Lock lock{mutex_};
          if (party_id_.empty() || !push.belongs_to_session(party_id_, true))
            continue;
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

auto VoiceChat::Core::push_context() -> std::optional<std::string> {
  {
    platform::Lock lock{mutex_};
    static_cast<void>(
        ready_.wait_for(lock, std::chrono::seconds{5}, stop_.token(),
                        [this] { return push_ready_ || asked_to_end(); }));
  }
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
  note("push connection ready, starting a party");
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
    net::http::Client unstoppable{ports_.http, ports_.clock,
                                  platform::StopToken{}, ports_.log};
    const auto left = users::PartyCalls{ports_.user}.party_leave(
        unstoppable, party_id_, language_);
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
  note("push connection ready, joining");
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
  note("joined the party as " +
       (joined->empty() ? std::string{"an unnamed platform"} : *joined));
  if (auto watch = platform::Thread::start(
          ports_.threading, "party watch", platform::ThreadRole::unspecified,
          [this] { watch_membership(); }))
    watch_thread_ = std::move(watch).value();
  feed(lifecycle::Joined{attempt});
}

// EXPERIMENT: notes each change in whether the party read lists us.
void VoiceChat::Core::watch_membership() {
  const auto started = ports_.clock.now_microseconds();
  platform::Sleeper sleeper{ports_.threading, ports_.clock};
  std::string last;
  for (int round = 0; round < 80 && !stop_.token().stop_requested(); ++round) {
    net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                             ports_.log};
    auto read = users::PartyCalls{ports_.user}.party_read(
        client, party_id_, language_);
    std::string seen;
    if (!read) {
      seen = "read failed, HTTP " + std::to_string(read.error().http_status);
    } else {
      bool listed = false;
      for (const auto& member : read->members)
        listed = listed || member.member == me_;
      seen = std::to_string(read->members.size()) + " members, me " +
             (listed ? "listed" : "NOT listed");
    }
    if (seen != last) {
      note("watch +" +
           std::to_string((ports_.clock.now_microseconds() - started) / 1000) +
           " ms: " + seen);
      last = seen;
    }
    if (!sleeper.sleep_for(std::chrono::milliseconds{250}, stop_.token()))
      break;
  }
}

void VoiceChat::Core::read_party() {
  net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                           ports_.log};
  auto read = users::PartyCalls{ports_.user}.party_read(client, party_id_,
                                                             language_);
  if (!read) {
    note("party unreadable, HTTP " + std::to_string(read.error().http_status));
    if (lifecycle_.state() == lifecycle::Step::reading)
      fail(lifecycle::Error::party_unreadable);
    return;
  }
  std::map<std::uint64_t, Member> members;
  for (const auto& listed : read->members) {
    if (listed.member == me_) {
      // EXPERIMENT: a member's user table names it by its device id.
      if (!listed.device_unique_id.empty() &&
          listed.device_unique_id != device_peer_id_) {
        device_peer_id_ = listed.device_unique_id;
        note("our device id in the party: " + device_peer_id_);
      }
      continue;
    }
    auto& member = members[listed.member.account_id];
    if (const auto known = members_.find(listed.member.account_id);
        known != members_.end())
      member = known->second;
    member.member = listed.member;
    member.online_id = listed.online_id;
    // EXPERIMENT: each other member's raw customData3.
    note("member ..." + std::to_string(listed.member.account_id % 100000) +
         " customData3 " +
         (listed.custom_data3.empty() ? std::string{"empty"}
                                      : listed.custom_data3.substr(0, 600)));
    // EXPERIMENT: each other member's raw customData4.
    note("member ..." + std::to_string(listed.member.account_id % 100000) +
         " customData4 " +
         (listed.custom_data4.empty() ? std::string{"empty"}
                                      : listed.custom_data4.substr(0, 300)) +
         (listed.custom_data4.empty() ||
                  party_wire::MemberData::read(listed.custom_data4)
              ? ""
              : " (unreadable)"));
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
  std::string listed;
  for (const auto& name : read->listed_platforms)
    listed += (listed.empty() ? "" : ", ") + name;
  note("party read lists: " + (listed.empty() ? "nobody" : listed));
  note("party read: " + std::to_string(members_.size()) +
       " other members, bridge " + (bridge_ ? "present" : "absent"));
  if (!presence_published_) publish_presence();
  if (lifecycle_.state() == lifecycle::Step::reading)
    feed(lifecycle::PartyRead{attempt, bridge_.has_value()});
}

// EXPERIMENT: after its first party read the PS App writes customData3, the
// party and the member: `<party id>\n<account id, 21 digits>\n`.
void VoiceChat::Core::publish_presence() {
  presence_published_ = true;
  const auto text = party_id_ + "\n" + std::format("{:021}", me_.account_id) + "\n";
  const auto encoded = text::base64::encode(std::as_bytes(std::span{text}),
                                            text::base64::Alphabet::standard);
  net::http::Client client{ports_.http, ports_.clock, stop_.token(),
                           ports_.log};
  const auto stored = users::PartyCalls{ports_.user}.party_update_presence(
      client, party_id_, encoded, language_);
  note(std::string{"customData3 "} + (stored ? "stored" : "refused"));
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

namespace {

auto sdp_summary(std::string_view sdp) -> std::string {
  int candidates = 0;
  std::string types;
  std::string setup;
  std::string media;
  bool lite = false;
  while (!sdp.empty()) {
    const auto end = sdp.find('\n');
    auto line = sdp.substr(0, end);
    sdp = end == std::string_view::npos ? std::string_view{} : sdp.substr(end + 1);
    if (line.ends_with('\r')) line.remove_suffix(1);
    if (line.starts_with("a=candidate:")) {
      ++candidates;
      if (const auto at = line.find(" typ "); at != std::string_view::npos) {
        auto type = line.substr(at + 5);
        type = type.substr(0, type.find(' '));
        if (types.find(type) == std::string::npos)
          types += (types.empty() ? "" : "/") + std::string{type};
      }
      if (line.find(" tcp ") != std::string_view::npos ||
          line.find(" TCP ") != std::string_view::npos)
        if (types.find("tcp") == std::string::npos) types += "/tcp";
    } else if (line.starts_with("a=setup:")) {
      if (setup.find(line.substr(8)) == std::string::npos)
        setup += (setup.empty() ? "" : "/") + std::string{line.substr(8)};
    } else if (line == "a=ice-lite") {
      lite = true;
    } else if (line.starts_with("m=")) {
      auto kind = line.substr(2, line.find(' ') - 2);
      media += (media.empty() ? "" : ",") + std::string{kind};
    } else if (line == "a=end-of-candidates") {
      types += types.find("eoc") == std::string::npos ? "+eoc" : "";
    }
  }
  return std::to_string(candidates) + " candidates (" + types + "), setup " +
         setup + ", media " + media + (lite ? ", ice-lite" : "");
}

// Lays our description out the way the bridge and other members read it: the
// ICE credentials, options and fingerprint in every media section, and the
// gathered candidates with the address they lead to on the first.
auto party_sdp(std::string_view sdp) -> std::string {
  std::vector<std::string_view> session;
  std::vector<std::vector<std::string_view>> sections;
  std::vector<std::string_view> candidates;
  std::string_view ufrag, pwd, fingerprint;
  while (!sdp.empty()) {
    const auto end = sdp.find('\n');
    auto line = sdp.substr(0, end);
    sdp = end == std::string_view::npos ? std::string_view{} : sdp.substr(end + 1);
    if (line.ends_with('\r')) line.remove_suffix(1);
    if (line.empty()) continue;
    if (line.starts_with("m=")) sections.emplace_back();
    if (line.starts_with("a=candidate:")) {
      if (std::ranges::find(candidates, line) == candidates.end())
        candidates.push_back(line);
    } else if (line.starts_with("a=ice-ufrag:") && ufrag.empty()) {
      ufrag = line;
    } else if (line.starts_with("a=ice-pwd:") && pwd.empty()) {
      pwd = line;
    } else if (line.starts_with("a=fingerprint:") && fingerprint.empty()) {
      fingerprint = line;
    }
    (sections.empty() ? session : sections.back()).push_back(line);
  }
  // The default address: a reflexive IPv4 candidate if there is one, else
  // the first IPv4 host; and that host, for the reflexive one's raddr.
  std::string address, port, host, host_port;
  for (const auto* wanted : {"srflx", "host"}) {
    for (const auto line : candidates) {
      std::vector<std::string_view> fields;
      for (auto rest = line; !rest.empty();) {
        const auto space = rest.find(' ');
        fields.push_back(rest.substr(0, space));
        rest = space == std::string_view::npos ? std::string_view{}
                                               : rest.substr(space + 1);
      }
      if (fields.size() < 8 || fields[7] != wanted ||
          fields[4].find(':') != std::string_view::npos ||
          fields[4].find_first_not_of("0123456789.") != std::string_view::npos)
        continue;
      if (std::string_view{wanted} == "host" && host.empty()) {
        host = std::string{fields[4]};
        host_port = std::string{fields[5]};
      }
      if (address.empty()) {
        address = std::string{fields[4]};
        port = std::string{fields[5]};
      }
    }
  }
  std::string out;
  const auto put = [&out](std::string_view line) {
    out += line;
    out += "\r\n";
  };
  bool mixed = false;
  for (const auto line : session) {
    if (line.starts_with("a=group:LS") || line.starts_with("a=ice-options:") ||
        line.starts_with("a=fingerprint:") || line.starts_with("a=ice-ufrag:") ||
        line.starts_with("a=ice-pwd:"))
      continue;
    if (line.starts_with("a=msid-semantic:")) {
      if (!mixed) put("a=extmap-allow-mixed");
      mixed = true;
      put("a=msid-semantic: WMS");
      continue;
    }
    if (line == "a=extmap-allow-mixed") {
      if (!mixed) put(line);
      mixed = true;
      continue;
    }
    put(line);
  }
  for (std::size_t index = 0; index < sections.size(); ++index) {
    const auto& lines = sections[index];
    const auto media = lines.front();
    const bool audio = media.starts_with("m=audio");
    const bool first = index == 0 && !address.empty();
    const auto kind_end = media.find(' ');
    const auto port_end = media.find(' ', kind_end + 1);
    if (kind_end == std::string_view::npos || port_end == std::string_view::npos) {
      for (const auto line : lines) put(line);
      continue;
    }
    put(std::string{media.substr(0, kind_end)} + " " + (first ? port : "9") +
        std::string{media.substr(port_end)});
    put("c=IN IP4 " + (first ? address : std::string{"0.0.0.0"}));
    if (audio) put("a=rtcp:9 IN IP4 0.0.0.0");
    if (index == 0)
      for (const auto line : candidates) {
        // A reflexive candidate names the host candidate it was found from.
        constexpr std::string_view unrelated = " raddr 0.0.0.0 rport 0";
        const auto at = line.find(unrelated);
        if (at == std::string_view::npos || host.empty()) {
          put(line);
          continue;
        }
        put(std::string{line.substr(0, at)} + " raddr " + host + " rport " +
            host_port + std::string{line.substr(at + unrelated.size())});
      }
    std::string_view setup, mid;
    for (const auto line : lines) {
      if (line.starts_with("a=setup:")) setup = line;
      if (line.starts_with("a=mid:")) mid = line;
    }
    for (const auto line : {ufrag, pwd})
      if (!line.empty()) put(line);
    put("a=ice-options:trickle");
    if (!fingerprint.empty()) put(fingerprint);
    if (!setup.empty()) put(setup);
    if (!mid.empty()) put(mid);
    for (std::size_t at = 1; at < lines.size(); ++at) {
      const auto line = lines[at];
      if (line.starts_with("c=") || line.starts_with("a=rtcp:") ||
          line.starts_with("a=candidate:") || line == "a=end-of-candidates" ||
          line.starts_with("a=ice-") || line.starts_with("a=fingerprint:") ||
          line.starts_with("a=setup:") || line.starts_with("a=mid:") ||
          line.starts_with("a=rtcp-fb:") ||
          (line.starts_with("a=ssrc:") && line.find(" msid:") != std::string_view::npos) ||
          (!audio && line == "a=sendrecv"))
        continue;
      put(line);
    }
  }
  return out;
}

auto state_word(platform::PeerConnectionState state) -> std::string_view {
  switch (state) {
    case platform::PeerConnectionState::connecting:
      return "connecting";
    case platform::PeerConnectionState::connected:
      return "connected";
    case platform::PeerConnectionState::disconnected:
      return "disconnected";
    case platform::PeerConnectionState::failed:
      return "failed";
    case platform::PeerConnectionState::closed:
      return "closed";
  }
  return "unknown";
}

}  // namespace

void VoiceChat::Core::answer_offer() {
  auto opened = ports_.peers.open(
      platform::PeerConnectionProfile{.ice_servers = {std::string{stun_server}},
                                      .media_name = peer_id_,
                                      .track_name = track_name(),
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
  note("bridge offer: " + sdp_summary(seat_->offer.sdp));
  {
    std::string_view sdp{seat_->offer.sdp};
    while (!sdp.empty()) {
      const auto end = sdp.find('\n');
      auto line = sdp.substr(0, end);
      sdp = end == std::string_view::npos ? std::string_view{}
                                          : sdp.substr(end + 1);
      if (line.ends_with('\r')) line.remove_suffix(1);
      if (line.starts_with("a=candidate:") || line.starts_with("a=ice-options") ||
          line.starts_with("c=") || line.starts_with("a=group") ||
          line.starts_with("a=rtcp-mux"))
        note("bridge offer line: " + std::string{line});
    }
  }
  std::string offer;
  bridge_candidates_.clear();
  for (std::string_view sdp{seat_->offer.sdp}; !sdp.empty();) {
    const auto end = sdp.find('\n');
    const auto line =
        sdp.substr(0, end == std::string_view::npos ? end : end + 1);
    sdp = end == std::string_view::npos ? std::string_view{}
                                        : sdp.substr(end + 1);
    auto bare = line;
    while (bare.ends_with('\n') || bare.ends_with('\r')) bare.remove_suffix(1);
    if (bare.starts_with("a=candidate:")) {
      if (std::ranges::find(bridge_candidates_, bare) ==
          bridge_candidates_.end())
        bridge_candidates_.emplace_back(bare);
      continue;
    }
    if (bare == "a=end-of-candidates") continue;
    offer += line;
  }
  auto lines = connection_->answer(offer);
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
  refresh_direct_senders();
  for (const auto& [account, member] : members_) {
    // EXPERIMENT: what we know of each member.
    note("member ..." + std::to_string(account % 100000) + ": seat " +
         (member.data.bridge_seat ? member.data.bridge_seat->bridge_id + "/" +
                                        member.data.bridge_seat->peer_id
                                  : std::string{"none"}) +
         ", version " +
         (member.data.version
              ? std::to_string(member.data.version->major) + "." +
                    std::to_string(member.data.version->minor) + "." +
                    std::to_string(member.data.version->patch)
              : std::string{"none"}) +
         ", bridge only " + (member.data.bridge_only ? "yes" : "no") +
         ", peer id " + (member.peer_id.empty() ? "none" : member.peer_id) +
         ", signalling " + std::to_string(member.signalling_version) +
         ", our bridge " + (bridge_ ? bridge_->bridge_id : "none"));
  }
  const auto seats = bridge_seats();
  note("asking the bridge to exchange with " +
       std::to_string(seats.exchanged.size()) + " of " +
       std::to_string(seats.all.size()) + " seats");
  static_cast<void>(send_bridge(control_.exchange_with(seats.exchanged)));
  // Open this side's channels to each member at once rather than waiting
  // for theirs; the bridge pairs the two whichever opens first.
  if (connection_ && seat_)
    for (const auto& seat : seats.all) {
      open_member_channel(party_wire::BridgeDataChannel{
          .peer_id = seat, .label = seat_->peer_id + "_0", .channel_type = 0x01});
      open_member_channel(party_wire::BridgeDataChannel{
          .peer_id = seat, .label = seat_->peer_id + "_1", .channel_type = 0x81});
    }
  open_control_channels();
}

auto VoiceChat::Core::own_user_table() -> std::string {
  // Over the bridge a member names its voice `voice_chat`, with no line or
  // stream id; the bridge, not the SDP, ties it to the member's seat.
  std::optional<party_wire::MediaRecord> media;
  if (sending_line_)
    media = party_wire::MediaRecord{.mid = "",
                                    .media_identifier = "voice_chat"};
  return signalling_.user_table(
      device_peer_id_.empty() ? peer_id_ : device_peer_id_,
      seat_ ? seat_->peer_id : "", me_, media);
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
    note("sending signalling piece: " + std::string{piece}.substr(0, 600));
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
  const bool sent = static_cast<bool>(
      connection_->send_message(stream, std::as_bytes(std::span{text}), false));
  // EXPERIMENT: what this side says on member channels.
  note("said on stream " + std::to_string(stream) + (sent ? ": " : " (not sent): ") +
       std::string{text.substr(0, 600)});
}

void VoiceChat::Core::clean_up() {
  {
    platform::Lock lock{mutex_};
    audio_live_ = false;
    microphone_.clear();
  }
  stop_audio();
  for (auto& [account, link] : directs_)
    if (link.connection) drop_direct(link, "leaving", std::nullopt);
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
      // EXPERIMENT: each decoding step of a member's party message.
      if (!message) {
        note("party message push without a message");
        return;
      }
      note("party message on channel " + std::string{message->channel} +
           ": " + std::string{message->payload}.substr(0, 600));
      if (auto packet = psn::rest::PartySessions::packet_of(message->channel,
                                                            message->payload))
        handle_packet(*packet);
      else
        note("party message is not a session packet");
      return;
    }
    default:
      feed(lifecycle::MembersChanged{attempt});
      return;
  }
}

void VoiceChat::Core::handle_packet(const party_wire::SessionMessage& packet) {
  note("session packet type " + std::to_string(packet.data_type()) + ", " +
       std::to_string(packet.data().size()) + " bytes");
  if (packet.data_type() != party_wire::SessionMessage::signalling_data_type)
    return;
  const std::string_view piece{
      reinterpret_cast<const char*>(packet.data().data()),
      packet.data().size()};
  note("signalling piece: " + std::string{piece.substr(0, 600)});
  auto whole = divisions_[packet.sender().account_id].join(piece);
  if (!whole) {
    note("signalling piece kept for later");
    return;
  }
  auto message = party_wire::Signalling::read(whole->text);
  if (!message) {
    note("signalling text unreadable");
    return;
  }
  if (const auto* table = std::get_if<party_wire::UserTable>(&*message)) {
    handle_user_table(*table);
    return;
  }
  if (const auto* exchange = std::get_if<party_wire::SdpExchange>(&*message)) {
    if (exchange->kind == party_wire::SdpKind::offer) {
      answer_direct(*exchange);
      return;
    }
    const auto found = directs_.find(packet.sender().account_id);
    if (found == directs_.end() || !found->second.connection ||
        !found->second.offering) {
      note("direct: an answer to no offer of ours");
      return;
    }
    note("direct: their answer: " + sdp_summary(exchange->sdp));
    if (auto accepted = found->second.connection->accept_answer(exchange->sdp);
        !accepted)
      drop_direct(found->second,
                  "answer refused, error " +
                      std::to_string(static_cast<int>(accepted.error())),
                  party_wire::Signalling::unanswered_offer_code);
    return;
  }
  if (const auto* reconnect =
          std::get_if<party_wire::StartReconnection>(&*message)) {
    const auto expected = expected_retry_count(packet.sender().account_id);
    if (reconnect->retry_count < expected) {
      note("ignored a stale reconnect, retry " +
           std::to_string(reconnect->retry_count) + ", ours " +
           std::to_string(expected));
      return;
    }
    note("asked to reconnect, retry " +
         std::to_string(reconnect->retry_count));
    offer_direct(packet.sender(), reconnect->retry_count);
    return;
  }
  if (const auto* fallback =
          std::get_if<party_wire::BridgeFallback>(&*message)) {
    const auto expected = expected_retry_count(packet.sender().account_id);
    if (fallback->retry_count < expected) {
      note("ignored a stale fallback to the bridge, retry " +
           std::to_string(fallback->retry_count) + ", ours " +
           std::to_string(expected));
      return;
    }
    const auto known = directs_.find(packet.sender().account_id);
    if (known == directs_.end() &&
        !members_.contains(packet.sender().account_id)) {
      note("ignored a fallback to the bridge from someone not in the party");
      return;
    }
    auto& link = known == directs_.end()
                     ? directs_[packet.sender().account_id]
                     : known->second;
    if (!link.connection) link.member = packet.sender();
    link.retry_count = fallback->retry_count;
    note("asked to fall back to the bridge, retry " +
         std::to_string(fallback->retry_count));
    if (link.connection)
      drop_direct(link, "they fell back to the bridge", std::nullopt);
    send_bridge_fallback(link, party_wire::Signalling::bridge_fallback_code);
  }
}

void VoiceChat::Core::handle_user_table(const party_wire::UserTable& table) {
  members_have_table_ = true;
  for (auto& [stream, state] : rudp_)
    if (state.their_init && !state.sent_init && connection_)
      start_rudp(*connection_, rudp_, stream);
  if (const auto found = rudp_streams_.find(table.bridge_peer_id);
      found != rudp_streams_.end())
    start_rudp(*connection_, rudp_, found->second);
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
    note("bridge connection " + std::string{state_word(state->state)});
    if (state->state == platform::PeerConnectionState::failed ||
        state->state == platform::PeerConnectionState::closed) {
      note("connection to the bridge lost");
      fail(lifecycle::Error::connection_lost);
    }
    return;
  }
  if (auto* answer = std::get_if<platform::PeerAnswerReady>(&event)) {
    if (!seat_ || !bridge_ || !base_url_) return;
    const auto posted = party_sdp(answer->sdp);
    note("our answer: " + sdp_summary(posted));
    {
      std::string_view sdp{posted};
      while (!sdp.empty()) {
        const auto end = sdp.find('\n');
        auto line = sdp.substr(0, end);
        sdp = end == std::string_view::npos ? std::string_view{}
                                            : sdp.substr(end + 1);
        if (line.ends_with('\r')) line.remove_suffix(1);
        if (line.starts_with("a=candidate:")) continue;
        note("our answer line: " + (line.starts_with("a=ice-pwd:")
                                        ? std::string{"a=ice-pwd:<masked>"}
                                        : std::string{line}));
      }
    }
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
        if (!connection_->add_candidate(candidate))
          note("bridge candidate unusable");
      note("added " + std::to_string(bridge_candidates_.size()) +
           " bridge candidates");
      bridge_candidates_.clear();
      feed(lifecycle::Answered{attempt});
    }
    return;
  }
  if (auto* opened = std::get_if<platform::PeerChannelOpened>(&event)) {
    if (opened->label == party_wire::BridgeControl::channel_label &&
        (!bridge_stream_ || opened->stream == bridge_stream_)) {
      bridge_stream_ = opened->stream;
      note("bridge channel open");
      feed(lifecycle::ControlOpened{attempt});
      return;
    }
    note("channel opened: " + opened->label + " on stream " +
         std::to_string(opened->stream));
    if (auto found = control_channels_.find(opened->stream);
        found != control_channels_.end() && !found->second.seat.empty() &&
        !found->second.established) {
      // A member channel this side opened: greet the member and send them
      // this side's user table at once.
      found->second.established = true;
      send_text(opened->stream, hello);
      send_text(opened->stream, own_user_table());
      note("greeted the member on " + opened->label);
    } else if (opened->label.ends_with("_0")) {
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
    if (message->stream == bridge_stream_) {
      handle_bridge(text);
      return;
    }
    // EXPERIMENT: every member channel message as hex.
    std::string hex;
    text::append_hex(hex, std::span{message->data}.first(
                              std::min<std::size_t>(message->data.size(), 96)));
    note("member stream " + std::to_string(message->stream) + " got " +
         std::to_string(message->data.size()) + " bytes: " +
         (text.starts_with('{') ? std::string{text.substr(0, 1500)} : hex));
    if (answer_rudp(*connection_, rudp_, message->stream, message->data,
                    false))
      return;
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
    receive_audio(Arrival{.packet = std::move(*packet)});
}

void VoiceChat::Core::handle_bridge(std::string_view text) {
  // EXPERIMENT: every bridge message as sent.
  note("bridge says: " + std::string{text.substr(0, 600)});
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
  if (bridge_event.data_channel && connection_ && seat_ &&
      bridge_event.data_channel->peer_id != seat_->peer_id)
    open_member_channel(*bridge_event.data_channel);
  if (bridge_event.type == "peerCreated" ||
      bridge_event.type == "peerDeleted" ||
      bridge_event.type == "dataChannelCreated")
    feed(lifecycle::MembersChanged{attempt});
}

// EXPERIMENT: speaks a member's RUDP on a data channel, as the side that
// greets first. A packet is `01 00`, its length (little-endian), then frames:
// 0x8000 | frame length, 00 07, the frame type, payload. The member sends
// its init (0x8070: counter, then the 12-byte handshake 03 01 01 00 01 00
// <id> 05 82); once user tables are exchanged this side sends its own, the
// member answers with 0xA070 (its counter, ours + 1, its handshake) and this
// side ends with 0x2070 (ours + 1, theirs + 1). 0x4070 (counter) is a
// keepalive, acknowledged with 0x6070 (own counter, theirs).
void VoiceChat::Core::send_rudp(platform::PeerConnection& connection,
                                std::uint16_t stream, unsigned frame_type,
                                std::vector<std::byte> payload,
                                std::string_view what) {
  const auto put16 = [](std::vector<std::byte>& out, unsigned value) {
    out.push_back(static_cast<std::byte>((value >> 8) & 0xFF));
    out.push_back(static_cast<std::byte>(value & 0xFF));
  };
  std::vector<std::byte> frame;
  put16(frame, 0x8000U | static_cast<unsigned>(6 + payload.size()));
  frame.push_back(std::byte{0x00});
  frame.push_back(std::byte{0x07});
  put16(frame, frame_type);
  frame.insert(frame.end(), payload.begin(), payload.end());
  std::vector<std::byte> packet{std::byte{0x01}, std::byte{0x00},
                                static_cast<std::byte>(frame.size() & 0xFF),
                                static_cast<std::byte>(frame.size() >> 8)};
  packet.insert(packet.end(), frame.begin(), frame.end());
  const bool sent =
      static_cast<bool>(connection.send_message(stream, packet, true));
  std::string hex;
  text::append_hex(hex, packet);
  note("RUDP " + std::string{what} + " on stream " + std::to_string(stream) +
       (sent ? ": " : " (not sent): ") + hex);
}

auto VoiceChat::Core::rudp_state(std::map<std::uint16_t, RudpState>& states,
                                 std::uint16_t stream) -> RudpState& {
  auto& state = states[stream];
  if (state.counter != 0) return state;
  std::array<std::byte, 6> seed{};
  if (!random(seed)) seed[0] = std::byte{0x01};
  state.counter = static_cast<std::uint16_t>(
      (std::to_integer<unsigned>(seed[0]) << 8) |
      std::to_integer<unsigned>(seed[1]));
  if (state.counter == 0) state.counter = 1;
  state.handshake = {std::byte{0x03}, std::byte{0x01}, std::byte{0x01},
                     std::byte{0x00}, std::byte{0x01}, std::byte{0x00},
                     seed[2],         seed[3],         seed[4],
                     seed[5],         std::byte{0x05}, std::byte{0x82}};
  return state;
}

auto VoiceChat::Core::answer_rudp(platform::PeerConnection& connection,
                                  std::map<std::uint16_t, RudpState>& states,
                                  std::uint16_t stream,
                                  std::span<const std::byte> data,
                                  bool greet_at_once) -> bool {
  const auto at = [&](std::size_t index) {
    return std::to_integer<unsigned>(data[index]);
  };
  if (data.size() < 12 || at(0) != 0x01 || at(1) != 0x00) return false;
  const auto type = (at(8) << 8) | at(9);
  const auto counter = (at(10) << 8) | at(11);
  auto& state = rudp_state(states, stream);
  const auto put16 = [](std::vector<std::byte>& out, unsigned value) {
    out.push_back(static_cast<std::byte>((value >> 8) & 0xFF));
    out.push_back(static_cast<std::byte>(value & 0xFF));
  };
  switch (type) {
    case 0x8070: {
      state.their_init = true;
      state.their_counter = static_cast<std::uint16_t>(counter);
      if (!state.sent_init) {
        if (!greet_at_once) {
          if (members_have_table_) start_rudp(connection, states, stream);
          return true;
        }
        start_rudp(connection, states, stream);
      }
      // Both sides sent an init: answer theirs.
      std::vector<std::byte> reply;
      put16(reply, state.counter);
      put16(reply, (counter + 1) & 0xFFFF);
      reply.insert(reply.end(), state.handshake.begin(), state.handshake.end());
      send_rudp(connection, stream, 0xA070, std::move(reply), "init answered");
      return true;
    }
    case 0x2070:
      state.established = true;
      note("RUDP handshake complete on stream " + std::to_string(stream) +
           " (they acknowledged)");
      return true;
    case 0xA070: {
      std::vector<std::byte> ack;
      put16(ack, (state.counter + 1) & 0xFFFF);
      put16(ack, (counter + 1) & 0xFFFF);
      send_rudp(connection, stream, 0x2070, std::move(ack), "init acknowledged");
      state.established = true;
      note("RUDP handshake complete on stream " + std::to_string(stream));
      return true;
    }
    case 0x4070: {
      std::vector<std::byte> own;
      put16(own, (state.counter + 1) & 0xFFFF);
      send_rudp(connection, stream, 0x4070, std::move(own), "keepalive sent");
      std::vector<std::byte> ack;
      put16(ack, (state.counter + 1) & 0xFFFF);
      put16(ack, counter);
      send_rudp(connection, stream, 0x6070, std::move(ack), "keepalive answered");
      return true;
    }
    default:
      note("member RUDP frame " + std::format("{:04x}", type) + " on stream " +
           std::to_string(stream));
      return true;
  }
}

void VoiceChat::Core::start_rudp(platform::PeerConnection& connection,
                                 std::map<std::uint16_t, RudpState>& states,
                                 std::uint16_t stream) {
  auto& state = rudp_state(states, stream);
  if (state.sent_init) return;
  std::vector<std::byte> init;
  init.push_back(static_cast<std::byte>(state.counter >> 8));
  init.push_back(static_cast<std::byte>(state.counter & 0xFF));
  init.insert(init.end(), state.handshake.begin(), state.handshake.end());
  state.sent_init = true;
  send_rudp(connection, stream, 0x8070, std::move(init), "init sent");
}

void VoiceChat::Core::open_member_channel(
    const party_wire::BridgeDataChannel& channel) {
  // A member's channel towards this seat is labelled with this seat. The
  // bridge joins it to the channel this side opens, labelled with theirs,
  // with the same delivery.
  const auto prefix = seat_->peer_id + "_";
  if (!channel.label.starts_with(prefix)) return;
  const auto label = channel.peer_id + "_" + channel.label.substr(prefix.size());
  if (opened_towards_.contains(label)) return;
  constexpr std::uint8_t unordered = 0x80;
  constexpr std::uint8_t limited_retransmits = 0x01;
  std::optional<std::uint32_t> retransmits;
  if ((channel.channel_type & ~unordered) == limited_retransmits)
    retransmits = channel.reliability;
  auto stream = connection_->open_channel_with(
      label, (channel.channel_type & unordered) == 0, retransmits);
  if (!stream) {
    note("member channel unusable: " + label);
    return;
  }
  opened_towards_.insert(label);
  if (label.ends_with("_1")) rudp_streams_[channel.peer_id] = *stream;
  // `_0` carries the hello and the user tables; `_1` carries RUDP.
  if (label.ends_with("_0")) {
    opened_towards_.insert(channel.peer_id);
    control_channels_[*stream] =
        ControlChannel{.seat = channel.peer_id, .answers_hello = true};
  }
  note("opened a member channel: " + label + " on stream " +
       std::to_string(*stream));
}

void VoiceChat::Core::handle_control(std::uint16_t stream,
                                     std::string_view text) {
  auto found = control_channels_.find(stream);
  if (found == control_channels_.end()) {
    note("message on unknown stream " + std::to_string(stream) + ": " +
         std::string{text.substr(0, 200)});
    return;
  }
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

void VoiceChat::Core::receive_audio(Arrival arrival) {
  if (arrival.packet.payload.empty()) return;
  platform::Lock lock{audio_mutex_};
  static_cast<void>(arrived_.push(std::move(arrival)));
}

void VoiceChat::Core::absorb_arrivals() {
  std::vector<Arrival> arrivals;
  std::map<std::string, std::string> seats;
  std::set<std::string> direct_seats;
  std::uint32_t own_ssrc{};
  {
    platform::Lock lock{audio_mutex_};
    while (auto arrival = arrived_.take())
      arrivals.push_back(std::move(*arrival));
    seats = line_seats_;
    direct_seats = direct_seats_;
    if (sending_line_) own_ssrc = sending_line_->ssrc;
  }
  std::erase_if(voices_, [&direct_seats](const auto& entry) {
    return entry.first.first == 0 && !entry.second.seat.empty() &&
           direct_seats.contains(entry.second.seat);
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
  // EXPERIMENT: the loudest microphone sample and the encoded size, once a
  // second.
  mic_peak_ = std::max(mic_peak_, peak);
  if (frame) mic_bytes_ += frame->size();
  if (++mic_blocks_ == 50) {
    note("microphone peak " + std::to_string(mic_peak_) + ", " +
         std::to_string(mic_bytes_ / 50) + " encoded bytes per frame");
    mic_peak_ = 0;
    mic_blocks_ = 0;
    mic_bytes_ = 0;
  }
  if (!frame) return;
  // The RTP audio level: -dBov of the block's RMS, 127 for silence, with
  // the voice bit while talking.
  double energy = 0;
  for (const auto sample : *block)
    energy += static_cast<double>(sample) * static_cast<double>(sample);
  const double rms = std::sqrt(energy / static_cast<double>(block->size()));
  const double dbov = rms <= 0 ? -127.0 : 20.0 * std::log10(rms / 32768.0);
  auto level = static_cast<std::uint8_t>(
      std::clamp(static_cast<int>(std::lround(-dbov)), 0, 127));
  if (peak > talking_peak) level = static_cast<std::uint8_t>(level | 0x80);
  static_cast<void>(
      connection_->send_audio(line->mid, *frame, timestamp_, level));
  // EXPERIMENT: the same frame on every connected direct line.
  decltype(direct_senders_) senders;
  {
    platform::Lock lock{audio_mutex_};
    senders = direct_senders_;
  }
  for (const auto& [direct, direct_line] : senders)
    static_cast<void>(
        direct->send_audio(direct_line.mid, *frame, timestamp_, level));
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

// EXPERIMENT: direct connections beside the bridge. A PS App on iOS waits for
// the other side's offer, so this side offers once a member's user table
// arrives and again whenever they ask to reconnect.
void VoiceChat::Core::offer_direct(const party_wire::PartyMember& member,
                                   std::int32_t retry_count) {
  auto& link = directs_[member.account_id];
  if (link.connection)
    drop_direct(link, "replaced by a new offer", std::nullopt);
  link = DirectLink{.member = member,
                    .offering = true,
                    .stage = DirectStage::connecting,
                    .started = now(),
                    .retry_count = retry_count};
  auto opened = ports_.peers.open(
      platform::PeerConnectionProfile{.ice_servers = {std::string{stun_server}},
                                      .media_name = peer_id_,
                                      .track_name = track_name()});
  if (!opened) {
    note("direct: could not open a connection");
    return;
  }
  link.connection = std::move(opened.value());
  const auto& own_id = device_peer_id_.empty() ? peer_id_ : device_peer_id_;
  auto line = link.connection->offer(platform::PeerOfferLine{
      .payload_type = 96, .clock_rate = 16000, .channel_label = own_id + "_0"});
  if (!line) {
    note("direct: offer refused, error " +
         std::to_string(static_cast<int>(line.error())));
    link.connection.reset();
    return;
  }
  link.line = *line;
  note("direct: offering to member ..." +
       std::to_string(member.account_id % 100000) + ", retry " +
       std::to_string(retry_count) + ", ssrc " + std::to_string(line->ssrc));
}

void VoiceChat::Core::answer_direct(const party_wire::SdpExchange& offer) {
  auto& link = directs_[offer.from.account_id];
  if (link.connection)
    drop_direct(link, "replaced by their offer", std::nullopt);
  link = DirectLink{.member = offer.from,
                    .stage = DirectStage::connecting,
                    .started = now(),
                    .retry_count = link.retry_count};
  auto opened = ports_.peers.open(
      platform::PeerConnectionProfile{.ice_servers = {std::string{stun_server}},
                                      .media_name = peer_id_,
                                      .track_name = track_name()});
  if (!opened) {
    note("direct: could not open a connection");
    return;
  }
  link.connection = std::move(opened.value());
  note("direct: their offer: " + sdp_summary(offer.sdp));
  auto lines = link.connection->answer(offer.sdp);
  if (!lines) {
    note("direct: their offer is unusable");
    link.connection.reset();
    return;
  }
  for (const auto& answered : *lines)
    if (answered.ssrc != 0) {
      link.line = answered;
      break;
    }
  note("direct: answering member ..." +
       std::to_string(offer.from.account_id % 100000) + " with " +
       std::to_string(lines->size()) + " audio lines");
}

void VoiceChat::Core::poll_directs() {
  // A member that offers does so within a few seconds; one that waits for an
  // offer gives up after 20 s. Offer in between to members that did not.
  if (joined_)
    for (const auto& [account, member] : members_) {
      if (member.data.bridge_only || directs_.contains(account)) continue;
      const auto seen = direct_seen_.try_emplace(account, now()).first->second;
      if (now() - seen > ports_.direct_timings.offer_wait)
        offer_direct(member.member, 0);
    }
  for (auto& [account, link] : directs_) {
    for (int handled = 0; handled < 32 && link.connection; ++handled) {
      auto event = link.connection->next_event(stop_.token(),
                                               std::chrono::milliseconds::zero());
      if (!event || !*event) break;
      handle_direct(link, std::move(**event));
    }
    if (link.connection && link.stage == DirectStage::connecting &&
        now() - link.started > direct_deadline)
      drop_direct(link, "timed out",
                  party_wire::Signalling::unanswered_offer_code);
    if (link.connection && link.stage == DirectStage::interrupted &&
        now() - link.interrupted_at > ports_.direct_timings.recovery)
      drop_direct(link, "did not recover",
                  party_wire::Signalling::bridge_fallback_code);
  }
}

void VoiceChat::Core::handle_direct(DirectLink& link,
                                    platform::PeerEvent event) {
  const auto who = "direct ..." + std::to_string(link.member.account_id % 100000);
  if (auto* offer = std::get_if<platform::PeerOfferReady>(&event)) {
    const auto posted = party_sdp(offer->sdp);
    note(who + ": our offer: " + sdp_summary(posted));
    if (!send_signalling(link.member, party_wire::DivisionType::peer_signalling,
                         signalling_.sdp_exchange(party_wire::SdpKind::offer,
                                                  me_, link.member, posted)))
      drop_direct(link, "offer not sent", std::nullopt);
    return;
  }
  if (auto* answer = std::get_if<platform::PeerAnswerReady>(&event)) {
    // A member accepts the answer as the connection writes it.
    const auto& posted = answer->sdp;
    note(who + ": our answer: " + sdp_summary(posted));
    for (std::string_view sdp{posted}; !sdp.empty();) {
      const auto end = sdp.find('\n');
      auto line = sdp.substr(0, end);
      sdp = end == std::string_view::npos ? std::string_view{}
                                          : sdp.substr(end + 1);
      if (line.ends_with('\r')) line.remove_suffix(1);
      if (!line.starts_with("a=ice-pwd:"))
        note(who + ": our answer line: " + std::string{line});
    }
    if (!send_signalling(link.member, party_wire::DivisionType::peer_signalling,
                         signalling_.sdp_exchange(party_wire::SdpKind::answer,
                                                  me_, link.member, posted)))
      drop_direct(link, "answer not sent", std::nullopt);
    return;
  }
  if (auto* state = std::get_if<platform::PeerStateChanged>(&event)) {
    note(who + ": " + std::string{state_word(state->state)} + " after " +
         std::to_string((now() - link.started).count() / 1000) + " ms");
    switch (state->state) {
      case platform::PeerConnectionState::connecting:
        return;
      case platform::PeerConnectionState::connected:
        if (link.stage != DirectStage::connecting &&
            link.stage != DirectStage::interrupted)
          return;
        link.stage = DirectStage::connected;
        resend_exchange();
        return;
      case platform::PeerConnectionState::disconnected:
        if (link.stage != DirectStage::connected) return;
        link.stage = DirectStage::interrupted;
        link.interrupted_at = now();
        resend_exchange();
        return;
      case platform::PeerConnectionState::failed:
      case platform::PeerConnectionState::closed:
        drop_direct(link, state_word(state->state),
                    link.stage == DirectStage::connecting
                        ? party_wire::Signalling::unanswered_offer_code
                        : party_wire::Signalling::bridge_fallback_code);
        return;
    }
    return;
  }
  if (auto* opened = std::get_if<platform::PeerChannelOpened>(&event)) {
    note(who + ": channel " + std::to_string(opened->stream) + " '" +
         opened->label + "' protocol '" + opened->protocol + "' opened");
    return;
  }
  if (auto* message = std::get_if<platform::PeerChannelMessage>(&event)) {
    if (message->binary && link.connection &&
        answer_rudp(*link.connection, link.rudp, message->stream,
                    message->data, true))
      return;
    std::string hex;
    text::append_hex(hex, std::span{message->data}.first(
                              std::min<std::size_t>(message->data.size(), 48)));
    note(who + ": stream " + std::to_string(message->stream) + (message->binary ? " binary " : " text ") +
         std::to_string(message->data.size()) + " bytes: " + hex);
    return;
  }
  if (auto* closed = std::get_if<platform::PeerChannelClosed>(&event)) {
    note(who + ": channel " + std::to_string(closed->stream) + " closed");
    return;
  }
  if (auto* media = std::get_if<platform::PeerMediaPacket>(&event)) {
    if (link.media_packets++ % 250 == 0)
      note(who + ": RTP packet " + std::to_string(link.media_packets) +
           ", ssrc " + std::to_string(media->ssrc) + ", type " +
           std::to_string(media->payload_type) + ", " +
           std::to_string(media->payload.size()) + " bytes");
    if (!link.heard) {
      link.heard = true;
      if (carries(link)) resend_exchange();
    }
    std::string seat;
    if (const auto member = members_.find(link.member.account_id);
        member != members_.end() && member->second.data.bridge_seat)
      seat = member->second.data.bridge_seat->peer_id;
    receive_audio(Arrival{.packet = std::move(*media),
                          .direct_from = link.member.account_id,
                          .seat = std::move(seat)});
  }
}

void VoiceChat::Core::drop_direct(DirectLink& link, std::string_view why,
                                  std::optional<std::int32_t> fallback_code) {
  note("direct ..." + std::to_string(link.member.account_id % 100000) +
       ": dropped, " + std::string{why} + ", " +
       std::to_string(link.media_packets) + " RTP packets");
  const bool carried = carries(link);
  if (link.connection) link.connection->close();
  link.connection.reset();
  link.stage = DirectStage::bridged;
  if (carried)
    resend_exchange();
  else
    refresh_direct_senders();
  if (fallback_code) send_bridge_fallback(link, *fallback_code);
}

void VoiceChat::Core::send_bridge_fallback(DirectLink& link,
                                           std::int32_t code) {
  static_cast<void>(
      send_signalling(link.member, party_wire::DivisionType::topology,
                      signalling_.bridge_fallback(link.retry_count, code)));
  ++link.retry_count;
}

void VoiceChat::Core::refresh_direct_senders() {
  decltype(direct_senders_) senders;
  std::set<std::string> seats;
  for (const auto& [account, link] : directs_) {
    if (!link.connection || link.stage != DirectStage::connected) continue;
    if (link.line) senders.emplace_back(link.connection, *link.line);
    if (!carries(link)) continue;
    if (const auto member = members_.find(account);
        member != members_.end() && member->second.data.bridge_seat)
      seats.insert(member->second.data.bridge_seat->peer_id);
  }
  platform::Lock lock{audio_mutex_};
  direct_senders_ = std::move(senders);
  direct_seats_ = std::move(seats);
}

auto VoiceChat::Core::carries(const DirectLink& link) -> bool {
  return link.connection && link.stage == DirectStage::connected &&
         link.line && link.heard;
}

auto VoiceChat::Core::connected_directly(std::uint64_t account_id) const
    -> bool {
  const auto found = directs_.find(account_id);
  return found != directs_.end() && carries(found->second);
}

auto VoiceChat::Core::bridge_seats() const -> BridgeSeats {
  BridgeSeats seats;
  if (!bridge_) return seats;
  for (const auto& [account, member] : members_) {
    if (!member.data.bridge_seat ||
        member.data.bridge_seat->bridge_id != bridge_->bridge_id)
      continue;
    seats.all.push_back(member.data.bridge_seat->peer_id);
    if (!connected_directly(account))
      seats.exchanged.push_back(member.data.bridge_seat->peer_id);
  }
  return seats;
}

void VoiceChat::Core::resend_exchange() {
  refresh_direct_senders();
  if (lifecycle_.state() != lifecycle::Step::live) return;
  const auto seats = bridge_seats();
  note("asking the bridge to exchange with " +
       std::to_string(seats.exchanged.size()) + " of " +
       std::to_string(seats.all.size()) + " seats");
  static_cast<void>(send_bridge(control_.exchange_with(seats.exchanged)));
}

auto VoiceChat::Core::expected_retry_count(std::uint64_t account_id) const
    -> std::int32_t {
  const auto found = directs_.find(account_id);
  return found == directs_.end() ? 0 : found->second.retry_count;
}

}  // namespace libchiaking::party
