#include "privacy/PrivacySession.h"
#include <cstdio>
#include <cstdlib>

using S = tv::privacy::PrivacySession;
using P = S::Phase;
using A = S::Access;
using R = S::Role;
using namespace std::chrono_literals;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::abort(); } } while (false)

int main() {
    const S::Time t{};
    const S::Members online{{"phone",R::Controller},{"pc",R::Controller},{"view",R::Viewer}};
    S s;
    CHECK(!s.begin("view",online));
    CHECK(s.begin("phone",online));
    CHECK(!s.begin("pc",online));
    CHECK(!s.request("new",t));
    CHECK(!s.permits("pc",A::View));
    CHECK(s.prepared(true));
    CHECK(s.permits("pc",A::Control));
    CHECK(s.permits("view",A::View) && !s.permits("view",A::Control));
    CHECK(!s.nominate("phone","view",t));
    CHECK(s.request("new",t));
    CHECK(!s.permits("new",A::View));
    CHECK(!s.decide("pc","new",true,R::Controller,t));
    CHECK(s.decide("phone","new",false,R::Viewer,t));
    CHECK(!s.decide("phone","new",true,R::Controller,t));
    CHECK(s.request("new",t));
    CHECK(s.decide("phone","new",true,R::Viewer,t));
    CHECK(!s.permits("new",A::Control));
    CHECK(s.nominate("phone","pc",t));
    CHECK(!s.respond("new",true,t));
    CHECK(s.respond("pc",false,t));
    CHECK(s.primary()=="phone");
    CHECK(s.nominate("phone","pc",t));
    CHECK(s.respond("pc",true,t));
    CHECK(!s.respond("pc",true,t));
    CHECK(s.primary()=="pc");
    CHECK(!s.nominate("phone","pc",t));
    s.leave("phone",true,t);
    CHECK(s.phase()==P::Active);
    s.leave("pc",false,t);
    CHECK(!s.permits("view",A::View));
    CHECK(!s.reconnect("view",t+1s));
    CHECK(s.reconnect("pc",t+29s));
    CHECK(s.permits("view",A::View));
    s.leave("pc",false,t+30s);
    s.leave("pc",false,t+50s);
    CHECK(!s.reconnect("pc",t+60s));
    CHECK(s.phase()==P::Locking);
    s.emergency(t+65s);
    s.tick(t+69s);
    CHECK(s.phase()==P::Locking);
    s.tick(t+70s);
    CHECK(s.phase()==P::Restoring && s.lockTimedOut());
    CHECK(!s.restored(false));
    CHECK(s.restored(true));
    CHECK(s.phase()==P::Normal);
    CHECK(s.begin("pc",online));
    CHECK(s.prepared(false));
    CHECK(!s.chooseNormal("pc"));
    CHECK(s.restored(true));
    CHECK(!s.chooseNormal("phone"));
    CHECK(s.chooseNormal("pc"));
    CHECK(s.begin("phone",online));
    CHECK(s.prepared(true));
    CHECK(s.request("new",t));
    CHECK(s.nominate("phone","pc",t));
    CHECK(!s.respond("pc",true,t+30s));
    CHECK(!s.decide("phone","new",true,R::Controller,t+30s));
    s.leave("phone",true,t+31s);
    CHECK(s.phase()==P::Locking);
    s.tick(t+32s,true);
    CHECK(s.phase()==P::Restoring && !s.lockTimedOut());
    CHECK(s.restored(true));
    std::puts("privacy session checks passed");
}
