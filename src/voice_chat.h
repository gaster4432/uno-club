#pragma once

#include "rtc/rtc.hpp"
#include "miniaudio.h"
#include <opus.h>

#include <array>
#include <atomic>
#include <memory>

class VoiceChat {
public:
    VoiceChat() = default;
    ~VoiceChat();

    bool start();
    void attach(const std::shared_ptr<rtc::PeerConnection> &peer);
    void tick();
    void setMuted(bool muted) { mMuted.store(muted); }
    bool muted() const { return mMuted.load(); }
    bool available() const { return mDevicesReady; }
    bool remoteVoice() const { return mRemoteVoice.load(); }
    void stop();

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
    };

    static void captureCallback(ma_device *device, void *output, const void *input, ma_uint32 frames);
    static void playbackCallback(ma_device *device, void *output, const void *input, ma_uint32 frames);
    void onRemoteFrame(rtc::binary frame);

    ma_device mCapture{};
    ma_device mPlayback{};
    bool mCaptureInitialized = false;
    bool mPlaybackInitialized = false;
    bool mDevicesReady = false;
    std::atomic<bool> mMuted{false};
    std::atomic<bool> mRemoteVoice{false};
    RingBuffer mCaptureRing;
    RingBuffer mPlaybackRing;
    OpusEncoder *mEncoder = nullptr;
    OpusDecoder *mDecoder = nullptr;
    std::shared_ptr<rtc::Track> mSendTrack;
    std::shared_ptr<rtc::RtpPacketizationConfig> mPacketConfig;
    uint32_t mTimestamp = 0;
};
