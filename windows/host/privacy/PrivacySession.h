#pragma once

#include <chrono>
#include <map>
#include <string>
#include <utility>

namespace tv::privacy {

// Owned by the host event loop. Keys are opaque authenticated session handles,
// never IPs, display names or browser-supplied clientId values.
class PrivacySession {
public:
    using Time = std::chrono::steady_clock::time_point;
    using Id = std::string;
    enum class Role { Viewer, Controller };
    using Members = std::map<Id, Role>;
    enum class Phase { Normal, Preparing, Active, Reconnecting, Locking, Restoring, Consent };
    enum class Access { View, Control };
    static constexpr auto grace = std::chrono::seconds(30);
    static constexpr auto lockLimit = std::chrono::seconds(10);

    bool awaiting(const Id& id) const { return pending.contains(id); }
    bool nominated(const Id& id) const { return !id.empty() && nominee == id; }
    bool end(const Id& caller) {
        if (state != Phase::Active || leader != caller) return false;
        state = Phase::Restoring;
        return true;
    }
    Phase phase() const { return state; }
    const Id& primary() const { return leader; }
    bool lockTimedOut() const { return timeout; }
    bool permits(const Id& id, Access action) const {
        auto it = members.find(id);
        return state == Phase::Active && it != members.end() &&
               (action == Access::View || it->second == Role::Controller);
    }
    bool begin(const Id& caller, const Members& connected) {
        if (state != Phase::Normal || caller.empty() || connected.contains("") ||
            connected.size() > 8 || !connected.contains(caller) ||
            connected.at(caller) != Role::Controller) return false;
        timeout = false;
        members = connected;
        leader = caller;
        state = Phase::Preparing;
        return true;
    }
    // A failed switch must be rolled back before presenting the choice.
    bool prepared(bool verified) {
        if (state != Phase::Preparing) return false;
        state = verified ? Phase::Active : Phase::Restoring;
        needsConsent = !verified;
        return true;
    }
    bool chooseNormal(const Id& caller) {
        if (state != Phase::Consent || caller != leader) return false;
        *this = {};
        return true;
    }
    bool request(const Id& peer, Time now) {
        tick(now);
        if (state != Phase::Active || peer.empty() || members.contains(peer) ||
            pending.size() >= 8 || members.size() >= 8) return false;
        return pending.emplace(peer, now + grace).second;
    }
    bool decide(const Id& caller, const Id& peer, bool approve, Role role, Time now) {
        tick(now);
        if (state != Phase::Active || caller != leader || !pending.erase(peer)) return false;
        if (!approve) return true;
        return members.size() < 8 && members.emplace(peer, role).second;
    }
    bool nominate(const Id& caller, const Id& peer, Time now) {
        tick(now);
        if (caller != leader || peer == leader || !nominee.empty() ||
            !permits(peer, Access::Control)) return false;
        nominee = peer;
        transferUntil = now + grace;
        return true;
    }
    bool respond(const Id& peer, bool accept, Time now) {
        tick(now);
        if (peer.empty() || peer != nominee || !permits(peer, Access::Control)) return false;
        if (accept) leader = peer;
        nominee.clear();
        return true;
    }
    void leave(const Id& peer, bool deliberate, Time now) {
        tick(now);
        if (peer.empty()) return;
        if (peer != leader) {
            pending.erase(peer);
            members.erase(peer);
            if (nominee == peer) nominee.clear();
            return;
        }
        if (state == Phase::Active && !deliberate) {
            deadline = now + grace;
            state = Phase::Reconnecting;
            nominee.clear();
            pending.clear();
        } else if (state == Phase::Active || state == Phase::Preparing ||
                   state == Phase::Consent || (state == Phase::Reconnecting && deliberate)) {
            beginRecovery();
        } else if (state == Phase::Restoring && needsConsent) {
            needsConsent = false;
            beginRecovery();
        }
    }
    // Caller must have verified proof of continuity with the original session.
    bool reconnect(const Id& verified, Time now) {
        tick(now);
        if (state != Phase::Reconnecting || verified != leader) return false;
        state = Phase::Active;
        return true;
    }
    void emergency(Time) {
        if (state != Phase::Normal && state != Phase::Locking &&
            (state != Phase::Restoring || needsConsent)) beginRecovery();
    }
    void tick(Time now) {
        std::erase_if(pending, [now](const auto& p) { return now >= p.second; });
        if (now >= transferUntil) nominee.clear();
        if (state == Phase::Reconnecting && now >= deadline) beginRecovery();
    }
    bool completeLock(Time now, bool confirmed) {
        if (state != Phase::Locking || (!confirmed && now < deadline)) return false;
        *this = {};
        timeout = !confirmed;
        return true;
    }
    bool restored(bool verified, Time now = std::chrono::steady_clock::now()) {
        if (!verified || state != Phase::Restoring) return false;
        if (lockAfterRestore) {
            deadline = now + lockLimit;
            state = Phase::Locking;
        } else if (needsConsent) state = Phase::Consent;
        else *this = {};
        return true;
    }
private:
    void beginRecovery() {
        state = Phase::Restoring;
        lockAfterRestore = true;
        needsConsent = false;
        members.clear();
        pending.clear();
        nominee.clear();
    }
    Phase state = Phase::Normal;
    Id leader, nominee;
    Members members;
    std::map<Id, Time> pending;
    Time deadline{}, transferUntil{};
    bool timeout = false, needsConsent = false, lockAfterRestore = false;
};

} // namespace tv::privacy
