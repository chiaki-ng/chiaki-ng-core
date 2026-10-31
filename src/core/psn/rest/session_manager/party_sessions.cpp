#include "src/core/psn/rest/session_manager/party_sessions.hpp"

#include "src/core/net/transport/http/url.hpp"
#include "src/core/utils/json/ps_reply.hpp"
#include "src/core/utils/text/ascii.hpp"
#include "src/core/utils/text/base64.hpp"
#include "src/core/utils/text/integer.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace libchiaking::psn::rest {

namespace ps = json::ps;

struct PartySessions::CreateBody {
  struct PushContext {
    using keys = ps::CamelCaseKeys;
    std::string_view context_id;
  };
  struct Member {
    using keys = ps::CamelCaseKeys;
    std::string_view account_id{"me"};
    std::string_view custom_data4;
    std::string_view platform{"me"};
    std::array<PushContext, 1> push_contexts;
    bool voice_chat_activated{true};
  };
  struct Session {
    using keys = ps::CamelCaseKeys;
    std::string_view joinable_user_type{invite_only};
    int max_members{most_members};
    std::array<Member, 1> members;
    std::string_view session_name;
    std::string_view session_type{"ROOM"};
    std::string_view visibility_type{invite_only};
  };
  using keys = ps::CamelCaseKeys;
  std::array<Session, 1> v2_party_sessions;
};

struct PartySessions::CreateReply {
  struct Session {
    using keys = ps::CamelCaseKeys;
    ps::Tolerant<std::string> session_id;
  };
  using keys = ps::CamelCaseKeys;
  ps::Tolerant<std::vector<ps::Tolerant<Session>>> v2_party_sessions;
};

struct PartySessions::JoinBody {
  struct PushContext {
    using keys = ps::CamelCaseKeys;
    std::string_view context_id;
  };
  struct Member {
    using keys = ps::CamelCaseKeys;
    std::string_view account_id{"me"};
    std::string_view platform{"me"};
    bool voice_chat_activated{true};
    std::array<PushContext, 1> push_contexts;
    std::string_view custom_data4;
  };
  std::array<Member, 1> members;
};

struct PartySessions::JoinReply {
  struct Member {
    using keys = ps::CamelCaseKeys;
    ps::Tolerant<std::string> platform;
  };
  ps::Tolerant<std::vector<ps::Tolerant<Member>>> members;
};

struct PartySessions::UpdateBody {
  using keys = ps::CamelCaseKeys;
  std::string_view custom_data4;
};

struct PartySessions::PresenceBody {
  using keys = ps::CamelCaseKeys;
  std::string_view custom_data3;
};

struct PartySessions::BridgeBody {
  struct Bridge {
    using keys = ps::CamelCaseKeys;
    std::string_view bridge_id;
    std::string_view bridge_token;
  };
  std::array<Bridge, 1> bridges;
};

struct PartySessions::MessageBody {
  struct To {
    using keys = ps::CamelCaseKeys;
    std::string account_id;
    std::string_view platform;
  };
  using keys = ps::CamelCaseKeys;
  std::string_view channel;
  std::string payload;
  std::vector<To> to;
  bool without_sequence_number{true};
};

struct PartySessions::ReadReply {
  struct Member {
    using keys = ps::CamelCaseKeys;
    ps::DecimalText account_id;
    ps::Tolerant<std::string> platform;
    ps::Tolerant<std::string> online_id;
    ps::Tolerant<bool> voice_chat_activated;
    ps::Tolerant<std::string> custom_data4;
    ps::Tolerant<std::string> device_unique_id;
  };
  struct Bridge {
    using keys = ps::CamelCaseKeys;
    ps::Tolerant<std::string> bridge_id;
    ps::Tolerant<std::string> bridge_token;
  };
  struct Session {
    using keys = ps::CamelCaseKeys;
    ps::Tolerant<std::string> session_id;
    ps::Tolerant<std::vector<ps::Tolerant<Member>>> members;
    ps::Tolerant<std::vector<ps::Tolerant<Bridge>>> bridges;
  };
  using keys = ps::CamelCaseKeys;
  ps::Tolerant<std::vector<ps::Tolerant<Session>>> v2_party_sessions;
};

PartySessions::PartySessions(net::http::Client& client,
                             auth::BearerToken token) noexcept
    : client_(client), token_(std::move(token)) {}

