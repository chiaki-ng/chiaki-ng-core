#include "src/core/users/ports/party_calls.hpp"

#include "src/core/users/ports/authorised_request.hpp"

#include <utility>

namespace libchiaking::users {

PartyCalls::PartyCalls(PsUser& user) noexcept
    : user_(PsUser::Core::of(user)), owner_(user) {}

auto PartyCalls::request() const noexcept -> AuthorisedRequest {
  return AuthorisedRequest{user_};
}

auto PartyCalls::party_join(net::http::Client& http, std::string_view party_id,
                            std::string_view push_context,
                            std::string_view custom_data4,
                            std::string_view language)
    -> Expected<std::string, Unanswered> {
  return request().asked_of_console_directory<std::string>(
      http,
      [&](psn::auth::BearerToken token) {
        return psn::rest::PartySessions{http, std::move(token)}.join(
            party_id, push_context, custom_data4, language);
      },
      AuthorisedRequest::TokenRefusal::unauthorised_only);
}

auto PartyCalls::party_create(net::http::Client& http,
                              std::string_view push_context,
                              std::string_view custom_data4,
                              std::string_view language)
    -> Expected<psn::rest::CreatedPartySession, Unanswered> {
  return request().asked_of_console_directory<psn::rest::CreatedPartySession>(
      http,
      [&](psn::auth::BearerToken token) {
        return psn::rest::PartySessions{http, std::move(token)}.create(
            push_context, custom_data4, language);
      },
      AuthorisedRequest::TokenRefusal::unauthorised_only);
}

auto PartyCalls::party_read(net::http::Client& http, std::string_view party_id,
                            std::string_view language)
    -> Expected<psn::rest::PartySessionSnapshot, Unanswered> {
  return request().asked_of_console_directory<psn::rest::PartySessionSnapshot>(
      http,
      [&](psn::auth::BearerToken token) {
        return psn::rest::PartySessions{http, std::move(token)}.read(party_id,
                                                                     language);
      },
      AuthorisedRequest::TokenRefusal::unauthorised_only);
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
      },
      AuthorisedRequest::TokenRefusal::unauthorised_only);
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
      },
      AuthorisedRequest::TokenRefusal::unauthorised_only);
  if (!sent) return unexpected(sent.error());
  return {};
}

auto PartyCalls::party_publish_bridge(
    net::http::Client& http, std::string_view party_id,
    const psn::rest::PartySessionBridge& bridge, std::string_view language)
    -> Expected<psn::rest::BridgePublication, Unanswered> {
  return request().asked_of_console_directory<psn::rest::BridgePublication>(
      http,
      [&](psn::auth::BearerToken token) {
        return psn::rest::PartySessions{http, std::move(token)}.publish_bridge(
            party_id, bridge, language);
      },
      AuthorisedRequest::TokenRefusal::unauthorised_only);
}

auto PartyCalls::party_remove_bridge(net::http::Client& http,
                                     std::string_view party_id,
                                     std::string_view bridge_id,
                                     std::string_view language)
    -> Expected<void, Unanswered> {
  auto sent = request().asked_of_console_directory<bool>(
      http,
      [&](psn::auth::BearerToken token)
          -> Expected<bool, psn::rest::PartySessions::SendError> {
        auto done =
            psn::rest::PartySessions{http, std::move(token)}.remove_bridge(
                party_id, bridge_id, language);
        if (!done) return unexpected(std::move(done.error()));
        return true;
      },
      AuthorisedRequest::TokenRefusal::unauthorised_only);
  if (!sent) return unexpected(sent.error());
  return {};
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
      },
      AuthorisedRequest::TokenRefusal::unauthorised_only);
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
      },
      AuthorisedRequest::TokenRefusal::unauthorised_only);
  if (!sent) return unexpected(sent.error());
  return {};
}

auto PartyCalls::bridge_base_url(net::http::Client& http)
    -> Expected<std::string, Unanswered> {
  return request().asked_of_console_directory<std::string>(
      http,
      [&](psn::auth::BearerToken token) {
        return psn::rest::RtcBridge{http, std::move(token)}.base_url();
      },
      AuthorisedRequest::TokenRefusal::unauthorised_only);
}

auto PartyCalls::bridge_create(net::http::Client& http, std::string_view base)
    -> Expected<psn::rest::CreatedBridge, Unanswered> {
  return request().asked_of_console_directory<psn::rest::CreatedBridge>(
      http,
      [&](psn::auth::BearerToken token) {
        return psn::rest::RtcBridge{http, std::move(token)}.create(base);
      },
      AuthorisedRequest::TokenRefusal::unauthorised_only);
}

auto PartyCalls::bridge_take_seat(net::http::Client& http,
                                  std::string_view base,
                                  const psn::rest::CreatedBridge& bridge)
    -> Expected<psn::rest::BridgeSeatOffer, Unanswered> {
  return request().asked_of_console_directory<psn::rest::BridgeSeatOffer>(
      http,
      [&](psn::auth::BearerToken token) {
        return psn::rest::RtcBridge{http, std::move(token)}.take_seat(base,
                                                                      bridge);
      },
      AuthorisedRequest::TokenRefusal::unauthorised_only);
}

auto PartyCalls::bridge_renew_offer(net::http::Client& http,
                                    std::string_view base,
                                    const psn::rest::CreatedBridge& bridge,
                                    std::string_view peer_id)
    -> Expected<psn::party::BridgeOffer, Unanswered> {
  return request().asked_of_console_directory<psn::party::BridgeOffer>(
      http,
      [&](psn::auth::BearerToken token) {
        return psn::rest::RtcBridge{http, std::move(token)}.renew_offer(
            base, bridge, peer_id);
      },
      AuthorisedRequest::TokenRefusal::unauthorised_only);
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
      },
      AuthorisedRequest::TokenRefusal::unauthorised_only);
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
      },
      AuthorisedRequest::TokenRefusal::unauthorised_only);
  if (!sent) return unexpected(sent.error());
  return {};
}

auto PartyCalls::listen_for_pushes(platform::WebSocketProvider& websocket,
                                   PushChannel::Listener& listener)
    -> Expected<PushChannel::Subscription, PushChannel::Refusal> {
  return PushChannel::subscribe(owner_, websocket, listener);
}

}  // namespace libchiaking::users
