#include "voice_chat.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>

namespace {
constexpr uint8_t kOpusPayload = 111;
constexpr uint32_t kSsrc = 0x554e4f31;

int16_t clampSample(float value) {
    if (value > 32767.0f) return 32767;
    if (value < -32768.0f) return -32768;
    return static_cast<int16_t>(std::lround(value));
}
}

VoiceChat::~VoiceChat() { shutdown(); }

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

void VoiceChat::RingBuffer::clear() {
    const auto writeAt = write.load(std::memory_order_acquire);
    read.store(writeAt, std::memory_order_release);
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

    const std::size_t count = std::min<std::size_t>(frames, kFrameSamples);
    std::array<float, kFrameSamples> mix{};
    std::array<int16_t, kFrameSamples> remote{};
    const std::size_t copied = self->mPlaybackRing.pop(remote.data(), count);
    const float voiceGain = self->mVoiceVolume.load(std::memory_order_relaxed);
    for (std::size_t i = 0; i < copied; ++i) mix[i] += static_cast<float>(remote[i]) * voiceGain;

    const bool effectsEnabled = self->mEffectsEnabled.load(std::memory_order_relaxed);
    const bool musicEnabled = self->mMusicEnabled.load(std::memory_order_relaxed);
    const bool voiceLive = self->mVoiceTransport.load(std::memory_order_relaxed);
    if (effectsEnabled || musicEnabled) {
        std::lock_guard<std::mutex> lock(self->mSoundMutex);
        if (musicEnabled && self->mMusicClip && !self->mMusicClip->samples.empty() && !voiceLive) {
            const auto &music = self->mMusicClip->samples;
            const float gain = self->mMusicVolume.load(std::memory_order_relaxed) * self->mMusicClip->gain;
            for (std::size_t i = 0; i < count; ++i) {
                mix[i] += static_cast<float>(music[self->mMusicOffset]) * gain;
                self->mMusicOffset = (self->mMusicOffset + 1) % music.size();
            }
        }
        if (effectsEnabled) {
            const float effectGain = self->mSfxVolume.load(std::memory_order_relaxed) * (voiceLive ? 0.45f : 1.0f);
            for (std::size_t activeIndex = self->mActiveSounds.size(); activeIndex > 0; --activeIndex) {
                ActiveSound &sound = self->mActiveSounds[activeIndex - 1];
                const auto &clip = sound.clip->samples;
                const float gain = effectGain * sound.gain * sound.clip->gain;
                const std::size_t available = clip.size() - sound.offset;
                const std::size_t toMix = std::min(count, available);
                for (std::size_t i = 0; i < toMix; ++i) {
                    mix[i] += static_cast<float>(clip[sound.offset + i]) * gain;
                }
                sound.offset += toMix;
                if (sound.offset >= clip.size()) {
                    self->mActiveSounds[activeIndex - 1] = self->mActiveSounds.back();
                    self->mActiveSounds.pop_back();
                }
            }
        }
    }

    for (std::size_t i = 0; i < count; ++i) samples[i] = clampSample(mix[i]);
    if (frames > count) std::fill(samples + count, samples + frames, 0);
}

bool VoiceChat::loadPcm(const std::string &path, float targetPeak, std::vector<int16_t> &samples) {
    samples.clear();
    ma_decoder_config config = ma_decoder_config_init(ma_format_s16, 1, kSampleRate);
    ma_decoder decoder{};
    if (ma_decoder_init_file(path.c_str(), &config, &decoder) != MA_SUCCESS) {
        std::cerr << "Could not load audio file: " << path << '\n';
        return false;
    }

    ma_uint64 length = 0;
    if (ma_decoder_get_length_in_pcm_frames(&decoder, &length) == MA_SUCCESS && length > 0 && length < 4800000ULL) {
        samples.reserve(static_cast<std::size_t>(length));
    }

    std::array<int16_t, 4096> chunk{};
    while (true) {
        ma_uint64 framesRead = 0;
        const ma_result result = ma_decoder_read_pcm_frames(&decoder, chunk.data(), chunk.size(), &framesRead);
        if (framesRead > 0) {
            samples.insert(samples.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(framesRead));
        }
        if (framesRead == 0 || result != MA_SUCCESS) break;
    }
    ma_decoder_uninit(&decoder);

    if (samples.empty()) {
        std::cerr << "Audio file contained no samples: " << path << '\n';
        return false;
    }

    int peak = 0;
    for (const int16_t sample : samples) {
        peak = std::max(peak, sample == -32768 ? 32768 : std::abs(static_cast<int>(sample)));
    }
    if (peak > 0) {
        const float scale = std::clamp(targetPeak, 0.01f, 1.0f) * 32767.0f / static_cast<float>(peak);
        for (int16_t &sample : samples) sample = clampSample(static_cast<float>(sample) * scale);
    }
    return true;
}

