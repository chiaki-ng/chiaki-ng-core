/// @file
/// @brief Declares AddressQuery, which asks a STUN server for this device's
/// public address over a socket the frontend owns.
#pragma once

#include "libchiaking/platform/net/types.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace libchiaking::platform {
class CryptoProvider;
class SecureRandomProvider;
}  // namespace libchiaking::platform

namespace libchiaking::kakusan {

/// @brief One question to a STUN server: which public address and port does
/// this socket have?
///
/// For a frontend that carries Kakusan's invitations and replies over a socket
/// of its own and so has to know where that socket can be reached. The frontend
/// sends request() from the socket, repeating it until a datagram makes
/// answer() return an endpoint. The answer only holds for the socket that sent
/// the request, and only while the router keeps the mapping, so ask again every
/// 15 seconds or so.
///
/// Holds no socket and does no I/O. Movable and copyable; every const member
/// may be called from any thread.
/// @ingroup api_kakusan
class AddressQuery {
 public:
  /// @brief Makes a question with a fresh random transaction id.
  /// @param crypto The crypto provider, used only during the call.
  /// @param random Draws the transaction id, used only during the call.
  /// @return The question, or nothing when the id could not be drawn or the
  ///     request could not be encoded.
  [[nodiscard]] static auto create(platform::CryptoProvider& crypto,
                                   platform::SecureRandomProvider& random)
      -> std::optional<AddressQuery>;

  /// @brief The datagram to send to the server.
  /// @return The encoded request, valid as long as this object.
  auto request() const noexcept -> std::span<const std::byte>;

  /// @brief Reads a received datagram as the answer to this question.
  /// @param datagram The bytes received on the socket that sent request().
  /// @return The public endpoint the server saw, or nothing when the datagram
  ///     is not a successful answer to this very question or reports a
  ///     private address, as a server behind its own NAT does.
  [[nodiscard]] auto answer(std::span<const std::byte> datagram) const
      -> std::optional<platform::SocketEndpoint>;

 private:
  static constexpr std::size_t transaction_size = 12;
  using Transaction = std::array<std::byte, transaction_size>;

  AddressQuery(Transaction transaction, std::vector<std::byte> request);

  Transaction transaction_;
  std::vector<std::byte> request_;
};

}  // namespace libchiaking::kakusan
