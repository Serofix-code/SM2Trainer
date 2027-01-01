// The menu is its own transparent window on top of the game, so it does not
// touch the renderer (works with DLSS, frame generation and so on).
#include "common.h"
#include <objidl.h>
#include <gdiplus.h>
#include <cmath>
#include <thread>
#include <memory>

using namespace Gdiplus;

namespace {
enum Key { K_NONE, K_TOGGLE, K_UP, K_DOWN, K_LEFT, K_RIGHT, K_OK, K_BACK };

HMODULE g_self;
HWND g_game, g_window;
bool g_open = false;
int g_page = 0;            // 0 main, 1 suits, 2 resources, 3 models, 4 powers, 5 extras, 6 world, 7 characters, 8 dev tools, 9 achievements
int g_row[10] = {};

enum Id { GOD, WEBS, ONEHIT, EXTRAS, FLY, FREE, TP_WAY, TP_GOAL, SAVE, GOTO, SUITS, RESOURCES, MODELS, POWERS, WORLD, CHARACTERS, DEV };
struct Entry { Id id; const wchar_t* label; const wchar_t* section; };
const Entry kMain[] = {
    {GOD, L"Godmode", L"CHEATS"},
    {WEBS, L"Infinite webs", nullptr},
    {ONEHIT, L"One hit kills", nullptr},
    {POWERS, L"Powers and stealth", nullptr},
    {EXTRAS, L"Speed, freeze and HUD", nullptr},
    {FLY, L"Fly mode / noclip", L"MOVEMENT"},
    {FREE, L"Freecam", nullptr},
    {TP_WAY, L"Teleport to waypoint", nullptr},
    {TP_GOAL, L"Teleport to objective", nullptr},
    {SUITS, L"Suits", L"UNLOCKS"},
    {RESOURCES, L"Resources", nullptr},
    {CHARACTERS, L"Play as", L"LOOKS AND WORLD"},
    {MODELS, L"Model changer", nullptr},
    {WORLD, L"World", nullptr},
    {DEV, L"Dev tools", nullptr},
};
const int kMainRows = (int)(sizeof(kMain) / sizeof(kMain[0]));

struct Power { const wchar_t* label; bool (*on)(); void (*set)(bool); };
const Power kPowers[] = {
    {L"Infinite focus", game::InfiniteFocus, game::SetInfiniteFocus},
    {L"Special always ready", game::SurgeReady, game::SetSurgeReady},
    {L"Special never runs out", game::SurgeStays, game::SetSurgeStays},
    {L"No ability cooldowns", game::NoCooldowns, game::SetNoCooldowns},
    {L"Infinite gadget ammo", game::GadgetAmmo, game::SetGadgetAmmo},
    {L"Max combo", game::MaxCombo, game::SetMaxCombo},
    {L"Endless camouflage", game::CamoStays, game::SetCamoStays},
    {L"No camouflage cooldown", game::CamoReady, game::SetCamoReady},
    {L"Stealth mode", game::Stealth, game::SetStealth},
};
const int kPowerRows = (int)(sizeof(kPowers) / sizeof(kPowers[0]));

enum Extra { SPEED, BOOST, FREEZE, HUD, SWITCH, VENOM, EXTRA_ROWS };
const wchar_t* const kExtras[] = {L"Game speed", L"Super speed and jump", L"Freeze enemies", L"Hide HUD",
                                  L"Switch Peter / Miles", L"Venom rampage"};

const wchar_t* const kWorld[] = {L"City", L"Harlem", L"Symbiote nests", L"Sandman damage", L"Coney Island",
                                 L"Broken places", L"Time of day", L"Put the world back"};
const int kWorldRows = game::WORLD_TIME + 2;

enum Dev { INFO, SPOT_SAVE, SPOT_GO, WEAKEN, ACHIEVE, REMEMBER, DEV_ROWS };
const wchar_t* const kDev[] = {L"Show info on screen", L"Save this spot", L"Go to saved spot",
                               L"Weaken nearby enemies", L"Achievements and trophies", L"Remember my toggles"};

// toggles that can come back the next time the game starts
struct Kept { const char* key; bool (*on)(); void (*set)(bool); };
const Kept kKept[] = {
    {"godmode", game::Godmode, game::SetGodmode},
    {"webs", game::InfiniteWebs, game::SetInfiniteWebs},
    {"onehit", game::OneHit, game::SetOneHit},
    {"superspeed", game::SuperSpeed, game::SetSuperSpeed},
    {"info", game::Info, game::SetInfo},
    {"focus", game::InfiniteFocus, game::SetInfiniteFocus},
    {"specialready", game::SurgeReady, game::SetSurgeReady},
    {"specialstays", game::SurgeStays, game::SetSurgeStays},
    {"cooldowns", game::NoCooldowns, game::SetNoCooldowns},
    {"ammo", game::GadgetAmmo, game::SetGadgetAmmo},
    {"combo", game::MaxCombo, game::SetMaxCombo},
    {"camostays", game::CamoStays, game::SetCamoStays},
    {"camoready", game::CamoReady, game::SetCamoReady},
    {"stealth", game::Stealth, game::SetStealth},
};
bool g_remember = false;

std::wstring SettingsFile() {
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(g_self, path, MAX_PATH);
    std::wstring s = path;
    return s.substr(0, s.find_last_of(L"\\/") + 1) + L"trainer_settings.txt";
}

// the file only exists while remembering is on
void SaveSettings() {
    if (!g_remember) { DeleteFileW(SettingsFile().c_str()); return; }
    FILE* f = nullptr;
    if (_wfopen_s(&f, SettingsFile().c_str(), L"w") || !f) return;
    for (const Kept& k : kKept)
        if (k.on()) fprintf(f, "%s\n", k.key);
    fclose(f);
}

void LoadSettings() {
    FILE* f = nullptr;
    if (_wfopen_s(&f, SettingsFile().c_str(), L"r") || !f) return;
    g_remember = true;
    char line[64];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        for (const Kept& k : kKept)
            if (!strcmp(line, k.key)) k.set(true);
    }
    fclose(f);
}

