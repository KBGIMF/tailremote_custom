#pragma once
#include "DisplayTopology.h"
#include "../VirtualDisplay.h"
#include "../media/DesktopSync.h"
#include <wtsapi32.h>
#include <cstring>

namespace tv::privacy {
// Per-user emergency journal, separate from both app settings and the Windows
// display database. Never trust persisted counts or indices.
inline constexpr wchar_t recoveryKey[] = L"Software\\TailRemoteCustom\\Privacy";
inline bool journal(const Topology& t) {
    if (t.paths.empty() || t.paths.size()>32 || t.modes.empty() || t.modes.size()>128) return false;
    DWORD n=static_cast<DWORD>(t.paths.size());
    const auto bytes=sizeof(n)+n*sizeof(t.paths[0])+t.modes.size()*sizeof(t.modes[0]);
    std::vector<BYTE> data(bytes);
    std::memcpy(data.data(), &n, sizeof(n));
    std::memcpy(data.data()+sizeof(n), t.paths.data(), n*sizeof(t.paths[0]));
    std::memcpy(data.data()+sizeof(n)+n*sizeof(t.paths[0]), t.modes.data(), t.modes.size()*sizeof(t.modes[0]));
    return RegSetKeyValueW(HKEY_CURRENT_USER,recoveryKey,L"LayoutV1",REG_BINARY,
        data.data(),static_cast<DWORD>(data.size()))==ERROR_SUCCESS;
}

inline bool decode(const std::vector<BYTE>& data, Topology& t) {
    DWORD n{};
    if (data.size()<sizeof(n)) return false;
    std::memcpy(&n,data.data(),sizeof(n));
    if (!n || n>32) return false;
    auto offset=sizeof(n)+n*sizeof(DISPLAYCONFIG_PATH_INFO);
    if (data.size()<=offset || (data.size()-offset)%sizeof(DISPLAYCONFIG_MODE_INFO)) return false;
    auto m=(data.size()-offset)/sizeof(DISPLAYCONFIG_MODE_INFO);
    if (m>128) return false;
    t.paths.resize(n);
    t.modes.resize(m);
    std::memcpy(t.paths.data(),data.data()+sizeof(n),offset-sizeof(n));
    std::memcpy(t.modes.data(),data.data()+offset,data.size()-offset);
    for (const auto& p:t.paths)
        if (p.sourceInfo.modeInfoIdx>=m || p.targetInfo.modeInfoIdx>=m ||
            !(p.flags & DISPLAYCONFIG_PATH_ACTIVE)) return false;
    return true;
}
inline bool loadJournal(Topology& t) {
    DWORD bytes=32768;
    std::vector<BYTE> data(bytes);
    if (RegGetValueW(HKEY_CURRENT_USER,recoveryKey,L"LayoutV1",RRF_RT_REG_BINARY,
                     nullptr,data.data(),&bytes)!=ERROR_SUCCESS) return false;
    data.resize(bytes);
    return decode(data,t);
}
inline void reportRecoveryError(const wchar_t* operation,LONG code) {
    if (!code) return;
    const auto message=std::wstring(L"TailRemote recovery: ")+operation+L" error "+std::to_wstring(code)+L"\n";
    OutputDebugStringW(message.c_str());
}
inline bool restored(const Topology& saved) {
    Topology current;
    const auto error=current.read();
    reportRecoveryError(L"query",error);
    return !error && matchesLayout(saved,current);
}
inline bool restore(Topology& saved) {
    for (int tries=0; tries<3 && !restored(saved); ++tries) {
        reportRecoveryError(L"apply",saved.applyTemporary());
        if (!restored(saved)) Sleep(300);
    }
    if (!restored(saved)) {
        reportRecoveryError(L"database",SetDisplayConfig(0,nullptr,0,nullptr,SDC_APPLY | SDC_USE_DATABASE_CURRENT));
        if (!restored(saved)) Sleep(500);
    }
    if (!restored(saved)) return false;
    RegDeleteKeyValueW(HKEY_CURRENT_USER,recoveryKey,L"LayoutV1");
    return true;
}
inline void lockAfterRecovery() {
    const auto until=GetTickCount64()+10000;
    while (!isCurrentProcessSessionLocked() && GetTickCount64()<until) {
        LockWorkStation();
        Sleep(500);
    }
}
// Both orphaned leases and startup recovery must verify the layout before
// requesting a secure desktop. Leave the journal intact on failure.
template<class Restore, class Lock>
bool recoverAndLock(Restore recover, Lock lock) {
    if (!recover()) return false;
    lock();
    return true;
}
inline bool recoverStartup() {
    Topology saved;
    if (!loadJournal(saved)) return true;
    if (restored(saved)) return restore(saved);
    return recoverAndLock([&]{return restore(saved);},lockAfterRecovery);
}

// Runs independently of the capture worker. The host keeps a heartbeat on
// shared memory. If the owner dies there is no dependency on its event loop.
struct Signals {
    volatile LONG armed, ready, emergency, finished;
    volatile LONG64 heartbeat;
};
inline int watchdog(HANDLE mapping) {
    auto s=static_cast<Signals*>(MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,sizeof(Signals)));
    if (!s) return 2;
    Topology saved;
    if (!loadJournal(saved) || !restored(saved) ||
        !RegisterHotKey(nullptr,1,MOD_CONTROL|MOD_ALT|MOD_SHIFT|MOD_NOREPEAT,VK_F10)) return 3;
    InterlockedExchange(&s->ready,1);
    while (!InterlockedCompareExchange(&s->finished,0,0)) {
        MSG msg{};
        if (PeekMessageW(&msg,nullptr,WM_HOTKEY,WM_HOTKEY,PM_REMOVE))
            InterlockedExchange(&s->emergency,1);
        const auto elapsed=GetTickCount64()-InterlockedCompareExchange64(&s->heartbeat,0,0);
        if (elapsed>8000) {
            if (InterlockedCompareExchange(&s->armed,0,0)) {
                InterlockedExchange(&s->emergency,1);
                return recoverAndLock([&]{return restore(saved);},lockAfterRecovery) ? 0 : 4;
            }
            break;
        }
        Sleep(100);
    }
    return 0;
}

