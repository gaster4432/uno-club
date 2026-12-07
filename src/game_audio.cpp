#include "game_audio.h"

#include <vector>

bool GameAudio::load(const std::function<std::string(const char *filename)> &assetPath) {
    auto path = [&assetPath](const char *filename) { return assetPath(filename); };
    auto variants = [&path](const char *prefix, int first, int last) {
        std::vector<std::string> paths;
        for (int i = first; i <= last; ++i) {
            paths.push_back(path((std::string(prefix) + std::to_string(i) + ".wav").c_str()));
        }
        return paths;
    };

    bool ok = true;
    ok = mVoice.registerClipVariants("card-place", variants("card-place-", 1, 4), 0.82f) && ok;
    ok = mVoice.registerClipVariants("card-slide", variants("card-slide-", 1, 4), 0.78f) && ok;
    ok = mVoice.registerClip("card-fan", path("card-fan-1.wav"), 0.72f) && ok;
    ok = mVoice.registerClip("shuffle", path("card-shuffle.wav"), 0.85f) && ok;
    ok = mVoice.registerClip("chip", path("chip-lay-1.wav"), 0.8f) && ok;

    ok = mVoice.registerClip("navigate", path("ui-tick.wav"), 0.5f) && ok;
    ok = mVoice.registerClip("select", path("ui-select.wav"), 0.58f) && ok;
    ok = mVoice.registerClip("click", path("ui-click.wav"), 0.68f) && ok;
    ok = mVoice.registerClip("confirm", path("ui-confirm.wav"), 0.78f) && ok;
    ok = mVoice.registerClip("match-found", path("match-found.wav"), 0.88f) && ok;
    ok = mVoice.registerClip("back", path("ui-back.wav"), 0.7f) && ok;
    ok = mVoice.registerClip("error", path("ui-error.wav"), 0.76f) && ok;
    ok = mVoice.registerClip("mic-toggle", path("mic-toggle.wav"), 0.72f) && ok;

    ok = mVoice.registerClip("uno", path("uno.wav"), 0.95f) && ok;
    ok = mVoice.registerClip("wild-open", path("wild-open.wav"), 0.8f) && ok;
    ok = mVoice.registerClip("win", path("win.wav"), 0.92f) && ok;
    ok = mVoice.registerClip("lose", path("lose.wav"), 0.86f) && ok;

    ok = mVoice.registerMusic(path("music-loop.wav"), 0.55f) && ok;
    return ok;
}
