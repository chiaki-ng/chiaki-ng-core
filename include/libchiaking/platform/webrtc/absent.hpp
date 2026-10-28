/// @file
/// @brief Declares AbsentPeerConnectionProvider, the stand-in a factory
/// returns when the host supplies no peer connection port.
#pragma once

#include <libchiaking/platform/webrtc/provider.hpp>

namespace libchiaking::platform {

/// @brief PeerConnectionProvider that cannot open any connection.
///
/// A factory returns it from PlatformFactory::peer_connection when the host
/// supplies no provider, and leaves PlatformCapability::peer_connection unset.
/// It has no state and may be called from any thread at once.
class AbsentPeerConnectionProvider final : public PeerConnectionProvider {
 public:
  /// @brief Refuses to open a connection.
  ///
  /// @param profile Ignored.
  /// @return Always PeerConnectionError::unsupported.
  [[nodiscard]] auto open(const PeerConnectionProfile& profile)
      -> Expected<std::unique_ptr<PeerConnection>, PeerConnectionError>
      override {
    (void)profile;
    return unexpected(PeerConnectionError::unsupported);
  }
};

}  // namespace libchiaking::platform
