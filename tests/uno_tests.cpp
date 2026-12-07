#include "cpu_player.h"
#include "uno.h"

#include <cassert>
#include <iostream>

using uno::Game;
using UNO::Game::Card;

static bool sameHand(const std::vector<Card> &a, const std::vector<Card> &b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i] != b[i]) return false;
    }
    return true;
}

static void testDeterministicDeal() {
    Game first;
    Game second;
    first.start(0x1234abcd);
    second.start(0x1234abcd);
    const auto a0 = first.snapshot(0);
    const auto b0 = second.snapshot(0);
    const auto a1 = first.snapshot(1);
    const auto b1 = second.snapshot(1);
    assert(sameHand(a0.hand, b0.hand));
    assert(sameHand(a1.hand, b1.hand));
    assert(a0.top == b0.top);
    assert(a0.currentPlayer == b0.currentPlayer);
    assert(a0.hand.size() == 7);
    assert(a1.hand.size() == 7);
}

static void testTurnsAndDraw() {
    Game game;
    game.start(42);
    const auto initial = game.snapshot(0);
    const int active = initial.currentPlayer;
    assert(!game.play(1 - active, 0, 0));
    assert(!game.play(active, -1, 0));
    assert(!game.play(active, 0, 4));
    assert(game.draw(active));
    const auto afterDraw = game.snapshot(active);
    assert(afterDraw.drewThisTurn);
    assert(afterDraw.hand.size() == 8);
    assert(!game.draw(active));
    assert(game.pass(active));
    assert(!game.pass(active));
    assert(game.snapshot(1 - active).currentPlayer == 1 - active);
}

static void testUnoCallOnlyOnOneCard() {
    Game game;
    game.start(99);
    assert(!game.callUno(0));
}

static void testReplayedActionsStayInLockstep() {
    Game left;
    Game right;
    left.start(777);
    right.start(777);
    for (int step = 0; step < 3000 && !left.snapshot(0).gameOver; ++step) {
        const auto state = left.snapshot(0);
        const int actor = state.currentPlayer;
        const auto actorState = left.snapshot(actor);
        assert(actorState.currentPlayer == right.snapshot(actor).currentPlayer);
        bool moved = false;
        if (!actorState.drewThisTurn && actorState.pendingDraw == 0) {
            for (std::size_t i = 0; i < actorState.hand.size(); ++i) {
                Card candidate = actorState.hand[i];
                if (candidate.CanBePlayedAfter(actorState.matchingCard)) {
                    const int color = candidate.mColor == UNO::Game::CardColor::BLACK
                        ? (step % 4)
                        : static_cast<int>(candidate.mColor);
                    assert(left.play(actor, static_cast<int>(i), color));
                    assert(right.play(actor, static_cast<int>(i), color));
                    moved = true;
                    break;
                }
            }
        }
        if (!moved && !actorState.drewThisTurn) {
            assert(left.draw(actor));
            assert(right.draw(actor));
            moved = true;
        }
        if (!moved && actorState.drewThisTurn) {
            assert(left.pass(actor));
            assert(right.pass(actor));
        }
        const auto left0 = left.snapshot(0);
        const auto right0 = right.snapshot(0);
        const auto left1 = left.snapshot(1);
        const auto right1 = right.snapshot(1);
        assert(sameHand(left0.hand, right0.hand));
        assert(sameHand(left1.hand, right1.hand));
        assert(left0.currentPlayer == right0.currentPlayer);
        assert(left0.pendingDraw == right0.pendingDraw);
        assert(left0.top == right0.top);
    }
    assert(left.snapshot(0).gameOver);
}

static void testCpuCompletesGame() {
    for (const uint32_t seed : {1u, 42u, 777u, 2026u}) {
        Game game;
        game.start(seed);
        for (int step = 0; step < 5000 && !game.snapshot(0).gameOver; ++step) {
            const int actor = game.snapshot(0).currentPlayer;
            const uno::CpuAction action = uno::chooseCpuAction(game, actor);
            const auto before = game.snapshot(actor);
            if (action.kind == "uno") {
                assert(before.hand.size() == 1);
                assert(!before.unoCalled);
            } else if (action.kind == "play") {
                assert(action.index >= 0 && action.index < static_cast<int>(before.hand.size()));
                Card candidate = before.hand[static_cast<std::size_t>(action.index)];
                assert(candidate.CanBePlayedAfter(before.matchingCard));
            }
            assert(uno::applyCpuAction(game, action));
        }
        assert(game.snapshot(0).gameOver);
        const int winner = game.snapshot(0).winner;
        assert(winner == 0 || winner == 1);
    }
}

static void testPlayHeldCardAfterDraw() {
    bool playedHeldCard = false;
    for (uint32_t seed = 0; seed < 1000 && !playedHeldCard; ++seed) {
        Game game;
        game.start(seed);
        const int active = game.snapshot(0).currentPlayer;
        if (!game.draw(active)) continue;
        const auto afterDraw = game.snapshot(active);
        assert(afterDraw.drewThisTurn);
        const int lastIndex = static_cast<int>(afterDraw.hand.size()) - 1;
        for (int i = 0; i < lastIndex; ++i) {
            Card candidate = afterDraw.hand[static_cast<std::size_t>(i)];
            if (!candidate.CanBePlayedAfter(afterDraw.matchingCard)) continue;
            const int color = candidate.mColor == UNO::Game::CardColor::BLACK
                ? 0
                : static_cast<int>(candidate.mColor);
            assert(game.play(active, i, color));
            playedHeldCard = true;
            break;
        }
    }
    assert(playedHeldCard);
}

int main() {
    testDeterministicDeal();
    testTurnsAndDraw();
    testUnoCallOnlyOnOneCard();
    testReplayedActionsStayInLockstep();
    testCpuCompletesGame();
    testPlayHeldCardAfterDraw();
    std::cout << "UNO C++ rules tests passed\n";
}
