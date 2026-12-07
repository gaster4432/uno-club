#include "cpu_player.h"

#include <algorithm>
#include <array>
#include <limits>

namespace uno {
namespace {

bool isPlayable(const Snapshot &state, const UNO::Game::Card &card) {
    UNO::Game::Card candidate = card;
    return candidate.CanBePlayedAfter(state.matchingCard);
}

int chooseColor(const Snapshot &state, int excludeIndex) {
    std::array<int, 4> counts{};
    for (int i = 0; i < static_cast<int>(state.hand.size()); ++i) {
        if (i == excludeIndex) continue;
        const int color = static_cast<int>(state.hand[static_cast<std::size_t>(i)].mColor);
        if (color >= 0 && color < 4) ++counts[static_cast<std::size_t>(color)];
    }
    int bestColor = 0;
    for (int color = 1; color < 4; ++color) {
        if (counts[static_cast<std::size_t>(color)] > counts[static_cast<std::size_t>(bestColor)]) bestColor = color;
    }
    if (counts[static_cast<std::size_t>(bestColor)] == 0 && state.activeColor >= 0 && state.activeColor < 4) {
        return state.activeColor;
    }
    return bestColor;
}

int resultingColor(const Snapshot &state, int index, const UNO::Game::Card &card) {
    if (card.mColor == UNO::Game::CardColor::BLACK) return chooseColor(state, index);
    return static_cast<int>(card.mColor);
}

int scorePlay(const Snapshot &state, int index, const UNO::Game::Card &card) {
    const int text = static_cast<int>(card.mText);
    int score = 0;

    if (state.hand.size() == 1) score += 1000;       // Winning play.
    if (state.hand.size() == 2) score += 65;          // Leaves a one-card UNO hand.

    if (card.mText == UNO::Game::CardText::DRAW_FOUR) score += 95;
    else if (card.mText == UNO::Game::CardText::DRAW_TWO) score += 80;
    else if (card.mText == UNO::Game::CardText::SKIP || card.mText == UNO::Game::CardText::REVERSE) score += 58;
    else if (card.mText == UNO::Game::CardText::WILD) score += 38;
    else score += text;                               // Number cards: shed bigger numbers first.

    // Hold wilds back when a normal playable card exists.
    if (card.mColor == UNO::Game::CardColor::BLACK && state.hand.size() > 1) score -= 42;

    // Finish an opponent who is nearly out of cards.
    if (state.opponentCards <= 2 &&
        (card.mText == UNO::Game::CardText::DRAW_FOUR || card.mText == UNO::Game::CardText::DRAW_TWO ||
         card.mText == UNO::Game::CardText::SKIP || card.mText == UNO::Game::CardText::REVERSE)) {
        score += 25;
    }

    const int color = resultingColor(state, index, card);
    for (int i = 0; i < static_cast<int>(state.hand.size()); ++i) {
        if (i == index) continue;
        const auto &other = state.hand[static_cast<std::size_t>(i)];
        if (static_cast<int>(other.mColor) == color) score += 3;
        if (other.mText == card.mText) score += 2;
    }
    return score;
}

} // namespace

CpuAction chooseCpuAction(const Game &game, int player) {
    const Snapshot state = game.snapshot(player);
    CpuAction action;
    action.player = player;
    action.color = state.activeColor >= 0 && state.activeColor < 4 ? state.activeColor : 0;
    if (state.gameOver || state.currentPlayer != player) {
        action.kind = "pass";
        return action;
    }

    if (state.hand.size() == 1 && !state.unoCalled) {
        action.kind = "uno";
        return action;
    }

    if (state.drewThisTurn) {
        int bestIndex = -1;
        int bestScore = std::numeric_limits<int>::min();
        const int drawnIndex = static_cast<int>(state.hand.size()) - 1;
        for (int i = 0; i < static_cast<int>(state.hand.size()); ++i) {
            const auto &card = state.hand[static_cast<std::size_t>(i)];
            if (!isPlayable(state, card)) continue;
            int score = scorePlay(state, i, card);
            if (i == drawnIndex) score += 10;  // Prefer playing the card just drawn.
            if (score > bestScore) {
                bestScore = score;
                bestIndex = i;
            }
        }
        if (bestIndex >= 0) {
            action.kind = "play";
            action.index = bestIndex;
            action.color = resultingColor(state, bestIndex, state.hand[static_cast<std::size_t>(bestIndex)]);
        } else {
            action.kind = "pass";
        }
        return action;
    }

    if (state.pendingDraw > 0) {
        int bestIndex = -1;
        int bestScore = std::numeric_limits<int>::min();
        for (int i = 0; i < static_cast<int>(state.hand.size()); ++i) {
            const auto &card = state.hand[static_cast<std::size_t>(i)];
            const bool isDrawCard = card.mText == UNO::Game::CardText::DRAW_TWO ||
                                    card.mText == UNO::Game::CardText::DRAW_FOUR;
            if (!isDrawCard || !isPlayable(state, card)) continue;
            const int score = card.mText == UNO::Game::CardText::DRAW_FOUR ? 120 : 100;
            if (score > bestScore) {
                bestScore = score;
                bestIndex = i;
            }
        }
        if (bestIndex >= 0) {
            action.kind = "play";
            action.index = bestIndex;
            action.color = resultingColor(state, bestIndex, state.hand[static_cast<std::size_t>(bestIndex)]);
        } else {
            action.kind = "draw";
        }
        return action;
    }

    int bestIndex = -1;
    int bestScore = std::numeric_limits<int>::min();
    for (int i = 0; i < static_cast<int>(state.hand.size()); ++i) {
        const auto &card = state.hand[static_cast<std::size_t>(i)];
        if (!isPlayable(state, card)) continue;
        const int score = scorePlay(state, i, card);
        if (score > bestScore) {
            bestScore = score;
            bestIndex = i;
        }
    }
    if (bestIndex >= 0) {
        action.kind = "play";
        action.index = bestIndex;
        action.color = resultingColor(state, bestIndex, state.hand[static_cast<std::size_t>(bestIndex)]);
    } else {
        action.kind = "draw";
    }
    return action;
}

bool applyCpuAction(Game &game, const CpuAction &action) {
    bool ok = false;
    if (action.kind == "play") ok = game.play(action.player, action.index, action.color);
    else if (action.kind == "draw") ok = game.draw(action.player);
    else if (action.kind == "pass") ok = game.pass(action.player);
    else if (action.kind == "uno") ok = game.callUno(action.player);
    if (!ok) return false;

    if (action.kind == "play") {
        const Snapshot after = game.snapshot(action.player);
        if (after.hand.size() == 1 && !after.unoCalled) game.callUno(action.player);
    }
    return true;
}

} // namespace uno
