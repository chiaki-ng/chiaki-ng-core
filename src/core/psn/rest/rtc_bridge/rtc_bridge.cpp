#include "src/core/psn/rest/rtc_bridge/rtc_bridge.hpp"

#include "src/core/net/transport/http/url.hpp"
#include "src/core/utils/json/ps_reply.hpp"
#include "src/core/utils/text/ascii.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace libchiaking::psn::rest {

namespace ps = json::ps;

struct RtcBridge::BaseUrls {
  ps::Tolerant<std::string> url;
};

struct RtcBridge::Created {
  struct Bridge {
    using keys = ps::CamelCaseKeys;
    ps::Tolerant<std::string> bridge_id;
    ps::Tolerant<std::string> bridge_token;
  };
  ps::Tolerant<Bridge> bridge;
};

struct RtcBridge::Offer {
  struct Line {
    using keys = ps::CamelCaseKeys;
    ps::Tolerant<std::string> mid;
    ps::Tolerant<std::string> peer_id;
  };
  ps::Tolerant<std::string> sdp;
  ps::Tolerant<std::vector<ps::Tolerant<Line>>> mids;
};

struct RtcBridge::Seat {
  struct Peer {
    using keys = ps::CamelCaseKeys;
    ps::Tolerant<std::string> peer_id;
    ps::Tolerant<Offer> offer;
  };
  ps::Tolerant<Peer> peer;
};

struct RtcBridge::Renewed {
  ps::Tolerant<Offer> offer;
};

struct RtcBridge::AnswerBody {
  struct Answer {
    std::string_view sdp;
  };
  Answer answer;
};

RtcBridge::RtcBridge(net::http::Client& client,
                     auth::BearerToken token) noexcept
    : client_(client), token_(std::move(token)) {}

auto RtcBridge::path_safe(std::string_view text) noexcept -> bool {
  return !text.empty() && text.size() <= 128 &&
         std::ranges::all_of(text, [](char c) {
           return text::ascii_alnum(c) || c == '-' || c == '_' || c == '.';
         });
}

auto RtcBridge::send(const net::http::Endpoint& endpoint, std::string url,
                     std::string_view bridge_token, SecretBytes body)
    -> Expected<net::http::Response, ExchangeError> {
  net::http::Request request{endpoint, net::http::Query{std::move(url)}};
  request.authorize(token_)
      .header("Accept", "application/json")
      .header("charsets", "UTF-8")
      .header("X-PSN-RTC-TITLE-ID", title_id);
  if (!bridge_token.empty())
    request.header("X-PSN-BRIDGE-TOKEN", SecretString{bridge_token});
  if (!body.empty()) request.body(content_type, std::move(body));
  return ExchangeError::checked(client_.send(std::move(request)),
                                token_.view());
}

auto RtcBridge::base_url() -> Expected<std::string, BaseUrlError> {
  net::http::Request request{base_url_endpoint,
                             net::http::Query{std::string{base_urls}}};
  request.authorize(token_).header("Accept", "application/json");
  auto reply = BaseUrlError::checked_reply<BaseUrls>(
      client_.send(std::move(request)), token_.view());
  if (!reply) return unexpected(std::move(reply.error()));
  if (!reply->url) return unexpected(BaseUrlError{bad_reply::InvalidSchema{}});
  std::string url{text::trim(*reply->url)};
  if (!url.starts_with("https://"))
    return unexpected(BaseUrlError{bad_reply::InvalidUrl{}});
  while (url.ends_with('/')) url.pop_back();
  return url;
}

auto RtcBridge::create(std::string_view base)
    -> Expected<CreatedBridge, CreateError> {
  auto sent = send(create_endpoint, std::string{base} + "/v1/bridges", {},
                   SecretBytes{std::string_view{"{}"}});
  if (!sent) return unexpected(CreateError{sent.error()});
  auto reply = CreateError::reply_of<Created>(*sent);
  if (!reply) return unexpected(std::move(reply.error()));
  if (!reply->bridge || !reply->bridge->bridge_id ||
      !reply->bridge->bridge_token ||
      !path_safe(text::trim(*reply->bridge->bridge_id)))
    return unexpected(CreateError{bad_reply::InvalidSchema{}});
  return CreatedBridge{
      .bridge_id = std::string{text::trim(*reply->bridge->bridge_id)},
      .bridge_token = *reply->bridge->bridge_token};
}

