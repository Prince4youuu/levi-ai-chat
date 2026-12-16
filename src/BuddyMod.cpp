// Buddy Pack - client-side HUD companions with XP, evolution, daily tasks and (for rare ones) dialogue.
// Everything lives on the HUD layer: it works in any world or server because it never touches the game itself.
#include <android/log.h>
#include <jni.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include <stb_image.h>

#include <pl/Mod.hpp>
#include <pl/Input.hpp>
#include <pl/ModMenu.hpp>
#include <pl/ModMenuConfig.hpp>

namespace {

constexpr const char *kModuleId = "levi_buddy.module";
constexpr const char *kButtonId = "levi_buddy.btn_open";

using DrawCmd = pl::modmenu::DrawCommand;
using DrawType = pl::modmenu::DrawCommandType;
using CmdList = std::vector<DrawCmd>;

// ------------------------------------------------------------------ roster
struct Species {
  std::string name;
  int cat = 0;     // 0 animal, 1 creature, 2 hero, 3 chibi
  int rarity = 0;  // 0 common, 1 rare (talks!)
  uint32_t c1 = 0xFFFFFFFF, c2 = 0xFFFFFFFF, c3 = 0xFFFFFFFF;
  int shape = 0;
  std::string evo[3];
  std::string pic, picM; // your own picture (id of the normal and the mirrored image)
  int pw = 0, ph = 0;
};
const char *kCatName[6] = {"Animals", "Creatures", "Heroes", "Chibi", "Mythic", "Mine"};
const char *kSoundByShape[20] = {"Meow!", "Woof!", "Yip!", "*hop hop*", "*munch*", "Honk!", "*crackle*", "Blub!",
                                 "*rustle*", "Zap!", "Rawr!", "Boo~", "Hyah!", "Nya~", "Hmph.", "Fufu~", "Neigh~", "Neigh!", "Rawr!", "Roar!"};

uint32_t rgb(uint32_t v) { return 0xFF000000u | v; }
Species mk(const char *n, int cat, int rar, uint32_t a, uint32_t b, uint32_t c, int shape, const char *e1, const char *e2, const char *e3) {
  Species s;
  s.name = n; s.cat = cat; s.rarity = rar; s.c1 = rgb(a); s.c2 = rgb(b); s.c3 = rgb(c); s.shape = shape;
  s.evo[0] = e1; s.evo[1] = e2; s.evo[2] = e3;
  return s;
}
std::vector<Species> g_roster;

void buildRoster() {
  g_roster.clear();
  // animals
  g_roster.push_back(mk("Mochi", 0, 0, 0xF7E7CE, 0xFFFFFF, 0xF4A6B8, 0, "Kitten", "Mochi Cat", "Mochi Lord"));
  g_roster.push_back(mk("Biscuit", 0, 0, 0xD9A066, 0xFFF1D6, 0x8B5A2B, 1, "Puppy", "Biscuit Dog", "Biscuit Guardian"));
  g_roster.push_back(mk("Ember Fox", 0, 0, 0xF28C38, 0xFFF3E0, 0x5A2E12, 2, "Fox Kit", "Ember Fox", "Spirit Fox"));
  g_roster.push_back(mk("Cloud Bunny", 0, 0, 0xFFFFFF, 0xFFD6E0, 0xFFB3C6, 3, "Baby Bunny", "Cloud Bunny", "Moon Bunny"));
  g_roster.push_back(mk("Bamboo", 0, 0, 0xFFFFFF, 0xF2F2F2, 0x2B2B33, 4, "Cub", "Bamboo Panda", "Bamboo Sage"));
  g_roster.push_back(mk("Waddles", 0, 0, 0x2F3A5F, 0xFFFFFF, 0xFFA630, 5, "Chick", "Waddles", "Emperor Waddles"));
  // creatures (original designs)
  g_roster.push_back(mk("Flaminy", 1, 0, 0xFF6B3D, 0xFFD27A, 0xFFB000, 6, "Sparkling", "Flaminy", "Infernoth"));
  g_roster.push_back(mk("Aquaby", 1, 0, 0x4FA8F0, 0xD8F0FF, 0x2B6CC4, 7, "Droplet", "Aquaby", "Tidalord"));
  g_roster.push_back(mk("Leafling", 1, 0, 0x6CCB5F, 0xE6F9C8, 0x2E8B3E, 8, "Sprout", "Leafling", "Verdantis"));
  g_roster.push_back(mk("Sparkit", 1, 0, 0xFFD43B, 0xFFF3B0, 0x8A5A00, 9, "Zapling", "Sparkit", "Thunderking"));
  g_roster.push_back(mk("Starwyrm", 1, 1, 0x7C5CFF, 0xDCD2FF, 0xFFD94D, 10, "Wyrmling", "Starwyrm", "Cosmic Wyrm"));
  g_roster.push_back(mk("Voidling", 1, 1, 0x3B2A6B, 0xB69CFF, 0xFF6BD6, 11, "Wisp", "Voidling", "Void Sovereign"));
  // heroes (original)
  g_roster.push_back(mk("Captain Nova", 2, 0, 0x2F6BFF, 0xFFE2C4, 0xE63946, 12, "Rookie", "Captain Nova", "Nova Prime"));
  g_roster.push_back(mk("Shadow Ranger", 2, 0, 0x2B2D42, 0xFFE2C4, 0x8D99AE, 12, "Scout", "Shadow Ranger", "Night Warden"));
  g_roster.push_back(mk("Volt Striker", 2, 0, 0xFFC800, 0xFFE2C4, 0x1D3557, 12, "Spark", "Volt Striker", "Storm Striker"));
  g_roster.push_back(mk("Lady Blaze", 2, 1, 0xD62839, 0xFFE2C4, 0xFFB703, 12, "Ember", "Lady Blaze", "Phoenix Queen"));
  // chibi (original)
  g_roster.push_back(mk("Sakura", 3, 0, 0xFF9EBB, 0xFFFFFF, 0xFF7FA6, 13, "Student", "Sakura", "Sakura Idol"));
  g_roster.push_back(mk("Aoi", 3, 0, 0x6EA8FF, 0xFFFFFF, 0x3C6FE0, 15, "Student", "Aoi", "Aoi Star"));
  g_roster.push_back(mk("Kuro", 3, 0, 0x4A4E69, 0xFFFFFF, 0x22223B, 14, "Trainee", "Kuro", "Kuro Ace"));
  g_roster.push_back(mk("Luna", 3, 1, 0xB8A1FF, 0xFFFFFF, 0xE8E8FF, 13, "Dreamer", "Luna", "Moon Princess"));
  // mythic: unicorns and dragons
  g_roster.push_back(mk("Pixie Unicorn", 4, 0, 0xFFFFFF, 0xFFD6EC, 0xF9A8D4, 16, "Foal", "Pixie Unicorn", "Alicorn"));
  g_roster.push_back(mk("Ember Dragon", 4, 0, 0xEF4444, 0xFDE68A, 0xFFD166, 18, "Hatchling", "Ember Dragon", "Inferno Drake"));
  g_roster.push_back(mk("Frost Dragon", 4, 0, 0x7DD3FC, 0xE0F2FE, 0xBAE6FD, 18, "Frostling", "Frost Dragon", "Blizzard Drake"));
  g_roster.push_back(mk("Jade Dragon", 4, 0, 0x4ADE80, 0xDCFCE7, 0x15803D, 18, "Sprout Drake", "Jade Dragon", "Jade Emperor"));
  g_roster.push_back(mk("Rainbow Unicorn", 4, 1, 0xF3E8FF, 0xFFFFFF, 0xFF8AD8, 17, "Dream Foal", "Rainbow Unicorn", "Celestial Alicorn"));
  g_roster.push_back(mk("Galaxy Dragon", 4, 1, 0x6D28D9, 0xC4B5FD, 0xFBBF24, 18, "Star Hatchling", "Galaxy Dragon", "Cosmic Drake"));
  // ---- many more companions ----
  auto add = [](const char *n, int cat, int rar, uint32_t a, uint32_t b, uint32_t c, int shape) {
    g_roster.push_back(mk(n, cat, rar, a, b, c, shape, "Baby", n, (std::string("Super ") + n).c_str()));
  };
  add("Tabby", 0, 0, 0xE0A96D, 0xFFF3E0, 0x8B5A2B, 0); add("Shadow Cat", 0, 0, 0x3B3B4F, 0x7A7A99, 0xFFD43B, 0);
  add("Snow Cat", 0, 0, 0xFFFFFF, 0xFFE4EC, 0x9AD7FF, 0); add("Husky", 0, 0, 0x9AA5B1, 0xFFFFFF, 0x3B4252, 1);
  add("Golden Pup", 0, 0, 0xF2C46D, 0xFFF4D6, 0xB8832F, 1); add("Arctic Fox", 0, 0, 0xF5F9FF, 0xFFFFFF, 0x9BC4E8, 2);
  add("Silver Fox", 0, 0, 0xA7B0BE, 0xF0F3F8, 0x4A5060, 2); add("Honey Bunny", 0, 0, 0xF6D6A8, 0xFFF3DD, 0xE8A96B, 3);
  add("Night Bunny", 0, 0, 0x4A4A5A, 0x9A9AAA, 0xFF8FB1, 3); add("Red Panda", 0, 0, 0xD9622B, 0xFFE3C8, 0x3A2218, 4);
  add("Pink Penguin", 0, 0, 0xFFB3D1, 0xFFFFFF, 0xFF6FA8, 5); add("Duckling", 0, 0, 0xFFE066, 0xFFF7C2, 0xFF9F1C, 5);
  add("Frostling", 1, 0, 0xA5E8FF, 0xEFFFFF, 0x4FB3E8, 7); add("Lava Imp", 1, 0, 0xC2410C, 0xFDBA74, 0xFACC15, 6);
  add("Mossling", 1, 0, 0x84CC16, 0xECFCCB, 0x3F6212, 8); add("Zapkit", 1, 0, 0xFDE047, 0xFEF9C3, 0x7C3AED, 9);
  add("Pinkpuff", 1, 0, 0xFBCFE8, 0xFFF1F8, 0xF472B6, 7); add("Shade Wisp", 1, 1, 0x1E1B4B, 0x818CF8, 0xF0ABFC, 11);
  add("Solar Chick", 1, 1, 0xFB923C, 0xFEF3C7, 0xDC2626, 6);
  add("Steel Knight", 2, 0, 0x9CA3AF, 0xFFE2C4, 0x2563EB, 12); add("Jade Hawk", 2, 0, 0x16A34A, 0xFFE2C4, 0xFDE047, 12);
  add("Pink Spark", 2, 0, 0xEC4899, 0xFFE2C4, 0xFDE047, 12); add("Crimson Bolt", 2, 0, 0xDC2626, 0xFFE2C4, 0xFDE047, 12);
  add("Midnight Mage", 2, 1, 0x4C1D95, 0xFFE2C4, 0xFBBF24, 12); add("Star Guardian", 2, 1, 0x1D4ED8, 0xFFE2C4, 0xF8FAFC, 12);
  add("Mika", 3, 0, 0xF9A8D4, 0xFFFFFF, 0x7DD3FC, 13); add("Yuki", 3, 0, 0xBFDBFE, 0xFFFFFF, 0xF1F5F9, 15);
  add("Ren", 3, 0, 0x64748B, 0xFFFFFF, 0xEF4444, 14); add("Hikari", 3, 0, 0xFDE68A, 0xFFFFFF, 0xFACC15, 13);
  add("Mei", 3, 0, 0xBBF7D0, 0xFFFFFF, 0x22C55E, 15); add("Rin", 3, 1, 0xC4B5FD, 0xFFFFFF, 0x7C3AED, 14);
  add("Sora", 3, 1, 0xBAE6FD, 0xFFFFFF, 0x38BDF8, 13);
  add("Moon Unicorn", 4, 0, 0xE0E7FF, 0xFFFFFF, 0x818CF8, 16); add("Peach Unicorn", 4, 0, 0xFFE4D6, 0xFFFFFF, 0xFDBA74, 16);
  add("Sun Dragon", 4, 0, 0xFBBF24, 0xFEF3C7, 0xEA580C, 18); add("Sakura Dragon", 4, 0, 0xF9A8D4, 0xFFF1F8, 0xBE185D, 18);
  add("Storm Dragon", 4, 0, 0x475569, 0xCBD5E1, 0xFACC15, 18); add("Shadow Dragon", 4, 1, 0x1F2937, 0x9CA3AF, 0xEF4444, 18);
  // user roster: buddies.txt   name|category 0-3|rarity 0-1|body hex|belly hex|accent hex|shape 0-15
}
void loadCustom(const std::string &dir) {
  std::ifstream f(dir + "/buddies.txt");
  std::string line;
  while (std::getline(f, line)) {
    std::vector<std::string> p;
    size_t a = 0;
    while (true) {
      const size_t b = line.find('|', a);
      if (b == std::string::npos) { p.push_back(line.substr(a)); break; }
      p.push_back(line.substr(a, b - a));
      a = b + 1;
    }
    if (p.size() < 7 || p[0].empty()) continue;
    auto hx = [](const std::string &s) { std::string t = s; if (!t.empty() && t[0] == '#') t.erase(0, 1); return static_cast<uint32_t>(std::strtoul(t.c_str(), nullptr, 16) & 0xFFFFFF); };
    Species s = mk(p[0].substr(0, 14).c_str(), std::clamp(std::atoi(p[1].c_str()), 0, 5), std::clamp(std::atoi(p[2].c_str()), 0, 1),
                   hx(p[3]), hx(p[4]), hx(p[5]), std::clamp(std::atoi(p[6].c_str()), 0, 19), "Baby", p[0].substr(0, 14).c_str(), "Legend");
    g_roster.push_back(s);
  }
}

// Your own pictures: put .png / .jpg files into the "pics" folder next to buddies.txt. Each one becomes a buddy in the "Mine" tab.
void loadPics(const std::string &dir) {
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path pd = fs::path(dir) / "pics";
  fs::create_directories(pd, ec);
  int n = 0;
  for (const auto &e : fs::directory_iterator(pd, ec)) {
    if (n >= 24) break;
    std::string ext = e.path().extension().string();
    for (char &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext != ".png" && ext != ".jpg" && ext != ".jpeg") continue;
    std::ifstream f(e.path(), std::ios::binary);
    std::string data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (data.empty() || data.size() > 12u * 1024u * 1024u) continue;
    int w = 0, h = 0, comp = 0;
    unsigned char *raw = stbi_load_from_memory(reinterpret_cast<const unsigned char *>(data.data()), static_cast<int>(data.size()), &w, &h, &comp, 4);
    if (!raw || w < 4 || h < 4) { if (raw) stbi_image_free(raw); continue; }
    const int m = std::max(w, h), tw = std::max(4, w * std::min(m, 256) / m), th = std::max(4, h * std::min(m, 256) / m);
    std::vector<unsigned char> px(static_cast<size_t>(tw) * static_cast<size_t>(th) * 4), mx(px.size());
    for (int y = 0; y < th; ++y)
      for (int x = 0; x < tw; ++x) {
        const unsigned char *src = raw + (static_cast<size_t>(y * h / th) * static_cast<size_t>(w) + static_cast<size_t>(x * w / tw)) * 4;
        for (size_t k = 0; k < 4; ++k) {
          px[(static_cast<size_t>(y) * static_cast<size_t>(tw) + static_cast<size_t>(x)) * 4 + k] = src[k];
          mx[(static_cast<size_t>(y) * static_cast<size_t>(tw) + static_cast<size_t>(tw - 1 - x)) * 4 + k] = src[k];
        }
      }
    stbi_image_free(raw);
    Species sp;
    sp.name = e.path().stem().string().substr(0, 14);
    sp.cat = 5; sp.rarity = 0; sp.shape = 13;
    sp.c1 = sp.c2 = sp.c3 = 0xFFFFFFFFu;
    sp.evo[0] = "Baby"; sp.evo[1] = sp.name; sp.evo[2] = "Legend";
    sp.pic = "buddy.pic." + std::to_string(n); sp.picM = sp.pic + ".m";
    sp.pw = tw; sp.ph = th;
    if (pl::modmenu::registerImage(sp.pic, px, tw, th) && pl::modmenu::registerImage(sp.picM, mx, tw, th)) { g_roster.push_back(sp); ++n; }
  }
}

// ------------------------------------------------------------------ state (ONE mutex; every helper below assumes it is held)
std::mutex g_m;
std::string g_dir;
std::atomic<bool> g_enabled{false}, g_shutting{false};
std::thread g_ticker;
bool g_panel = false;
int g_tab = 0, g_cat = 0, g_page = 0;
std::map<std::string, int> g_xp;
std::string g_active = "Mochi";
float g_posX = 0.12f, g_posY = 0.62f;
float g_curX = 0.12f, g_curY = 0.62f, g_tgtX = 0.12f;
int g_face = 1;
bool g_moving = false, g_dragging = false;
double g_restUntil = 0, g_nextWander = 0, g_lastAction = 0;
int g_scale = 1;
bool g_talk = true, g_bar = true;
double g_joy = 60.0, g_nextDance = 0, g_nextSad = 0; // happiness 0..100
void addJoy(double d) { g_joy = std::clamp(g_joy + d, 0.0, 100.0); }
int g_tasksDone = 0, g_totalPlayMin = 0;
long g_day = 0;
struct Task { int kind = 0, target = 1, reward = 10, progress = 0; bool claimed = false; int var = 0; };
int g_server = 0, g_anchor = 0, g_view = 1;
JavaVM *g_vm = nullptr;
int g_volume = 70;
bool g_voiceOn = true;
std::atomic<bool> g_voiceBusy{false};
const char *kServerName[7] = {"Single-player", "Hive", "CubeCraft", "Lifeboat", "NetherGames", "Galaxite", "Other server"};
const char *kModes[7][5] = {
    {"a small house", "a cave", "diamonds", "an animal farm", "a new biome"},
    {"BedWars", "SkyWars", "Murder Mystery", "Treasure Wars", "Just Build"},
    {"EggWars", "SkyWars", "Lucky Islands", "KitPvP", "Parkour"},
    {"Survival Games", "BedWars", "SkyWars", "Murder Mystery", "Build Battle"},
    {"BedWars", "SkyWars", "Duels", "Practice", "Parkour"},
    {"Bedwars", "Skywars", "Bridge", "Parkour", "a minigame"},
    {"a minigame", "a PvP game", "a build game", "a parkour map", "a survival game"}};
Task g_tasks[4];
double g_playSec = 0, g_sessionSec = 0, g_dayPlaySec = 0;
std::string g_bubble;
double g_bubbleUntil = 0, g_nextTalk = 0, g_hopUntil = 0, g_blinkAt = 0, g_nextStar = 0, g_starUntil = 0;
float g_starX = 0, g_starY = 0;
std::string g_toast;
double g_toastUntil = 0;
int g_feedsToday = 0;

double nowS() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
uint32_t rng() {
  static uint32_t s = static_cast<uint32_t>(std::time(nullptr)) | 1u;
  s ^= s << 13; s ^= s >> 17; s ^= s << 5;
  return s;
}

int findSpecies(const std::string &n) {
  for (size_t i = 0; i < g_roster.size(); ++i) if (g_roster[i].name == n) return static_cast<int>(i);
  return 0;
}
int levelOf(int xp) { return std::min(30, 1 + static_cast<int>(std::sqrt(std::max(0, xp) / 5.0))); }
int xpAtLevel(int l) { return 5 * (l - 1) * (l - 1); }
int stageOfLevel(int l) { return l >= 20 ? 2 : l >= 10 ? 1 : 0; }
bool unlocked(const Species &s) { return s.rarity == 0 || g_tasksDone >= 5; }
Species &activeSp() { return g_roster[static_cast<size_t>(findSpecies(g_active))]; }
int xpOf(const std::string &n) { auto it = g_xp.find(n); return it == g_xp.end() ? 0 : it->second; }

void saveState() {
  if (g_dir.empty()) return;
  std::ofstream f(g_dir + "/state.txt", std::ios::trunc);
  f << "active=" << g_active << "\nposx=" << g_posX << "\nposy=" << g_posY << "\nscale=" << g_scale << "\ntalk=" << g_talk
    << "\nserver=" << g_server << "\nanchor=" << g_anchor << "\njoy=" << g_joy << "\nview=" << g_view << "\nvoiceOn=" << g_voiceOn << "\nvolume=" << g_volume << "\nbar=" << g_bar << "\ntasksDone=" << g_tasksDone << "\ntotalPlay=" << g_totalPlayMin << "\nday=" << g_day
    << "\nfeeds=" << g_feedsToday << "\ndaySec=" << static_cast<long>(g_dayPlaySec) << "\n";
  for (int i = 0; i < 4; ++i) f << "t" << i << "=" << g_tasks[i].kind << "," << g_tasks[i].target << "," << g_tasks[i].reward << "," << g_tasks[i].progress << "," << g_tasks[i].claimed << "," << g_tasks[i].var << "\n";
  for (const auto &kv : g_xp) f << "xp." << kv.first << "=" << kv.second << "\n";
}
void loadState() {
  std::ifstream f(g_dir + "/state.txt");
  std::string line;
  while (std::getline(f, line)) {
    const size_t e = line.find('=');
    if (e == std::string::npos) continue;
    const std::string k = line.substr(0, e), v = line.substr(e + 1);
    if (k == "active") g_active = v;
    else if (k == "posx") g_posX = std::clamp(static_cast<float>(std::atof(v.c_str())), 0.0f, 0.95f);
    else if (k == "posy") g_posY = std::clamp(static_cast<float>(std::atof(v.c_str())), 0.0f, 0.95f);
    else if (k == "scale") g_scale = std::clamp(std::atoi(v.c_str()), 0, 2);
    else if (k == "talk") g_talk = v == "1";
    else if (k == "bar") g_bar = v == "1";
    else if (k == "joy") g_joy = std::clamp(std::atof(v.c_str()), 0.0, 100.0);
    else if (k == "server") g_server = std::clamp(std::atoi(v.c_str()), 0, 6);
    else if (k == "voiceOn") g_voiceOn = v == "1";
    else if (k == "volume") g_volume = std::clamp(std::atoi(v.c_str()), 0, 100);
    else if (k == "view") g_view = std::clamp(std::atoi(v.c_str()), 0, 1);
    else if (k == "anchor") g_anchor = std::clamp(std::atoi(v.c_str()), 0, 2);
    else if (k == "tasksDone") g_tasksDone = std::atoi(v.c_str());
    else if (k == "totalPlay") g_totalPlayMin = std::atoi(v.c_str());
    else if (k == "day") g_day = std::atol(v.c_str());
    else if (k == "feeds") g_feedsToday = std::atoi(v.c_str());
    else if (k == "daySec") g_dayPlaySec = std::atof(v.c_str());
    else if (k.size() == 2 && k[0] == 't' && k[1] >= '0' && k[1] <= '3') {
      Task &t = g_tasks[k[1] - '0'];
      int a = 0, b = 0, c = 0, d = 0, g = 0, h = 0;
      const int n = std::sscanf(v.c_str(), "%d,%d,%d,%d,%d,%d", &a, &b, &c, &d, &g, &h);
      if (n >= 5) { t.kind = a; t.target = std::max(1, b); t.reward = c; t.progress = d; t.claimed = g != 0; t.var = n >= 6 ? h : 0; }
    } else if (k.rfind("xp.", 0) == 0) g_xp[k.substr(3)] = std::atoi(v.c_str());
  }
}

long todayId() {
  std::time_t t = std::time(nullptr);
  std::tm lt{};
  localtime_r(&t, &lt);
  return static_cast<long>(lt.tm_year) * 1000 + lt.tm_yday;
}
// Task kinds: 0 check-in, 1 play minutes, 2 pet, 3 feed, 4 long session, 5 catch stars
void makeServerTask(long day, bool keepClaimed) {
  if (keepClaimed && g_tasks[2].claimed) return;
  uint32_t seed = static_cast<uint32_t>(day) * 2246822519u + static_cast<uint32_t>(g_server) * 3266489917u + 7u;
  seed = seed * 1664525u + 1013904223u;
  const int tmpl = static_cast<int>((seed >> 16) % 4);
  seed = seed * 1664525u + 1013904223u;
  const int mode = static_cast<int>((seed >> 16) % 5);
  const int rew[4] = {50, 35, 45, 30};
  g_tasks[2] = {6, 1, rew[tmpl], 0, false, tmpl * 8 + mode};
}
void makeTasks(long day) {
  g_day = day;
  g_feedsToday = 0;
  g_dayPlaySec = 0;
  uint32_t seed = static_cast<uint32_t>(day) * 2654435761u;
  auto pick = [&](int n) { seed = seed * 1664525u + 1013904223u; return static_cast<int>((seed >> 16) % static_cast<uint32_t>(n)); };
  g_tasks[0] = {0, 1, 15, 0, false, 0};
  const int pm[3] = {10, 20, 30}, pr[3] = {30, 50, 80};
  const int a = pick(3);
  g_tasks[1] = {1, pm[a], pr[a], 0, false, 0};
  makeServerTask(day, false);
  const int k = pick(4);
  if (k == 0) { const int pt[2] = {10, 25}, prr[2] = {20, 40}; const int b = pick(2); g_tasks[3] = {2, pt[b], prr[b], 0, false, 0}; }
  else if (k == 1) { const int c = pick(2); const int ft[2] = {1, 2}, fr[2] = {15, 25}; g_tasks[3] = {3, ft[c], fr[c], 0, false, 0}; }
  else if (k == 2) { const int c = pick(3); const int st[3] = {30, 45, 60}, sr[3] = {40, 60, 90}; g_tasks[3] = {4, st[c], sr[c], 0, false, 0}; }
  else g_tasks[3] = {5, 3, 40, 0, false, 0};
}


// ------------------------------------------------------------------ voices (synthesised blips, no audio files)

struct VoiceStyle { float f0; float glide; float vib; float noise; float len; int harm; };
VoiceStyle styleFor(const Species &sp) {
  switch (sp.shape) {
    case 0: return {560, 0.35f, 5, 0.0f, 0.34f, 3};   // meow
    case 1: return {230, -0.5f, 0, 0.25f, 0.16f, 4};  // woof
    case 2: return {760, 0.4f, 4, 0.0f, 0.18f, 3};    // yip
    case 3: return {980, 0.25f, 8, 0.0f, 0.12f, 2};   // squeak
    case 4: return {380, -0.2f, 3, 0.1f, 0.26f, 3};
    case 5: return {640, -0.15f, 6, 0.1f, 0.22f, 4};  // honk
    case 6: return {420, -0.3f, 9, 0.35f, 0.28f, 5};  // crackle
    case 7: return {700, 0.5f, 12, 0.0f, 0.20f, 2};   // blub
    case 8: return {520, 0.2f, 7, 0.1f, 0.18f, 3};
    case 9: return {880, 0.6f, 20, 0.2f, 0.14f, 4};   // zap
    case 10: return {300, -0.4f, 5, 0.2f, 0.4f, 5};
    case 11: return {460, 0.3f, 14, 0.0f, 0.36f, 2};  // ghost
    case 12: return {170, -0.2f, 2, 0.12f, 0.24f, 5}; // hero (lower)
    case 13: return {820, 0.3f, 5, 0.0f, 0.22f, 3};   // chibi girl
    case 14: return {300, -0.1f, 3, 0.05f, 0.22f, 4}; // chibi boy-ish
    case 15: return {740, 0.25f, 6, 0.0f, 0.24f, 3};
    case 16: case 17: return {640, 0.7f, 10, 0.05f, 0.5f, 4}; // whinny
    case 18: case 19: return {140, -0.3f, 4, 0.35f, 0.42f, 6}; // dragon growl
    default: return {600, 0.2f, 5, 0.0f, 0.2f, 3};
  }
}
// appends one blip to pcm
void blip(std::vector<int16_t> &pcm, float f0, float glide, float vib, float noise, float len, int harm, float amp, uint32_t &rs) {
  const int sr = 22050;
  const int n = static_cast<int>(len * sr);
  double ph = 0;
  for (int i = 0; i < n; ++i) {
    const float x = static_cast<float>(i) / static_cast<float>(n);
    const float f = f0 * (1.0f + glide * (x < 0.5f ? x * 2 : 2 - x * 2) * 0.5f) * (1.0f + 0.03f * std::sin(6.2831853f * vib * x * len));
    ph += 6.2831853 * static_cast<double>(f) / sr;
    float v = 0;
    for (int h = 1; h <= harm; ++h) v += std::sin(static_cast<float>(ph) * static_cast<float>(h)) / static_cast<float>(h * h);
    rs = rs * 1664525u + 1013904223u;
    v += noise * (static_cast<float>(rs >> 16) / 32768.0f - 1.0f);
    const float env = std::min(1.0f, x * 14.0f) * std::pow(1.0f - x, 1.4f);
    pcm.push_back(static_cast<int16_t>(std::clamp(v * env * amp * 14000.0f, -30000.0f, 30000.0f)));
  }
}
void writeWav(const std::string &path, const std::vector<int16_t> &pcm) {
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  const uint32_t sr = 22050, dataLen = static_cast<uint32_t>(pcm.size() * 2), riff = 36 + dataLen, br = sr * 2;
  const uint16_t fmt = 1, ch = 1, ba = 2, bits = 16;
  const uint32_t sixteen = 16;
  f.write("RIFF", 4); f.write(reinterpret_cast<const char *>(&riff), 4); f.write("WAVEfmt ", 8);
  f.write(reinterpret_cast<const char *>(&sixteen), 4); f.write(reinterpret_cast<const char *>(&fmt), 2); f.write(reinterpret_cast<const char *>(&ch), 2);
  f.write(reinterpret_cast<const char *>(&sr), 4); f.write(reinterpret_cast<const char *>(&br), 4);
  f.write(reinterpret_cast<const char *>(&ba), 2); f.write(reinterpret_cast<const char *>(&bits), 2);
  f.write("data", 4); f.write(reinterpret_cast<const char *>(&dataLen), 4);
  f.write(reinterpret_cast<const char *>(pcm.data()), static_cast<std::streamsize>(dataLen));
}
void playWav(const std::string &path, float vol) {
  if (!g_vm) return;
  JNIEnv *env = nullptr;
  bool at = false;
  const jint st = g_vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6);
  if (st == JNI_EDETACHED) {
#ifdef __ANDROID__
    if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
#else
    if (g_vm->AttachCurrentThread(reinterpret_cast<void **>(&env), nullptr) != JNI_OK) return;
#endif
    at = true;
  } else if (st != JNI_OK || !env) return;
  env->PushLocalFrame(32);
  auto clr = [&]() { if (env->ExceptionCheck()) env->ExceptionClear(); };
  jclass mpc = env->FindClass("android/media/MediaPlayer");
  clr();
  if (mpc) {
    jmethodID ctor = env->GetMethodID(mpc, "<init>", "()V");
    jmethodID setDS = env->GetMethodID(mpc, "setDataSource", "(Ljava/lang/String;)V");
    jmethodID prep = env->GetMethodID(mpc, "prepare", "()V");
    jmethodID start = env->GetMethodID(mpc, "start", "()V");
    jmethodID stop = env->GetMethodID(mpc, "stop", "()V");
    jmethodID rel = env->GetMethodID(mpc, "release", "()V");
    jmethodID isPl = env->GetMethodID(mpc, "isPlaying", "()Z");
    jmethodID setVol = env->GetMethodID(mpc, "setVolume", "(FF)V");
    clr();
    jobject mp = ctor ? env->NewObject(mpc, ctor) : nullptr;
    clr();
    if (mp && setDS && prep && start && stop && rel && isPl) {
      env->CallVoidMethod(mp, setDS, env->NewStringUTF(path.c_str()));
      bool ok = !env->ExceptionCheck();
      clr();
      if (ok) { env->CallVoidMethod(mp, prep); ok = !env->ExceptionCheck(); clr(); }
      if (ok && setVol) { env->CallVoidMethod(mp, setVol, static_cast<double>(vol), static_cast<double>(vol)); clr(); }
      if (ok) { env->CallVoidMethod(mp, start); ok = !env->ExceptionCheck(); clr(); }
      if (ok) {
        for (int i = 0; i < 120 && !g_shutting.load(); ++i) {
          std::this_thread::sleep_for(std::chrono::milliseconds(50));
          const jboolean p = env->CallBooleanMethod(mp, isPl);
          if (env->ExceptionCheck()) { env->ExceptionClear(); break; }
          if (!p) break;
        }
        env->CallVoidMethod(mp, stop);
        clr();
      }
      env->CallVoidMethod(mp, rel);
      clr();
    }
  }
  env->PopLocalFrame(nullptr);
  if (at) g_vm->DetachCurrentThread();
}
// kind: 0 pet, 1 talk (text drives the babble), 2 level up, 3 evolve, 4 task done
void voice(const Species &sp, int kind, const std::string &text) {
  if (!g_voiceOn || g_volume <= 0 || g_dir.empty() || g_shutting.load()) return;
  if (g_voiceBusy.exchange(true)) return;
  const VoiceStyle vs = styleFor(sp);
  const std::string path = g_dir + "/voice.wav";
  const float vol = static_cast<float>(g_volume) / 100.0f;
  const bool rare = sp.rarity == 1;
  std::thread([vs, kind, text, path, vol, rare]() {
    std::vector<int16_t> pcm;
    uint32_t rs = static_cast<uint32_t>(std::time(nullptr)) | 1u;
    auto gap = [&](float sec) { pcm.insert(pcm.end(), static_cast<size_t>(sec * 22050), 0); };
    if (kind == 0) {
      blip(pcm, vs.f0, vs.glide, vs.vib, vs.noise, vs.len, vs.harm, 1.0f, rs);
    } else if (kind == 1) {
      const size_t nb = std::min<size_t>(16, std::max<size_t>(3, text.size() / 3));
      for (size_t i = 0; i < nb; ++i) {
        rs = rs * 1664525u + 1013904223u;
        const float k = 0.8f + static_cast<float>(rs >> 20 & 255) / 255.0f * (rare ? 0.55f : 0.4f);
        blip(pcm, vs.f0 * k, vs.glide * 0.5f, vs.vib * 0.5f, vs.noise * 0.5f, 0.07f + 0.03f * static_cast<float>(i % 2), vs.harm, 0.8f, rs);
        gap(0.03f);
      }
    } else {
      const float steps[5] = {1.0f, 1.25f, 1.5f, 2.0f, 2.5f};
      const int n = kind == 3 ? 5 : kind == 2 ? 4 : 2;
      for (int i = 0; i < n; ++i) { blip(pcm, vs.f0 * 1.4f * steps[i], 0.1f, 4, 0.0f, 0.12f, 2, 0.9f, rs); gap(0.015f); }
    }
    writeWav(path, pcm);
    playWav(path, vol);
    g_voiceBusy = false;
  }).detach();
}

