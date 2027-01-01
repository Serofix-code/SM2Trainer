#include "common.h"
#include <cstdio>
#include <cstdarg>
#include "MinHook.h"

namespace {
HMODULE g_self;
std::wstring g_logPath;
std::atomic<bool> g_unload{false};

// The app's once a frame update on the game's main thread. That is our tick.
using FrameFn = uint64_t (*)(void*, uint8_t);
FrameFn oFrame;
uint64_t hkFrame(void* app, uint8_t flag) {
    uint64_t r = oFrame(app, flag);
    static bool logged = false;
    if (!logged) { logged = true; Log("tick running on thread %lu", GetCurrentThreadId()); }
    game::Tick();
    return r;
}

void Unload() {
    Log("unloading");
    game::SetGodmode(false);
    game::SetInfiniteWebs(false);
    game::SetFly(false); game::SetFreecam(false); game::SetNoCooldowns(false);
    game::SetGadgetAmmo(false); game::SetMaxCombo(false);
    game::SetCamoStays(false); game::SetCamoReady(false); game::SetStealth(false);
    game::SetSurgeReady(false); game::SetSurgeStays(false); game::SetInfiniteFocus(false);
    game::SetOneHit(false);
    game::ResetSpeed();
    game::SetSuperSpeed(false); game::SetFreeze(false); game::SetHudOff(false); game::ClearWorld(); game::SetInfo(false);
    Sleep(300);                 // let the main thread undo the cheats
    input::Shutdown();
    MH_DisableHook(MH_ALL_HOOKS);
    Sleep(500);                 // let calls inside our hooks return
    MH_Uninitialize();
}

bool GameWindowUp() {
    DWORD pid = 0;
    HWND w = FindWindowW(L"GameNxApp", nullptr);
    if (w) GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}

DWORD WINAPI Boot(void*) {
    // only one copy per game, in case it auto started and SM2Trainer.exe is run too
    wchar_t name[64];
    swprintf_s(name, L"SM2Trainer-%lu", GetCurrentProcessId());
    HANDLE only = CreateMutexW(nullptr, FALSE, name);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(only);
        FreeLibraryAndExitThread(g_self, 0);
    }
    // when it starts together with the game, wait until the game is up
    if (!GameWindowUp()) {
        while (!GameWindowUp()) Sleep(500);
        Sleep(8000);
    }
    Log("---- SM2 trainer loaded ----");
    if (!game::Init()) {
        MessageBoxW(nullptr, L"This game version is not supported yet. See trainer.log.", L"SM2 Trainer", MB_ICONWARNING);
        return 0;
    }
    if (MH_Initialize() != MH_OK) return 0;
    input::Init();
    void* frame = game::FrameFunction();
    if (!frame || MH_CreateHook(frame, (void*)hkFrame, (void**)&oFrame) != MH_OK || MH_EnableHook(frame) != MH_OK) {
        Log("tick hook failed");
        MessageBoxW(nullptr, L"Could not connect to the game. See trainer.log.", L"SM2 Trainer", MB_ICONWARNING);
        return 0;
    }
    assets::LoadAsync();
    menu::Start(g_self);
    // the controller libraries load after the game starts, keep looking for them
    for (int i = 0; !g_unload; ++i) {
        if (i % 10 == 0) input::Init();
        Sleep(100);
    }
    menu::Stop();
    Unload();
    while (!assets::Ready() && !assets::Failed()) Sleep(100);
    Log("unloaded");
    CloseHandle(only);
    FreeLibraryAndExitThread(g_self, 0);
}
}  // namespace

void RequestUnload() { g_unload = true; }

void Log(const char* fmt, ...) {
    static std::mutex lock;
    std::lock_guard<std::mutex> g(lock);
    FILE* f = nullptr;
    if (_wfopen_s(&f, g_logPath.c_str(), L"a") || !f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(f, "%02d:%02d:%02d ", t.wHour, t.wMinute, t.wSecond);
    va_list a;
    va_start(a, fmt);
    vfprintf(f, fmt, a);
    va_end(a);
    fputc('\n', f);
    fclose(f);
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        // as version.dll we can get picked up by other programs in the folder
        wchar_t exe[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        const wchar_t* file = wcsrchr(exe, L'\\');
        if (!file || _wcsicmp(file + 1, L"Spider-Man2.exe")) return TRUE;
        g_self = module;
        wchar_t path[MAX_PATH];
        GetModuleFileNameW(module, path, MAX_PATH);
        g_logPath = path;
        g_logPath.resize(g_logPath.find_last_of(L'\\') + 1);
        g_logPath += L"trainer.log";
        CloseHandle(CreateThread(nullptr, 0, Boot, nullptr, 0, nullptr));
    }
    return TRUE;
}
