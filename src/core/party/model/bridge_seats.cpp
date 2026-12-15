#include "src/core/party/model/bridge_seats.hpp"

namespace libchiaking::party {

auto BridgeSeats::of(std::span<const SeatedMember> members,
                     std::string_view bridge_id) -> BridgeSeats {
  BridgeSeats seats;
  if (bridge_id.empty()) return seats;
  for (const auto& member : members) {
    if (!member.bridge_id || *member.bridge_id != bridge_id) continue;
    seats.all.push_back(member.seat);
    if (!member.heard_directly) seats.exchanged.push_back(member.seat);
  }
  return seats;
}

}  // namespace libchiaking::party
