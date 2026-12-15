#include "src/core/psn/party/member_mute.hpp"

#include "src/core/utils/bytes/byte_io.hpp"

#include <algorithm>
#include <utility>

namespace libchiaking::psn::party {

MemberMute::MemberMute(PartyMember muter, PartyMember member,
                       std::uint32_t sequence, std::string party_id,
                       bool muted) noexcept
    : muter_(muter),
      member_(member),
      sequence_(sequence),
      party_id_(std::move(party_id)),
      muted_(muted) {}

auto MemberMute::create(PartyMember muter, PartyMember member,
                        std::uint32_t sequence, std::string_view party_id,
                        bool muted) -> Expected<MemberMute, MemberMuteRefusal> {
  if (party_id.empty() || party_id.size() > longest_party_id ||
      party_id.find('\0') != std::string_view::npos)
    return unexpected(MemberMuteRefusal::party_id);
  if (muter.account_id == 0 || muter.platform == 0 || member.account_id == 0 ||
      member.platform == 0)
    return unexpected(MemberMuteRefusal::member);
  return MemberMute{muter, member, sequence, std::string{party_id}, muted};
}

auto MemberMute::read(std::span<const std::byte> bytes)
    -> Expected<MemberMute, MemberMuteRefusal> {
  if (bytes.size() < message_bytes)
    return unexpected(MemberMuteRefusal::truncated);
  bytes::Reader reader{bytes};
  const auto address = [&reader]() -> PartyMember {
    const auto account = reader.u64_le();
    const auto platform = reader.u32_le();
    static_cast<void>(reader.skip(address_padding));
    return {.account_id = account.value_or(0),
            .platform = static_cast<std::int32_t>(platform.value_or(0))};
  };
  if (reader.u32_le().value_or(0) != SessionMessage::party_channel_type)
    return unexpected(MemberMuteRefusal::channel_type);
  if (reader.u32_le().value_or(0) != mute_data_type)
    return unexpected(MemberMuteRefusal::data_type);
  const auto sender = address();
  const auto destinations = reader.u32_le().value_or(0);
  static_cast<void>(reader.skip(4));
  const auto sequence = reader.u32_le().value_or(0);
  static_cast<void>(reader.skip(4));
  const auto destination = address();
  static_cast<void>(reader.skip((destination_slots - 1) * destination_bytes));
  if (reader.u32_le().value_or(0) != data_bytes)
    return unexpected(MemberMuteRefusal::data_size);
  const auto id =
      reader.take(party_id_bytes).value_or(std::span<const std::byte>{});
  const auto end = std::ranges::find(id, std::byte{0});
  std::string party_id(static_cast<std::size_t>(end - id.begin()), '\0');
  std::ranges::transform(
      id.begin(), end, party_id.begin(),
      [](std::byte value) { return static_cast<char>(value); });
  static_cast<void>(reader.skip(8));
  const auto muter = address();
  const auto member = address();
  const auto muted = reader.u8().value_or(0) != 0;
  if (destinations != 1 || sender != muter || destination != member)
    return unexpected(MemberMuteRefusal::addressing);
  auto made = create(muter, member, sequence, party_id, muted);
  if (!made) return unexpected(made.error());
  return made;
}

auto MemberMute::bytes() const -> std::vector<std::byte> {
  std::vector<std::byte> written;
  written.reserve(message_bytes);
  bytes::Appender out{written};
  const auto address = [&out](PartyMember who) {
    out.u64_le(who.account_id);
    out.u32_le(static_cast<std::uint32_t>(who.platform));
    out.zeros(address_padding);
  };
  out.u32_le(SessionMessage::party_channel_type);
  out.u32_le(mute_data_type);
  address(muter_);
  out.u32_le(1);
  out.u32_le(0);
  out.u32_le(sequence_);
  out.u32_le(0);
  address(member_);
  out.zeros((destination_slots - 1) * destination_bytes);
  out.u32_le(static_cast<std::uint32_t>(data_bytes));
  out.text(party_id_);
  out.zeros(party_id_bytes - party_id_.size());
  out.u32_le(first_unconfirmed);
  out.u32_le(second_unconfirmed);
  address(muter_);
  address(member_);
  out.u8(muted_ ? 1 : 0);
  out.u8(flag_unconfirmed);
  out.zeros(tail_padding);
  return written;
}

}  // namespace libchiaking::psn::party