// ------------------------------------------------------------------ talking
void say(const std::string &text, double secs = 5.0) {
  g_bubble = text;
  g_bubbleUntil = nowS() + secs;
  voice(activeSp(), 1, text);
}
std::string timeFlavour() {
  std::time_t t = std::time(nullptr);
  std::tm lt{};
  localtime_r(&t, &lt);
  return lt.tm_hour < 5 ? "night" : lt.tm_hour < 12 ? "morning" : lt.tm_hour < 17 ? "day" : lt.tm_hour < 21 ? "evening" : "night";
}
// ctx: 0 idle, 1 tap, 2 level up, 3 evolve, 4 task done, 5 hello, 6 long session, 7 fed
void speak(int ctx) {
  if (!g_talk) return;
  const Species &sp = activeSp();
  if (sp.rarity == 0) {
    if (ctx == 3) say("Whoa! I evolved into " + sp.evo[std::min(2, stageOfLevel(levelOf(xpOf(sp.name))))] + "!", 6);
    else if (ctx == 2) say("Level up!", 4);
    else if (ctx == 1 || ctx == 7 || ctx == 0) say(kSoundByShape[sp.shape % 20], 2.5);
    return;
  }
  static const char *idle[5][6] = {
      {"The world smells like adventure!", "Can we find something shiny?", "I will guard you, always.", "My tail wiggles when you are near.", "Did you hear that? Just the wind.", "Snack break soon?"},
      {"My spark feels stronger today!", "I sense strange energy around.", "Let us train together!", "Evolution is only the beginning.", "The stars hum when you play.", "Stay close, partner."},
      {"A hero never gives up!", "Evil does not sleep, but neither do we.", "Stand tall, the team is with you.", "I have your back.", "Today we protect the world.", "Courage is a choice."},
      {"Ehehe, you are doing great!", "Let us do our best together!", "I made a little wish for you.", "Do not forget to smile!", "This is such a fun adventure!", "Ganbatte, partner!"},
      {"Magic sparkles follow me everywhere!", "Dragons are loyal... especially to you.", "Shall we fly above the clouds?", "I can smell treasure nearby!", "Make a wish on a shooting star!", "Together we are unstoppable!"}};
  static const char *tail[5] = {" *wags*", " *sparkles*", " Justice!", " Nya~", " *magic sparkle*"};
  std::string n = sp.name;
  const std::string tf = timeFlavour();
  switch (ctx) {
    case 0: {
      if (tf == "night" && rng() % 3 == 0) say(std::string("It is late... get some rest soon, ok?") + tail[std::min(sp.cat, 4)], 6);
      else if (tf == "morning" && rng() % 3 == 0) say(std::string("Good morning! Ready for today?") + tail[std::min(sp.cat, 4)], 6);
      else say(idle[std::min(sp.cat, 4)][rng() % 6], 6);
      break;
    }
    case 1: say(std::string("Hehe, that tickles!") + tail[std::min(sp.cat, 4)], 4); break;
    case 2: say("Level up! I feel so strong now!", 5); break;
    case 3: say("Look at me! I evolved into " + sp.evo[std::min(2, stageOfLevel(levelOf(xpOf(sp.name))))] + "!", 7); break;
    case 4: say(std::string("Task complete! You are amazing!") + tail[std::min(sp.cat, 4)], 5); break;
    case 5: say("Welcome back! I missed you, " + std::string("partner") + "!", 5); break;
    case 6: say("You have played a long time. Stretch and drink water!", 7); break;
    default: say(std::string("Yum! Thank you!") + tail[std::min(sp.cat, 4)], 4); break;
  }
}

