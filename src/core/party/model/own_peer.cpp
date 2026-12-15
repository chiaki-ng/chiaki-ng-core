#include "src/core/party/model/own_peer.hpp"

namespace libchiaking::party {

auto OwnPeer::listed_as(std::string_view device_id) -> bool {
  if (device_id.empty() || device_id == device_id_) return false;
  device_id_ = std::string{device_id};
  return true;
}

auto OwnPeer::track_name(std::uint64_t account_id) const -> std::string {
  return random_id_ + "_" + std::to_string(account_id) + "_CELT/40";
}

}  // namespace libchiaking::party
