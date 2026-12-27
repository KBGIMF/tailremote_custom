// Standalone local smoke test. Never registered as an automatic CTest.
#include "privacy/DisplayTopology.h"
#include <cstdio>
#include <cwchar>
using namespace tv::privacy;

static bool restored(const Topology& saved) {
    Topology active;
    return !active.read() && matchesLayout(saved,active);
}

static bool recover(Topology& saved) {
    for (int i=0; i<3; ++i) {
        if (restored(saved)) return true;
        saved.applyTemporary();
        Sleep(350);
    }
    if (restored(saved)) return true;
    // Use the saved Windows database as the last resort. Do not overwrite it.
    SetDisplayConfig(0,nullptr,0,nullptr,SDC_APPLY | SDC_USE_DATABASE_CURRENT);
    Sleep(500);
    return restored(saved);
}

static int guard(HANDLE ready, HANDLE done, bool live) {
    Topology saved;
    if (saved.read() || saved.validate() || !SetEvent(ready)) return 2;
    WaitForSingleObject(done,7000);
    return (live ? recover(saved) : restored(saved)) ? 0 : 3;
}

static bool virtualTarget(const DISPLAYCONFIG_PATH_INFO& p) {
    if (!p.targetInfo.targetAvailable) return false;
    const auto name = sourceName(p);
    DISPLAY_DEVICEW d{};
    d.cb=sizeof(d);
    for (DWORD i=0; EnumDisplayDevicesW(nullptr,i,&d,0); ++i) {
        if (name == d.DeviceName)
            return _wcsicmp(d.DeviceString,L"Virtual Display Driver")==0;
    }
    return false;
}

int wmain(int argc, wchar_t** argv) {
    if (argc==4 && (!wcscmp(argv[1],L"--guard") || !wcscmp(argv[1],L"--guard-check")))
        return guard(reinterpret_cast<HANDLE>(_wcstoui64(argv[2],nullptr,10)),
                     reinterpret_cast<HANDLE>(_wcstoui64(argv[3],nullptr,10)), !wcscmp(argv[1],L"--guard"));
    const bool live = argc==2 && !wcscmp(argv[1],L"--local-roundtrip");
    if (!live && (argc!=2 || wcscmp(argv[1],L"--check-guard"))) return 1;
    Topology saved, all;
    if (saved.read() || saved.paths.size()!=1 || saved.validate() ||
        virtualTarget(saved.paths.front()) || all.read(QDC_ALL_PATHS)) return 2;
    const auto it=std::find_if(all.paths.begin(),all.paths.end(),virtualTarget);
    if (it==all.paths.end() || sameOutput(*it,saved.paths.front())) return 3;
    auto target=singleOutput(*it);
    if (target.validate()) return 4;
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    HANDLE ready=CreateEventW(&sa,TRUE,FALSE,nullptr);
    HANDLE done=CreateEventW(&sa,TRUE,FALSE,nullptr);
    if (!ready || !done) return 5;
    wchar_t exe[MAX_PATH]{};
    DWORD len=GetModuleFileNameW(nullptr,exe,MAX_PATH);
    if (!len || len>=MAX_PATH) return 6;
    std::wstring cmd=L"\""+std::wstring(exe)+(live ? L"\" --guard " : L"\" --guard-check ")+
        std::to_wstring(reinterpret_cast<ULONG_PTR>(ready))+L" "+
        std::to_wstring(reinterpret_cast<ULONG_PTR>(done));
    STARTUPINFOW si{};
    si.cb=sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe,cmd.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,
                        nullptr,nullptr,&si,&pi)) return 7;
    CloseHandle(pi.hThread);
    if (WaitForSingleObject(ready,3000)!=WAIT_OBJECT_0 || !restored(saved) ||
        WaitForSingleObject(pi.hProcess,0)!=WAIT_TIMEOUT) {
        SetEvent(done);
        return 8;
    }
    bool verified=!live;
    if (live) {
        LONG rc=target.applyTemporary();
        if (!rc) {
            Sleep(1000);
            Topology active;
            verified=!active.read() && active.paths.size()==1 &&
                sameOutput(active.paths.front(),*it) && virtualTarget(active.paths.front());
            if (verified) Sleep(2000);
        }
        bool ok=recover(saved);
        std::printf("apply=%ld virtualOnly=%d restored=%d\n",rc,verified,ok);
    }
    SetEvent(done);
    DWORD code=1;
    if (WaitForSingleObject(pi.hProcess,10000)==WAIT_OBJECT_0)
        GetExitCodeProcess(pi.hProcess,&code);
    CloseHandle(pi.hProcess);
    CloseHandle(ready);
    CloseHandle(done);
    const bool ok=restored(saved);
    std::printf("guard=%lu originalLayout=%d\n",code,ok);
    return verified && ok && !code ? 0 : 9;
}
