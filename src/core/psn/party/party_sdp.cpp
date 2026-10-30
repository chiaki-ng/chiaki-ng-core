#include "src/core/psn/party/party_sdp.hpp"

#include <algorithm>

namespace libchiaking::psn::party {

auto PartySdp::lines(std::string_view sdp) -> std::vector<std::string_view> {
  std::vector<std::string_view> found;
  while (!sdp.empty()) {
    const auto end = sdp.find('\n');
    auto line = sdp.substr(0, end);
    sdp = end == std::string_view::npos ? std::string_view{}
                                        : sdp.substr(end + 1);
    if (line.ends_with('\r')) line.remove_suffix(1);
    found.push_back(line);
  }
  return found;
}

auto PartySdp::fields(std::string_view line) -> std::vector<std::string_view> {
  std::vector<std::string_view> found;
  for (auto rest = line; !rest.empty();) {
    const auto space = rest.find(' ');
    found.push_back(rest.substr(0, space));
    rest = space == std::string_view::npos ? std::string_view{}
                                           : rest.substr(space + 1);
  }
  return found;
}

auto PartySdp::laid_out(std::string_view sdp) -> std::string {
  std::vector<std::string_view> session;
  std::vector<std::vector<std::string_view>> sections;
  std::vector<std::string_view> candidates;
  std::string_view ufrag;
  std::string_view pwd;
  std::string_view fingerprint;
  for (const auto line : lines(sdp)) {
    if (line.empty()) continue;
    if (line.starts_with("m=")) sections.emplace_back();
    if (line.starts_with("a=candidate:")) {
      if (std::ranges::find(candidates, line) == candidates.end())
        candidates.push_back(line);
    } else if (line.starts_with("a=ice-ufrag:") && ufrag.empty()) {
      ufrag = line;
    } else if (line.starts_with("a=ice-pwd:") && pwd.empty()) {
      pwd = line;
    } else if (line.starts_with("a=fingerprint:") && fingerprint.empty()) {
      fingerprint = line;
    }
    (sections.empty() ? session : sections.back()).push_back(line);
  }
  std::string address;
  std::string port;
  std::string host;
  std::string host_port;
  for (const auto* wanted : {"srflx", "host"}) {
    for (const auto line : candidates) {
      const auto parts = fields(line);
      if (parts.size() < 8 || parts[7] != wanted ||
          parts[4].find(':') != std::string_view::npos ||
          parts[4].find_first_not_of("0123456789.") != std::string_view::npos)
        continue;
      if (std::string_view{wanted} == "host" && host.empty()) {
        host = std::string{parts[4]};
        host_port = std::string{parts[5]};
      }
      if (address.empty()) {
        address = std::string{parts[4]};
        port = std::string{parts[5]};
      }
    }
  }
  std::string out;
  const auto put = [&out](std::string_view line) {
    out += line;
    out += "\r\n";
  };
  bool mixed = false;
  for (const auto line : session) {
    if (line.starts_with("a=group:LS") || line.starts_with("a=ice-options:") ||
        line.starts_with("a=fingerprint:") ||
        line.starts_with("a=ice-ufrag:") || line.starts_with("a=ice-pwd:"))
      continue;
    if (line.starts_with("a=msid-semantic:")) {
      if (!mixed) put("a=extmap-allow-mixed");
      mixed = true;
      put("a=msid-semantic: WMS");
      continue;
    }
    if (line == "a=extmap-allow-mixed") {
      if (!mixed) put(line);
      mixed = true;
      continue;
    }
    put(line);
  }
  for (std::size_t index = 0; index < sections.size(); ++index) {
    const auto& section = sections[index];
    const auto media = section.front();
    const bool audio = media.starts_with("m=audio");
    const bool first = index == 0 && !address.empty();
    const auto kind_end = media.find(' ');
    const auto port_end = media.find(' ', kind_end + 1);
    if (kind_end == std::string_view::npos ||
        port_end == std::string_view::npos) {
      for (const auto line : section) put(line);
      continue;
    }
    put(std::string{media.substr(0, kind_end)} + " " + (first ? port : "9") +
        std::string{media.substr(port_end)});
    put("c=IN IP4 " + (first ? address : std::string{"0.0.0.0"}));
    if (audio) put("a=rtcp:9 IN IP4 0.0.0.0");
    if (index == 0)
      for (const auto line : candidates) {
        constexpr std::string_view unrelated = " raddr 0.0.0.0 rport 0";
        const auto at = line.find(unrelated);
        if (at == std::string_view::npos || host.empty()) {
          put(line);
          continue;
        }
        put(std::string{line.substr(0, at)} + " raddr " + host + " rport " +
            host_port + std::string{line.substr(at + unrelated.size())});
      }
    std::string_view setup;
    std::string_view mid;
    for (const auto line : section) {
      if (line.starts_with("a=setup:")) setup = line;
      if (line.starts_with("a=mid:")) mid = line;
    }
    for (const auto line : {ufrag, pwd})
      if (!line.empty()) put(line);
    put("a=ice-options:trickle");
    if (!fingerprint.empty()) put(fingerprint);
    if (!setup.empty()) put(setup);
    if (!mid.empty()) put(mid);
    for (std::size_t at = 1; at < section.size(); ++at) {
      const auto line = section[at];
      if (line.starts_with("c=") || line.starts_with("a=rtcp:") ||
          line.starts_with("a=candidate:") || line == "a=end-of-candidates" ||
          line.starts_with("a=ice-") || line.starts_with("a=fingerprint:") ||
          line.starts_with("a=setup:") || line.starts_with("a=mid:") ||
          line.starts_with("a=rtcp-fb:") ||
          (line.starts_with("a=ssrc:") &&
           line.find(" msid:") != std::string_view::npos) ||
          (!audio && line == "a=sendrecv"))
        continue;
      put(line);
    }
  }
  return out;
}

auto PartySdp::held(std::string_view offer) -> HeldOffer {
  HeldOffer split;
  for (auto sdp = offer; !sdp.empty();) {
    const auto end = sdp.find('\n');
    const auto line =
        sdp.substr(0, end == std::string_view::npos ? end : end + 1);
    sdp = end == std::string_view::npos ? std::string_view{}
                                        : sdp.substr(end + 1);
    auto bare = line;
    while (bare.ends_with('\n') || bare.ends_with('\r')) bare.remove_suffix(1);
    if (bare.starts_with("a=candidate:")) {
      if (std::ranges::find(split.candidates, bare) == split.candidates.end())
        split.candidates.emplace_back(bare);
      continue;
    }
    if (bare == "a=end-of-candidates") continue;
    split.sdp += line;
  }
  return split;
}

}  // namespace libchiaking::psn::party
