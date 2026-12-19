/// @file
/// @brief Declares GatewayAddressPolicy, which decides whether a public
/// address reported by a port-mapping gateway can be offered.
#pragma once

#include "libchiaking/platform/net/types.hpp"

#include <cstdint>

namespace libchiaking::net::nat::holepunch {

/// @brief Whether the external address a UPnP gateway reports is one the
/// console can reach from the internet.
///
/// Behind carrier-grade NAT or a second router, the gateway reports an
/// address that is itself behind another NAT. Offering it as the public
/// candidate would send the console's probes nowhere, so such an address is
/// refused and the public mapping is discovered through STUN instead.
/// Stateless.
class GatewayAddressPolicy {
 public:
  /// @brief Whether an address may be offered as the public mapping.
  ///
  /// @param address The external address the gateway reported.
  /// @return False for anything but IPv4, and for unspecified, loopback,
  ///     private (10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16), carrier-grade
  ///     NAT (100.64.0.0/10), link-local (169.254.0.0/16), 0.0.0.0/8 and
  ///     multicast or reserved (224.0.0.0 and above) addresses.
  static constexpr auto reachable(const platform::IpAddress& address) noexcept
      -> bool {
    if (!address.is_ipv4() || address.is_unspecified() || address.is_loopback())
      return false;
    const auto bytes = address.ipv4_bytes();
    if (bytes[0] == this_network_octet || bytes[0] == private_a_octet ||
        bytes[0] >= multicast_first_octet)
      return false;
    if (bytes[0] == private_b_octet &&
        (bytes[1] & private_b_mask) == private_b_second_octet)
      return false;
    if (bytes[0] == private_c_octet && bytes[1] == private_c_second_octet)
      return false;
    if (bytes[0] == link_local_octet && bytes[1] == link_local_second_octet)
      return false;
    return !(bytes[0] == shared_octet &&
             (bytes[1] & shared_mask) == shared_second_octet);
  }

 private:
  /// @brief First octet of 0.0.0.0/8, "this network".
  static constexpr std::uint8_t this_network_octet = 0;
  /// @brief First octet of 10.0.0.0/8.
  static constexpr std::uint8_t private_a_octet = 10;
  /// @brief First octet of 172.16.0.0/12.
  static constexpr std::uint8_t private_b_octet = 172;
  /// @brief Second octet of 172.16.0.0/12 under private_b_mask.
  static constexpr std::uint8_t private_b_second_octet = 16;
  /// @brief Mask of the second octet that 172.16.0.0/12 fixes.
  static constexpr std::uint8_t private_b_mask = 0xf0;
  /// @brief First octet of 192.168.0.0/16.
  static constexpr std::uint8_t private_c_octet = 192;
  /// @brief Second octet of 192.168.0.0/16.
  static constexpr std::uint8_t private_c_second_octet = 168;
  /// @brief First octet of 100.64.0.0/10, carrier-grade NAT.
  static constexpr std::uint8_t shared_octet = 100;
  /// @brief Second octet of 100.64.0.0/10 under shared_mask.
  static constexpr std::uint8_t shared_second_octet = 64;
  /// @brief Mask of the second octet that 100.64.0.0/10 fixes.
  static constexpr std::uint8_t shared_mask = 0xc0;
  /// @brief First octet of 169.254.0.0/16.
  static constexpr std::uint8_t link_local_octet = 169;
  /// @brief Second octet of 169.254.0.0/16.
  static constexpr std::uint8_t link_local_second_octet = 254;
  /// @brief First octet from which IPv4 is multicast or reserved: 224.
  static constexpr std::uint8_t multicast_first_octet = 224;
};

}  // namespace libchiaking::net::nat::holepunch