auto PartySessions::path_safe(std::string_view text) noexcept -> bool {
  return !text.empty() && text.size() <= 64 &&
         std::ranges::all_of(text, [](char c) {
           return text::ascii_alnum(c) || c == '-' || c == '_';
         });
}

auto PartySessions::platform_name(std::int32_t platform) noexcept
    -> std::optional<std::string_view> {
  switch (platform) {
    case 3:
      return "PS4";
    case psn::party::party_platform_ps5:
      return "PS5";
    case psn::party::party_platform_mobile_app:
      return "MOBILE_APP";
    default:
      return std::nullopt;
  }
}

auto PartySessions::platform_number(std::string_view name) noexcept
    -> std::optional<std::int32_t> {
  if (text::ieq(name, "PS5") || text::ieq(name, "PROSPERO"))
    return psn::party::party_platform_ps5;
  if (text::ieq(name, "PS4")) return 3;
  if (text::ieq(name, "MOBILE_APP"))
    return psn::party::party_platform_mobile_app;
  return std::nullopt;
}

auto PartySessions::send(const net::http::Endpoint& endpoint, std::string url,
                         SecretBytes body, std::string_view language)
    -> Expected<net::http::Response, SendError> {
  net::http::Request request{endpoint, net::http::Query{std::move(url)}};
  request.authorize(token_)
      .header("Accept", "application/json")
      .header("Accept-Language", language);
  if (!body.empty()) request.body(content_type, std::move(body));
  return SendError::checked(client_.send(std::move(request)), token_.view());
}

auto PartySessions::join(std::string_view party_id,
                         std::string_view push_context,
                         std::string_view custom_data4,
                         std::string_view language)
    -> Expected<std::string, SendError> {
  if (!path_safe(party_id) || push_context.empty())
    return unexpected(SendError{bad_request::InvalidMessage{}});
  JoinBody body{};
  body.members[0].push_contexts[0].context_id = push_context;
  body.members[0].custom_data4 = custom_data4;
  auto written = ps::write(body);
  if (!written) return unexpected(SendError{bad_request::InvalidMessage{}});
  return send(join_endpoint,
              std::string{session_manager_url} + "/" + std::string{party_id} +
                  "/members",
              SecretBytes{written->bytes()}, language)
      .transform([](const net::http::Response& response) {
        auto reply = ReadError::reply_of<JoinReply>(response);
        if (!reply || !reply->members || reply->members->empty() ||
            !reply->members->front() || !reply->members->front()->platform)
          return std::string{};
        return std::string{text::trim(*reply->members->front()->platform)};
      });
}

auto PartySessions::create(std::string_view push_context,
                           std::string_view custom_data4,
                           std::string_view language)
    -> Expected<CreatedPartySession, CreateError> {
  if (push_context.empty())
    return unexpected(CreateError{bad_request::InvalidMessage{}});
  CreateBody body{};
  auto& member = body.v2_party_sessions[0].members[0];
  member.custom_data4 = custom_data4;
  member.push_contexts[0].context_id = push_context;
  auto written = ps::write(body);
  if (!written) return unexpected(CreateError{bad_request::InvalidMessage{}});
  net::http::Request request{
      create_endpoint, net::http::Query{std::string{session_manager_url}}};
  request.authorize(token_)
      .header("Accept", "application/json")
      .header("Accept-Language", language)
      .header("X-PSN-SESSION-MANAGER-SET-PROFANITY-FILTER-LANGUAGE-CODE",
              language)
      .body(content_type, SecretBytes{written->bytes()});
  auto sent =
      CreateError::checked(client_.send(std::move(request)), token_.view());
  if (!sent) return unexpected(CreateError{sent.error()});
  auto reply = CreateError::reply_of<CreateReply>(*sent);
  if (!reply) return unexpected(std::move(reply.error()));
  std::string_view party;
  if (reply->v2_party_sessions && !reply->v2_party_sessions->empty() &&
      reply->v2_party_sessions->front() &&
      reply->v2_party_sessions->front()->session_id)
    party = text::trim(*reply->v2_party_sessions->front()->session_id);
  if (!path_safe(party)) {
    client_.log(platform::LogSeverity::warning,
                "[PARTY] a started party's reply, HTTP " +
                    std::to_string(sent->status()) + " with " +
                    std::to_string(sent->body().size()) +
                    " bytes, names no usable session id");
    return unexpected(CreateError{bad_reply::InvalidSchema{}});
  }
  return CreatedPartySession{.party_id = std::string{party}};
}

