#include "libchiaking/detail/consoles/host.hpp"

#include "libchiaking/platform/net/types.hpp"

#include <algorithm>

namespace libchiaking::consoles {

auto Host::create(std::string_view text, Generation generation)
    -> Expected<Host, Invalid> {
  if (text.empty()) return unexpected(Invalid::empty);
  if (text.size() > limit) return unexpected(Invalid::too_long);
  if (!std::ranges::all_of(text, [](char value) {
        return value >= first_printable && value <= last_printable;
      }))
    return unexpected(Invalid::not_printable);
  Host host{std::string{text}, kind_of(text)};
  if (!host.reaches(generation)) return unexpected(Invalid::ipv6_needs_ps5);
  return host;
}

auto Host::kind_of(std::string_view text) -> Kind {
  text = without_brackets(text);
  text = text.substr(0, text.find('%'));
  const auto address = platform::parse_ip_address(text);
  if (!address) return Kind::name;
  return address.value().is_ipv6() ? Kind::ipv6 : Kind::ipv4;
}

}  // namespace libchiaking::consoles
