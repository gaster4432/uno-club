#include "cpu_player.h"
#include "uno.h"

#include "raylib.h"
#include "game_audio.h"
#include "match_client.h"
#include "svg_loader.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <string>
#include <vector>

// raylib defines color macros named like UNO::Game::CardColor enumerators; drop them.
#undef BLACK
#undef RED
#undef GREEN
#undef YELLOW
#undef BLUE

namespace {
using nlohmann::json;
using UNO::Game::Card;

const Color kBackground{16, 22, 17, 255};
const Color kPanel{24, 34, 26, 255};
const Color kFelt{31, 69, 45, 255};
const Color kLime{216, 243, 106, 255};
const Color kMuted{157, 171, 153, 255};
const Color kBlack{0, 0, 0, 255};
const Color kRed{233, 89, 84, 255};
const Color kYellow{239, 201, 78, 255};
const Color kGreen{83, 163, 108, 255};
const Color kBlue{86, 136, 220, 255};
const std::array<Color, 4> kColors{kRed, kYellow, kGreen, kBlue};
const std::array<const char *, 16> kLabels{"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "SKIP", "REV", "+2", "WILD", "+4", ""};

enum class Screen { Lobby, Queue, HouseRules, Game };

float clamp01(float value) { return value < 0.0f ? 0.0f : value > 1.0f ? 1.0f : value; }
float easeOutCubic(float value) {
    value = clamp01(value);
    const float inverse = 1.0f - value;
    return 1.0f - inverse * inverse * inverse;
}
float smooth01(float value) {
    value = clamp01(value);
    return value * value * (3.0f - 2.0f * value);
}
Rectangle lerpRect(const Rectangle &from, const Rectangle &to, float amount) {
    return {from.x + (to.x - from.x) * amount,
            from.y + (to.y - from.y) * amount,
            from.width + (to.width - from.width) * amount,
            from.height + (to.height - from.height) * amount};
}

// Short-lived visual-only card flights (played cards, drawn cards, dealing).
struct FlyingCard {
    Card card{};
    bool faceUp = false;
    bool landsOnTop = false;
    Rectangle from{};
    Rectangle to{};
    float age = 0.0f;
    float delay = 0.0f;
    float duration = 0.38f;
    float arc = 18.0f;
};

std::string assetPath(const char *file) {
    const auto executableAsset = std::filesystem::path(GetApplicationDirectory()) / "assets" / file;
    if (std::filesystem::exists(executableAsset)) return executableAsset.string();
#ifdef _WIN32
    return executableAsset.string();
#else
    return (std::filesystem::path(UNO_INSTALL_DATADIR) / "assets" / file).string();
#endif
}

std::string trimmed(std::string value) {
    const auto first = std::find_if_not(value.begin(), value.end(), [](unsigned char ch) { return std::isspace(ch); });
    const auto last = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char ch) { return std::isspace(ch); }).base();
    if (first >= last) return {};
    return std::string(first, last);
}

struct Settings {
    std::string workerUrl = "wss://uno-club-matchmaker.archlinuxkid99.workers.dev/match";
    bool musicEnabled = true;
    bool effectsEnabled = true;
    float sfxVolume = 0.9f;
    float musicVolume = 0.16f;
    float voiceVolume = 1.0f;
    uno::HouseRules houseRules{};
    int cpuDifficulty = 1;
};

