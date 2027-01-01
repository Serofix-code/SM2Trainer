#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>
#include <atomic>
#include <mutex>

void Log(const char* fmt, ...);

// Buttons use the PlayStation bit layout. Xbox pads get converted to it.
enum Pad : uint32_t {
    PAD_L3 = 0x2, PAD_R3 = 0x4, PAD_UP = 0x10, PAD_RIGHT = 0x20, PAD_DOWN = 0x40, PAD_LEFT = 0x80,
    PAD_L1 = 0x400, PAD_R1 = 0x800, PAD_CIRCLE = 0x2000, PAD_CROSS = 0x4000,
};

struct Model {                         // the look of a character standing nearby
    uint64_t id;
    int metres;
    bool enemy;
};

namespace game {
    bool Init();
    void* FrameFunction();
    void Tick();                       // game main thread only
    bool Ticking();
    bool HasHero();
    void SetGodmode(bool on);
    void SetInfiniteWebs(bool on);
    bool Godmode();
    bool InfiniteWebs();
    void TeleportToWaypoint();
    void TeleportToObjective();
    void SetFly(bool on);
    void SetOneHit(bool on);
    void ChangeSpeed(int step);        // whole game, wraps round at the top
    void ResetSpeed();
    float Speed();
    void SetSuperSpeed(bool on);
    bool SuperSpeed();
    void SetFreeze(bool on);           // enemies stand still
    bool Frozen();
    void SetHudOff(bool on);
    bool HudOff();
    void SwitchCharacter();            // Peter and Miles
    void ToggleVenom();                // play as Venom, again to go back
    bool Venom();
    int CharacterCount();
    const wchar_t* CharacterName(int i);
    int CurrentCharacter();            // -1 when it isn't in the list
    void PlayAs(int i);
    void SetInfo(bool on);             // position and such on screen
    bool Info();
    std::wstring InfoText();
    void WeakenNearby();               // one hit from going down
    struct Person { uint64_t id; std::wstring name; bool enemy; };
    void ScanPeople();
    std::vector<Person> People();      // who can be spawned
    void Spawn(uint64_t id);
    void RemoveSpawned();
    const int WORLD_TIME = 6;          // parts before this one are places, this one is the sky
    void ChangeWorld(int part, int step);
    int WorldChoice(int part);         // 0 is left to the game
    const wchar_t* WorldLabel(int part);
    void ResetWorld();                 // also drops what an earlier session set
    void ClearWorld();                 // only what this session set
    bool Fly();
    void SetNoCooldowns(bool on);
    bool NoCooldowns();
    void SetGadgetAmmo(bool on);
    bool GadgetAmmo();
    void SetMaxCombo(bool on);         // bumps a running combo to 999
    bool MaxCombo();
    void SetCamoStays(bool on);
    bool CamoStays();
    void SetCamoReady(bool on);
    bool CamoReady();
    void SetStealth(bool on);          // camouflage forced on
    bool Stealth();
    void SetSurgeReady(bool on);       // surge meter kept full
    bool SurgeReady();
    void SetSurgeStays(bool on);       // surge doesn't run out once it's on
    bool SurgeStays();
    void SetInfiniteFocus(bool on);    // focus bar kept full
    bool InfiniteFocus();
    void SetFreecam(bool on);          // hero hidden, camera flies, back afterwards
    bool Freecam();
    bool OneHit();
    void ScanModels();                 // refreshes NearbyModels in Tick
    std::vector<Model> NearbyModels();
    void UseModel(uint64_t id);        // 0 puts your own look back
    void SaveSpot();
    void GoToSpot();
    void Unlock(const std::vector<uint64_t>& items);
    void Give(uint64_t item, int count, const char* name);
    void Remove(const std::vector<uint64_t>& items);
    bool Owns(uint64_t item);          // cached, refreshed in Tick
    void Watch(const std::vector<uint64_t>& items);
}

struct Suit {
    std::string name;                  // shown in the menu
    std::string icon;                  // texture path inside the game archives
    std::vector<uint64_t> items;       // inventory item ids (suit plus its styles)
    bool miles = false;                // otherwise it is Peter's
};

namespace assets {
    void LoadAsync();
    bool Ready();
    uint64_t ItemId(const char* path);
    bool Failed();
    const std::vector<Suit>& Suits();
    const std::vector<uint64_t>& Moves();   // skills and gadgets
    // BGRA pixels of the suit icon, empty when it can't be read
    bool Icon(const std::string& path, std::vector<uint32_t>& pixels, int& w, int& h);
}

namespace input {
    bool Init();                       // hooks
    void Shutdown();
    uint32_t Buttons();                // real controller state, even while blocked
    void Block(bool on);
}

namespace menu {
    void Start(HMODULE self);
    void Stop();
    void Toast(const std::string& text);
    bool IsOpen();
}

void RequestUnload();
