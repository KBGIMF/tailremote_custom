#include "../HostInternal.h"
#include <algorithm>
#include <objbase.h>

namespace tv::host_detail {
using namespace tv::privacy;
using Access = PrivacySession::Access;
namespace {
std::string freshId() {
    GUID g{};
    if (FAILED(CoCreateGuid(&g))) return {};
    wchar_t s[40]{};
    if (!StringFromGUID2(g,s,40)) return {};
    return std::string(s+1,s+37);
}
void freeze(HostState& h, bool pause) {
    for (auto& [sid,a]:h.sessions) a.session->pausePrivacy(pause);
}
void forgetMembers(HostState& h) {
    auto& c=h.privacyState;
    c.waiting.clear();
    c.nominee.clear();
    c.peers.clear();
}
void refreshMembers(HostState& h) {
    auto& c=h.privacyState;
    c.peers.clear();
    for (const auto& [id,a]:h.sessions)
        c.peers.emplace(a.grant,Participant{a.owner,a.label,a.direct,id});
}
bool retarget(HostState& h, bool protect) {
    if (h.sessions.empty()) return !protect || h.privacyState.lease.verified();
    const auto screens=h.available();
    const auto d=std::find_if(screens.begin(),screens.end(),[&](const auto& s){
        return protect ? vdd::isVirtualOutput(s.name) : s.primary;
    });
    if (d==screens.end()) return false;
    for (auto& [id,a]:h.sessions) {
        if (a.session->currentDisplayId()!=d->id &&
            !a.session->switchDisplay(*d,std::nullopt,std::nullopt)) return false;
    }
    return !protect || h.privacyState.lease.verified();
}
}
// While protected, deny unrelated control routes (including update and display
// changes). Approval is enforced separately from Direct or Tailscale auth.
bool privacyAccess(HostState& h,const Req& r,bool direct) {
    if (!r.path.starts_with("/api/") || r.path=="/api/privacy" ||
        r.path=="/api/status" || r.path=="/api/offer" || r.path=="/api/auth") return true;
    std::lock_guard lock(h.mutex);
    auto& c=h.privacyState;
    if (!c.guarded()) return true;
    const auto key=r.get_header_value("X-Privacy-Grant");
    if (!c.permitted(key,direct ? directPeerIP(r) : peerIP(r),direct) ||
        !c.policy.permits(key,Access::Control)) return false;
    return (r.path.starts_with("/api/sessions/") && !r.path.ends_with("/display")) ||
           r.path=="/api/clipboard" || r.path.starts_with("/api/files/") || r.path=="/api/drop-target";
}

void registerPrivacy(http::Server& srv, bool direct, HostState& h) {
    srv.Post("/api/privacy",[&h,direct](const Req& r,Res& res) {
        auto body=parseBody(r.body);
        if (!body || !body.root().isObject()) return replyError(res,"Invalid privacy request",400);
        auto input=body.root();
        const auto action=input.str("action");
        const auto owner=direct?directPeerIP(r):peerIP(r);
        if (owner.empty() || (!direct && h.local(r))) return replyError(res,"Remote session required",403);
        std::lock_guard modeLock(h.displayModeMutex);
        std::lock_guard lock(h.mutex);
        if (direct && (!h.directCfg.enabled || !isDirectCookieValid(r,h.directCfg.token)))
            return replyError(res,"Authentication required",401);
        auto& c=h.privacyState;
        auto& s=c.policy;
        auto now=Clock::now();
        s.tick(now);
        c.prune();
        std::string key=r.get_header_value("X-Privacy-Grant");
        auto doc=MutJsonDoc::object();
        auto out=doc.root();
        auto deny=[&]{replyError(res,"Privacy approval required",403);};
        if (!h.privacyReady) return deny();
        if (action=="join") {
            if (!c.active() || !key.empty()) return deny();
            key=freshId();
            auto label=freshId();
            if (key.empty() || label.empty() || !s.request(key,now)) return deny();
            c.waiting.emplace(key,Participant{owner,label,direct,{}});
            out.set("grant",key);
        } else if (action=="start") {
            if (!key.empty() && s.phase()==Phase::Consent &&
                s.primary()==key && c.permitted(key,owner,direct)) {
                s.chooseNormal(key);
                if (c.peers.at(key).session.empty()) key.clear();
                forgetMembers(h);
            }
            if (c.guarded()) return replyError(res,"Privacy session already active",409);
            refreshMembers(h);
            if (key.empty()) {
                key=freshId();
                auto label=freshId();
                if (key.empty() || label.empty()) return deny();
                c.peers.emplace(key,Participant{owner,label,direct,{}});
            }
            if (!c.permitted(key,owner,direct)) return deny();
            PrivacySession::Members members;
            for (const auto& [token,peer]:c.peers) members.emplace(token,Role::Controller);
            if (!s.begin(key,members)) {
                freeze(h,false);
                forgetMembers(h);
                return deny();
            }
            freeze(h,true);
            const bool ok=h.test || (c.lease.start() && retarget(h,true));
            s.prepared(ok);
            if (!ok) {
                if (!c.lease.finish() || !retarget(h,false)) {
                    s.emergency(Clock::now());
                    return replyError(res,"Display recovery required",503);
                }
                s.restored(true);
                c.expires=Clock::now()+std::chrono::seconds(30);
                out.set("fallback",true);
            } else {
                c.expires=Clock::now()+std::chrono::seconds(30);
                freeze(h,false);
            }
            out.set("grant",key);
        } else if (action=="poll" && c.waiting.contains(key)) {
            const auto& p=c.waiting.at(key);
            if (p.owner!=owner || p.direct!=direct) return deny();
        } else {
            if (!c.permitted(key,owner,direct)) return deny();
            const bool leader=s.primary()==key;
            auto findLabel=[&](const auto& list) {
                for (const auto& [id,p]:list) if (p.label==input.str("id")) return id;
                return std::string{};
            };
            if (action=="approve" || action=="deny") {
                auto target=findLabel(c.waiting);
                if (!s.decide(key,target,action=="approve",Role::Controller,now)) return deny();
                if (action=="approve") {
                    c.peers.insert(c.waiting.extract(target));
                    c.peers.at(target).admitUntil=now+PrivacySession::grace;
                }
                else c.waiting.erase(target);
            } else if (action=="transfer") {
                auto target=findLabel(c.peers);
                if (target.empty() || (!h.test && c.peers.at(target).session.empty()) ||
                    !s.nominate(key,target,now)) return deny();
                c.nominee=target;
            } else if (action=="accept" || action=="reject") {
                if (!s.respond(key,action=="accept",now)) return deny();
                c.nominee.clear();
            } else if (action=="ordinary") {
                if (!s.chooseNormal(key)) return deny();
                forgetMembers(h);
                freeze(h,false);
            } else if (action=="cancel" && leader) {
                s.emergency(now);
                freeze(h,true);
            } else if (action=="off") {
                if (!s.end(key)) return deny();
                freeze(h,true);
                if (!h.test && (!c.lease.finish() || !retarget(h,false))) {
                    return replyError(res,"Display recovery required",503);
                }
                s.restored(true);
                forgetMembers(h);
                freeze(h,false);
            } else if (action!="poll") return deny();
        }
        c.prune();
        out.set("reconnecting",s.phase()==Phase::Reconnecting).set("pending",s.awaiting(key)).set("active",c.active())
           .set("primary",s.primary()==key).set("nominated",s.nominated(key));
        if (s.primary()==key && c.active()) {
            auto waiting=out.addArr("requests");
            for (const auto& [k,p]:c.waiting) waiting.pushObj().set("id",p.label).set("peer",p.owner);
            auto members=out.addArr("members");
            for (const auto& [k,p]:c.peers)
                if (k!=key && (h.test || !p.session.empty())) members.pushObj().set("id",p.label).set("peer",p.owner);
        }
        reply(res,doc);
    });
}

void maintainPrivacy(HostState& h) {
    std::vector<std::shared_ptr<Session>> retired;
    std::lock_guard lock(h.mutex);
    auto& c=h.privacyState;
    auto& s=c.policy;
    if (!c.guarded()) return;
    const auto now=Clock::now();
    const auto before=s.phase();
    if (before==Phase::Active || before==Phase::Reconnecting) {
        if (!h.test && (!c.lease.heartbeat() || !c.lease.verified())) s.emergency(now);
        for (auto it=c.peers.begin();it!=c.peers.end();) {
            auto& p=it->second;
            if (p.session.empty() && it->first!=s.primary() && now>=p.admitUntil) {
                s.leave(it->first,true,now);
                it=c.peers.erase(it);
                continue;
            }
            if (!p.session.empty() && !h.sessions.contains(p.session)) {
                s.leave(it->first,false,now);
                if (it->first!=s.primary()) {it=c.peers.erase(it);continue;}
                p.session.clear();
            }
            if (it->first==s.primary() && !p.session.empty() && s.phase()==Phase::Reconnecting &&
                h.sessions.find(p.session)->second.session->privacyConnected() && s.reconnect(it->first,now))
                freeze(h,false);
            if (it->first==s.primary() && p.session.empty() && now>=c.expires && c.active())
                s.emergency(now);
            ++it;
        }
    } else if (before==Phase::Consent && now>=c.expires) s.emergency(now);
    s.tick(now);
    c.prune();
    if (s.phase()==Phase::Reconnecting) freeze(h,true);
    if (s.phase()==Phase::Locking || s.phase()==Phase::Restoring) {
        freeze(h,true);
        for (auto& [id,a]:h.sessions) retired.push_back(std::move(a.session));
        h.sessions.clear();
        c.lease.heartbeat();
        if (s.phase()==Phase::Restoring) {
            if (!c.lease.finish()) return;
            s.restored(true,Clock::now());
            forgetMembers(h);
        }
        if (s.phase()==Phase::Locking) {
            if (!s.completeLock(Clock::now(),h.test || isCurrentProcessSessionLocked()))
                LockWorkStation();
            else if (s.lockTimedOut())
                OutputDebugStringW(L"TailRemote: lock confirmation timed out after display recovery");
        }
    }
}
} // namespace tv::host_detail
