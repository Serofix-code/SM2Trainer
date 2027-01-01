// Reads the controller through the game's own calls, and hides input from
// the game while the menu is open.
#include "common.h"
#include <xinput.h>
#include "MinHook.h"

namespace {
std::atomic<bool> g_block{false};
std::atomic<uint32_t> g_pad{0}, g_xpad{0};
std::atomic<ULONGLONG> g_padTime{0};

// libScePad: buttons at 0, sticks at 4..7, triggers at 8..9
void Filter(uint8_t* data) {
    g_pad = *(uint32_t*)data;
    g_padTime = GetTickCount64();
    if (g_block) {
        *(uint32_t*)data = 0;
        memset(data + 4, 0x80, 4);
        data[8] = data[9] = 0;
    }
}

using ReadStateFn = int (*)(int, uint8_t*);
using ReadFn = int (*)(int, uint8_t*, int);
ReadStateFn oReadState;
ReadFn oRead;

int hkReadState(int handle, uint8_t* data) {
    int r = oReadState(handle, data);
    if (r == 0 && data) Filter(data);
    return r;
}
int hkRead(int handle, uint8_t* data, int num) {
    int r = oRead(handle, data, num);
    if (r > 0 && data) {
        const int stride = 0x78;            // sizeof(ScePadData)
        for (int i = 0; i < r; ++i) Filter(data + i * stride);
    }
    return r;
}

using XStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
XStateFn oX14, oX91;

DWORD Xbox(XStateFn original, DWORD user, XINPUT_STATE* state) {
    DWORD r = original(user, state);
    if (r != ERROR_SUCCESS || !state || user != 0) return r;
    WORD b = state->Gamepad.wButtons;
    uint32_t out = 0;
    if (b & XINPUT_GAMEPAD_DPAD_UP) out |= PAD_UP;
    if (b & XINPUT_GAMEPAD_DPAD_DOWN) out |= PAD_DOWN;
    if (b & XINPUT_GAMEPAD_DPAD_LEFT) out |= PAD_LEFT;
    if (b & XINPUT_GAMEPAD_DPAD_RIGHT) out |= PAD_RIGHT;
    if (b & XINPUT_GAMEPAD_LEFT_SHOULDER) out |= PAD_L1;
    if (b & XINPUT_GAMEPAD_RIGHT_SHOULDER) out |= PAD_R1;
    if (b & XINPUT_GAMEPAD_A) out |= PAD_CROSS;
    if (b & XINPUT_GAMEPAD_B) out |= PAD_CIRCLE;
    g_xpad = out;
    if (g_block) ZeroMemory(&state->Gamepad, sizeof(state->Gamepad));
    return r;
}
DWORD WINAPI hkX14(DWORD u, XINPUT_STATE* s) { return Xbox(oX14, u, s); }
DWORD WINAPI hkX91(DWORD u, XINPUT_STATE* s) { return Xbox(oX91, u, s); }

UINT(WINAPI* oRawData)(HRAWINPUT, UINT, LPVOID, PUINT, UINT) = nullptr;
UINT(WINAPI* oRawBuffer)(PRAWINPUT, PUINT, UINT);

void Neutralize(RAWINPUT* in) {
    if (in->header.dwType == RIM_TYPEMOUSE) {
        in->data.mouse.lLastX = in->data.mouse.lLastY = 0;
        in->data.mouse.ulButtons = 0;
    } else if (in->header.dwType == RIM_TYPEKEYBOARD) {
        in->data.keyboard.Flags |= RI_KEY_BREAK;     // reads as key released
    }
}

UINT WINAPI hkRawData(HRAWINPUT h, UINT cmd, LPVOID data, PUINT size, UINT header) {
    UINT r = oRawData(h, cmd, data, size, header);
    if (g_block && data && cmd == RID_INPUT && r != (UINT)-1 && r > 0) Neutralize((RAWINPUT*)data);
    return r;
}
UINT WINAPI hkRawBuffer(PRAWINPUT data, PUINT size, UINT header) {
    UINT r = oRawBuffer(data, size, header);
    if (g_block && data && r != (UINT)-1) {
        RAWINPUT* in = data;
        for (UINT i = 0; i < r; ++i) {
            Neutralize(in);
            in = (RAWINPUT*)(((uintptr_t)in + in->header.dwSize + 7) & ~(uintptr_t)7);
        }
    }
    return r;
}

template <class T> bool Hook(const wchar_t* module, const char* name, void* detour, T* original) {
    if (*original) return true;          // already hooked
    HMODULE m = GetModuleHandleW(module);
    void* target = m ? (void*)GetProcAddress(m, name) : nullptr;
    if (!target) return false;
    bool ok = MH_CreateHook(target, detour, (void**)original) == MH_OK && MH_EnableHook(target) == MH_OK;
    Log("hook %s: %s", name, ok ? "ok" : "failed");
    return ok;
}
}  // namespace

namespace input {
bool Init() {
    bool a = Hook(L"libScePad.dll", "scePadReadState", (void*)hkReadState, &oReadState);
    bool b = Hook(L"libScePad.dll", "scePadRead", (void*)hkRead, &oRead);
    bool c = Hook(L"xinput1_4.dll", "XInputGetState", (void*)hkX14, &oX14);
    bool d = Hook(L"xinput9_1_0.dll", "XInputGetState", (void*)hkX91, &oX91);
    Hook(L"user32.dll", "GetRawInputData", (void*)hkRawData, &oRawData);
    Hook(L"user32.dll", "GetRawInputBuffer", (void*)hkRawBuffer, &oRawBuffer);
    return a || b || c || d;
}
void Shutdown() { g_block = false; }
uint32_t Buttons() {
    uint32_t pad = GetTickCount64() - g_padTime < 500 ? g_pad.load() : 0;
    return pad | g_xpad.load();
}
void Block(bool on) { g_block = on; }
}  // namespace input