bool IsOn(Id id) {
    switch (id) {
        case GOD: return game::Godmode();
        case WEBS: return game::InfiniteWebs();
        case ONEHIT: return game::OneHit();
        case FLY: return game::Fly();
        case FREE: return game::Freecam();
        default: return false;
    }
}
bool IsToggle(Id id) { return id <= FREE && id != EXTRAS; }

struct Resource { const wchar_t* label; const char* name; const char* path; int amount; };
const Resource kResources[] = {
    {L"+1000 tech parts", "tech parts", "configs/pickup/loot_tech_part.config", 1000},
    {L"+100 rare tech parts", "rare tech parts", "configs/pickup/loot_rare_tech_part.config", 100},
    {L"+100 city tokens", "city tokens", "configs/pickup/loot_city_token.config", 100},
    {L"+5 skill points", "skill points", "configs/inventory/inv_Skill_Point_Item.config", 5},
    {L"+1000 XP", "XP", "configs/inventory/inv_XP_Item.config", 1000},
    {L"+25000 XP", "XP", "configs/inventory/inv_XP_Item.config", 25000},
    {L"+50 hero tokens", "hero tokens", "configs/pickup/loot_suit_core.config", 50},
    {L"+500 hero tokens", "hero tokens", "configs/pickup/loot_suit_core.config", 500},
    {L"Unlock all skills and gadgets", nullptr, nullptr, 0},
};
const int kResourceRows = 9;
bool g_confirmAll = false;

std::atomic<bool> g_stop{false}, g_stopped{false};

std::mutex g_toastLock;
std::string g_toast;
ULONGLONG g_toastUntil = 0;

std::wstring Wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n ? n - 1 : 0, 0);
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}

HWND FindGameWindow() {
    struct Ctx { HWND best; LONG area; } ctx{nullptr, 0};
    EnumWindows([](HWND h, LPARAM p) -> BOOL {
        DWORD pid;
        GetWindowThreadProcessId(h, &pid);
        RECT r;
        if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || h == g_window || !GetClientRect(h, &r)) return TRUE;
        auto* c = (Ctx*)p;
        if (r.right * r.bottom > c->area) { c->area = r.right * r.bottom; c->best = h; }
        return TRUE;
    }, (LPARAM)&ctx);
    return ctx.best;
}

int SuitRows() { return assets::Ready() ? (int)assets::Suits().size() + 1 : 0; }
int ModelRows() { return (int)game::NearbyModels().size() + 1; }

