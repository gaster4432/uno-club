#include "voice_chat.h"

#include <algorithm>
#include <cstring>
#include <iostream>
#include <random>

namespace {
constexpr uint8_t kOpusPayload = 111;
constexpr uint32_t kSsrc = 0x554e4f31;
}

VoiceChat::~VoiceChat() { stop(); }

void VoiceChat::RingBuffer::push(const int16_t *samples, std::size_t count) {
    auto writeAt = write.load(std::memory_order_relaxed);
    auto readAt = read.load(std::memory_order_acquire);
    for (std::size_t i = 0; i < count; ++i) {
        if (writeAt - readAt >= kRingSize) break;
        data[writeAt % kRingSize] = samples[i];
        ++writeAt;
    }
    write.store(writeAt, std::memory_order_release);
}

std::size_t VoiceChat::RingBuffer::pop(int16_t *samples, std::size_t count) {
    auto readAt = read.load(std::memory_order_relaxed);
    const auto writeAt = write.load(std::memory_order_acquire);
    const auto availableCount = std::min(count, writeAt - readAt);
    for (std::size_t i = 0; i < availableCount; ++i) samples[i] = data[(readAt + i) % kRingSize];
    read.store(readAt + availableCount, std::memory_order_release);
    return availableCount;
}

std::size_t VoiceChat::RingBuffer::available() const {
    return write.load(std::memory_order_acquire) - read.load(std::memory_order_acquire);
}

void VoiceChat::captureCallback(ma_device *device, void *, const void *input, ma_uint32 frames) {
    auto *self = static_cast<VoiceChat *>(device->pUserData);
    if (!self || !input || self->mMuted.load(std::memory_order_relaxed)) return;
    self->mCaptureRing.push(static_cast<const int16_t *>(input), frames);
}

void VoiceChat::playbackCallback(ma_device *device, void *output, const void *, ma_uint32 frames) {
    auto *self = static_cast<VoiceChat *>(device->pUserData);
    if (!output) return;
    auto *samples = static_cast<int16_t *>(output);
    if (!self) {
        std::fill(samples, samples + frames, 0);
        return;
    }
    const auto copied = self->mPlaybackRing.pop(samples, frames);
    std::fill(samples + copied, samples + frames, 0);
}

bool VoiceChat::start() {
    if (mDevicesReady) return true;
    int opusError = OPUS_OK;
    mEncoder = opus_encoder_create(kSampleRate, 1, OPUS_APPLICATION_VOIP, &opusError);
    if (!mEncoder || opusError != OPUS_OK) {
        std::cerr << "Opus encoder could not start: " << opus_strerror(opusError) << '\n';
        stop();
        return false;
    }
    opus_encoder_ctl(mEncoder, OPUS_SET_BITRATE(24000));
    opus_encoder_ctl(mEncoder, OPUS_SET_COMPLEXITY(5));
    mDecoder = opus_decoder_create(kSampleRate, 1, &opusError);
    if (!mDecoder || opusError != OPUS_OK) {
        std::cerr << "Opus decoder could not start: " << opus_strerror(opusError) << '\n';
        stop();
        return false;
    }

    ma_device_config captureConfig = ma_device_config_init(ma_device_type_capture);
    captureConfig.capture.format = ma_format_s16;
    captureConfig.capture.channels = 1;
    captureConfig.sampleRate = kSampleRate;
    captureConfig.dataCallback = captureCallback;
    captureConfig.pUserData = this;
    if (ma_device_init(nullptr, &captureConfig, &mCapture) != MA_SUCCESS) {
        std::cerr << "No microphone device is available. Voice chat is disabled.\n";
        stop();
        return false;
    }
    mCaptureInitialized = true;

    ma_device_config playbackConfig = ma_device_config_init(ma_device_type_playback);
    playbackConfig.playback.format = ma_format_s16;
    playbackConfig.playback.channels = 1;
    playbackConfig.sampleRate = kSampleRate;
    playbackConfig.dataCallback = playbackCallback;
    playbackConfig.pUserData = this;
    if (ma_device_init(nullptr, &playbackConfig, &mPlayback) != MA_SUCCESS) {
        std::cerr << "No output device is available. Voice chat is disabled.\n";
        stop();
        return false;
    }
    mPlaybackInitialized = true;
    if (ma_device_start(&mCapture) != MA_SUCCESS || ma_device_start(&mPlayback) != MA_SUCCESS) {
        std::cerr << "Audio device could not start. Voice chat is disabled.\n";
        stop();
        return false;
    }
    mDevicesReady = true;
    return true;
}