auto RtcBridge::take_seat(std::string_view base, const CreatedBridge& bridge)
    -> Expected<BridgeSeatOffer, OfferError> {
  if (!path_safe(bridge.bridge_id))
    return unexpected(OfferError{bad_request::InvalidMessage{}});
  net::http::Query url{std::string{base} + "/v1/bridges/" + bridge.bridge_id +
                       "/peers"};
  url.add_verbatim("allow_duid_duplication", "true").add_verbatim("g", "2");
  auto sent = send(seat_endpoint, std::string{url.view()}, bridge.bridge_token,
                   SecretBytes{seat_body});
  if (!sent) return unexpected(OfferError{sent.error()});
  auto reply = OfferError::reply_of<Seat>(*sent);
  if (!reply) return unexpected(std::move(reply.error()));
  if (!reply->peer || !reply->peer->peer_id || !reply->peer->offer ||
      !path_safe(*reply->peer->peer_id))
    return unexpected(OfferError{bad_reply::InvalidSchema{}});
  auto offer = converted(*reply->peer->offer);
  if (!offer) return unexpected(OfferError{bad_reply::InvalidSchema{}});
  return BridgeSeatOffer{.peer_id = *reply->peer->peer_id,
                         .offer = std::move(*offer)};
}

auto RtcBridge::converted(const Offer& offer)
    -> std::optional<psn::party::BridgeOffer> {
  if (!offer.sdp || offer.sdp->empty()) return std::nullopt;
  psn::party::BridgeOffer converted{.sdp = *offer.sdp};
  if (offer.mids)
    for (const auto& line : *offer.mids)
      if (line && line->mid && !line->mid->empty())
        converted.lines.push_back(
            {.mid = *line->mid, .peer_id = line->peer_id.value_or("")});
  return converted;
}

auto RtcBridge::renew_offer(std::string_view base, const CreatedBridge& bridge,
                            std::string_view peer_id)
    -> Expected<psn::party::BridgeOffer, OfferError> {
  if (!path_safe(bridge.bridge_id) || !path_safe(peer_id))
    return unexpected(OfferError{bad_request::InvalidMessage{}});
  auto sent = send(offer_endpoint,
                   std::string{base} + "/v1/bridges/" + bridge.bridge_id +
                       "/peers/" + std::string{peer_id} + "/offer",
                   {}, SecretBytes{seat_body});
  if (!sent) return unexpected(OfferError{sent.error()});
  auto reply = OfferError::reply_of<Renewed>(*sent);
  if (!reply) return unexpected(std::move(reply.error()));
  auto offer = reply->offer ? converted(*reply->offer) : std::nullopt;
  if (!offer) return unexpected(OfferError{bad_reply::InvalidSchema{}});
  return std::move(*offer);
}

auto RtcBridge::answer(std::string_view base, const CreatedBridge& bridge,
                       std::string_view peer_id, std::string_view sdp)
    -> Expected<void, SendError> {
  if (!path_safe(bridge.bridge_id) || !path_safe(peer_id) || sdp.empty())
    return unexpected(SendError{bad_request::InvalidMessage{}});
  auto written = ps::write(AnswerBody{.answer = {.sdp = sdp}});
  if (!written) return unexpected(SendError{bad_request::InvalidMessage{}});
  auto sent = send(answer_endpoint,
                   std::string{base} + "/v1/bridges/" + bridge.bridge_id +
                       "/peers/" + std::string{peer_id} + "/answer",
                   {}, SecretBytes{written->bytes()});
  if (!sent) return unexpected(SendError{sent.error()});
  return {};
}

auto RtcBridge::leave_seat(std::string_view base, const CreatedBridge& bridge,
                           std::string_view peer_id)
    -> Expected<void, SendError> {
  if (!path_safe(bridge.bridge_id) || !path_safe(peer_id))
    return unexpected(SendError{bad_request::InvalidMessage{}});
  auto sent = send(leave_endpoint,
                   std::string{base} + "/v1/bridges/" + bridge.bridge_id +
                       "/peers/" + std::string{peer_id},
                   {}, SecretBytes{});
  if (sent) return {};
  if (net::HttpStatus{sent.error().http_status()} == net::HttpStatus::not_found)
    return {};
  return unexpected(SendError{sent.error()});
}

}  // namespace libchiaking::psn::rest
