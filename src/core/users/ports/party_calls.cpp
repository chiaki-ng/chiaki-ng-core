#include "src/core/users/ports/party_calls.hpp"

#include "src/core/psn/rest/push/push.hpp"
#include "src/core/users/ports/authorised_request.hpp"

#include <optional>
#include <utility>

namespace libchiaking::users {

PartyCalls::PartyCalls(PsUser& user) noexcept : user_(PsUser::Core::of(user)) {}

auto PartyCalls::request() const noexcept -> AuthorisedRequest {
  return AuthorisedRequest{user_};
}

auto PartyCalls::push_server(net::http::Client& http)
    -> Expected<PushServer, Unanswered> {
  std::optional<psn::auth::BearerToken> used;
  auto fqdn = request().asked_of_console_directory<std::string>(
      http, [&](psn::auth::BearerToken token) {
        used.emplace(token.clone());
        return psn::rest::Push{http, std::move(token)}.server_address();
      });
  if (!fqdn) return unexpected(fqdn.error());
  return PushServer{std::move(*used), std::move(fqdn.value())};
}

auto PartyCalls::party_join(net::http::Client& http, std::string_view party_id,
                            std::string_view push_context,
                            std::string_view custom_data4,
                            std::string_view language)
    -> Expected<std::string, Unanswered> {
  return request().asked_of_console_directory<std::string>(
      http, [&](psn::auth::BearerToken token) {
        return psn::rest::PartySessions{http, std::move(token)}.join(
            party_id, push_context, custom_data4, language);
      });
}

auto PartyCalls::party_create(net::http::Client& http,
                              std::string_view push_context,
                              std::string_view custom_data4,
                              std::string_view language)
    -> Expected<psn::rest::CreatedPartySession, Unanswered> {
  return request().asked_of_console_directory<psn::rest::CreatedPartySession>(
      http, [&](psn::auth::BearerToken token) {
        return psn::rest::PartySessions{http, std::move(token)}.create(
            push_context, custom_data4, language);
      });
}

auto PartyCalls::party_read(net::http::Client& http, std::string_view party_id,
                            std::string_view language)
    -> Expected<psn::rest::PartySessionSnapshot, Unanswered> {
  return request().asked_of_console_directory<psn::rest::PartySessionSnapshot>(
      http, [&](psn::auth::BearerToken token) {
        return psn::rest::PartySessions{http, std::move(token)}.read(party_id,
                                                                     language);
      });
}

auto PartyCalls::party_update_presence(net::http::Client& http,
                                       std::string_view party_id,
                                       std::string_view custom_data3,
                                       std::string_view language)
    -> Expected<void, Unanswered> {
  auto sent = request().asked_of_console_directory<bool>(
      http,
      [&](psn::auth::BearerToken token)
          -> Expected<bool, psn::rest::PartySessions::SendError> {
        auto done =
            psn::rest::PartySessions{http, std::move(token)}.update_presence(
                party_id, custom_data3, language);
        if (!done) return unexpected(std::move(done.error()));
        return true;
      });
  if (!sent) return unexpected(sent.error());
  return {};
}

auto PartyCalls::party_update_member(net::http::Client& http,
                                     std::string_view party_id,
                                     std::string_view custom_data4,
                                     std::string_view language)
    -> Expected<void, Unanswered> {
  auto sent = request().asked_of_console_directory<bool>(
      http,
      [&](psn::auth::BearerToken token)
          -> Expected<bool, psn::rest::PartySessions::SendError> {
        auto done =
            psn::rest::PartySessions{http, std::move(token)}.update_member(
                party_id, custom_data4, language);
        if (!done) return unexpected(std::move(done.error()));
        return true;
      });
  if (!sent) return unexpected(sent.error());
  return {};
}

auto PartyCalls::party_publish_bridge(
    net::http::Client& http, std::string_view party_id,
    const psn::rest::PartySessionBridge& bridge, std::string_view language)
    -> Expected<psn::rest::BridgePublication, Unanswered> {
  return request().asked_of_console_directory<psn::rest::BridgePublication>(
      http, [&](psn::auth::BearerToken token) {
        return psn::rest::PartySessions{http, std::move(token)}.publish_bridge(
            party_id, bridge, language);
      });
}

auto PartyCalls::party_send_packet(
    net::http::Client& http, std::string_view party_id,
    std::span<const psn::party::PartyMember> recipients,
    const psn::party::SessionMessage& packet, std::string_view language)
    -> Expected<void, Unanswered> {
  auto sent = request().asked_of_console_directory<bool>(
      http,
      [&](psn::auth::BearerToken token)
          -> Expected<bool, psn::rest::PartySessions::SendError> {
        auto done =
            psn::rest::PartySessions{http, std::move(token)}.send_packet(
                party_id, recipients, packet, language);
        if (!done) return unexpected(std::move(done.error()));
        return true;
      });
  if (!sent) return unexpected(sent.error());
  return {};
}

auto PartyCalls::party_leave(net::http::Client& http, std::string_view party_id,
                             std::string_view language)
    -> Expected<void, Unanswered> {
  const auto account = user_.account_id().value();
  auto sent = request().asked_of_console_directory<bool>(
      http,
      [&](psn::auth::BearerToken token)
          -> Expected<bool, psn::rest::PartySessions::SendError> {
        auto done = psn::rest::PartySessions{http, std::move(token)}.leave(
            party_id, account, language);
        if (!done) return unexpected(std::move(done.error()));
        return true;
      });
  if (!sent) return unexpected(sent.error());
  return {};
}

auto PartyCalls::bridge_base_url(net::http::Client& http)
    -> Expected<std::string, Unanswered> {
  return request().asked_of_console_directory<std::string>(
      http, [&](psn::auth::BearerToken token) {
        return psn::rest::RtcBridge{http, std::move(token)}.base_url();
      });
}

auto PartyCalls::bridge_create(net::http::Client& http, std::string_view base)
    -> Expected<psn::rest::CreatedBridge, Unanswered> {
  return request().asked_of_console_directory<psn::rest::CreatedBridge>(
      http, [&](psn::auth::BearerToken token) {
        return psn::rest::RtcBridge{http, std::move(token)}.create(base);
      });
}

auto PartyCalls::bridge_take_seat(net::http::Client& http,
                                  std::string_view base,
                                  const psn::rest::CreatedBridge& bridge)
    -> Expected<psn::rest::BridgeSeatOffer, Unanswered> {
  return request().asked_of_console_directory<psn::rest::BridgeSeatOffer>(
      http, [&](psn::auth::BearerToken token) {
        return psn::rest::RtcBridge{http, std::move(token)}.take_seat(base,
                                                                      bridge);
      });
}

auto PartyCalls::bridge_renew_offer(net::http::Client& http,
                                    std::string_view base,
                                    const psn::rest::CreatedBridge& bridge,
                                    std::string_view peer_id)
    -> Expected<psn::party::BridgeOffer, Unanswered> {
  return request().asked_of_console_directory<psn::party::BridgeOffer>(
      http, [&](psn::auth::BearerToken token) {
        return psn::rest::RtcBridge{http, std::move(token)}.renew_offer(
            base, bridge, peer_id);
      });
}

auto PartyCalls::bridge_answer(net::http::Client& http, std::string_view base,
                               const psn::rest::CreatedBridge& bridge,
                               std::string_view peer_id, std::string_view sdp)
    -> Expected<void, Unanswered> {
  auto sent = request().asked_of_console_directory<bool>(
      http,
      [&](psn::auth::BearerToken token)
          -> Expected<bool, psn::rest::RtcBridge::SendError> {
        auto done = psn::rest::RtcBridge{http, std::move(token)}.answer(
            base, bridge, peer_id, sdp);
        if (!done) return unexpected(std::move(done.error()));
        return true;
      });
  if (!sent) return unexpected(sent.error());
  return {};
}

auto PartyCalls::bridge_leave_seat(net::http::Client& http,
                                   std::string_view base,
                                   const psn::rest::CreatedBridge& bridge,
                                   std::string_view peer_id)
    -> Expected<void, Unanswered> {
  auto sent = request().asked_of_console_directory<bool>(
      http,
      [&](psn::auth::BearerToken token)
          -> Expected<bool, psn::rest::RtcBridge::SendError> {
        auto done = psn::rest::RtcBridge{http, std::move(token)}.leave_seat(
            base, bridge, peer_id);
        if (!done) return unexpected(std::move(done.error()));
        return true;
      });
  if (!sent) return unexpected(sent.error());
  return {};
}

}  // namespace libchiaking::users
