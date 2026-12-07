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

static int firstPlayableIndex(const uno::Snapshot &state) {
    for (int i = 0; i < static_cast<int>(state.hand.size()); ++i) {
        Card candidate = state.hand[static_cast<std::size_t>(i)];
        if (candidate.CanBePlayedAfter(state.matchingCard)) return i;
    }
    return -1;
}

static int playColorFor(const Card &card) {
    return card.mColor == UNO::Game::CardColor::BLACK ? 0 : static_cast<int>(card.mColor);
}

static void testCpuDifficultiesComplete() {
    for (const auto difficulty : {uno::CpuDifficulty::Easy, uno::CpuDifficulty::Normal, uno::CpuDifficulty::Hard}) {
        Game game;
        game.start(99);
        for (int step = 0; step < 8000 && !game.snapshot(0).gameOver; ++step) {
            const int actor = game.snapshot(0).currentPlayer;
            const uno::CpuAction action = uno::chooseCpuAction(game, actor, difficulty);
            assert(uno::applyCpuAction(game, action));
        }
        assert(game.snapshot(0).gameOver);
    }
}

static void testStackingOff() {
    bool found = false;
    for (uint32_t seed = 0; seed < 500 && !found; ++seed) {
        uno::HouseRules rules;
        rules.stacking = false;
        Game game;
        game.setRules(rules);
        game.start(seed);
        for (int step = 0; step < 2000 && !game.snapshot(0).gameOver && !found; ++step) {
            const int actor = game.snapshot(0).currentPlayer;
            const auto state = game.snapshot(actor);
            if (state.pendingDraw > 0 && state.hand.size() > 1) {
                assert(uno::chooseCpuAction(game, actor).kind == "draw");
                found = true;
                break;
            }
            assert(uno::applyCpuAction(game, uno::chooseCpuAction(game, actor)));
        }
    }
    assert(found);
}

static void testDrawUntilPlayableAndOnlyDrawn() {
    bool foundDrawUntil = false;
    bool foundOnlyDrawn = false;
    for (uint32_t seed = 0; seed < 1000 && (!foundDrawUntil || !foundOnlyDrawn); ++seed) {
        if (!foundDrawUntil) {
            uno::HouseRules rules;
            rules.drawUntilPlayable = true;
            Game game;
            game.setRules(rules);
            game.start(seed);
            const int active = game.snapshot(0).currentPlayer;
            if (firstPlayableIndex(game.snapshot(active)) < 0) {
                assert(game.draw(active));
                const auto after = game.snapshot(active);
                Card drawn = after.hand.back();
                assert(drawn.CanBePlayedAfter(after.matchingCard));
                foundDrawUntil = true;
            }
        }
        if (!foundOnlyDrawn) {
            uno::HouseRules rules;
            rules.onlyDrawnCard = true;
            Game game;
            game.setRules(rules);
            game.start(seed);
            const int active = game.snapshot(0).currentPlayer;
            if (game.draw(active)) {
                const auto after = game.snapshot(active);
                const int lastIndex = static_cast<int>(after.hand.size()) - 1;
                for (int i = 0; i < lastIndex; ++i) {
                    Card candidate = after.hand[static_cast<std::size_t>(i)];
                    if (!candidate.CanBePlayedAfter(after.matchingCard)) continue;
                    assert(!game.play(active, i, playColorFor(candidate)));
                    foundOnlyDrawn = true;
                    break;
                }
            }
        }
    }
    assert(foundDrawUntil);
    assert(foundOnlyDrawn);
}

