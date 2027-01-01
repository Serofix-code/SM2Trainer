// Reads the suit list, names and icons from the player's own game files.
#include "common.h"
#include <cstdio>
#include <map>
#include <thread>
#include <algorithm>
#define BCDEC_IMPLEMENTATION
#include "../third_party/bcdec/bcdec.h"

namespace {
using std::string;
using std::vector;
using Bytes = vector<uint8_t>;

template <class T> T At(const Bytes& b, size_t o) {
    T v{};
    if (o + sizeof(T) <= b.size()) memcpy(&v, b.data() + o, sizeof(T));
    return v;
}

string CStr(const Bytes& b, size_t o) {
    string s;
    while (o < b.size() && b[o]) s += (char)b[o++];
    return s;
}

struct Section { uint32_t off = 0, size = 0; };

// DAT1 container starting at `base`, section offsets are relative to base
std::map<uint32_t, Section> Sections(const Bytes& b, size_t base) {
    std::map<uint32_t, Section> out;
    if (At<uint32_t>(b, base) != 0x44415431) return out;
    uint16_t n = At<uint16_t>(b, base + 12);
    for (int i = 0; i < n; ++i) {
        size_t e = base + 16 + 12 * i;
        out[At<uint32_t>(b, e)] = {(uint32_t)(base + At<uint32_t>(b, e + 4)), At<uint32_t>(b, e + 8)};
    }
    return out;
}

uint64_t PathId(const string& path) {
    static uint64_t table[256];
    static bool made = false;
    if (!made) {
        for (int i = 0; i < 256; ++i) {
            uint64_t c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? (c >> 1) ^ 0xC96C5795D7870F42ull : c >> 1;
            table[i] = c;
        }
        made = true;
    }
    uint64_t v = 0xC96C5795D7870F42ull;
    for (char ch : path) {
        unsigned char c = (unsigned char)tolower((unsigned char)ch);
        if (c == '\\') c = '/';
        v = (v >> 8) ^ table[(v ^ c) & 0xFF];
    }
    return (v >> 2) | 0x8000000000000000ull;
}

std::wstring g_root;
Bytes g_toc;
std::map<uint32_t, Section> g_tocSections;

bool ReadAt(FILE* f, uint64_t off, void* dst, size_t n) {
    return !_fseeki64(f, off, SEEK_SET) && fread(dst, 1, n, f) == n;
}

bool Lz4(const uint8_t* s, size_t sn, uint8_t* d, size_t dn) {
    size_t i = 0, o = 0;
    while (i < sn) {
        uint8_t token = s[i++];
        size_t lit = token >> 4;
        if (lit == 15) { uint8_t x; do { if (i >= sn) return false; x = s[i++]; lit += x; } while (x == 255); }
        if (i + lit > sn || o + lit > dn) return false;
        memcpy(d + o, s + i, lit);
        i += lit; o += lit;
        if (i >= sn) break;
        if (i + 2 > sn) return false;
        size_t dist = s[i] | (s[i + 1] << 8);
        i += 2;
        size_t len = token & 15;
        if (len == 15) { uint8_t x; do { if (i >= sn) return false; x = s[i++]; len += x; } while (x == 255); }
        len += 4;
        if (!dist || dist > o || o + len > dn) return false;
        for (size_t k = 0; k < len; ++k, ++o) d[o] = d[o - dist];
    }
    return o == dn;
}

bool OpenToc() {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g_root = exe;
    g_root.resize(g_root.find_last_of(L'\\') + 1);
    FILE* f = nullptr;
    if (_wfopen_s(&f, (g_root + L"toc").c_str(), L"rb") || !f) return false;
    _fseeki64(f, 0, SEEK_END);
    long long size = _ftelli64(f);
    bool ok = size > 8;
    uint32_t magic = 0;
    if (ok) ok = ReadAt(f, 0, &magic, 4) && magic == 0x34E89035;
    if (ok) { g_toc.resize((size_t)size - 8); ok = ReadAt(f, 8, g_toc.data(), g_toc.size()); }
    fclose(f);
    if (ok) g_tocSections = Sections(g_toc, 0);
    return ok && g_tocSections.count(0x506D7B8A) && g_tocSections.count(0x65BCF461);
}

// first copy of the asset (span 0 = English for localization)
Bytes Asset(const string& path) {
    Section ids = g_tocSections[0x506D7B8A], sizes = g_tocSections[0x65BCF461], arch = g_tocSections[0x398ABFF0];
    uint64_t want = PathId(path);
    size_t n = ids.size / 8, i = 0;
    while (i < n && At<uint64_t>(g_toc, ids.off + 8 * i) != want) ++i;
    if (i == n) return {};

    uint32_t size = At<uint32_t>(g_toc, sizes.off + 16 * i);
    uint32_t a = At<uint32_t>(g_toc, sizes.off + 16 * i + 4);
    uint32_t off = At<uint32_t>(g_toc, sizes.off + 16 * i + 8);
    string name = CStr(g_toc, arch.off + 66 * a);
    std::wstring full = g_root + std::wstring(name.begin(), name.end());

    FILE* f = nullptr;
    if (_wfopen_s(&f, full.c_str(), L"rb") || !f) return {};
    Bytes out(size);
    uint8_t head[32] = {};
    bool ok = ReadAt(f, 0, head, 32);
    if (ok && memcmp(head, "DSAR", 4)) {
        ok = ReadAt(f, off, out.data(), size);
    } else if (ok) {
        uint32_t end = *(uint32_t*)(head + 12);
        Bytes table(end > 32 ? end - 32 : 0);
        ok = ReadAt(f, 32, table.data(), table.size());
        uint64_t got = 0;
        for (size_t k = 0; ok && k + 32 <= table.size(); k += 32) {
            uint64_t real = At<uint32_t>(table, k), comp = At<uint32_t>(table, k + 8);
            uint32_t rs = At<uint32_t>(table, k + 16), cs = At<uint32_t>(table, k + 20);
            if (real + rs <= off || real >= (uint64_t)off + size) continue;
            Bytes packed(cs), plain(rs);
            ok = table[k + 24] == 3 && ReadAt(f, comp, packed.data(), cs) && Lz4(packed.data(), cs, plain.data(), rs);
            if (!ok) break;
            uint64_t from = real > off ? real : off;
            uint64_t to = real + rs < (uint64_t)off + size ? real + rs : (uint64_t)off + size;
            memcpy(out.data() + (from - off), plain.data() + (from - real), (size_t)(to - from));
            got += to - from;
        }
        ok = ok && got == size;
    }
    fclose(f);
    return ok ? out : Bytes();
}

// ---- config files (Insomniac's serialized tree) ----
struct Node {
    std::map<string, Node> kids;
    vector<Node> list;
    string text;
    const Node* Get(const string& k) const {
        auto it = kids.find(k);
        return it == kids.end() ? nullptr : &it->second;
    }
    string Str(const string& k) const { auto n = Get(k); return n ? n->text : ""; }
};

struct Reader {
    const Bytes& b;
    size_t start, pos;
    size_t base;          // DAT1 start, string offsets are relative to it
    bool bad = false;

