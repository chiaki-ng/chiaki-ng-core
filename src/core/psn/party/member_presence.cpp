#include "src/core/psn/party/member_presence.hpp"

#include "src/core/utils/text/base64.hpp"

#include <format>
#include <span>

namespace libchiaking::psn::party {

auto MemberPresence::encoded(std::string_view party_id,
                             std::uint64_t account_id) -> std::string {
  const auto text =
      std::format("{}\n{:0{}}\n", party_id, account_id, account_digits);
  return text::base64::encode(std::as_bytes(std::span{text}),
                              text::base64::Alphabet::standard);
}

}  // namespace libchiaking::psn::party
