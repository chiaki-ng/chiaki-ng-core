#include "libchiaking/detail/kakusan/address_query.hpp"

#include "libchiaking/platform/crypto/provider.hpp"
#include "libchiaking/platform/runtime/random_provider.hpp"
#include "src/core/net/nat/stun/message.hpp"

#include <type_traits>
#include <utility>

namespace libchiaking::kakusan {

namespace stun = net::nat::stun;

AddressQuery::AddressQuery(Transaction transaction,
                           std::vector<std::byte> request)
    : transaction_(transaction), request_(std::move(request)) {}

auto AddressQuery::create(platform::CryptoProvider& crypto,
                          platform::SecureRandomProvider& random)
    -> std::optional<AddressQuery> {
  static_assert(std::is_same_v<Transaction, stun::TransactionId>);
  stun::Message question;
  if (!random.fill_bytes(question.transaction)) return std::nullopt;
  auto encoded = question.encode(crypto, {}, stun::Fingerprint::absent);
  if (!encoded) return std::nullopt;
  return AddressQuery{question.transaction, std::move(encoded).value()};
}

auto AddressQuery::request() const noexcept -> std::span<const std::byte> {
  return request_;
}

auto AddressQuery::answer(std::span<const std::byte> datagram) const
    -> std::optional<platform::SocketEndpoint> {
  const auto received = stun::ReceivedMessage::decode(datagram);
  if (!received) return std::nullopt;
  const auto& message = received.value().message;
  if (message.kind != stun::MessageClass::success ||
      message.transaction != transaction_)
    return std::nullopt;
  const auto& seen = message.xor_mapped ? message.xor_mapped : message.mapped;
  if (!seen || !stun::publicly_reachable(seen->address)) return std::nullopt;
  return seen;
}

}  // namespace libchiaking::kakusan
