#include <libchiaking/platform/webrtc/provider.hpp>
namespace libchiaking::platform {
auto make_peer_connection_provider(ThreadingProvider&, const ClockProvider&)
    -> std::unique_ptr<PeerConnectionProvider> {
  return {};
}
}  // namespace libchiaking::platform
