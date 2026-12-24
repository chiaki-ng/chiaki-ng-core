/// @file
/// @brief Declares ForwardedPort, a UDP port the router already lets guests
/// reach.
#pragma once

#include "libchiaking/platform/net/types.hpp"

#include <cstdint>
#include <functional>
#include <vector>

namespace libchiaking::kakusan {

/// @brief A public UDP address the router forwards to a port of this device.
///
/// Plain data.
/// @ingroup api_kakusan
struct ForwardedPort {
  /// @brief The port on this device that the traffic arrives at.
  std::uint16_t local{};
  /// @brief The public address and port the router forwards from.
  platform::SocketEndpoint seen;

  /// @brief Whether both forward the same public address to the same port.
  ///
  /// @param left One port.
  /// @param right The other port.
  /// @return True when every field is equal.
  friend auto operator==(const ForwardedPort& left, const ForwardedPort& right)
      -> bool = default;
};

/// @brief Lists the ports forwarded right now, most wanted first.
///
/// Called each time a direct link starts to gather addresses, on the thread
/// that runs the session, so it must return at once and must not call back into
/// Kakusan. May be empty, when no port is forwarded.
/// @ingroup api_kakusan
using ForwardedPorts = std::function<std::vector<ForwardedPort>()>;

}  // namespace libchiaking::kakusan
