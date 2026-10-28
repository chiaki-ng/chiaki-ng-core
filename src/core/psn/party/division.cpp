#include "src/core/psn/party/division.hpp"

#include "src/core/utils/text/integer.hpp"

#include <algorithm>
#include <format>

namespace libchiaking::psn::party {

auto Division::split(DivisionType type, std::string_view text)
    -> std::optional<std::vector<std::string>> {
  if (text.empty()) return std::nullopt;
  const auto number = static_cast<unsigned>(type);
  const auto widest =
      std::format("{}/{}/{}\n", number, most_pieces, most_pieces);
  const auto chunk = most_piece_bytes - widest.size();
  const auto count = (text.size() + chunk - 1) / chunk;
  if (count > most_pieces) return std::nullopt;
  std::vector<std::string> pieces;
  pieces.reserve(count);
  for (std::size_t index = 0; index < count; ++index) {
    auto piece = std::format("{}/{}/{}\n", number, index + 1, count);
    piece.append(text.substr(index * chunk, chunk));
    pieces.push_back(std::move(piece));
  }
  return pieces;
}

auto Division::parsed(std::string_view piece) -> std::optional<Piece> {
  const auto line_end = piece.find('\n');
  if (line_end == std::string_view::npos) return std::nullopt;
  const auto header = piece.substr(0, line_end);
  const auto first = header.find('/');
  const auto second =
      first == std::string_view::npos ? first : header.find('/', first + 1);
  if (second == std::string_view::npos) return std::nullopt;
  const auto type = text::parse_integer<std::uint32_t>(header.substr(0, first));
  const auto index = text::parse_integer<std::size_t>(
      header.substr(first + 1, second - first - 1));
  const auto count =
      text::parse_integer<std::size_t>(header.substr(second + 1));
  if (!type || !index || !count) return std::nullopt;
  if (*type < static_cast<unsigned>(DivisionType::peer_signalling) ||
      *type > static_cast<unsigned>(DivisionType::topology))
    return std::nullopt;
  if (*index == 0 || *count == 0 || *index > *count || *count > most_pieces)
    return std::nullopt;
  return Piece{.type = *type,
               .index = *index,
               .count = *count,
               .chunk = piece.substr(line_end + 1)};
}

auto Division::join(std::string_view piece) -> std::optional<DividedMessage> {
  const auto read = parsed(piece);
  if (!read) return std::nullopt;
  if (read->type != type_ || read->count != chunks_.size()) {
    type_ = read->type;
    chunks_.assign(read->count, std::nullopt);
  }
  chunks_[read->index - 1] = std::string{read->chunk};
  if (!std::ranges::all_of(chunks_,
                           [](const auto& chunk) { return chunk.has_value(); }))
    return std::nullopt;
  DividedMessage whole{.type = static_cast<DivisionType>(type_)};
  for (auto& chunk : chunks_) whole.text += *chunk;
  chunks_.clear();
  type_ = 0;
  return whole;
}

}  // namespace libchiaking::psn::party
