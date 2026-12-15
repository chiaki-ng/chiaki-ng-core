#include "src/core/psn/party/session_message.hpp"

#include "src/core/utils/bytes/byte_io.hpp"

#include <utility>

namespace libchiaking::psn::party {

SessionMessage::SessionMessage(PartyMember sender, std::uint32_t sequence,
                               std::uint32_t data_type,
                               std::vector<std::byte> data) noexcept
    : sender_(sender),
      sequence_(sequence),
      data_type_(data_type),
      data_(std::move(data)) {}

auto SessionMessage::checked(PartyMember sender, std::uint32_t data_type,
                             std::size_t size)
    -> Expected<void, SessionMessageRefusal> {
  if (size == 0 || size > most_data)
    return unexpected(SessionMessageRefusal::data_size);
  if (data_type == 0 || data_type > last_data_type)
    return unexpected(SessionMessageRefusal::data_type);
  if (sender.account_id == 0 || sender.platform == 0)
    return unexpected(SessionMessageRefusal::sender);
  return {};
}

auto SessionMessage::create(PartyMember sender, std::uint32_t sequence,
                            std::uint32_t data_type,
                            std::span<const std::byte> data)
    -> Expected<SessionMessage, SessionMessageRefusal> {
  auto valid = checked(sender, data_type, data.size());
  if (!valid) return unexpected(valid.error());
  return SessionMessage{sender, sequence, data_type,
                        std::vector<std::byte>(data.begin(), data.end())};
}

auto SessionMessage::read(std::span<const std::byte> bytes)
    -> Expected<SessionMessage, SessionMessageRefusal> {
  if (bytes.size() < header_size)
    return unexpected(SessionMessageRefusal::truncated);
  bytes::Reader reader{bytes};
  const auto channel = reader.u32_le();
  const auto sequence = reader.u32_le();
  const auto data_type = reader.u32_le();
  const auto padding = reader.skip(4);
  const auto account = reader.u64_le();
  const auto platform = reader.u32_le();
  const auto address = reader.skip(12);
  const auto size = reader.u32_le();
  if (!channel || !sequence || !data_type || !padding || !account ||
      !platform || !address || !size)
    return unexpected(SessionMessageRefusal::truncated);
  if (*size > most_data) return unexpected(SessionMessageRefusal::data_size);
  if (bytes.size() - header_size != *size)
    return unexpected(SessionMessageRefusal::truncated);
  if (*channel != party_channel_type)
    return unexpected(SessionMessageRefusal::channel_type);
  const PartyMember sender{.account_id = *account,
                           .platform = static_cast<std::int32_t>(*platform)};
  auto valid = checked(sender, *data_type, *size);
  if (!valid) return unexpected(valid.error());
  const auto data = bytes.subspan(header_size);
  return SessionMessage{sender, *sequence, *data_type,
                        std::vector<std::byte>(data.begin(), data.end())};
}

auto SessionMessage::bytes() const -> std::vector<std::byte> {
  std::vector<std::byte> written;
  written.reserve(header_size + data_.size());
  bytes::Appender out{written};
  out.u32_le(party_channel_type);
  out.u32_le(sequence_);
  out.u32_le(data_type_);
  out.u32_le(0);
  out.u64_le(sender_.account_id);
  out.u32_le(static_cast<std::uint32_t>(sender_.platform));
  out.u32_le(0);
  out.u32_le(0);
  out.u32_le(0);
  out.u32_le(static_cast<std::uint32_t>(data_.size()));
  out.bytes(data_);
  return written;
}

}  // namespace libchiaking::psn::party
