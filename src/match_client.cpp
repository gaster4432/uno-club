#include "match_client.h"

#include <iostream>
#include <variant>

using nlohmann::json;

namespace {
void appendIceServers(std::vector<rtc::IceServer> &servers, const json &list) {
    if (!list.is_array()) return;
    for (const auto &entry : list) {
        if (!entry.is_object() || !entry.contains("urls")) continue;
        std::vector<std::string> urls;
        const auto &rawUrls = entry["urls"];
        if (rawUrls.is_string()) urls.push_back(rawUrls.get<std::string>());
        else if (rawUrls.is_array()) {
            for (const auto &url : rawUrls) if (url.is_string()) urls.push_back(url.get<std::string>());
        }
        const std::string username = entry.value("username", "");
        const std::string password = entry.value("credential", "");
        for (const auto &url : urls) {
            if (url.rfind("stun:", 0) == 0) {
                servers.emplace_back(url);
                continue;
            }
            const bool tls = url.rfind("turns:", 0) == 0;
            if ((!tls && url.rfind("turn:", 0) != 0) || username.empty() || password.empty()) continue;
            const auto colon = url.find(':');
            const auto authorityStart = colon + 1;
            const auto queryStart = url.find('?', authorityStart);
            const std::string authority = url.substr(authorityStart, queryStart == std::string::npos ? std::string::npos : queryStart - authorityStart);
            const auto portSeparator = authority.rfind(':');
            const std::string host = portSeparator == std::string::npos ? authority : authority.substr(0, portSeparator);
            uint16_t port = tls ? 5349 : 3478;
            if (portSeparator != std::string::npos) {
                try { port = static_cast<uint16_t>(std::stoi(authority.substr(portSeparator + 1))); } catch (...) { continue; }
            }
            rtc::IceServer::RelayType relay = tls ? rtc::IceServer::RelayType::TurnTls : rtc::IceServer::RelayType::TurnUdp;
            if (queryStart != std::string::npos && url.find("transport=tcp", queryStart) != std::string::npos && !tls)
                relay = rtc::IceServer::RelayType::TurnTcp;
            servers.emplace_back(host, port, username, password, relay);
        }
    }
}
}

MatchClient::MatchClient(VoiceChat &voice) : mVoice(voice) {}
MatchClient::~MatchClient() { leave(); }

void MatchClient::connect(const std::string &workerUrl, const std::string &playerName) {
    mPlayerName = playerName;
    mQueued = false;
    mMatched = false;
    mPlayer = -1;
    mStatus = "Connecting to matchmaking…";
    auto socket = std::make_shared<rtc::WebSocket>();
    {
        std::lock_guard<std::mutex> lock(mSocketMutex);
        mSocket = socket;
    }
    socket->onOpen([this, socket]() {
        pushSignaling({{"type", "socket-open"}});
        socket->send(json{{"type", "join"}, {"name", mPlayerName}}.dump());
    });
    socket->onMessage([this](std::variant<rtc::binary, rtc::string> message) {
        if (!std::holds_alternative<rtc::string>(message)) return;
        try {
            pushSignaling(json::parse(std::get<rtc::string>(message)));
        } catch (const std::exception &error) {
            pushSignaling({{"type", "error"}, {"message", error.what()}});
        }
    });
    socket->onClosed([this]() { pushSignaling({{"type", "socket-closed"}}); });
    socket->onError([this](const std::string &error) {
        pushSignaling({{"type", "error"}, {"message", error}});
    });
    socket->open(workerUrl);
}

void MatchClient::pushSignaling(json message) {
    std::lock_guard<std::mutex> lock(mQueueMutex);
    mSignalingQueue.push_back(std::move(message));
}

void MatchClient::update() {
    std::deque<json> events;
    {
        std::lock_guard<std::mutex> lock(mQueueMutex);
        events.swap(mSignalingQueue);
    }
    for (const auto &message : events) handleSignaling(message);
}

void MatchClient::handleSignaling(const json &message) {
    const std::string type = message.value("type", "");
    if (type == "socket-open") {
        mStatus = "Connected · waiting for a second player";
    } else if (type == "queued") {
        mQueued = true;
        mStatus = "You’re in the queue · waiting for a second player";
    } else if (type == "matched") {
        mQueued = false;
        mMatched = true;
        mHost = message.value("host", false);
        mPlayer = message.value("player", -1);
        mOpponentName = message.value("opponent", "Opponent");
        mIceServers.clear();
        if (message.contains("iceServers")) appendIceServers(mIceServers, message["iceServers"]);
        mStatus = "Opponent found · setting up peer connection";
        makePeerConnection();
    } else if (type == "signal") {
        if (message.contains("data")) handleSignalData(message["data"]);
    } else if (type == "peer-left") {
        mStatus = "Opponent left the table";
        mMatched = false;
        mPlayer = -1;
        mChannelOpen.store(false);
        mPeerConnected.store(false);
        if (mDataChannel) mDataChannel->resetCallbacks();
        if (mPeer) {
            mPeer->resetCallbacks();
            mPeer->close();
        }
        mPeer.reset();
        mDataChannel.reset();
        mVoice.stop();
    } else if (type == "socket-closed") {
        if (mMatched) mStatus = "Matchmaking connection closed";
        else if (mQueued) { mQueued = false; mStatus = "Matchmaking disconnected"; }
    } else if (type == "peer-state") {
        const std::string state = message.value("state", "");
        mPeerConnected.store(state == "connected");
        if (state == "connected") mStatus = "Peer connected · encrypted WebRTC";
        else if (state == "failed") mStatus = "Peer connection failed · TURN may be needed";
        else if (state == "disconnected") mStatus = "Peer reconnecting";
    } else if (type == "channel-open") {
        mChannelOpen.store(true);
        mStatus = "Game link ready · encrypted WebRTC";
    } else if (type == "channel-closed") {
        mChannelOpen.store(false);
        mStatus = "Peer data channel closed";
    } else if (type == "error") {
        mStatus = message.value("message", "Matchmaking error");
    }
}

