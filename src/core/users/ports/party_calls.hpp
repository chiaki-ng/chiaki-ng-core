/// @file
/// @brief Declares PartyCalls, the party context's port onto a user's
/// authorised calls to PS.
#pragma once

#include "src/core/net/transport/http/client.hpp"
#include "src/core/psn/auth/credentials.hpp"
#include "src/core/psn/party/bridge_control.hpp"
#include "src/core/psn/party/session_message.hpp"
#include "src/core/psn/rest/rtc_bridge/rtc_bridge.hpp"
#include "src/core/psn/rest/session_manager/party_sessions.hpp"

#include <libchiaking/detail/users/ps_user.hpp>

#include <span>
#include <string>
#include <string_view>

namespace libchiaking::users {

class AuthorisedRequest;

/// @brief What the party context may ask PS on a user's behalf: joining,
/// reading, updating and leaving a party, messaging its members, the voice
/// bridge's seats, and the push server its events arrive through.
///
/// Every call is signed with the app token, restored first and renewed once
/// if PS refuses it. A user that is off PSN is answered at once and nothing is
/// sent.
///
/// The object is a short-lived view: it only refers to the user's core, holds
/// no state of its own, and is made afresh wherever a call is needed. It must
/// not outlive the PsUser it was made for. Every call blocks the calling
/// thread for its requests, each bounded by the HTTP client's timeouts and its
/// stop token; calls may be made from several threads at once, the user's core
/// providing the locking.
class PartyCalls {
 public:
  /// @brief Views a user handed out by SignedInUsers.
  ///
  /// @param user The user; must outlive this object.
  explicit PartyCalls(PsUser& user) noexcept;

  /// @brief The push server a mobile client's push channel opens on, with
  /// the token that opens it.
  struct PushServer {
    /// @brief The app token the channel is opened with.
    psn::auth::BearerToken token;
    /// @brief The server's host name.
    std::string fqdn;
  };