void toast(const std::string &t) { g_toast = t; g_toastUntil = nowS() + 3.5; }

void addXp(int amount) {
  Species &sp = activeSp();
  const int before = levelOf(xpOf(sp.name));
  g_xp[sp.name] = xpOf(sp.name) + amount;
  const int after = levelOf(xpOf(sp.name));
  if (after > before) {
    if (stageOfLevel(after) > stageOfLevel(before)) { speak(3); voice(sp, 3, ""); toast(sp.name + " evolved into " + sp.evo[stageOfLevel(after)] + "!"); }
    else { speak(2); voice(sp, 2, ""); toast(sp.name + " reached level " + std::to_string(after) + "!"); }
  }
}

void progress(int kind, int amount) {
  for (Task &t : g_tasks) if (t.kind == kind && !t.claimed && t.progress < t.target) t.progress = std::min(t.target, t.progress + amount);
}
void claim(int i) {
  Task &t = g_tasks[i];
  if (t.claimed || t.progress < t.target) return;
  t.claimed = true;
  ++g_tasksDone;
  addJoy(15);
  addXp(t.reward);
  speak(4);
  voice(activeSp(), 4, "");
  toast("+" + std::to_string(t.reward) + " XP for " + activeSp().name);
  saveState();
}
std::string taskText(const Task &t) {
  switch (t.kind) {
    case 0: return "Open the Tasks page (daily check-in)";
    case 1: return "Play for " + std::to_string(t.target) + " minutes";
    case 2: return "Pet your buddy " + std::to_string(t.target) + " times";
    case 3: return "Feed your buddy " + std::to_string(t.target) + " time" + (t.target > 1 ? "s" : "");
    case 4: return "Stay in one session for " + std::to_string(t.target) + " min";
    case 6: {
      const char *m = kModes[g_server][t.var % 8 % 5];
      switch (t.var / 8) {
        case 0: return g_server == 0 ? std::string("Build ") + m : std::string("Win a game of ") + m;
        case 1: return g_server == 0 ? std::string("Find ") + m : std::string("Play 3 rounds of ") + m;
        case 2: return g_server == 0 ? std::string("Explore ") + m : std::string("Get 3 kills in ") + m;
        default: return g_server == 0 ? std::string("Visit ") + m : std::string("Play ") + m + " with a friend";
      }
    }
    default: return "Catch " + std::to_string(t.target) + " shooting stars";
  }
}