void Act(Key k) {
    if (k == K_TOGGLE) {
        g_open = !g_open;
        g_confirmAll = false;
        input::Block(g_open);
        return;
    }
    if (!g_open) return;
    int rows = g_page == 0 ? kMainRows : g_page == 1 ? SuitRows() : g_page == 2 ? kResourceRows : g_page == 4 ? kPowerRows : g_page == 5 ? (int)EXTRA_ROWS : g_page == 6 ? kWorldRows : g_page == 7 ? game::CharacterCount() : g_page == 8 ? (int)DEV_ROWS : g_page == 9 ? 3 : ModelRows();
    int& row = g_row[g_page];
    if (k == K_BACK) {
        if (g_page == 9) g_page = 8;
        else if (g_page != 0) g_page = 0;
        else { g_open = false; input::Block(false); }
        g_confirmAll = false;
        return;
    }
    if (!rows) return;
    if (k == K_UP) { row = (row + rows - 1) % rows; g_confirmAll = false; }
    if (k == K_DOWN) { row = (row + 1) % rows; g_confirmAll = false; }
    if ((g_page == 1 || g_page == 7) && (k == K_LEFT || k == K_RIGHT)) {
        row += k == K_LEFT ? -10 : 10;
        row = row < 0 ? 0 : row >= rows ? rows - 1 : row;
        g_confirmAll = false;
    }
    if (g_page == 5 && row == SPEED && (k == K_LEFT || k == K_RIGHT)) game::ChangeSpeed(k == K_LEFT ? -1 : 1);
    if (g_page == 6 && row <= game::WORLD_TIME && (k == K_LEFT || k == K_RIGHT)) {
        if (game::HasHero()) game::ChangeWorld(row, k == K_LEFT ? -1 : 1);
    }
    if (k != K_OK) return;

    if (g_page == 0 && kMain[row].id == SUITS) { g_page = 1; return; }
    if (g_page == 0 && kMain[row].id == RESOURCES) { g_page = 2; return; }
    if (g_page == 0 && kMain[row].id == POWERS) { g_page = 4; return; }
    if (g_page == 0 && kMain[row].id == EXTRAS) { g_page = 5; return; }
    if (g_page == 0 && kMain[row].id == WORLD) { g_page = 6; return; }
    if (g_page == 0 && kMain[row].id == CHARACTERS) { g_page = 7; return; }
    if (g_page == 0 && kMain[row].id == DEV) { g_page = 8; return; }
    if (g_page == 0 && kMain[row].id == MODELS) {
        g_page = 3;
        g_row[3] = 0;
        game::ScanModels();
        return;
    }
    Log("picked page %d row %d", g_page, row);
    if (!game::Ticking()) { menu::Toast("Trainer is not connected to the game, see trainer.log"); return; }
    if (!game::HasHero()) { menu::Toast("Load into the game first"); return; }
    if (g_page == 0) {
        switch (kMain[row].id) {
            case GOD: game::SetGodmode(!game::Godmode()); break;
            case WEBS: game::SetInfiniteWebs(!game::InfiniteWebs()); break;
            case ONEHIT: game::SetOneHit(!game::OneHit()); break;
            case FLY:
                game::SetFly(!game::Fly());
                if (game::Fly()) menu::Toast("Close the menu. WASD, Space up, C down, Shift fast");
                break;
            case FREE:
                game::SetFreecam(!game::Freecam());
                menu::Toast(game::Freecam() ? "Close the menu. WASD, Space up, C down, Shift fast" : "Back to where you were");
                break;
            case TP_WAY: game::TeleportToWaypoint(); break;
            case TP_GOAL: game::TeleportToObjective(); break;
            case SAVE: game::SaveSpot(); break;
            case GOTO: game::GoToSpot(); break;
            default: break;
        }
        SaveSettings();
        return;
    }
    if (g_page == 4) {
        kPowers[row].set(!kPowers[row].on());
        SaveSettings();
        return;
    }
    if (g_page == 5) {
        switch (row) {
            case SPEED: game::ChangeSpeed(1); break;
            case BOOST: game::SetSuperSpeed(!game::SuperSpeed()); break;
            case FREEZE: game::SetFreeze(!game::Frozen()); break;
            case HUD: game::SetHudOff(!game::HudOff()); break;
            case SWITCH: game::SwitchCharacter(); break;
            case VENOM: game::ToggleVenom(); break;
        }
        SaveSettings();
        return;
    }
    if (g_page == 7) {
        game::PlayAs(row);
        return;
    }
    if (g_page == 8) {
        switch (row) {
            case INFO: game::SetInfo(!game::Info()); break;
            case SPOT_SAVE: game::SaveSpot(); break;
            case SPOT_GO: game::GoToSpot(); break;
            case WEAKEN: game::WeakenNearby(); break;
            case ACHIEVE: g_page = 9; g_row[9] = 0; return;
            case REMEMBER: g_remember = !g_remember; break;
        }
        SaveSettings();
        return;
    }
    if (g_page == 9) {
        // can't be taken back, so the same row has to be picked twice
        static ULONGLONG armed = 0;
        static int armedRow = -1;
        if (armedRow == row && GetTickCount64() - armed < 5000) {
            armedRow = -1;
            game::UnlockAchievements(row + 1);
        } else {
            armedRow = row;
            armed = GetTickCount64();
            menu::Toast(row == 0 ? "Press again to unlock on Steam" : "You can be BANNED for this. Press again to go on");
        }
        return;
    }
    if (g_page == 6) {
        if (row <= game::WORLD_TIME) game::ChangeWorld(row, 1);
        else { game::ResetWorld(); menu::Toast("World is back to the game's own"); }
        return;
    }
    if (g_page == 3) {
        auto models = game::NearbyModels();
        if (row == 0) game::UseModel(0);
        else if (row <= (int)models.size()) game::UseModel(models[row - 1].id);
        return;
    }
    if (g_page == 2) {
        const Resource& r = kResources[row];
        if (r.path) game::Give(assets::ItemId(r.path), r.amount, r.name);
        else game::Unlock(assets::Moves());
        return;
    }
    if (row == 0) {
        if (!g_confirmAll) { g_confirmAll = true; return; }
        std::vector<uint64_t> all;
        for (auto& s : assets::Suits()) all.insert(all.end(), s.items.begin(), s.items.end());
        game::Unlock(all);
        g_confirmAll = false;
    } else {
        const Suit& suit = assets::Suits()[row - 1];
        if (!game::Owns(suit.items[0])) {
            game::Unlock(suit.items);
        } else if (!g_confirmAll) {
            g_confirmAll = true;            // removing asks a second time
        } else {
            game::Remove(suit.items);
            g_confirmAll = false;
        }
    }
}

