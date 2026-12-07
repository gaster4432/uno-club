#pragma once

#include "uno.h"

#include <string>

namespace uno {

struct CpuAction {
    std::string kind;
    int player = 1;
    int index = -1;
    int color = 0;
};

// Picks the next legal action for `player` from that player's snapshot.
// The returned action uses the same kinds as the wire protocol:
// "uno", "play", "draw", and "pass".
CpuAction chooseCpuAction(const Game &game, int player);

// Applies a chosen action. Playing down to one card automatically calls UNO,
// matching how a careful human player is expected to behave.
bool applyCpuAction(Game &game, const CpuAction &action);

} // namespace uno