// ------------------------------------------------------------------ drawing helpers
void dRect(CmdList &v, float x, float y, float w, float h, float rad, uint32_t col) {
  DrawCmd c; c.type = DrawType::RectFilled; c.x = x; c.y = y; c.w = w; c.h = h; c.x3 = rad; c.color = col; v.push_back(std::move(c));
}
void dCircle(CmdList &v, float x, float y, float r, uint32_t col) {
  DrawCmd c; c.type = DrawType::CircleFilled; c.x = x; c.y = y; c.size = r; c.color = col; v.push_back(std::move(c));
}
void dTri(CmdList &v, float x1, float y1, float x2, float y2, float x3, float y3, uint32_t col) {
  DrawCmd c; c.type = DrawType::TriangleFilled; c.x = x1; c.y = y1; c.w = x2; c.h = y2; c.x3 = x3; c.y3 = y3; c.color = col; v.push_back(std::move(c));
}
void dText(CmdList &v, float x, float y, float size, uint32_t col, const std::string &t, float align = 0.0f) {
  DrawCmd c; c.type = DrawType::Text; c.x = x; c.y = y; c.size = size; c.color = col; c.text = t; c.w = align; v.push_back(std::move(c));
}
struct Rect {
  float x = 0, y = 0, w = 0, h = 0;
  bool has(float px, float py) const { return px >= x && px <= x + w && py >= y && py <= y + h; }
};
uint32_t shade(uint32_t c, float k) {
  auto ch = [&](int sh) { return static_cast<uint32_t>(std::clamp(static_cast<float>((c >> sh) & 255) * k, 0.0f, 255.0f)); };
  return 0xFF000000u | (ch(16) << 16) | (ch(8) << 8) | ch(0);
}
uint32_t alphaOf(uint32_t c, int a) { return (static_cast<uint32_t>(a) << 24) | (c & 0xFFFFFFu); }
void softShadow(CmdList &v, float x, float y, float w, float h, float rad) {
  for (int i = 4; i >= 1; --i)
    dRect(v, x - static_cast<float>(i) * 3.0f, y - static_cast<float>(i) * 3.0f + 7.0f, w + static_cast<float>(i) * 6.0f,
          h + static_cast<float>(i) * 6.0f, rad + static_cast<float>(i) * 3.0f, 0x12000000u);
}
void button(CmdList &v, const Rect &r, uint32_t bg, const std::string &label, float size = 15) {
  const float rad = std::min(r.h / 2, 16.0f);
  dRect(v, r.x, r.y + 3, r.w, r.h, rad, 0x55000000u);                           // drop shadow
  dRect(v, r.x, r.y, r.w, r.h, rad, bg);
  dRect(v, r.x + 2, r.y + 2, r.w - 4, r.h * 0.42f, rad * 0.8f, 0x1EFFFFFFu);     // soft gloss on the top half
  dText(v, r.x + r.w / 2 + 1, r.y + r.h / 2 + size * 0.35f + 1, size, 0x66000000u, label, -2.0f);
  dText(v, r.x + r.w / 2, r.y + r.h / 2 + size * 0.35f, size, 0xFFFFFFFFu, label, -2.0f);
}

// A chibi buddy built from simple shapes. (cx, cy) = centre of the figure, s = size in px.
// emo 0 normal, 1 happy, 2 sleepy.  stage 0..2 adds accessories.
void drawBuddy(CmdList &v, float cx, float cy, float s, const Species &sp, int stage, double t, int emo, float hop, float walk = 0.0f, int face = 1) {
  s *= 1.0f + 0.08f * static_cast<float>(stage);
  cy += static_cast<float>(std::sin(t * 2.2)) * 0.018f * s - hop * s;
  if (walk > 0.0f) cy -= std::fabs(static_cast<float>(std::sin(t * 11.0))) * 0.075f * s;
  const uint32_t body = sp.c1, belly = sp.c2, acc = sp.c3, dark = 0xFF2A2233u;
  const bool chibi = sp.cat == 3, hero = sp.cat == 2;
  const uint32_t skin = 0xFFFFE0C8u;
  const uint32_t headCol = (chibi || hero) ? skin : body;
  const float fl = face < 0 ? -1.0f : 1.0f;
  const float lean = walk * (0.035f * fl + 0.025f * static_cast<float>(std::sin(t * 11.0)));
  auto R = [&](float x0, float y0, float x1, float y1, float rad, uint32_t col) {
    const float a = (fl > 0 ? x0 : -x1) + lean, b = (fl > 0 ? x1 : -x0) + lean;
    dRect(v, cx + a * s, cy + y0 * s, (b - a) * s, (y1 - y0) * s, rad * s, col);
  };
  auto C = [&](float x, float y, float r, uint32_t col) { dCircle(v, cx + (x * fl + lean) * s, cy + y * s, r * s, col); };
  auto T = [&](float x1, float y1, float x2, float y2, float x3, float y3, uint32_t col) {
    dTri(v, cx + (x1 * fl + lean) * s, cy + y1 * s, cx + (x2 * fl + lean) * s, cy + y2 * s, cx + (x3 * fl + lean) * s, cy + y3 * s, col);
  };
  const float step = static_cast<float>(std::sin(t * 11.0)) * walk;
  const float wag = static_cast<float>(std::sin(t * 4.0)) * 0.05f;
  if (!sp.pic.empty()) { // your own picture: bounce, squash and sway so it looks alive
    const float ar = static_cast<float>(sp.pw) / static_cast<float>(std::max(1, sp.ph));
    float hh = s * 1.15f, ww = hh * ar;
    if (ww > s * 1.4f) { ww = s * 1.4f; hh = ww / ar; }
    const float bounce = walk > 0.0f ? std::fabs(static_cast<float>(std::sin(t * 11.0))) * 0.07f * s : 0.0f;
    const float sq = 1.0f + (walk > 0.0f ? 0.05f * static_cast<float>(std::sin(t * 22.0)) : 0.02f * static_cast<float>(std::sin(t * 2.2)));
    ww *= 1.0f / sq; hh *= sq;
    R(-0.22f, 0.42f, 0.22f, 0.48f, 0.03f, 0x30000000u);
    DrawCmd c;
    c.type = DrawType::Image;
    c.w = ww; c.h = hh;
    c.x = cx - ww / 2 + walk * 0.02f * s * static_cast<float>(std::sin(t * 11.0));
    c.y = cy + 0.46f * s - hh - bounce;
    c.color = 0xFFFFFFFFu;
    c.imageId = face < 0 ? sp.picM : sp.pic;
    v.push_back(std::move(c));
    if (stage >= 2) for (int i = 0; i < 4; ++i) { const float a = static_cast<float>(t) * 1.4f + static_cast<float>(i) * 1.5708f; C(std::cos(a) * 0.5f, -0.1f + std::sin(a) * 0.4f, 0.025f, 0xFFFFF3B0u); }
    if (emo == 2) dText(v, cx + 0.30f * s, cy - 0.45f * s, 0.18f * s, 0xFFCCE0FFu, "z", 0.0f);
    return;
  }

  R(-0.20f, 0.42f, 0.20f, 0.48f, 0.03f, 0x30000000u); // shadow
  if (walk > 0.0f) for (int i = 0; i < 3; ++i) { const float ph = static_cast<float>(std::fmod(t * 2.0 + i * 0.33, 1.0)); C(-0.25f * fl - ph * 0.3f * fl, 0.46f - ph * 0.08f, 0.035f * (1.0f - ph), alphaOf(0xFFFFFFu, static_cast<int>(120 * (1.0f - ph)))); }
  // stage 2+: aura
  if (stage >= 2) {
    for (int i = 0; i < 3; ++i) C(0, 0.05f, 0.55f - 0.05f * static_cast<float>(i), alphaOf(acc, 22 + 10 * i));
    for (int i = 0; i < 4; ++i) {
      const float a = static_cast<float>(t) * 1.4f + static_cast<float>(i) * 1.5708f;
      C(std::cos(a) * 0.5f, 0.0f + std::sin(a) * 0.4f, 0.025f, 0xFFFFF3B0u);
    }
  }
  // back items: wings, cape, tail
  if ((sp.cat == 1 && sp.shape != 7 && sp.shape != 8 && stage >= 1) || sp.shape == 10 || sp.shape == 18 || (stage >= 2 && (sp.cat == 3 || sp.cat == 2))) {
    const float w = (sp.shape == 10 || sp.shape == 18) ? 0.34f : 0.26f + 0.04f * static_cast<float>(stage);
    const uint32_t wc = (sp.shape == 10 || sp.shape == 18) ? shade(body, 0.8f) : alphaOf(0xFFFFFFu, 200);
    T(-0.16f, 0.02f, -0.16f - w, -0.30f, -0.16f - w * 0.6f, 0.18f, wc);
    T(0.16f, 0.02f, 0.16f + w, -0.30f, 0.16f + w * 0.6f, 0.18f, wc);
  }
  if (hero) T(-0.22f, 0.00f, 0.22f, 0.00f, 0.0f, 0.46f + wag * 0.4f, acc); // cape
  switch (sp.shape) {
    case 0: case 1: C(0.26f, 0.20f + wag, 0.07f, shade(body, 0.92f)); break;
    case 2: C(0.28f, 0.14f + wag, 0.12f, body); C(0.33f, 0.09f + wag, 0.06f, 0xFFFFFFFFu); break;
    case 3: C(0.20f, 0.36f, 0.05f, 0xFFFFFFFFu); break;
    case 16: case 17: {
      const uint32_t rb[4] = {0xFFFF8AD8u, 0xFFFFD66Bu, 0xFF8EF0B8u, 0xFF7CC8FFu};
      for (int i = 0; i < 4; ++i) C(0.20f + 0.055f * static_cast<float>(i), 0.30f + 0.04f * static_cast<float>(i) + wag * static_cast<float>(i), 0.07f - 0.005f * static_cast<float>(i), sp.shape == 17 ? rb[i] : acc);
      break;
    }
    case 18: T(0.18f, 0.30f, 0.46f, 0.22f + wag, 0.22f, 0.44f, shade(body, 0.85f)); T(0.44f, 0.16f + wag, 0.54f, 0.24f + wag, 0.42f, 0.30f + wag, acc); break;
    case 6: T(0.18f, 0.32f, 0.38f, 0.14f + wag, 0.20f, 0.42f, acc); C(0.38f, 0.12f + wag, 0.05f, 0xFFFFE066u); break;
    case 7: case 9: case 10: case 8: T(0.18f, 0.32f, 0.40f, 0.22f + wag, 0.22f, 0.44f, shade(body, 0.85f)); break;
    default: break;
  }
  if (chibi) { // back hair + twin tails
    C(0, -0.16f, 0.36f, acc);
    if (sp.shape == 13 || sp.shape == 15) { C(-0.34f, -0.02f + wag, 0.11f, acc); C(0.34f, -0.02f - wag, 0.11f, acc); C(-0.36f, 0.12f + wag, 0.08f, acc); C(0.36f, 0.12f - wag, 0.08f, acc); }
    if (sp.shape == 15) R(-0.28f, -0.1f, 0.28f, 0.34f, 0.12f, acc);
  }
  // ears / head extras behind head
  cy -= 0.06f * s;
  switch (sp.shape) {
    case 0: T(-0.30f, -0.26f, -0.14f, -0.46f, -0.04f, -0.30f, body); T(0.30f, -0.26f, 0.14f, -0.46f, 0.04f, -0.30f, body);
            T(-0.25f, -0.28f, -0.15f, -0.40f, -0.08f, -0.30f, 0xFFFFB3C6u); T(0.25f, -0.28f, 0.15f, -0.40f, 0.08f, -0.30f, 0xFFFFB3C6u); break;
    case 1: R(-0.40f, -0.30f, -0.24f, 0.04f, 0.08f, acc); R(0.24f, -0.30f, 0.40f, 0.04f, 0.08f, acc); break;
    case 2: T(-0.32f, -0.22f, -0.20f, -0.54f, -0.04f, -0.30f, body); T(0.32f, -0.22f, 0.20f, -0.54f, 0.04f, -0.30f, body);
            T(-0.24f, -0.40f, -0.20f, -0.54f, -0.14f, -0.40f, acc); T(0.24f, -0.40f, 0.20f, -0.54f, 0.14f, -0.40f, acc); break;
    case 3: R(-0.22f, -0.72f, -0.08f, -0.28f, 0.07f, body); R(0.08f, -0.72f, 0.22f, -0.28f, 0.07f, body);
            R(-0.19f, -0.66f, -0.11f, -0.34f, 0.04f, acc); R(0.11f, -0.66f, 0.19f, -0.34f, 0.04f, acc); break;
    case 4: C(-0.25f, -0.38f, 0.10f, acc); C(0.25f, -0.38f, 0.10f, acc); break;
    case 6: T(-0.12f, -0.36f, 0.0f, -0.70f - 0.04f * wag, 0.12f, -0.36f, acc); T(-0.22f, -0.34f, -0.12f, -0.56f, -0.02f, -0.34f, 0xFFFF8A3Du); T(0.02f, -0.34f, 0.12f, -0.56f, 0.22f, -0.34f, 0xFFFF8A3Du); break;
    case 7: T(-0.30f, -0.18f, -0.46f, -0.34f, -0.30f, -0.04f, acc); T(0.30f, -0.18f, 0.46f, -0.34f, 0.30f, -0.04f, acc); T(-0.06f, -0.44f, 0.0f, -0.62f, 0.06f, -0.44f, acc); break;
    case 8: C(-0.08f, -0.50f, 0.10f, acc); C(0.10f, -0.54f, 0.12f, shade(acc, 1.2f)); R(-0.012f, -0.46f, 0.012f, -0.34f, 0, shade(acc, 0.8f)); break;
    case 9: T(-0.28f, -0.28f, -0.34f, -0.62f, -0.12f, -0.38f, body); T(0.28f, -0.28f, 0.34f, -0.62f, 0.12f, -0.38f, body);
            T(-0.34f, -0.62f, -0.26f, -0.50f, -0.40f, -0.50f, acc); T(0.34f, -0.62f, 0.26f, -0.50f, 0.40f, -0.50f, acc); break;
    case 10: T(-0.26f, -0.30f, -0.34f, -0.56f, -0.12f, -0.36f, acc); T(0.26f, -0.30f, 0.34f, -0.56f, 0.12f, -0.36f, acc); break;
    case 16: case 17: {
      T(-0.28f, -0.26f, -0.20f, -0.52f, -0.08f, -0.34f, body); T(0.28f, -0.26f, 0.20f, -0.52f, 0.08f, -0.34f, body);
      const uint32_t rb[4] = {0xFFFF8AD8u, 0xFFFFD66Bu, 0xFF8EF0B8u, 0xFF7CC8FFu};
      for (int i = 0; i < 4; ++i) { C(-0.31f, -0.28f + 0.11f * static_cast<float>(i) + wag * 0.5f, 0.085f, sp.shape == 17 ? rb[i] : acc); }
      break;
    }
    case 18: {
      T(-0.24f, -0.30f, -0.36f, -0.60f, -0.10f, -0.38f, acc); T(0.24f, -0.30f, 0.36f, -0.60f, 0.10f, -0.38f, acc);
      for (int i = -1; i <= 1; ++i) T(static_cast<float>(i) * 0.09f - 0.04f, -0.43f, static_cast<float>(i) * 0.09f + 0.04f, -0.43f, static_cast<float>(i) * 0.09f, -0.54f, acc);
      break;
    }
    case 11: T(-0.20f, -0.34f, -0.10f, -0.56f, 0.0f, -0.36f, acc); T(0.20f, -0.34f, 0.10f, -0.56f, 0.0f, -0.36f, acc); break;
    default: break;
  }
  cy += 0.06f * s;
  // body
  if (sp.shape == 11) { // ghost body
    R(-0.22f, 0.0f, 0.22f, 0.34f, 0.10f, body);
    C(-0.15f, 0.36f, 0.08f, body); C(0.0f, 0.38f, 0.08f, body); C(0.15f, 0.36f, 0.08f, body);
  } else {
    const uint32_t outfit = chibi ? sp.c1 : (hero ? body : body);
    R(-0.19f, 0.04f, 0.19f, 0.40f, 0.10f, outfit);
    if (!chibi && !hero) C(0, 0.22f, 0.11f, belly);
    if (chibi) { R(-0.13f, 0.04f, 0.13f, 0.12f, 0.03f, 0xFFFFFFFFu); T(-0.20f, 0.40f, 0.20f, 0.40f, 0.0f, 0.46f, shade(outfit, 0.9f)); }
    C(-0.11f + step * 0.05f, 0.43f - std::max(0.0f, step) * 0.12f, 0.065f, shade(outfit, 0.8f)); C(0.11f - step * 0.05f, 0.43f - std::max(0.0f, -step) * 0.12f, 0.065f, shade(outfit, 0.8f));
  }
  const float armUp = emo == 1 ? -0.10f : 0.0f;
  C(-0.22f, 0.18f + armUp + step * 0.06f, 0.055f, headCol == skin ? skin : body);
  C(0.22f, 0.18f + armUp * (static_cast<float>(std::sin(t * 9)) > 0 ? 1.0f : 0.4f) - step * 0.06f, 0.055f, headCol == skin ? skin : body);
  if (hero) { C(0, 0.18f, 0.06f, acc); T(-0.04f, 0.17f, 0.04f, 0.17f, 0.0f, 0.10f, 0xFFFFE066u); }
  if (sp.shape == 5) { R(-0.19f, 0.02f, 0.19f, 0.40f, 0.12f, body); C(0, 0.22f, 0.15f, belly); }
  // head
  const float hr = chibi ? 0.38f : 0.36f;
  C(0, -0.14f, hr, headCol);
  if (sp.shape == 5) { C(0, -0.10f, 0.22f, belly); T(-0.05f, -0.06f, 0.05f, -0.06f, 0.0f, 0.0f, acc); }
  if (sp.shape == 4) { C(-0.12f, -0.12f, 0.075f, acc); C(0.12f, -0.12f, 0.075f, acc); }
  if (sp.shape == 2) { T(-0.31f, -0.04f, -0.14f, 0.02f, -0.28f, 0.10f, belly); T(0.31f, -0.04f, 0.14f, 0.02f, 0.28f, 0.10f, belly); }
  if ((sp.shape <= 4 && sp.shape != 4) || sp.shape == 16 || sp.shape == 17) C(0, -0.04f, 0.10f, belly);
  if (sp.shape == 18) { C(0, -0.04f, 0.13f, belly); C(-0.035f, -0.05f, 0.013f, dark); C(0.035f, -0.05f, 0.013f, dark); }
  if (sp.shape == 16 || sp.shape == 17) { // horn + forelock
    T(-0.045f, -0.40f, 0.045f, -0.40f, 0.0f, -0.70f, 0xFFFFD43Bu); T(-0.03f, -0.50f, 0.03f, -0.50f, 0.0f, -0.62f, 0xFFFFF2A8u);
    C(0.05f, -0.40f, 0.045f, sp.shape == 17 ? 0xFFFF8AD8u : acc); C(-0.06f, -0.39f, 0.04f, sp.shape == 17 ? 0xFF7CC8FFu : acc);
  }
  if (hero) { // mask
    R(-0.27f, -0.22f, 0.27f, -0.06f, 0.07f, acc);
    T(-0.27f, -0.22f, -0.12f, -0.22f, -0.20f, -0.34f, acc); T(0.27f, -0.22f, 0.12f, -0.22f, 0.20f, -0.34f, acc);
  }
  if (chibi) { // bangs
    T(-0.32f, -0.20f, -0.05f, -0.20f, -0.20f, -0.46f, acc);
    T(-0.10f, -0.20f, 0.14f, -0.20f, 0.02f, -0.48f, acc);
    T(0.08f, -0.20f, 0.32f, -0.20f, 0.22f, -0.46f, acc);
    C(0, -0.30f, 0.30f, 0x00000000u);
  }
  // eyes
  const float ey = -0.09f, ex = 0.13f;
  const bool blink = nowS() < g_blinkAt;
  if (emo == 2 || blink) {
    R(-ex - 0.05f, ey, -ex + 0.05f, ey + 0.016f, 0.01f, dark); R(ex - 0.05f, ey, ex + 0.05f, ey + 0.016f, 0.01f, dark);
  } else if (emo == 1) {
    dText(v, cx - ex * s, cy + (ey + 0.055f) * s, 0.2f * s, dark, "^", -2.0f); dText(v, cx + ex * s, cy + (ey + 0.055f) * s, 0.2f * s, dark, "^", -2.0f);
  } else {
    const float er = (chibi ? 0.095f : 0.085f);
    if (hero) { C(-ex, ey - 0.02f, er, 0xFFFFFFFFu); C(ex, ey - 0.02f, er, 0xFFFFFFFFu); C(-ex, ey - 0.02f, er * 0.5f, dark); C(ex, ey - 0.02f, er * 0.5f, dark); }
    else {
      C(-ex, ey, er, dark); C(ex, ey, er, dark);
      C(-ex + 0.025f, ey - 0.03f, er * 0.42f, 0xFFFFFFFFu); C(ex + 0.025f, ey - 0.03f, er * 0.42f, 0xFFFFFFFFu);
      C(-ex - 0.02f, ey + 0.03f, er * 0.18f, 0xCCFFFFFFu); C(ex - 0.02f, ey + 0.03f, er * 0.18f, 0xCCFFFFFFu);
      if (chibi) { C(-ex, ey + 0.02f, er * 0.55f, shade(acc, 0.9f)); C(ex, ey + 0.02f, er * 0.55f, shade(acc, 0.9f)); C(-ex - 0.015f, ey - 0.03f, er * 0.3f, 0xFFFFFFFFu); C(ex - 0.015f, ey - 0.03f, er * 0.3f, 0xFFFFFFFFu); }
    }
  }
  // cheeks + mouth
  C(-0.23f, 0.02f, 0.055f, 0x77FF7F9Fu); C(0.23f, 0.02f, 0.055f, 0x77FF7F9Fu);
  if (emo == 1) T(-0.04f, 0.0f, 0.04f, 0.0f, 0.0f, 0.06f, 0xFFB03A55u);
  else if (emo == 2) C(0.0f, 0.03f, 0.014f, dark);
  else R(-0.03f, 0.02f, 0.03f, 0.035f, 0.01f, dark);
  // hair top for chibi, drawn over the forehead
  if (chibi && sp.shape == 14) { T(-0.30f, -0.26f, 0.30f, -0.26f, 0.0f, -0.52f, acc); }
  // stage accessories
  if (stage >= 1 && !chibi) R(-0.16f, 0.07f, 0.16f, 0.12f, 0.02f, acc == body ? 0xFFE63946u : acc); // scarf
  if (stage >= 1 && chibi) { C(-0.22f, -0.40f, 0.05f, 0xFFFFFFFFu); C(0.22f, -0.40f, 0.05f, 0xFFFFFFFFu); } // hair ribbons
  if (stage >= 2 && sp.shape != 16 && sp.shape != 17) { // crown
    R(-0.15f, -0.50f, 0.15f, -0.43f, 0.01f, 0xFFFFD43Bu);
    T(-0.15f, -0.50f, -0.10f, -0.50f, -0.125f, -0.60f, 0xFFFFD43Bu); T(-0.03f, -0.50f, 0.03f, -0.50f, 0.0f, -0.62f, 0xFFFFD43Bu); T(0.10f, -0.50f, 0.15f, -0.50f, 0.125f, -0.60f, 0xFFFFD43Bu);
  }
  if (emo == 1) for (int i = 0; i < 3; ++i) { // floating hearts
    const float ph = static_cast<float>(std::fmod(t * 1.3 + i * 0.33, 1.0));
    const float hx = (i - 1) * 0.22f, hy = -0.55f - ph * 0.35f;
    const int al = static_cast<int>(230 * (1.0f - ph));
    C(hx - 0.025f, hy, 0.03f, alphaOf(0xFF5C8Au, al)); C(hx + 0.025f, hy, 0.03f, alphaOf(0xFF5C8Au, al)); T(hx - 0.054f, hy + 0.01f, hx + 0.054f, hy + 0.01f, hx, hy + 0.07f, alphaOf(0xFF5C8Au, al));
  }
  if (emo == 2) dText(v, cx + 0.30f * s, cy - 0.45f * s, 0.18f * s, 0xFFCCE0FFu, "z", 0.0f);
}