bool VoiceChat::registerClipVariants(const std::string &name, const std::vector<std::string> &paths, float targetPeak) {
    std::vector<std::shared_ptr<const Clip>> variants;
    for (const std::string &path : paths) {
        auto clip = std::make_shared<Clip>();
        if (loadPcm(path, targetPeak, clip->samples)) variants.push_back(std::move(clip));
    }
    if (variants.empty()) return false;
    std::lock_guard<std::mutex> lock(mSoundMutex);
    mClips[name] = std::move(variants);
    return true;
}

bool VoiceChat::registerClip(const std::string &name, const std::string &path, float targetPeak) {
    return registerClipVariants(name, {path}, targetPeak);
}

bool VoiceChat::registerMusic(const std::string &path, float targetPeak) {
    auto clip = std::make_shared<Clip>();
    if (!loadPcm(path, targetPeak, clip->samples)) return false;
    std::lock_guard<std::mutex> lock(mSoundMutex);
    mMusicClip = std::move(clip);
    mMusicOffset = 0;
    return true;
}

void VoiceChat::playClip(const std::string &name, float gain) {
    if (!mEffectsEnabled.load(std::memory_order_relaxed) || !mPlaybackReady) return;
    std::lock_guard<std::mutex> lock(mSoundMutex);
    const auto found = mClips.find(name);
    if (found == mClips.end() || found->second.empty()) return;
    const auto &clip = found->second[mVariantCounter++ % found->second.size()];
    if (mActiveSounds.size() >= 16) mActiveSounds.erase(mActiveSounds.begin());
    mActiveSounds.push_back({clip, 0, clampVolume(gain)});
}

bool VoiceChat::startPlayback() {
    if (mPlaybackReady) return true;
    if (!mDecoder) {
        int opusError = OPUS_OK;
        mDecoder = opus_decoder_create(kSampleRate, 1, &opusError);
        if (!mDecoder || opusError != OPUS_OK) {
            std::cerr << "Opus decoder could not start: " << opus_strerror(opusError) << '\n';
            return false;
        }
    }

    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_s16;
    config.playback.channels = 1;
    config.sampleRate = kSampleRate;
    config.dataCallback = playbackCallback;
    config.pUserData = this;
    if (ma_device_init(nullptr, &config, &mPlayback) != MA_SUCCESS) {
        std::cerr << "No output device is available. Game audio is disabled.\n";
        return false;
    }
    mPlaybackInitialized = true;
    if (ma_device_start(&mPlayback) != MA_SUCCESS) {
        std::cerr << "Output device could not start. Game audio is disabled.\n";
        ma_device_uninit(&mPlayback);
        mPlaybackInitialized = false;
        return false;
    }
    mPlaybackReady = true;
    return true;
}

bool VoiceChat::start() {
    if (mVoiceReady) return true;
    startPlayback();

    int opusError = OPUS_OK;
    mEncoder = opus_encoder_create(kSampleRate, 1, OPUS_APPLICATION_VOIP, &opusError);
    if (!mEncoder || opusError != OPUS_OK) {
        std::cerr << "Opus encoder could not start: " << opus_strerror(opusError) << '\n';
        mEncoder = nullptr;
        return false;
    }
    opus_encoder_ctl(mEncoder, OPUS_SET_BITRATE(32000));
    opus_encoder_ctl(mEncoder, OPUS_SET_COMPLEXITY(7));
    opus_encoder_ctl(mEncoder, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
    opus_encoder_ctl(mEncoder, OPUS_SET_DTX(1));
    opus_encoder_ctl(mEncoder, OPUS_SET_INBAND_FEC(1));
    opus_encoder_ctl(mEncoder, OPUS_SET_PACKET_LOSS_PERC(10));
    opus_encoder_ctl(mEncoder, OPUS_SET_MAX_BANDWIDTH(OPUS_BANDWIDTH_FULLBAND));

    ma_device_config captureConfig = ma_device_config_init(ma_device_type_capture);
    captureConfig.capture.format = ma_format_s16;
    captureConfig.capture.channels = 1;
    captureConfig.sampleRate = kSampleRate;
    captureConfig.dataCallback = captureCallback;
    captureConfig.pUserData = this;
    if (ma_device_init(nullptr, &captureConfig, &mCapture) != MA_SUCCESS) {
        std::cerr << "No microphone device is available. Voice chat is disabled.\n";
        opus_encoder_destroy(mEncoder);
        mEncoder = nullptr;
        return false;
    }
    mCaptureInitialized = true;
    if (ma_device_start(&mCapture) != MA_SUCCESS) {
        std::cerr << "Microphone device could not start. Voice chat is disabled.\n";
        ma_device_uninit(&mCapture);
        mCaptureInitialized = false;
        opus_encoder_destroy(mEncoder);
        mEncoder = nullptr;
        return false;
    }
    mVoiceReady = true;
    mVoiceTransport.store(true);
    mTimestamp = 0;
    mHighPassPreviousInput = 0.0f;
    mHighPassPreviousOutput = 0.0f;
    return true;
}

void VoiceChat::attach(const std::shared_ptr<rtc::PeerConnection> &peer) {
    if (!mVoiceReady || !peer) return;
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
    });
}

