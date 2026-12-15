#include "src/core/psn/party/member_channels.hpp"

#include <utility>

namespace libchiaking::psn::party {

auto MemberChannels::label(std::string_view owner, ChannelLane lane)
    -> std::string {
  return std::string{owner} + (lane == ChannelLane::greeting ? "_0" : "_1");
}

auto MemberChannels::lane_of(std::string_view channel_label)
    -> std::optional<ChannelLane> {
  if (channel_label.ends_with("_0")) return ChannelLane::greeting;
  if (channel_label.ends_with("_1")) return ChannelLane::rudp;
  return std::nullopt;
}

auto MemberChannels::paired(const BridgeDataChannel& announced,
                            std::string_view own_seat)
    -> std::optional<std::string> {
  const auto prefix = std::string{own_seat} + "_";
  if (!announced.label.starts_with(prefix)) return std::nullopt;
  return announced.peer_id + "_" + announced.label.substr(prefix.size());
}

auto MemberChannels::delivery(std::uint8_t channel_type,
                              std::uint32_t reliability) -> ChannelDelivery {
  ChannelDelivery chosen{.ordered = (channel_type & unordered) == 0};
  if ((channel_type & static_cast<std::uint8_t>(~unordered)) ==
      limited_retransmits)
    chosen.retransmits = reliability;
  return chosen;
}

}  // namespace libchiaking::psn::party
