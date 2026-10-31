/// @file
/// @brief Declares PartySessions, the session manager v2 requests a member
/// makes to be part of a party's voice chat.
#pragma once

#include <libchiaking/detail/expected.hpp>
#include "src/core/net/transport/http/client.hpp"
#include "src/core/psn/auth/credentials.hpp"
#include "src/core/psn/party/session_message.hpp"
#include "src/core/psn/rest/error.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace libchiaking::psn::rest {

/// @brief How publishing a bridge on a party ended.
enum class BridgePublication : std::uint8_t {
  /// @brief The bridge is now the party's.
  published,
  /// @brief Another member published one first; this one is not used.
  taken,
};

/// @brief One member of a party, as the party read reports it. Plain data.
struct PartySessionMember {
  /// @brief The member.
  psn::party::PartyMember member;
  /// @brief The member's online id; empty when the reply named none.
  std::string online_id;
  /// @brief Whether the member's voice chat is on.
  bool voice_chat{};
  /// @brief The member's `customData4`, still encoded; empty when unset.
  std::string custom_data4;
  /// @brief The device the member joined from, as the party names it.
  std::string device_unique_id;
};

/// @brief A party's bridge as the party read reports it. Plain data.
struct PartySessionBridge {
  /// @brief The bridge's id.
  std::string bridge_id;
  /// @brief The token that lets members take seats on it.
  std::string bridge_token;
};

/// @brief A party the user just started, with the user as its only member.
/// Plain data.
struct CreatedPartySession {
  /// @brief The new party's session id.
  std::string party_id;
};

/// @brief A party as one read reports it. Plain data.
struct PartySessionSnapshot {
  /// @brief The party's members, the user among them.
  std::vector<PartySessionMember> members;
  /// @brief The party's bridge, when it has one.
  std::optional<PartySessionBridge> bridge;
};

/// @brief Joins, reads and leaves a party and messages its members, signed
/// with the app token.
///
/// Holds a reference to the HTTP client, which must outlive it, and the token.
/// Each call blocks for one round trip. Not for concurrent use.
class PartySessions {
 public:
  /// @brief The failure of the calls that send a change and read nothing
  /// back.
  using SendError = Error<bad_request::InvalidMessage>;
  /// @brief The failure of read().
  using ReadError = Error<bad_request::InvalidMessage, bad_reply::InvalidJson,
                          bad_reply::InvalidSchema>;
  /// @brief The failure of create().
  using CreateError = Error<bad_request::InvalidMessage, bad_reply::InvalidJson,
                            bad_reply::InvalidSchema>;
  /// @brief The most recipients one custom message names.
  static constexpr std::size_t most_recipients = 16;

  /// @brief Prepares the requests.
  ///
  /// @param client The client the requests go through.
  /// @param token The app token.
  PartySessions(net::http::Client& client, auth::BearerToken token) noexcept;

  /// @brief Joins a party with voice chat on.
  ///
  /// POST `<session manager>/v2/partySessions/<party>/members` with
  /// `{"members":[{"accountId":"me","platform":"me","voiceChatActivated":true,
  /// "pushContexts":[{"contextId"}],"customData4"}]}`.
  ///
  /// @param party_id The party.
  /// @param push_context The push context id the party's events are sent
  ///     to, a UUID the caller generated.
  /// @param custom_data4 The member properties, already encoded.
  /// @param language The locale to send.
  /// @return The platform PSN recorded for the user, empty when the reply
  ///     names none.
  /// @retval bad_request::InvalidMessage The party id is not path safe or
  ///     the body could not be written.
  /// @retval Error A transport failure or an error status.
  [[nodiscard]] auto join(std::string_view party_id,
                          std::string_view push_context,
                          std::string_view custom_data4,
                          std::string_view language)
      -> Expected<std::string, SendError>;