    template <class T> T Take() {
        if (pos + sizeof(T) > b.size()) { bad = true; pos = b.size(); return T{}; }
        T v = At<T>(b, pos);
        pos += sizeof(T);
        return v;
    }
    void Align() { pos = start + ((pos - start + 3) & ~(size_t)3); }

    Node Value(int type, int depth) {
        Node n;
        switch (type) {
            case 0: case 4: case 15: Take<uint8_t>(); break;
            case 1: case 5: Take<uint16_t>(); break;
            case 2: case 6: case 8: Take<uint32_t>(); break;
            case 17: Take<uint64_t>(); break;
            case 19: break;
            case 13: return Object(depth + 1);
            case 10: {
                uint32_t len = Take<uint32_t>();
                Take<uint32_t>(); Take<uint64_t>();
                uint32_t extra = 1;
                if ((len + extra) % 4) extra += 4 - (len + extra) % 4;
                if (pos + (size_t)len + extra > b.size()) { bad = true; break; }
                n.text.assign((const char*)b.data() + pos, len);
                pos += len + extra;
                break;
            }
            default: bad = true;
        }
        return n;
    }

    Node Object(int depth) {
        Node n;
        if (depth > 24) { bad = true; return n; }
        Take<uint32_t>();
        if (Take<uint32_t>() != 0x03150044) bad = true;
        uint32_t count = Take<uint32_t>(), length = Take<uint32_t>();
        if (bad || count > 4096) { bad = true; return n; }
        size_t from = pos;
        vector<std::pair<uint16_t, uint8_t>> head(count);
        for (auto& h : head) {
            Take<uint32_t>();
            h.first = Take<uint16_t>();
            Take<uint8_t>();
            h.second = Take<uint8_t>();
        }
        vector<uint32_t> names(count);
        for (auto& o : names) o = Take<uint32_t>();
        Align();
        for (uint32_t i = 0; i < count && !bad; ++i) {
            string key = CStr(b, base + names[i]);
            int items = head[i].first >> 4;
            if (head[i].first & 1) {
                Node arr;
                if (!items) Take<uint8_t>();
                for (int k = 0; k < items && !bad; ++k) arr.list.push_back(Value(head[i].second, depth));
                n.kids[key] = std::move(arr);
            } else {
                n.kids[key] = Value(head[i].second, depth);
            }
        }
        if (pos - from < length) pos = from + length;
        return n;
    }
};

bool Config(const string& path, Node& out) {
    Bytes b = Asset(path);
    if (b.size() < 32) return false;
    size_t base = 0;
    while (base + 4 < b.size() && At<uint32_t>(b, base) != 0x44415431) base += 4;
    auto s = Sections(b, base);
    if (!s.count(0xE501186F)) return false;
    size_t at = s[0xE501186F].off;
    Reader r{b, at, at, base};
    out = r.Object(0);
    return !r.bad;
}

std::map<string, string> Localization(const vector<string>& keys) {
    std::map<string, string> out;
    Bytes b = Asset("localization/localization_all.localization");
    size_t base = 0;
    while (base + 4 < b.size() && At<uint32_t>(b, base) != 0x44415431) base += 4;
    auto s = Sections(b, base);
    if (!s.count(0x4D73CEBD)) return out;
    Section kd = s[0x4D73CEBD], ko = s[0xA4EA55B2], vd = s[0x70A382B8], vo = s[0xF80DEEB4];
    std::map<string, bool> want;
    for (auto& k : keys) want[k] = true;
    for (size_t i = 0; i < ko.size / 4; ++i) {
        string k = CStr(b, kd.off + At<uint32_t>(b, ko.off + 4 * i));
        if (want.count(k)) out[k] = CStr(b, vd.off + At<uint32_t>(b, vo.off + 4 * i));
    }
    return out;
}

vector<Suit> g_suits;
vector<uint64_t> g_moves;              // skills, gadgets and gadget upgrades
std::atomic<bool> g_ready{false}, g_failed{false};

void FindMoves(const Node& n, std::map<uint64_t, bool>& seen) {
    string t = n.text;
    for (auto& c : t) c = c == '\\' ? '/' : (char)tolower((unsigned char)c);
    bool wanted = t.rfind("configs/equipment/skill_", 0) == 0 || t.rfind("configs/equipment/wpn_", 0) == 0 ||
                  t.rfind("configs/equipment/passive_techweb_", 0) == 0;
    if (wanted && t.find("placeholder") == string::npos && !seen.count(PathId(t))) {
        seen[PathId(t)] = true;
        g_moves.push_back(PathId(t));
    }
    for (auto& k : n.kids) FindMoves(k.second, seen);
    for (auto& v : n.list) FindMoves(v, seen);
}

void Load() {
    Node root;
    if (!OpenToc() || !Config("configs/system/system_progression.config", root)) {
        Log("assets: could not read the progression config");
        g_failed = true;
        return;
    }
    std::map<uint64_t, bool> seen;
    FindMoves(root, seen);
    Log("assets: %zu skills and gadgets", g_moves.size());
    const Node* list = root.Get("SuitList");
    const Node* suits = list ? list->Get("Suits") : nullptr;
    if (!suits) { g_failed = true; return; }

    vector<string> keys;
    for (auto& s : suits->list) keys.push_back(s.Str("DisplayName"));
    auto names = Localization(keys);

    for (auto& s : suits->list) {
        Suit out;
        string key = s.Str("DisplayName");
        out.name = names.count(key) ? names[key] : s.Str("Name");
        if (const Node* icon = s.Get("Icon")) out.icon = icon->Str("AssetPath");
        auto add = [&](const string& item) {
            if (!item.empty()) out.items.push_back(PathId(item));
        };
        add(s.Str("Item"));
        if (const Node* group = s.Get("VariantGroup")) {
            add(group->Str("Item"));
            if (const Node* vars = group->Get("Variants"))
                for (auto& v : vars->list) add(v.Str("Item"));
        }
        // a couple of Miles suits only say so in the icon name
        string who = s.Str("Name") + " " + s.Str("Item") + " " + out.icon;
        for (auto& c : who) c = (char)tolower((unsigned char)c);
        out.miles = who.find("miles") != string::npos;
        if (!out.items.empty()) g_suits.push_back(std::move(out));
    }
    Log("assets: %zu suits", g_suits.size());
    std::vector<uint64_t> all;
    for (auto& s : g_suits) all.push_back(s.items[0]);
    game::Watch(all);
    g_ready = true;
}
}  // namespace

