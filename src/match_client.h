#pragma once

#include "rtc/rtc.hpp"
#include "voice_chat.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <string>

class MatchClient {
public:
    explicit MatchClient(VoiceChat &voice);
    ~MatchClient();

    void connect(const std::string &workerUrl, const std::string &playerName);
    void update();
    void leave();
    void sendGame(const nlohmann::json &message);
    std::deque<nlohmann::json> takeGameMessages();

    bool queued() const { return mQueued; }
    bool matched() const { return mMatched; }
    bool host() const { return mHost; }
    int player() const { return mPlayer; }
    bool channelOpen() const { return mChannelOpen.load(); }
    bool peerConnected() const { return mPeerConnected.load(); }
    const std::string &status() const { return mStatus; }
    const std::string &opponentName() const { return mOpponentName; }
    void setMuted(bool muted) { mVoice.setMuted(muted); }
    bool muted() const { return mVoice.muted(); }
    bool voiceAvailable() const { return mVoice.available(); }
    bool remoteVoice() const { return mVoice.remoteVoice(); }
    float remoteLevel() const { return mVoice.remoteLevel(); }
    float inputLevel() const { return mVoice.inputLevel(); }
    void tickVoice() { mVoice.tick(); }

private:
    void pushSignaling(nlohmann::json message);
    void makePeerConnection();
    void handleSignaling(const nlohmann::json &message);
    void handleSignalData(const nlohmann::json &data);
    void attachDataChannel(const std::shared_ptr<rtc::DataChannel> &channel);
    void sendSignal(const nlohmann::json &message);

    VoiceChat &mVoice;
    std::shared_ptr<rtc::WebSocket> mSocket;
    std::shared_ptr<rtc::PeerConnection> mPeer;
    std::shared_ptr<rtc::DataChannel> mDataChannel;
    std::mutex mQueueMutex;
    std::mutex mSocketMutex;
    std::deque<nlohmann::json> mSignalingQueue;
    std::deque<nlohmann::json> mGameQueue;
    std::vector<rtc::Candidate> mPendingCandidates;
    std::vector<rtc::IceServer> mIceServers;
    std::atomic<bool> mChannelOpen{false};
    std::atomic<bool> mPeerConnected{false};
    bool mQueued = false;
    bool mMatched = false;
    bool mHost = false;
    int mPlayer = -1;
    std::string mPlayerName;
    std::string mOpponentName = "Opponent";
    std::string mStatus = "Ready to find a table";
};
