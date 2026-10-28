/// @file
/// @brief Umbrella header for the party context: party voice chat, its value
/// types and the users context it depends on.
#pragma once

namespace libchiaking::party {

/// @brief Starts visits to PSN parties' voice chats. Get it from
/// ChiakiNg::party_voice.
class PartyVoice;

}  // namespace libchiaking::party

#include "libchiaking/detail/party/voice_chat.hpp"
#include "libchiaking/party_types.hpp"
#include "libchiaking/users.hpp"
