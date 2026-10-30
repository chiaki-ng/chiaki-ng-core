#include "src/core/net/transport/rudp/channel_frame_codec.hpp"

#include "src/core/utils/bytes/byte_io.hpp"
#include "src/core/utils/bytes/endian.hpp"

#include <algorithm>
#include <utility>

namespace libchiaking::net::transport::rudp {

auto ChannelFrameCodec::known(std::uint16_t type) noexcept -> bool {
  return std::ranges::any_of(known_types, [type](ChannelFrameType named) {
    return std::to_underlying(named) == type;
  });
}

auto ChannelFrameCodec::decode(std::span<const std::byte> packet)
    -> std::optional<ChannelFrame> {
  if (packet.size() < header_bytes + 2 ||
      !std::ranges::equal(packet.first(prefix.size()), prefix))
    return std::nullopt;
  const std::size_t length =
      bytes::load_be<std::uint16_t>(packet.subspan(4, 2)) &
      static_cast<std::uint16_t>(~length_flag);
  const auto end =
      std::clamp<std::size_t>(length + 4, header_bytes + 2, packet.size());
  const auto payload = packet.subspan(header_bytes, end - header_bytes);
  return ChannelFrame{
      .type = bytes::load_be<std::uint16_t>(packet.subspan(8, 2)),
      .counter = bytes::load_be<std::uint16_t>(payload.first(2)),
      .payload = {payload.begin(), payload.end()}};
}

auto ChannelFrameCodec::handshake(const ChannelHandshakeId& id)
    -> std::array<std::byte, handshake_bytes> {
  return {std::byte{0x03}, std::byte{0x01}, std::byte{0x01}, std::byte{0x00},
          std::byte{0x01}, std::byte{0x00}, id[0],           id[1],
          id[2],           id[3],           std::byte{0x05}, std::byte{0x82}};
}

auto ChannelFrameCodec::packet(ChannelFrameType type,
                               std::span<const std::byte> payload)
    -> std::vector<std::byte> {
  const auto frame_length =
      static_cast<std::uint16_t>(header_bytes - 4 + payload.size());
  std::vector<std::byte> out;
  out.reserve(4U + frame_length);
  bytes::Appender append{out};
  append.bytes(prefix);
  append.u16_le(frame_length);
  append.u16_be(static_cast<std::uint16_t>(length_flag | frame_length));
  append.u16_be(frame_marker);
  append.u16_be(std::to_underlying(type));
  append.bytes(payload);
  return out;
}

auto ChannelFrameCodec::init(std::uint16_t counter,
                             const ChannelHandshakeId& id)
    -> std::vector<std::byte> {
  std::vector<std::byte> payload;
  bytes::Appender append{payload};
  append.u16_be(counter);
  append.bytes(handshake(id));
  return packet(ChannelFrameType::init, payload);
}

auto ChannelFrameCodec::init_reply(std::uint16_t counter,
                                   std::uint16_t acknowledged,
                                   const ChannelHandshakeId& id)
    -> std::vector<std::byte> {
  std::vector<std::byte> payload;
  bytes::Appender append{payload};
  append.u16_be(counter);
  append.u16_be(acknowledged);
  append.bytes(handshake(id));
  return packet(ChannelFrameType::init_reply, payload);
}

auto ChannelFrameCodec::ack(std::uint16_t counter, std::uint16_t acknowledged)
    -> std::vector<std::byte> {
  std::vector<std::byte> payload;
  bytes::Appender append{payload};
  append.u16_be(counter);
  append.u16_be(acknowledged);
  return packet(ChannelFrameType::ack, payload);
}

auto ChannelFrameCodec::keepalive(std::uint16_t counter)
    -> std::vector<std::byte> {
  std::vector<std::byte> payload;
  bytes::Appender append{payload};
  append.u16_be(counter);
  return packet(ChannelFrameType::keepalive, payload);
}

auto ChannelFrameCodec::keepalive_ack(std::uint16_t counter,
                                      std::uint16_t acknowledged)
    -> std::vector<std::byte> {
  std::vector<std::byte> payload;
  bytes::Appender append{payload};
  append.u16_be(counter);
  append.u16_be(acknowledged);
  return packet(ChannelFrameType::keepalive_ack, payload);
}

auto ChannelFrameCodec::data(std::uint16_t counter,
                             std::span<const std::byte> message)
    -> std::vector<std::byte> {
  std::vector<std::byte> payload;
  payload.reserve(2 + message.size());
  bytes::Appender append{payload};
  append.u16_be(counter);
  append.bytes(message);
  return packet(ChannelFrameType::data, payload);
}

auto ChannelFrameCodec::data_ack(std::uint16_t counter,
                                 std::uint16_t acknowledged,
                                 std::uint16_t held_for)
    -> std::vector<std::byte> {
  std::vector<std::byte> payload;
  bytes::Appender append{payload};
  append.u16_be(counter);
  append.u16_be(acknowledged);
  append.u16_be(held_for);
  return packet(ChannelFrameType::data_ack, payload);
}

}  // namespace libchiaking::net::transport::rudp
