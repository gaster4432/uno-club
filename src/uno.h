#pragma once

#include "cards.h"

#include <array>
#include <cstdint>
#include <vector>

namespace uno {

// Optional house rules. Defaults preserve the original casual behavior:
// stacking on, skip/reverse grants another turn in 2-player, draw one card,
// any matching held card may be played after drawing, no missed-UNO penalty,
// no 7-0 swaps, no jump-ins, no mercy elimination, single-round scoring.
struct HouseRules {
    bool stacking = true;
    bool skipReverseExtraTurn = true;
    bool drawUntilPlayable = false;
    bool onlyDrawnCard = false;
    bool forcePlayDrawn = false;
    bool missedUnoPenalty = false;
    bool sevenZeroSwap = false;
    bool jumpIn = false;
    bool mercyRule = false;
    bool pointsTo500 = false;
};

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
    bool unoVulnerable = false;
    bool opponentUnoVulnerable = false;
    HouseRules rules{};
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
    void setRules(const HouseRules &rules) { mRules = rules; }
    const HouseRules &rules() const { return mRules; }
    Snapshot snapshot(int player) const;
    bool play(int player, int handIndex, int chosenColor);
    bool draw(int player);
    bool pass(int player);
    bool callUno(int player);
    bool started() const { return mStarted; }

private:
    void addCards(int player, int count);
    void advanceTurn();
    void penalizeMissedUno(int player);
    bool validPlayer(int player) const;

    UNO::Game::DiscardPile mDiscardPile;
    UNO::Game::Deck mDeck;
    std::array<std::vector<UNO::Game::Card>, 2> mHands;
    std::array<bool, 2> mUnoCalled{};
    std::array<bool, 2> mUnoVulnerable{};
    HouseRules mRules{};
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
int cardPoints(const UNO::Game::Card &card);
int handPoints(const std::vector<UNO::Game::Card> &hand);
std::string colorName(int color);
std::string cardLabel(const UNO::Game::Card &card);

} // namespace uno
