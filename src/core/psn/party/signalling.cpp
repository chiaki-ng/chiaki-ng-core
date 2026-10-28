#include "src/core/psn/party/signalling.hpp"

#include "src/core/utils/json/ps_reply.hpp"
#include "src/core/utils/text/hex.hpp"
#include "src/core/utils/text/integer.hpp"

#include <utility>

namespace libchiaking::psn::party {

namespace ps = json::ps;

struct Signalling::User {
  std::string account_id;
  std::int32_t platform{};
};

struct Signalling::Media {
  User user;
  std::vector<MediaRecord> media_records;
};

struct Signalling::Peer {
  std::string_view peer_id;
  std::optional<std::string_view> bridge_peer_id;
  std::uint32_t miranda_signaling_version{signalling_version};
  std::vector<User> users;
  std::optional<std::vector<Media>> medias;
};

struct Signalling::Table {
  std::string_view type{"user_table_updated"};
  std::int64_t global_seq_num{};
  Peer peer;
};

struct Signalling::Fallback {
  std::string_view type{"bridge_fallback"};
  std::int64_t global_seq_num{};
  std::int32_t retry_count{};
  std::int32_t p2p_error_code{bridge_fallback_code};
};

struct Signalling::Incoming {
  struct ReadUser {
    ps::Tolerant<ps::LenientNumber<std::uint64_t>> account_id;
    ps::Tolerant<ps::LenientNumber<std::int32_t>> platform;
  };
  struct ReadPeer {
    ps::Text peer_id;
    ps::Text bridge_peer_id;
    ps::Tolerant<ps::LenientNumber<std::uint32_t>> miranda_signaling_version;
    ps::Tolerant<std::vector<ps::Tolerant<ReadUser>>> users;
  };
  ps::Text type;
  ps::Tolerant<ReadPeer> peer;
  ps::Tolerant<ps::LenientNumber<std::int32_t>> retry_count;
};

auto Signalling::peer_id(std::span<const std::byte, peer_id_bytes> random)
    -> std::string {
  std::string id;
  id.reserve(peer_id_bytes * 2);
  text::append_hex(id, random, text::HexCase::upper);
  return id;
}

auto Signalling::user_table(std::string_view peer_id,
                            std::string_view bridge_peer_id, PartyMember user,
                            std::optional<MediaRecord> media) -> std::string {
  const User named{.account_id = std::to_string(user.account_id),
                   .platform = user.platform};
  Table table{.global_seq_num = ++sequence_,
              .peer = {.peer_id = peer_id, .users = {named}}};
  if (!bridge_peer_id.empty()) table.peer.bridge_peer_id = bridge_peer_id;
  if (media)
    table.peer.medias =
        std::vector<Media>{{.user = named, .media_records = {*media}}};
  auto written = ps::write<ps::body_options>(table);
  return written ? std::string{written->view()} : std::string{};
}

auto Signalling::bridge_fallback(std::int32_t retry_count) -> std::string {
  auto written = ps::write(
      Fallback{.global_seq_num = ++sequence_, .retry_count = retry_count});
  return written ? std::string{written->view()} : std::string{};
}

auto Signalling::read(std::string_view text)
    -> std::optional<SignallingMessage> {
  auto message = ps::read_reply<Incoming>(text);
  if (!message) return std::nullopt;
  const auto type = message->type.view();
  if (type == "bridge_fallback")
    return BridgeFallback{.retry_count = message->retry_count
                                             ? message->retry_count->value()
                                             : 0};
  if (type == "start_reconnection")
    return StartReconnection{.retry_count = message->retry_count
                                                ? message->retry_count->value()
                                                : 0};
  if (type != "user_table_updated" || !message->peer ||
      message->peer->peer_id.view().empty())
    return std::nullopt;
  const auto& peer = *message->peer;
  UserTable table{
      .peer_id = std::string{peer.peer_id.view()},
      .bridge_peer_id = std::string{peer.bridge_peer_id.view()},
      .signalling_version = peer.miranda_signaling_version
                                ? peer.miranda_signaling_version->value()
                                : 0};
  if (peer.users)
    for (const auto& user : *peer.users)
      if (user && user->account_id && user->platform)
        table.users.push_back({.account_id = user->account_id->value(),
                               .platform = user->platform->value()});
  return table;
}

}  // namespace libchiaking::psn::party
