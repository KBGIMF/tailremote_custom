#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <string>
#include <vector>

namespace tv::privacy {
struct Topology {
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;

    LONG read(UINT32 flags = QDC_ONLY_ACTIVE_PATHS) {
        for (int attempt = 0; attempt < 4; ++attempt) {
            UINT32 n = 0, m = 0;
            LONG code = GetDisplayConfigBufferSizes(flags, &n, &m);
            if (code != ERROR_SUCCESS) return code;
            if (!n) return ERROR_NOT_FOUND;
            paths.resize(n);
            modes.resize(m);
            code = QueryDisplayConfig(flags, &n, paths.data(), &m, modes.data(), nullptr);
            if (code == ERROR_INSUFFICIENT_BUFFER) continue;
            if (code != ERROR_SUCCESS) return code;
            paths.resize(n);
            modes.resize(m);
            return n ? ERROR_SUCCESS : ERROR_NOT_FOUND;
        }
        return ERROR_RETRY;
    }
    LONG applyTemporary() {
        const LONG error = validate();
        if (error) return error;
        return SetDisplayConfig(static_cast<UINT32>(paths.size()), paths.data(),
            static_cast<UINT32>(modes.size()), modes.empty() ? nullptr : modes.data(),
            SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG);
    }
    LONG validate() {
        if (paths.empty()) return ERROR_INVALID_PARAMETER;
        return SetDisplayConfig(static_cast<UINT32>(paths.size()), paths.data(),
            static_cast<UINT32>(modes.size()), modes.empty() ? nullptr : modes.data(),
            SDC_VALIDATE | SDC_USE_SUPPLIED_DISPLAY_CONFIG);
    }
};

inline std::wstring sourceName(const DISPLAYCONFIG_PATH_INFO& p) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME d{};
    d.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(d),
                p.sourceInfo.adapterId, p.sourceInfo.id};
    return DisplayConfigGetDeviceInfo(&d.header) == ERROR_SUCCESS ?
        d.viewGdiDeviceName : std::wstring{};
}

inline bool sameOutput(const DISPLAYCONFIG_PATH_INFO& a, const DISPLAYCONFIG_PATH_INFO& b) {
    const auto& x = a.targetInfo;
    const auto& y = b.targetInfo;
    return x.id == y.id && x.adapterId.HighPart == y.adapterId.HighPart &&
           x.adapterId.LowPart == y.adapterId.LowPart;
}

// Ask Windows to pick supported modes for one existing virtual target.
// Never persist this temporary topology or reconfigure the driver.
inline Topology singleOutput(DISPLAYCONFIG_PATH_INFO p) {
    p.flags = DISPLAYCONFIG_PATH_ACTIVE;
    p.sourceInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
    p.targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
    p.targetInfo.refreshRate = {0,0};
    p.targetInfo.scanLineOrdering = DISPLAYCONFIG_SCANLINE_ORDERING_UNSPECIFIED;
    return {{p}, {}};
}
inline bool matchesLayout(const Topology& expected, const Topology& actual) {
    if (expected.paths.empty() || expected.paths.size() != actual.paths.size()) return false;
    for (const auto& p : expected.paths) {
        auto it = std::find_if(actual.paths.begin(), actual.paths.end(),
            [&](const auto& q) {return sameOutput(p,q);});
        if (it == actual.paths.end()) return false;
        const auto& q = *it;
        auto i = p.sourceInfo.modeInfoIdx, j = q.sourceInfo.modeInfoIdx;
        if (i >= expected.modes.size() || j >= actual.modes.size() ||
            expected.modes[i].infoType != DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE ||
            actual.modes[j].infoType != DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) return false;
        const auto& a = expected.modes[i].sourceMode;
        const auto& b = actual.modes[j].sourceMode;
        const auto x = p.targetInfo.refreshRate, y = q.targetInfo.refreshRate;
        if (a.width != b.width || a.height != b.height || a.position.x != b.position.x ||
            a.position.y != b.position.y || p.targetInfo.rotation != q.targetInfo.rotation ||
            x.Numerator * 1ull * y.Denominator != y.Numerator * 1ull * x.Denominator) return false;
    }
    return true;
}
} // namespace tv::privacy