// ------------------------------------------------------------------ side view: a real walk cycle (legs, arms, tail, wings)
void drawSide(CmdList &v, float cx, float cy, float s, const Species &sp, int stage, double t, int emo, float walk, int face, float hop) {
  s *= 1.0f + 0.08f * static_cast<float>(stage);
  const float fl = face < 0 ? -1.0f : 1.0f;
  const float ph = static_cast<float>(t) * 10.0f;
  const float bob = walk > 0.0f ? std::fabs(std::sin(ph)) * 0.035f : static_cast<float>(std::sin(t * 2.2)) * 0.012f;
  cy += (-bob - hop) * s;
  auto R = [&](float x0, float y0, float x1, float y1, float rad, uint32_t col) {
    const float a = fl > 0 ? x0 : -x1, b = fl > 0 ? x1 : -x0;
    dRect(v, cx + a * s, cy + y0 * s, (b - a) * s, (y1 - y0) * s, rad * s, col);
  };
  auto C = [&](float x, float y, float r, uint32_t col) { dCircle(v, cx + x * fl * s, cy + y * s, r * s, col); };
  auto T = [&](float x1, float y1, float x2, float y2, float x3, float y3, uint32_t col) {
    dTri(v, cx + x1 * fl * s, cy + y1 * s, cx + x2 * fl * s, cy + y2 * s, cx + x3 * fl * s, cy + y3 * s, col);
  };
  auto limb = [&](float hx, float hy, float fx, float fy, float w, uint32_t col) {
    T(hx - w, hy, hx + w, hy, fx + w * 0.8f, fy, col);
    T(hx - w, hy, fx + w * 0.8f, fy, fx - w * 0.8f, fy, col);
    C(fx, fy, w * 1.05f, shade(col, 0.85f));
  };
  const uint32_t body = sp.c1, belly = sp.c2, acc = sp.c3, dark = 0xFF2A2233u, skin = 0xFFFFE0C8u;
  const bool biped = sp.cat == 2 || sp.cat == 3;
  const bool chibi = sp.cat == 3, hero = sp.cat == 2;
  const float sw = std::sin(ph) * walk, sw2 = std::sin(ph + 3.14159f) * walk;
  const float wag = static_cast<float>(std::sin(t * 5.0)) * (0.04f + 0.06f * walk);
  R(-0.34f, 0.44f, 0.34f, 0.50f, 0.03f, 0x30000000u);
  if (stage >= 2) for (int i = 0; i < 3; ++i) C(0, 0.05f, 0.55f - 0.05f * static_cast<float>(i), alphaOf(acc, 22 + 10 * i));
  const bool wings = sp.shape == 10 || sp.shape == 18 || (sp.cat == 1 && stage >= 1 && sp.shape != 7 && sp.shape != 8) || stage >= 2;
  const float flap = std::sin(static_cast<float>(t) * (walk > 0 ? 9.0f : 3.0f)) * 0.12f;
  if (biped) {
    const float hy = -0.22f;
    if (hero) T(-0.08f, 0.02f, -0.45f - sw * 0.05f, 0.10f + flap * 0.4f, -0.12f, 0.36f, acc); // cape
    if (wings) { T(-0.06f, 0.05f, -0.34f, -0.25f + flap, -0.02f, 0.20f, alphaOf(0xFFFFFFu, 210)); }
    if (chibi) { C(-0.12f, hy, 0.27f, acc); C(-0.26f, hy + 0.12f + wag, 0.09f, acc); C(-0.28f, hy + 0.25f + wag, 0.07f, acc); }
    limb(-0.04f, 0.28f, -0.05f + sw * 0.12f, 0.44f - std::max(0.0f, sw) * 0.07f, 0.05f, shade(body, 0.8f));
    limb(0.06f, 0.28f, 0.07f + sw2 * 0.12f, 0.44f - std::max(0.0f, sw2) * 0.07f, 0.05f, shade(body, 0.8f));
    R(-0.11f, 0.00f, 0.12f, 0.32f, 0.09f, body);
    if (chibi) R(-0.03f, 0.01f, 0.12f, 0.10f, 0.03f, 0xFFFFFFFFu);
    if (hero) { C(0.05f, 0.14f, 0.045f, acc); }
    limb(0.01f, 0.08f, 0.04f + sw2 * 0.14f, 0.26f, 0.04f, skin);
    C(0.02f, hy, 0.26f, skin);
    if (hero) { R(-0.16f, hy - 0.10f, 0.28f, hy - 0.02f, 0.05f, acc); }
    if (chibi) { T(-0.22f, hy - 0.10f, 0.20f, hy - 0.12f, 0.04f, hy - 0.40f, acc); T(0.0f, hy - 0.12f, 0.26f, hy - 0.02f, 0.16f, hy - 0.26f, acc); }
    const float ex = 0.11f, ey = hy + 0.02f;
    if (emo == 2) R(ex - 0.05f, ey, ex + 0.05f, ey + 0.016f, 0.01f, dark);
    else if (nowS() < g_blinkAt) R(ex - 0.05f, ey, ex + 0.05f, ey + 0.016f, 0.01f, dark);
    else { C(ex, ey, 0.07f, dark); C(ex + 0.02f, ey - 0.025f, 0.03f, 0xFFFFFFFFu); C(ex - 0.015f, ey + 0.03f, 0.012f, 0xCCFFFFFFu); }
    C(0.14f, hy + 0.10f, 0.04f, 0x77FF7F9Fu);
    R(0.17f, hy + 0.12f, 0.22f, hy + 0.135f, 0.01f, dark);
    if (stage >= 2) { R(-0.10f, hy - 0.30f, 0.14f, hy - 0.24f, 0.01f, 0xFFFFD43Bu); T(-0.10f, hy - 0.30f, -0.04f, hy - 0.30f, -0.07f, hy - 0.40f, 0xFFFFD43Bu); T(0.0f, hy - 0.30f, 0.06f, hy - 0.30f, 0.03f, hy - 0.42f, 0xFFFFD43Bu); T(0.08f, hy - 0.30f, 0.14f, hy - 0.30f, 0.11f, hy - 0.40f, 0xFFFFD43Bu); }
  } else {
    const float by0 = -0.02f, by1 = 0.26f;
    // tail
    const bool dragon = sp.shape == 18 || sp.shape == 10;
    const bool uni = sp.shape == 16 || sp.shape == 17;
    const uint32_t rb[4] = {0xFFFF8AD8u, 0xFFFFD66Bu, 0xFF8EF0B8u, 0xFF7CC8FFu};
    for (int i = 0; i < 4; ++i) {
      const float k = static_cast<float>(i);
      const uint32_t col = uni ? (sp.shape == 17 ? rb[i] : acc) : (dragon && i == 3 ? acc : shade(body, 0.92f));
      C(-0.30f - 0.06f * k, 0.10f + 0.03f * k + wag * (0.5f + k * 0.4f), (dragon ? 0.065f - 0.012f * k : 0.07f - 0.005f * k), col);
    }
    if (wings) { // flapping wing above the back
      const uint32_t wc = dragon ? shade(body, 0.75f) : alphaOf(0xFFFFFFu, 215);
      T(-0.10f, -0.02f, -0.32f, -0.30f + flap * 2.0f, 0.06f, -0.34f + flap * 2.0f, wc);
      T(-0.10f, -0.02f, 0.06f, -0.34f + flap * 2.0f, 0.10f, 0.02f, shade(wc, 0.92f));
    }
    // far legs (darker), body, near legs
    limb(-0.20f, 0.22f, -0.20f + sw2 * 0.10f, 0.44f - std::max(0.0f, sw2) * 0.07f, 0.045f, shade(body, 0.7f));
    limb(0.14f, 0.22f, 0.14f + sw * 0.10f, 0.44f - std::max(0.0f, sw) * 0.07f, 0.045f, shade(body, 0.7f));
    R(-0.31f, by0, 0.24f, by1, 0.13f, body);
    R(-0.20f, 0.12f, 0.16f, by1 - 0.01f, 0.09f, belly);
    if (dragon) for (int i = 0; i < 4; ++i) T(-0.24f + 0.14f * static_cast<float>(i), by0 + 0.01f, -0.16f + 0.14f * static_cast<float>(i), by0 + 0.01f, -0.20f + 0.14f * static_cast<float>(i), by0 - 0.07f, acc);
    limb(-0.17f, 0.22f, -0.17f + sw * 0.10f, 0.44f - std::max(0.0f, sw) * 0.07f, 0.048f, shade(body, 0.92f));
    limb(0.18f, 0.22f, 0.18f + sw2 * 0.10f, 0.44f - std::max(0.0f, sw2) * 0.07f, 0.048f, shade(body, 0.92f));
    // neck + head
    const float hx = 0.27f, hy = -0.10f + (walk > 0 ? static_cast<float>(std::sin(ph * 2)) * 0.01f : 0.0f);
    R(0.10f, -0.08f, 0.26f, 0.14f, 0.06f, body);
    // ears / horns behind head
    switch (sp.shape) {
      case 0: T(hx - 0.14f, hy - 0.12f, hx - 0.04f, hy - 0.40f, hx + 0.04f, hy - 0.16f, body); T(hx + 0.02f, hy - 0.16f, hx + 0.12f, hy - 0.38f, hx + 0.17f, hy - 0.10f, body); break;
      case 1: R(hx - 0.20f, hy - 0.16f, hx - 0.08f, hy + 0.10f + wag * 0.5f, 0.05f, acc); break;
      case 2: T(hx - 0.14f, hy - 0.12f, hx - 0.06f, hy - 0.42f, hx + 0.04f, hy - 0.16f, body); T(hx + 0.04f, hy - 0.16f, hx + 0.14f, hy - 0.40f, hx + 0.18f, hy - 0.08f, body); break;
      case 3: R(hx - 0.14f, hy - 0.52f, hx - 0.05f, hy - 0.10f, 0.05f, body); R(hx + 0.02f, hy - 0.50f, hx + 0.11f, hy - 0.10f, 0.05f, body); break;
      case 4: C(hx - 0.10f, hy - 0.17f, 0.07f, acc); C(hx + 0.10f, hy - 0.17f, 0.07f, acc); break;
      case 16: case 17: T(hx - 0.12f, hy - 0.14f, hx - 0.06f, hy - 0.36f, hx, hy - 0.16f, body); for (int i = 0; i < 4; ++i) C(hx - 0.17f - 0.02f * static_cast<float>(i % 2), hy - 0.05f + 0.07f * static_cast<float>(i), 0.055f, uni && sp.shape == 17 ? rb[i] : acc); break;
      case 18: case 10: T(hx - 0.12f, hy - 0.14f, hx - 0.22f, hy - 0.40f, hx - 0.02f, hy - 0.18f, acc); T(hx + 0.04f, hy - 0.16f, hx + 0.06f, hy - 0.42f, hx + 0.14f, hy - 0.12f, acc); break;
      default: T(hx - 0.10f, hy - 0.16f, hx - 0.04f, hy - 0.36f, hx + 0.04f, hy - 0.18f, acc); break;
    }
    C(hx, hy, 0.20f, body);
    C(hx + 0.15f, hy + 0.05f, 0.09f, (sp.shape == 18 || sp.shape == 10) ? shade(body, 1.1f) : belly); // muzzle
    if (sp.shape == 16 || sp.shape == 17) T(hx + 0.00f, hy - 0.18f, hx + 0.06f, hy - 0.18f, hx + 0.10f, hy - 0.46f, 0xFFFFD43Bu);
    if (sp.shape == 5) T(hx + 0.18f, hy + 0.02f, hx + 0.18f, hy + 0.10f, hx + 0.30f, hy + 0.06f, acc);
    C(hx + 0.20f, hy + 0.03f, 0.018f, dark);
    const float ex = hx + 0.07f, ey = hy - 0.03f;
    if (emo == 2 || nowS() < g_blinkAt) R(ex - 0.05f, ey, ex + 0.05f, ey + 0.016f, 0.01f, dark);
    else { C(ex, ey, 0.065f, dark); C(ex + 0.02f, ey - 0.025f, 0.028f, 0xFFFFFFFFu); C(ex - 0.015f, ey + 0.028f, 0.011f, 0xCCFFFFFFu); }
    C(hx - 0.02f, hy + 0.08f, 0.045f, 0x77FF7F9Fu);
    if (stage >= 1) R(0.08f, 0.10f, 0.20f, 0.15f, 0.02f, acc == body ? 0xFFE63946u : acc);
    if (stage >= 2 && !uni) { R(hx - 0.12f, hy - 0.26f, hx + 0.10f, hy - 0.20f, 0.01f, 0xFFFFD43Bu); T(hx - 0.12f, hy - 0.26f, hx - 0.06f, hy - 0.26f, hx - 0.09f, hy - 0.36f, 0xFFFFD43Bu); T(hx - 0.02f, hy - 0.26f, hx + 0.04f, hy - 0.26f, hx + 0.01f, hy - 0.38f, 0xFFFFD43Bu); T(hx + 0.06f, hy - 0.26f, hx + 0.10f, hy - 0.26f, hx + 0.08f, hy - 0.36f, 0xFFFFD43Bu); }
  }
  if (emo == 1) for (int i = 0; i < 3; ++i) {
    const float p2 = static_cast<float>(std::fmod(t * 1.3 + i * 0.33, 1.0));
    const float hx2 = (static_cast<float>(i) - 1.0f) * 0.2f, hy2 = -0.55f - p2 * 0.3f;
    const int al = static_cast<int>(230 * (1.0f - p2));
    C(hx2 - 0.025f, hy2, 0.03f, alphaOf(0xFF5C8Au, al)); C(hx2 + 0.025f, hy2, 0.03f, alphaOf(0xFF5C8Au, al)); T(hx2 - 0.054f, hy2 + 0.01f, hx2 + 0.054f, hy2 + 0.01f, hx2, hy2 + 0.07f, alphaOf(0xFF5C8Au, al));
  }
  if (emo == 2) dText(v, cx + 0.32f * s, cy - 0.40f * s, 0.18f * s, 0xFFCCE0FFu, "z", 0.0f);
}