  /// @brief Starts a new invite-only party with the user as its first member,
  /// voice chat on.
  ///
  /// POST `<session manager>/v2/partySessions` with
  /// `{"v2PartySessions":[{"joinableUserType":"INVITE_ONLY","maxMembers":16,
  /// "members":[{"accountId":"me","customData4","platform":"me",
  /// "pushContexts":[{"contextId"}],"voiceChatActivated":true}],
  /// "sessionName":"","sessionType":"ROOM","visibilityType":"INVITE_ONLY"}]}`
  /// and `X-PSN-SESSION-MANAGER-SET-PROFANITY-FILTER-LANGUAGE-CODE` naming the
  /// language. A reply that arrives after the client's stop token fired is
  /// still returned, so a party created during a stop can be left.
  ///
  /// @param push_context The push context id the party's events are sent
  ///     to, a UUID the caller generated.
  /// @param custom_data4 The member properties, already encoded.
  /// @param language The locale to send, which also picks the party's
  ///     profanity filter.
  /// @return The new party.
  /// @retval bad_request::InvalidMessage No push context, or the body could
  ///     not be written.
  /// @retval bad_reply::InvalidSchema The reply names no usable party
  ///     id; its status and length are logged.
  /// @retval Error A transport failure or an error status.
  [[nodiscard]] auto create(std::string_view push_context,
                            std::string_view custom_data4,
                            std::string_view language)
      -> Expected<CreatedPartySession, CreateError>;

  /// @brief Reads a party's members and bridge.
  ///
  /// GET `<session manager>/v2/partySessions?view=v3` with
  /// `X-PSN-SESSION-MANAGER-SESSION-IDS` naming the party; the reply lists
  /// it in `v2PartySessions` with its members. When that lists no bridge, a
  /// second read with `view=v2` supplies it.
  ///
  /// @param party_id The party.
  /// @param language The locale to send.
  /// @return The party.
  /// @retval bad_request::InvalidMessage The party id is not path safe.
  /// @retval bad_reply::InvalidSchema The reply names no such party.
  /// @retval Error A transport failure, an error status or an unreadable
  ///     reply.
  [[nodiscard]] auto read(std::string_view party_id, std::string_view language)
      -> Expected<PartySessionSnapshot, ReadError>;

  /// @brief Writes the user's `customData3`: the party it is in and the
  /// user, as `<party id>\n<account id, 21 digits>\n` in base64.
  ///
  /// PATCH `<session manager>/v2/partySessions/<party>/members/me` with
  /// `{"customData3"}`.
  ///
  /// @param party_id The party.
  /// @param custom_data3 The value, already encoded.
  /// @param language The locale to send.
  /// @return Nothing once PSN stored it.
  /// @retval bad_request::InvalidMessage The party id is not path safe, or
  ///     the body could not be written.
  /// @retval Error A transport failure or an error status.
  [[nodiscard]] auto update_presence(std::string_view party_id,
                                     std::string_view custom_data3,
                                     std::string_view language)
      -> Expected<void, SendError>;

  /// @brief Replaces the user's member properties.
  ///
  /// PATCH `<session manager>/v2/partySessions/<party>/members/me` with
  /// `{"customData4"}`.
  ///
  /// @param party_id The party.
  /// @param custom_data4 The member properties, already encoded.
  /// @param language The locale to send.
  /// @return Nothing once PSN stored them.
  /// @retval bad_request::InvalidMessage The party id is not path safe, or
  ///     the body could not be written.
  /// @retval Error A transport failure or an error status.
  [[nodiscard]] auto update_member(std::string_view party_id,
                                   std::string_view custom_data4,
                                   std::string_view language)
      -> Expected<void, SendError>;

  /// @brief Publishes a bridge as the party's.
  ///
  /// POST `<session manager>/v2/partySessions/<party>/bridges` with
  /// `{"bridges":[{"bridgeId","bridgeToken"}]}`.
  ///
  /// @param party_id The party.
  /// @param bridge The bridge.
  /// @param language The locale to send.
  /// @return BridgePublication::taken on 409 or 412, when another member's
  ///     bridge won.
  /// @retval bad_request::InvalidMessage The party id is not path safe, the
  ///     bridge has no id, or the body could not be written.
  /// @retval Error A transport failure or another error status.
  [[nodiscard]] auto publish_bridge(std::string_view party_id,
                                    const PartySessionBridge& bridge,
                                    std::string_view language)
      -> Expected<BridgePublication, SendError>;

