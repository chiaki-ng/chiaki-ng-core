/// @file
/// @brief Declares PartySdp, the layout of the session descriptions a party
/// member sends the voice bridge and other members, and the bridge offer's
/// candidates held back until the bridge has the answer.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace libchiaking::psn::party {

/// @brief A bridge offer split into its description and its candidates.
/// Plain data.
struct HeldOffer {
  /// @brief The offer without its candidate and end-of-candidates lines,
  /// every other line as it came.
  std::string sdp;
  /// @brief The offer's candidate lines, `a=candidate:` included, without
  /// duplicates, in the order they came.
  std::vector<std::string> candidates;
};

/// @brief Lays a peer connection's description out the way the voice bridge
/// and other members read it.
///
/// The bridge reads ICE credentials, options and the fingerprint only from
/// each media section, and the address a member is reached at only from the
/// first section, so they are written there. Stateless.
class PartySdp {
 public:
  /// @brief Lays out a description for the bridge or a member.
  ///
  /// The session section loses `a=group:LS`, its ICE lines and its
  /// fingerprint, and names `a=extmap-allow-mixed` once and the stream
  /// semantics as `a=msid-semantic: WMS`. Every media section then starts
  /// with its `m=` line, a `c=` line and, for audio, `a=rtcp:9 IN IP4
  /// 0.0.0.0`; the first section also takes every candidate. Each section
  /// carries the ICE credentials, `a=ice-options:trickle`, the fingerprint,
  /// its setup and mid, then its own lines less `c=`, `a=rtcp:`,
  /// candidates, ICE and fingerprint lines, `a=rtcp-fb:` and
  /// `a=ssrc:<n> msid:`, and less `a=sendrecv` outside audio. The first
  /// section's port and address are those of the first IPv4 server
  /// reflexive candidate, else the first IPv4 host candidate; the others
  /// get port 9 and `0.0.0.0`. A reflexive candidate written with `raddr
  /// 0.0.0.0 rport 0` names the first IPv4 host candidate instead.
  ///
  /// @param sdp The description as the connection wrote it, with LF or
  ///     CRLF line ends.
  /// @return The description with CRLF line ends.
  [[nodiscard]] static auto laid_out(std::string_view sdp) -> std::string;

  /// @brief Splits a bridge offer into its description and candidates, so
  /// the candidates can be added once the bridge has the answer and no
  /// connectivity check reaches it before it can reply.
  ///
  /// @param offer The bridge's offer.
  /// @return The offer without candidates, and the candidates.
  [[nodiscard]] static auto held(std::string_view offer) -> HeldOffer;

 private:
  /// @brief Splits a description into lines without their line ends.
  ///
  /// @param sdp The description.
  /// @return Views into `sdp`, empty lines included.
  [[nodiscard]] static auto lines(std::string_view sdp)
      -> std::vector<std::string_view>;
  /// @brief Splits a candidate line into its space-separated fields.
  ///
  /// @param line The candidate line.
  /// @return Views into `line`.
  [[nodiscard]] static auto fields(std::string_view line)
      -> std::vector<std::string_view>;
};

}  // namespace libchiaking::psn::party