static void testJumpIn() {
    bool found = false;
    for (uint32_t seed = 0; seed < 500 && !found; ++seed) {
        uno::HouseRules rules;
        rules.jumpIn = true;
        Game game;
        game.setRules(rules);
        game.start(seed);
        for (int step = 0; step < 1000 && !game.snapshot(0).gameOver && !found; ++step) {
            const int actor = game.snapshot(0).currentPlayer;
            const int other = 1 - actor;
            const auto otherState = game.snapshot(other);
            for (int i = 0; i < static_cast<int>(otherState.hand.size()); ++i) {
                const Card &card = otherState.hand[static_cast<std::size_t>(i)];
                if (card.mColor != otherState.top.mColor || card.mText != otherState.top.mText) continue;
                assert(otherState.pendingDraw == 0);
                assert(game.play(other, i, playColorFor(card)));
                found = true;
                break;
            }
            if (found || game.snapshot(0).gameOver) break;
            assert(uno::applyCpuAction(game, uno::chooseCpuAction(game, actor)));
        }
    }
    assert(found);
}

static void testMissedUnoPenalty() {
    bool penalized = false;
    for (uint32_t seed = 0; seed < 500 && !penalized; ++seed) {
        uno::HouseRules rules;
        rules.missedUnoPenalty = true;
        Game game;
        game.setRules(rules);
        game.start(seed);
        for (int step = 0; step < 2000 && !game.snapshot(0).gameOver && !penalized; ++step) {
            const int actor = game.snapshot(0).currentPlayer;
            const auto state = game.snapshot(actor);
            if (state.unoVulnerable) {
                const int before = static_cast<int>(state.hand.size());
                assert(game.draw(actor));
                const auto after = game.snapshot(actor);
                assert(!after.unoVulnerable);
                assert(static_cast<int>(after.hand.size()) >= before + 3);
                penalized = true;
                break;
            }
            if (state.drewThisTurn) {
                const int lastIndex = static_cast<int>(state.hand.size()) - 1;
                Card candidate = state.hand[static_cast<std::size_t>(lastIndex)];
                if (candidate.CanBePlayedAfter(state.matchingCard)) {
                    assert(game.play(actor, lastIndex, playColorFor(candidate)));
                } else {
                    assert(game.pass(actor));
                }
                continue;
            }
            const int index = firstPlayableIndex(state);
            if (index >= 0) {
                assert(game.play(actor, index, playColorFor(state.hand[static_cast<std::size_t>(index)])));
            } else {
                assert(game.draw(actor));
            }
        }
    }
    assert(penalized);
}

static void testAllHouseRulesChaosCompletes() {
    uno::HouseRules rules;
    rules.stacking = true;
    rules.skipReverseExtraTurn = false;
    rules.drawUntilPlayable = true;
    rules.onlyDrawnCard = false;
    rules.forcePlayDrawn = true;
    rules.missedUnoPenalty = true;
    rules.sevenZeroSwap = true;
    rules.jumpIn = true;
    rules.mercyRule = true;
    rules.pointsTo500 = true;
    for (const uint32_t seed : {5u, 123u}) {
        Game game;
        game.setRules(rules);
        game.start(seed);
        for (int step = 0; step < 8000 && !game.snapshot(0).gameOver; ++step) {
            const int actor = game.snapshot(0).currentPlayer;
            const uno::CpuAction jump = uno::chooseCpuJumpIn(game, 1 - actor, uno::CpuDifficulty::Hard);
            if (jump.kind == "play" && uno::applyCpuAction(game, jump)) continue;
            assert(uno::applyCpuAction(game, uno::chooseCpuAction(game, actor, uno::CpuDifficulty::Hard)));
        }
        assert(game.snapshot(0).gameOver);
        assert(game.snapshot(0).winner == 0 || game.snapshot(0).winner == 1);
    }
}

int main() {
    testDeterministicDeal();
    testTurnsAndDraw();
    testUnoCallOnlyOnOneCard();
    testReplayedActionsStayInLockstep();
    testCpuCompletesGame();
    testPlayHeldCardAfterDraw();
    testCpuDifficultiesComplete();
    testStackingOff();
    testDrawUntilPlayableAndOnlyDrawn();
    testJumpIn();
    testMissedUnoPenalty();
    testAllHouseRulesChaosCompletes();
    std::cout << "UNO C++ rules tests passed\n";
}