auto PartySessions::read(std::string_view party_id, std::string_view language)
    -> Expected<PartySessionSnapshot, ReadError> {
  auto snapshot = read_view(party_id, language, "v3");
  if (!snapshot || snapshot->bridge) return snapshot;
  auto bridges = read_view(party_id, language, "v2");
  if (!bridges) return unexpected(std::move(bridges.error()));
  snapshot->bridge = std::move(bridges->bridge);
  return snapshot;
}

auto PartySessions::read_view(std::string_view party_id,
                              std::string_view language, std::string_view view)
    -> Expected<PartySessionSnapshot, ReadError> {
  if (!path_safe(party_id))
    return unexpected(ReadError{bad_request::InvalidMessage{}});
  net::http::Query url{std::string{session_manager_url}};
  url.add_verbatim("view", view);
  net::http::Request request{read_endpoint, std::move(url)};
  request.authorize(token_)
      .header("Accept", "application/json")
      .header("Accept-Language", language)
      .header("X-PSN-SESSION-MANAGER-SESSION-IDS", party_id);
  auto reply = ReadError::checked_reply<ReadReply>(
      client_.send(std::move(request)), token_.view());
  if (!reply) return unexpected(std::move(reply.error()));
  if (!reply->v2_party_sessions)
    return unexpected(ReadError{bad_reply::InvalidSchema{}});
  for (auto& session : *reply->v2_party_sessions) {
    if (!session || !session->session_id ||
        text::trim(*session->session_id) != party_id)
      continue;
    PartySessionSnapshot snapshot;
    if (session->members)
      for (auto& member : *session->members) {
        if (!member || !member->platform) continue;
        const auto account =
            text::parse_integer<std::uint64_t>(member->account_id.trimmed());
        const auto platform = platform_number(text::trim(*member->platform));
        if (!account || !platform) continue;
        snapshot.members.push_back(PartySessionMember{
            .member = {.account_id = *account, .platform = *platform},
            .online_id =
                std::string{text::trim(member->online_id.value_or(""))},
            .voice_chat = member->voice_chat_activated.value_or(false),
            .custom_data4 = member->custom_data4.value_or(""),
            .device_unique_id = member->device_unique_id.value_or("")});
      }
    if (session->bridges)
      for (auto& bridge : *session->bridges) {
        if (!bridge || !bridge->bridge_id || bridge->bridge_id->empty())
          continue;
        snapshot.bridge = PartySessionBridge{
            .bridge_id = std::string{text::trim(*bridge->bridge_id)},
            .bridge_token = bridge->bridge_token.value_or("")};
        break;
      }
    return snapshot;
  }
  return unexpected(ReadError{bad_reply::InvalidSchema{}});
}

auto PartySessions::update_presence(std::string_view party_id,
                                    std::string_view custom_data3,
                                    std::string_view language)
    -> Expected<void, SendError> {
  if (!path_safe(party_id))
    return unexpected(SendError{bad_request::InvalidMessage{}});
  auto written = ps::write(PresenceBody{.custom_data3 = custom_data3});
  if (!written) return unexpected(SendError{bad_request::InvalidMessage{}});
  return send(update_endpoint,
              std::string{session_manager_url} + "/" + std::string{party_id} +
                  "/members/me",
              SecretBytes{written->bytes()}, language)
      .transform([](const net::http::Response&) {});
}

auto PartySessions::update_member(std::string_view party_id,
                                  std::string_view custom_data4,
                                  std::string_view language)
    -> Expected<void, SendError> {
  if (!path_safe(party_id))
    return unexpected(SendError{bad_request::InvalidMessage{}});
  auto written = ps::write(UpdateBody{.custom_data4 = custom_data4});
  if (!written) return unexpected(SendError{bad_request::InvalidMessage{}});
  return send(update_endpoint,
              std::string{session_manager_url} + "/" + std::string{party_id} +
                  "/members/me",
              SecretBytes{written->bytes()}, language)
      .transform([](const net::http::Response&) {});
}

