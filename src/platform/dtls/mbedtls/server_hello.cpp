#include "src/platform/dtls/mbedtls/server_hello.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace libchiaking::platform::mbedtls {

auto ServerHello::find(std::span<const std::byte> datagram)
    -> std::optional<ServerHello> {
  constexpr std::uint8_t handshake_record = 22;
  constexpr std::size_t version_size = 2;
  constexpr std::size_t sequence_size = 6;
  bytes::Reader reader{datagram};
  while (reader.remaining() > 0) {
    const auto type = reader.u8();
    if (!reader.skip(version_size)) return std::nullopt;
    const auto epoch = reader.u16_be();
    if (!reader.skip(sequence_size)) return std::nullopt;
    const auto length = reader.u16_be();
    if (!type || !epoch || !length || *epoch != 0) return std::nullopt;
    const auto record = reader.take(*length);
    if (!record) return std::nullopt;
    if (*type != handshake_record) continue;
    if (auto hello = parse(*record)) return hello;
  }
  return std::nullopt;
}

auto ServerHello::parse(std::span<const std::byte> record)
    -> std::optional<ServerHello> {
  constexpr std::uint32_t server_hello = 2;
  constexpr std::uint32_t length_mask = 0xffffffU;
  constexpr unsigned int type_shift = 24;
  constexpr std::size_t sequence_size = 2;
  constexpr std::size_t fragment_field_size = 3;
  constexpr std::size_t version_size = 2;
  constexpr std::size_t suite_and_compression_size = 3;

  bytes::Reader reader{record};
  const auto type_and_length = reader.u32_be();
  if (!type_and_length || *type_and_length >> type_shift != server_hello ||
      !reader.skip(sequence_size))
    return std::nullopt;
  const auto fragment_offset = reader.take(fragment_field_size);
  const auto fragment_length = reader.take(fragment_field_size);
  const auto length = *type_and_length & length_mask;
  if (!fragment_offset || !fragment_length ||
      !std::ranges::all_of(*fragment_offset, [](std::byte value) {
        return value == std::byte{0};
      }))
    return std::nullopt;
  const auto body = reader.take(length);
  if (!body) return std::nullopt;

  bytes::Reader fields{*body};
  if (!fields.skip(version_size)) return std::nullopt;
  const auto random = fields.take(Random{}.size());
  const auto session_size = fields.u8();
  if (!random || !session_size || !fields.skip(*session_size) ||
      !fields.skip(suite_and_compression_size))
    return std::nullopt;
  const auto extended = offers_extended_master_secret(fields);
  if (!extended) return std::nullopt;
  Random copied{};
  std::ranges::copy(*random, copied.begin());
  return ServerHello{copied, *extended};
}

auto ServerHello::offers_extended_master_secret(bytes::Reader& reader)
    -> std::optional<bool> {
  constexpr std::uint16_t extended_master_secret = 23;
  if (reader.remaining() == 0) return false;
  const auto size = reader.u16_be();
  if (!size || *size != reader.remaining()) return std::nullopt;
  bool found = false;
  while (reader.remaining() > 0) {
    const auto type = reader.u16_be();
    const auto length = reader.u16_be();
    if (!type || !length || !reader.skip(*length)) return std::nullopt;
    found = found || *type == extended_master_secret;
  }
  return found;
}

}  // namespace libchiaking::platform::mbedtls
