#include "src/core/psn/party/member_data.hpp"

#include "src/core/utils/json/ps_reply.hpp"
#include "src/core/utils/text/base64.hpp"
#include "src/core/utils/text/integer.hpp"

#include <array>
#include <format>
#include <span>
#include <vector>

namespace libchiaking::psn::party {

auto MemberData::encoded() const -> std::optional<std::string> {
  std::array<std::string, slot_count> slots{};
  const auto flag = [](bool on) { return std::string{on ? "1" : "0"}; };
  // EXPERIMENT: the PS App writes "1" here from the moment it joins.
  slots[talking_slot] = flag(true);
  slots[bridge_only_slot] = flag(bridge_only);
  if (version)
    slots[version_slot] =
        std::format("{}.{}.{}", version->major, version->minor, version->patch);
  slots[microphone_slot] = flag(microphone_muted);
  slots[channel_slot] = flag(channel_muted);
  slots[transcription_slot] = flag(transcription);
  if (bridge_seat)
    slots[bridge_slot] = bridge_seat->bridge_id + "\n" + bridge_seat->peer_id;
  auto text = json::ps::write(slots);
  if (!text || text->size() > most_text) return std::nullopt;
  return text::base64::encode(std::as_bytes(std::span{text->view()}),
                              text::base64::Alphabet::standard);
}

auto MemberData::read(std::string_view encoded)
    -> Expected<MemberData, MemberDataRefusal> {
  std::array<std::byte, most_text> decoded{};
  const auto size = text::base64::decode_into(encoded, decoded,
                                              text::base64::Alphabet::standard);
  if (!size) return unexpected(MemberDataRefusal::encoding);
  const std::string_view text{reinterpret_cast<const char*>(decoded.data()),
                              *size};
  auto slots = json::ps::read_reply<std::vector<std::string>>(text);
  if (!slots) return unexpected(MemberDataRefusal::shape);
  slots->resize(std::max(slots->size(), slot_count));
  const auto& at = *slots;
  MemberData data{.talking = at[talking_slot] == "1",
                  .bridge_only = at[bridge_only_slot] == "1",
                  .version = std::nullopt,
                  .microphone_muted = at[microphone_slot] == "1",
                  .channel_muted = at[channel_slot] == "1",
                  .transcription = at[transcription_slot] == "1"};
  const std::string_view version = at[version_slot];
  const auto first = version.find('.');
  const auto second =
      first == std::string_view::npos ? first : version.find('.', first + 1);
  if (second != std::string_view::npos) {
    const auto major =
        text::parse_integer<std::uint32_t>(version.substr(0, first));
    const auto minor = text::parse_integer<std::uint32_t>(
        version.substr(first + 1, second - first - 1));
    const auto patch =
        text::parse_integer<std::uint32_t>(version.substr(second + 1));
    if (major && minor && patch)
      data.version = PartyVersion{*major, *minor, *patch};
  }
  const std::string_view seat = at[bridge_slot];
  const auto split = seat.find('\n');
  if (split != std::string_view::npos && split > 0 && split + 1 < seat.size())
    data.bridge_seat =
        BridgeSeat{.bridge_id = std::string{seat.substr(0, split)},
                   .peer_id = std::string{seat.substr(split + 1)}};
  return data;
}

}  // namespace libchiaking::psn::party