std::map<std::string, std::string> iniValues(const std::filesystem::path &iniPath) {
    std::map<std::string, std::string> values;
    std::ifstream ini(iniPath);
    std::string section;
    std::string line;
    while (std::getline(ini, line)) {
        line = trimmed(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = trimmed(line.substr(1, line.size() - 2));
            std::transform(section.begin(), section.end(), section.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            continue;
        }
        const auto equals = line.find('=');
        if (equals == std::string::npos) continue;
        std::string key = trimmed(line.substr(0, equals));
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        values[section + "." + key] = trimmed(line.substr(equals + 1));
    }
    return values;
}

bool parseBoolSetting(const std::string &value, bool fallback) {
    std::string lowered = value;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (lowered == "true" || lowered == "1" || lowered == "yes" || lowered == "on") return true;
    if (lowered == "false" || lowered == "0" || lowered == "no" || lowered == "off") return false;
    return fallback;
}

float parseFloatSetting(const std::string &value, float fallback) {
    try {
        const float parsed = std::stof(value);
        return std::isfinite(parsed) ? std::clamp(parsed, 0.0f, 1.5f) : fallback;
    } catch (...) {
        return fallback;
    }
}

Settings loadSettings() {
    Settings settings;
    std::map<std::string, std::string> merged;
    std::vector<std::filesystem::path> candidates;
#ifdef _WIN32
    if (const char *appData = std::getenv("APPDATA"))
        candidates.emplace_back(std::filesystem::path(appData) / "UNO Club" / "uno.ini");
#else
    if (const char *home = std::getenv("HOME"))
        candidates.emplace_back(std::filesystem::path(home) / ".config" / "uno-club" / "uno.ini");
#endif
    candidates.emplace_back(std::filesystem::path(GetApplicationDirectory()) / "uno.ini");
#ifndef _WIN32
    candidates.emplace_back(std::filesystem::path(UNO_INSTALL_SYSCONFDIR) / "uno-club" / "uno.ini");
#endif
    for (const auto &candidate : candidates) {
        for (const auto &[key, value] : iniValues(candidate)) {
            if (!value.empty() && merged.find(key) == merged.end()) merged[key] = value;
        }
    }
    if (const auto found = merged.find("network.worker_url"); found != merged.end() && !found->second.empty()) {
        settings.workerUrl = found->second;
    }
    if (const auto found = merged.find("audio.music_enabled"); found != merged.end()) settings.musicEnabled = parseBoolSetting(found->second, settings.musicEnabled);
    if (const auto found = merged.find("audio.effects_enabled"); found != merged.end()) settings.effectsEnabled = parseBoolSetting(found->second, settings.effectsEnabled);
    if (const auto found = merged.find("audio.sfx_volume"); found != merged.end()) settings.sfxVolume = parseFloatSetting(found->second, settings.sfxVolume);
    if (const auto found = merged.find("audio.music_volume"); found != merged.end()) settings.musicVolume = parseFloatSetting(found->second, settings.musicVolume);
    if (const auto found = merged.find("audio.voice_volume"); found != merged.end()) settings.voiceVolume = parseFloatSetting(found->second, settings.voiceVolume);
    auto ruleBool = [&](const char *key, bool &target) {
        if (const auto found = merged.find(std::string("house_rules.") + key); found != merged.end()) {
            target = parseBoolSetting(found->second, target);
        }
    };
    ruleBool("stacking", settings.houseRules.stacking);
    ruleBool("skip_reverse_extra_turn", settings.houseRules.skipReverseExtraTurn);
    ruleBool("draw_until_playable", settings.houseRules.drawUntilPlayable);
    ruleBool("only_drawn_card", settings.houseRules.onlyDrawnCard);
    ruleBool("force_play_drawn", settings.houseRules.forcePlayDrawn);
    ruleBool("missed_uno_penalty", settings.houseRules.missedUnoPenalty);
    ruleBool("seven_zero_swap", settings.houseRules.sevenZeroSwap);
    ruleBool("jump_in", settings.houseRules.jumpIn);
    ruleBool("mercy_rule", settings.houseRules.mercyRule);
    ruleBool("points_to_500", settings.houseRules.pointsTo500);
    if (const auto found = merged.find("house_rules.cpu_difficulty"); found != merged.end()) {
        try {
            settings.cpuDifficulty = std::clamp(std::stoi(found->second), 0, 2);
        } catch (...) {
        }
    }
    return settings;
}

void text(Font font, const std::string &value, float x, float y, float size, Color color, float spacing = 0.5f) {
    DrawTextEx(font, value.c_str(), {x, y}, size, spacing, color);
}

void centeredText(Font font, const std::string &value, float centerX, float y, float size, Color color, float spacing = 0.5f) {
    const Vector2 bounds = MeasureTextEx(font, value.c_str(), size, spacing);
    text(font, value, centerX - bounds.x / 2.0f, y, size, color, spacing);
}

bool button(Font font, Rectangle rect, const char *label, bool primary, bool enabled = true) {
    const Vector2 mouse = GetMousePosition();
    const bool hover = enabled && CheckCollisionPointRec(mouse, rect);
    if (hover) rect.y -= 1.0f;
    Color fill = primary ? kLime : Color{245, 248, 236, 22};
    Color outline = primary ? kLime : Color{236, 244, 224, 52};
    if (!enabled) fill = Fade(fill, 0.35f);
    else if (hover) fill = primary ? Color{229, 250, 145, 255} : Color{245, 248, 236, 40};
    DrawRectangleRounded(rect, 0.2f, 8, fill);
    if (!primary) DrawRectangleRoundedLinesEx(rect, 0.2f, 8, 1.0f, outline);
    const Color labelColor = primary ? Color{24, 33, 20, 255} : WHITE;
    centeredText(font, label, rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f - 10.0f, 17.0f, enabled ? labelColor : Fade(labelColor, 0.4f));
    return hover && enabled && IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
}

int cardValue(const Card &card) { return static_cast<int>(card.mText); }
int cardColor(const Card &card) { return static_cast<int>(card.mColor); }

void drawCard(Font font, Rectangle rect, const Card &card, bool selected, int activeColor = -1) {
    const float radius = 0.13f;
    const int value = std::clamp(cardValue(card), 0, 15);
    const int color = cardColor(card);
    const bool wild = color == 4;
    Color face = wild ? Color{32, 35, 38, 255} : kColors[std::clamp(color, 0, 3)];
    if (selected) {
        DrawRectangleRounded({rect.x - 3, rect.y - 3, rect.width + 6, rect.height + 6}, radius, 10, kLime);
        rect.x -= 1; rect.y -= 2;
    }
    DrawRectangleRounded({rect.x + 3, rect.y + 5, rect.width, rect.height}, radius, 10, Color{0, 0, 0, 80});
    DrawRectangleRounded(rect, radius, 10, Color{248, 246, 232, 255});
    const Rectangle inner{rect.x + 4, rect.y + 4, rect.width - 8, rect.height - 8};
    DrawRectangleRounded(inner, radius, 10, face);
    if (wild) {
        const float barW = inner.width * 0.29f;
        for (int i = 0; i < 4; ++i) {
            DrawRectangleRec({inner.x + i * barW, inner.y + inner.height * 0.80f, barW + 1, inner.height * 0.20f}, kColors[i]);
        }
        if (activeColor >= 0 && activeColor < 4) {
            DrawCircleV({rect.x + rect.width - 10, rect.y + 11}, std::max(3.0f, rect.width * 0.055f), kColors[activeColor]);
        }
    }
    DrawEllipse(static_cast<int>(rect.x + rect.width * 0.50f), static_cast<int>(rect.y + rect.height * 0.51f), rect.width * 0.35f, rect.height * 0.31f, Fade(WHITE, 0.88f));
    DrawEllipse(static_cast<int>(rect.x + rect.width * 0.50f), static_cast<int>(rect.y + rect.height * 0.51f), rect.width * 0.33f, rect.height * 0.29f, wild ? face : face);
    const std::string symbol = kLabels[value];
    const float symbolSize = value >= 10 ? std::max(12.0f, rect.width * 0.22f) : rect.width * 0.46f;
    centeredText(font, symbol, rect.x + rect.width * 0.5f, rect.y + rect.height * 0.43f, symbolSize, WHITE, 0.0f);
    text(font, symbol, rect.x + 7, rect.y + 5, std::max(10.0f, rect.width * 0.15f), WHITE, 0.0f);
    text(font, symbol, rect.x + rect.width - std::max(24.0f, rect.width * 0.33f), rect.y + rect.height - 23, std::max(10.0f, rect.width * 0.15f), WHITE, 0.0f);
    if (selected) DrawRectangleRoundedLinesEx({rect.x - 1, rect.y - 1, rect.width + 2, rect.height + 2}, radius, 10, 2.0f, kLime);
}

void drawCardBack(Font font, Rectangle rect, bool small = false) {
    DrawRectangleRounded({rect.x + 2, rect.y + 3, rect.width, rect.height}, 0.14f, 8, Color{0, 0, 0, 75});
    DrawRectangleRounded(rect, 0.14f, 8, Color{240, 240, 221, 255});
    const Rectangle inset{rect.x + 4, rect.y + 4, rect.width - 8, rect.height - 8};
    DrawRectangleRounded(inset, 0.14f, 8, Color{37, 48, 113, 255});
    DrawRectangleRoundedLinesEx({inset.x + 3, inset.y + 3, inset.width - 6, inset.height - 6}, 0.14f, 8, 1.0f, Fade(WHITE, 0.42f));
    if (!small) {
        DrawEllipse(static_cast<int>(rect.x + rect.width * .5f), static_cast<int>(rect.y + rect.height * .5f), rect.width * .34f, rect.height * .25f, Color{235, 70, 65, 255});
        centeredText(font, "UNO", rect.x + rect.width * .5f, rect.y + rect.height * .42f, std::max(8.0f, rect.width * .3f), WHITE, 0.0f);
    }
}

void drawBackground() {
    const int w = GetScreenWidth(), h = GetScreenHeight();
    ClearBackground(kBackground);
    DrawCircleGradient(w * 0.77f, h * 0.18f, h * 0.48f, Fade(Color{110, 150, 70, 255}, 0.08f), Fade(kBackground, 0.0f));
    for (int i = 0; i < 7; ++i) {
        DrawCircleLines(w - i * 95, 50 + i * 26, 110 + i * 18, Fade(WHITE, 0.025f));
    }
}

void drawBrand(Font font, Texture2D mic, Texture2D micOff, bool muted, int width, const char *onlineLabel, float remoteLevel = 0.0f, float inputLevel = 0.0f) {
    DrawCircle(62, 47, 17, kLime);
    centeredText(font, "U", 62, 34, 22, Color{23, 31, 20, 255});
    text(font, "UNO", 88, 34, 19, WHITE, 1.5f);
    text(font, "CLUB", 137, 36, 12, kMuted, 1.2f);
    DrawCircle(width - 147, 46, 4, Color{164, 222, 113, 255});
    text(font, onlineLabel, width - 134, 39, 11, kMuted, 1.0f);
    const Rectangle micRect{static_cast<float>(width - 51), 29, 34, 34};
    DrawCircleLines(static_cast<int>(micRect.x + 17), static_cast<int>(micRect.y + 17), 17, Fade(WHITE, 0.20f));
    const Texture2D icon = muted && micOff.id ? micOff : mic;
    if (icon.id) {
        const Color tint = muted ? kMuted : kLime;
        DrawTexturePro(icon, {0, 0, static_cast<float>(icon.width), static_cast<float>(icon.height)},
            {micRect.x + 8, micRect.y + 8, 18, 18}, {0, 0}, 0, tint);
    } else {
        text(font, muted ? "M" : "V", micRect.x + 11, micRect.y + 8, 13, muted ? kMuted : kLime);
    }
    for (int i = 0; i < 4; ++i) {
        const float threshold = 0.16f + static_cast<float>(i) * 0.2f;
        const float barHeight = 4.0f + static_cast<float>(i) * 3.0f;
        const float x = static_cast<float>(width - 96 + i * 8);
        Color color = Fade(kMuted, 0.22f);
        if (!muted && inputLevel > threshold) color = WHITE;
        if (remoteLevel > threshold) color = kLime;
        DrawRectangleRounded({x, 68.0f - barHeight, 4, barHeight}, 0.35f, 2, color);
    }
}

void drawColorPicker(Font font, int selected, int width, int height, float openAmount = 1.0f) {
    const float amount = smooth01(openAmount);
    DrawRectangle(0, 0, width, height, Fade(kBlack, 0.72f * amount));
    Rectangle panel{width * .5f - 220, height * .5f - 142 + (1.0f - amount) * 16.0f, 440, 284};
    DrawRectangleRounded(panel, .08f, 12, kPanel);
    DrawRectangleRoundedLinesEx(panel, .08f, 12, 1.2f, Fade(WHITE, .18f));
    text(font, "WILD CARD", panel.x + 34, panel.y + 28, 12, kLime, 1.4f);
    text(font, "Pick the next color", panel.x + 34, panel.y + 58, 25, WHITE, -.2f);
    const std::array<const char *, 4> names{"RED", "YELLOW", "GREEN", "BLUE"};
    for (int i = 0; i < 4; ++i) {
        Rectangle r{panel.x + 37 + i * 91.0f, panel.y + 123, 67, 67};
        DrawCircle(static_cast<int>(r.x + 34), static_cast<int>(r.y + 34), 33, selected == i ? WHITE : Fade(WHITE, .14f));
        DrawCircle(static_cast<int>(r.x + 34), static_cast<int>(r.y + 34), 28, kColors[i]);
        centeredText(font, names[i], r.x + 34, r.y + 76, 10.5f, selected == i ? WHITE : kMuted, 0.7f);
    }
    centeredText(font, "← → choose     A / ENTER confirm     B cancel", width * .5f, panel.y + 242, 11, kMuted, .3f);
}

std::string applyRemoteAction(uno::Game &game, const json &action) {
    const std::string kind = action.value("kind", "");
    const int player = action.value("player", -1);
    bool ok = false;
    if (kind == "play") ok = game.play(player, action.value("index", -1), action.value("color", 0));
    else if (kind == "draw") ok = game.draw(player);
    else if (kind == "pass") ok = game.pass(player);
    else if (kind == "uno") ok = game.callUno(player);
    if (!ok) std::cerr << "Ignored invalid peer action: " << action.dump() << '\n';
    return ok ? kind : std::string{};
}

json rulesToJson(const uno::HouseRules &rules) {
    return {{"stacking", rules.stacking},
            {"skipReverseExtraTurn", rules.skipReverseExtraTurn},
            {"drawUntilPlayable", rules.drawUntilPlayable},
            {"onlyDrawnCard", rules.onlyDrawnCard},
            {"forcePlayDrawn", rules.forcePlayDrawn},
            {"missedUnoPenalty", rules.missedUnoPenalty},
            {"sevenZeroSwap", rules.sevenZeroSwap},
            {"jumpIn", rules.jumpIn},
            {"mercyRule", rules.mercyRule},
            {"pointsTo500", rules.pointsTo500}};
}

uno::HouseRules rulesFromJson(const json &data) {
    uno::HouseRules rules;
    rules.stacking = data.value("stacking", rules.stacking);
    rules.skipReverseExtraTurn = data.value("skipReverseExtraTurn", rules.skipReverseExtraTurn);
    rules.drawUntilPlayable = data.value("drawUntilPlayable", rules.drawUntilPlayable);
    rules.onlyDrawnCard = data.value("onlyDrawnCard", rules.onlyDrawnCard);
    rules.forcePlayDrawn = data.value("forcePlayDrawn", rules.forcePlayDrawn);
    rules.missedUnoPenalty = data.value("missedUnoPenalty", rules.missedUnoPenalty);
    rules.sevenZeroSwap = data.value("sevenZeroSwap", rules.sevenZeroSwap);
    rules.jumpIn = data.value("jumpIn", rules.jumpIn);
    rules.mercyRule = data.value("mercyRule", rules.mercyRule);
    rules.pointsTo500 = data.value("pointsTo500", rules.pointsTo500);
    return rules;
}
}

