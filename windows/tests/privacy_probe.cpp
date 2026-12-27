#include "privacy/DisplayTopology.h"
#include <cstdio>
using namespace tv::privacy;

int wmain() {
    Topology current, all;
    LONG result = current.read();
    if (result) { std::printf("Query active failed: %ld\n",result); return 1; }
    std::printf("Active targets: %zu; restore validation: %ld\n",
        current.paths.size(), current.validate());
    result = all.read(QDC_ALL_PATHS);
    if (result) { std::printf("Query paths failed: %ld\n",result); return 1; }
    for (const auto& p : all.paths) {
        if (!p.targetInfo.targetAvailable) continue;
        auto name = sourceName(p);
        DISPLAY_DEVICEW d{};
        d.cb = sizeof(d);
        for (DWORD i=0; EnumDisplayDevicesW(nullptr,i,&d,0); ++i) {
            if (name != d.DeviceName) continue;
            std::printf("%ls %ls (technology %d, active %d) single target validate: %ld\n",
                d.DeviceName,d.DeviceString,static_cast<int>(p.targetInfo.outputTechnology),
                (p.flags & DISPLAYCONFIG_PATH_ACTIVE)!=0,singleOutput(p).validate());
            break;
        }
    }
    return 0;
}