void drawStar(CmdList &v, float x, float y, float r, double t) {
  const float pulse = 1.0f + 0.12f * static_cast<float>(std::sin(t * 6));
  dCircle(v, x, y, r * 1.5f * pulse, 0x33FFE066u);
  dTri(v, x, y - r * pulse, x - r * 0.87f * pulse, y + r * 0.5f * pulse, x + r * 0.87f * pulse, y + r * 0.5f * pulse, 0xFFFFE066u);
  dTri(v, x, y + r * pulse, x - r * 0.87f * pulse, y - r * 0.5f * pulse, x + r * 0.87f * pulse, y - r * 0.5f * pulse, 0xFFFFD43Bu);
}

void bubble(CmdList &v, float x, float y, const std::string &text, float W) {
  std::vector<std::string> lines;
  const size_t per = 26;
  for (size_t p = 0; p < text.size() && lines.size() < 3;) {
    size_t n = std::min(per, text.size() - p);
    if (p + n < text.size()) { const size_t sp = text.rfind(' ', p + n); if (sp != std::string::npos && sp > p) n = sp - p; }
    lines.push_back(text.substr(p, n));
    p += n;
    while (p < text.size() && text[p] == ' ') ++p;
  }
  size_t longest = 4;
  for (auto &l : lines) longest = std::max(longest, l.size());
  const float w = std::min(W - 16, static_cast<float>(longest) * 8.4f + 22), h = static_cast<float>(lines.size()) * 20.0f + 14;
  float bx = std::clamp(x - w / 2, 6.0f, W - w - 6), by = y - h - 14;
  dRect(v, bx - 2, by - 2, w + 4, h + 4, 14, 0xFF6D5BD0u);
  dRect(v, bx, by, w, h, 12, 0xFFFFFFFFu);
  dTri(v, x - 8, by + h - 1, x + 8, by + h - 1, x, by + h + 12, 0xFFFFFFFFu);
  for (size_t i = 0; i < lines.size(); ++i) dText(v, bx + 11, by + 21 + static_cast<float>(i) * 20.0f, 16, 0xFF3A2A4Eu, lines[i]);
}

// ------------------------------------------------------------------ layout + hit tests
struct Lay { Rect panel, close, tab[3], chip[6], card[6], prev, next, content; float cw = 0; };
Lay layout(float W, float H) {
  Lay l;
  const float pw = std::min(W - 16.0f, 640.0f), ph = std::min(H - 16.0f, 430.0f);
  l.panel = {(W - pw) / 2, (H - ph) / 2, pw, ph};
  l.close = {l.panel.x + pw - 84, l.panel.y + 8, 76, 30};
  const float tw = (pw - 20 - 2 * 6) / 3.0f;
  for (int i = 0; i < 3; ++i) l.tab[i] = {l.panel.x + 10 + static_cast<float>(i) * (tw + 6), l.panel.y + 44, tw, 32};
  l.content = {l.panel.x + 10, l.panel.y + 84, pw - 20, ph - 94};
  const float cw = (l.content.w - 5 * 6) / 6.0f;
  for (int i = 0; i < 6; ++i) l.chip[i] = {l.content.x + static_cast<float>(i) * (cw + 6), l.content.y, cw, 30};
  const float gh = l.content.h - 30 - 8 - 34 - 8;
  const float cardW = (l.content.w - 2 * 8) / 3.0f, cardH = (gh - 8) / 2.0f;
  for (int i = 0; i < 6; ++i) l.card[i] = {l.content.x + static_cast<float>(i % 3) * (cardW + 8), l.content.y + 38 + static_cast<float>(i / 3) * (cardH + 8), cardW, cardH};
  l.prev = {l.content.x, l.content.y + l.content.h - 34, 110, 34};
  l.next = {l.content.x + l.content.w - 110, l.content.y + l.content.h - 34, 110, 34};
  return l;
}
Rect taskClaim(const Lay &l, int i) { return {l.content.x + l.content.w - 104, l.content.y + 6 + static_cast<float>(i) * 74.0f + 20, 98, 34}; }
Rect feedBtn(const Lay &l) { return {l.content.x + l.content.w * 0.52f, l.content.y + l.content.h - 90, l.content.w * 0.22f, 40}; }
Rect petBtn(const Lay &l) { return {l.content.x + l.content.w * 0.76f, l.content.y + l.content.h - 90, l.content.w * 0.22f, 40}; }