int main(int argc, char **argv) {
    Settings settings = loadSettings();
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--worker" && i + 1 < argc) settings.workerUrl = argv[++i];
        else if (arg == "--no-music") settings.musicEnabled = false;
        else if (arg == "--no-effects") settings.effectsEnabled = false;
        else if (arg == "--music-volume" && i + 1 < argc) settings.musicVolume = parseFloatSetting(argv[++i], settings.musicVolume);
        else if (arg == "--sfx-volume" && i + 1 < argc) settings.sfxVolume = parseFloatSetting(argv[++i], settings.sfxVolume);
        else if (arg == "--voice-volume" && i + 1 < argc) settings.voiceVolume = parseFloatSetting(argv[++i], settings.voiceVolume);
        else if (arg == "--help" || arg == "-h") {
            std::cout << "UNO Club native client\n"
                         "  --worker ws[s]://host/match  override the worker URL from uno.ini\n"
                         "  --no-music                   disable lobby/table music for this run\n"
                         "  --no-effects                 disable sound effects for this run\n"
                         "  --music-volume 0..1.5        override music volume\n"
                         "  --sfx-volume 0..1.5          override sound-effect volume\n"
                         "  --voice-volume 0..1.5        override remote voice volume\n";
            return 0;
        }
    }

    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT | FLAG_WINDOW_HIGHDPI);
    InitWindow(1280, 800, "UNO CLUB · play together");
    SetTargetFPS(60);
    SetExitKey(KEY_NULL);
    Font font = GetFontDefault();
    bool ownsFont = false;
    const std::string fontFile = assetPath("SpaceGrotesk-wght.ttf");
    if (FileExists(fontFile.c_str())) {
        Font loaded = LoadFontEx(fontFile.c_str(), 128, nullptr, 0);
        if (loaded.texture.id) { font = loaded; ownsFont = true; }
    }
    if (font.texture.id) {
        GenTextureMipmaps(&font.texture);
        SetTextureFilter(font.texture, TEXTURE_FILTER_TRILINEAR);
    }
    Texture2D micIcon = loadSvgTexture(assetPath("mic.svg"), 64);
    if (micIcon.id) {
        GenTextureMipmaps(&micIcon);
        SetTextureFilter(micIcon, TEXTURE_FILTER_TRILINEAR);
    }
    Texture2D micOffIcon = loadSvgTexture(assetPath("mic-off.svg"), 64);
    if (micOffIcon.id) {
        GenTextureMipmaps(&micOffIcon);
        SetTextureFilter(micOffIcon, TEXTURE_FILTER_TRILINEAR);
    }

    uno::Game game;
    VoiceChat voice;
    voice.startPlayback();
    voice.setEffectsEnabled(settings.effectsEnabled);
    voice.setMusicEnabled(settings.musicEnabled);
    voice.setSfxVolume(settings.sfxVolume);
    voice.setMusicVolume(settings.musicVolume);
    voice.setVoiceVolume(settings.voiceVolume);
    GameAudio audio(voice);
    audio.load([](const char *filename) { return assetPath((std::string("audio/") + filename).c_str()); });
    MatchClient match(voice);
    Screen screen = Screen::Lobby;
    std::string playerName = "Player";
    std::string status = "Two seats. Shuffle up.";
    std::string opponentName = "Opponent";
    bool gameStarted = false;
    bool wildPicker = false;
    int wildSelected = 0;
    int selectedCard = 0;
    float controllerRepeat = 0.0f;
    float toastTime = 0.0f;
    std::string toast;
    bool micMuted = false;
    bool cpuMode = false;
    float cpuTimer = 0.0f;
    bool pendingCpuMode = false;
    uno::HouseRules pendingRules = settings.houseRules;
    uno::HouseRules activeRules = settings.houseRules;
    int pendingDifficulty = settings.cpuDifficulty;
    uno::CpuDifficulty activeDifficulty = uno::CpuDifficulty::Normal;
    int rulesFocus = 0;
    std::array<int, 2> matchScores{0, 0};
    bool roundScored = false;
    bool musicEnabled = settings.musicEnabled;
    bool previousGameOver = false;
    bool previousPeerConnected = false;
    bool previousOpponentUno = false;
    int previousCurrentPlayer = -1;
    int previousPendingDraw = 0;
    std::vector<FlyingCard> flyingCards;
    std::vector<float> cardLift;
    Card displayTop{};
    bool hasDisplayTop = false;
    Card previousSnapshotTop{};
    bool hasPreviousSnapshotTop = false;
    bool topAnimPending = false;
    int topAnimActor = -1;
    int lastHandSize = -1;
    int lastOpponentCards = -1;
    bool dealSpawned = false;
    float wildPickerAge = 0.0f;
    float toastAge = 0.0f;

    auto resetCardAnimations = [&]() {
        flyingCards.clear();
        cardLift.clear();
        hasDisplayTop = false;
        hasPreviousSnapshotTop = false;
        topAnimPending = false;
        topAnimActor = -1;
        lastHandSize = -1;
        lastOpponentCards = -1;
        dealSpawned = false;
        wildPickerAge = 0.0f;
    };
    auto showToast = [&](const std::string &value) { toast = value; toastTime = 2.3f; toastAge = 0.0f; };
    struct RuleRow {
        const char *label;
        const char *desc;
        bool *value;
    };
    auto ruleRows = [&]() {
        return std::vector<RuleRow>{
            {"Stacking draw cards", "+2/+4 can be answered with another draw card", &pendingRules.stacking},
            {"Skip/Reverse extra turn", "In 2-player, Skip & Reverse let you play again", &pendingRules.skipReverseExtraTurn},
            {"Draw until playable", "Keep drawing until a card matches", &pendingRules.drawUntilPlayable},
            {"Only drawn card after draw", "After drawing, only that card may be played", &pendingRules.onlyDrawnCard},
            {"Force play drawn card", "If a drawn card can play, you must play a card", &pendingRules.forcePlayDrawn},
            {"Missed UNO penalty", "Playing to 1 card without UNO costs 2 cards", &pendingRules.missedUnoPenalty},
            {"7-0 hand swap", "7 swaps hands · 0 rotates hands (swap in 2P)", &pendingRules.sevenZeroSwap},
            {"Jump-In exact match", "Play an exact duplicate of the top card out of turn", &pendingRules.jumpIn},
            {"Mercy rule (25 cards)", "Reaching 25 cards loses the round", &pendingRules.mercyRule},
            {"First to 500 points", "Score rounds from leftover cards; first to 500 wins", &pendingRules.pointsTo500},
        };
    };
    auto houseRowCount = [&]() { return static_cast<int>(ruleRows().size()) + (pendingCpuMode ? 1 : 0); };
    auto toggleRuleRow = [&](int row, int direction = 1) {
        if (pendingCpuMode && row == 0) {
            pendingDifficulty = (pendingDifficulty + direction + 3) % 3;
            audio.play("select", 0.7f);
            return;
        }
        const int index = row - (pendingCpuMode ? 1 : 0);
        auto rows = ruleRows();
        if (index >= 0 && index < static_cast<int>(rows.size()) && rows[static_cast<std::size_t>(index)].value) {
            *rows[static_cast<std::size_t>(index)].value = !*rows[static_cast<std::size_t>(index)].value;
            audio.play("mic-toggle", 0.55f);
        }
    };
    auto submitAction = [&](const json &action) -> bool {
        const std::string kind = action.value("kind", "");
        bool ok = false;
        if (kind == "play") ok = game.play(action.value("player", -1), action.value("index", -1), action.value("color", 0));
        else if (kind == "draw") ok = game.draw(action.value("player", -1));
        else if (kind == "pass") ok = game.pass(action.value("player", -1));
        else if (kind == "uno") ok = game.callUno(action.value("player", -1));
        if (!ok) {
            audio.play("error", 0.8f);
            showToast("That move is not legal right now.");
            return false;
        }
        {
            const auto after = game.snapshot(action.value("player", -1));
            if (!after.hand.empty()) {
                const int lastIndex = static_cast<int>(after.hand.size()) - 1;
                selectedCard = kind == "draw" ? lastIndex : std::clamp(selectedCard, 0, lastIndex);
            }
        }
        if (kind == "play") audio.cardPlaced();
        else if (kind == "draw") audio.cardSlid();
        else if (kind == "pass") audio.play("card-slide", 0.55f);
        else if (kind == "uno") audio.play("uno");
        if (!cpuMode) match.sendGame({{"type", "action"}, {"action", action}});
        return true;
    };
    auto startSearch = [&]() {
        match.leave();
        cpuMode = false;
        cpuTimer = 0.0f;
        activeRules = pendingRules;
        matchScores = {0, 0};
        roundScored = false;
        micMuted = false;
        voice.start();
        audio.play("click");
        match.connect(settings.workerUrl, playerName);
        screen = Screen::Queue;
        status = "Connecting to matchmaking…";
    };
    auto cancelSearch = [&]() {
        match.leave();
        audio.play("back", 0.75f);
        cpuMode = false;
        cpuTimer = 0.0f;
        gameStarted = false;
        previousGameOver = false;
        previousCurrentPlayer = -1;
        previousPendingDraw = 0;
        previousOpponentUno = false;
        resetCardAnimations();
        screen = Screen::Lobby;
        status = "Search cancelled.";
    };
    auto leaveMatch = [&]() {
        match.leave();
        audio.play("back", 0.75f);
        cpuMode = false;
        cpuTimer = 0.0f;
        opponentName = "Opponent";
        gameStarted = false;
        wildPicker = false;
        previousGameOver = false;
        previousCurrentPlayer = -1;
        previousPendingDraw = 0;
        previousOpponentUno = false;
        resetCardAnimations();
        screen = Screen::Lobby;
        status = "Two seats. Shuffle up.";
    };
    auto toggleMic = [&]() {
        micMuted = !micMuted;
        match.setMuted(micMuted);
        audio.play("mic-toggle", 0.75f);
        showToast(micMuted ? "Microphone muted" : "Microphone live");
    };
    auto toggleMusic = [&]() {
        musicEnabled = !musicEnabled;
        voice.setMusicEnabled(musicEnabled);
        audio.play(musicEnabled ? "confirm" : "back", 0.65f);
        showToast(musicEnabled ? "Music on" : "Music off");
    };
    auto startCpuGame = [&]() {
        match.leave();
        cpuMode = true;
        cpuTimer = 0.7f;
        activeRules = pendingRules;
        activeDifficulty = static_cast<uno::CpuDifficulty>(pendingDifficulty);
        matchScores = {0, 0};
        roundScored = false;
        opponentName = "CPU";
        wildPicker = false;
        selectedCard = 0;
        previousGameOver = false;
        previousCurrentPlayer = -1;
        previousPendingDraw = 0;
        previousOpponentUno = false;
        resetCardAnimations();
        std::random_device random;
        const uint32_t seed = (static_cast<uint32_t>(random()) << 16) ^ static_cast<uint32_t>(random());
        game.setRules(activeRules);
        game.start(seed);
        gameStarted = true;
        screen = Screen::Game;
        status = "Local table · you vs the CPU";
        audio.play("click");
        audio.play("shuffle");
        audio.play("card-fan", 0.55f);
        showToast("Playing against the CPU");
    };
    auto openRules = [&](bool cpu) {
        pendingCpuMode = cpu;
        rulesFocus = 0;
        screen = Screen::HouseRules;
        audio.play("click", 0.7f);
    };
    auto backToLobby = [&]() {
        audio.play("back", 0.7f);
        screen = Screen::Lobby;
        status = "Two seats. Shuffle up.";
    };
    auto confirmRules = [&]() {
        if (pendingCpuMode) startCpuGame();
        else startSearch();
    };
    auto startNextRound = [&]() {
        if (!cpuMode && !match.host()) {
            showToast("Waiting for the host to start the next round");
            return;
        }
        resetCardAnimations();
        previousGameOver = false;
        previousCurrentPlayer = -1;
        previousPendingDraw = 0;
        previousOpponentUno = false;
        selectedCard = 0;
        wildPicker = false;
        roundScored = false;
        cpuTimer = 0.7f;
        std::random_device random;
        const uint32_t seed = (static_cast<uint32_t>(random()) << 16) ^ static_cast<uint32_t>(random());
        game.setRules(activeRules);
        game.start(seed);
        gameStarted = true;
        screen = Screen::Game;
        audio.play("shuffle");
        audio.play("card-fan", 0.55f);
        if (!cpuMode) match.sendGame({{"type", "start"}, {"seed", seed}, {"rules", rulesToJson(activeRules)}});
        showToast("Next round");
    };

    while (!WindowShouldClose()) {
        const float dt = GetFrameTime();
        match.update();
        match.tickVoice();
        if (toastTime > 0) { toastTime -= dt; toastAge += dt; }
        if (wildPicker) wildPickerAge += dt;
        else wildPickerAge = 0.0f;
        const int viewerPlayer = cpuMode ? 0 : match.player();

        if (match.matched() && screen != Screen::Game) {
            screen = Screen::Game;
            opponentName = match.opponentName();
            status = "Opponent found · setting up the peer connection";
            audio.play("match-found");
        }
        if (match.queued() && screen == Screen::Queue) status = match.status();
        if (match.matched() && !gameStarted && match.channelOpen() && match.host()) {
            std::random_device random;
            const uint32_t seed = (static_cast<uint32_t>(random()) << 16) ^ static_cast<uint32_t>(random());
            game.setRules(activeRules);
            game.start(seed);
            gameStarted = true;
            previousGameOver = false;
            previousCurrentPlayer = -1;
            previousPendingDraw = 0;
            previousOpponentUno = false;
            resetCardAnimations();
            audio.play("shuffle");
            audio.play("card-fan", 0.55f);
            match.sendGame({{"type", "start"}, {"seed", seed}, {"rules", rulesToJson(activeRules)}});
        }
        for (const auto &message : match.takeGameMessages()) {
            const std::string type = message.value("type", "");
            if (type == "start" && match.player() == 1 && (!gameStarted || previousGameOver)) {
                if (message.contains("rules")) {
                    activeRules = rulesFromJson(message["rules"]);
                    pendingRules = activeRules;
                }
                roundScored = false;
                game.setRules(activeRules);
                game.start(message.value("seed", 0u));
                gameStarted = true;
                previousGameOver = false;
                previousCurrentPlayer = -1;
                previousPendingDraw = 0;
                previousOpponentUno = false;
                resetCardAnimations();
                audio.play("shuffle");
                audio.play("card-fan", 0.55f);
            } else if (type == "action" && message.contains("action") && gameStarted) {
                const std::string kind = applyRemoteAction(game, message["action"]);
                if (kind == "play") audio.cardPlaced(0.55f);
                else if (kind == "draw") audio.cardSlid(0.55f);
                else if (kind == "pass") audio.play("card-slide", 0.35f);
                else if (kind == "uno") audio.play("uno", 0.75f);
            }
        }
        if (match.peerConnected() && !previousPeerConnected) audio.play("confirm", 0.75f);
        previousPeerConnected = match.peerConnected();
        if (gameStarted && viewerPlayer >= 0) {
            const auto snap = game.snapshot(viewerPlayer);
            if (!hasPreviousSnapshotTop) {
                previousSnapshotTop = snap.top;
                hasPreviousSnapshotTop = true;
            } else if (snap.top != previousSnapshotTop) {
                topAnimPending = true;
                topAnimActor = previousCurrentPlayer;
                previousSnapshotTop = snap.top;
            }
            if (!previousGameOver && snap.gameOver) {
                if (activeRules.pointsTo500 && !roundScored && snap.winner >= 0) {
                    const int loser = 1 - snap.winner;
                    matchScores[static_cast<std::size_t>(snap.winner)] += uno::handPoints(game.snapshot(loser).hand);
                    roundScored = true;
                }
                audio.play(snap.winner == viewerPlayer ? "win" : "lose");
            }
            if (previousCurrentPlayer >= 0 && previousCurrentPlayer != viewerPlayer && snap.currentPlayer == viewerPlayer && !snap.gameOver) {
                audio.play("select", 0.45f);
            }
            if (snap.pendingDraw > previousPendingDraw) audio.play("chip", 0.75f);
            previousGameOver = snap.gameOver;
            previousCurrentPlayer = snap.currentPlayer;
            previousPendingDraw = snap.pendingDraw;
            previousOpponentUno = snap.opponentUno;
        }
        if (cpuMode && gameStarted && screen == Screen::Game) {
            const auto cpuState = game.snapshot(1);
            if (!cpuState.gameOver) {
                uno::CpuAction action;
                bool hasAction = false;
                if (cpuState.currentPlayer == 1) {
                    action = uno::chooseCpuAction(game, 1, activeDifficulty);
                    hasAction = true;
                } else if (activeRules.jumpIn) {
                    action = uno::chooseCpuJumpIn(game, 1, activeDifficulty);
                    hasAction = action.kind == "play";
                }
                if (hasAction) {
                    cpuTimer -= dt;
                    if (cpuTimer <= 0.0f) {
                        if (uno::applyCpuAction(game, action)) {
                            if (action.kind == "play") audio.cardPlaced(0.55f);
                            else if (action.kind == "draw") audio.cardSlid(0.55f);
                            else if (action.kind == "pass") audio.play("card-slide", 0.35f);
                            else if (action.kind == "uno") audio.play("uno", 0.8f);
                            const auto after = game.snapshot(1);
                            if (action.kind == "play" && after.hand.size() == 1) audio.play("uno", 0.75f);
                            const float baseDelay = activeDifficulty == uno::CpuDifficulty::Easy ? 1.15f
                                : activeDifficulty == uno::CpuDifficulty::Hard ? 0.55f : 0.75f;
                            cpuTimer = action.kind == "uno" ? 0.35f : after.drewThisTurn ? baseDelay * 0.7f : baseDelay;
                        } else {
                            std::cerr << "CPU action could not be applied: " << action.kind << '\n';
                            cpuTimer = 1.0f;
                        }
                    }
                }
            }
        }
        if (match.matched() && match.peerConnected() && !gameStarted) status = "Peer connected · waiting for the game table";
        if (screen == Screen::Game && !cpuMode && !match.matched()) {
            const bool hadGame = gameStarted;
            screen = Screen::Lobby;
            gameStarted = false;
            previousGameOver = false;
            previousCurrentPlayer = -1;
            previousPendingDraw = 0;
            previousOpponentUno = false;
            if (hadGame) resetCardAnimations();
            if (hadGame) audio.play("back", 0.6f);
            status = match.status();
        }

        const int sw = GetScreenWidth(), sh = GetScreenHeight();
        const bool gamepad = IsGamepadAvailable(0);
        const bool aPressed = gamepad && IsGamepadButtonPressed(0, GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
        const bool bPressed = gamepad && IsGamepadButtonPressed(0, GAMEPAD_BUTTON_RIGHT_FACE_RIGHT);
        const bool xPressed = gamepad && IsGamepadButtonPressed(0, GAMEPAD_BUTTON_RIGHT_FACE_LEFT);
        const bool yPressed = gamepad && IsGamepadButtonPressed(0, GAMEPAD_BUTTON_RIGHT_FACE_UP);
        const bool leftPressed = IsKeyPressed(KEY_LEFT) || (gamepad && IsGamepadButtonPressed(0, GAMEPAD_BUTTON_LEFT_FACE_LEFT));
        const bool rightPressed = IsKeyPressed(KEY_RIGHT) || (gamepad && IsGamepadButtonPressed(0, GAMEPAD_BUTTON_LEFT_FACE_RIGHT));
        const bool upPressed = IsKeyPressed(KEY_UP) || (gamepad && IsGamepadButtonPressed(0, GAMEPAD_BUTTON_LEFT_FACE_UP));
        const bool downPressed = IsKeyPressed(KEY_DOWN) || (gamepad && IsGamepadButtonPressed(0, GAMEPAD_BUTTON_LEFT_FACE_DOWN));
        const bool confirmPressed = IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER) || aPressed;
        const bool escapePressed = IsKeyPressed(KEY_ESCAPE);
        const bool cancelPressed = escapePressed || bPressed;
        const bool musicPressed = (screen != Screen::Lobby && IsKeyPressed(KEY_N)) ||
            (gamepad && IsGamepadButtonPressed(0, GAMEPAD_BUTTON_MIDDLE_LEFT));
        if (musicPressed) toggleMusic();

        if (screen == Screen::Lobby) {
            if (IsKeyPressed(KEY_BACKSPACE) && !playerName.empty()) playerName.pop_back();
            int character = GetCharPressed();
            while (character > 0) {
                if (character >= 32 && character <= 126 && playerName.size() < 18) playerName.push_back(static_cast<char>(character));
                character = GetCharPressed();
            }
            if (((IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL)) && IsKeyPressed(KEY_C)) || xPressed) openRules(true);
            else if (confirmPressed || IsKeyPressed(KEY_SPACE)) openRules(false);
        } else if (screen == Screen::HouseRules) {
            const int rows = houseRowCount();
            const int totalFocus = rows + 2;
            if (rulesFocus < 0 || rulesFocus >= totalFocus) rulesFocus = 0;
            if (upPressed) {
                rulesFocus = (rulesFocus + totalFocus - 1) % totalFocus;
                audio.play("navigate", 0.45f);
            }
            if (downPressed) {
                rulesFocus = (rulesFocus + 1) % totalFocus;
                audio.play("navigate", 0.45f);
            }
            if (leftPressed && rulesFocus < rows) toggleRuleRow(rulesFocus, -1);
            if (rightPressed && rulesFocus < rows) toggleRuleRow(rulesFocus, 1);
            if (confirmPressed || IsKeyPressed(KEY_SPACE)) {
                if (rulesFocus < rows) toggleRuleRow(rulesFocus, 1);
                else if (rulesFocus == rows) confirmRules();
                else backToLobby();
            }
            if (cancelPressed) backToLobby();
        } else if (screen == Screen::Queue) {
            if (cancelPressed) cancelSearch();
        } else if (screen == Screen::Game && gameStarted) {
            const auto view = game.snapshot(viewerPlayer);
            auto moveSelected = [&](int delta) {
                if (view.hand.empty() || delta == 0) return;
                const int size = static_cast<int>(view.hand.size());
                const int next = (selectedCard + delta) % size;
                selectedCard = next < 0 ? next + size : next;
                audio.play("navigate", 0.45f);
            };
            auto moveWild = [&](int delta) {
                wildSelected = (wildSelected + delta) % 4;
                if (wildSelected < 0) wildSelected += 4;
                audio.play("navigate", 0.5f);
            };
            auto isPlayable = [&](const Card &card) {
                Card candidate = card;
                return candidate.CanBePlayedAfter(view.matchingCard);
            };
            if (wildPicker) {
                if (leftPressed) moveWild(-1);
                if (rightPressed) moveWild(1);
                if (cancelPressed) {
                    wildPicker = false;
                    audio.play("back", 0.65f);
                }
                if (confirmPressed && submitAction({{"kind", "play"}, {"player", viewerPlayer}, {"index", selectedCard}, {"color", wildSelected}})) {
                    audio.play("confirm", 0.45f);
                    wildPicker = false;
                }
            } else if (!view.gameOver) {
                if (leftPressed) moveSelected(-1);
                if (rightPressed) moveSelected(1);
                if ((aPressed || IsKeyPressed(KEY_ENTER)) && selectedCard >= 0 && selectedCard < static_cast<int>(view.hand.size())) {
                    const Card &card = view.hand[selectedCard];
                    const bool myTurn = view.currentPlayer == viewerPlayer;
                    const bool canJump = !myTurn && activeRules.jumpIn && view.pendingDraw == 0 &&
                                         card.mColor == view.top.mColor && card.mText == view.top.mText;
                    if (myTurn || canJump) {
                        if (card.mColor == UNO::Game::CardColor::BLACK && isPlayable(card)) {
                            wildPicker = true;
                            audio.play("wild-open");
                        } else submitAction({{"kind", "play"}, {"player", viewerPlayer}, {"index", selectedCard}, {"color", static_cast<int>(card.mColor)}});
                    }
                }
                if ((bPressed || IsKeyPressed(KEY_SPACE)) && view.currentPlayer == viewerPlayer) {
                    if (view.drewThisTurn) submitAction({{"kind", "pass"}, {"player", viewerPlayer}});
                    else submitAction({{"kind", "draw"}, {"player", viewerPlayer}});
                }
                if ((xPressed || IsKeyPressed(KEY_U)) && view.hand.size() == 1) submitAction({{"kind", "uno"}, {"player", viewerPlayer}});
                if (!cpuMode && (yPressed || IsKeyPressed(KEY_M))) toggleMic();
            }
            if (escapePressed) leaveMatch();
            if (gamepad) {
                const float axis = GetGamepadAxisMovement(0, GAMEPAD_AXIS_LEFT_X);
                const int dir = axis > .65f ? 1 : axis < -.65f ? -1 : 0;
                if (dir && controllerRepeat <= 0 && !wildPicker && !view.hand.empty()) {
                    moveSelected(dir);
                    controllerRepeat = .18f;
                }
                controllerRepeat -= dt;
            }
            const Vector2 mouse = GetMousePosition();
            if (wildPicker && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                for (int color = 0; color < 4; ++color) {
                    Rectangle choice{sw * .5f - 183 + color * 91.0f, sh * .5f - 19 + (1.0f - smooth01(wildPickerAge / 0.18f)) * 16.0f, 67, 67};
                    if (CheckCollisionPointRec(mouse, choice)) {
                        wildSelected = color;
                        if (submitAction({{"kind", "play"}, {"player", viewerPlayer}, {"index", selectedCard}, {"color", wildSelected}})) {
                            audio.play("confirm", 0.45f);
                            wildPicker = false;
                        }
                        break;
                    }
                }
            } else if ((view.currentPlayer == viewerPlayer || activeRules.jumpIn) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                // Match the drawn hand layout exactly so clicks land on the visible card.
                const float cardW = std::min(84.0f, (sw - 100.0f) / std::max<std::size_t>(1, std::min<std::size_t>(view.hand.size(), 7)));
                const float cardH = cardW * 1.43f;
                const float available = sw - 98.0f;
                const float gap = view.hand.size() > 1 ? std::min(cardW - 21.0f, (available - cardW) / (view.hand.size() - 1)) : 0.0f;
                const float total = cardW + gap * (view.hand.size() > 0 ? view.hand.size() - 1 : 0);
                const float startX = (sw - total) * .5f;
                const float y = sh - cardH - 31.0f;
                for (int i = static_cast<int>(view.hand.size()) - 1; i >= 0; --i) {
                    Rectangle r{startX + i * gap, y, cardW, cardH};
                    if (i == selectedCard) r.y -= 13.0f;
                    if (CheckCollisionPointRec(mouse, r)) {
                        selectedCard = i;
                        const Card &card = view.hand[i];
                        const bool myTurn = view.currentPlayer == viewerPlayer;
                        const bool canJump = !myTurn && activeRules.jumpIn && view.pendingDraw == 0 &&
                                             card.mColor == view.top.mColor && card.mText == view.top.mText;
                        if (myTurn || canJump) {
                            if (card.mColor == UNO::Game::CardColor::BLACK && isPlayable(card)) {
                                wildPicker = true;
                                audio.play("wild-open");
                            } else submitAction({{"kind", "play"}, {"player", viewerPlayer}, {"index", i}, {"color", static_cast<int>(card.mColor)}});
                        }
                        break;
                    }
                }
                Rectangle drawRect{sw - 190.0f, sh - cardH - 90.0f, 146, 44};
                if (CheckCollisionPointRec(mouse, drawRect) && view.currentPlayer == viewerPlayer) {
                    if (view.drewThisTurn) submitAction({{"kind", "pass"}, {"player", viewerPlayer}});
                    else submitAction({{"kind", "draw"}, {"player", viewerPlayer}});
                }
                Rectangle unoRect{sw - 354.0f, sh - cardH - 90.0f, 146, 44};
                if (CheckCollisionPointRec(mouse, unoRect) && view.hand.size() == 1) submitAction({{"kind", "uno"}, {"player", viewerPlayer}});
                Rectangle leaveRect{sw - 142.0f, 24.0f, 112.0f, 34.0f};
                if (CheckCollisionPointRec(mouse, leaveRect)) leaveMatch();
                Rectangle micRect{sw - 51.0f, 29.0f, 34.0f, 34.0f};
                if (!cpuMode && CheckCollisionPointRec(mouse, micRect)) toggleMic();
            }
        }

        BeginDrawing();
        drawBackground();
        const char *onlineLabel = screen == Screen::Lobby ? "TABLE OPEN" : screen == Screen::Queue ? "SEARCHING" : screen == Screen::HouseRules ? (pendingCpuMode ? "CPU SETUP" : "HOUSE RULES") : cpuMode ? "VS CPU" : "IN A MATCH";
        drawBrand(font, micIcon, micOffIcon, micMuted || !match.voiceAvailable(), sw, onlineLabel, match.remoteLevel(), micMuted ? 0.0f : match.inputLevel());

        if (screen == Screen::Lobby) {
            const float top = sh > 720 ? 190.0f : 125.0f;
            text(font, "✦  YOUR NEXT FAVORITE TABLE", 74, top, 11, kMuted, 1.2f);
            text(font, "One more", 70, top + 44, std::min(93.0f, sw * .085f), WHITE, -4.0f);
            text(font, "round?", 70, top + 130, std::min(93.0f, sw * .085f), kLime, -4.0f);
            text(font, "A quick game, a little friendly chaos, and", 76, top + 246, 16, kMuted);
            text(font, "your people right there at the table.", 76, top + 271, 16, kMuted);
            text(font, "YOUR TABLE NAME", 78, top + 330, 11, kMuted, 1.1f);
            Rectangle nameRect{74, top + 352, std::min(360.0f, sw * .31f), 48};
            DrawRectangleRounded(nameRect, .13f, 8, Color{255, 255, 255, 12});
            DrawRectangleRoundedLinesEx(nameRect, .13f, 8, 1, Fade(WHITE, .15f));
            text(font, playerName + (static_cast<int>(GetTime() * 2) % 2 ? "▏" : ""), nameRect.x + 15, nameRect.y + 13, 17, WHITE);
            Rectangle startRect{nameRect.x, nameRect.y + 62, nameRect.width * .48f, 54};
            Rectangle cpuRect{nameRect.x + nameRect.width * .52f, nameRect.y + 62, nameRect.width * .48f, 54};
            if (button(font, startRect, "Find a table ↗", true) || IsKeyPressed(KEY_SPACE)) openRules(false);
            if (button(font, cpuRect, "Play vs CPU", false)) openRules(true);
            text(font, status, nameRect.x, startRect.y + 65, 12, kMuted);
            text(font, "A  ONLINE     X  VS CPU     B  BACK      ·      CONTROLLER READY", 76, sh - 56.0f, 11, kMuted, .8f);

            const float artX = sw * .57f, artY = top - 8, artW = sw * .36f, artH = std::min(470.0f, sh * .66f);
            Rectangle art{artX, artY, artW, artH};
            DrawRectangleRounded(art, .06f, 12, Color{38, 57, 42, 255});
            DrawRectangleRoundedLinesEx(art, .06f, 12, 1, Fade(WHITE, .10f));
            for (int i = 0; i < 3; ++i) DrawEllipseLines(artX + artW * .52f, artY + artH * .46f, artW * (.25f + i * .12f), artH * (.23f + i * .11f), Fade(WHITE, .08f));
            Card artCards[4] = {Card(UNO::Game::CardColor::RED, UNO::Game::CardText::FIVE), Card(UNO::Game::CardColor::YELLOW, UNO::Game::CardText::REVERSE), Card(UNO::Game::CardColor::GREEN, UNO::Game::CardText::TWO), Card(UNO::Game::CardColor::BLUE, UNO::Game::CardText::WILD)};
            const float cw = std::min(108.0f, artW * .22f), ch = cw * 1.43f;
            const float centerX = artX + artW * .5f, centerY = artY + artH * .48f;
            const std::array<float, 4> angle{-18, -6, 8, 20};
            for (int i = 0; i < 4; ++i) {
                Rectangle card{centerX - cw * .5f + (i - 1.5f) * cw * .55f, centerY - ch * .5f + (i == 1 || i == 2 ? 9.0f : 0.0f) + static_cast<float>(std::sin(GetTime() * 1.6 + i * 1.1) * 4.0), cw, ch};
                DrawRectanglePro({card.x, card.y, card.width, card.height}, {0, 0}, angle[i], Fade(kBlack, .24f));
                drawCard(font, card, artCards[i], false);
            }
            Rectangle tag{artX + 16, artY + artH * .22f, 142, 32};
            DrawRectangleRounded(tag, .45f, 12, Fade(kPanel, .88f));
            DrawCircle(tag.x + 17, tag.y + 16, 4, kRed);
            text(font, "PLAY YOUR WAY", tag.x + 29, tag.y + 9, 9, WHITE, .7f);
            tag.x = artX + artW - 128; tag.y = artY + artH * .68f; tag.width = 111;
            DrawRectangleRounded(tag, .45f, 12, Fade(kPanel, .88f));
            DrawCircle(tag.x + 15, tag.y + 16, 4, kYellow);
            text(font, "VOICE ON", tag.x + 27, tag.y + 9, 9, WHITE, .7f);
            text(font, "01 — 02", art.x + 16, art.y + art.height - 28, 10.5f, kMuted, .8f);
            text(font, "MAKE IT A GOOD ONE", art.x + art.width - 156, art.y + art.height - 28, 10.5f, kMuted, .7f);
        } else if (screen == Screen::HouseRules) {
            centeredText(font, "House rules", sw * .5f, 84, 44, WHITE, -1.0f);
            centeredText(font, pendingCpuMode ? "CPU table — pick the difficulty and toggles" : "Online table — the host's rules apply to both players", sw * .5f, 140, 15, kMuted);
            const float rowW = std::min(740.0f, static_cast<float>(sw) - 120.0f);
            const float rowX = (sw - rowW) * .5f;
            const Vector2 mouse = GetMousePosition();
            float y = 168.0f;
            int focusIndex = 0;
            auto drawRuleRow = [&](Rectangle rect, const char *label, const char *desc, const char *valueText, bool valueOn, int rowIndex) {
                const bool focused = rulesFocus == rowIndex;
                DrawRectangleRounded(rect, .18f, 8, focused ? Color{245, 248, 236, 30} : Color{245, 248, 236, 12});
                if (focused) DrawRectangleRoundedLinesEx(rect, .18f, 8, 1.5f, kLime);
                text(font, label, rect.x + 16, rect.y + 5, 15, WHITE);
                text(font, desc, rect.x + 16, rect.y + 24, 11, kMuted);
                Rectangle pill{rect.x + rect.width - 88, rect.y + 7, 72, 26};
                DrawRectangleRounded(pill, .3f, 6, valueOn ? kLime : Color{245, 248, 236, 18});
                centeredText(font, valueText, pill.x + pill.width * .5f, pill.y + 6, 12, valueOn ? Color{24, 33, 20, 255} : WHITE);
                if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && CheckCollisionPointRec(mouse, rect)) toggleRuleRow(rowIndex, 1);
            };
            if (pendingCpuMode) {
                static const char *difficultyNames[] = {"EASY", "NORMAL", "HARD"};
                drawRuleRow({rowX, y, rowW, 42}, "CPU difficulty", "Easy blunders often · Normal is beatable · Hard is relentless", difficultyNames[pendingDifficulty], pendingDifficulty > 0, focusIndex++);
                y += 46.0f;
            }
            for (const auto &row : ruleRows()) {
                drawRuleRow({rowX, y, rowW, 42}, row.label, row.desc, *row.value ? "ON" : "OFF", *row.value, focusIndex++);
                y += 46.0f;
            }
            y += 6.0f;
            const Rectangle startBtn{rowX, y, (rowW - 12.0f) * .5f, 46};
            const Rectangle backBtn{rowX + (rowW - 12.0f) * .5f + 12.0f, y, (rowW - 12.0f) * .5f, 46};
            if (rulesFocus == focusIndex) DrawRectangleRoundedLinesEx(startBtn, .2f, 8, 2.0f, kLime);
            if (button(font, startBtn, pendingCpuMode ? "Start CPU game" : "Find a table", true)) confirmRules();
            ++focusIndex;
            if (rulesFocus == focusIndex) DrawRectangleRoundedLinesEx(backBtn, .2f, 8, 2.0f, kLime);
            if (button(font, backBtn, "Back", false)) backToLobby();
            centeredText(font, "UP/DOWN choose · LEFT/RIGHT or A toggle · B back", sw * .5f, y + 58, 11, kMuted);
        } else if (screen == Screen::Queue) {
            centeredText(font, "Take a seat.", sw * .5f, sh * .31f, 57, WHITE, -1.5f);
            centeredText(font, "We’re finding your second player.", sw * .5f, sh * .31f + 75, 17, kMuted);
            DrawCircleLines(sw / 2, sh / 2 + 5, 48, Fade(kLime, .18f));
            DrawCircleLines(sw / 2, sh / 2 + 5, 34, Fade(kLime, .35f));
            DrawCircle(sw / 2, sh / 2 + 5, 8, kLime);
            DrawCircle(sw / 2 - 60, sh / 2 + 5, 4, Fade(kLime, .45f));
            DrawCircle(sw / 2 + 60, sh / 2 + 5, 4, Fade(kLime, .45f));
            centeredText(font, status, sw * .5f, sh * .61f, 13, kMuted);
            Rectangle cancel{sw * .5f - 100, sh * .73f, 200, 46};
            if (button(font, cancel, "Cancel search", false) || cancelPressed) cancelSearch();
        } else if (screen == Screen::Game) {
            text(font, "THE TABLE IS YOURS", 56, 106, 11, kMuted, 1.3f);
            text(font, "Make your move", 56, 127, 34, WHITE, -1.0f);
            text(font, ".", 285, 127, 34, kLime, -1.0f);
            Rectangle leave{sw - 147.0f, 28, 101, 34};
            if (button(font, leave, "Leave table", false) || escapePressed) leaveMatch();

            Rectangle table{43, 181, sw - 86.0f, sh - 228.0f};
            DrawRectangleRounded(table, .04f, 12, kFelt);
            DrawRectangleRoundedLinesEx(table, .04f, 12, 1, Fade(WHITE, .12f));
            for (int i = 0; i < 6; ++i) DrawEllipseLines(sw * .5f, table.y + table.height * .47f, table.width * (.12f + i * .105f), table.height * (.13f + i * .095f), Fade(WHITE, .025f));

            if (!gameStarted) {
                centeredText(font, "Peer connection ready · waiting for the host to shuffle", sw * .5f, sh * .5f, 14, kMuted);
            } else {
                const auto view = game.snapshot(viewerPlayer);
                const Rectangle deckRect{sw * .5f - 155, table.y + 132, 76, 110};
                const Rectangle topRect{sw * .5f + 40, table.y + 125, 86, 123};
                const float cardW = std::min(84.0f, (sw - 100.0f) / std::max<std::size_t>(1, std::min<std::size_t>(view.hand.size(), 7)));
                const float cardH = cardW * 1.43f;
                const float available = sw - 98.0f;
                const float gap = view.hand.size() > 1 ? std::min(cardW - 21.0f, (available - cardW) / (view.hand.size() - 1)) : 0.0f;
                const float total = cardW + gap * (view.hand.size() > 0 ? view.hand.size() - 1 : 0);
                const float startX = (sw - total) * .5f;
                const float handY = sh - cardH - 31;
                auto handRectFor = [&](int index) {
                    return Rectangle{startX + index * gap, handY, cardW, cardH};
                };
                auto opponentRectFor = [&](int index) {
                    const int shownNow = std::min(view.opponentCards, 8);
                    return Rectangle{table.x + table.width * .5f - shownNow * 15 + index * 17.0f, table.y + 17, 30, 42};
                };
                if (!hasDisplayTop) {
                    displayTop = view.top;
                    hasDisplayTop = true;
                }
                if (topAnimPending) {
                    for (std::size_t i = flyingCards.size(); i > 0; --i) {
                        if (flyingCards[i - 1].landsOnTop) {
                            displayTop = flyingCards[i - 1].card;
                            flyingCards[i - 1] = flyingCards.back();
                            flyingCards.pop_back();
                        }
                    }
                    if (displayTop != view.top) {
                        const Rectangle from = topAnimActor == viewerPlayer
                            ? Rectangle{sw * .5f - cardW * .5f, handY, cardW, cardH}
                            : Rectangle{sw * .5f - 30, table.y + 17, 60, 84};
                        flyingCards.push_back({view.top, true, true, from, topRect, 0.0f, 0.0f, 0.38f, 22.0f});
                    }
                    topAnimPending = false;
                }
                if (!dealSpawned) {
                    const int shownNow = std::min(view.opponentCards, 8);
                    for (int i = 0; i < shownNow; ++i) {
                        flyingCards.push_back({Card{}, false, false, deckRect, opponentRectFor(i), 0.0f, i * .045f, 0.34f, 10.0f});
                    }
                    for (int i = 0; i < static_cast<int>(view.hand.size()); ++i) {
                        flyingCards.push_back({Card{}, false, false, deckRect, handRectFor(i), 0.0f, .08f + i * .045f, 0.34f, 10.0f});
                    }
                    dealSpawned = true;
                } else {
                    if (lastHandSize >= 0 && static_cast<int>(view.hand.size()) > lastHandSize) {
                        for (int i = lastHandSize; i < static_cast<int>(view.hand.size()); ++i) {
                            flyingCards.push_back({Card{}, false, false, deckRect, handRectFor(i), 0.0f, (i - lastHandSize) * .05f, 0.34f, 12.0f});
                        }
                    }
                    if (lastOpponentCards >= 0 && view.opponentCards > lastOpponentCards) {
                        for (int i = lastOpponentCards; i < view.opponentCards; ++i) {
                            flyingCards.push_back({Card{}, false, false, deckRect, opponentRectFor(std::min(i, 7)), 0.0f, (i - lastOpponentCards) * .05f, 0.34f, 12.0f});
                        }
                    }
                }
                if (cardLift.size() != view.hand.size()) cardLift.resize(view.hand.size(), 0.0f);
                text(font, opponentName, table.x + 26, table.y + 18, 14, WHITE);
                text(font, std::to_string(view.opponentCards) + " cards", table.x + 26, table.y + 40, 11, kMuted);
                if (view.opponentUno) text(font, "UNO!", table.x + 126, table.y + 20, 11, kYellow);
                const int shown = std::min(view.opponentCards, 8);
                for (int i = 0; i < shown; ++i) drawCardBack(font, {table.x + table.width * .5f - shown * 15 + i * 17.0f, table.y + 17, 30, 42}, true);

                const std::string turn = view.gameOver ? (view.winner == viewerPlayer ? "YOU WIN THE ROUND" : "ROUND COMPLETE")
                    : view.currentPlayer == viewerPlayer ? (view.pendingDraw ? "STACK IT OR TAKE THE CARDS" : "YOUR TURN — MAKE IT COUNT")
                    : (view.pendingDraw ? (cpuMode ? "CPU STACK OR DRAW +" : "STACK OR DRAW +") + std::to_string(view.pendingDraw) : cpuMode ? "CPU’S TURN" : "OPPONENT’S TURN");
                centeredText(font, turn, sw * .5f, table.y + 88, view.gameOver ? 10.0f + std::sin(static_cast<float>(GetTime()) * 5.0f) * .8f : 10.0f, view.currentPlayer == viewerPlayer ? kLime : kMuted, 1.0f);
                DrawCircle(sw * .5f - 86, table.y + 170, 2, Fade(WHITE, .35f));
                DrawCircle(sw * .5f + 86, table.y + 170, 2, Fade(WHITE, .35f));
                drawCardBack(font, deckRect);
                drawCard(font, topRect, displayTop, false, displayTop == view.top ? view.activeColor : -1);
                text(font, "DRAW", sw * .5f - 145, table.y + 248, 10.5f, kMuted, .8f);
                text(font, "ON THE TABLE", sw * .5f + 41, table.y + 260, 10.5f, kMuted, .8f);

                text(font, "COLOR IN PLAY", sw * .5f - 77, table.y + 285, 10.5f, kMuted, .8f);
                for (int i = 0; i < 4; ++i) {
                    DrawCircle(sw * .5f + 31 + i * 20, table.y + 291, 5, i == view.activeColor ? kColors[i] : Fade(kColors[i], .3f));
                    if (i == view.activeColor) DrawCircleLines(sw * .5f + 31 + i * 20, table.y + 291, 8, Fade(kColors[i], .65f));
                }
                std::string info;
                if (view.gameOver) info = view.winner == viewerPlayer ? "That was a good one. Shuffle up again?" : "Nice round. You’ll get them next time.";
                else if (view.unoVulnerable) info = "Call UNO now — or draw 2 penalty cards!";
                else if (view.pendingDraw) info = activeRules.stacking
                    ? "Take " + std::to_string(view.pendingDraw) + " cards or play a matching draw card."
                    : "Take " + std::to_string(view.pendingDraw) + " cards — stacking is off.";
                else if (view.drewThisTurn) info = "Card drawn. Play a matching card if you can, or pass your turn.";
                else info = view.currentPlayer == viewerPlayer ? "Match the color or number. No mercy." : cpuMode ? "CPU is making a move…" : "Opponent is making a move…";
                centeredText(font, info, sw * .5f, table.y + 314, 12, view.unoVulnerable && !view.gameOver ? kYellow : Color{221, 232, 216, 255});
                if (activeRules.pointsTo500) {
                    const std::string scoreText = "SCORE  YOU " + std::to_string(matchScores[static_cast<std::size_t>(viewerPlayer)]) +
                        " — " + std::to_string(matchScores[static_cast<std::size_t>(1 - viewerPlayer)]) +
                        (cpuMode ? " CPU" : " OPPONENT") + " · FIRST TO 500";
                    centeredText(font, scoreText, sw * .5f, table.y + 334, 11, kLime);
                }

                for (std::size_t i = 0; i < view.hand.size(); ++i) {
                    Rectangle r = handRectFor(static_cast<int>(i));
                    const bool isSelected = static_cast<int>(i) == selectedCard;
                    const float targetLift = isSelected && view.currentPlayer == viewerPlayer ? 1.0f : 0.0f;
                    float &lift = cardLift[i];
                    lift += (targetLift - lift) * std::min(1.0f, dt * 16.0f);
                    if (std::abs(targetLift - lift) < 0.001f) lift = targetLift;
                    r.y += (view.currentPlayer == viewerPlayer ? 0.0f : 8.0f) - 13.0f * lift;
                    drawCard(font, r, view.hand[i], isSelected && view.currentPlayer == viewerPlayer && lift > 0.35f);
                }
                for (std::size_t i = flyingCards.size(); i > 0; --i) {
                    FlyingCard &flying = flyingCards[i - 1];
                    flying.age += dt;
                    if (flying.age < flying.delay) continue;
                    const float progress = flying.duration > 0.0f ? clamp01((flying.age - flying.delay) / flying.duration) : 1.0f;
                    Rectangle rect = lerpRect(flying.from, flying.to, easeOutCubic(progress));
                    rect.y -= std::sin(progress * 3.14159f) * flying.arc;
                    const float spin = (flying.from.x < flying.to.x ? -1.0f : 1.0f) * (1.0f - progress) * 7.0f;
                    DrawRectanglePro({rect.x + 3, rect.y + 5, rect.width, rect.height}, {0, 0}, spin, Fade(kBlack, .22f * (1.0f - progress * .3f)));
                    if (flying.faceUp) {
                        drawCard(font, rect, flying.card, false, flying.card == view.top ? view.activeColor : -1);
                    } else {
                        drawCardBack(font, rect, rect.width < 50.0f);
                    }
                    if (progress >= 1.0f) {
                        if (flying.landsOnTop) displayTop = flying.card;
                        flyingCards[i - 1] = flyingCards.back();
                        flyingCards.pop_back();
                    }
                }
                lastHandSize = static_cast<int>(view.hand.size());
                lastOpponentCards = view.opponentCards;
                if (view.gameOver && view.winner == viewerPlayer) {
                    const float timeNow = static_cast<float>(GetTime());
                    const std::array<Color, 5> confettiColors{kRed, kYellow, kGreen, kBlue, kLime};
                    for (int i = 0; i < 90; ++i) {
                        const float speed = 55.0f + static_cast<float>((i * 37) % 70);
                        const float x = std::fmod(i * 173.0f + std::sin(timeNow * 2.0f + i) * 18.0f, static_cast<float>(sw) + 40.0f) - 20.0f;
                        const float y = std::fmod(i * 97.0f + timeNow * speed, static_cast<float>(sh) + 40.0f) - 20.0f;
                        DrawRectanglePro({x, y, 7, 4}, {3, 2}, std::fmod(timeNow * 140.0f + i * 47.0f, 360.0f), Fade(confettiColors[static_cast<std::size_t>(i) % confettiColors.size()], .9f));
                    }
                }
                Rectangle unoRect{sw - 360.0f, handY - 55, 142, 40};
                Rectangle actionRect{sw - 204.0f, handY - 55, 158, 40};
                const bool canUno = view.hand.size() == 1 && !view.unoCalled && !view.gameOver;
                if (button(font, unoRect, view.unoCalled ? "UNO CALLED" : "Call UNO!  X", false, canUno))
                    submitAction({{"kind", "uno"}, {"player", viewerPlayer}});
                const std::string drawLabel = view.pendingDraw ? "Take +" + std::to_string(view.pendingDraw) : view.drewThisTurn ? "Pass turn  B" : "Draw card  B";
                if (button(font, actionRect, drawLabel.c_str(), true, view.currentPlayer == viewerPlayer && !view.gameOver && !view.drewThisTurn))
                    submitAction({{"kind", "draw"}, {"player", viewerPlayer}});
                if (view.drewThisTurn && view.currentPlayer == viewerPlayer && button(font, actionRect, "Pass turn  B", true, true))
                    submitAction({{"kind", "pass"}, {"player", viewerPlayer}});
                text(font, cpuMode ? "← → CHOOSE CARD     A PLAY     B DRAW / PASS     N MUSIC" : "← → CHOOSE CARD     A PLAY     B DRAW / PASS     Y MIC     N MUSIC", 57, sh - 12, 10.5f, kMuted, .6f);
                if (view.gameOver) {
                    const bool matchLeft = activeRules.pointsTo500 && matchScores[0] < 500 && matchScores[1] < 500;
                    Rectangle again{sw * .5f - 95, table.y + table.height * .47f, 190, 46};
                    if (matchLeft) {
                        if (button(font, again, "Next round", true)) startNextRound();
                        else if (confirmPressed) startNextRound();
                    } else if (button(font, again, "Back to lobby", true) || confirmPressed) {
                        leaveMatch();
                    }
                }
            }
            const std::string conn = cpuMode ? "LOCAL TABLE · VS CPU" : match.peerConnected() ? "PEER-TO-PEER · ENCRYPTED" : match.status();
            text(font, conn, 57, sh - 35, 10.5f, kMuted, .6f);
            if (match.remoteVoice()) {
                DrawCircle(sw - 67, 46, 4, Color{164, 222, 113, 255});
                text(font, "VOICE", sw - 56, 39, 10.5f, kMuted, .8f);
            }
        }

        if (toastTime > 0) {
            const float fadeIn = smooth01(toastAge / 0.18f);
            const float alpha = std::min(fadeIn, smooth01(toastTime / 0.25f));
            const Vector2 size = MeasureTextEx(font, toast.c_str(), 13, .5f);
            Rectangle box{sw * .5f - size.x * .5f - 18.0f, static_cast<float>(sh - 74) + (1.0f - fadeIn) * 10.0f, size.x + 36.0f, 40.0f};
            DrawRectangleRounded(box, .25f, 8, Color{231, 240, 218, static_cast<unsigned char>(245.0f * alpha)});
            text(font, toast, box.x + 18, box.y + 12, 13, Color{26, 34, 24, static_cast<unsigned char>(255.0f * alpha)});
        }
        if (wildPicker) drawColorPicker(font, wildSelected, sw, sh, wildPickerAge / 0.18f);
        if (screen != Screen::Game) {
            text(font, "GOOD GAMES, GOOD COMPANY.", 58, sh - 22, 8, Color{105, 117, 101, 255}, .8f);
            text(font, "UNO CLUB  ·  2026", sw - 172, sh - 22, 8, Color{105, 117, 101, 255}, .8f);
        }
        EndDrawing();
    }

    match.leave();
    voice.shutdown();
    if (micIcon.id) UnloadTexture(micIcon);
    if (micOffIcon.id) UnloadTexture(micOffIcon);
    if (ownsFont) UnloadFont(font);
    CloseWindow();
    return 0;
}