// ---- input polling, with auto repeat for the directions ----
void Poll() {
    struct Bind { Key key; int vk; uint32_t pad; bool repeat; bool down; ULONGLONG next; };
    static Bind binds[] = {
        {K_TOGGLE, VK_F1, 0, false}, {K_TOGGLE, VK_INSERT, 0, false},
        {K_UP, VK_UP, PAD_UP, true}, {K_DOWN, VK_DOWN, PAD_DOWN, true},
        {K_LEFT, VK_LEFT, PAD_LEFT, true}, {K_RIGHT, VK_RIGHT, PAD_RIGHT, true},
        {K_OK, VK_RETURN, PAD_CROSS, false}, {K_BACK, VK_BACK, PAD_CIRCLE, false},
    };
    bool focused = GetForegroundWindow() == g_game;
    uint32_t pad = focused ? input::Buttons() : 0;

    // controller shortcut: hold the right stick in for a moment
    static ULONGLONG held = 0;
    static bool fired = false;
    if (pad & PAD_R3) {
        if (!held) held = GetTickCount64();
        if (!fired && GetTickCount64() - held > 700) { fired = true; Act(K_TOGGLE); }
    } else {
        held = 0;
        fired = false;
    }

    // Ctrl+Del removes the trainer from the game
    if (focused && (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_DELETE) & 0x8000)) RequestUnload();

    ULONGLONG t = GetTickCount64();
    for (auto& b : binds) {
        bool down = focused && (GetAsyncKeyState(b.vk) & 0x8000);
        if (b.pad && (pad & b.pad)) down = true;
        if (down && !b.down) { Act(b.key); b.next = t + 350; }
        else if (down && b.repeat && t >= b.next) { Act(b.key); b.next = t + 70; }
        b.down = down;
    }
}

// ---- drawing ----
struct Surface {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    void* bits = nullptr;
    int w = 0, h = 0;
    void Size(int nw, int nh) {
        if (nw == w && nh == h) return;
        if (bmp) { DeleteObject(bmp); DeleteDC(dc); }
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), nw, -nh, 1, 32, BI_RGB};
        dc = CreateCompatibleDC(nullptr);
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        SelectObject(dc, bmp);
        w = nw; h = nh;
    }
};

struct Preview {
    std::string path;
    std::vector<uint32_t> pixels;
    int w = 0, h = 0;
};
Preview g_preview;

void Text(Graphics& g, const std::wstring& s, const Font& f, const Color& c, float x, float y, float w, bool right = false) {
    SolidBrush b(c);
    StringFormat fmt;
    fmt.SetTrimming(StringTrimmingEllipsisCharacter);
    fmt.SetFormatFlags(StringFormatFlagsNoWrap);
    if (right) fmt.SetAlignment(StringAlignmentFar);
    g.DrawString(s.c_str(), -1, &f, RectF(x, y, w, f.GetHeight(&g) + 2), &fmt, &b);
}

const Color kWhite(255, 244, 244, 248), kGrey(255, 138, 142, 160), kDim(255, 96, 100, 120),
    kRed(255, 228, 36, 52), kBlue(255, 58, 110, 235), kGreen(255, 80, 214, 134);

void Rounded(GraphicsPath& path, float x, float y, float w, float h, float r) {
    float d = r * 2;
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();
}

void FillRounded(Graphics& g, const Brush& b, float x, float y, float w, float h, float r) {
    GraphicsPath path;
    Rounded(path, x, y, w, h, r);
    g.FillPath(&b, &path);
}