  /// @brief Takes a bridge off the party, as when it is gone or its last
  /// seat is given back.
  ///
  /// DELETE `<session manager>/v2/partySessions/<party>/bridges/<bridge>`.
  /// Only a member may send it, so it goes before the leave.
  ///
  /// @param party_id The party.
  /// @param bridge_id The bridge.
  /// @param language The locale to send.
  /// @return Nothing once the party no longer lists the bridge, or it never
  ///     did (404).
  /// @retval bad_request::InvalidMessage The party id or the bridge id is
  ///     not path safe.
  /// @retval Error A transport failure or another error status.
  [[nodiscard]] auto remove_bridge(std::string_view party_id,
                                   std::string_view bridge_id,
                                   std::string_view language)
      -> Expected<void, SendError>;

  /// @brief Sends members a party core packet.
  ///
  /// POST `<session manager>/v2/partySessions/<party>/customMessage` with
  /// `{"channel":"miranda:12","payload":"ver=1.0, type=binary, body=<b64>",
  /// "to":[{"accountId","platform"}],"withoutSequenceNumber":true}`.
  ///
  /// @param party_id The party.
  /// @param recipients The members to send it to; 1 to most_recipients.
  /// @param packet The packet.
  /// @param language The locale to send.
  /// @return Nothing once PSN accepted it.
  /// @retval bad_request::InvalidMessage The party id is not path safe, no
  ///     recipients, too many, one on an unknown platform, or the body could
  ///     not be written.
  /// @retval Error A transport failure or an error status.
  [[nodiscard]] auto send_packet(
      std::string_view party_id,
      std::span<const psn::party::PartyMember> recipients,
      const psn::party::SessionMessage& packet, std::string_view language)
      -> Expected<void, SendError>;

  /// @brief Leaves a party.
  ///
  /// DELETE `<session manager>/v2/partySessions/<party>/members/<account>`.
  ///
  /// @param party_id The party.
  /// @param account_id The user's account id.
  /// @param language The locale to send.
  /// @return Nothing once PSN removed the user, or the user was not there.
  /// @retval bad_request::InvalidMessage The party id is not path safe, or
  ///     the account id is zero.
  /// @retval Error A transport failure or another error status.
  [[nodiscard]] auto leave(std::string_view party_id, std::uint64_t account_id,
                           std::string_view language)
      -> Expected<void, SendError>;

  /// @brief Reads a party core packet from a custom message's payload.
  ///
  /// @param channel The message's `channel`, or empty when it named none.
  /// @param payload The message's `payload`.
  /// @return The packet, or nothing when the channel is named and not the
  ///     party core's, the payload is not `ver=..., type=binary, body=<b64>`,
  ///     or the packet does not parse.
  [[nodiscard]] static auto packet_of(std::string_view channel,
                                      std::string_view payload)
      -> std::optional<psn::party::SessionMessage>;

  /// @brief Names a platform as the session manager spells it.
  ///
  /// @param platform A party core platform number.
  /// @return `PS5`, `PS4` or `MOBILE_APP`, or nothing for another number.
  [[nodiscard]] static auto platform_name(std::int32_t platform) noexcept
      -> std::optional<std::string_view>;

  /// @brief Reads a platform the session manager spells.
  ///
  /// @param name A platform name such as `PS5`.
  /// @return The party core number, or nothing for an unknown name.
  [[nodiscard]] static auto platform_number(std::string_view name) noexcept
      -> std::optional<std::int32_t>;

