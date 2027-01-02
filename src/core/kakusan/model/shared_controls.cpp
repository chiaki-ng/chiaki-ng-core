#include "src/core/kakusan/model/shared_controls.hpp"

#include <algorithm>

namespace libchiaking::kakusan {

void SharedControls::admit(const GuestId& guest) {
  if (!holds(guest)) sharers_.push_back(Sharer{guest, {}});
}

auto SharedControls::release(const GuestId& guest) -> bool {
  return std::erase_if(sharers_, [&guest](const Sharer& sharer) {
           return sharer.guest == guest;
         }) != 0;
}

auto SharedControls::holds(const GuestId& guest) const -> bool {
  return std::ranges::find(sharers_, guest, &Sharer::guest) != sharers_.end();
}

void SharedControls::update(const GuestId& guest,
                            const controllers::ControllerState& state) {
  const auto found = std::ranges::find(sharers_, guest, &Sharer::guest);
  if (found != sharers_.end())
    found->input = controllers::ControllerInput{state};
}

auto SharedControls::merged() const
    -> std::optional<controllers::ControllerState> {
  if (sharers_.empty()) return std::nullopt;
  auto combined = sharers_.front().input;
  for (const auto& sharer : sharers_) combined = combined.merged(sharer.input);
  return combined.state();
}

}  // namespace libchiaking::kakusan
