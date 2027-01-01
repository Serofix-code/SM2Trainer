// Start the game, then run this. It loads SM2Trainer.dll into the game.
#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <string>

static DWORD FindGame() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W e{sizeof(e)};
    DWORD pid = 0;
    for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e))
        if (!_wcsicmp(e.szExeFile, L"Spider-Man2.exe")) pid = e.th32ProcessID;
    CloseHandle(snap);
    return pid;
}

static bool Loaded(DWORD pid) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
    MODULEENTRY32W m{sizeof(m)};
    bool found = false;
    for (BOOL ok = Module32FirstW(snap, &m); ok; ok = Module32NextW(snap, &m))
        if (!_wcsicmp(m.szModule, L"SM2Trainer.dll")) found = true;
    CloseHandle(snap);
    return found;
}

static int Finish(const char* text, int code) {
    puts(text);
    Sleep(code ? 8000 : 2500);
    return code;
}

int wmain() {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring dll = self;
    dll.resize(dll.find_last_of(L'\\') + 1);
    dll += L"SM2Trainer.dll";
    if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES)
        return Finish("SM2Trainer.dll is not next to this program.", 1);

    puts("Waiting for Marvel's Spider-Man 2...");
    DWORD pid = 0;
    bool waited = false;
    for (int i = 0; i < 600 && !(pid = FindGame()); ++i) { waited = true; Sleep(500); }
    if (waited && pid) Sleep(10000);        // let the game finish starting
    if (!pid) return Finish("The game did not start.", 1);
    if (Loaded(pid)) return Finish("The trainer is already loaded.", 0);

    HANDLE game = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                              PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid);
    if (!game) return Finish("Could not open the game. Try running as administrator.", 1);
    size_t bytes = (dll.size() + 1) * sizeof(wchar_t);
    void* mem = VirtualAllocEx(game, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mem || !WriteProcessMemory(game, mem, dll.c_str(), bytes, nullptr))
        return Finish("Could not write to the game.", 1);
    auto load = (LPTHREAD_START_ROUTINE)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
    HANDLE thread = CreateRemoteThread(game, nullptr, 0, load, mem, 0, nullptr);
    if (!thread) return Finish("Could not load the trainer.", 1);
    WaitForSingleObject(thread, 10000);
    CloseHandle(thread);
    VirtualFreeEx(game, mem, 0, MEM_RELEASE);
    CloseHandle(game);
    return Finish("Loaded. Press F1 in the game, or hold R3 on a controller.", 0);
}
