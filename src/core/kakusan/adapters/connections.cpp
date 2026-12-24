#include "src/core/kakusan/adapters/connections.hpp"

#include "src/core/net/kakusan/datagram_security.hpp"

#include <utility>

namespace libchiaking::kakusan {

Connections::Connections(platform::CryptoProvider& crypto,
                         platform::SecureDatagramProvider& secure_datagram,
                         platform::NetworkProvider& network,
                         platform::SecureRandomProvider& random,
                         std::span<const std::string> stun_servers,
                         net::nat::ice::PortGuessing guessing,
                         std::shared_ptr<platform::NetworkProvider> kept,
                         ForwardedPorts forwarded_ports,
                         platform::DiagnosticsProvider* log)
    : kept_(std::move(kept)),
      udp_(std::in_place,
           net::kakusan::UdpTransportDependencies{
               network, crypto, random,
               [&secure_datagram](net::kakusan::SecurityRole role) {
                 return net::kakusan::DatagramSecurity::open(secure_datagram,
                                                             role);
               },
               log},
           net::kakusan::UdpTransportConfig{
               net::kakusan::UdpTransportFactory::resolve_stun_servers(
                   network.dns(), stun_servers),
               false, guessing, std::move(forwarded_ports)}),
      used_(&*udp_) {}

Connections::Connections(net::kakusan::SpokeTransportFactory& borrowed) noexcept
    : used_(&borrowed) {}

}  // namespace libchiaking::kakusan
