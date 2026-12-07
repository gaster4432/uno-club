#pragma once

#include "rtc/rtc.hpp"
#include "miniaudio.h"
#include <opus.h>

#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class VoiceChat {
public:
    VoiceChat() = default;
    ~VoiceChat();

    // Starts the shared playback device used for remote voice, game sound
    // effects, and lobby music. This is independent from microphone capture,
    // so menu sounds work before matchmaking starts.
    bool startPlayback();
    bool playbackAvailable() const { return mPlaybackReady; }

    // Starts microphone capture and the Opus encoder. Playback is started if
    // needed, but voice transmission still works if local playback failed.
    bool start();
    void attach(const std::shared_ptr<rtc::PeerConnection> &peer);
    void tick();
    void setMuted(bool muted) { mMuted.store(muted); }
    bool muted() const { return mMuted.load(); }
    bool available() const { return mVoiceReady; }
    bool remoteVoice() const { return mRemoteLevel.load() > 0.015f; }
    float remoteLevel() const { return mRemoteLevel.load(); }
    float inputLevel() const { return mInputLevel.load(); }

    // Stops microphone/voice transport only. The playback device stays alive
    // for lobby effects and music; call shutdown() at process exit.
    void stop();
    void shutdown();

    // Bundled sound effects/music, decoded to mono 48 kHz PCM with miniaudio.
    bool registerClip(const std::string &name, const std::string &path, float targetPeak = 0.75f);
    bool registerClipVariants(const std::string &name, const std::vector<std::string> &paths, float targetPeak = 0.75f);
    bool registerMusic(const std::string &path, float targetPeak = 0.55f);
    void playClip(const std::string &name, float gain = 1.0f);

    void setEffectsEnabled(bool enabled) { mEffectsEnabled.store(enabled); }
    bool effectsEnabled() const { return mEffectsEnabled.load(); }
    void setMusicEnabled(bool enabled) { mMusicEnabled.store(enabled); }
    bool musicEnabled() const { return mMusicEnabled.load(); }
    void setSfxVolume(float volume) { mSfxVolume.store(clampVolume(volume)); }
    void setMusicVolume(float volume) { mMusicVolume.store(clampVolume(volume)); }
    void setVoiceVolume(float volume) { mVoiceVolume.store(clampVolume(volume)); }

private:
    static constexpr std::size_t kRingSize = 48000 * 2;
    static constexpr int kSampleRate = 48000;
    static constexpr int kFrameSamples = 960;

    struct RingBuffer {
        std::array<int16_t, kRingSize> data{};
        std::atomic<std::size_t> read{0};
        std::atomic<std::size_t> write{0};
        void push(const int16_t *samples, std::size_t count);
        std::size_t pop(int16_t *samples, std::size_t count);
        std::size_t available() const;
        void clear();
    };

    struct Clip {
        std::vector<int16_t> samples;
        float gain = 1.0f;
    };

    struct ActiveSound {
        std::shared_ptr<const Clip> clip;
        std::size_t offset = 0;
        float gain = 1.0f;
    };

    static float clampVolume(float volume) {
        if (!(volume >= 0.0f)) return 0.0f;
        return volume > 1.5f ? 1.5f : volume;
    }

    static void captureCallback(ma_device *device, void *output, const void *input, ma_uint32 frames);
    static void playbackCallback(ma_device *device, void *output, const void *input, ma_uint32 frames);
    void onRemoteFrame(rtc::binary frame);
    bool loadPcm(const std::string &path, float targetPeak, std::vector<int16_t> &samples);

    ma_device mCapture{};
    ma_device mPlayback{};
    bool mCaptureInitialized = false;
    bool mPlaybackInitialized = false;
    bool mPlaybackReady = false;
    bool mVoiceReady = false;
    std::atomic<bool> mVoiceTransport{false};
    std::atomic<bool> mMuted{false};
    std::atomic<float> mRemoteLevel{0.0f};
    std::atomic<float> mInputLevel{0.0f};
    RingBuffer mCaptureRing;
    RingBuffer mPlaybackRing;
    OpusEncoder *mEncoder = nullptr;
    OpusDecoder *mDecoder = nullptr;
    std::shared_ptr<rtc::Track> mSendTrack;
    std::shared_ptr<rtc::RtpPacketizationConfig> mPacketConfig;
    uint32_t mTimestamp = 0;

    float mHighPassPreviousInput = 0.0f;
    float mHighPassPreviousOutput = 0.0f;

    std::mutex mSoundMutex;
    std::map<std::string, std::vector<std::shared_ptr<const Clip>>> mClips;
    std::vector<ActiveSound> mActiveSounds;
    std::shared_ptr<const Clip> mMusicClip;
    std::size_t mMusicOffset = 0;
    std::size_t mVariantCounter = 0;

    std::atomic<bool> mEffectsEnabled{true};
    std::atomic<bool> mMusicEnabled{true};
    std::atomic<float> mSfxVolume{0.9f};
    std::atomic<float> mMusicVolume{0.16f};
    std::atomic<float> mVoiceVolume{1.0f};
};
