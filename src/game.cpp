#include "common.h"
#include <psapi.h>
#include <cmath>
#include <set>
#include <algorithm>

namespace {
using std::vector;

uint8_t* g_text = nullptr;
size_t g_textSize = 0;

// any: several matches are fine, the caller knows they are all alike
uint8_t* Find(const char* pattern, bool any = false) {
    vector<int> pat;
    for (const char* p = pattern; *p;) {
        if (*p == ' ') { ++p; continue; }
        if (*p == '?') { pat.push_back(-1); p += 2; continue; }
        pat.push_back((int)strtoul(p, nullptr, 16));
        p += 2;
    }
    uint8_t* found = nullptr;
    for (size_t i = 0; i + pat.size() <= g_textSize; ++i) {
        if (g_text[i] != pat[0]) continue;
        size_t k = 1;
        while (k < pat.size() && (pat[k] < 0 || g_text[i + k] == pat[k])) ++k;
        if (k == pat.size()) {
            if (found) return nullptr;     // not unique, don't guess
            found = g_text + i;
            if (any) break;
        }
    }
    return found;
}

// target of an instruction that ends with a 32 bit relative address
uint8_t* Rel(uint8_t* ins, int length) {
    return ins + length + *(int32_t*)(ins + length - 4);
}

uint8_t* CallAt(uint8_t* at) { return at && *at == 0xE8 ? Rel(at, 5) : nullptr; }

using GetActorFn = uint8_t* (*)(const uint32_t*);
using SendMessageFn = void (*)(int, void*, const uint32_t*, int, const void*, int);
using ResetComponentFn = void (*)(void*, int);
using ObjectFn = void (*)(void*);
using AddComponentFn = void* (*)(void*, void*, void*);

GetActorFn GetActor;
SendMessageFn SendGameMessage;
ResetComponentFn ResetComponent;
ObjectFn PriusCtor, PriusInit, PriusDtorA, PriusDtorB, ResultDtor;
AddComponentFn AddComponent;

uint8_t** g_actorTable;
uint32_t* g_actorCount;
uint8_t* g_heroSystem;
void** g_ammoMessage;
void* g_invulnType;
void* g_invulnVtable;

std::atomic<bool> g_god{false}, g_webs{false}, g_hasHero{false};
std::atomic<ULONGLONG> g_lastTick{0};
std::atomic<int> g_teleport{0};
std::atomic<bool> g_fly{false}, g_ohk{false}, g_saveSpot{false}, g_goSpot{false};
using TimeScaleFn = void (*)(void*, int, float, float, const char*, int);
TimeScaleFn SetTimeScale;
using SwapModelFn = bool (*)(void*, uint64_t);
SwapModelFn SwapModel;                 // what the game's "swap actor model" action calls
std::atomic<bool> g_scanModels{false}, g_modelAsked{false};
std::atomic<uint64_t> g_modelWanted{0};
std::vector<Model> g_models;           // guarded by g_lock
uint64_t g_ownModel = 0;
// refills every ability by a share of its full charge, as the game's script action does
using RefillFn = void (*)(void*, float, uint8_t, const char*);
RefillFn RefillAbilities;
std::atomic<bool> g_noCool{false};
std::atomic<bool> g_gadgets{false}, g_combo{false}, g_camoStay{false}, g_camoReady{false}, g_stealth{false};
std::atomic<bool> g_surgeReady{false}, g_surgeStay{false}, g_focus{false};
void** g_giveAmmoMessage;              // null when this game version isn't recognised
bool g_stealthApplied = false;
ObjectFn RefreshAlpha;                 // second argument is always -1
std::atomic<bool> g_free{false};
const float kSpeeds[] = {0.25f, 0.5f, 1.0f, 1.5f, 2.0f, 3.0f};
const int kSpeedCount = 6, kNormalSpeed = 2;
std::atomic<int> g_speed{kNormalSpeed};
int g_speedApplied = kNormalSpeed;
std::atomic<bool> g_boost{false}, g_freeze{false}, g_hideHud{false};
std::atomic<int> g_characterAsked{0};           // one of the Ask values
std::atomic<bool> g_venom{false};
void (*SetActorScale)(uint8_t*, float);            // one actor's own clock
void (*SetHudHidden)(void*, uint32_t, bool);
void* g_hud;
int (*CharacterIndex)(void*, uint32_t);             // place in the game's character list, -1 if missing
void (*SetCharacter)(void*, int, int, bool);
bool g_freeApplied = false;
float g_back[3];
void* g_timeSystem;
bool g_flying = false, g_haveSpot = false;
float g_flyPos[3], g_spot[3];

std::mutex g_lock;
vector<uint64_t> g_unlockQueue, g_removeQueue;
std::set<uint64_t> g_watch, g_owned;
struct Gift { uint64_t item; int count; const char* name; };
vector<Gift> g_gifts;

bool g_godApplied = false, g_websApplied = false;
uint32_t g_heroHandle = 0;

uint8_t* HeroActor(uint32_t* handle = nullptr) {
    uint32_t h = *(uint32_t*)(g_heroSystem + 0x14);
    if (handle) *handle = h;
    return h ? GetActor(&h) : nullptr;
}

const char* ComponentName(uint8_t* info) {
    return info ? *(const char**)(info + 0x60) : nullptr;
}

// calls fn(info, component) for every component on the actor
template <class F> void EachComponent(uint8_t* actor, F fn) {
    uint8_t* list = *(uint8_t**)(actor + 0x68);
    uint16_t count = *(uint16_t*)(actor + 0x70);
    for (int i = 0; list && i < count; ++i)
        fn(*(uint8_t**)(list + 16 * i), *(uint8_t**)(list + 16 * i + 8));
    uint8_t* table = *(uint8_t**)(actor + 0x80);
    uint16_t cap = *(uint16_t*)(actor + 0x88);
    for (int i = 0; table && i < cap; ++i) {
        uint8_t* info = *(uint8_t**)(table + 16 * i);
        if (info) fn(info, *(uint8_t**)(table + 16 * i + 8));
    }
}

uint8_t* Component(uint8_t* actor, const char* name) {
    uint8_t* found = nullptr;
    EachComponent(actor, [&](uint8_t* info, uint8_t* comp) {
        const char* n = ComponentName(info);
        if (!found && n && !strcmp(n, name)) found = comp;
    });
    return found;
}

float* Position(uint8_t* actor) {
    uint8_t* transform = *(uint8_t**)actor;
    return transform ? (float*)(transform + 0x30) : nullptr;
}

void ApplyWebs(uint32_t hero, bool on) {
    struct { int32_t mask; uint8_t enabled; uint8_t pad[3]; } data = {0, (uint8_t)on, {0, 0, 0}};
    SendGameMessage(1, *g_ammoMessage, &hero, 1, &data, 8);
}

// Same steps as the game's own "set damage invulnerable" script action
void ApplyGod(uint8_t* actor, bool on) {
    uint8_t* existing = nullptr;
    EachComponent(actor, [&](uint8_t* info, uint8_t* comp) {
        if (info == g_invulnType) existing = comp;
    });
    if (existing) ResetComponent(existing, 0);
    if (!on) return;

    alignas(16) uint8_t prius[0x200] = {};
    PriusCtor(prius);
    *(void**)prius = g_invulnVtable;
    prius[0x70] = 1;
    PriusInit(prius);
    *(uint64_t*)(prius + 0x08) |= 8;
    *(uint64_t*)(prius + 0x18) |= 8;
    prius[0x54] = 1;
    AddComponent(actor, g_invulnType, prius);
    *(void**)prius = g_invulnVtable;
    PriusDtorA(prius);
    PriusDtorB(prius);
}

struct Marker { float pos[3]; uint8_t* actor; uint8_t* comp; };

// no C++ objects in here, so a half freed actor can't take the game down
bool ReadMarker(uint8_t* actor, const char* component, Marker& m) {
    __try {
        if (!*(uint8_t**)actor || *(uint16_t*)(actor + 0x70) > 600) return false;
        uint8_t* c = Component(actor, component);
        float* p = c ? Position(actor) : nullptr;
        if (!p) return false;
        m = {{p[0], p[1], p[2]}, actor, c};
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

vector<Marker> Markers(const char* component, uint8_t* hero) {
    vector<Marker> out;
    uint8_t* table = *g_actorTable;
    uint32_t count = *g_actorCount;
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t* actor = table + (size_t)i * 0xC0;
        Marker m;
        if (actor != hero && ReadMarker(actor, component, m)) out.push_back(m);
    }
    return out;
}

int g_checks = 0;
ULONGLONG g_checkAt = 0;

void Jump(uint8_t* hero, const float* target, float lift = 25.0f) {
    float* p = Position(hero);
    if (!p) return;
    Log("teleport %.0f %.0f %.0f -> %.0f %.0f %.0f", p[0], p[1], p[2], target[0], target[1] + lift, target[2]);
    // land a bit above the spot, the city may still be streaming in
    p[0] = target[0];
    p[1] = target[1] + lift;
    p[2] = target[2];
    g_flyPos[0] = p[0];
    g_flyPos[1] = p[1];
    g_flyPos[2] = p[2];
    g_checks = 3;                          // see if the game keeps us there
    g_checkAt = GetTickCount64() + 700;
}

void CheckJump(uint8_t* hero) {
    if (!g_checks || GetTickCount64() < g_checkAt) return;
    --g_checks;
    g_checkAt += 1500;
    if (float* p = Position(hero)) Log("after teleport: at %.0f %.0f %.0f", p[0], p[1], p[2]);
}

// everything on the map, to work out which marker is the mission
void DumpMap(uint8_t* hero) {
    float* me = Position(hero);
    vector<Marker> marks = Markers("MapElement", hero);
    Log("map dump: %zu markers, hero at %.0f %.0f %.0f", marks.size(), me[0], me[1], me[2]);
    int lines = 0;
    for (auto& m : marks) {
        if (lines++ >= 600) break;
        char names[900] = "";
        EachComponent(m.actor, [&](uint8_t* info, uint8_t*) {
            const char* n = ComponentName(info);
            if (n && strlen(names) + strlen(n) + 2 < sizeof(names)) {
                strcat_s(names, " ");
                strcat_s(names, n);
            }
        });
        Log("  kind %d at %.0f %.0f %.0f:%s", m.comp[0x4c], m.pos[0], m.pos[1], m.pos[2], names);
    }
}

void Teleport(uint8_t* hero, int which) {
    if (which == 2) {
        DumpMap(hero);
        menu::Toast("Objective not supported yet, map saved to the log");
        return;
    }
    vector<Marker> marks = Markers("Waypoint", hero);
    Log("teleport request %d, %zu waypoint markers", which, marks.size());
    if (marks.empty()) {
        menu::Toast("No waypoint found. Set one on the map first.");
        return;
    }
    Jump(hero, marks.front().pos);
    menu::Toast("Teleported");
}

using CanAddFn = bool (*)(void*, uint64_t, int);
using GetCountFn = int (*)(void*, uint64_t);
using AddFn = void (*)(void*, void*, uint64_t, int);
#define VCALL(obj, offset, type) ((type)(*(void***)(obj))[(offset) / 8])

void Inventory(uint8_t* hero) {
    uint8_t* inv = Component(hero, "GameInventoryManager");
    if (!inv) return;

    vector<uint64_t> queue;
    std::set<uint64_t> watch;
    {
        std::lock_guard<std::mutex> g(g_lock);
        queue.swap(g_unlockQueue);
        watch = g_watch;
    }

    int added = 0, refused = 0;
    for (uint64_t item : queue) {
        if (VCALL(inv, 0x1C8, GetCountFn)(inv, item) > 0) continue;
        if (!VCALL(inv, 0x168, CanAddFn)(inv, item, 1)) {
            Log("game refused item %016llx", item);
            ++refused;
            continue;
        }
        alignas(16) uint8_t result[0x100] = {};
        VCALL(inv, 0x80, AddFn)(inv, result, item, 1);
        ResultDtor(result);
        ++added;
    }
    if (!queue.empty()) {
        Log("unlock: %d added, %d refused, %zu asked", added, refused, queue.size());
        char text[96];
        if (added) sprintf_s(text, "Unlocked %d item%s", added, added == 1 ? "" : "s");
        else sprintf_s(text, refused ? "The game would not add it" : "Already unlocked");
        menu::Toast(text);
    }

    static ULONGLONG next = 0;
    vector<Gift> gifts;
    {
        std::lock_guard<std::mutex> g(g_lock);
        gifts.swap(g_gifts);
    }
    for (auto& gift : gifts) {
        int before = VCALL(inv, 0x1C8, GetCountFn)(inv, gift.item);
        bool can = VCALL(inv, 0x168, CanAddFn)(inv, gift.item, gift.count);
        if (can) {
            alignas(16) uint8_t result[0x100] = {};
            VCALL(inv, 0x80, AddFn)(inv, result, gift.item, gift.count);
            ResultDtor(result);
        }
        int after = VCALL(inv, 0x1C8, GetCountFn)(inv, gift.item);
        Log("give %s x%d: can %d, had %d, now %d", gift.name, gift.count, (int)can, before, after);
        char text[96];
        if (after > before) sprintf_s(text, "%s: %d", gift.name, after);
        else sprintf_s(text, "The game would not add more %s", gift.name);
        menu::Toast(text);
    }

    vector<uint64_t> remove;
    {
        std::lock_guard<std::mutex> g(g_lock);
        remove.swap(g_removeQueue);
    }
    int removed = 0;
    for (uint64_t item : remove) {
        int have = VCALL(inv, 0x1C8, GetCountFn)(inv, item);
        if (have <= 0) continue;
        // the call behind the game's own "remove from inventory" action
        alignas(16) uint8_t result[0x100] = {};
        VCALL(inv, 0x98, AddFn)(inv, result, item, have);
        ResultDtor(result);
        int left = VCALL(inv, 0x1C8, GetCountFn)(inv, item);
        Log("remove %016llx: had %d, now %d", item, have, left);
        if (left < have) ++removed;
    }
    if (!remove.empty()) {
        menu::Toast(removed ? "Suit removed" : "The game would not remove it");
        next = 0;
    }

    ULONGLONG now = GetTickCount64();
    if (watch.empty() || (queue.empty() && now < next)) return;
    next = now + 1000;
    std::set<uint64_t> owned;
    for (uint64_t item : watch)
        if (VCALL(inv, 0x1C8, GetCountFn)(inv, item) > 0) owned.insert(item);
    std::lock_guard<std::mutex> g(g_lock);
    g_owned.swap(owned);
}

bool Held(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

// camera direction the hero camera is using, false when it doesn't look like one
bool CameraForward(uint8_t* hero, float* f) {
    uint8_t* cam = Component(hero, "HeroCameraManager");
    if (!cam) return false;
    memcpy(f, cam + 0x8B0, 12);
    float len = f[0] * f[0] + f[1] * f[1] + f[2] * f[2];
    return len > 0.95f && len < 1.05f;
}

// holds the hero in the air and moves them with the keys
void DoFly(uint8_t* hero) {
    float* p = Position(hero);
    if (!p || !(g_fly || g_free)) { g_flying = false; return; }
    static ULONGLONG last = 0;
    ULONGLONG now = GetTickCount64();
    if (!g_flying) {
        g_flying = true;
        last = now;
        memcpy(g_flyPos, p, 12);
    }
    float dt = (now - last) / 1000.0f;
    last = now;
    if (dt > 0.1f) dt = 0.1f;

    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    float f[3];
    if (pid == GetCurrentProcessId() && !menu::IsOpen() && CameraForward(hero, f)) {
        float step = (Held(VK_SHIFT) ? 90.0f : 25.0f) * dt;
        float flat = sqrtf(f[0] * f[0] + f[2] * f[2]);
        float right[3] = {0, 0, 0};
        if (flat > 0.01f) { right[0] = -f[2] / flat; right[2] = f[0] / flat; }
        float ahead = (Held('W') ? 1.0f : 0.0f) - (Held('S') ? 1.0f : 0.0f);
        float side = (Held('D') ? 1.0f : 0.0f) - (Held('A') ? 1.0f : 0.0f);
        float up = (Held(VK_SPACE) ? 1.0f : 0.0f) - (Held('C') ? 1.0f : 0.0f);
        for (int i = 0; i < 3; ++i) g_flyPos[i] += (f[i] * ahead + right[i] * side) * step;
        g_flyPos[1] += up * step;
    }
    memcpy(p, g_flyPos, 12);
}

// enemies have their own health types. Bosses are left out on purpose.
const char* const kEnemyHealth[] = {"Health", "BotHealth", "BeastBotHealth", "MultiTurretBotHealth"};
std::set<std::string> g_seenHealth;

void NoteHealth(const char* name, float max, float now) {
    if (g_seenHealth.insert(name).second) Log("one hit: found %s, %.0f of %.0f", name, now, max);
}

bool WeakenIfTarget(uint8_t* actor, const float* me, const char*& type, float& max, float& was) {
    __try {
        if (!*(uint8_t**)actor || *(uint16_t*)(actor + 0x70) > 600) return false;
        float* p = Position(actor);
        if (!p) return false;
        float x = p[0] - me[0], y = p[1] - me[1], z = p[2] - me[2];
        if (!(x * x + y * y + z * z < 60.0f * 60.0f)) return false;
        uint8_t* health = nullptr;
        bool hero = false;
        EachComponent(actor, [&](uint8_t* info, uint8_t* comp) {
            const char* n = ComponentName(info);
            if (!n) return;
            for (const char* t : kEnemyHealth)
                if (!strcmp(n, t)) { health = comp; type = t; }
            if (!strcmp(n, "HeroHealth") || !strcmp(n, "HeroLocal")) hero = true;
        });
        if (!health || hero) return false;
        max = *(float*)(health + 0xA0);
        float& now = *(float*)(health + 0xD0);
        was = now;
        if (max > 1 && max < 100000 && now > 1) { now = 1; return true; }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return false;
}

bool IsEnemy(uint8_t* actor, const float* me) {
    __try {
        if (!*(uint8_t**)actor || *(uint16_t*)(actor + 0x70) > 600) return false;
        float* p = Position(actor);
        if (!p) return false;
        float x = p[0] - me[0], y = p[1] - me[1], z = p[2] - me[2];
        if (!(x * x + y * y + z * z < 60.0f * 60.0f)) return false;
        bool health = false, hero = false;
        EachComponent(actor, [&](uint8_t* info, uint8_t*) {
            const char* n = ComponentName(info);
            if (!n) return;
            for (const char* t : kEnemyHealth)
                if (!strcmp(n, t)) health = true;
            if (!strcmp(n, "HeroHealth") || !strcmp(n, "HeroLocal")) hero = true;
        });
        return health && !hero;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return false;
}

std::atomic<bool> g_info{false}, g_weaken{false};
std::wstring g_infoText;                        // guarded by g_lock

void OneHitKills(uint8_t* hero) {
    static ULONGLONG next = 0;
    ULONGLONG now = GetTickCount64();
    float* me = Position(hero);
    bool once = g_weaken.exchange(false);
    if (!me || (!once && (!g_ohk || now < next))) return;
    next = now + 400;
    uint8_t* table = *g_actorTable;
    uint32_t count = *g_actorCount;
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t* actor = table + (size_t)i * 0xC0;
        const char* type = nullptr;
        float max = 0, was = 0;
        if (actor != hero && WeakenIfTarget(actor, me, type, max, was)) NoteHealth(type, max, was);
    }
}

// the same two steps the game's model fade action takes
void SetAlpha(uint8_t* actor, uint8_t alpha) {
    uint8_t* transform = *(uint8_t**)actor;
    if (!transform || transform[0xAC] == alpha) return;
    transform[0xAC] = alpha;
    ((void (*)(void*, int))RefreshAlpha)(transform, -1);
}

// there is no separate camera to move, so the hidden hero carries it
void FreeCamera(uint8_t* hero) {
    float* p = Position(hero);
    if (!p || !RefreshAlpha) return;
    bool on = g_free;
    if (on && !g_freeApplied) {
        memcpy(g_back, p, 12);
        g_flying = false;
        Log("freecam on at %.0f %.0f %.0f", p[0], p[1], p[2]);
    }
    if (on) SetAlpha(hero, 0);
    if (!on && g_freeApplied) {
        SetAlpha(hero, 255);
        g_flying = false;
        Jump(hero, g_back, 0.0f);
        Log("freecam off");
    }
    g_freeApplied = on;
}

void Cooldowns(uint8_t* hero) {
    static ULONGLONG next = 0;
    ULONGLONG now = GetTickCount64();
    if (!g_noCool || !RefillAbilities || now < next) return;
    next = now + 250;
    if (uint8_t* abilities = Component(hero, "HeroSlottedAbilityManager"))
        // an ability's number is how long it still has to wait, so take it away
        RefillAbilities(abilities, -1.0f, 1, "Script");
}

// the same message the game's "give ammo" script action sends
void GadgetAmmo(uint32_t hero) {
    static ULONGLONG next = 0;
    ULONGLONG now = GetTickCount64();
    if (!g_gadgets || !g_giveAmmoMessage || now < next) return;
    next = now + 500;
    struct { int32_t mask; float amount; uint8_t flag; uint8_t pad[3]; } data = {0, 100.0f, 0, {0, 0, 0}};
    SendGameMessage(1, *g_giveAmmoMessage, &hero, 1, &data, 12);
}

void Camouflage(uint8_t* hero) {
    bool stealth = g_stealth;
    if (!g_camoStay && !g_camoReady && !stealth && !g_stealthApplied) return;
    uint8_t* camo = Component(hero, "HeroInvisibilityManager");
    if (!camo) return;
    // 2 is "invisible"; 0x160 counts the time left, 0x174 the cooldown left
    if (g_camoStay && *(int*)(camo + 0x74) == 2) *(float*)(camo + 0x160) = *(float*)(camo + 0x164);
    if (g_camoReady) *(float*)(camo + 0x174) = 0.0f;
    // while this is set the game puts the hero in camouflage and keeps him there
    if (stealth || g_stealthApplied) camo[0x1F6] = stealth ? 1 : 0;
    g_stealthApplied = stealth;
}

// only raises a combo that is already running
void MaxCombo(uint8_t* hero) {
    if (!g_combo) return;
    if (uint8_t* combo = Component(hero, "HeroComboCounter")) {
        int& count = *(int*)(combo + 0x50);
        if (count > 0 && count < 999) count = 999;
    }
}

// Miles has his own meter for Mega Venom Blast
void VenomBlast(uint8_t* hero) {
    uint8_t* venom = Component(hero, "HeroVenomModeManager");
    if (!venom) return;
    uint8_t* p = *(uint8_t**)(venom + 0x48);
    if (p) p = *(uint8_t**)(p + 0x80);
    if (p) p = *(uint8_t**)(p + 0x48);
    if (p) p = *(uint8_t**)(p + 0x9E0);
    if (!p) return;
    float max = *(float*)(p + 0x1E0);
    if (max > 0 && max < 100000) *(float*)(venom + 0xE8) = max;
}

// the meter behind Symbiote Surge. full means ready, and it drains while surge is on
void Surge(uint8_t* hero) {
    if (g_surgeReady) VenomBlast(hero);
    if (!g_surgeReady && !g_surgeStay) return;
    uint8_t* surge = Component(hero, "HeroRageModeManager");
    if (!surge) return;
    bool active = surge[0x90] & 1;
    if (active ? !g_surgeStay : !g_surgeReady) return;
    // the size of a full meter sits in the hero's config, upgrades included
    uint8_t* p = *(uint8_t**)(surge + 0x48);
    if (p) p = *(uint8_t**)(p + 0x80);
    if (p) p = *(uint8_t**)(p + 0x48);
    if (p) p = *(uint8_t**)(p + 0x1340);
    if (!p) return;
    float max = *(float*)(p + 0x188);
    if (max > 0 && max < 100000) *(float*)(surge + 0x50) = max;
}

// the focus bar (healing and finishers) lives in this component, with its size right after it
void Focus(uint8_t* hero) {
    if (!g_focus) return;
    uint8_t* c = Component(hero, "HeroSpiderAssaultManager");
    if (!c) return;
    float max = *(float*)(c + 0xEC);
    if (max > 0 && max < 100000) *(float*)(c + 0xE8) = max;
}

void GameSpeed() {
    int speed = g_speed;
    if (speed == g_speedApplied) return;
    g_speedApplied = speed;
    // channel 5 is the one the game's own time scale action uses
    if (speed != kNormalSpeed) SetTimeScale(g_timeSystem, 5, kSpeeds[speed], -1.0f, "trainer", 1);
    else SetTimeScale(g_timeSystem, 5, 1.0f, -1.0f, nullptr, 0);
    Log("game speed %.2f", kSpeeds[speed]);
}

// faster on the ground and in the air, plus extra height on the way up
void Boost(uint8_t* hero) {
    static bool applied = false;
    static float lastY = 0;
    bool on = g_boost && SetActorScale && !g_free && !g_fly;
    if (!on && !applied) return;
    float* p = Position(hero);
    if (!p) return;
    SetActorScale(hero, on ? 1.6f : 1.0f);
    if (on && applied) {
        float up = p[1] - lastY;
        if (up > 0.02f && up < 1.5f) p[1] += up * 0.6f;     // bigger steps are teleports or respawns
    }
    lastY = p[1];
    applied = on;
}

// stops the clock of everyone nearby who can be fought
void Freeze(uint8_t* hero) {
    static std::vector<std::pair<uint8_t*, uint16_t>> frozen;
    static ULONGLONG next = 0;
    if (!SetActorScale) return;
    if (!g_freeze) {
        for (auto& f : frozen)
            if (*(uint16_t*)(f.first + 8) == f.second) SetActorScale(f.first, 1.0f);
        frozen.clear();
        return;
    }
    ULONGLONG now = GetTickCount64();
    float* me = Position(hero);
    if (!me || now < next) return;
    next = now + 200;
    uint8_t* table = *g_actorTable;
    uint32_t count = *g_actorCount;
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t* actor = table + (size_t)i * 0xC0;
        if (actor == hero || !IsEnemy(actor, me)) continue;
        SetActorScale(actor, 0.01f);
        std::pair<uint8_t*, uint16_t> entry{actor, *(uint16_t*)(actor + 8)};
        if (std::find(frozen.begin(), frozen.end(), entry) == frozen.end()) frozen.push_back(entry);
    }
}

void Hud() {
    static bool hidden = false;
    static ULONGLONG next = 0;
    bool want = g_hideHud && SetHudHidden;
    ULONGLONG now = GetTickCount64();
    if (want == hidden && (!want || now < next)) return;
    next = now + 500;                       // new parts of the HUD can show up
    hidden = want;
    SetHudHidden(g_hud, 0xFFFFFFFF, want);
}

// names in the character list, hashed the way the game does it
const uint32_t kPeter = 0x42e14ae8, kMiles = 0xca15752a, kVenom = 0x3634a525;
uint32_t NameHash(const char* s);
enum Ask { ASK_NONE, ASK_SWITCH, ASK_VENOM, ASK_PLAY };

// everyone in the game's character list
struct Character { const char* id; const wchar_t* label; };
const Character kCharacters[] = {
    {"Spider-Man", L"Spider-Man"},
    {"MilesMoralesHero", L"Miles, Spider-Man"},
    {"Venom", L"Venom"},
    {"PeterParker", L"Peter Parker"},
    {"MilesMorales", L"Miles Morales"},
    {"MaryJane", L"Mary Jane"},
    {"Hailey", L"Hailey"},
    {"PeterParker_Young", L"Young Peter"},
    {"PeterParker_Young_Powers", L"Young Peter with powers"},
    {"PeterParker_Young_Powers_2", L"Young Peter with powers 2"},
    {"PeterParker_Young_Combat", L"Young Peter, fighting"},
    {"PeterParkerGadgets", L"Peter with gadgets"},
    {"MaryJane_leather", L"MJ, leather jacket"},
    {"MaryJane_longcoat", L"MJ, long coat"},
    {"MaryJane_pullover", L"MJ, pullover"},
    {"MaryJane_buttonup", L"MJ, button up"},
    {"MaryJane_sweater_yellow", L"MJ, yellow sweater"},
    {"MaryJane_sweater_yellow_wet", L"MJ, wet"},
    {"MaryJane_sweater_yellow_wetmud", L"MJ, wet and muddy"},
    {"MaryJane_leather_wet", L"MJ, wet leather"},
    {"PeterParker_tuxedo", L"Peter, tuxedo"},
    {"PeterParker_flannel", L"Peter, flannel"},
    {"PeterParker_teacher", L"Peter, teacher"},
    {"PeterParker_grey_shirt", L"Peter, grey shirt"},
    {"PeterParker_black_shirt", L"Peter, black shirt"},
    {"PeterParker_hoodie", L"Peter, hoodie"},
    {"PeterParker_corduroy", L"Peter, corduroy"},
    {"PeterParker_green_sweater", L"Peter, green sweater"},
    {"PeterParker_black_sweater", L"Peter, black sweater"},
    {"MilesMorales_LemonShirt", L"Miles, lemon shirt"},
    {"MilesMorales_Corduroy", L"Miles, corduroy"},
    {"MilesMorales_Jacket", L"Miles, jacket"},
    {"Drone", L"Drone"},
};
const int kCharacterCount = (int)(sizeof(kCharacters) / sizeof(kCharacters[0]));
std::atomic<int> g_playAs{0};
std::atomic<int> g_current{-1};                 // place in kCharacters, -1 unknown

// the same call the missions use to change who you play
void Characters(uint8_t* hero) {
    static int before = -1;             // who you were before turning into Venom
    int ask = g_characterAsked.exchange(ASK_NONE);
    uint8_t* mgr = CharacterIndex && SetCharacter ? Component(hero, "HeroCharacterManager") : nullptr;
    if (!mgr) {
        if (ask) menu::Toast("Can't change character right now");
        return;
    }
    int now = *(int*)(mgr + 0x98);
    int peter = CharacterIndex(mgr, kPeter), miles = CharacterIndex(mgr, kMiles), venom = CharacterIndex(mgr, kVenom);
    g_venom = venom >= 0 && now == venom;
    static int seen = -1;
    if (now != seen) {
        seen = now;
        g_current = -1;
        for (int i = 0; i < kCharacterCount; ++i)
            if (CharacterIndex(mgr, NameHash(kCharacters[i].id)) == now) g_current = i;
    }
    if (!ask) return;
    int to;
    if (ask == ASK_PLAY) to = CharacterIndex(mgr, NameHash(kCharacters[g_playAs].id));
    else if (ask == ASK_SWITCH) to = now == peter ? miles : peter;
    else if (now == venom) to = before >= 0 ? before : peter;
    else { to = venom; before = now; }
    Log("character %d to %d (peter %d miles %d venom %d)", now, to, peter, miles, venom);
    if (to < 0) { menu::Toast("That character is not available"); return; }
    SetCharacter(mgr, to, 3, false);
}

// ---- world -----------------------------------------------------------------
// The story switches parts of the city between a handful of states. Missions override
// them for a while and then take the override off again, which is what happens here.

void (*SetWorldState)(void*, const void*, const char*);
void (*ClearWorldState)(void*, const void*);
void* g_objectives;
void (*SetLighting)(void*, int, bool, bool);
int (*CurrentLighting)(void*);

struct Change { uint64_t enumId; const char* state; };
struct Option { const wchar_t* label; Change changes[12]; };

#define NESTS(s) {0xabcd0f9545b6a63f, s}, {0x811ca19a91adb90f, s}, {0xbb3e22d984e5ce80, s}, {0xb009d64fd25800cf, s}, \
    {0xa0fafb03130b6870, s}, {0x9ad8784006431fff, s}, {0xbfa9548beff35c3f, s}, {0x858bd7c8fabb2bb0, s}, \
    {0xaf5a79c72ea03480, s}, {0x9e4f0e126d558d40, s}

const Option kCity[] = {
    {L"Normal", {{0xa2cf091b0685d546, "Normal"}}},
    {L"Symbiote goo", {{0xa2cf091b0685d546, "Goo"}}},
    {L"Light sand", {{0xa2cf091b0685d546, "SandLight"}}},
    {L"Sandstorm", {{0xa2cf091b0685d546, "SandMedium"}}},
    {L"Heavy sand", {{0xa2cf091b0685d546, "SandHeavy"}}},
    {L"Miles captured", {{0xa2cf091b0685d546, "MilesCaptured"}}},
};
const Option kHarlem[] = {
    {L"Goo", {{0xb85b571efdeb4545, "HarlemExtraGoo"}}},
    {L"No goo", {{0xb85b571efdeb4545, "HarlemNoExtraGoo"}}},
};
const Option kNests[] = {
    {L"Grown", {NESTS("kActive"), {0x8365fb333b9bb8fe, "Symbiotized"}}},
    {L"Gone", {NESTS("kInactive"), {0x8365fb333b9bb8fe, "UnSymbiotized"}}},
};
const Option kSandman[] = {
    {L"Wrecked", {{0xbe76b19398e08569, "sandmandamage"}, {0x9ff3a467dd3be6c7, "k39_wraith_intro_sand_yes"}}},
    {L"Cleaned up", {{0xbe76b19398e08569, "construction"}, {0x9ff3a467dd3be6c7, "k39_wraith_intro_sand_no"}}},
};
const Option kConey[] = {
    {L"Before", {{0xa308a93b6aca745f, "PreConeyMission"}}},
    {L"After", {{0xa308a93b6aca745f, "PostConeyMission"}}},
};
const Option kDamage[] = {
    {L"Wrecked", {{0xaf70e79a32ff817d, "CrashedBoat"}, {0xaa511186dd22bd16, "Destroyed"}, {0xb21dfeab0f8dbbfd, "Damaged"},
                  {0x81c359a378bdbfe1, "Damaged"}, {0x9fe1ffdbaf17615f, "kDestroyed"}}},
    {L"Fixed", {{0xaf70e79a32ff817d, "Pristine"}, {0xaa511186dd22bd16, "Pristine"}, {0xb21dfeab0f8dbbfd, "Pristine"},
                {0x81c359a378bdbfe1, "Pristine"}, {0x9fe1ffdbaf17615f, "kPristine"}}},
};

struct Part { const Option* options; int count; };
#define PART(a) {a, (int)(sizeof(a) / sizeof(a[0]))}
const Part kParts[] = {PART(kCity), PART(kHarlem), PART(kNests), PART(kSandman), PART(kConey), PART(kDamage)};
const int kPartCount = game::WORLD_TIME, kLightings = 8;

std::atomic<int> g_worldWanted[kPartCount + 1];     // 0 is the game's own, then the options in order
int g_worldApplied[kPartCount + 1];
std::atomic<bool> g_worldReset{false};

// names are hashed the way the game does it
uint32_t NameHash(const char* s) {
    uint32_t c = 0xEDB88320;
    for (; *s; ++s) {
        c ^= (uint8_t)*s;
        for (int i = 0; i < 8; ++i) c = c & 1 ? (c >> 1) ^ 0xEDB88320 : c >> 1;
    }
    return c;
}

struct StateRef { uint64_t enumId; uint32_t value, pad; };

void Apply(const Option& option, bool on) {
    for (const Change& change : option.changes) {
        if (!change.enumId) break;
        StateRef ref{change.enumId, NameHash(change.state), 0};
        if (on) SetWorldState(g_objectives, &ref, change.state);
        else ClearWorldState(g_objectives, &ref);
    }
}

void World() {
    static int ownLighting = -1;
    bool reset = g_worldReset.exchange(false);
    for (int part = 0; part < kPartCount && SetWorldState && ClearWorldState; ++part) {
        int want = g_worldWanted[part], had = g_worldApplied[part];
        // a reset also clears what was set before the game was restarted
        if (reset) for (int i = 0; i < kParts[part].count; ++i) Apply(kParts[part].options[i], false);
        if (want == had && !reset) continue;
        if (want) Apply(kParts[part].options[want - 1], true);
        else if (had && !reset) Apply(kParts[part].options[had - 1], false);
        g_worldApplied[part] = want;
        Log("world part %d to %d", part, want);
    }
    int want = g_worldWanted[kPartCount], had = g_worldApplied[kPartCount];
    if (!SetLighting || !CurrentLighting || want == had) return;
    if (ownLighting < 0) ownLighting = CurrentLighting(nullptr);
    int to = want ? want - 1 : ownLighting;
    Log("lighting %d to %d", CurrentLighting(nullptr), to);
    SetLighting(nullptr, to, true, false);
    g_worldApplied[kPartCount] = want;
    if (!want) ownLighting = -1;
}

// what a tester wants to read off the screen
void Info(uint8_t* hero) {
    static ULONGLONG next = 0, then = 0;
    static float last[3];
    ULONGLONG now = GetTickCount64();
    float* me = Position(hero);
    if (!g_info || !me || now < next) return;
    next = now + 250;
    float x = me[0] - last[0], y = me[1] - last[1], z = me[2] - last[2];
    float speed = then && now - then < 1000 ? sqrtf(x * x + y * y + z * z) * 1000.0f / (float)(now - then) : 0;
    memcpy(last, me, 12);
    then = now;
    int enemies = 0;
    uint8_t* table = *g_actorTable;
    uint32_t count = *g_actorCount;
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t* actor = table + (size_t)i * 0xC0;
        if (actor != hero && IsEnemy(actor, me)) ++enemies;
    }
    int who = g_current;
    wchar_t text[200];
    swprintf_s(text, L"%s\nPosition  %.0f  %.0f  %.0f\nSpeed  %.0f m/s\nEnemies within 60 m  %d",
               who < 0 ? L"Unknown character" : kCharacters[who].label, me[0], me[1], me[2], speed, enemies);
    std::lock_guard<std::mutex> g(g_lock);
    g_infoText = text;
}

// ---- spawning ----------------------------------------------------------------
// The same steps the traffic system takes to put a new vehicle in the city, used on the
// templates of whoever has been near you.

void* g_assets;
uint8_t* (*FindAsset)(void*, uint64_t);
void (*DescribeAsset)(uint8_t*, void*);
void* g_world;
void (*CreateActor)(void*, uint32_t*, void*);
uint8_t* (*ResolveHandle)(uint32_t*);
uint32_t (*Random32)();
void (*SetActorId)(uint8_t*, uint64_t);
void (*LoadActor)(uint8_t*);
void (*ActivateActor)(uint8_t*);
void (*DestroyActor)(uint8_t*);

std::vector<game::Person> g_people;             // guarded by g_lock
std::atomic<bool> g_scanPeople{false}, g_removeSpawned{false};
std::atomic<uint64_t> g_spawnWanted{0};

bool CanSpawn() { return DestroyActor != nullptr; }

// "characters\enemy\enm_symbiote_rusher\x.model" becomes "Symbiote rusher"
bool PersonName(const uint8_t* asset, wchar_t* out, int size) {
    __try {
        const char* path = *(const char* const*)(asset + 0x38);
        if (!path) return false;
        const char* start = path;
        const char* end = nullptr;
        for (const char* p = path; *p; ++p) {
            if (p - path > 250) return false;
            if (*p == '\\' || *p == '/') { start = p + 1; end = nullptr; }
            if (*p == '.') end = p;
        }
        if (!end) end = start + strlen(start);
        if (!strncmp(start, "enm_", 4) || !strncmp(start, "civ_", 4) || !strncmp(start, "amb_", 4)) start += 4;
        int n = 0;
        for (const char* p = start; p < end && n < size - 1; ++p) out[n++] = *p == '_' ? L' ' : (wchar_t)(uint8_t)*p;
        out[n] = 0;
        if (n) out[0] = towupper(out[0]);
        return n > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return false;
}

bool IsPerson(uint8_t* actor, bool& enemy) {
    __try {
        if (!*(uint8_t**)actor || !*(uint8_t**)(actor + 0x30) || *(uint16_t*)(actor + 0x70) > 600) return false;
        bool person = false, hero = false, foe = false;
        EachComponent(actor, [&](uint8_t* info, uint8_t*) {
            const char* n = ComponentName(info);
            if (!n) return;
            size_t len = strlen(n);
            if ((len > 3 && !strcmp(n + len - 3, "Bot")) || !strcmp(n, "SimpleCritter")) person = true;
            if (!strcmp(n, "BotHealth")) foe = true;
            if (!strcmp(n, "HeroLocal")) hero = true;
        });
        enemy = foe;
        return person && !hero;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return false;
}

// adds whoever is around to the list, which keeps everyone seen since the game started
void CollectPeople() {
    uint8_t* table = *g_actorTable;
    uint32_t count = *g_actorCount;
    std::lock_guard<std::mutex> g(g_lock);
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t* actor = table + (size_t)i * 0xC0;
        bool enemy = false;
        if (!IsPerson(actor, enemy)) continue;
        uint8_t* asset = *(uint8_t**)(actor + 0x30);
        uint64_t id = *(uint64_t*)(asset + 8);
        bool known = false;
        for (auto& p : g_people)
            if (p.id == id) { known = true; p.enemy = p.enemy || enemy; }
        wchar_t name[64];
        if (!known && PersonName(asset, name, 64)) g_people.push_back({id, name, enemy});
    }
    std::stable_sort(g_people.begin(), g_people.end(), [](const game::Person& a, const game::Person& b) {
        return a.enemy != b.enemy ? a.enemy : a.name < b.name;
    });
}

uint8_t* Create(uint64_t id, const float* at) {
    __try {
        uint8_t* asset = FindAsset(g_assets, id);
        if (!asset || *(uint64_t*)(asset + 8) != id) return nullptr;      // not in memory any more
        uint64_t desc[5] = {};
        DescribeAsset(asset, desc);
        uint32_t handle = 0;
        CreateActor(g_world, &handle, desc);
        uint8_t* actor = ResolveHandle(&handle);
        if (!actor) return nullptr;
        *(uint32_t*)(actor + 0x10) &= ~8u;
        uint64_t low = Random32(), high = Random32();
        SetActorId(actor, high << 32 | low);
        LoadActor(actor);
        float* p = Position(actor);
        if (!p) { DestroyActor(actor); return nullptr; }
        memcpy(p, at, 12);
        ActivateActor(actor);
        return actor;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("spawn failed with %08x", GetExceptionCode());
    }
    return nullptr;
}

void Spawns(uint8_t* hero) {
    static std::vector<std::pair<uint8_t*, uint16_t>> made;
    if (g_scanPeople.exchange(false)) CollectPeople();
    if (g_removeSpawned.exchange(false)) {
        int gone = 0;
        for (auto& m : made)
            if (*(uint16_t*)(m.first + 8) == m.second) { DestroyActor(m.first); ++gone; }
        made.clear();
        menu::Toast(gone ? "Removed " + std::to_string(gone) : std::string("Nothing of yours is left"));
    }
    uint64_t id = g_spawnWanted.exchange(0);
    float* me = Position(hero);
    if (!id || !CanSpawn() || !me) return;
    // a few steps ahead of where the hero faces
    const float* forward = (const float*)(*(uint8_t**)hero + 0x20);
    float x = forward[0], z = forward[2], length = sqrtf(x * x + z * z);
    if (!(length > 0.1f)) { x = 1; z = 0; length = 1; }
    float away = 5.0f + (float)(made.size() % 4);
    float at[3] = {me[0] + x / length * away, me[1] + 0.5f, me[2] + z / length * away};
    Log("spawning %llx at %.0f %.0f %.0f", (unsigned long long)id, at[0], at[1], at[2]);
    uint8_t* actor = Create(id, at);
    Log("spawned %p", (void*)actor);
    if (!actor) { menu::Toast("Couldn't spawn that here. Find one nearby first"); return; }
    made.push_back({actor, *(uint16_t*)(actor + 8)});
}

void Spots(uint8_t* hero) {
    float* p = Position(hero);
    if (!p) return;
    if (g_saveSpot.exchange(false)) {
        memcpy(g_spot, p, 12);
        g_haveSpot = true;
        Log("saved spot %.0f %.0f %.0f", p[0], p[1], p[2]);
        menu::Toast("Spot saved");
    }
    if (g_goSpot.exchange(false)) {
        if (!g_haveSpot) { menu::Toast("Save a spot first"); return; }
        Jump(hero, g_spot, 1.0f);
        menu::Toast("Back at your spot");
    }
}

// id of the model an actor is drawn with, 0 when it has none
uint64_t ModelOf(uint8_t* actor) {
    __try {
        uint8_t* transform = *(uint8_t**)actor;
        uint8_t* asset = transform ? *(uint8_t**)(transform + 0x80) : nullptr;
        return asset ? *(uint64_t*)(asset + 8) : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// only people: animated, and either an enemy or someone who talks
bool ReadPerson(uint8_t* actor, const float* me, Model& m) {
    __try {
        if (!*(uint8_t**)actor || *(uint16_t*)(actor + 0x70) > 600) return false;
        float* p = Position(actor);
        if (!p) return false;
        float x = p[0] - me[0], y = p[1] - me[1], z = p[2] - me[2];
        float d = x * x + y * y + z * z;
        if (!(d < 30.0f * 30.0f)) return false;
        bool animated = false, enemy = false, talks = false;
        EachComponent(actor, [&](uint8_t* info, uint8_t*) {
            const char* n = ComponentName(info);
            if (!n) return;
            if (!strcmp(n, "AnimControllerComponent")) animated = true;
            if (!strcmp(n, "BotHealth")) enemy = true;
            if (!strcmp(n, "Dialog")) talks = true;
        });
        if (!animated || !(enemy || talks)) return false;
        m = {ModelOf(actor), (int)sqrtf(d), enemy};
        return m.id != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void Models(uint8_t* hero) {
    if (!SwapModel) return;
    float* me = Position(hero);
    if (g_scanModels.exchange(false) && me) {
        uint64_t mine = ModelOf(hero);
        vector<Model> found;
        uint8_t* table = *g_actorTable;
        uint32_t count = *g_actorCount;
        for (uint32_t i = 0; i < count; ++i) {
            uint8_t* actor = table + (size_t)i * 0xC0;
            Model m;
            if (actor == hero || !ReadPerson(actor, me, m) || m.id == mine) continue;
            bool seen = false;
            for (auto& f : found)
                if (f.id == m.id) { seen = true; if (m.metres < f.metres) f.metres = m.metres; }
            if (!seen) found.push_back(m);
        }
        std::sort(found.begin(), found.end(), [](const Model& a, const Model& b) { return a.metres < b.metres; });
        if (found.size() > 11) found.resize(11);
        Log("models nearby: %zu", found.size());
        std::lock_guard<std::mutex> g(g_lock);
        g_models.swap(found);
    }
    if (g_modelAsked.exchange(false)) {
        // swapping several times in a row has crashed the game
        static ULONGLONG ready = 0;
        ULONGLONG now = GetTickCount64();
        if (now < ready) { menu::Toast("Wait a few seconds before swapping again"); return; }
        uint64_t id = g_modelWanted;
        if (!id) id = g_ownModel;
        if (!id) { menu::Toast("You already have your own look"); return; }
        if (!g_ownModel) g_ownModel = ModelOf(hero);
        if (id == ModelOf(hero)) return;
        ready = now + 4000;
        Log("model swap %016llx -> %016llx", ModelOf(hero), id);
        bool ok = SwapModel(hero, id);
        Log("model swap %s", ok ? "done" : "refused");
        menu::Toast(ok ? "Look changed" : "That model is gone. Changing suit fixes your look");
    }
}

void TickBody() {
    uint32_t handle = 0;
    uint8_t* hero = HeroActor(&handle);
    g_hasHero = hero != nullptr;
    if (!hero) return;

    if (handle != g_heroHandle) {           // spawn, reload or Peter/Miles switch
        g_heroHandle = handle;
        g_godApplied = g_websApplied = false;
        g_stealthApplied = false;
        g_flying = false;
        g_ownModel = 0;
        g_free = g_freeApplied = false;     // the new hero is visible anyway
        Log("hero %08x", handle);
    }
    bool god = g_god || g_free;             // a hidden hero still gets shot at
    if (god != g_godApplied) {
        ApplyGod(hero, god);
        g_godApplied = god;
        Log("godmode %d", (int)g_godApplied);
    }
    bool ammo = g_webs || g_gadgets;
    if (ammo != g_websApplied) {
        ApplyWebs(handle, ammo);
        g_websApplied = ammo;
        Log("infinite webs %d", (int)g_websApplied);
    }
    if (god) {
        if (uint8_t* health = Component(hero, "HeroHealth")) {
            float max = *(float*)(health + 0xA0);
            float& now = *(float*)(health + 0xD0);
            if (now > 0 && now < max && max < 100000) now = max;
        }
    }
    int tp = g_teleport.exchange(0);
    if (tp) Teleport(hero, tp);
    CheckJump(hero);
    Spots(hero);
    FreeCamera(hero);
    DoFly(hero);
    OneHitKills(hero);
    GameSpeed();
    Boost(hero);
    Freeze(hero);
    Hud();
    Characters(hero);
    World();
    Info(hero);
    Spawns(hero);
    Cooldowns(hero);
    GadgetAmmo(handle);
    Camouflage(hero);
    MaxCombo(hero);
    Surge(hero);
    Focus(hero);
    Models(hero);
    Inventory(hero);
}
}  // namespace

namespace game {
bool Init() {
    HMODULE exe = GetModuleHandleW(nullptr);
    auto* dos = (IMAGE_DOS_HEADER*)exe;
    auto* nt = (IMAGE_NT_HEADERS64*)((uint8_t*)exe + dos->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt);
    g_text = (uint8_t*)exe + sec->VirtualAddress;
    g_textSize = sec->Misc.VirtualSize;

    uint8_t* getActor = Find("44 8B 01 41 8B D0 C1 EA 14 81 E2 FF 07 00 00 74 2D 41 81 E0 FF FF 0F 00");
    uint8_t* heroStore = Find("48 89 05 ?? ?? ?? ?? 89 35 ?? ?? ?? ?? 48 89 35 ?? ?? ?? ??");
    uint8_t* ammo = Find("48 89 5C 24 10 48 89 74 24 18 57 48 83 EC 50 8B F2 48 C7 44 24 78 00 00 00 00");
    uint8_t* invuln = Find("48 89 5C 24 18 55 56 57 41 54 41 55 41 56 41 57 48 81 EC A0 00 00 00 8B DA");
    uint8_t* addInv = Find("48 89 5C 24 10 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 F0 48 81 EC 10 01 00 00 C5 F8 29 B4 24 00 01 00 00 48 8B F1");
    uint8_t* timeClear = Find("48 83 EC 38 E8 ?? ?? ?? ?? C5 FA 10 1D ?? ?? ?? ?? C5 FA 10 15 ?? ?? ?? ?? 33 C0 48 8D 0D ?? ?? ?? ?? 89 44 24 28 48 89 44 24 20 8D 50 05 E8");
    if (timeClear) {
        g_timeSystem = Rel(timeClear + 0x1B, 7);
        SetTimeScale = (TimeScaleFn)CallAt(timeClear + 0x2E);
    }
    if (!SetTimeScale) return false;
    // optional, the rest works without it
    SwapModel = (SwapModelFn)Find("40 55 57 48 81 EC B8 01 00 00 48 8B F9 48 85 C9");
    Log("model swap sig %p", (void*)SwapModel);
    uint8_t* fade = Find("BA FF FF FF FF 88 87 AC 00 00 00 48 8B CF E8", true);
    if (fade) RefreshAlpha = (ObjectFn)CallAt(fade + 14);
    Log("fade sig %p", (void*)RefreshAlpha);
    RefillAbilities = (RefillFn)Find("48 89 6C 24 18 56 48 83 EC 50 C5 F8 29 7C 24 30 41 0F B6 F0 C5 C0 57 FF");
    Log("refill sig %p", (void*)RefillAbilities);
    uint8_t* give = Find("8B 44 24 68 44 8B CF C5 FA 10 44 24 60 4C 8B 44 24 78 B9 01 00 00 00 48 8B 15");
    if (give) g_giveAmmoMessage = (void**)Rel(give + 23, 7);
    Log("gadget ammo sig %p", (void*)give);
    SetActorScale = (void (*)(uint8_t*, float))Find("C5 FA 10 81 94 00 00 00 C5 FA 5C D1 C5 E8 54 15 ?? ?? ?? ?? C5 F8 2F 15 ?? ?? ?? ?? 4C 8B C1 76 33");
    SetHudHidden = (void (*)(void*, uint32_t, bool))Find("48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 20 BB 01 00 00 00 41 0F B6 F0 8B EA 4C 8B F1 8D 7B 1D");
    uint8_t* hud = Find("8B 53 64 48 8D 0D ?? ?? ?? ?? 41 B0 01 E8");
    if (hud) g_hud = Rel(hud + 3, 7);
    else SetHudHidden = nullptr;
    CharacterIndex = (int (*)(void*, uint32_t))Find("40 53 48 83 EC 20 44 0F B7 81 88 00 00 00 8B C2 48 8B 91 80 00 00 00 48 8B D9 8B C8 E8 ?? ?? ?? ?? 48 85 C0 78 22 0F B7");
    SetCharacter = (void (*)(void*, int, int, bool))Find("85 D2 0F 88 ?? ?? ?? ?? 48 89 74 24 20 57 41 56 41 57 48 83 EC 30 45 0F B6 F9");
    Log("extras sigs %p %p %p %p %p", (void*)SetActorScale, (void*)SetHudHidden, g_hud, (void*)CharacterIndex, (void*)SetCharacter);
    uint8_t* worldSet = Find("C6 81 F0 00 00 00 01 48 89 5C 24 50 48 8B 99 BC 00 00 00");
    if (worldSet) {
        g_objectives = Rel(worldSet + 0x3B, 7);
        SetWorldState = (void (*)(void*, const void*, const char*))CallAt(worldSet + 0x42);
    }
    ClearWorldState = (void (*)(void*, const void*))Find("40 53 48 83 EC 30 48 8B 02 48 8B D9 44 0F B7 81 88 07 00 00");
    SetLighting = (void (*)(void*, int, bool, bool))Find("48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 41 0F B6 D9 41 0F B6 F8 8B F2 E8");
    CurrentLighting = (int (*)(void*))Find("48 83 EC 28 E8 ?? ?? ?? ?? 0F BE 80 50 63 00 00");
    Log("world sigs %p %p %p %p %p", (void*)SetWorldState, (void*)ClearWorldState, g_objectives, (void*)SetLighting, (void*)CurrentLighting);
    uint8_t* traffic = Find("40 57 48 83 EC 50 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 85 C0 0F 84 ?? ?? ?? ?? 48 8D 54 24 20 48 8B C8 E8");
    if (traffic && traffic[0x39] == 0xE8 && traffic[0x43] == 0xE8 && traffic[0x5D] == 0xE8 && traffic[0x75] == 0xE8 &&
        traffic[0x7D] == 0xE8 && traffic[0xD3] == 0xE8 && traffic[0xEC] == 0xE8) {
        g_assets = Rel(traffic + 0x06, 7);
        FindAsset = (uint8_t* (*)(void*, uint64_t))CallAt(traffic + 0x0D);
        DescribeAsset = (void (*)(uint8_t*, void*))CallAt(traffic + 0x23);
        g_world = Rel(traffic + 0x32, 7);
        CreateActor = (void (*)(void*, uint32_t*, void*))CallAt(traffic + 0x39);
        ResolveHandle = (uint8_t* (*)(uint32_t*))CallAt(traffic + 0x43);
        Random32 = (uint32_t (*)())CallAt(traffic + 0x5D);
        SetActorId = (void (*)(uint8_t*, uint64_t))CallAt(traffic + 0x75);
        LoadActor = (void (*)(uint8_t*))CallAt(traffic + 0x7D);
        DestroyActor = (void (*)(uint8_t*))CallAt(traffic + 0xD3);
        ActivateActor = (void (*)(uint8_t*))CallAt(traffic + 0xEC);
    }
    Log("spawn sig %p", (void*)traffic);
    Log("sigs %p %p %p %p %p", getActor, heroStore, ammo, invuln, addInv);
    if (!getActor || !heroStore || !ammo || !invuln || !addInv) return false;

    GetActor = (GetActorFn)getActor;
    g_actorTable = (uint8_t**)Rel(getActor + 0x20, 7);
    g_actorCount = (uint32_t*)Rel(getActor + 0x27, 7);
    g_heroSystem = Rel(heroStore, 7);
    g_ammoMessage = (void**)Rel(ammo + 0x97, 7);
    SendGameMessage = (SendMessageFn)CallAt(ammo + 0xBE);
    g_invulnVtable = Rel(invuln + 0x5B, 7);
    g_invulnType = Rel(invuln + 0x8C, 7);
    ResetComponent = (ResetComponentFn)CallAt(invuln + 0xBE);
    PriusCtor = (ObjectFn)CallAt(invuln + 0xC8);
    PriusInit = (ObjectFn)CallAt(invuln + 0xE0);
    AddComponent = (AddComponentFn)CallAt(invuln + 0x167);
    PriusDtorA = (ObjectFn)CallAt(invuln + 0x177);
    PriusDtorB = (ObjectFn)CallAt(invuln + 0x181);
    ResultDtor = (ObjectFn)CallAt(addInv + 0x610);
    bool ok = SendGameMessage && ResetComponent && PriusCtor && PriusInit && AddComponent &&
              PriusDtorA && PriusDtorB && ResultDtor;
    Log("resolve %s", ok ? "ok" : "failed");
    return ok;
}

void* FrameFunction() {
    return Find("48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 41 54 41 55 41 56 41 57 48 81 EC 80 00 00 00 44 0F B6 E2");
}

void Tick() {
    g_lastTick = GetTickCount64();
    __try { TickBody(); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        static int n = 0;
        if (n++ < 10) Log("exception %08x in tick", GetExceptionCode());
    }
}

bool HasHero() { return g_hasHero; }
bool Ticking() { return GetTickCount64() - g_lastTick < 2000; }
void SetGodmode(bool on) { g_god = on; }
void SetInfiniteWebs(bool on) { g_webs = on; }
bool Godmode() { return g_god; }
bool InfiniteWebs() { return g_webs; }
void TeleportToWaypoint() { g_teleport = 1; }
void TeleportToObjective() { g_teleport = 2; }
void SetFly(bool on) { g_fly = on; }
void SetOneHit(bool on) { g_ohk = on; }
void ChangeSpeed(int step) {
    int speed = g_speed + step;
    if (speed >= kSpeedCount) speed = step > 0 && g_speed == kSpeedCount - 1 ? 0 : kSpeedCount - 1;
    g_speed = speed < 0 ? 0 : speed;
}
void ResetSpeed() { g_speed = kNormalSpeed; }
float Speed() { return kSpeeds[g_speed]; }
void SetSuperSpeed(bool on) { g_boost = on && SetActorScale; }
bool SuperSpeed() { return g_boost; }
void SetFreeze(bool on) { g_freeze = on && SetActorScale; }
bool Frozen() { return g_freeze; }
void SetHudOff(bool on) { g_hideHud = on && SetHudHidden; }
bool HudOff() { return g_hideHud; }
void SwitchCharacter() { g_characterAsked = ASK_SWITCH; }
void ToggleVenom() { g_characterAsked = ASK_VENOM; }
bool Venom() { return g_venom; }
int CharacterCount() { return kCharacterCount; }
const wchar_t* CharacterName(int i) { return kCharacters[i].label; }
int CurrentCharacter() { return g_current; }
void PlayAs(int i) {
    g_playAs = i;
    g_characterAsked = ASK_PLAY;
}
void SetInfo(bool on) { g_info = on; }
bool Info() { return g_info; }
std::wstring InfoText() {
    std::lock_guard<std::mutex> g(g_lock);
    return g_infoText;
}
void WeakenNearby() { g_weaken = true; }
void ScanPeople() { g_scanPeople = true; }
std::vector<Person> People() {
    std::lock_guard<std::mutex> g(g_lock);
    return g_people;
}
void Spawn(uint64_t id) { g_spawnWanted = id; }
void RemoveSpawned() { g_removeSpawned = CanSpawn(); }
int WorldChoice(int part) { return g_worldWanted[part]; }
void ChangeWorld(int part, int step) {
    int count = (part == WORLD_TIME ? kLightings : kParts[part].count) + 1;
    g_worldWanted[part] = (g_worldWanted[part] + count + step) % count;
}
const wchar_t* WorldLabel(int part) {
    int choice = g_worldWanted[part];
    if (!choice) return L"Game";
    if (part != WORLD_TIME) return kParts[part].options[choice - 1].label;
    static const wchar_t* const times[kLightings] = {L"1", L"2", L"3", L"4", L"5", L"6", L"7", L"8"};
    return times[choice - 1];
}
void ClearWorld() {
    for (auto& w : g_worldWanted) w = 0;
}
void ResetWorld() {
    for (auto& w : g_worldWanted) w = 0;
    g_worldReset = true;
}
bool Fly() { return g_fly; }
void SetNoCooldowns(bool on) { g_noCool = on && RefillAbilities; }
bool NoCooldowns() { return g_noCool; }
void SetGadgetAmmo(bool on) { g_gadgets = on; }
bool GadgetAmmo() { return g_gadgets; }
void SetMaxCombo(bool on) { g_combo = on; }
bool MaxCombo() { return g_combo; }
void SetCamoStays(bool on) { g_camoStay = on; }
bool CamoStays() { return g_camoStay; }
void SetCamoReady(bool on) { g_camoReady = on; }
bool CamoReady() { return g_camoReady; }
void SetStealth(bool on) { g_stealth = on; }
bool Stealth() { return g_stealth; }
void SetSurgeReady(bool on) { g_surgeReady = on; }
bool SurgeReady() { return g_surgeReady; }
void SetSurgeStays(bool on) { g_surgeStay = on; }
bool SurgeStays() { return g_surgeStay; }
void SetInfiniteFocus(bool on) { g_focus = on; }
bool InfiniteFocus() { return g_focus; }
void SetFreecam(bool on) { g_free = on && RefreshAlpha; }
bool Freecam() { return g_free; }
bool OneHit() { return g_ohk; }
void ScanModels() { g_scanModels = true; }
std::vector<Model> NearbyModels() {
    std::lock_guard<std::mutex> g(g_lock);
    return g_models;
}
void UseModel(uint64_t id) {
    g_modelWanted = id;
    g_modelAsked = true;
}
void SaveSpot() { g_saveSpot = true; }
void GoToSpot() { g_goSpot = true; }

void Unlock(const std::vector<uint64_t>& items) {
    std::lock_guard<std::mutex> g(g_lock);
    g_unlockQueue.insert(g_unlockQueue.end(), items.begin(), items.end());
}
void Give(uint64_t item, int count, const char* name) {
    std::lock_guard<std::mutex> g(g_lock);
    g_gifts.push_back({item, count, name});
}
void Remove(const std::vector<uint64_t>& items) {
    std::lock_guard<std::mutex> g(g_lock);
    g_removeQueue.insert(g_removeQueue.end(), items.begin(), items.end());
}
bool Owns(uint64_t item) {
    std::lock_guard<std::mutex> g(g_lock);
    return g_owned.count(item) != 0;
}
void Watch(const std::vector<uint64_t>& items) {
    std::lock_guard<std::mutex> g(g_lock);
    g_watch.insert(items.begin(), items.end());
}
}  // namespace game
