/// @file
/// @brief Declares RtcBridge, the requests a party member makes to PSN's
/// voice bridge: create a bridge, take a seat on it, answer its offer
/// and give the seat back.
#pragma once

#include <libchiaking/detail/expected.hpp>
#include "src/core/net/transport/http/client.hpp"
#include "src/core/psn/auth/credentials.hpp"
#include "src/core/psn/party/bridge_control.hpp"
#include "src/core/psn/rest/error.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace libchiaking::psn::rest {

/// @brief A bridge as its creation reports it. Plain data.
struct CreatedBridge {
  /// @brief The bridge's id.
  std::string bridge_id;
  /// @brief The token every later request about the bridge carries.
  std::string bridge_token;
};

/// @brief A seat on a bridge with the bridge's offer. Plain data.
struct BridgeSeatOffer {
  /// @brief The seat's peer id on the bridge.
  std::string peer_id;
  /// @brief The bridge's offer.
  psn::party::BridgeOffer offer;
};

/// @brief Talks to the voice bridge service, signed with the app token as the
/// mobile app signs it.
///
/// The service's base URL comes from the application server map, looked up
/// once by base_url(). Every request sends `X-PSN-RTC-TITLE-ID`; taking a
/// seat also sends the bridge's `X-PSN-BRIDGE-TOKEN`, and
/// answering and leaving do not. Holds a
/// reference to the HTTP client, which must outlive it, and the token. Each
/// call blocks for one round trip. Not for concurrent use.
class RtcBridge {
 public:
  /// @brief The failure of base_url().
  using BaseUrlError = Error<bad_reply::InvalidJson, bad_reply::InvalidSchema,
                             bad_reply::InvalidUrl>;
  /// @brief The failure of create().
  using CreateError = Error<bad_reply::InvalidJson, bad_reply::InvalidSchema>;
  /// @brief The failure of take_seat() and renew_offer().
  using OfferError = Error<bad_request::InvalidMessage, bad_reply::InvalidJson,
                           bad_reply::InvalidSchema>;
  /// @brief The failure of answer() and leave_seat().
  using SendError = Error<bad_request::InvalidMessage>;
  /// @brief The failure of an exchange with send().
  using ExchangeError = Error<>;
  /// @brief The title id the bridge accepts from a mobile member.
  static constexpr std::string_view title_id = "METROPOL_IOS";

  /// @brief Prepares the requests.
  ///
  /// @param client The client the requests go through.
  /// @param token The app token.
  RtcBridge(net::http::Client& client, auth::BearerToken token) noexcept;

  /// @brief Finds where the bridge service lives for this user.
  ///
  /// GET
  /// `https://asm.np.community.playstation.net/asm/v1/apps/me/baseUrls/rtcBridge`.
  ///
  /// @return The base URL without a trailing `/`.
  /// @retval bad_reply::InvalidSchema The reply has no `url`.
  /// @retval bad_reply::InvalidUrl The URL is not HTTPS.
  /// @retval Error A transport failure, an error status or an unreadable
  ///     reply.
  [[nodiscard]] auto base_url() -> Expected<std::string, BaseUrlError>;
  /// @brief Creates a bridge.
  ///
  /// POST `<base>/v1/bridges` with `{}`.
  ///
  /// @param base The base URL from base_url().
  /// @return The new bridge.
  /// @retval bad_reply::InvalidSchema The reply names no bridge.
  /// @retval Error A transport failure, an error status or an unreadable
  ///     reply.
  [[nodiscard]] auto create(std::string_view base)
      -> Expected<CreatedBridge, CreateError>;
  /// @brief Takes a seat on a bridge for mono Opus voice and a data channel.
  ///
  /// POST `<base>/v1/bridges/<bridge>/peers?allow_duid_duplication=true&g=2`
  /// with `{"mediaTypes":{"audio":{"isRequired":true,"opus":[{"codec":"CELT",
  /// "bitrate":40,"channels":1,"ptime":40,"samplingRates":[16000]}]},
  /// "application":{"isRequired":true}}}`.
  ///
  /// @param base The base URL.
  /// @param bridge The bridge.
  /// @return The seat and the bridge's offer.
  /// @retval bad_reply::InvalidSchema The reply has no peer id or offer.
  /// @retval Error A transport failure, an error status or an unreadable
  ///     reply.
  [[nodiscard]] auto take_seat(std::string_view base,
                               const CreatedBridge& bridge)
      -> Expected<BridgeSeatOffer, OfferError>;
  /// @brief Asks the bridge for a fresh offer for a seat, for when an
  /// `offerUpdated` event carries none.
  ///
  /// POST `<base>/v1/bridges/<bridge>/peers/<peer>/offer` with the media
  /// types take_seat() sends.
  ///
  /// @param base The base URL.
  /// @param bridge The bridge.
  /// @param peer_id The seat.
  /// @return The offer.
  /// @retval bad_reply::InvalidSchema The reply has no offer.
  /// @retval Error A transport failure, an error status or an unreadable
  ///     reply.
  [[nodiscard]] auto renew_offer(std::string_view base,
                                 const CreatedBridge& bridge,
                                 std::string_view peer_id)
      -> Expected<psn::party::BridgeOffer, OfferError>;
  /// @brief Answers a seat's offer.
  ///
  /// POST `<base>/v1/bridges/<bridge>/peers/<peer>/answer` with
  /// `{"answer":{"sdp"}}`.
  ///
  /// @param base The base URL.
  /// @param bridge The bridge.
  /// @param peer_id The seat.
  /// @param sdp The answer.
  /// @return Nothing once the bridge took it.
  /// @retval Error A transport failure or an error status.
  [[nodiscard]] auto answer(std::string_view base, const CreatedBridge& bridge,
                            std::string_view peer_id, std::string_view sdp)
      -> Expected<void, SendError>;
  /// @brief Gives a seat back.
  ///
  /// DELETE `<base>/v1/bridges/<bridge>/peers/<peer>`.
  ///
  /// @param base The base URL.
  /// @param bridge The bridge.
  /// @param peer_id The seat.
  /// @return Nothing once the seat is gone, or it was gone already.
  /// @retval Error A transport failure or another error status.
  [[nodiscard]] auto leave_seat(std::string_view base,
                                const CreatedBridge& bridge,
                                std::string_view peer_id)
      -> Expected<void, SendError>;