auto PartySessions::publish_bridge(std::string_view party_id,
                                   const PartySessionBridge& bridge,
                                   std::string_view language)
    -> Expected<BridgePublication, SendError> {
  if (!path_safe(party_id) || bridge.bridge_id.empty())
    return unexpected(SendError{bad_request::InvalidMessage{}});
  BridgeBody body{};
  body.bridges[0] = {.bridge_id = bridge.bridge_id,
                     .bridge_token = bridge.bridge_token};
  auto written = ps::write(body);
  if (!written) return unexpected(SendError{bad_request::InvalidMessage{}});
  auto sent = send(bridge_endpoint,
                   std::string{session_manager_url} + "/" +
                       std::string{party_id} + "/bridges",
                   SecretBytes{written->bytes()}, language);
  if (sent) return BridgePublication::published;
  if (sent.error().cause() == Cause::status &&
      (sent.error().http_status() == 409 || sent.error().http_status() == 412))
    return BridgePublication::taken;
  return unexpected(std::move(sent.error()));
}

auto PartySessions::remove_bridge(std::string_view party_id,
                                  std::string_view bridge_id,
                                  std::string_view language)
    -> Expected<void, SendError> {
  if (!path_safe(party_id) || !path_safe(bridge_id))
    return unexpected(SendError{bad_request::InvalidMessage{}});
  auto sent = send(bridge_removal_endpoint,
                   std::string{session_manager_url} + "/" +
                       std::string{party_id} + "/bridges/" +
                       std::string{bridge_id},
                   SecretBytes{}, language);
  if (sent) return {};
  if (net::HttpStatus{sent.error().http_status()} == net::HttpStatus::not_found)
    return {};
  return unexpected(std::move(sent.error()));
}

auto PartySessions::send_packet(
    std::string_view party_id,
    std::span<const psn::party::PartyMember> recipients,
    const psn::party::SessionMessage& packet, std::string_view language)
    -> Expected<void, SendError> {
  if (!path_safe(party_id) || recipients.empty() ||
      recipients.size() > most_recipients)
    return unexpected(SendError{bad_request::InvalidMessage{}});
  MessageBody body{.channel = party_channel};
  for (const auto& recipient : recipients) {
    const auto platform = platform_name(recipient.platform);
    if (!platform || recipient.account_id == 0)
      return unexpected(SendError{bad_request::InvalidMessage{}});
    body.to.push_back({.account_id = std::to_string(recipient.account_id),
                       .platform = *platform});
  }
  body.payload = std::string{payload_prefix};
  text::base64::append(body.payload, packet.bytes(),
                       text::base64::Alphabet::standard);
  auto written = ps::write(body);
  if (!written) return unexpected(SendError{bad_request::InvalidMessage{}});
  return send(message_endpoint,
              std::string{session_manager_url} + "/" + std::string{party_id} +
                  "/customMessage",
              SecretBytes{written->bytes()}, language)
      .transform([](const net::http::Response&) {});
}

auto PartySessions::leave(std::string_view party_id, std::uint64_t account_id,
                          std::string_view language)
    -> Expected<void, SendError> {
  if (!path_safe(party_id) || account_id == 0)
    return unexpected(SendError{bad_request::InvalidMessage{}});
  auto sent =
      send(leave_endpoint,
           std::string{session_manager_url} + "/" + std::string{party_id} +
               "/members/" + std::to_string(account_id),
           SecretBytes{}, language);
  if (sent) return {};
  if (net::HttpStatus{sent.error().http_status()} == net::HttpStatus::not_found)
    return {};
  return unexpected(std::move(sent.error()));
}

auto PartySessions::packet_of(std::string_view channel,
                              std::string_view payload)
    -> std::optional<psn::party::SessionMessage> {
  if (!channel.empty() && !channel.starts_with(party_channel_prefix))
    return std::nullopt;
  const auto first = payload.find(", ");
  const auto second =
      first == std::string_view::npos ? first : payload.find(", ", first + 2);
  if (second == std::string_view::npos ||
      payload.find(", ", second + 2) != std::string_view::npos)
    return std::nullopt;
  const auto version = payload.substr(0, first);
  const auto type = payload.substr(first + 2, second - first - 2);
  const auto body = payload.substr(second + 2);
  if (!version.starts_with("ver=") || type != "type=binary" ||
      !body.starts_with("body="))
    return std::nullopt;
  std::array<std::byte, psn::party::SessionMessage::header_size +
                            psn::party::SessionMessage::most_data>
      decoded{};
  const auto size = text::base64::decode_into(body.substr(5), decoded,
                                              text::base64::Alphabet::standard);
  if (!size) return std::nullopt;
  auto packet =
      psn::party::SessionMessage::read(std::span{decoded}.first(*size));
  if (!packet) return std::nullopt;
  return std::move(*packet);
}

}  // namespace libchiaking::psn::rest
