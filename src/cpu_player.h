#pragma once

#include "uno.h"

#include <string>

namespace uno {

enum class CpuDifficulty { Easy = 0, Normal = 1, Hard = 2 };

struct CpuAction {
    std::string kind;
    int player = 1;
    int index = -1;
    int color = 0;
};

// Picks the next legal action for `player` from that player's snapshot.
// The returned action uses the same kinds as the wire protocol:
// "uno", "play", "draw", and "pass".
CpuAction chooseCpuAction(const Game &game, int player, CpuDifficulty difficulty = CpuDifficulty::Normal);

// If the Jump-In house rule is enabled and `player` holds an exact duplicate
// of the top card, returns that play; otherwise returns an empty kind.
CpuAction chooseCpuJumpIn(const Game &game, int player, CpuDifficulty difficulty = CpuDifficulty::Normal);

// Applies a chosen action. Playing down to one card automatically calls UNO,
// matching how a careful human player is expected to behave.
bool applyCpuAction(Game &game, const CpuAction &action);

} // namespace uno