 private:
  /// @brief The session manager.
  static constexpr std::string_view session_manager_url =
      "https://m.np.playstation.com/api/sessionManager/v2/partySessions";
  /// @brief The content type of a body.
  static constexpr std::string_view content_type =
      "application/json; charset=utf-8";
  /// @brief The party core's message channel.
  static constexpr std::string_view party_channel = "miranda:12";
  /// @brief The namespace every party core channel starts with.
  static constexpr std::string_view party_channel_prefix = "miranda:";
  /// @brief What a binary payload starts with, up to its base64 body.
  static constexpr std::string_view payload_prefix =
      "ver=1.0, type=binary, body=";
  /// @brief The most members a started party takes.
  static constexpr int most_members = 16;
  /// @brief Who may join a started party, and who sees it.
  static constexpr std::string_view invite_only = "INVITE_ONLY";

  /// @brief The party creation.
  static constexpr net::http::Endpoint create_endpoint{
      .label = "psn.session_manager.party_create",
      .method = net::http::Method::post,
      .keep_reply_after_stop = true,
  };

  /// @brief The join.
  static constexpr net::http::Endpoint join_endpoint{
      .label = "psn.session_manager.party_join",
      .method = net::http::Method::post,
  };
  /// @brief The party read.
  static constexpr net::http::Endpoint read_endpoint{
      .label = "psn.session_manager.party_read",
      .log_query = true,
  };
  /// @brief The member update.
  static constexpr net::http::Endpoint update_endpoint{
      .label = "psn.session_manager.party_member_update",
      .method = net::http::Method::patch,
  };
  /// @brief The bridge publication.
  static constexpr net::http::Endpoint bridge_endpoint{
      .label = "psn.session_manager.party_bridge",
      .method = net::http::Method::post,
  };
  /// @brief The bridge removal.
  static constexpr net::http::Endpoint bridge_removal_endpoint{
      .label = "psn.session_manager.party_bridge_removal",
      .method = net::http::Method::delete_,
  };
  /// @brief The custom message.
  static constexpr net::http::Endpoint message_endpoint{
      .label = "psn.session_manager.party_custom_message",
      .method = net::http::Method::post,
  };
  /// @brief The leave.
  static constexpr net::http::Endpoint leave_endpoint{
      .label = "psn.session_manager.party_leave",
      .method = net::http::Method::delete_,
  };

  /// @brief The party creation body.
  struct CreateBody;
  /// @brief The party creation reply.
  struct CreateReply;
  /// @brief The join body.
  struct JoinBody;
  /// @brief The member update body.
  struct UpdateBody;
  /// @brief The customData3 update body.
  struct PresenceBody;
  /// @brief The bridge publication body.
  struct BridgeBody;
  /// @brief The custom message body.
  struct MessageBody;
  /// @brief The party read reply.
  struct ReadReply;
  /// @brief The join reply.
  struct JoinReply;

  /// @brief Sends a body and accepts only a 2xx reply.
  ///
  /// @param endpoint The request's endpoint.
  /// @param url The URL.
  /// @param body The JSON body; empty for none.
  /// @param language The locale to send.
  /// @return The reply.
  /// @retval Error A transport failure or an error status.
  [[nodiscard]] auto send(const net::http::Endpoint& endpoint, std::string url,
                          SecretBytes body, std::string_view language)
      -> Expected<net::http::Response, SendError>;

  /// @brief Reads the party in one view.
  ///
  /// @param party_id The party.
  /// @param language The locale to send.
  /// @param view The view; `v3` lists the members, `v2` the bridges.
  /// @return The party as that view reports it.
  /// @retval bad_request::InvalidMessage The party id is not path safe.
  /// @retval bad_reply::InvalidSchema The reply names no such party.
  /// @retval Error A transport failure, an error status or an unreadable
  ///     reply.
  [[nodiscard]] auto read_view(std::string_view party_id,
                               std::string_view language, std::string_view view)
      -> Expected<PartySessionSnapshot, ReadError>;

  /// @brief Whether text can stand in a URL path segment unescaped.
  ///
  /// @param text The text.
  /// @return True for 1 to 64 letters, digits, `-` and `_`.
  [[nodiscard]] static auto path_safe(std::string_view text) noexcept -> bool;

  /// @brief The client the requests go through.
  net::http::Client& client_;
  /// @brief The app token.
  auth::BearerToken token_;
};

}  // namespace libchiaking::psn::rest