// a corner of web behind the title
void Web(Graphics& g, float cx, float cy) {
    Pen pen(Color(55, 255, 255, 255), 1.0f);
    const int spokes = 6;
    PointF at[spokes];
    float dx[spokes], dy[spokes];
    for (int i = 0; i < spokes; ++i) {
        float a = 1.5708f + 1.5708f * i / (spokes - 1);      // down to left
        dx[i] = cosf(a);
        dy[i] = sinf(a);
        g.DrawLine(&pen, cx, cy, cx + dx[i] * 170, cy + dy[i] * 170);
    }
    for (float r = 26; r < 170; r += 24) {
        for (int i = 0; i < spokes; ++i) at[i] = PointF(cx + dx[i] * r, cy + dy[i] * r);
        for (int i = 0; i + 1 < spokes; ++i) {
            PointF mid(cx + (dx[i] + dx[i + 1]) * r * 0.43f, cy + (dy[i] + dy[i + 1]) * r * 0.43f);
            g.DrawBezier(&pen, at[i], mid, mid, at[i + 1]);
        }
    }
}

void Switch(Graphics& g, float x, float y, bool on) {
    SolidBrush track(on ? kRed : Color(255, 52, 55, 72)), knob(on ? kWhite : kGrey);
    FillRounded(g, track, x, y, 38, 20, 10);
    g.FillEllipse(&knob, on ? x + 20 : x + 3, y + 2.5f, 15.0f, 15.0f);
}

void Panel(Graphics& g, float width, const wchar_t* page) {
    GraphicsPath shape;
    Rounded(shape, 0, 0, width, 600, 14);
    LinearGradientBrush back(PointF(0, 0), PointF(0, 600), Color(244, 22, 23, 34), Color(244, 11, 12, 19));
    g.FillPath(&back, &shape);
    g.SetClip(&shape);
    LinearGradientBrush head(PointF(0, 0), PointF(width, 66), Color(255, 190, 20, 40), Color(255, 30, 44, 110));
    g.FillRectangle(&head, 0.0f, 0.0f, width, 66.0f);
    g.SetClip(RectF(0, 0, width, 66), CombineModeIntersect);
    Web(g, width, 0);
    g.ResetClip();

    FontFamily family(L"Segoe UI");
    Font over(&family, 11, FontStyleBold, UnitPixel);
    Font title(&family, 25, FontStyleBoldItalic, UnitPixel);
    Text(g, L"SPIDER-MAN 2", over, Color(210, 255, 255, 255), 18, 11, 220);
    Text(g, page, title, kWhite, 16, 25, width - 30);
    Pen edge(Color(90, 255, 255, 255), 1.0f);
    g.DrawPath(&edge, &shape);
}

void Highlight(Graphics& g, float x, float y, float w, float h) {
    LinearGradientBrush b(PointF(x, y), PointF(x + w, y), Color(150, 228, 36, 52), Color(30, 58, 110, 235));
    FillRounded(g, b, x, y, w, h, 7);
    SolidBrush bar(kRed);
    FillRounded(g, bar, x, y + 5, 4, h - 10, 2);
}