std::vector<int> catList() {
  std::vector<int> out;
  for (size_t i = 0; i < g_roster.size(); ++i) if (g_roster[i].cat == g_cat) out.push_back(static_cast<int>(i));
  return out;
}
void surface(float &w, float &h) {
  auto sz = pl::modmenu::getHudSurfaceSize();
  w = sz.width < 200.0f ? 1280.0f : sz.width;
  h = sz.height < 200.0f ? 720.0f : sz.height;
}
float buddySize(float H) { return H * (g_scale == 0 ? 0.20f : g_scale == 2 ? 0.34f : 0.26f); }
Rect buddyRect(float W, float H) {
  const float s = buddySize(H);
  return {g_curX * W - s * 0.55f, g_curY * H - s * 0.7f, s * 1.1f, s * 1.25f};
}

// ------------------------------------------------------------------ main draw (lock held)
void render() {
  CmdList v;
  float W, H;
  surface(W, H);
  const double t = nowS();
  if (g_enabled.load()) {
    Species &sp = activeSp();
    const int lvl = levelOf(xpOf(sp.name)), stage = stageOfLevel(lvl);
    const float s = buddySize(H);
    const float bx = g_curX * W, by = g_curY * H;
    const bool sleepy = !g_moving && !g_dragging && t - g_lastAction > 75.0 && t > g_hopUntil;
    const float hop = t < g_hopUntil ? 0.12f * static_cast<float>(std::fabs(std::sin((g_hopUntil - t) * 9))) : 0.0f;
    if (g_view == 1 && sp.pic.empty()) drawSide(v, bx, by, s, sp, stage, t, t < g_hopUntil ? 1 : (sleepy ? 2 : 0), g_moving ? 1.0f : 0.0f, g_face, hop);
    else drawBuddy(v, bx, by, s, sp, stage, t, t < g_hopUntil ? 1 : (sleepy ? 2 : 0), hop, g_moving ? 1.0f : 0.0f, g_face);
    if (g_bar && !g_panel) {
      const float bw = s * 0.9f;
      dRect(v, bx - bw / 2, by + s * 0.55f, bw, 8, 4, 0x88000000u);
      const int a = xpAtLevel(lvl), b = lvl >= 30 ? xpAtLevel(30) + 1 : xpAtLevel(lvl + 1);
      const float f = lvl >= 30 ? 1.0f : std::clamp(static_cast<float>(xpOf(sp.name) - a) / static_cast<float>(std::max(1, b - a)), 0.0f, 1.0f);
      dRect(v, bx - bw / 2, by + s * 0.55f, bw * f, 8, 4, 0xFFEC4899u);
      const float jf = static_cast<float>(g_joy / 100.0);
      dRect(v, bx - bw / 2, by + s * 0.55f + 11, bw, 5, 2, 0x66000000u);
      dRect(v, bx - bw / 2, by + s * 0.55f + 11, bw * jf, 5, 2, g_joy >= 60 ? 0xFFFFD43Bu : (g_joy >= 25 ? 0xFFFF9F43u : 0xFF7AA2FFu));
      dText(v, bx, by + s * 0.55f + 34, 14, 0xFFFFFFFFu, sp.name + "  Lv " + std::to_string(lvl), -2.0f);
    }
    if (g_talk && t < g_bubbleUntil && !g_bubble.empty()) bubble(v, bx, by - s * 0.62f, g_bubble, W);
    if (t < g_starUntil) drawStar(v, g_starX * W, g_starY * H, 20, t);
    if (t < g_toastUntil) {
      dRect(v, W / 2 - 170, 12, 340, 34, 17, 0xE0201A33u);
      dText(v, W / 2, 35, 16, 0xFFFFFFFFu, g_toast, -2.0f);
    }
  }
  if (g_enabled.load() && g_panel) {
    const Lay l = layout(W, H);
    softShadow(v, l.panel.x, l.panel.y, l.panel.w, l.panel.h, 16);
    dRect(v, l.panel.x - 2, l.panel.y - 2, l.panel.w + 4, l.panel.h + 4, 18, 0xFFF472B6u);
    dRect(v, l.panel.x, l.panel.y, l.panel.w, l.panel.h, 16, 0xF8FFF6FBu);
    dRect(v, l.panel.x, l.panel.y, l.panel.w, 40, 16, 0xFFFBCFE8u);
    dText(v, l.panel.x + 40, l.panel.y + 29, 21, 0xFF9D3C7E, "Buddy Pack");
    drawStar(v, l.panel.x + 22, l.panel.y + 20, 8, t);
    button(v, l.close, 0xFFE5484Du, "Close", 14);
    const char *tabs[3] = {"Choose", "Tasks", "My Buddy"};
    for (int i = 0; i < 3; ++i) button(v, l.tab[i], g_tab == i ? 0xFFEC4899u : 0xFFB39DDBu, tabs[i], 15);
    if (g_tab == 0) {
      for (int i = 0; i < 6; ++i) button(v, l.chip[i], g_cat == i ? 0xFFF472B6u : 0xFFC9B6E8u, kCatName[i], 12);
      const std::vector<int> list = catList();
      const int pages = std::max(1, static_cast<int>((list.size() + 5) / 6));
      g_page = std::clamp(g_page, 0, pages - 1);
      for (int i = 0; i < 6; ++i) {
        const size_t idx = static_cast<size_t>(g_page) * 6 + static_cast<size_t>(i);
        if (idx >= list.size()) break;
        const Species &c = g_roster[static_cast<size_t>(list[idx])];
        const Rect r = l.card[i];
        const bool sel = c.name == g_active;
        dRect(v, r.x - (sel ? 2 : 0), r.y - (sel ? 2 : 0), r.w + (sel ? 4 : 0), r.h + (sel ? 4 : 0), 12, sel ? 0xFF3DBE7Au : 0x00000000u);
        dRect(v, r.x, r.y, r.w, r.h, 10, 0xFFFFEAF4u);
        const int cl = levelOf(xpOf(c.name));
        drawBuddy(v, r.x + r.w * 0.30f, r.y + r.h * 0.52f, r.h * 0.78f, c, stageOfLevel(cl), t, 0, 0);
        dText(v, r.x + r.w * 0.52f, r.y + 24, c.name.size() > 10 ? 12.0f : 15.0f, 0xFF5B3A6B, c.name);
        dText(v, r.x + r.w * 0.52f, r.y + 46, 13, 0xFF8E6BA8, "Lv " + std::to_string(cl));
        if (c.rarity == 1) dText(v, r.x + r.w * 0.52f, r.y + 66, 13, 0xFFD97706, "RARE - talks");
        if (!unlocked(c)) { dRect(v, r.x, r.y, r.w, r.h, 10, 0xD0EADCF5u); dText(v, r.x + r.w / 2, r.y + r.h / 2, 14, 0xFF5B3A6B, "Locked: finish 5 tasks", -2.0f); }
      }
      button(v, l.prev, 0xFFB39DDBu, "< Prev", 15);
      button(v, l.next, 0xFFB39DDBu, "Next >", 15);
      dText(v, l.content.x + l.content.w / 2, l.content.y + l.content.h - 12, 14, 0xFF8E6BA8, "Page " + std::to_string(g_page + 1) + "/" + std::to_string(pages), -2.0f);
    } else if (g_tab == 1) {
      for (int i = 0; i < 4; ++i) {
        const Task &tk = g_tasks[i];
        const float y = l.content.y + 6 + static_cast<float>(i) * 74.0f;
        dRect(v, l.content.x, y, l.content.w, 68, 12, 0xFFFFEAF4u);
        dText(v, l.content.x + 12, y + 24, 16, 0xFF5B3A6B, taskText(tk));
        const float bw = l.content.w - 140;
        dRect(v, l.content.x + 12, y + 40, bw, 12, 6, 0xFFEBD9F7u);
        dRect(v, l.content.x + 12, y + 40, bw * std::clamp(static_cast<float>(tk.progress) / static_cast<float>(tk.target), 0.0f, 1.0f), 12, 6, 0xFF3DBE7Au);
        dText(v, l.content.x + 12, y + 62, 13, 0xFF8E6BA8, (tk.kind == 6 ? std::string(kServerName[g_server]) + " task   " : std::to_string(tk.progress) + " / " + std::to_string(tk.target) + "   ") + "Reward: " + std::to_string(tk.reward) + " XP");
        const Rect cb = taskClaim(l, i);
        if (tk.claimed) button(v, cb, 0xFFC9B6E8u, "Done", 15);
        else if (tk.kind == 6) button(v, cb, 0xFFEC4899u, "I did it!", 15);
        else button(v, cb, tk.progress >= tk.target ? 0xFFEC4899u : 0xFFCDBDE6u, "Claim", 15);
      }
    } else {
      const Species &c = activeSp();
      const int cl = levelOf(xpOf(c.name)), st = stageOfLevel(cl);
      dRect(v, l.content.x, l.content.y, l.content.w * 0.48f, l.content.h - 8, 14, 0xFFFFEAF4u);
      drawBuddy(v, l.content.x + l.content.w * 0.24f, l.content.y + l.content.h * 0.50f, l.content.h * 0.78f, c, st, t, t < g_hopUntil ? 1 : 0, 0);
      const float tx = l.content.x + l.content.w * 0.52f;
      dText(v, tx, l.content.y + 26, 22, 0xFF5B3A6B, c.name);
      dText(v, tx, l.content.y + 52, 16, 0xFFD97706, c.evo[st] + (c.rarity ? "  (RARE)" : ""));
      dText(v, tx, l.content.y + 78, 16, 0xFF5B3A6B, "Level " + std::to_string(cl) + (cl >= 30 ? " (MAX)" : ""));
      const int a = xpAtLevel(cl), b = cl >= 30 ? a + 1 : xpAtLevel(cl + 1);
      const float f = cl >= 30 ? 1.0f : std::clamp(static_cast<float>(xpOf(c.name) - a) / static_cast<float>(std::max(1, b - a)), 0.0f, 1.0f);
      dRect(v, tx, l.content.y + 90, l.content.w * 0.46f, 14, 7, 0xFFEBD9F7u);
      dRect(v, tx, l.content.y + 90, l.content.w * 0.46f * f, 14, 7, 0xFFEC4899u);
      dText(v, tx, l.content.y + 124, 14, 0xFF8E6BA8, "XP " + std::to_string(xpOf(c.name)) + (cl >= 30 ? "" : " / " + std::to_string(b)));
      const int nextEvo = st == 0 ? 10 : st == 1 ? 20 : 0;
      dText(v, tx, l.content.y + 146, 14, 0xFF8E6BA8, nextEvo ? "Evolves at level " + std::to_string(nextEvo) : "Fully evolved!");
      dText(v, tx, l.content.y + 168, 13, 0xFF9C7BB0, c.rarity ? "Rare: talks about time, tasks, levels" : "Makes cute sounds. Rare ones talk!");
      {
        const float jw = l.content.w * 0.46f;
        dText(v, tx, l.content.y + 192, 13, 0xFF9C7BB0, std::string("Happiness: ") + (g_joy >= 80 ? "Super happy!" : g_joy >= 50 ? "Happy" : g_joy >= 25 ? "Okay" : "Lonely"));
        dRect(v, tx, l.content.y + 198, jw, 10, 5, 0xFFEBD9F7u);
        dRect(v, tx, l.content.y + 198, jw * static_cast<float>(g_joy / 100.0), 10, 5, 0xFFFFC53Du);
      }
      button(v, feedBtn(l), 0xFF3DBE7Au, "Feed", 16);
      button(v, petBtn(l), 0xFFEC4899u, "Pet", 16);
      dText(v, tx, l.content.y + l.content.h - 100, 13, 0xFF9C7BB0, "Tasks done: " + std::to_string(g_tasksDone));
    }
  }
  pl::modmenu::submitDrawCommands(kModuleId, v);
}

// ------------------------------------------------------------------ logic tick (lock held)
void tick(double dt) {
  const double t = nowS();
  if (!g_enabled.load()) return;
  if (todayId() != g_day) { makeTasks(todayId()); saveState(); }
  g_playSec += dt; g_sessionSec += dt; g_dayPlaySec += dt;
  if (g_playSec >= 60.0) { // each minute: passive xp + task progress
    g_playSec -= 60.0;
    ++g_totalPlayMin;
    addXp(1);
    progress(1, 1);
    if (g_sessionSec / 60.0 >= 1) progress(4, 0);
    saveState();
  }
  for (Task &tk : g_tasks) if (tk.kind == 4 && !tk.claimed) tk.progress = std::min(tk.target, static_cast<int>(g_sessionSec / 60.0));
  {
    const float fdt = static_cast<float>(dt);
    float tx = g_tgtX, ty = g_posY;
    if (g_dragging) { tx = g_posX; }
    else if (t > g_nextWander && t > g_restUntil) {
      if (rng() % 6 == 0) { g_restUntil = t + 2 + static_cast<double>(rng() % 4); }
      else { g_tgtX = std::clamp(g_posX + (static_cast<float>(rng() % 200) / 200.0f - 0.5f) * (g_anchor == 1 ? 0.18f : 0.34f), 0.05f, 0.95f); }
      g_nextWander = t + 2 + static_cast<double>(rng() % 4);
    }
    if (!g_dragging) tx = g_tgtX;
    const float dx = tx - g_curX;
    const float speed = g_dragging ? 0.45f : 0.16f;
    g_moving = std::fabs(dx) > 0.006f && (g_dragging || t > g_restUntil);
    if (g_moving) { g_curX += std::clamp(dx, -speed * fdt, speed * fdt); g_face = dx > 0 ? 1 : -1; }
    g_curY += std::clamp(ty - g_curY, -0.5f * fdt, 0.5f * fdt);
  }
  g_joy = std::max(0.0, g_joy - dt * 0.02); // slow decay: ~1 point per 50 s
  if (g_joy >= 80 && t > g_nextDance && !g_dragging && t > g_hopUntil) { g_hopUntil = t + 1.4; g_nextDance = t + 18 + static_cast<double>(rng() % 20); }
  if (g_joy < 25 && t > g_nextSad && t > g_bubbleUntil) {
    g_bubble = "I feel lonely... pet me?"; g_bubbleUntil = t + 4; g_nextSad = t + 150;
  }
  if (t > g_blinkAt + 3.0 + static_cast<double>(rng() % 3)) g_blinkAt = t + 0.15;
  if (g_nextTalk == 0) g_nextTalk = t + 6;
  if (t > g_nextTalk && t > g_bubbleUntil) {
    const bool rare = activeSp().rarity == 1;
    if (g_sessionSec > 45 * 60 && rng() % 4 == 0 && rare) speak(6); else speak(0);
    g_nextTalk = t + (rare ? 45 + rng() % 70 : 120 + rng() % 120);
  }
  if (t > g_nextStar && t > g_starUntil) {
    g_starX = std::clamp(g_posX + (static_cast<float>(rng() % 100) / 100.0f - 0.5f) * 0.3f, 0.05f, 0.95f);
    g_starY = std::clamp(g_posY - 0.15f - static_cast<float>(rng() % 100) / 700.0f, 0.1f, 0.9f);
    g_starUntil = t + 10;
    g_nextStar = t + 40 + rng() % 40;
  }
}

