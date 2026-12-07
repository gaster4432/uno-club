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
    mUnoVulnerable = {false, false};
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
    state.unoVulnerable = mUnoVulnerable[player];
    state.opponentUnoVulnerable = mUnoVulnerable[1 - player];
    state.rules = mRules;
    state.winner = mWinner;
    state.top = mTopCard;
    state.matchingCard = mActiveCard;
    state.hand = mHands[player];
    return state;
}

void Game::addCards(int player, int count) {
    for (int i = 0; i < count; ++i) mHands[player].push_back(mDeck.Draw());
    if (mRules.mercyRule && !mGameOver && mHands[player].size() >= 25) {
        mGameOver = true;
        mWinner = 1 - player;
    }
}

void Game::penalizeMissedUno(int player) {
    if (!mRules.missedUnoPenalty || !validPlayer(player)) return;
    if (mUnoVulnerable[player] && mHands[player].size() == 1 && !mUnoCalled[player]) {
        mUnoVulnerable[player] = false;
        addCards(player, 2);
    }
}

void Game::advanceTurn() {
    mCurrentPlayer = 1 - mCurrentPlayer;
    mDrewThisTurn = false;
}

bool Game::play(int player, int handIndex, int chosenColor) {
    if (!mStarted || !validPlayer(player) || mGameOver) return false;
    penalizeMissedUno(player);
    if (chosenColor < 0 || chosenColor > 3) return false;
    auto &hand = mHands[player];
    if (handIndex < 0 || handIndex >= static_cast<int>(hand.size())) return false;

    const Card played = hand[handIndex];
    const bool wasCurrent = player == mCurrentPlayer;
    const bool exactTopDuplicate = played.mColor == mTopCard.mColor && played.mText == mTopCard.mText;
    const bool jumpInPlay = !wasCurrent && mRules.jumpIn && mPendingDraw == 0 && exactTopDuplicate;
    if (!wasCurrent && !jumpInPlay) return false;
    if (mPendingDraw > 0 && !mRules.stacking) return false;
    if (wasCurrent && mRules.onlyDrawnCard && mDrewThisTurn &&
        handIndex != static_cast<int>(hand.size()) - 1) return false;

    Card playableCheck = played;
    if (!playableCheck.CanBePlayedAfter(mActiveCard)) return false;
    if (jumpInPlay) mCurrentPlayer = player;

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
    mUnoVulnerable[player] = false;
    mDrewThisTurn = false;

    const int value = static_cast<int>(played.mText);
    if (hand.empty()) {
        // Official scoring counts the final draw penalty in the loser's hand.
        if (value == kDrawTwo) addCards(1 - player, 2);
        else if (value == kDrawFour) addCards(1 - player, 4);
        mGameOver = true;
        mWinner = player;
        return true;
    }

    if (mRules.sevenZeroSwap && (played.mText == CardText::ZERO || played.mText == CardText::SEVEN)) {
        std::swap(mHands[0], mHands[1]);
        std::swap(mUnoCalled[0], mUnoCalled[1]);
        std::swap(mUnoVulnerable[0], mUnoVulnerable[1]);
        for (int p = 0; p < 2; ++p) {
            if (mHands[p].size() == 1 && !mUnoCalled[p]) mUnoVulnerable[p] = mRules.missedUnoPenalty;
            else if (mHands[p].size() != 1) { mUnoCalled[p] = false; mUnoVulnerable[p] = false; }
        }
    }
    if (mHands[player].size() == 1 && mRules.missedUnoPenalty) mUnoVulnerable[player] = true;

    if (mPendingDraw > 0) {
        mPendingDraw += value == kDrawTwo ? 2 : 4;
        advanceTurn();
    } else if (value == kDrawTwo || value == kDrawFour) {
        mPendingDraw = value == kDrawTwo ? 2 : 4;
        advanceTurn();
    } else if (value == kSkip || value == kReverse) {
        if (mRules.skipReverseExtraTurn) {
            // In a two-player UNO game, Skip and Reverse give the same player another turn.
            mActiveCard.mText = CardText::EMPTY;
            mDrewThisTurn = false;
        } else {
            advanceTurn();
        }
    } else {
        advanceTurn();
    }
    return true;
}

bool Game::draw(int player) {
    if (!mStarted || !validPlayer(player) || player != mCurrentPlayer || mGameOver || mDrewThisTurn) return false;
    penalizeMissedUno(player);
    if (mGameOver) return false;
    const int count = mPendingDraw > 0 ? mPendingDraw : 1;
    if (!mDeck.CanDraw(static_cast<std::size_t>(count))) return false;
    if (mPendingDraw > 0) {
        addCards(player, mPendingDraw);
        mPendingDraw = 0;
        mActiveCard.mText = CardText::EMPTY;
        advanceTurn();
    } else if (mRules.drawUntilPlayable) {
        do {
            addCards(player, 1);
            if (mGameOver || !mDeck.CanDraw(1)) break;
            Card drawn = mHands[player].back();
            if (drawn.CanBePlayedAfter(mActiveCard)) break;
        } while (true);
        mDrewThisTurn = true;
    } else {
        addCards(player, 1);
        mDrewThisTurn = true;
    }
    return true;
}

bool Game::pass(int player) {
    if (!mStarted || !validPlayer(player) || player != mCurrentPlayer || mGameOver || !mDrewThisTurn) return false;
    penalizeMissedUno(player);
    if (mRules.forcePlayDrawn) {
        for (auto &card : mHands[player]) {
            Card candidate = card;
            if (candidate.CanBePlayedAfter(mActiveCard)) return false;
        }
    }
    advanceTurn();
    return true;
}

bool Game::callUno(int player) {
    if (!mStarted || !validPlayer(player) || mGameOver || mHands[player].size() != 1) return false;
    mUnoCalled[player] = true;
    mUnoVulnerable[player] = false;
    return true;
}

int cardCode(const Card &card) {
    return static_cast<int>(card.mColor) * 16 + static_cast<int>(card.mText);
}

int cardPoints(const Card &card) {
    switch (card.mText) {
        case CardText::SKIP:
        case CardText::REVERSE:
        case CardText::DRAW_TWO:
            return 20;
        case CardText::WILD:
        case CardText::DRAW_FOUR:
            return 50;
        case CardText::EMPTY:
            return 0;
        default:
            return static_cast<int>(card.mText);
    }
}

int handPoints(const std::vector<Card> &hand) {
    int points = 0;
    for (const Card &card : hand) points += cardPoints(card);
    return points;
}

std::string colorName(int color) {
    static const std::array<const char *, 5> names{"Red", "Yellow", "Green", "Blue", "Wild"};
    if (color < 0 || color >= static_cast<int>(names.size())) return "Unknown";
    return names[color];
}

std::string cardLabel(const Card &card) { return card.ToString(); }

} // namespace uno