void VoiceChat::attach(const std::shared_ptr<rtc::PeerConnection> &peer) {
    if (!mDevicesReady || !peer) return;
    rtc::Description::Audio audio("voice", rtc::Description::Direction::SendRecv);
    audio.addOpusCodec(kOpusPayload);
    audio.addSSRC(kSsrc, "uno-voice");
    mSendTrack = peer->addTrack(audio);
    mPacketConfig = std::make_shared<rtc::RtpPacketizationConfig>(
        kSsrc, "uno-voice", kOpusPayload, rtc::OpusRtpPacketizer::DefaultClockRate);
    auto packetizer = std::make_shared<rtc::OpusRtpPacketizer>(mPacketConfig);
    mSendTrack->setMediaHandler(packetizer);

    peer->onTrack([this](std::shared_ptr<rtc::Track> remoteTrack) {
        remoteTrack->setMediaHandler(std::make_shared<rtc::OpusRtpDepacketizer>());
        remoteTrack->onFrame([this](rtc::binary frame, rtc::FrameInfo) { onRemoteFrame(std::move(frame)); });
        mRemoteVoice.store(true);
    });
}

void VoiceChat::tick() {
    if (!mDevicesReady || !mSendTrack || !mSendTrack->isOpen()) return;
    std::array<int16_t, kFrameSamples> pcm{};
    std::array<unsigned char, 1500> encoded{};
    while (mCaptureRing.available() >= pcm.size()) {
        if (mCaptureRing.pop(pcm.data(), pcm.size()) != pcm.size()) break;
        const int bytes = opus_encode(mEncoder, pcm.data(), kFrameSamples, encoded.data(), static_cast<opus_int32>(encoded.size()));
        if (bytes < 0) continue;
        rtc::binary packet;
        packet.reserve(static_cast<std::size_t>(bytes));
        for (int i = 0; i < bytes; ++i) packet.push_back(static_cast<std::byte>(encoded[i]));
        mTimestamp += kFrameSamples;
        try {
            mSendTrack->sendFrame(std::move(packet), rtc::FrameInfo(mTimestamp));
        } catch (const std::exception &error) {
            std::cerr << "Voice packet send failed: " << error.what() << '\n';
            break;
        }
    }
}

void VoiceChat::onRemoteFrame(rtc::binary frame) {
    if (!mDecoder || frame.empty()) return;
    std::array<int16_t, 5760> decoded{};
    const int frames = opus_decode(mDecoder,
        reinterpret_cast<const unsigned char *>(frame.data()),
        static_cast<opus_int32>(frame.size()), decoded.data(),
        static_cast<int>(decoded.size()), 0);
    if (frames > 0) mPlaybackRing.push(decoded.data(), static_cast<std::size_t>(frames));
}

void VoiceChat::stop() {
    if (mCaptureInitialized) {
        ma_device_uninit(&mCapture);
        mCaptureInitialized = false;
    }
    if (mPlaybackInitialized) {
        ma_device_uninit(&mPlayback);
        mPlaybackInitialized = false;
    }
    if (mEncoder) { opus_encoder_destroy(mEncoder); mEncoder = nullptr; }
    if (mDecoder) { opus_decoder_destroy(mDecoder); mDecoder = nullptr; }
    mDevicesReady = false;
    mSendTrack.reset();
    mPacketConfig.reset();
    mRemoteVoice.store(false);
}
