#pragma once
#include "PrivacySession.h"
#include "DisplayLease.h"

namespace tv::privacy {
using Phase = PrivacySession::Phase;
using Role = PrivacySession::Role;
using Clock = std::chrono::steady_clock;

// All operations are serialized by HostState::mutex. Never use an ID
// from /api/status as an authorization credential.
struct Participant {
    std::string owner, label;
    bool direct = false;
    std::string session;
    Clock::time_point admitUntil=Clock::time_point::max();
};
struct Coordinator {
    PrivacySession policy;
    DisplayLease lease;
    std::map<std::string, Participant> peers;
    std::map<std::string, Participant> waiting;
    std::string nominee;
    Clock::time_point expires{};
    bool guarded() const { return policy.phase()!=Phase::Normal; }
    bool active() const { return policy.phase()==Phase::Active; }
    bool permitted(const std::string& key, const std::string& owner, bool direct) const {
        auto i=peers.find(key);
        return i!=peers.end() && i->second.owner==owner && i->second.direct==direct;
    }
    void prune() {
        std::erase_if(waiting,[&](const auto& p){return !policy.awaiting(p.first);});
        if (!policy.nominated(nominee)) nominee.clear();
    }
};
} // namespace tv::privacy