class DisplayLease {
    Topology saved;
    DISPLAYCONFIG_PATH_INFO chosen{};
    HANDLE process=nullptr;
    Signals* signals=nullptr;
    void release() {
        if (signals) {
            InterlockedExchange(&signals->finished,1);
            UnmapViewOfFile(signals);
            signals=nullptr;
        }
        if (process) {
            WaitForSingleObject(process,1000);
            CloseHandle(process);
            process=nullptr;
        }
    }
    bool launch() {
        SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
        HANDLE mapping=CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(Signals),nullptr);
        if (!mapping) return false;
        signals=static_cast<Signals*>(MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,sizeof(Signals)));
        if (!signals) {CloseHandle(mapping); return false;}
        heartbeat();
        wchar_t exe[MAX_PATH]{};
        const DWORD len=GetModuleFileNameW(nullptr,exe,MAX_PATH);
        STARTUPINFOEXW si{};
        si.StartupInfo.cb=sizeof(si);
        SIZE_T bytes=0;
        InitializeProcThreadAttributeList(nullptr,1,0,&bytes);
        std::vector<BYTE> storage(bytes);
        si.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (len && len<MAX_PATH && InitializeProcThreadAttributeList(si.lpAttributeList,1,0,&bytes)) {
            PROCESS_INFORMATION pi{};
            std::wstring cmd=L"\""+std::wstring(exe)+L"\" --privacy-watch "+
                std::to_wstring(reinterpret_cast<ULONG_PTR>(mapping));
            if (UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                    &mapping,sizeof(mapping),nullptr,nullptr) &&
                CreateProcessW(exe,cmd.data(),nullptr,nullptr,TRUE,EXTENDED_STARTUPINFO_PRESENT,
                               nullptr,nullptr,&si.StartupInfo,&pi)) {
                CloseHandle(pi.hThread);
                process=pi.hProcess;
            }
            DeleteProcThreadAttributeList(si.lpAttributeList);
        }
        CloseHandle(mapping);
        if (!process) return false;
        for (int i=0;i<60;++i) {
            if (WaitForSingleObject(process,50)!=WAIT_TIMEOUT) return false;
            if (InterlockedCompareExchange(&signals->ready,0,0)) return true;
        }
        return false;
    }
public:
    DisplayLease()=default;
    DisplayLease(const DisplayLease&)=delete;
    DisplayLease& operator=(const DisplayLease&)=delete;
    ~DisplayLease() {
        // An unfinished lease must leave the independent watchdog armed.
        if (signals) UnmapViewOfFile(signals);
        if (process) CloseHandle(process);
    }
    bool heartbeat() {
        if (!signals) return false;
        InterlockedExchange64(&signals->heartbeat,static_cast<LONG64>(GetTickCount64()));
        return process && WaitForSingleObject(process,0)==WAIT_TIMEOUT &&
               !InterlockedCompareExchange(&signals->emergency,0,0);
    }
    bool verified() const {
        Topology current;
        return !current.read() && current.paths.size()==1 &&
               sameOutput(current.paths.front(),chosen) &&
               vdd::isVirtualOutput(sourceName(current.paths.front()));
    }
    bool start() {
        Topology all;
        if (signals || saved.read() || saved.validate() || all.read(QDC_ALL_PATHS)) return false;
        // An all-virtual snapshot cannot establish a safe return path.
        if (std::none_of(saved.paths.begin(),saved.paths.end(),[](const auto& p) {
            auto name=sourceName(p);
            return !name.empty() && !vdd::isVirtualOutput(name);
        })) return false;
        for (const auto& path:all.paths) {
            if (!path.targetInfo.targetAvailable || !vdd::isVirtualOutput(sourceName(path))) continue;
            auto target=singleOutput(path);
            if (target.validate()) continue;
            if (std::any_of(saved.paths.begin(),saved.paths.end(),[](const auto& p){return p.targetInfo.modeInfoIdx==DISPLAYCONFIG_PATH_MODE_IDX_INVALID || p.sourceInfo.modeInfoIdx==DISPLAYCONFIG_PATH_MODE_IDX_INVALID;})) return false;
            chosen=path;
            if (!journal(saved)) return false;
            if (!launch() || !restored(saved)) {
                release();
                RegDeleteKeyValueW(HKEY_CURRENT_USER,recoveryKey,L"LayoutV1");
                return false;
            }
            InterlockedExchange(&signals->armed,1);
            if (target.applyTemporary()) return false;
            for (int i=0;i<30;++i) {
                Sleep(100);
                if (!heartbeat()) return false;
                if (verified()) return true;
            }
            return false;
        }
        return false;
    }
    bool finish() {
        if (!signals) return true;
        heartbeat();
        if (!restore(saved)) return false;
        release();
        return true;
    }
};
} // namespace tv::privacy