namespace assets {
uint64_t ItemId(const char* path) { return PathId(path); }
void LoadAsync() { std::thread(Load).detach(); }
bool Ready() { return g_ready; }
bool Failed() { return g_failed; }
const std::vector<Suit>& Suits() { return g_suits; }
const std::vector<uint64_t>& Moves() { return g_moves; }

bool Icon(const std::string& path, std::vector<uint32_t>& pixels, int& w, int& h) {
    Bytes b = Asset(path);
    size_t base = 0;
    while (base + 4 < b.size() && At<uint32_t>(b, base) != 0x44415431) base += 4;
    auto s = Sections(b, base);
    if (!s.count(0x4EDE3593)) return false;
    size_t hdr = s[0x4EDE3593].off;
    uint32_t len = At<uint32_t>(b, hdr);
    w = At<uint16_t>(b, hdr + 12);
    h = At<uint16_t>(b, hdr + 14);
    int format = At<uint8_t>(b, hdr + 24);
    bool bc7 = format == 98 || format == 99, bc3 = format == 77 || format == 78, bc1 = format == 71 || format == 72;
    if (!(bc7 || bc3 || bc1) || w <= 0 || h <= 0 || w > 2048 || h > 2048 || (w | h) % 4 || len > b.size()) return false;
    int block = bc1 ? 8 : 16;
    if ((size_t)(w / 4) * (h / 4) * block > len) return false;
    const uint8_t* src = b.data() + b.size() - len;
    pixels.assign((size_t)w * h, 0);
    for (int y = 0; y < h; y += 4)
        for (int x = 0; x < w; x += 4, src += block) {
            uint8_t rgba[64];
            if (bc7) bcdec_bc7(src, rgba, 16);
            else if (bc3) bcdec_bc3(src, rgba, 16);
            else bcdec_bc1(src, rgba, 16);
            for (int i = 0; i < 16; ++i) {
                const uint8_t* p = rgba + 4 * i;
                pixels[(size_t)(y + i / 4) * w + x + i % 4] = 0xFF000000u | (p[0] << 16) | (p[1] << 8) | p[2];
            }
        }
    return true;
}
}  // namespace assets
