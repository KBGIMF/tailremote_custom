#include "privacy/DisplayLease.h"
#include <cstdio>
using namespace tv::privacy;
int main() {
    int sequence=0;
    auto lock=[&]{sequence=sequence*10+2;};
    if (recoverAndLock([&]{sequence=1;return false;},lock) || sequence!=1) return 9;
    sequence=0;
    if (!recoverAndLock([&]{sequence=sequence*10+1;return true;},lock) || sequence!=12) return 10;
    Topology out;
    if (decode({},out) || decode({1,0,0,0},out)) return 1;
    DWORD n=1;
    DISPLAYCONFIG_PATH_INFO p{};
    p.flags=DISPLAYCONFIG_PATH_ACTIVE;
    p.targetInfo.modeInfoIdx=1;
    std::vector<BYTE> fixture(sizeof(n)+sizeof(p)+2*sizeof(DISPLAYCONFIG_MODE_INFO));
    std::memcpy(fixture.data(),&n,sizeof(n));
    std::memcpy(fixture.data()+sizeof(n),&p,sizeof(p));
    if (!decode(fixture,out)) return 2;
    out.modes[0].infoType=DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE;
    auto changed=out;
    if (!matchesLayout(out,changed)) return 3;
    changed.modes.front().sourceMode.position.x=1;
    if (matchesLayout(out,changed)) return 4;
    changed=out;
    changed.paths.front().targetInfo.rotation=DISPLAYCONFIG_ROTATION_ROTATE90;
    if (matchesLayout(out,changed)) return 5;
    fixture[0]=99;
    if (decode(fixture,out)) return 6;
    fixture[0]=1;
    p.sourceInfo.modeInfoIdx=999;
    std::memcpy(fixture.data()+sizeof(n),&p,sizeof(p));
    if (decode(fixture,out)) return 7;
    fixture.pop_back();
    if (decode(fixture,out)) return 8;
    std::puts("journal tests passed without applying display settings");
}