 private:
  /// @brief Where the base URL is looked up.
  static constexpr std::string_view base_urls =
      "https://asm.np.community.playstation.net/asm/v1/apps/me/baseUrls/"
      "rtcBridge";
  /// @brief The content type every body is sent with.
  static constexpr std::string_view content_type = "application/json";
  /// @brief The seat request's body.
  static constexpr std::string_view seat_body =
      R"({"mediaTypes":{"audio":{"isRequired":true,"opus":[{"codec":"CELT",)"
      R"("bitrate":40,"channels":1,"ptime":40,"samplingRates":[16000]}]},)"
      R"("application":{"isRequired":true}}})";

  /// @brief The base URL lookup.
  static constexpr net::http::Endpoint base_url_endpoint{
      .label = "psn.rtc_bridge.base_url",
  };
  /// @brief The bridge creation.
  static constexpr net::http::Endpoint create_endpoint{
      .label = "psn.rtc_bridge.create",
      .method = net::http::Method::post,
  };
  /// @brief The seat request.
  static constexpr net::http::Endpoint seat_endpoint{
      .label = "psn.rtc_bridge.take_seat",
      .method = net::http::Method::post,
      .log_query = true,
  };
  /// @brief The fresh offer request.
  static constexpr net::http::Endpoint offer_endpoint{
      .label = "psn.rtc_bridge.renew_offer",
      .method = net::http::Method::post,
  };
  /// @brief The answer.
  static constexpr net::http::Endpoint answer_endpoint{
      .label = "psn.rtc_bridge.answer",
      .method = net::http::Method::post,
  };
  /// @brief The seat release.
  static constexpr net::http::Endpoint leave_endpoint{
      .label = "psn.rtc_bridge.leave_seat",
      .method = net::http::Method::delete_,
  };

  /// @brief The base URL reply.
  struct BaseUrls;
  /// @brief The creation reply.
  struct Created;
  /// @brief An offer object.
  struct Offer;
  /// @brief The seat reply.
  struct Seat;
  /// @brief The fresh offer reply.
  struct Renewed;
  /// @brief The answer body.
  struct AnswerBody;

  /// @brief Sends a request with the bridge headers.
  ///
  /// @param endpoint The request's endpoint.
  /// @param url The URL.
  /// @param bridge_token The bridge's token, or empty for a request about no
  ///     bridge.
  /// @param body The JSON body; empty for none.
  /// @return The reply.
  /// @retval Error A transport failure or an error status.
  [[nodiscard]] auto send(const net::http::Endpoint& endpoint, std::string url,
                          std::string_view bridge_token, SecretBytes body)
      -> Expected<net::http::Response, ExchangeError>;

  /// @brief Turns a read offer into a BridgeOffer.
  ///
  /// @param offer The offer as read.
  /// @return The offer, or nothing when it has no SDP.
  [[nodiscard]] static auto converted(const Offer& offer)
      -> std::optional<psn::party::BridgeOffer>;

  /// @brief Whether text can stand in a URL path segment unescaped.
  ///
  /// @param text The text.
  /// @return True for 1 to 128 letters, digits, `-`, `_` and `.`.
  [[nodiscard]] static auto path_safe(std::string_view text) noexcept -> bool;

  /// @brief The client the requests go through.
  net::http::Client& client_;
  /// @brief The app token.
  auth::BearerToken token_;
};

}  // namespace libchiaking::psn::rest