void MatchClient::makePeerConnection() {
    rtc::Configuration configuration;
    configuration.iceServers = mIceServers;
    if (configuration.iceServers.empty()) {
        configuration.iceServers.emplace_back("stun:stun.cloudflare.com:3478");
        configuration.iceServers.emplace_back("stun:stun.l.google.com:19302");
    }
    mPeer = std::make_shared<rtc::PeerConnection>(configuration);
    mPeer->onStateChange([this](rtc::PeerConnection::State state) {
        std::string label = "new";
        switch (state) {
            case rtc::PeerConnection::State::Connecting: label = "connecting"; break;
            case rtc::PeerConnection::State::Connected: label = "connected"; break;
            case rtc::PeerConnection::State::Disconnected: label = "disconnected"; break;
            case rtc::PeerConnection::State::Failed: label = "failed"; break;
            case rtc::PeerConnection::State::Closed: label = "closed"; break;
            default: break;
        }
        pushSignaling({{"type", "peer-state"}, {"state", label}});
    });
    mPeer->onLocalDescription([this](rtc::Description description) {
        sendSignal({
            {"kind", "description"},
            {"description", {{"type", description.typeString()}, {"sdp", std::string(description)}}},
        });
    });
    mPeer->onLocalCandidate([this](rtc::Candidate candidate) {
        sendSignal({{"kind", "candidate"}, {"candidate", std::string(candidate)}, {"mid", candidate.mid()}});
    });

    mVoice.attach(mPeer);
    if (mHost) {
        auto channel = mPeer->createDataChannel("uno-game");
        attachDataChannel(channel);
        mPeer->setLocalDescription(rtc::Description::Type::Offer);
    } else {
        mPeer->onDataChannel([this](std::shared_ptr<rtc::DataChannel> channel) {
            attachDataChannel(channel);
        });
    }
}

void MatchClient::attachDataChannel(const std::shared_ptr<rtc::DataChannel> &channel) {
    mDataChannel = channel;
    channel->onOpen([this]() { pushSignaling({{"type", "channel-open"}}); });
    channel->onClosed([this]() { pushSignaling({{"type", "channel-closed"}}); });
    channel->onMessage([this](std::variant<rtc::binary, rtc::string> message) {
        if (!std::holds_alternative<rtc::string>(message)) return;
        try {
            json parsed = json::parse(std::get<rtc::string>(message));
            std::lock_guard<std::mutex> lock(mQueueMutex);
            mGameQueue.push_back(std::move(parsed));
        } catch (const std::exception &error) {
            pushSignaling({{"type", "error"}, {"message", error.what()}});
        }
    });
}

void MatchClient::handleSignalData(const json &data) {
    if (!mPeer) return;
    const std::string kind = data.value("kind", "");
    try {
        if (kind == "description") {
            const auto &description = data.at("description");
            const std::string type = description.at("type").get<std::string>();
            rtc::Description remote(description.at("sdp").get<std::string>(), type);
            mPeer->setRemoteDescription(remote);
            for (auto &candidate : mPendingCandidates) mPeer->addRemoteCandidate(candidate);
            mPendingCandidates.clear();
            if (type == "offer") mPeer->setLocalDescription(rtc::Description::Type::Answer);
        } else if (kind == "candidate") {
            rtc::Candidate candidate(data.at("candidate").get<std::string>(), data.value("mid", "0"));
            if (mPeer->remoteDescription()) mPeer->addRemoteCandidate(candidate);
            else mPendingCandidates.push_back(std::move(candidate));
        }
    } catch (const std::exception &error) {
        mStatus = std::string("WebRTC signaling error: ") + error.what();
    }
}

void MatchClient::sendSignal(const json &message) {
    std::shared_ptr<rtc::WebSocket> socket;
    {
        std::lock_guard<std::mutex> lock(mSocketMutex);
        socket = mSocket;
    }
    if (!socket || !socket->isOpen()) return;
    socket->send(json{{"type", "signal"}, {"data", message}}.dump());
}

void MatchClient::sendGame(const json &message) {
    const auto channel = mDataChannel;
    if (!channel || !channel->isOpen()) return;
    channel->send(message.dump());
}

std::deque<json> MatchClient::takeGameMessages() {
    std::lock_guard<std::mutex> lock(mQueueMutex);
    std::deque<json> messages;
    messages.swap(mGameQueue);
    return messages;
}

void MatchClient::leave() {
    std::shared_ptr<rtc::WebSocket> socket;
    {
        std::lock_guard<std::mutex> lock(mSocketMutex);
        socket.swap(mSocket);
    }
    if (socket && socket->isOpen()) {
        try { socket->send(json{{"type", "leave"}}.dump()); } catch (...) {}
    }
    if (mDataChannel) {
        mDataChannel->resetCallbacks();
        mDataChannel->close();
    }
    if (mPeer) {
        mPeer->resetCallbacks();
        mPeer->close();
    }
    if (socket) {
        socket->resetCallbacks();
        socket->close();
    }
    mDataChannel.reset();
    mPeer.reset();
    mPendingCandidates.clear();
    mChannelOpen.store(false);
    mPeerConnected.store(false);
    mQueued = false;
    mMatched = false;
    mPlayer = -1;
    mHost = false;
    mVoice.stop();
    std::lock_guard<std::mutex> lock(mQueueMutex);
    mSignalingQueue.clear();
    mGameQueue.clear();
}