void Draw(Surface& s) {
    Graphics g(s.dc);
    g.Clear(Color(0, 0, 0, 0));
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    float k = s.h / 640.0f;
    g.ScaleTransform(k, k);

    FontFamily family(L"Segoe UI");
    Font item(&family, 15.5f, FontStyleRegular, UnitPixel);
    Font bold(&family, 15.5f, FontStyleBold, UnitPixel);
    Font label(&family, 11, FontStyleBold, UnitPixel);
    Font small_(&family, 12, FontStyleRegular, UnitPixel);

    if (g_open) {
        float width = g_page == 1 ? 640.0f : 340.0f;
        Panel(g, width, g_page == 0 ? L"TRAINER" : g_page == 1 ? L"SUITS" : g_page == 2 ? L"RESOURCES" : g_page == 4 ? L"POWERS" : g_page == 5 ? L"EXTRAS" : g_page == 6 ? L"WORLD" : g_page == 7 ? L"PLAY AS" : g_page == 8 ? L"DEV TOOLS" : g_page == 9 ? L"ACHIEVEMENTS" : L"MODELS");

        if (g_page == 0) {
            float y = 74;
            for (int i = 0; i < kMainRows; ++i) {
                const Entry& e = kMain[i];
                if (e.section) {
                    Text(g, e.section, label, kDim, 18, y + 4, 200);
                    y += 20;
                }
                bool sel = i == g_row[0];
                if (sel) Highlight(g, 10, y, width - 20, 26);
                Text(g, e.label, sel ? bold : item, kWhite, 22, y + 2.5f, width - 100);
                if (IsToggle(e.id)) Switch(g, width - 60, y + 3.5f, IsOn(e.id));
                if (e.id == SUITS || e.id == RESOURCES || e.id == MODELS || e.id == POWERS || e.id == EXTRAS || e.id == WORLD || e.id == CHARACTERS || e.id == DEV) Text(g, L"\x203A", bold, kGrey, width - 70, y + 3, 46, true);
                y += 27;
            }
        } else if (g_page == 4) {
            for (int i = 0; i < kPowerRows; ++i) {
                float y = 80.0f + i * 40;
                bool sel = i == g_row[4];
                if (sel) Highlight(g, 10, y, width - 20, 34);
                Text(g, kPowers[i].label, sel ? bold : item, kWhite, 22, y + 6, width - 100);
                Switch(g, width - 60, y + 7, kPowers[i].on());
            }
            Text(g, L"Camouflage and stealth are Miles' powers", small_, kGrey, 18, 552, width - 30);
        } else if (g_page == 5) {
            for (int i = 0; i < EXTRA_ROWS; ++i) {
                float y = 80.0f + i * 40;
                bool sel = i == g_row[5];
                if (sel) Highlight(g, 10, y, width - 20, 34);
                Text(g, kExtras[i], sel ? bold : item, kWhite, 22, y + 6, width - 100);
                if (i == SPEED) {
                    wchar_t speed[24];
                    swprintf_s(speed, L"< x%g >", game::Speed());
                    Text(g, speed, bold, kWhite, width - 90, y + 7, 72, true);
                }
                if (i == BOOST) Switch(g, width - 60, y + 7, game::SuperSpeed());
                if (i == FREEZE) Switch(g, width - 60, y + 7, game::Frozen());
                if (i == HUD) Switch(g, width - 60, y + 7, game::HudOff());
                if (i == VENOM) Switch(g, width - 60, y + 7, game::Venom());
            }
            Text(g, L"Left and right change the game speed", small_, kGrey, 18, 552, width - 30);
        } else if (g_page == 6) {
            for (int i = 0; i < kWorldRows; ++i) {
                float y = 80.0f + i * 40;
                bool sel = i == g_row[6];
                if (sel) Highlight(g, 10, y, width - 20, 34);
                Text(g, kWorld[i], sel ? bold : item, kWhite, 22, y + 6, 180);
                if (i > game::WORLD_TIME) continue;
                wchar_t choice[40];
                swprintf_s(choice, L"< %s >", game::WorldLabel(i));
                Text(g, choice, bold, game::WorldChoice(i) ? kWhite : kGrey, width - 185, y + 7, 167, true);
            }
            Text(g, L"Left and right change. Go far away to reload", small_, kGrey, 18, 552, width - 30);
        } else if (g_page == 7) {
            const int visible = 15;
            int row = g_row[7], rows = game::CharacterCount();
            int first = row - visible / 2;
            if (first > rows - visible) first = rows - visible;
            if (first < 0) first = 0;
            for (int i = first; i < rows && i < first + visible; ++i) {
                float y = 76.0f + (i - first) * 31;
                bool sel = i == row;
                if (sel) Highlight(g, 10, y, width - 20, 29);
                Text(g, game::CharacterName(i), sel ? bold : item, kWhite, 22, y + 4, width - 60);
                if (i == game::CurrentCharacter()) {
                    SolidBrush dot(kGreen);
                    g.FillEllipse(&dot, width - 34, y + 10, 9.0f, 9.0f);
                }
            }
            Text(g, L"Left and right jump ten. Switch out of combat", small_, kGrey, 18, 552, width - 30);
        } else if (g_page == 8) {
            for (int i = 0; i < DEV_ROWS; ++i) {
                float y = 80.0f + i * 40;
                bool sel = i == g_row[8];
                if (sel) Highlight(g, 10, y, width - 20, 34);
                Text(g, kDev[i], sel ? bold : item, kWhite, 22, y + 6, width - 100);
                if (i == ACHIEVE) Text(g, L"\x203A", bold, kGrey, width - 70, y + 7, 46, true);
                if (i == INFO) Switch(g, width - 60, y + 7, game::Info());
                if (i == REMEMBER) Switch(g, width - 60, y + 7, g_remember);
            }
            Text(g, L"Dev tools for trying things out", small_, kGrey, 18, 552, width - 30);
        } else if (g_page == 9) {
            SolidBrush box(Color(255, 150, 24, 32));
            g.FillRectangle(&box, 12.0f, 78.0f, width - 24, 168.0f);
            Text(g, L"WARNING: YOU CAN BE BANNED", bold, kWhite, 24, 88, width - 40);
            const wchar_t* const lines[] = {L"PlayStation trophies from a trainer", L"break Sony's rules. They can ban your", L"PSN account and the games on it.",
                                            L"Trophies can't be removed again.", L"Only want Steam? Sign out of PSN."};
            for (int i = 0; i < 5; ++i) Text(g, lines[i], item, kWhite, 24, 118.0f + i * 24, width - 40);
            const wchar_t* const choices[] = {L"Steam only", L"PlayStation only", L"Both"};
            for (int i = 0; i < 3; ++i) {
                float y = 264.0f + i * 40;
                bool sel = i == g_row[9];
                if (sel) Highlight(g, 10, y, width - 20, 34);
                Text(g, choices[i], sel ? bold : item, kWhite, 22, y + 6, width - 100);
            }
            Text(g, L"Unlocks every one. Pick twice to confirm", small_, kGrey, 18, 552, width - 30);
        } else if (g_page == 3) {
            auto models = game::NearbyModels();
            int enemies = 0, people = 0;
            for (int i = 0; i <= (int)models.size(); ++i) {
                float y = 76.0f + i * 36;
                bool sel = i == g_row[3];
                if (sel) Highlight(g, 10, y, width - 20, 32);
                wchar_t name[64] = L"Your own look";
                if (i) {
                    const Model& m = models[i - 1];
                    swprintf_s(name, L"%s %d  (%d m away)", m.enemy ? L"Enemy" : L"Person",
                               m.enemy ? ++enemies : ++people, m.metres);
                }
                Text(g, name, sel ? bold : item, kWhite, 22, y + 5, width - 40);
            }
            Text(g, models.empty() ? L"Stand near someone, then open this again" : L"Closest first",
                 small_, kGrey, 18, 552, width - 30);
        } else if (g_page == 2) {
            for (int i = 0; i < kResourceRows; ++i) {
                float y = 80.0f + i * 40;
                bool sel = i == g_row[2];
                if (sel) Highlight(g, 10, y, width - 20, 34);
                Text(g, kResources[i].label, sel ? bold : item, kWhite, 22, y + 6, width - 40);
            }
            Text(g, L"Saved with your game", small_, kGrey, 18, 552, width - 30);
        } else if (!assets::Ready()) {
            Text(g, assets::Failed() ? L"Could not read the game files" : L"Reading game files...", item, kGrey, 18, 82, width);
        } else {
            const auto& suits = assets::Suits();
            const int visible = 15;
            int row = g_row[1], rows = (int)suits.size() + 1;
            int first = row - visible / 2;
            if (first > rows - visible) first = rows - visible;
            if (first < 0) first = 0;
            for (int i = first; i < rows && i < first + visible; ++i) {
                float y = 76.0f + (i - first) * 31;
                bool sel = i == row;
                if (sel) Highlight(g, 10, y, 362, 29);
                if (i == 0) {
                    Text(g, g_confirmAll && sel ? L"Press again to unlock ALL" : L"Unlock all suits", bold,
                         g_confirmAll && sel ? kRed : kWhite, 22, y + 4, 320);
                    continue;
                }
                bool owned = game::Owns(suits[i - 1].items[0]);
                Text(g, Wide(suits[i - 1].name), sel ? bold : item, owned || sel ? kWhite : kGrey, 22, y + 4, 262);
                Text(g, suits[i - 1].miles ? L"MILES" : L"PETER", label, sel ? kWhite : kDim, 284, y + 8, 56, true);
                if (owned) {
                    SolidBrush dot(kGreen);
                    g.FillEllipse(&dot, 346.0f, y + 10, 9.0f, 9.0f);
                }
            }
            SolidBrush track(Color(255, 36, 38, 52)), thumb(kGrey);
            float span = 15 * 31.0f;
            FillRounded(g, track, 376, 76, 4, span, 2);
            float size = span * visible / rows;
            if (size < 24) size = 24;
            FillRounded(g, thumb, 376, 76 + (span - size) * (rows > visible ? (float)first / (rows - visible) : 0), 4, size, 2);

            SolidBrush card(Color(255, 30, 32, 46));
            FillRounded(g, card, 392, 76, 234, 464, 12);
            if (row > 0) {
                const Suit& suit = suits[row - 1];
                if (g_preview.path != suit.icon) {
                    g_preview = Preview{suit.icon};
                    if (!assets::Icon(suit.icon, g_preview.pixels, g_preview.w, g_preview.h)) g_preview.pixels.clear();
                }
                if (!g_preview.pixels.empty()) {
                    Bitmap img(g_preview.w, g_preview.h, g_preview.w * 4, PixelFormat32bppARGB, (BYTE*)g_preview.pixels.data());
                    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
                    g.DrawImage(&img, 401.0f, 86.0f, 216.0f, 216.0f);
                } else {
                    Text(g, L"No preview", item, kGrey, 410, 180, 200);
                }
                SolidBrush white(kWhite);
                StringFormat centre;
                centre.SetAlignment(StringAlignmentCenter);
                g.DrawString(Wide(suit.name).c_str(), -1, &bold, RectF(402, 316, 214, 64), &centre, &white);
                SolidBrush muted(kGrey);
                g.DrawString(suit.miles ? L"Miles' suit" : L"Peter's suit", -1, &small_, RectF(402, 372, 214, 18),
                             &centre, &muted);

                bool owned = game::Owns(suit.items[0]);
                const wchar_t* what = !owned ? L"Press to unlock" : g_confirmAll ? L"Press again to REMOVE" : L"Press to remove";
                SolidBrush button(!owned || g_confirmAll ? kRed : Color(255, 56, 60, 82));
                FillRounded(g, button, 412, 396, 194, 34, 17);
                g.DrawString(what, -1, &bold, RectF(412, 403, 194, 24), &centre, &white);
                if (owned) {
                    SolidBrush green(kGreen);
                    g.DrawString(L"UNLOCKED", -1, &label, RectF(402, 442, 214, 18), &centre, &green);
                }
            } else {
                SolidBrush grey(kGrey);
                g.DrawString(L"Pick a suit to see it here", -1, &item, RectF(406, 280, 206, 60), nullptr, &grey);
            }
            Text(g, L"Saved with your game. Don't remove the suit you are wearing.", small_, kGrey, 18, 552, width - 30);
        }

        Pen line(Color(50, 255, 255, 255), 1.0f);
        g.DrawLine(&line, 14.0f, 570.0f, width - 14, 570.0f);
        Text(g, L"F1 open/close    Enter pick    Backspace back", small_, kDim, 18, 576, width - 30);
    }

    // beside the menu while it is open, in its place when closed
    if (game::Info() && !(g_open && g_page == 1)) {
        std::wstring text = game::InfoText();
        if (!text.empty()) {
            SolidBrush back(Color(200, 16, 17, 26)), white(kWhite);
            float x = g_open ? 350.0f : 0.0f, y = g_open ? 0.0f : 44.0f;
            FillRounded(g, back, x, y, 250, 86, 8);
            g.DrawString(text.c_str(), -1, &small_, RectF(x + 12, y + 8, 232, 74), nullptr, &white);
        }
    }

    std::lock_guard<std::mutex> lock(g_toastLock);
    if (GetTickCount64() < g_toastUntil) {
        SolidBrush back(Color(240, 16, 17, 26)), bar(kRed);
        float y = g_open ? 604.0f : 0.0f;
        FillRounded(g, back, 0, y, 340, 34, 8);
        FillRounded(g, bar, 0, y + 6, 4, 22, 2);
        Text(g, Wide(g_toast), small_, kWhite, 14, y + 9, 320);
    }
}