// ------------------------------------------------------------------ input (lock held inside handlers)
struct Touch { bool active = false; int pointer = -1; int target = 0, arg = 0; float sx = 0, sy = 0; bool drag = false; } g_touch;

int hitPanel(const Lay &l, float x, float y, int &arg) {
  arg = 0;
  if (l.close.has(x, y)) return 1;
  for (int i = 0; i < 3; ++i) if (l.tab[i].has(x, y)) { arg = i; return 2; }
  if (g_tab == 0) {
    for (int i = 0; i < 6; ++i) if (l.chip[i].has(x, y)) { arg = i; return 3; }
    if (l.prev.has(x, y)) return 5;
    if (l.next.has(x, y)) return 6;
    for (int i = 0; i < 6; ++i) if (l.card[i].has(x, y)) { arg = i; return 4; }
  } else if (g_tab == 1) {
    for (int i = 0; i < 4; ++i) if (taskClaim(l, i).has(x, y)) { arg = i; return 7; }
  } else {
    if (feedBtn(l).has(x, y)) return 8;
    if (petBtn(l).has(x, y)) return 9;
  }
  return 10; // inside panel, nothing
}

void pet() {
  g_hopUntil = nowS() + 0.8;
  g_lastAction = nowS();
  progress(2, 1);
  addJoy(8);
  voice(activeSp(), 0, "");
  speak(1);
}

bool onTouch(const pl::input::TouchEvent &e) {
  if (g_shutting.load() || !g_enabled.load()) return false;
  std::lock_guard<std::mutex> lock(g_m);
  float W, H;
  surface(W, H);
  const bool isDown = e.action == 0 || e.action == 5, isUp = e.action == 1 || e.action == 6, isMove = e.action == 2;
  if (g_touch.active) {
    if (e.pointerId != g_touch.pointer) return false;
    if (e.action == 3) { g_touch.active = false; return true; }
    if (g_touch.target == 100) { // buddy drag / tap
      if (isMove && (std::fabs(e.x - g_touch.sx) > 14 || std::fabs(e.y - g_touch.sy) > 14)) g_touch.drag = true;
      if (g_touch.drag) g_dragging = true;
      if (g_touch.drag && (isMove || isUp)) { g_posX = std::clamp(e.x / W, 0.04f, 0.96f); g_posY = std::clamp(e.y / H, 0.1f, 0.96f); }
      if (isUp) { if (!g_touch.drag) pet(); g_dragging = false; g_tgtX = g_posX; g_lastAction = nowS(); saveState(); g_touch.active = false; }
      return true;
    }
    if (g_touch.target == 101) { // star
      if (isUp) { g_touch.active = false; }
      return true;
    }
    if (!isUp) return true;
    g_touch.active = false;
    const Lay l = layout(W, H);
    int arg;
    const int hit = hitPanel(l, e.x, e.y, arg);
    if (hit != g_touch.target || (hit >= 2 && hit <= 7 && arg != g_touch.arg)) return true;
    switch (hit) {
      case 1: g_panel = false; saveState(); break;
      case 2: g_tab = arg; if (arg == 1) progress(0, 1); break;
      case 3: g_cat = arg; g_page = 0; break;
      case 4: {
        const std::vector<int> list = catList();
        const size_t idx = static_cast<size_t>(g_page) * 6 + static_cast<size_t>(arg);
        if (idx < list.size()) {
          const Species &c = g_roster[static_cast<size_t>(list[idx])];
          if (unlocked(c)) { g_active = c.name; g_hopUntil = nowS() + 1.0; speak(5); saveState(); }
          else toast("Finish 5 tasks to unlock rare buddies");
        }
        break;
      }
      case 5: g_page = std::max(0, g_page - 1); break;
      case 6: ++g_page; break;
      case 7: if (g_tasks[arg].kind == 6 && g_tasks[arg].progress < g_tasks[arg].target) g_tasks[arg].progress = g_tasks[arg].target; claim(arg); break;
      case 8: {
        if (g_feedsToday < 3) { ++g_feedsToday; addXp(5); addJoy(12); progress(3, 1); }
        else toast("Your buddy is full for today!");
        g_hopUntil = nowS() + 0.8; speak(7); saveState();
        break;
      }
      case 9: pet(); break;
      default: break;
    }
    return true;
  }
  if (!isDown) return false;
  if (g_panel) {
    const Lay l = layout(W, H);
    if (!l.panel.has(e.x, e.y)) return false;
    int arg;
    const int hit = hitPanel(l, e.x, e.y, arg);
    g_touch = {true, e.pointerId, hit, arg, e.x, e.y, false};
    return true;
  }
  const double t = nowS();
  if (t < g_starUntil) {
    const float dx = e.x - g_starX * W, dy = e.y - g_starY * H;
    if (dx * dx + dy * dy < 40.0f * 40.0f) {
      g_starUntil = 0;
      progress(5, 1);
      addXp(3);
      toast("Caught a star! +3 XP");
      g_touch = {true, e.pointerId, 101, 0, e.x, e.y, false};
      return true;
    }
  }
  if (buddyRect(W, H).has(e.x, e.y)) {
    g_touch = {true, e.pointerId, 100, 0, e.x, e.y, false};
    return true;
  }
  return false;
}

void ticker() {
  auto last = std::chrono::steady_clock::now();
  while (!g_shutting.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    const auto n = std::chrono::steady_clock::now();
    const double dt = std::chrono::duration<double>(n - last).count();
    last = n;
    std::lock_guard<std::mutex> lock(g_m);
    tick(dt);
    render();
  }
}

void onToggle(std::string_view id, bool on) {
  if (id != kModuleId) return;
  std::lock_guard<std::mutex> lock(g_m);
  g_enabled = on;
  if (on) { g_sessionSec = 0; g_nextTalk = 0; speak(5); }
  else { g_panel = false; render(); saveState(); }
}
void onConfigChanged(std::string_view id, std::string_view key, std::string_view value) {
  if (id != kModuleId) return;
  std::lock_guard<std::mutex> lock(g_m);
  const std::string v(value);
  if (key == "scale") g_scale = std::clamp(std::atoi(v.c_str()), 0, 2);
  else if (key == "server") { g_server = std::clamp(std::atoi(v.c_str()), 0, 6); makeServerTask(g_day, true); }
  else if (key == "anchor") {
    g_anchor = std::clamp(std::atoi(v.c_str()), 0, 2);
    if (g_anchor == 1) { g_posX = 0.58f; g_posY = 0.80f; g_tgtX = g_posX; }   // stands next to you in 3rd person
    else if (g_anchor == 2) { g_posX = 0.10f; g_posY = 0.82f; g_tgtX = g_posX; }
  }
  else if (key == "voiceOn") g_voiceOn = v == "true";
  else if (key == "volume") g_volume = std::clamp(std::atoi(v.c_str()), 0, 100);
  else if (key == "view") g_view = std::clamp(std::atoi(v.c_str()), 0, 1);
  else if (key == "talk") g_talk = v == "true";
  else if (key == "bar") g_bar = v == "true";
  else if (key == "openPanel") g_panel = true;
  else if (key == "resetPos") { g_posX = 0.12f; g_posY = 0.62f; g_tgtX = g_posX; g_curX = g_posX; g_curY = g_posY; }
  saveState();
}

const char *kIconSvg =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 128 128'>"
    "<defs><linearGradient id='g' x1='0' y1='0' x2='1' y2='1'><stop offset='0' stop-color='#fbbf24'/><stop offset='1' stop-color='#f472b6'/></linearGradient></defs>"
    "<rect width='128' height='128' rx='28' fill='url(#g)'/>"
    "<circle cx='64' cy='70' r='34' fill='#fff7e8'/>"
    "<polygon points='36,50 44,18 62,40' fill='#fff7e8'/><polygon points='92,50 84,18 66,40' fill='#fff7e8'/>"
    "<polygon points='41,42 45,28 54,38' fill='#ffb3c6'/><polygon points='87,42 83,28 74,38' fill='#ffb3c6'/>"
    "<circle cx='52' cy='68' r='6' fill='#2a2233'/><circle cx='76' cy='68' r='6' fill='#2a2233'/>"
    "<circle cx='54' cy='66' r='2' fill='#fff'/><circle cx='78' cy='66' r='2' fill='#fff'/>"
    "<circle cx='44' cy='80' r='5' fill='#ff9fb5' opacity='.7'/><circle cx='84' cy='80' r='5' fill='#ff9fb5' opacity='.7'/>"
    "<path d='M58 82 q6 6 12 0' stroke='#2a2233' stroke-width='3' fill='none' stroke-linecap='round'/>"
    "<polygon points='106,16 109,25 118,26 111,32 114,41 106,36 98,41 101,32 94,26 103,25' fill='#fff'/></svg>";

} // namespace

class BuddyMod {
public:
  bool load(pl::mod::ModContext &context) {
    g_shutting = false;
    g_vm = context.javaVm();
    try { std::filesystem::create_directories(context.dataDir()); } catch (...) {}
    g_dir = context.dataDir().string();
    {
      std::lock_guard<std::mutex> lock(g_m);
      buildRoster();
      loadCustom(g_dir);
      loadPics(g_dir);
      loadState();
      g_curX = g_tgtX = g_posX; g_curY = g_posY; g_lastAction = nowS();
      if (findSpecies(g_active) < 0 || g_roster[static_cast<size_t>(findSpecies(g_active))].name != g_active) g_active = g_roster[0].name;
      if (todayId() != g_day) makeTasks(todayId());
    }
    using pl::modmenu::ConfigType;
    const bool ok =
        pl::modmenu::ModuleBuilder(kModuleId, "Buddy Pack")
            .description("A cute companion on your screen. Level it up with daily tasks and evolve it. Tap the Buddy icon to choose one.")
            .defaultEnabled(false)
            .hideInHudEditor(true)
            .onToggle(onToggle)
            .config("openPanel", "Open Buddy menu", ConfigType::Button, "true")
            .config("scale", "Buddy size", ConfigType::Radio, std::to_string(g_scale), "Small,Medium,Large")
            .config("server", "Where are you playing?", ConfigType::Radio, std::to_string(g_server), "Single-player,Hive,CubeCraft,Lifeboat,NetherGames,Galaxite,Other server")
            .config("anchor", "Buddy position", ConfigType::Radio, std::to_string(g_anchor), "Free (drag me),Next to me (3rd person view),Bottom-left corner")
            .config("voiceOn", "Sounds", ConfigType::Toggle, g_voiceOn ? "true" : "false")
            .config("view", "Buddy look", ConfigType::Radio, std::to_string(g_view), "Front (cute),Side (walking)")
            .config("resetPos", "Reset buddy position", ConfigType::Button, "true")
            .onConfigChanged(onConfigChanged)
            .registerModule();
    (void)pl::modmenu::ButtonBuilder(kButtonId, "Buddy Pack")
        .moduleId(kModuleId)
        .label("Buddy")
        .behavior(pl::modmenu::ButtonBehavior::Click)
        .svgIcon(kIconSvg, true)
        .onEvent([](std::string_view, pl::modmenu::ButtonEvent ev, float) {
          if (ev == pl::modmenu::ButtonEvent::Click) { std::lock_guard<std::mutex> lock(g_m); g_panel = !g_panel; }
        })
        .registerButton();
    pl::input::registerTouchCallback(onTouch);
    g_ticker = std::thread(ticker);
    return ok;
  }
  bool enable(pl::mod::ModContext &) { return true; }
  bool disable(pl::mod::ModContext &) {
    std::lock_guard<std::mutex> lock(g_m);
    g_enabled = false;
    g_panel = false;
    return true;
  }
  bool unload(pl::mod::ModContext &) {
    g_shutting = true;
    g_enabled = false;
    pl::modmenu::unregisterButton(kButtonId);
    if (g_ticker.joinable()) g_ticker.join();
    pl::modmenu::submitDrawCommands(kModuleId, {});
    pl::modmenu::unregisterModule(kModuleId);
    return true;
  }
};

namespace {
BuddyMod g_mod;
}
#ifdef LEVI_SUITE
bool suite_buddy_load(pl::mod::ModContext &c) { return g_mod.load(c); }
bool suite_buddy_enable(pl::mod::ModContext &c) { return g_mod.enable(c); }
bool suite_buddy_disable(pl::mod::ModContext &c) { return g_mod.disable(c); }
bool suite_buddy_unload(pl::mod::ModContext &c) { return g_mod.unload(c); }
#else
PL_REGISTER_MOD(BuddyMod, g_mod)
#endif
