#include "uno.h"

#include <algorithm>
#include <stdexcept>

namespace uno {
using namespace UNO::Game;

namespace {
constexpr int kDrawTwo = static_cast<int>(CardText::DRAW_TWO);
constexpr int kDrawFour = static_cast<int>(CardText::DRAW_FOUR);
constexpr int kSkip = static_cast<int>(CardText::SKIP);
constexpr int kReverse = static_cast<int>(CardText::REVERSE);
}

Game::Game() : mDeck(mDiscardPile) {}

bool Game::validPlayer(int player) const { return player >= 0 && player < 2; }

void Game::start(uint32_t seed) {
    mDiscardPile.Clear();
    for (auto &hand : mHands) hand.clear();
    mDeck.Init(seed);
    const auto initialHands = mDeck.DealInitHandCards(2);
    for (int player = 0; player < 2; ++player)
        mHands[player].assign(initialHands[player].begin(), initialHands[player].end());

    do {
        mTopCard = mDeck.Draw();
        if (mTopCard.mColor == CardColor::BLACK) {
            mDeck.PutToBottom(mTopCard);
            continue;
        }
        if (mTopCard.mText == CardText::DRAW_TWO || mTopCard.mText == CardText::DRAW_FOUR)
            mTopCard.mText = CardText::EMPTY;
        break;
    } while (true);

    mDiscardPile.Add(mTopCard);
    mActiveCard = mTopCard;
    mActiveColor = static_cast<int>(mTopCard.mColor);
    mCurrentPlayer = static_cast<int>(seed & 1u);
    mPendingDraw = 0;
    mDrewThisTurn = false;
    mGameOver = false;
    mWinner = -1;
    mUnoCalled = {false, false};
    mStarted = true;
}

Snapshot Game::snapshot(int player) const {
    if (!validPlayer(player) || !mStarted) throw std::invalid_argument("Game is not ready for this player");
    Snapshot state;
    state.player = player;
    state.currentPlayer = mCurrentPlayer;
    state.opponentCards = static_cast<int>(mHands[1 - player].size());
    state.activeColor = mActiveColor;
    state.pendingDraw = mPendingDraw;
    state.drewThisTurn = mDrewThisTurn;
    state.gameOver = mGameOver;
    state.unoCalled = mUnoCalled[player];
    state.opponentUno = mUnoCalled[1 - player];
    state.winner = mWinner;
    state.top = mTopCard;
    state.matchingCard = mActiveCard;
    state.hand = mHands[player];
    return state;
}

void Game::addCards(int player, int count) {
    for (int i = 0; i < count; ++i) mHands[player].push_back(mDeck.Draw());
}

void Game::advanceTurn() {
    mCurrentPlayer = 1 - mCurrentPlayer;
    mDrewThisTurn = false;
}

bool Game::play(int player, int handIndex, int chosenColor) {
    if (!mStarted || !validPlayer(player) || player != mCurrentPlayer || mGameOver) return false;
    if (chosenColor < 0 || chosenColor > 3) return false;
    auto &hand = mHands[player];
    if (handIndex < 0 || handIndex >= static_cast<int>(hand.size())) return false;
    if (mDrewThisTurn && handIndex != static_cast<int>(hand.size()) - 1) return false;

    const Card played = hand[handIndex];
    Card playableCheck = played;
    if (!playableCheck.CanBePlayedAfter(mActiveCard)) return false;

    hand.erase(hand.begin() + handIndex);
    mDiscardPile.Add(played);
    mTopCard = played;
    mActiveCard = played;
    if (played.mColor == CardColor::BLACK) {
        mActiveColor = chosenColor;
        mActiveCard.mColor = static_cast<CardColor>(chosenColor);
    } else {
        mActiveColor = static_cast<int>(played.mColor);
    }
    mUnoCalled[player] = false;
    mDrewThisTurn = false;

    if (hand.empty()) {
        mGameOver = true;
        mWinner = player;
        return true;
    }

    const int value = static_cast<int>(played.mText);
    if (mPendingDraw > 0) {
        mPendingDraw += value == kDrawTwo ? 2 : 4;
        advanceTurn();
    } else if (value == kDrawTwo || value == kDrawFour) {
        mPendingDraw = value == kDrawTwo ? 2 : 4;
        advanceTurn();
    } else if (value == kSkip || value == kReverse) {
        // In a two-player UNO game, Skip and Reverse give the same player another turn.
        mActiveCard.mText = CardText::EMPTY;
        mDrewThisTurn = false;
    } else {
        advanceTurn();
    }
    return true;
}

bool Game::draw(int player) {
    if (!mStarted || !validPlayer(player) || player != mCurrentPlayer || mGameOver || mDrewThisTurn) return false;
    const int count = mPendingDraw > 0 ? mPendingDraw : 1;
    if (!mDeck.CanDraw(static_cast<std::size_t>(count))) return false;
    if (mPendingDraw > 0) {
        addCards(player, mPendingDraw);
        mPendingDraw = 0;
        mActiveCard.mText = CardText::EMPTY;
        advanceTurn();
    } else {
        addCards(player, 1);
        mDrewThisTurn = true;
    }
    return true;
}

bool Game::pass(int player) {
    if (!mStarted || !validPlayer(player) || player != mCurrentPlayer || mGameOver || !mDrewThisTurn) return false;
    advanceTurn();
    return true;
}

bool Game::callUno(int player) {
    if (!mStarted || !validPlayer(player) || mGameOver || mHands[player].size() != 1) return false;
    mUnoCalled[player] = true;
    return true;
}

int cardCode(const Card &card) {
    return static_cast<int>(card.mColor) * 16 + static_cast<int>(card.mText);
}

std::string colorName(int color) {
    static const std::array<const char *, 5> names{"Red", "Yellow", "Green", "Blue", "Wild"};
    if (color < 0 || color >= static_cast<int>(names.size())) return "Unknown";
    return names[color];
}

std::string cardLabel(const Card &card) { return card.ToString(); }

} // namespace uno