void Run() {
    GdiplusStartupInput start;
    ULONG_PTR token;
    GdiplusStartup(&token, &start, nullptr);
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = g_self;
    wc.lpszClassName = L"SM2TrainerOverlay";
    RegisterClassW(&wc);
    g_window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                               wc.lpszClassName, L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, g_self, nullptr);

    Surface surface;
    bool shown = false;
    LoadSettings();
    menu::Toast("Trainer loaded. Press F1 or hold R3");
    while (!g_stop) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        if (!g_game || !IsWindow(g_game)) g_game = FindGameWindow();
        Poll();

        bool focused = GetForegroundWindow() == g_game;
        bool want = focused && (g_open || game::Info() || GetTickCount64() < g_toastUntil);
        if (want) {
            RECT r;
            GetClientRect(g_game, &r);
            POINT at{0, 0};
            ClientToScreen(g_game, &at);
            int h = r.bottom * 3 / 4, w = h * 640 / 640;
            surface.Size(w, h);
            Draw(surface);
            POINT dst{at.x + r.right / 40, at.y + r.bottom / 8}, src{0, 0};
            SIZE size{w, h};
            BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
            UpdateLayeredWindow(g_window, nullptr, &dst, &size, surface.dc, &src, 0, &blend, ULW_ALPHA);
            if (!shown) ShowWindow(g_window, SW_SHOWNOACTIVATE);
        } else if (shown) {
            ShowWindow(g_window, SW_HIDE);
        }
        shown = want;
        if (!focused && g_open) { g_open = false; input::Block(false); }
        Sleep(16);
    }
    input::Block(false);
    DestroyWindow(g_window);
    UnregisterClassW(wc.lpszClassName, g_self);
    g_preview = Preview{};
    GdiplusShutdown(token);
    g_stopped = true;
}
}  // namespace

namespace menu {
void Start(HMODULE self) {
    g_self = self;
    std::thread(Run).detach();
}
void Stop() {
    g_stop = true;
    while (!g_stopped) Sleep(20);
    Sleep(50);
}
bool IsOpen() { return g_open; }
void Toast(const std::string& text) {
    std::lock_guard<std::mutex> lock(g_toastLock);
    g_toast = text;
    g_toastUntil = GetTickCount64() + 3500;
}
}  // namespace menu
