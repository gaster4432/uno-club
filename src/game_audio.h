#pragma once

#include "voice_chat.h"

#include <functional>
#include <string>

// Loads the bundled CC0 Kenney sound effects/music into VoiceChat's mixer and
// gives the game a small, stable vocabulary of logical sound names.
class GameAudio {
public:
    explicit GameAudio(VoiceChat &voice) : mVoice(voice) {}

    bool load(const std::function<std::string(const char *filename)> &assetPath);

    void play(const char *name, float gain = 1.0f) const { mVoice.playClip(name, gain); }
    void cardPlaced(float gain = 1.0f) const { play("card-place", gain); }
    void cardSlid(float gain = 1.0f) const { play("card-slide", gain); }

private:
    VoiceChat &mVoice;
};