void VoiceChat::tick() {
    mRemoteLevel.store(mRemoteLevel.load(std::memory_order_relaxed) * 0.86f, std::memory_order_relaxed);
    mInputLevel.store(mInputLevel.load(std::memory_order_relaxed) * 0.88f, std::memory_order_relaxed);
    if (!mVoiceReady) return;

    const bool trackOpen = mSendTrack && mSendTrack->isOpen();
    std::array<int16_t, kFrameSamples> pcm{};
    std::array<unsigned char, 1500> encoded{};
    while (mCaptureRing.available() >= pcm.size()) {
        if (mCaptureRing.pop(pcm.data(), pcm.size()) != pcm.size()) break;
        // Before a peer track exists (or after it closes), discard instead of
        // bursting several seconds of stale microphone audio at a new peer.
        if (!trackOpen) continue;
        if (mMuted.load(std::memory_order_relaxed)) {
            mTimestamp += kFrameSamples;
            mHighPassPreviousInput = 0.0f;
            mHighPassPreviousOutput = 0.0f;
            continue;
        }

        // Gentle DC/rumble high-pass, a conservative noise gate, and a soft
        // limiter. This noticeably cleans up typical laptop/USB microphones
        // without trying to replace a platform echo canceller.
        double sumSquares = 0.0;
        int peak = 0;
        for (int16_t &sample : pcm) {
            const float input = static_cast<float>(sample);
            const float output = 0.995f * (mHighPassPreviousOutput + input - mHighPassPreviousInput);
            mHighPassPreviousInput = input;
            mHighPassPreviousOutput = output;
            sample = clampSample(output);
            sumSquares += static_cast<double>(sample) * static_cast<double>(sample);
            peak = std::max(peak, std::abs(static_cast<int>(sample)));
        }
        const double rms = std::sqrt(sumSquares / static_cast<double>(pcm.size()));
        const float level = std::clamp(static_cast<float>(rms / 32768.0 * 2.5), 0.0f, 1.0f);
        mInputLevel.store(std::max(mInputLevel.load(std::memory_order_relaxed), level), std::memory_order_relaxed);
        if (rms < 70.0 && peak < 280) {
            mTimestamp += kFrameSamples;
            continue;
        }
        if (peak > 30000) {
            const float scale = 30000.0f / static_cast<float>(peak);
            for (int16_t &sample : pcm) sample = clampSample(static_cast<float>(sample) * scale);
        } else if (rms > 30.0 && rms < 220.0 && peak < 5000) {
            for (int16_t &sample : pcm) sample = clampSample(static_cast<float>(sample) * 1.6f);
        }

        const int bytes = opus_encode(mEncoder, pcm.data(), kFrameSamples, encoded.data(), static_cast<opus_int32>(encoded.size()));
        mTimestamp += kFrameSamples;
        if (bytes <= 0) continue;
        rtc::binary packet;
        packet.reserve(static_cast<std::size_t>(bytes));
        for (int i = 0; i < bytes; ++i) packet.push_back(static_cast<std::byte>(encoded[i]));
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
    if (frames > 0) {
        double sumSquares = 0.0;
        for (int i = 0; i < frames; ++i) {
            const double sample = decoded[static_cast<std::size_t>(i)];
            sumSquares += sample * sample;
        }
        const double rms = std::sqrt(sumSquares / static_cast<double>(frames));
        const float level = std::clamp(static_cast<float>(rms / 32768.0 * 2.5), 0.0f, 1.0f);
        mRemoteLevel.store(std::max(mRemoteLevel.load(std::memory_order_relaxed), level), std::memory_order_relaxed);
        mPlaybackRing.push(decoded.data(), static_cast<std::size_t>(frames));
    }
}

void VoiceChat::stop() {
    mVoiceTransport.store(false);
    if (mCaptureInitialized) {
        ma_device_stop(&mCapture);
        ma_device_uninit(&mCapture);
        mCaptureInitialized = false;
    }
    mSendTrack.reset();
    mPacketConfig.reset();
    if (mEncoder) {
        opus_encoder_destroy(mEncoder);
        mEncoder = nullptr;
    }
    mVoiceReady = false;
    mCaptureRing.clear();
    mPlaybackRing.clear();
    if (mDecoder) opus_decoder_ctl(mDecoder, OPUS_RESET_STATE);
    mHighPassPreviousInput = 0.0f;
    mHighPassPreviousOutput = 0.0f;
    mRemoteLevel.store(0.0f);
    mInputLevel.store(0.0f);
    mTimestamp = 0;
}

void VoiceChat::shutdown() {
    stop();
    if (mPlaybackInitialized) {
        ma_device_stop(&mPlayback);
        ma_device_uninit(&mPlayback);
        mPlaybackInitialized = false;
    }
    mPlaybackReady = false;
    if (mDecoder) {
        opus_decoder_destroy(mDecoder);
        mDecoder = nullptr;
    }
    std::lock_guard<std::mutex> lock(mSoundMutex);
    mClips.clear();
    mActiveSounds.clear();
    mMusicClip.reset();
    mMusicOffset = 0;
}
