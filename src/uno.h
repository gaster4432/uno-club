#pragma once

#include "cards.h"

#include <array>
#include <cstdint>
#include <vector>

namespace uno {

struct Snapshot {
    int player = 0;
    int currentPlayer = 0;
    int opponentCards = 0;
    int activeColor = 0;
    int pendingDraw = 0;
    bool drewThisTurn = false;
    bool gameOver = false;
    bool unoCalled = false;
    bool opponentUno = false;
    int winner = -1;
    UNO::Game::Card top{};
    UNO::Game::Card matchingCard{};
    std::vector<UNO::Game::Card> hand;
};

// Two-player deterministic match state. Both peers replay the same validated
// action stream so their C++ rules engines remain in lock-step.
class Game {
public:
    Game();

    void start(uint32_t seed);
    Snapshot snapshot(int player) const;
    bool play(int player, int handIndex, int chosenColor);
    bool draw(int player);
    bool pass(int player);
    bool callUno(int player);
    bool started() const { return mStarted; }

private:
    void addCards(int player, int count);
    void advanceTurn();
    bool validPlayer(int player) const;

    UNO::Game::DiscardPile mDiscardPile;
    UNO::Game::Deck mDeck;
    std::array<std::vector<UNO::Game::Card>, 2> mHands;
    std::array<bool, 2> mUnoCalled{};
    UNO::Game::Card mTopCard{};
    UNO::Game::Card mActiveCard{};
    int mActiveColor = 0;
    int mCurrentPlayer = 0;
    int mPendingDraw = 0;
    int mWinner = -1;
    bool mDrewThisTurn = false;
    bool mGameOver = false;
    bool mStarted = false;
};

int cardCode(const UNO::Game::Card &card);
std::string colorName(int color);
std::string cardLabel(const UNO::Game::Card &card);

} // namespace uno