  /// @brief Finds the PSN push server for the user's push channel opened as
  /// a mobile client, with the app token that opens it.
  ///
  /// @param http The client the request is sent through; its stop token
  ///     cancels it.
  /// @return The token and the server's host name.
  /// @retval Unanswered::Reason::signed_out The user is off PSN.
  /// @retval Unanswered::Reason::store_access_lapsed PS refused the app
  ///     token after renewal.
  /// @retval Unanswered::Reason Any failure of the renewal or the request.
  [[nodiscard]] auto push_server(net::http::Client& http)
      -> Expected<PushServer, Unanswered>;
  /// @brief Joins a party with voice chat on.
  ///
  /// @param http The client the requests are sent through; its stop token
  ///     cancels them.
  /// @param party_id The party.
  /// @param push_context The push context id the party's events go to.
  /// @param custom_data4 The user's encoded party properties.
  /// @param language The locale to send.
  /// @return The platform PSN recorded for the user, empty when the reply
  ///     names none.
  /// @retval Unanswered::Reason::signed_out The user is off PSN.
  /// @retval Unanswered::Reason Any failure of the renewal or the request.
  [[nodiscard]] auto party_join(net::http::Client& http,
                                std::string_view party_id,
                                std::string_view push_context,
                                std::string_view custom_data4,
                                std::string_view language)
      -> Expected<std::string, Unanswered>;
  /// @brief Starts a new invite-only party with the user as its first
  /// member, voice chat on.
  ///
  /// @param http The client the requests are sent through; its stop token
  ///     cancels them.
  /// @param push_context The push context id the party's events go to.
  /// @param custom_data4 The user's encoded party properties.
  /// @param language The locale to send; it also picks the party's
  ///     profanity filter.
  /// @return The new party.
  /// @retval Unanswered The failures party_join() lists.
  [[nodiscard]] auto party_create(net::http::Client& http,
                                  std::string_view push_context,
                                  std::string_view custom_data4,
                                  std::string_view language)
      -> Expected<psn::rest::CreatedPartySession, Unanswered>;
  /// @brief Reads a party's members and bridge.
  ///
  /// @param http The client the requests are sent through.
  /// @param party_id The party.
  /// @param language The locale to send.
  /// @return The party.
  /// @retval Unanswered The failures party_join() lists.
  [[nodiscard]] auto party_read(net::http::Client& http,
                                std::string_view party_id,
                                std::string_view language)
      -> Expected<psn::rest::PartySessionSnapshot, Unanswered>;
  /// @brief Writes the user's party `customData3`.
  ///
  /// @param http The client the requests are sent through.
  /// @param party_id The party.
  /// @param custom_data3 The encoded value.
  /// @param language The locale to send.
  /// @return Nothing once PSN stored it.
  /// @retval Unanswered The failures party_join() lists.
  [[nodiscard]] auto party_update_presence(net::http::Client& http,
                                           std::string_view party_id,
                                           std::string_view custom_data3,
                                           std::string_view language)
      -> Expected<void, Unanswered>;
  /// @brief Replaces the user's party properties.
  ///
  /// @param http The client the requests are sent through.
  /// @param party_id The party.
  /// @param custom_data4 The user's encoded party properties.
  /// @param language The locale to send.
  /// @return Nothing once PSN stored them.
  /// @retval Unanswered The failures party_join() lists.
  [[nodiscard]] auto party_update_member(net::http::Client& http,
                                         std::string_view party_id,
                                         std::string_view custom_data4,
                                         std::string_view language)
      -> Expected<void, Unanswered>;
  /// @brief Publishes a bridge as a party's.
  ///
  /// @param http The client the requests are sent through.
  /// @param party_id The party.
  /// @param bridge The bridge.
  /// @param language The locale to send.
  /// @return Whether it was published or another member's won.
  /// @retval Unanswered The failures party_join() lists.
  [[nodiscard]] auto party_publish_bridge(
      net::http::Client& http, std::string_view party_id,
      const psn::rest::PartySessionBridge& bridge, std::string_view language)
      -> Expected<psn::rest::BridgePublication, Unanswered>;
  /// @brief Sends party members a party core packet.
  ///
  /// @param http The client the requests are sent through.
  /// @param party_id The party.
  /// @param recipients The members to send it to.
  /// @param packet The packet.
  /// @param language The locale to send.
  /// @return Nothing once PSN accepted it.
  /// @retval Unanswered The failures party_join() lists.
  [[nodiscard]] auto party_send_packet(
      net::http::Client& http, std::string_view party_id,
      std::span<const psn::party::PartyMember> recipients,
      const psn::party::SessionMessage& packet, std::string_view language)
      -> Expected<void, Unanswered>;
  /// @brief Leaves a party.
  ///
  /// @param http The client the requests are sent through.
  /// @param party_id The party.
  /// @param language The locale to send.
  /// @return Nothing once the user is out of the party.
  /// @retval Unanswered The failures party_join() lists.
  [[nodiscard]] auto party_leave(net::http::Client& http,
                                 std::string_view party_id,
                                 std::string_view language)
      -> Expected<void, Unanswered>;
  /// @brief Finds the voice bridge service.
  ///
  /// @param http The client the requests are sent through.
  /// @return Its base URL.
  /// @retval Unanswered The failures party_join() lists.
  [[nodiscard]] auto bridge_base_url(net::http::Client& http)
      -> Expected<std::string, Unanswered>;
  /// @brief Creates a voice bridge.
  ///
  /// @param http The client the requests are sent through.
  /// @param base The base URL from bridge_base_url().
  /// @return The bridge.
  /// @retval Unanswered The failures party_join() lists.
  [[nodiscard]] auto bridge_create(net::http::Client& http,
                                   std::string_view base)
      -> Expected<psn::rest::CreatedBridge, Unanswered>;
  /// @brief Takes a seat on a voice bridge.
  ///
  /// @param http The client the requests are sent through.
  /// @param base The base URL.
  /// @param bridge The bridge.
  /// @return The seat and the bridge's offer.
  /// @retval Unanswered The failures party_join() lists.
  [[nodiscard]] auto bridge_take_seat(net::http::Client& http,
                                      std::string_view base,
                                      const psn::rest::CreatedBridge& bridge)
      -> Expected<psn::rest::BridgeSeatOffer, Unanswered>;
  /// @brief Asks a voice bridge for a fresh offer for a seat.
  ///
  /// @param http The client the requests are sent through.
  /// @param base The base URL.
  /// @param bridge The bridge.
  /// @param peer_id The seat.
  /// @return The offer.
  /// @retval Unanswered The failures party_join() lists.
  [[nodiscard]] auto bridge_renew_offer(net::http::Client& http,
                                        std::string_view base,
                                        const psn::rest::CreatedBridge& bridge,
                                        std::string_view peer_id)
      -> Expected<psn::party::BridgeOffer, Unanswered>;
  /// @brief Answers a voice bridge seat's offer.
  ///
  /// @param http The client the requests are sent through.
  /// @param base The base URL.
  /// @param bridge The bridge.
  /// @param peer_id The seat.
  /// @param sdp The answer.
  /// @return Nothing once the bridge took it.
  /// @retval Unanswered The failures party_join() lists.
  [[nodiscard]] auto bridge_answer(net::http::Client& http,
                                   std::string_view base,
                                   const psn::rest::CreatedBridge& bridge,
                                   std::string_view peer_id,
                                   std::string_view sdp)
      -> Expected<void, Unanswered>;
  /// @brief Gives a voice bridge seat back.
  ///
  /// @param http The client the requests are sent through.
  /// @param base The base URL.
  /// @param bridge The bridge.
  /// @param peer_id The seat.
  /// @return Nothing once the seat is gone.
  /// @retval Unanswered The failures party_join() lists.
  [[nodiscard]] auto bridge_leave_seat(net::http::Client& http,
                                       std::string_view base,
                                       const psn::rest::CreatedBridge& bridge,
                                       std::string_view peer_id)
      -> Expected<void, Unanswered>;

 private:
  /// @brief Opens the shared request helpers on this user.
  ///
  /// @return A view of the same user.
  auto request() const noexcept -> AuthorisedRequest;

  /// @brief The user the calls are made for.
  PsUser::Core& user_;
};

}  // namespace libchiaking::users
