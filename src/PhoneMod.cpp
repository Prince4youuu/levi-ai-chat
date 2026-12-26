// Virtual Phone - a little phone that floats on your Minecraft screen (HUD layer only, never touches the game).
// Apps: Clock + Stopwatch, Calculator, Notes (real keyboard), Counter, Tic-Tac-Toe, Settings.
// Drag the top bar to move it. Tap the home bar at the bottom to go back to the home screen.
#include <android/log.h>
#include <jni.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <span>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "phone_assets.h"
#include "phone_dex.h"
#include "phone_icon.h"

#include <pl/Mod.hpp>
#include <pl/Input.hpp>
#include <pl/ModMenu.hpp>
#include <pl/ModMenuConfig.hpp>

namespace {

#if defined(LEVI_SKIN_ONLY)
constexpr const char *kModuleId = "levionic.module";
constexpr const char *kButtonId = "levionic.btn_open";
constexpr const char *kModName = "Levionic";
constexpr const char *kBtnLabel = "Skins";
constexpr bool kCallOnly = false;
constexpr bool kSkinOnly = true;
#elif defined(LEVI_CALL_ONLY)
constexpr const char *kModuleId = "levi_call.module";
constexpr const char *kButtonId = "levi_call.btn_open";
constexpr const char *kModName = "Levi Call";
constexpr const char *kBtnLabel = "Call";
constexpr bool kCallOnly = true;
constexpr bool kSkinOnly = false;
#else
constexpr const char *kModuleId = "levi_phone.module";
constexpr const char *kButtonId = "levi_phone.btn_open";
constexpr const char *kModName = "Virtual Phone";
constexpr const char *kBtnLabel = "Phone";
constexpr bool kCallOnly = false;
constexpr bool kSkinOnly = false;
#endif

using DrawCmd = pl::modmenu::DrawCommand;
using DrawType = pl::modmenu::DrawCommandType;
using CmdList = std::vector<DrawCmd>;

// ------------------------------------------------------------------ drawing helpers
struct Rect {
  float x = 0, y = 0, w = 0, h = 0;
  bool has(float px, float py) const { return px >= x && px <= x + w && py >= y && py <= y + h; }
};
struct Hot { Rect r; int id; };

void dRect(CmdList &v, float x, float y, float w, float h, float rad, uint32_t col) {
  DrawCmd c; c.type = DrawType::RectFilled; c.x = x; c.y = y; c.w = w; c.h = h; c.x3 = rad; c.color = col; v.push_back(std::move(c));
}
void dRect(CmdList &v, const Rect &r, float rad, uint32_t col) { dRect(v, r.x, r.y, r.w, r.h, rad, col); }
void dCircle(CmdList &v, float x, float y, float r, uint32_t col) {
  DrawCmd c; c.type = DrawType::CircleFilled; c.x = x; c.y = y; c.size = r; c.color = col; v.push_back(std::move(c));
}
void dLine(CmdList &v, float x1, float y1, float x2, float y2, float width, uint32_t col) {
  DrawCmd c; c.type = DrawType::Line; c.x = x1; c.y = y1; c.w = x2 - x1; c.h = y2 - y1; c.size = width; c.color = col; v.push_back(std::move(c));
}
// align: 0 = left, -1 = right, -2 = centre.  y is the text baseline.
void dText(CmdList &v, float x, float y, float size, uint32_t col, const std::string &t, float align = 0.0f) {
  DrawCmd c; c.type = DrawType::Text; c.x = x; c.y = y; c.size = size; c.color = col; c.text = t; c.w = align; v.push_back(std::move(c));
}
uint32_t shade(uint32_t c, float k) {
  auto ch = [&](int sh) { return static_cast<uint32_t>(std::clamp(static_cast<float>((c >> sh) & 255) * k, 0.0f, 255.0f)); };
  return 0xFF000000u | (ch(16) << 16) | (ch(8) << 8) | ch(0);
}
uint32_t alphaOf(uint32_t c, int a) { return (static_cast<uint32_t>(a) << 24) | (c & 0xFFFFFFu); }
double nowS() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
uint32_t rng() {
  static uint32_t s = static_cast<uint32_t>(std::time(nullptr)) | 1u;
  s ^= s << 13; s ^= s >> 17; s ^= s << 5;
  return s;
}

// ------------------------------------------------------------------ themes
struct Theme { const char *name; uint32_t bg, accent; };
const Theme kThemes[5] = {
    {"Ocean", 0xFF123A63u, 0xFF38BDF8u},
    {"Sunset", 0xFF4A1D3Fu, 0xFFFB923Cu},
    {"Forest", 0xFF14391Fu, 0xFF4ADE80u},
    {"Night", 0xFF14141Cu, 0xFFA78BFAu},
    {"Candy", 0xFF5B2A5Fu, 0xFFF472B6u},
};

// ------------------------------------------------------------------ app ids
enum App { HOME = 0, CLOCK = 1, CALC = 2, NOTES = 3, COUNTER = 4, GAME = 5, APPS = 6, BROWSER = 7, SETTINGS = 8 };
const char *kAppName[8] = {"Clock", "Calc", "Notes", "Counter", "Game", "Apps", "Browser", "Settings"};
enum TypeMode { TM_NONE = 0, TM_NOTE = 1, TM_URL = 2, TM_PAGE = 3 };

// real Android apps the phone can launch next to the game
struct Launch { const char *label; const char *pkg; const char *url; uint32_t col; const char *mark; };
const Launch kLaunch[6] = {
    {"YouTube", "com.google.android.youtube", "https://m.youtube.com", 0xFFDC2626u, ">"},
    {"YT Music", "com.google.android.apps.youtube.music", "https://music.youtube.com", 0xFFEF4444u, "o"},
    {"Instagram", "com.instagram.android", "https://www.instagram.com", 0xFFC026D3u, "IG"},
    {"Chrome", "com.android.chrome", "https://www.google.com", 0xFF2563EBu, "C"},
    {"WhatsApp", "com.whatsapp", "https://web.whatsapp.com", 0xFF16A34Au, "W"},
    {"Spotify", "com.spotify.music", "https://open.spotify.com", 0xFF15803Du, "S"},
};

// action ids for hit-testing
enum Act {
  A_POWER = 1, A_HOME = 2, A_DRAG = 99,
  A_APP = 10,        // 10..16 home icons
  A_LAUNCH = 30,     // 30..35 real-app shortcuts
  A_CALC = 100,      // 100..119 calculator keys
  A_NOTE = 200,      // 200..204 note slots
  A_NOTE_BACK = 290, A_NOTE_CLEAR = 291, A_NOTE_KEYS = 292, A_NOTE_AREA = 293,
  A_SW_TOGGLE = 400, A_SW_RESET = 401,
  A_CELL = 500,      // 500..508 tic-tac-toe cells
  A_NEWGAME = 510,
  A_THEME = 600,     // 600..604
  A_SIZE = 610,      // 610..612
  A_H24 = 620, A_RESETPOS = 621, A_EXT = 622,
  A_WEB = 800, A_BR_URL = 801, A_BR_BACK = 802, A_BR_FWD = 803, A_BR_RELOAD = 804, A_BR_DESK = 805, A_BR_KEYS = 806,
  A_CNT = 700,       // 700 + i*2 (minus), 701 + i*2 (plus)
  A_CNT_RESET = 720,
};

// ------------------------------------------------------------------ state (ONE mutex; every helper assumes it is held)
std::mutex g_m;
std::string g_dir;
std::atomic<bool> g_enabled{false}, g_shutting{false};
std::thread g_ticker;

bool g_open = true;
int g_app = HOME;
float g_px = 0.82f, g_py = 0.50f;   // phone centre as a fraction of the screen
int g_size = 1, g_theme = 0;
bool g_24h = true;
float g_u = 1.0f;                   // pixels per design unit (design phone is 800 tall)
double g_openedAt = 0;

// calculator
struct Calc { std::string disp = "0"; double acc = 0; char op = 0; bool fresh = true; bool err = false; } g_calc;

// notes
std::string g_notes[5];
int g_noteSel = -1;
bool g_typing = false;
int g_typeMode = TM_NONE;

// counters
const char *kCntName[4] = {"Kills", "Deaths", "Wins", "Points"};
int g_cnt[4] = {0, 0, 0, 0};

// stopwatch
bool g_swRun = false;
double g_swStart = 0, g_swAccum = 0;

// tic-tac-toe
int g_board[9] = {0};
int g_gstate = 0;   // 0 playing, 1 you won, 2 phone won, 3 draw
int g_wins = 0, g_losses = 0, g_draws = 0;

JavaVM *g_vm = nullptr;
std::string g_launchMsg;
double g_launchMsgUntil = 0;
std::vector<Hot> g_hots;
bool g_sentEmpty = false;

// in-phone browser (a WebView in a Java helper, drawn into an image)
constexpr int g_bw = 360, g_bh = 580;
int g_mode = 0;                     // 0 = floating window (real overlay), 1 = HUD phone
bool g_ext = false;                 // true = apps open outside (split-screen), false = inside the phone
std::string g_urlBuf;
bool g_urlFresh = false;
std::string g_brErr, g_brStatus = "starting", g_brTitle, g_brUrl;
int g_brProgress = 100;
long long g_lastFrame = -1;
int g_imgIdx = 0;
std::string g_imgId;
bool g_haveFrame = false, g_jbActive = false, g_desktop = false;
Rect g_webArea;

// ------------------------------------------------------------------ persistence
void saveNotes() {
  if (g_dir.empty()) return;
  for (int i = 0; i < 5; ++i) {
    std::ofstream f(g_dir + "/notes_" + std::to_string(i) + ".txt", std::ios::trunc | std::ios::binary);
    f << g_notes[i];
  }
}
void saveState() {
  if (g_dir.empty()) return;
  std::ofstream f(g_dir + "/phone.txt", std::ios::trunc);
  f << "px=" << g_px << "\npy=" << g_py << "\nsize=" << g_size << "\ntheme=" << g_theme << "\nh24=" << (g_24h ? 1 : 0) << "\next=" << (g_ext ? 1 : 0) << "\nmode=" << g_mode
    << "\nwins=" << g_wins << "\nlosses=" << g_losses << "\ndraws=" << g_draws << "\n";
  for (int i = 0; i < 4; ++i) f << "c" << i << "=" << g_cnt[i] << "\n";
}
void loadState() {
  {
    std::ifstream f(g_dir + "/phone.txt");
    std::string line;
    while (std::getline(f, line)) {
      const size_t e = line.find('=');
      if (e == std::string::npos) continue;
      const std::string k = line.substr(0, e), v = line.substr(e + 1);
      if (k == "px") g_px = std::clamp(static_cast<float>(std::atof(v.c_str())), 0.05f, 0.95f);
      else if (k == "py") g_py = std::clamp(static_cast<float>(std::atof(v.c_str())), 0.05f, 0.95f);
      else if (k == "size") g_size = std::clamp(std::atoi(v.c_str()), 0, 2);
      else if (k == "theme") g_theme = std::clamp(std::atoi(v.c_str()), 0, 4);
      else if (k == "h24") g_24h = v == "1";
      else if (k == "ext") g_ext = v == "1";
      else if (k == "mode") g_mode = std::clamp(std::atoi(v.c_str()), 0, 1);
      else if (k == "wins") g_wins = std::atoi(v.c_str());
      else if (k == "losses") g_losses = std::atoi(v.c_str());
      else if (k == "draws") g_draws = std::atoi(v.c_str());
      else if (k.size() == 2 && k[0] == 'c' && k[1] >= '0' && k[1] <= '3') g_cnt[k[1] - '0'] = std::clamp(std::atoi(v.c_str()), -99999, 999999);
    }
  }
  for (int i = 0; i < 5; ++i) {
    std::ifstream f(g_dir + "/notes_" + std::to_string(i) + ".txt", std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    g_notes[i] = ss.str();
    if (g_notes[i].size() > 800) g_notes[i].resize(800);
  }
}

// ------------------------------------------------------------------ small utilities
std::tm localNow() {
  std::time_t t = std::time(nullptr);
  std::tm tm{};
  localtime_r(&t, &tm);
  return tm;
}
std::string timeStr(bool secs) {
  const std::tm tm = localNow();
  char b[32];
  if (g_24h) {
    if (secs) std::snprintf(b, sizeof b, "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    else std::snprintf(b, sizeof b, "%02d:%02d", tm.tm_hour, tm.tm_min);
  } else {
    const int h = tm.tm_hour % 12 == 0 ? 12 : tm.tm_hour % 12;
    const char *ap = tm.tm_hour < 12 ? "AM" : "PM";
    if (secs) std::snprintf(b, sizeof b, "%d:%02d:%02d %s", h, tm.tm_min, tm.tm_sec, ap);
    else std::snprintf(b, sizeof b, "%d:%02d %s", h, tm.tm_min, ap);
  }
  return b;
}
std::string dateStr() {
  static const char *days[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
  static const char *mons[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  const std::tm tm = localNow();
  char b[48];
  std::snprintf(b, sizeof b, "%s, %d %s", days[tm.tm_wday % 7], tm.tm_mday, mons[tm.tm_mon % 12]);
  return b;
}
size_t utf8Len(const std::string &s) {
  size_t n = 0;
  for (unsigned char c : s) if ((c & 0xC0) != 0x80) ++n;
  return n;
}
std::vector<std::string> wrapText(const std::string &s, size_t per) {
  std::vector<std::string> out;
  std::string line;
  size_t cnt = 0;
  for (size_t i = 0; i < s.size();) {
    const unsigned char ch = static_cast<unsigned char>(s[i]);
    if (ch == '\n') { out.push_back(line); line.clear(); cnt = 0; ++i; continue; }
    size_t n = ch < 0x80 ? 1 : ch < 0xE0 ? 2 : ch < 0xF0 ? 3 : 4;
    n = std::min(n, s.size() - i);
    if (cnt >= per) {
      const size_t sp = line.rfind(' ');
      if (sp != std::string::npos && sp > 0) {
        out.push_back(line.substr(0, sp));
        line = line.substr(sp + 1);
        cnt = utf8Len(line);
      } else {
        out.push_back(line);
        line.clear();
        cnt = 0;
      }
    }
    line.append(s, i, n);
    ++cnt;
    i += n;
  }
  out.push_back(line);
  return out;
}
float U(float v) { return v * g_u; }
float FS(float v) { return std::max(10.0f, v * g_u); }

// ------------------------------------------------------------------ calculator
std::string fmtNum(double v) {
  if (!std::isfinite(v)) return "Error";
  char b[48];
  std::snprintf(b, sizeof b, "%.10g", v);
  std::string s = b;
  if (s.size() > 13) { std::snprintf(b, sizeof b, "%.6g", v); s = b; }
  return s;
}
double calcVal() { return std::atof(g_calc.disp.c_str()); }
void calcApply() {
  const double b = calcVal();
  double r = b;
  switch (g_calc.op) {
    case '+': r = g_calc.acc + b; break;
    case '-': r = g_calc.acc - b; break;
    case 'x': r = g_calc.acc * b; break;
    case '/': if (b == 0.0) { g_calc.err = true; g_calc.disp = "Error"; return; } r = g_calc.acc / b; break;
    default: break;
  }
  g_calc.disp = fmtNum(r);
  g_calc.acc = r;
}
void calcKey(const std::string &k) {
  if (g_calc.err && k != "C") { g_calc = Calc(); }
  if (k == "C") { g_calc = Calc(); return; }
  if (k.size() == 1 && k[0] >= '0' && k[0] <= '9') {
    if (g_calc.fresh || g_calc.disp == "0") { g_calc.disp = k; g_calc.fresh = false; }
    else if (g_calc.disp.size() < 12) g_calc.disp += k;
    return;
  }
  if (k == ".") {
    if (g_calc.fresh) { g_calc.disp = "0."; g_calc.fresh = false; }
    else if (g_calc.disp.find('.') == std::string::npos && g_calc.disp.size() < 12) g_calc.disp += ".";
    return;
  }
  if (k == "<") {
    if (!g_calc.fresh && g_calc.disp.size() > 1) { g_calc.disp.pop_back(); if (g_calc.disp == "-") g_calc.disp = "0"; }
    else { g_calc.disp = "0"; g_calc.fresh = true; }
    return;
  }
  if (k == "+/-") {
    if (g_calc.disp != "0") { if (g_calc.disp[0] == '-') g_calc.disp.erase(0, 1); else g_calc.disp.insert(0, "-"); }
    return;
  }
  if (k == "%") { g_calc.disp = fmtNum(calcVal() / 100.0); g_calc.fresh = true; return; }
  if (k == "=") {
    if (g_calc.op) { calcApply(); g_calc.op = 0; g_calc.fresh = true; }
    return;
  }
  // + - x /
  if (g_calc.op && !g_calc.fresh) { calcApply(); if (g_calc.err) return; }
  else g_calc.acc = calcVal();
  g_calc.op = k[0];
  g_calc.fresh = true;
}
const char *kCalcKeys[20] = {"C", "+/-", "%", "/", "7", "8", "9", "x", "4", "5", "6", "-", "1", "2", "3", "+", "0", ".", "<", "="};

// ------------------------------------------------------------------ notes / typing
void stopTyping() {
  if (g_typing) { g_typing = false; pl::input::hideKeyboard(); }
  g_typeMode = TM_NONE;
  saveNotes();
}
void startTyping(int mode = TM_NOTE) {
  g_typing = true;
  g_typeMode = mode;
  pl::input::showKeyboard();
}
void appendNote(const std::string &raw) {
  if (g_noteSel < 0 || g_noteSel > 4) return;
  std::string &n = g_notes[g_noteSel];
  for (char c : raw) {
    if (c == '\r') continue;
    if (static_cast<unsigned char>(c) < 32 && c != '\n') continue;
    if (n.size() >= 800) break;
    n.push_back(c);
  }
}
void backspaceNote() {
  if (g_noteSel < 0 || g_noteSel > 4) return;
  std::string &n = g_notes[g_noteSel];
  if (n.empty()) return;
  size_t k = n.size() - 1;
  while (k > 0 && (static_cast<unsigned char>(n[k]) & 0xC0) == 0x80) --k;
  n.erase(k);
}

// ------------------------------------------------------------------ tic-tac-toe
int winnerOf(const int *b) {
  static const int L[8][3] = {{0, 1, 2}, {3, 4, 5}, {6, 7, 8}, {0, 3, 6}, {1, 4, 7}, {2, 5, 8}, {0, 4, 8}, {2, 4, 6}};
  for (auto &l : L) if (b[l[0]] && b[l[0]] == b[l[1]] && b[l[1]] == b[l[2]]) return b[l[0]];
  return 0;
}
bool boardFull(const int *b) { for (int i = 0; i < 9; ++i) if (!b[i]) return false; return true; }
int minimax(int *b, bool aiTurn) {   // score from the phone's (O = 2) point of view
  const int w = winnerOf(b);
  if (w == 2) return 10;
  if (w == 1) return -10;
  if (boardFull(b)) return 0;
  int best = aiTurn ? -100 : 100;
  for (int i = 0; i < 9; ++i) {
    if (b[i]) continue;
    b[i] = aiTurn ? 2 : 1;
    const int s = minimax(b, !aiTurn);
    b[i] = 0;
    best = aiTurn ? std::max(best, s) : std::min(best, s);
  }
  return best;
}
void newGame() { for (int &c : g_board) c = 0; g_gstate = 0; }
void finishCheck() {
  const int w = winnerOf(g_board);
  if (w == 1) { g_gstate = 1; ++g_wins; saveState(); }
  else if (w == 2) { g_gstate = 2; ++g_losses; saveState(); }
  else if (boardFull(g_board)) { g_gstate = 3; ++g_draws; saveState(); }
}
void playCell(int i) {
  if (g_gstate != 0 || i < 0 || i > 8 || g_board[i]) return;
  g_board[i] = 1;
  finishCheck();
  if (g_gstate != 0) return;
  // phone's turn: mostly smart, sometimes a random slip so you can win
  std::vector<int> freeCells;
  for (int k = 0; k < 9; ++k) if (!g_board[k]) freeCells.push_back(k);
  int pick = freeCells[rng() % freeCells.size()];
  if (rng() % 100 >= 25) {
    int best = -1000;
    for (int k : freeCells) {
      g_board[k] = 2;
      const int s = minimax(g_board, false);
      g_board[k] = 0;
      if (s > best) { best = s; pick = k; }
    }
  }
  g_board[pick] = 2;
  finishCheck();
}


// ------------------------------------------------------------------ launching real apps (opens them beside the game)
// FLAG_ACTIVITY_NEW_TASK (0x10000000) | FLAG_ACTIVITY_LAUNCH_ADJACENT (0x00001000): when Minecraft is already in
// split-screen / pop-up mode the app opens next to it, so the game keeps running.
bool launchApp(const Launch &L) {
  if (!g_vm) return false;
  JNIEnv *env = nullptr;
  bool attached = false;
  const jint st = g_vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6);
  if (st == JNI_EDETACHED) {
#ifdef __ANDROID__
    if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return false;
#else
    if (g_vm->AttachCurrentThread(reinterpret_cast<void **>(&env), nullptr) != JNI_OK) return false;
#endif
    attached = true;
  } else if (st != JNI_OK || !env) return false;
  bool ok = false;
  env->PushLocalFrame(48);
  auto clr = [&]() { if (env->ExceptionCheck()) env->ExceptionClear(); };
  do {
    jclass atc = env->FindClass("android/app/ActivityThread");
    clr();
    if (!atc) break;
    jmethodID cur = env->GetStaticMethodID(atc, "currentApplication", "()Landroid/app/Application;");
    clr();
    if (!cur) break;
    jobject app = env->CallStaticObjectMethod(atc, cur);
    clr();
    if (!app) break;
    jclass appc = env->GetObjectClass(app);
    jmethodID getPm = env->GetMethodID(appc, "getPackageManager", "()Landroid/content/pm/PackageManager;");
    clr();
    jobject intent = nullptr;
    if (getPm) {
      jobject pm = env->CallObjectMethod(app, getPm);
      clr();
      if (pm) {
        jclass pmc = env->GetObjectClass(pm);
        jmethodID getLi = env->GetMethodID(pmc, "getLaunchIntentForPackage", "(Ljava/lang/String;)Landroid/content/Intent;");
        clr();
        if (getLi) { intent = env->CallObjectMethod(pm, getLi, env->NewStringUTF(L.pkg)); clr(); }
      }
    }
    jclass ic = env->FindClass("android/content/Intent");
    clr();
    if (!ic) break;
    if (!intent) {   // app not installed: open its website instead
      jclass uric = env->FindClass("android/net/Uri");
      jmethodID parse = env->GetStaticMethodID(uric, "parse", "(Ljava/lang/String;)Landroid/net/Uri;");
      clr();
      jobject uri = parse ? env->CallStaticObjectMethod(uric, parse, env->NewStringUTF(L.url)) : nullptr;
      clr();
      jmethodID ictor = env->GetMethodID(ic, "<init>", "(Ljava/lang/String;Landroid/net/Uri;)V");
      clr();
      if (!uri || !ictor) break;
      intent = env->NewObject(ic, ictor, env->NewStringUTF("android.intent.action.VIEW"), uri);
      clr();
    }
    if (!intent) break;
    jmethodID addF = env->GetMethodID(ic, "addFlags", "(I)Landroid/content/Intent;");
    clr();
    if (!addF) break;
    env->CallObjectMethod(intent, addF, 0x10000000 | 0x00001000);
    clr();
    jmethodID sa = env->GetMethodID(appc, "startActivity", "(Landroid/content/Intent;)V");
    clr();
    if (!sa) break;
    env->CallVoidMethod(app, sa, intent);
    ok = !env->ExceptionCheck();
    clr();
  } while (false);
  env->PopLocalFrame(nullptr);
  if (attached) g_vm->DetachCurrentThread();
  return ok;
}

// ------------------------------------------------------------------ in-phone browser bridge (Java helper loaded from embedded dex)
struct Jb {
  jclass cls = nullptr;
  jobject buf = nullptr;
  jobject loader = nullptr;
  jclass ovCls = nullptr;
  jmethodID oShow = nullptr, oHide = nullptr, oToggle = nullptr, oDestroy = nullptr, oPro = nullptr;
  bool ok = false, started = false, ovOk = false;
  jmethodID mStart = nullptr, mLoad = nullptr, mBack = nullptr, mFwd = nullptr, mReload = nullptr, mTap = nullptr, mScroll = nullptr,
            mText = nullptr, mDel = nullptr, mEnter = nullptr, mActive = nullptr, mDesktop = nullptr, mFrame = nullptr, mTitle = nullptr,
            mUrl = nullptr, mProg = nullptr, mStatus = nullptr, mBuffer = nullptr, mShutdown = nullptr;
} g_jb;

struct EnvScope {
  JNIEnv *env = nullptr;
  bool at = false;
  EnvScope() {
    if (!g_vm) return;
    const jint st = g_vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6);
    if (st == JNI_EDETACHED) {
#ifdef __ANDROID__
      if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) { env = nullptr; return; }
#else
      if (g_vm->AttachCurrentThread(reinterpret_cast<void **>(&env), nullptr) != JNI_OK) { env = nullptr; return; }
#endif
      at = true;
    } else if (st != JNI_OK) env = nullptr;
  }
  ~EnvScope() { if (at && g_vm) g_vm->DetachCurrentThread(); }
};

std::string jstr(JNIEnv *env, jstring s) {
  if (!s) return "";
  const char *c = env->GetStringUTFChars(s, nullptr);
  std::string r = c ? c : "";
  if (c) env->ReleaseStringUTFChars(s, c);
  env->DeleteLocalRef(s);
  return r;
}
std::string takeExc(JNIEnv *env) {
  if (!env->ExceptionCheck()) return "";
  jthrowable t = env->ExceptionOccurred();
  env->ExceptionClear();
  std::string r = "java exception";
  jclass oc = env->FindClass("java/lang/Object");
  jmethodID ts = oc ? env->GetMethodID(oc, "toString", "()Ljava/lang/String;") : nullptr;
  if (env->ExceptionCheck()) env->ExceptionClear();
  if (ts && t) {
    jstring js = static_cast<jstring>(env->CallObjectMethod(t, ts));
    if (env->ExceptionCheck()) env->ExceptionClear(); else r = jstr(env, js);
  }
  return r;
}
// UTF-8 -> Java string (via UTF-16, so emoji and odd bytes are safe)
jstring toJ(JNIEnv *env, const std::string &s) {
  std::vector<jchar> u;
  for (size_t i = 0; i < s.size();) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    uint32_t cp = 0xFFFD;
    size_t n = 1;
    if (c < 0x80) cp = c;
    else if ((c >> 5) == 6 && i + 1 < s.size()) { cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu); n = 2; }
    else if ((c >> 4) == 14 && i + 2 < s.size()) { cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) | (static_cast<unsigned char>(s[i + 2]) & 0x3Fu); n = 3; }
    else if ((c >> 3) == 30 && i + 3 < s.size()) { cp = ((c & 0x07u) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12) | ((static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6) | (static_cast<unsigned char>(s[i + 3]) & 0x3Fu); n = 4; }
    i += n;
    if (cp >= 0x10000) { cp -= 0x10000; u.push_back(static_cast<jchar>(0xD800 + (cp >> 10))); u.push_back(static_cast<jchar>(0xDC00 + (cp & 0x3FF))); }
    else u.push_back(static_cast<jchar>(cp));
  }
  return env->NewString(u.data(), static_cast<jsize>(u.size()));
}

bool jbLoadDex() {
  if (g_jb.ok) return true;
  if (kPhoneDexLen < 200) { g_brErr = "Java helper was not built into this version"; return false; }
  EnvScope es;
  JNIEnv *env = es.env;
  if (!env) { g_brErr = "Could not reach Java"; return false; }
  env->PushLocalFrame(64);
  bool ok = false;
  auto clr = [&]() { if (env->ExceptionCheck()) env->ExceptionClear(); };
  do {
    jclass atc = env->FindClass("android/app/ActivityThread");
    clr();
    jmethodID cur = atc ? env->GetStaticMethodID(atc, "currentApplication", "()Landroid/app/Application;") : nullptr;
    clr();
    jobject app = cur ? env->CallStaticObjectMethod(atc, cur) : nullptr;
    clr();
    if (!app) { g_brErr = "No Android app context"; break; }
    jclass appc = env->GetObjectClass(app);
    jmethodID gcc = env->GetMethodID(appc, "getCodeCacheDir", "()Ljava/io/File;");
    clr();
    jobject dirF = gcc ? env->CallObjectMethod(app, gcc) : nullptr;
    clr();
    jclass fc = env->FindClass("java/io/File");
    jmethodID gap = fc ? env->GetMethodID(fc, "getAbsolutePath", "()Ljava/lang/String;") : nullptr;
    clr();
    if (!dirF || !gap) { g_brErr = "No code cache folder"; break; }
    const std::string base = jstr(env, static_cast<jstring>(env->CallObjectMethod(dirF, gap))) + "/levi_phone";
    clr();
    mkdir(base.c_str(), 0700);
    mkdir((base + "/opt").c_str(), 0700);
    const std::string dex = base + "/phone_browser.dex";
    chmod(dex.c_str(), 0600);
    unlink(dex.c_str());
    {
      std::ofstream f(dex, std::ios::binary | std::ios::trunc);
      f.write(reinterpret_cast<const char *>(kPhoneDex), static_cast<std::streamsize>(kPhoneDexLen));
      if (!f) { g_brErr = "Could not write helper file"; break; }
    }
    chmod(dex.c_str(), 0400);   // Android refuses writable dex files
    jmethodID gcl = env->GetMethodID(appc, "getClassLoader", "()Ljava/lang/ClassLoader;");
    clr();
    jobject parent = gcl ? env->CallObjectMethod(app, gcl) : nullptr;
    clr();
    jclass dcl = env->FindClass("dalvik/system/DexClassLoader");
    jmethodID dctor = dcl ? env->GetMethodID(dcl, "<init>", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/ClassLoader;)V") : nullptr;
    clr();
    if (!dctor) { g_brErr = "DexClassLoader missing"; break; }
    jstring jdex = env->NewStringUTF(dex.c_str());
    jstring jopt = env->NewStringUTF((base + "/opt").c_str());
    jobject loader = env->NewObject(dcl, dctor, jdex, jopt, static_cast<jstring>(nullptr), parent);
    if (!loader) { g_brErr = "Loader: " + takeExc(env); break; }
    g_jb.loader = env->NewGlobalRef(loader);
    jclass clc = env->FindClass("java/lang/ClassLoader");
    jmethodID lc = clc ? env->GetMethodID(clc, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;") : nullptr;
    clr();
    jobject pb = lc ? env->CallObjectMethod(loader, lc, env->NewStringUTF("levi.phone.PhoneBrowser")) : nullptr;
    if (!pb) { g_brErr = "Load class: " + takeExc(env); break; }
    g_jb.cls = static_cast<jclass>(env->NewGlobalRef(pb));
    auto sm = [&](const char *n, const char *sig) { jmethodID m = env->GetStaticMethodID(g_jb.cls, n, sig); clr(); return m; };
    g_jb.mStart = sm("start", "(II)V");
    g_jb.mLoad = sm("load", "(Ljava/lang/String;)V");
    g_jb.mBack = sm("back", "()V");
    g_jb.mFwd = sm("forward", "()V");
    g_jb.mReload = sm("reload", "()V");
    g_jb.mTap = sm("tap", "(II)V");
    g_jb.mScroll = sm("scroll", "(IIII)V");
    g_jb.mText = sm("typeText", "(Ljava/lang/String;)V");
    g_jb.mDel = sm("backspace", "()V");
    g_jb.mEnter = sm("enter", "()V");
    g_jb.mActive = sm("setActive", "(Z)V");
    g_jb.mDesktop = sm("setDesktop", "(Z)V");
    g_jb.mFrame = sm("frame", "()J");
    g_jb.mTitle = sm("title", "()Ljava/lang/String;");
    g_jb.mUrl = sm("url", "()Ljava/lang/String;");
    g_jb.mProg = sm("progress", "()I");
    g_jb.mStatus = sm("status", "()Ljava/lang/String;");
    g_jb.mBuffer = sm("buffer", "()Ljava/nio/ByteBuffer;");
    g_jb.mShutdown = sm("shutdown", "()V");
    if (!g_jb.mStart || !g_jb.mLoad || !g_jb.mTap || !g_jb.mScroll || !g_jb.mText || !g_jb.mFrame || !g_jb.mBuffer || !g_jb.mStatus) { g_brErr = "Helper methods missing"; break; }
    g_jb.ok = true;
    g_brErr.clear();
    ok = true;
  } while (false);
  env->PopLocalFrame(nullptr);
  return ok;
}
bool jbEnsure() {
  if (!g_vm) { g_brErr = "No Java VM"; return false; }
  if (!g_jb.ok && !jbLoadDex()) return false;
  if (!g_jb.started) {
    EnvScope es;
    if (!es.env) { g_brErr = "Could not reach Java"; return false; }
    es.env->CallStaticVoidMethod(g_jb.cls, g_jb.mStart, static_cast<jint>(g_bw), static_cast<jint>(g_bh));
    const std::string ex = takeExc(es.env);
    if (!ex.empty()) { g_brErr = "Start: " + ex; return false; }
    g_jb.started = true;
    g_lastFrame = -1;
    g_haveFrame = false;
  }
  return true;
}
void jbVoid(jmethodID m) {
  if (!g_jb.started || !m) return;
  EnvScope es;
  if (!es.env) return;
  es.env->CallStaticVoidMethod(g_jb.cls, m);
  takeExc(es.env);
}
void jbBool(jmethodID m, bool v) {
  if (!g_jb.started || !m) return;
  EnvScope es;
  if (!es.env) return;
  es.env->CallStaticVoidMethod(g_jb.cls, m, static_cast<jboolean>(v ? JNI_TRUE : JNI_FALSE));
  takeExc(es.env);
}
void jbStr(jmethodID m, const std::string &t) {
  if (!g_jb.started || !m) return;
  EnvScope es;
  if (!es.env) return;
  jstring js = toJ(es.env, t);
  es.env->CallStaticVoidMethod(g_jb.cls, m, js);
  es.env->DeleteLocalRef(js);
  takeExc(es.env);
}
void jbLoad(const std::string &u) { if (jbEnsure()) jbStr(g_jb.mLoad, u); }
void jbTap(int x, int y) {
  if (!g_jb.started) return;
  EnvScope es;
  if (!es.env) return;
  es.env->CallStaticVoidMethod(g_jb.cls, g_jb.mTap, static_cast<jint>(x), static_cast<jint>(y));
  takeExc(es.env);
}
void jbScroll(int x, int y, int dx, int dy) {
  if (!g_jb.started) return;
  EnvScope es;
  if (!es.env) return;
  es.env->CallStaticVoidMethod(g_jb.cls, g_jb.mScroll, static_cast<jint>(x), static_cast<jint>(y), static_cast<jint>(dx), static_cast<jint>(dy));
  takeExc(es.env);
}
void jbShutdown() {
  if (g_jb.started) jbVoid(g_jb.mShutdown);
  g_jb.started = false;
}
// copy the newest page picture into the overlay (called from the draw tick, lock held)
void pollBrowser() {
  if (!g_jb.ok || !g_jb.started) return;
  EnvScope es;
  JNIEnv *env = es.env;
  if (!env) return;
  g_brStatus = jstr(env, static_cast<jstring>(env->CallStaticObjectMethod(g_jb.cls, g_jb.mStatus)));
  g_brTitle = jstr(env, static_cast<jstring>(env->CallStaticObjectMethod(g_jb.cls, g_jb.mTitle)));
  g_brUrl = jstr(env, static_cast<jstring>(env->CallStaticObjectMethod(g_jb.cls, g_jb.mUrl)));
  g_brProgress = env->CallStaticIntMethod(g_jb.cls, g_jb.mProg);
  const long long f = env->CallStaticLongMethod(g_jb.cls, g_jb.mFrame);
  if (!g_jb.buf) {
    jobject b = env->CallStaticObjectMethod(g_jb.cls, g_jb.mBuffer);
    if (b) g_jb.buf = env->NewGlobalRef(b);
  }
  if (g_jb.buf && f != g_lastFrame) {
    void *px = env->GetDirectBufferAddress(g_jb.buf);
    if (px) {
      const std::string id = std::string("levi_phone_web") + (g_imgIdx ^ 1 ? "1" : "0");
      if (pl::modmenu::registerImage(id, std::span<const unsigned char>(static_cast<const unsigned char *>(px), static_cast<size_t>(g_bw) * g_bh * 4), g_bw, g_bh)) {
        g_imgIdx ^= 1;
        g_imgId = id;
        g_lastFrame = f;
        g_haveFrame = true;
      }
    }
  }
  const std::string ex = takeExc(env);
  if (!ex.empty()) g_brErr = ex;
}

// ------------------------------------------------------------------ floating window (real Android overlay) bridge
bool overlayEnsure() {
  if (!g_vm) { g_brErr = "No Java VM"; return false; }
  if (!g_jb.ok && !jbLoadDex()) return false;
  if (g_jb.ovOk) return true;
  EnvScope es;
  JNIEnv *env = es.env;
  if (!env || !g_jb.loader) return false;
  env->PushLocalFrame(16);
  bool ok = false;
  auto clr = [&]() { if (env->ExceptionCheck()) env->ExceptionClear(); };
  do {
    jclass clc = env->FindClass("java/lang/ClassLoader");
    jmethodID lc = clc ? env->GetMethodID(clc, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;") : nullptr;
    clr();
    if (!lc) break;
    jobject oc = env->CallObjectMethod(g_jb.loader, lc, env->NewStringUTF("levi.phone.PhoneOverlay"));
    if (!oc) { g_brErr = "Overlay class: " + takeExc(env); break; }
    g_jb.ovCls = static_cast<jclass>(env->NewGlobalRef(oc));
    g_jb.oShow = env->GetStaticMethodID(g_jb.ovCls, "show", "(Ljava/lang/String;)V"); clr();
    g_jb.oHide = env->GetStaticMethodID(g_jb.ovCls, "hide", "()V"); clr();
    g_jb.oToggle = env->GetStaticMethodID(g_jb.ovCls, "toggle", "(Ljava/lang/String;)V"); clr();
    g_jb.oDestroy = env->GetStaticMethodID(g_jb.ovCls, "destroy", "()V"); clr();
    g_jb.oPro = env->GetStaticMethodID(g_jb.ovCls, "openPro", "()V"); clr();
    if (!g_jb.oShow || !g_jb.oHide || !g_jb.oToggle || !g_jb.oDestroy) { g_brErr = "Overlay methods missing"; break; }
    g_jb.ovOk = true;
    ok = true;
  } while (false);
  env->PopLocalFrame(nullptr);
  return ok;
}
void overlayCall(int which) {   // 0 show, 1 hide, 2 toggle, 3 destroy
  if (!overlayEnsure()) return;
  EnvScope es;
  JNIEnv *env = es.env;
  if (!env) return;
  const std::string apps = g_dir + "/phone_apps.txt";
  if (which == 0 || which == 2) {   // make sure the wallpaper, call page and icon are on disk
    auto put = [&](const char *name, const unsigned char *d, unsigned int n) {
      const std::string path = g_dir + "/" + name;
      std::error_code ec;
      if (std::filesystem::exists(path, ec) && std::filesystem::file_size(path, ec) == n) return;
      std::ofstream f(path, std::ios::binary | std::ios::trunc);
      f.write(reinterpret_cast<const char *>(d), static_cast<std::streamsize>(n));
    };
    put("phone_wall.jpg", kWallJpg, kWallJpgLen);
    put("phone_wall2.jpg", kWall2Jpg, kWall2JpgLen);
    put("phone_call.html", kCallHtml, kCallHtmlLen);
    put("phone_music.html", kMusicHtml, kMusicHtmlLen);
    put("phone_imagine.html", kImagineHtml, kImagineHtmlLen);
    put("phone_gothic.html", kGothicHtml, kGothicHtmlLen);
    put("phone_media.js", kMediaJs, kMediaJsLen);
    put("phone_store.html", kStoreHtml, kStoreHtmlLen);
    put("phone_skins.html", kSkinsHtml, kSkinsHtmlLen);
    if (kSkinOnly) { put("phone_icon.png", kLevionicIcon, kLevionicIconLen); }
    else put("phone_icon.png", kBubbleIcon, kBubbleIconLen);
    {
      const std::string flag2 = g_dir + "/skin_only.flag";
      std::error_code ec2;
      if (kSkinOnly) { std::ofstream f(flag2, std::ios::trunc); f << "1"; }
      else std::filesystem::remove(flag2, ec2);
    }
    {   // Levi Call pack opens straight into the call page; the Virtual Phone pack must never see this flag
      const std::string flag = g_dir + "/call_only.flag";
      std::error_code ec;
      if (kCallOnly) { std::ofstream f(flag, std::ios::trunc); f << "1"; }
      else std::filesystem::remove(flag, ec);
    }
  }
  if (which == 1 || which == 3) env->CallStaticVoidMethod(g_jb.ovCls, which == 1 ? g_jb.oHide : g_jb.oDestroy);
  else {
    jstring js = toJ(env, apps);
    env->CallStaticVoidMethod(g_jb.ovCls, which == 0 ? g_jb.oShow : g_jb.oToggle, js);
    env->DeleteLocalRef(js);
  }
  takeExc(env);
}
void overlayPro() {
  if (!overlayEnsure() || !g_jb.oPro) return;
  EnvScope es;
  if (!es.env) return;
  es.env->CallStaticVoidMethod(g_jb.ovCls, g_jb.oPro);
  takeExc(es.env);
}
void overlayShow() { overlayCall(0); }
void overlayHide() { if (g_jb.ovOk) overlayCall(1); }
void overlayToggle() { overlayCall(2); }
void overlayDestroy() { if (g_jb.ovOk) overlayCall(3); }

// ------------------------------------------------------------------ geometry
Rect phoneRect(float W, float H) {
  const float frac = g_size == 0 ? 0.70f : g_size == 2 ? 0.96f : 0.84f;
  const float ph = std::min(H * frac, H - 8.0f), pw = ph * 0.5f;
  float cx = g_px * W, cy = g_py * H;
  cx = std::clamp(cx, pw / 2 + 4, std::max(pw / 2 + 4, W - pw / 2 - 4));
  cy = std::clamp(cy, ph / 2 + 4, std::max(ph / 2 + 4, H - ph / 2 - 4));
  return {cx - pw / 2, cy - ph / 2, pw, ph};
}
void surface(float &w, float &h) {
  auto sz = pl::modmenu::getHudSurfaceSize();
  w = sz.width < 200.0f ? 1280.0f : sz.width;
  h = sz.height < 200.0f ? 720.0f : sz.height;
}

// ------------------------------------------------------------------ UI building (draws and records tap targets)
struct Ctx {
  CmdList v;
  std::vector<Hot> hots;
  uint32_t bg = 0, accent = 0, card = 0;
};
void hot(Ctx &c, const Rect &r, int id) { c.hots.push_back({r, id}); }
void btn(Ctx &c, const Rect &r, int id, uint32_t col, const std::string &label, float size = 20, uint32_t txt = 0xFFFFFFFFu) {
  dRect(c.v, r, std::min(r.h / 2, U(14)), col);
  dText(c.v, r.x + r.w / 2, r.y + r.h / 2 + FS(size) * 0.35f, FS(size), txt, label, -2.0f);
  hot(c, r, id);
}
void title(Ctx &c, const Rect &ct, const std::string &t) {
  dText(c.v, ct.x + 4, ct.y + U(30), FS(28), 0xFFFFFFFFu, t);
  dRect(c.v, ct.x, ct.y + U(40), U(48), U(4), U(2), c.accent);
}

void drawHome(Ctx &c, const Rect &ct, double t) {
  const float cx = ct.x + ct.w / 2;
  dText(c.v, cx, ct.y + U(80), FS(g_24h ? 76 : 60), 0xFFFFFFFFu, timeStr(false), -2.0f);
  dText(c.v, cx, ct.y + U(112), FS(20), 0xFFCFD8E6u, dateStr(), -2.0f);
  const int mins = static_cast<int>((nowS() - g_openedAt) / 60.0);
  dText(c.v, cx, ct.y + U(138), FS(16), alphaOf(c.accent, 255), "Playing for " + std::to_string(mins) + " min", -2.0f);
  const float cw = ct.w / 3.0f, isz = std::min(cw * 0.72f, U(88));
  for (int i = 0; i < 8; ++i) {
    const float gx = ct.x + (static_cast<float>(i % 3) + 0.5f) * cw;
    const float gy = ct.y + U(200) + static_cast<float>(i / 3) * U(140);
    const Rect ic{gx - isz / 2, gy - isz / 2, isz, isz};
    static const uint32_t cols[8] = {0xFF3B82F6u, 0xFFF59E0Bu, 0xFFFACC15u, 0xFF10B981u, 0xFFEC4899u, 0xFF6366F1u, 0xFF0EA5E9u, 0xFF8B95A5u};
    dRect(c.v, ic, isz * 0.26f, cols[i]);
    const float mx = gx, my = gy;
    switch (i) {
      case 0: // clock face
        dCircle(c.v, mx, my, isz * 0.34f, 0xFFFFFFFFu);
        dRect(c.v, mx - 2, my - isz * 0.24f, 4, isz * 0.26f, 2, 0xFF1F2937u);
        dRect(c.v, mx - 1, my - 2, isz * 0.20f, 4, 2, 0xFF1F2937u);
        break;
      case 1: // calculator
        dText(c.v, mx, my + FS(18), FS(48), 0xFFFFFFFFu, "=", -2.0f);
        break;
      case 2: // notes lines
        for (int k = 0; k < 3; ++k) dRect(c.v, mx - isz * 0.28f, my - isz * 0.24f + static_cast<float>(k) * isz * 0.22f, isz * 0.56f, 5, 2, 0xFF7C5A00u);
        break;
      case 3: // counter
        dText(c.v, mx, my + FS(14), FS(38), 0xFFFFFFFFu, "+1", -2.0f);
        break;
      case 4: // game
        dText(c.v, mx, my + FS(13), FS(34), 0xFFFFFFFFu, "X O", -2.0f);
        break;
      case 5: // apps: 2x2 squares
        for (int k = 0; k < 4; ++k) dRect(c.v, mx - isz * 0.26f + static_cast<float>(k % 2) * isz * 0.30f, my - isz * 0.26f + static_cast<float>(k / 2) * isz * 0.30f, isz * 0.22f, isz * 0.22f, 4, 0xFFFFFFFFu);
        break;
      case 6: // browser globe
        dCircle(c.v, mx, my, isz * 0.32f, 0xFFFFFFFFu);
        dRect(c.v, mx - isz * 0.32f, my - 1.5f, isz * 0.64f, 3, 1, 0xFF0EA5E9u);
        dRect(c.v, mx - 1.5f, my - isz * 0.32f, 3, isz * 0.64f, 1, 0xFF0EA5E9u);
        dCircle(c.v, mx, my, isz * 0.14f, 0x000EA5E9u);
        break;
      default: // settings gear
        dCircle(c.v, mx, my, isz * 0.30f, 0xFFFFFFFFu);
        dCircle(c.v, mx, my, isz * 0.12f, 0xFF8B95A5u);
        break;
    }
    dText(c.v, gx, gy + isz / 2 + FS(22), FS(18), 0xFFFFFFFFu, kAppName[i], -2.0f);
    hot(c, {gx - cw / 2, gy - isz / 2 - 4, cw, isz + U(40)}, A_APP + i);
  }
  dText(c.v, cx, ct.y + ct.h - U(10), FS(14), 0xFFA9B6C8u, "Drag the top bar to move me", -2.0f);
  (void)t;
}

std::string stopwatchStr() {
  double s = g_swAccum + (g_swRun ? nowS() - g_swStart : 0.0);
  if (s < 0) s = 0;
  const int total = static_cast<int>(s);
  char b[32];
  std::snprintf(b, sizeof b, "%02d:%02d.%d", total / 60 % 100, total % 60, static_cast<int>((s - total) * 10));
  return b;
}
void drawClock(Ctx &c, const Rect &ct) {
  title(c, ct, "Clock");
  const float cx = ct.x + ct.w / 2;
  dText(c.v, cx, ct.y + U(125), FS(g_24h ? 62 : 44), 0xFFFFFFFFu, timeStr(true), -2.0f);
  dText(c.v, cx, ct.y + U(158), FS(20), 0xFFCFD8E6u, dateStr(), -2.0f);
  const Rect card{ct.x, ct.y + U(190), ct.w, U(230)};
  dRect(c.v, card, U(18), c.card);
  dText(c.v, card.x + U(16), card.y + U(34), FS(20), 0xFFCFD8E6u, "Stopwatch");
  dText(c.v, card.x + card.w / 2, card.y + U(105), FS(54), 0xFFFFFFFFu, stopwatchStr(), -2.0f);
  const float bw = (card.w - U(16) * 3) / 2;
  btn(c, {card.x + U(16), card.y + U(140), bw, U(64)}, A_SW_TOGGLE, g_swRun ? 0xFFE5484Du : 0xFF22C55Eu, g_swRun ? "Stop" : "Start", 22);
  btn(c, {card.x + U(32) + bw, card.y + U(140), bw, U(64)}, A_SW_RESET, 0xFF64748Bu, "Reset", 22);
}

void drawCalc(Ctx &c, const Rect &ct) {
  const Rect disp{ct.x, ct.y, ct.w, U(112)};
  dRect(c.v, disp, U(18), 0xFF0B0F18u);
  const float sz = g_calc.disp.size() > 11 ? 32.0f : g_calc.disp.size() > 8 ? 42.0f : 54.0f;
  dText(c.v, disp.x + disp.w - U(16), disp.y + U(84), FS(sz), 0xFFFFFFFFu, g_calc.disp, -1.0f);
  if (g_calc.op) dText(c.v, disp.x + U(16), disp.y + U(34), FS(22), c.accent, std::string(1, g_calc.op));
  const float gap = U(8), top = ct.y + U(124);
  const float kw = (ct.w - gap * 3) / 4.0f, kh = (ct.h - U(124) - gap * 4) / 5.0f;
  for (int i = 0; i < 20; ++i) {
    const std::string k = kCalcKeys[i];
    const bool isOp = k == "/" || k == "x" || k == "-" || k == "+" || k == "=";
    const bool isFn = k == "C" || k == "+/-" || k == "%" || k == "<";
    const uint32_t col = isOp ? c.accent : isFn ? 0xFF64748Bu : 0xFF334155u;
    const bool active = g_calc.op && k.size() == 1 && k[0] == g_calc.op && g_calc.fresh;
    const Rect r{ct.x + static_cast<float>(i % 4) * (kw + gap), top + static_cast<float>(i / 4) * (kh + gap), kw, kh};
    btn(c, r, A_CALC + i, active ? 0xFFFFFFFFu : col, k, 26, active ? c.accent : 0xFFFFFFFFu);
  }
}

void drawNotes(Ctx &c, const Rect &ct, double t) {
  if (g_noteSel < 0) {
    title(c, ct, "Notes");
    const float gap = U(8), top = ct.y + U(56);
    const float h = (ct.h - U(56) - gap * 4) / 5.0f;
    for (int i = 0; i < 5; ++i) {
      const Rect r{ct.x, top + static_cast<float>(i) * (h + gap), ct.w, h};
      dRect(c.v, r, U(14), c.card);
      dRect(c.v, r.x, r.y + U(8), U(6), r.h - U(16), U(3), 0xFFFACC15u);
      std::string first = g_notes[i].substr(0, g_notes[i].find('\n'));
      if (utf8Len(first) > 26) first = first.substr(0, 26) + "...";
      dText(c.v, r.x + U(18), r.y + U(28), FS(18), 0xFFFACC15u, "Note " + std::to_string(i + 1));
      dText(c.v, r.x + U(18), r.y + U(56), FS(18), g_notes[i].empty() ? 0xFF8EA0B8u : 0xFFFFFFFFu, g_notes[i].empty() ? "Empty - tap to write" : first);
      hot(c, r, A_NOTE + i);
    }
    return;
  }
  const float bw = (ct.w - U(8) * 2) / 3.0f;
  btn(c, {ct.x, ct.y, bw, U(44)}, A_NOTE_BACK, 0xFF64748Bu, "Back", 18);
  btn(c, {ct.x + bw + U(8), ct.y, bw, U(44)}, A_NOTE_CLEAR, 0xFFE5484Du, "Clear", 18);
  btn(c, {ct.x + (bw + U(8)) * 2, ct.y, bw, U(44)}, A_NOTE_KEYS, g_typing ? 0xFF22C55Eu : c.accent, g_typing ? "Typing" : "Keyboard", 18);
  const Rect area{ct.x, ct.y + U(56), ct.w, ct.h - U(56)};
  dRect(c.v, area, U(14), 0xFFFFFAE6u);
  hot(c, area, A_NOTE_AREA);
  const float fs = FS(19), pitch = fs * 1.3f;
  const size_t per = std::max<size_t>(8, static_cast<size_t>((area.w - U(24)) / (fs * 0.52f)));
  std::string text = g_notes[g_noteSel];
  if (g_typing && std::fmod(t, 1.0) < 0.6) text += "|";
  const std::vector<std::string> lines = wrapText(text, per);
  const size_t maxLines = std::max<size_t>(1, static_cast<size_t>((area.h - U(20)) / pitch));
  const size_t start = lines.size() > maxLines ? lines.size() - maxLines : 0;
  if (g_notes[g_noteSel].empty() && !g_typing) dText(c.v, area.x + U(12), area.y + U(34), fs, 0xFF9AA3B2u, "Tap here to type...");
  for (size_t i = start; i < lines.size(); ++i)
    dText(c.v, area.x + U(12), area.y + U(28) + static_cast<float>(i - start) * pitch, fs, 0xFF1F2937u, lines[i]);
}

void drawCounter(Ctx &c, const Rect &ct) {
  title(c, ct, "Counter");
  const float gap = U(10), top = ct.y + U(58);
  const float h = (ct.h - U(58) - U(64) - gap * 4) / 4.0f;
  for (int i = 0; i < 4; ++i) {
    const Rect r{ct.x, top + static_cast<float>(i) * (h + gap), ct.w, h};
    dRect(c.v, r, U(16), c.card);
    dText(c.v, r.x + U(14), r.y + U(30), FS(18), 0xFFCFD8E6u, kCntName[i]);
    dText(c.v, r.x + U(14), r.y + r.h - U(16), FS(40), 0xFFFFFFFFu, std::to_string(g_cnt[i]));
    const float b = std::min(r.h - U(20), U(62));
    btn(c, {r.x + r.w - b * 2 - U(20), r.y + (r.h - b) / 2, b, b}, A_CNT + i * 2, 0xFF64748Bu, "-", 30);
    btn(c, {r.x + r.w - b - U(10), r.y + (r.h - b) / 2, b, b}, A_CNT + i * 2 + 1, c.accent, "+", 30);
  }
  btn(c, {ct.x, ct.y + ct.h - U(54), ct.w, U(54)}, A_CNT_RESET, 0xFFE5484Du, "Reset all", 20);
}

void drawGame(Ctx &c, const Rect &ct) {
  title(c, ct, "Tic-Tac-Toe");
  const char *msg = g_gstate == 0 ? "Your turn - you are X" : g_gstate == 1 ? "You won!" : g_gstate == 2 ? "Phone won" : "Draw";
  dText(c.v, ct.x + ct.w / 2, ct.y + U(76), FS(22), g_gstate == 1 ? 0xFF4ADE80u : 0xFFFFFFFFu, msg, -2.0f);
  const float side = std::min(ct.w, ct.h - U(190));
  const float gap = U(8), cell = (side - gap * 2) / 3.0f;
  const float bx = ct.x + (ct.w - side) / 2, by = ct.y + U(94);
  for (int i = 0; i < 9; ++i) {
    const Rect r{bx + static_cast<float>(i % 3) * (cell + gap), by + static_cast<float>(i / 3) * (cell + gap), cell, cell};
    dRect(c.v, r, U(14), c.card);
    if (g_board[i] == 1) dText(c.v, r.x + r.w / 2, r.y + r.h / 2 + FS(56) * 0.35f, FS(56), c.accent, "X", -2.0f);
    else if (g_board[i] == 2) dText(c.v, r.x + r.w / 2, r.y + r.h / 2 + FS(56) * 0.35f, FS(56), 0xFFFFFFFFu, "O", -2.0f);
    hot(c, r, A_CELL + i);
  }
  const float sy = by + side + U(34);
  dText(c.v, ct.x + ct.w / 2, sy, FS(18), 0xFFCFD8E6u, "Wins " + std::to_string(g_wins) + "   Draws " + std::to_string(g_draws) + "   Losses " + std::to_string(g_losses), -2.0f);
  btn(c, {ct.x, sy + U(14), ct.w, U(54)}, A_NEWGAME, c.accent, "New game", 20);
}


void drawApps(Ctx &c, const Rect &ct) {
  title(c, ct, "Apps");
  dText(c.v, ct.x + 4, ct.y + U(70), FS(15), 0xFFCFD8E6u, g_ext ? "Opens beside Minecraft. Use split-screen first." : "Opens inside the phone browser.");
  const float cw = ct.w / 2.0f, isz = std::min(cw * 0.62f, U(110));
  for (int i = 0; i < 6; ++i) {
    const float gx = ct.x + (static_cast<float>(i % 2) + 0.5f) * cw;
    const float gy = ct.y + U(150) + static_cast<float>(i / 2) * U(150);
    const Rect ic{gx - isz / 2, gy - isz / 2, isz, isz};
    dRect(c.v, ic, isz * 0.26f, kLaunch[i].col);
    dText(c.v, gx, gy + FS(30) * 0.35f, FS(30), 0xFFFFFFFFu, kLaunch[i].mark, -2.0f);
    dText(c.v, gx, gy + isz / 2 + FS(22), FS(18), 0xFFFFFFFFu, kLaunch[i].label, -2.0f);
    hot(c, {gx - cw / 2 + 4, gy - isz / 2 - 4, cw - 8, isz + U(38)}, A_LAUNCH + i);
  }
  if (nowS() < g_launchMsgUntil) {
    dRect(c.v, ct.x, ct.y + ct.h - U(46), ct.w, U(40), U(14), 0xE0000000u);
    dText(c.v, ct.x + ct.w / 2, ct.y + ct.h - U(20), FS(16), 0xFFFFFFFFu, g_launchMsg, -2.0f);
  }
}

void drawBrowser(Ctx &c, const Rect &ct) {
  const bool typingUrl = g_typing && g_typeMode == TM_URL;
  const Rect ub{ct.x, ct.y, ct.w, U(36)};
  dRect(c.v, ub, U(18), typingUrl ? 0xFFFFFFFFu : 0xFF0B0F18u);
  std::string shown = typingUrl ? g_urlBuf : (g_brTitle.empty() ? g_brUrl : g_brTitle);
  if (typingUrl && std::fmod(nowS(), 1.0) < 0.6) shown += "|";
  if (shown.empty()) shown = "Tap to type a link or search";
  const size_t maxc = std::max<size_t>(10, static_cast<size_t>((ub.w - U(28)) / (FS(16) * 0.52f)));
  if (utf8Len(shown) > maxc) shown = typingUrl ? shown.substr(shown.size() - std::min(shown.size(), maxc)) : shown.substr(0, maxc - 1) + "...";
  dText(c.v, ub.x + U(14), ub.y + U(25), FS(16), typingUrl ? 0xFF111827u : 0xFFE5E7EBu, shown);
  hot(c, ub, A_BR_URL);
  const float gap = U(6), bw = (ct.w - gap * 4) / 5.0f, by = ct.y + U(42), bh = U(34);
  btn(c, {ct.x, by, bw, bh}, A_BR_BACK, 0xFF475569u, "<", 20);
  btn(c, {ct.x + (bw + gap), by, bw, bh}, A_BR_FWD, 0xFF475569u, ">", 20);
  btn(c, {ct.x + (bw + gap) * 2, by, bw, bh}, A_BR_RELOAD, 0xFF475569u, "Reload", 13);
  btn(c, {ct.x + (bw + gap) * 3, by, bw, bh}, A_BR_DESK, g_desktop ? c.accent : 0xFF475569u, "PC", 15);
  btn(c, {ct.x + (bw + gap) * 4, by, bw, bh}, A_BR_KEYS, (g_typing && g_typeMode == TM_PAGE) ? 0xFF22C55Eu : 0xFF475569u, "Type", 14);
  const Rect wa{ct.x, ct.y + U(84), ct.w, ct.h - U(84)};
  g_webArea = wa;
  dRect(c.v, wa, U(10), 0xFFFFFFFFu);
  if (g_haveFrame && !g_imgId.empty()) {
    DrawCmd d;
    d.type = DrawType::Image; d.x = wa.x; d.y = wa.y; d.w = wa.w; d.h = wa.h; d.color = 0xFFFFFFFFu; d.imageId = g_imgId;
    c.v.push_back(std::move(d));
  }
  if (g_brProgress > 0 && g_brProgress < 100) dRect(c.v, wa.x, wa.y, wa.w * static_cast<float>(g_brProgress) / 100.0f, U(4), 0, c.accent);
  std::string msg;
  if (!g_brErr.empty()) msg = g_brErr;
  else if (g_brStatus != "ready" && g_brStatus != "starting") msg = g_brStatus;
  else if (!g_haveFrame) msg = "Starting browser...";
  if (!msg.empty()) {
    const std::vector<std::string> ls = wrapText(msg, 30);
    for (size_t i = 0; i < ls.size() && i < 8; ++i) dText(c.v, wa.x + wa.w / 2, wa.y + U(80) + static_cast<float>(i) * U(24), FS(17), 0xFF334155u, ls[i], -2.0f);
  }
  hot(c, wa, A_WEB);
}

void drawSettings(Ctx &c, const Rect &ct) {
  title(c, ct, "Settings");
  float y = ct.y + U(76);
  dText(c.v, ct.x + 4, y, FS(19), 0xFFCFD8E6u, "Theme");
  y += U(12);
  const float tw = (ct.w - U(8) * 4) / 5.0f;
  for (int i = 0; i < 5; ++i) {
    const Rect r{ct.x + static_cast<float>(i) * (tw + U(8)), y, tw, U(52)};
    if (i == g_theme) dRect(c.v, r.x - 3, r.y - 3, r.w + 6, r.h + 6, U(14), 0xFFFFFFFFu);
    dRect(c.v, r, U(12), kThemes[i].bg);
    dCircle(c.v, r.x + r.w / 2, r.y + r.h / 2, U(11), kThemes[i].accent);
    hot(c, r, A_THEME + i);
  }
  y += U(52) + U(40);
  dText(c.v, ct.x + 4, y, FS(19), 0xFFCFD8E6u, "Phone size");
  y += U(12);
  const char *sn[3] = {"Small", "Medium", "Large"};
  const float sw = (ct.w - U(8) * 2) / 3.0f;
  for (int i = 0; i < 3; ++i) btn(c, {ct.x + static_cast<float>(i) * (sw + U(8)), y, sw, U(48)}, A_SIZE + i, i == g_size ? c.accent : 0xFF475569u, sn[i], 18);
  y += U(48) + U(24);
  btn(c, {ct.x, y, ct.w, U(52)}, A_H24, 0xFF475569u, g_24h ? "Clock: 24-hour" : "Clock: 12-hour (AM/PM)", 18);
  y += U(52) + U(12);
  btn(c, {ct.x, y, ct.w, U(52)}, A_RESETPOS, 0xFF475569u, "Reset phone position", 18);
  y += U(52) + U(12);
  btn(c, {ct.x, y, ct.w, U(52)}, A_EXT, 0xFF475569u, g_ext ? "Apps open: outside (split-screen)" : "Apps open: inside the phone", 16);
}

void render() {
  Ctx c;
  float W, H;
  surface(W, H);
  const double t = nowS();
  if (g_enabled.load() && g_open) {
    const bool wantWeb = g_app == BROWSER;
    if (wantWeb != g_jbActive) { g_jbActive = wantWeb; jbBool(g_jb.mActive, wantWeb); }
    if (wantWeb) pollBrowser();
    const Rect P = phoneRect(W, H);
    g_u = P.h / 800.0f;
    const Theme &th = kThemes[g_theme];
    c.bg = th.bg; c.accent = th.accent; c.card = shade(th.bg, 1.6f);
    // body + bezel
    dRect(c.v, P.x - 3, P.y - 3, P.w + 6, P.h + 6, U(40), 0xFF4B5563u);
    dRect(c.v, P, U(38), 0xFF05060Au);
    const Rect scr{P.x + U(9), P.y + U(9), P.w - U(18), P.h - U(18)};
    dRect(c.v, scr, U(30), c.bg);
    // status bar (drag handle)
    const Rect sb{scr.x, scr.y, scr.w, U(40)};
    dRect(c.v, scr.x + scr.w * 0.5f - U(34), scr.y + U(8), U(68), U(14), U(7), 0xFF05060Au);
    dText(c.v, scr.x + U(20), scr.y + U(29), FS(17), 0xFFFFFFFFu, timeStr(false));
    for (int i = 0; i < 4; ++i) dRect(c.v, scr.x + scr.w - U(86) + static_cast<float>(i) * U(7), scr.y + U(26) - static_cast<float>(i) * U(4), U(5), U(6) + static_cast<float>(i) * U(4), 1, 0xFFFFFFFFu);
    c.hots.push_back({sb, A_DRAG});
    const Rect pw{scr.x + scr.w - U(48), scr.y + U(7), U(30), U(30)};
    dCircle(c.v, pw.x + pw.w / 2, pw.y + pw.h / 2, U(13), 0xFFE5484Du);
    dText(c.v, pw.x + pw.w / 2, pw.y + pw.h / 2 + FS(15) * 0.35f, FS(15), 0xFFFFFFFFu, "X", -2.0f);
    c.hots.push_back({pw, A_POWER});
    // home bar
    const Rect nav{scr.x, scr.y + scr.h - U(40), scr.w, U(40)};
    dRect(c.v, scr.x + scr.w * 0.5f - U(60), scr.y + scr.h - U(20), U(120), U(6), U(3), g_app == HOME ? 0x66FFFFFFu : 0xFFFFFFFFu);
    c.hots.push_back({nav, A_HOME});
    // content
    const Rect ct{scr.x + U(14), scr.y + U(48), scr.w - U(28), scr.h - U(48) - U(46)};
    switch (g_app) {
      case CLOCK: drawClock(c, ct); break;
      case CALC: drawCalc(c, ct); break;
      case NOTES: drawNotes(c, ct, t); break;
      case COUNTER: drawCounter(c, ct); break;
      case GAME: drawGame(c, ct); break;
      case APPS: drawApps(c, ct); break;
      case BROWSER: drawBrowser(c, ct); break;
      case SETTINGS: drawSettings(c, ct); break;
      default: drawHome(c, ct, t); break;
    }
    g_hots = c.hots;
    g_sentEmpty = false;
  } else {
    if (g_jbActive) { g_jbActive = false; jbBool(g_jb.mActive, false); }
    g_hots.clear();
    if (g_sentEmpty) return;   // nothing to draw and the screen is already clear
    g_sentEmpty = true;
  }
  pl::modmenu::submitDrawCommands(kModuleId, c.v);
}

// ------------------------------------------------------------------ actions
void goHome() {
  if (g_app == NOTES) g_noteSel = -1;
  stopTyping();
  g_app = HOME;
}
void doAction(int id) {
  if (id == A_POWER) { stopTyping(); g_open = false; saveState(); return; }
  if (id == A_HOME) { goHome(); return; }
  if (id >= A_LAUNCH && id < A_LAUNCH + 6) {
    const Launch &L = kLaunch[id - A_LAUNCH];
    if (g_ext) {
      const bool ok = launchApp(L);
      g_launchMsg = ok ? std::string("Opening ") + L.label + "..." : std::string("Could not open ") + L.label;
      g_launchMsgUntil = nowS() + 3.0;
    } else {
      stopTyping();
      g_app = BROWSER;
      jbLoad(L.url);
    }
    return;
  }
  if (id >= A_APP && id < A_APP + 8) {
    g_app = id - A_APP + 1;
    if (g_app == NOTES) g_noteSel = -1;
    if (g_app == BROWSER) jbEnsure();
    return;
  }
  if (id >= A_CALC && id < A_CALC + 20) { calcKey(kCalcKeys[id - A_CALC]); return; }
  if (id >= A_NOTE && id < A_NOTE + 5) { g_noteSel = id - A_NOTE; startTyping(); return; }
  switch (id) {
    case A_NOTE_BACK: stopTyping(); g_noteSel = -1; return;
    case A_NOTE_CLEAR: if (g_noteSel >= 0) { g_notes[g_noteSel].clear(); saveNotes(); } return;
    case A_NOTE_KEYS: if (g_typing) stopTyping(); else startTyping(); return;
    case A_NOTE_AREA: if (!g_typing) startTyping(); return;
    case A_SW_TOGGLE:
      if (g_swRun) { g_swAccum += nowS() - g_swStart; g_swRun = false; }
      else { g_swStart = nowS(); g_swRun = true; }
      return;
    case A_SW_RESET: g_swRun = false; g_swAccum = 0; return;
    case A_NEWGAME: newGame(); return;
    case A_BR_URL: g_urlBuf = g_brUrl; g_urlFresh = true; startTyping(TM_URL); return;
    case A_BR_BACK: jbVoid(g_jb.mBack); return;
    case A_BR_FWD: jbVoid(g_jb.mFwd); return;
    case A_BR_RELOAD: jbVoid(g_jb.mReload); return;
    case A_BR_DESK: g_desktop = !g_desktop; jbBool(g_jb.mDesktop, g_desktop); return;
    case A_BR_KEYS: if (g_typing && g_typeMode == TM_PAGE) stopTyping(); else startTyping(TM_PAGE); return;
    case A_EXT: g_ext = !g_ext; saveState(); return;
    case A_WEB: return;
    case A_H24: g_24h = !g_24h; saveState(); return;
    case A_RESETPOS: g_px = 0.82f; g_py = 0.5f; saveState(); return;
    case A_CNT_RESET: for (int &x : g_cnt) x = 0; saveState(); return;
    default: break;
  }
  if (id >= A_CELL && id < A_CELL + 9) { playCell(id - A_CELL); return; }
  if (id >= A_THEME && id < A_THEME + 5) { g_theme = id - A_THEME; saveState(); return; }
  if (id >= A_SIZE && id < A_SIZE + 3) { g_size = id - A_SIZE; saveState(); return; }
  if (id >= A_CNT && id < A_CNT + 8) {
    const int i = (id - A_CNT) / 2;
    g_cnt[i] = std::clamp(g_cnt[i] + ((id - A_CNT) % 2 ? 1 : -1), -99999, 999999);
    saveState();
    return;
  }
}


void typeInput(const std::string &t) {
  if (g_typeMode == TM_NOTE) { if (g_app == NOTES && g_noteSel >= 0) appendNote(t); return; }
  if (g_typeMode == TM_URL) {
    if (g_urlFresh) { g_urlBuf.clear(); g_urlFresh = false; }
    for (char ch : t) {
      if (ch == '\n') { jbLoad(g_urlBuf); stopTyping(); return; }
      if (static_cast<unsigned char>(ch) >= 32 && g_urlBuf.size() < 400) g_urlBuf.push_back(ch);
    }
    return;
  }
  if (g_typeMode == TM_PAGE) jbStr(g_jb.mText, t);
}
void typeBackspace() {
  if (g_typeMode == TM_NOTE) backspaceNote();
  else if (g_typeMode == TM_URL) {
    if (g_urlFresh) { g_urlBuf.clear(); g_urlFresh = false; return; }
    if (g_urlBuf.empty()) return;
    size_t k = g_urlBuf.size() - 1;
    while (k > 0 && (static_cast<unsigned char>(g_urlBuf[k]) & 0xC0) == 0x80) --k;
    g_urlBuf.erase(k);
  } else if (g_typeMode == TM_PAGE) jbVoid(g_jb.mDel);
}
void typeEnter() {
  if (g_typeMode == TM_NOTE) appendNote("\n");
  else if (g_typeMode == TM_URL) { jbLoad(g_urlBuf); stopTyping(); }
  else if (g_typeMode == TM_PAGE) jbVoid(g_jb.mEnter);
}
std::string utf8Of(unsigned int ch) {
  std::string u;
  if (ch < 0x80) u.push_back(static_cast<char>(ch));
  else if (ch < 0x800) { u.push_back(static_cast<char>(0xC0 | (ch >> 6))); u.push_back(static_cast<char>(0x80 | (ch & 0x3F))); }
  else if (ch < 0x10000) { u.push_back(static_cast<char>(0xE0 | (ch >> 12))); u.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F))); u.push_back(static_cast<char>(0x80 | (ch & 0x3F))); }
  else { u.push_back(static_cast<char>(0xF0 | (ch >> 18))); u.push_back(static_cast<char>(0x80 | ((ch >> 12) & 0x3F))); u.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F))); u.push_back(static_cast<char>(0x80 | (ch & 0x3F))); }
  return u;
}
bool typingActive() {
  if (!g_typing || !g_open) return false;
  if (g_typeMode == TM_NOTE) return g_app == NOTES && g_noteSel >= 0;
  return g_app == BROWSER;
}

// ------------------------------------------------------------------ input
struct Touch { bool active = false; int pointer = -1; int target = 0; float sx = 0, sy = 0, offx = 0, offy = 0; bool drag = false; float lastx = 0, lasty = 0; } g_touch;

int hitAt(float x, float y) {
  for (size_t i = g_hots.size(); i-- > 0;) if (g_hots[i].r.has(x, y)) return g_hots[i].id;
  return 0;
}

bool onTouch(const pl::input::TouchEvent &e) {
  if (g_shutting.load() || !g_enabled.load()) return false;
  std::lock_guard<std::mutex> lock(g_m);
  if (!g_open) return false;
  float W, H;
  surface(W, H);
  const bool isDown = e.action == 0 || e.action == 5, isUp = e.action == 1 || e.action == 6, isMove = e.action == 2;
  if (g_touch.active) {
    if (e.pointerId != g_touch.pointer) return false;
    if (e.action == 3) { g_touch.active = false; return true; }
    if (g_touch.target == A_DRAG) {
      if (isMove && (std::fabs(e.x - g_touch.sx) > 12 || std::fabs(e.y - g_touch.sy) > 12)) g_touch.drag = true;
      if (g_touch.drag && (isMove || isUp)) {
        g_px = std::clamp((e.x + g_touch.offx) / W, 0.02f, 0.98f);
        g_py = std::clamp((e.y + g_touch.offy) / H, 0.02f, 0.98f);
      }
      if (isUp) { g_touch.active = false; if (g_touch.drag) saveState(); }
      return true;
    }
    if (g_touch.target == A_WEB) {   // page: drag = scroll, tap = click
      const Rect wa = g_webArea;
      auto bx = [&](float x) { return static_cast<int>(std::clamp((x - wa.x) / std::max(1.0f, wa.w), 0.0f, 1.0f) * static_cast<float>(g_bw - 1)); };
      auto by = [&](float y) { return static_cast<int>(std::clamp((y - wa.y) / std::max(1.0f, wa.h), 0.0f, 1.0f) * static_cast<float>(g_bh - 1)); };
      if (isMove) {
        if (!g_touch.drag && (std::fabs(e.x - g_touch.sx) > 10 || std::fabs(e.y - g_touch.sy) > 10)) {
          g_touch.drag = true;
          g_touch.lastx = e.x; g_touch.lasty = e.y;
          return true;
        }
        if (g_touch.drag) {
          const float dx = (g_touch.lastx - e.x) * static_cast<float>(g_bw) / std::max(1.0f, wa.w);
          const float dy = (g_touch.lasty - e.y) * static_cast<float>(g_bh) / std::max(1.0f, wa.h);
          jbScroll(bx(e.x), by(e.y), static_cast<int>(std::lround(dx)), static_cast<int>(std::lround(dy)));
          g_touch.lastx = e.x; g_touch.lasty = e.y;
        }
        return true;
      }
      if (isUp) {
        g_touch.active = false;
        if (!g_touch.drag) jbTap(bx(e.x), by(e.y));
      }
      return true;
    }
    if (!isUp) return true;
    g_touch.active = false;
    const int id = hitAt(e.x, e.y);
    if (id > 0 && id == g_touch.target) doAction(id);
    return true;
  }
  if (!isDown) return false;
  if (!phoneRect(W, H).has(e.x, e.y)) return false;
  const int id = hitAt(e.x, e.y);
  g_touch = {true, e.pointerId, id, e.x, e.y, g_px * W - e.x, g_py * H - e.y, false};
  return true;
}

bool onText(const pl::input::TextInputEvent &e) {
  if (g_shutting.load() || !g_enabled.load()) return false;
  std::lock_guard<std::mutex> lock(g_m);
  if (!typingActive()) return false;
  typeInput(e.text);
  return true;
}

bool onKey(const pl::input::KeyEvent &e) {
  if (g_shutting.load() || !g_enabled.load()) return false;
  std::lock_guard<std::mutex> lock(g_m);
  if (!typingActive()) return false;
  if (e.keyCode == 67) { if (e.isKeyDown) typeBackspace(); return true; }
  if (e.keyCode == 66 || e.keyCode == 160) { if (e.isKeyDown) typeEnter(); return true; }
  if (e.keyCode == 4) { if (e.isKeyDown) stopTyping(); return true; }
  if (e.keyCode == 0 && e.unicodeChar >= 32) { if (e.isKeyDown) typeInput(utf8Of(e.unicodeChar)); return true; }
  return false;
}

void ticker() {
  while (!g_shutting.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::lock_guard<std::mutex> lock(g_m);
    render();
  }
}

void onToggle(std::string_view id, bool on) {
  if (id != kModuleId) return;
  std::lock_guard<std::mutex> lock(g_m);
  g_enabled = on;
  if (on) {
    g_app = HOME; g_openedAt = nowS(); g_sentEmpty = false;
    if (g_mode == 0) { g_open = false; overlayShow(); } else g_open = true;
  } else {
    overlayHide();
    stopTyping(); g_open = false; saveState(); g_sentEmpty = false; render();
  }
}
void onConfigChanged(std::string_view id, std::string_view key, std::string_view value) {
  if (id != kModuleId) return;
  std::lock_guard<std::mutex> lock(g_m);
  const std::string v(value);
  if (key == "size") g_size = std::clamp(std::atoi(v.c_str()), 0, 2);
  else if (key == "theme") g_theme = std::clamp(std::atoi(v.c_str()), 0, 4);
  else if (key == "h24") g_24h = v == "true";
  else if (key == "mode") {
    const int nm = std::clamp(std::atoi(v.c_str()), 0, 1);
    if (nm != g_mode) {
      g_mode = nm;
      if (g_enabled.load()) {
        if (g_mode == 0) { stopTyping(); g_open = false; overlayShow(); }
        else { overlayHide(); g_open = true; g_sentEmpty = false; }
      }
    }
  }
  else if (key == "openPhone") { if (g_mode == 0) overlayShow(); else { g_open = true; g_sentEmpty = false; } }
  else if (key == "resetPos") { g_px = 0.82f; g_py = 0.5f; }
  saveState();
}

const char *kIconSvg =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 128 128'>"
    "<defs><linearGradient id='g' x1='0' y1='0' x2='1' y2='1'><stop offset='0' stop-color='#38bdf8'/><stop offset='1' stop-color='#6366f1'/></linearGradient></defs>"
    "<rect width='128' height='128' rx='28' fill='url(#g)'/>"
    "<rect x='38' y='14' width='52' height='100' rx='10' fill='#0b1020'/>"
    "<rect x='43' y='24' width='42' height='74' rx='4' fill='#e0f2fe'/>"
    "<rect x='48' y='30' width='14' height='14' rx='3' fill='#f59e0b'/><rect x='66' y='30' width='14' height='14' rx='3' fill='#10b981'/>"
    "<rect x='48' y='50' width='14' height='14' rx='3' fill='#ec4899'/><rect x='66' y='50' width='14' height='14' rx='3' fill='#3b82f6'/>"
    "<rect x='54' y='104' width='20' height='4' rx='2' fill='#94a3b8'/></svg>";

} // namespace

class PhoneMod {
public:
  bool load(pl::mod::ModContext &context) {
    g_shutting = false;
    try { std::filesystem::create_directories(context.dataDir()); } catch (...) {}
    g_dir = context.dataDir().string();
    {
      std::lock_guard<std::mutex> lock(g_m);
      loadState();
      g_openedAt = nowS();
      g_vm = context.javaVm();
    }
    using pl::modmenu::ConfigType;
    bool ok = false;
    if (kSkinOnly) {   // Levionic: no phone settings at all, just on/off
      g_mode = 0;
      ok = pl::modmenu::ModuleBuilder(kModuleId, kModName)
               .description("Levionic: paint skins on a 3D character, download maps, addons, texture packs and skins from MCPEDL, CurseForge and more, and import them into the running game.")
               .defaultEnabled(false)
               .hideInHudEditor(true)
               .onToggle(onToggle)
               .registerModule();
    } else
        ok = pl::modmenu::ModuleBuilder(kModuleId, kModName)
            .description(kSkinOnly ? "Levionic: build and edit Minecraft skins, import skins from the web (MCPEDL, CurseForge, Skindex...) and install them into the game. Drag the top bar to move it." : kCallOnly ? "Levi Call: friends, voice and 3D video calls, chat and live game-screen sharing in a small floating window. Drag the top bar to move it."
                               : "A floating phone over Minecraft with a real browser and your apps (YouTube, Instagram, ChatGPT...). Drag the top bar to move it.")
            .defaultEnabled(false)
            .hideInHudEditor(true)
            .onToggle(onToggle)
            .config("openPhone", "Show the phone", ConfigType::Button, "true")
            .config("mode", "Phone style", ConfigType::Radio, std::to_string(g_mode), "Floating window,HUD phone")
            .config("size", "Phone size", ConfigType::Radio, std::to_string(g_size), "Small,Medium,Large")
            .config("theme", "Theme", ConfigType::Radio, std::to_string(g_theme), "Ocean,Sunset,Forest,Night,Candy")
            .config("h24", "24-hour clock", ConfigType::Toggle, g_24h ? "true" : "false")
            .config("resetPos", "Reset phone position", ConfigType::Button, "true")
            .onConfigChanged(onConfigChanged)
            .registerModule();
    (void)pl::modmenu::ButtonBuilder(kButtonId, kModName)
        .moduleId(kModuleId)
        .label(kBtnLabel)
        .behavior(pl::modmenu::ButtonBehavior::Click)
        .pngIcon(kSkinOnly ? std::span<const unsigned char>(kLevionicBtn, kLevionicBtnLen) : std::span<const unsigned char>(kPhoneIconPng, sizeof(kPhoneIconPng)), true)
        .sizeScale(1.0f, 1.0f)
        .styleColors(0x01000000u, 0x30FFFFFFu, 0x01000000u)
        .onEvent([](std::string_view, pl::modmenu::ButtonEvent ev, float) {
          if (ev == pl::modmenu::ButtonEvent::Click) {
            std::lock_guard<std::mutex> lock(g_m);
            if (g_mode == 0) overlayToggle();
            else if (g_open) { stopTyping(); g_open = false; }
            else { g_open = true; g_sentEmpty = false; }
          }
        })
        .registerButton();
    pl::input::registerTouchCallback(onTouch);
    pl::input::registerKeyCallback(onKey);
    pl::input::registerTextInputCallback(onText);
    g_ticker = std::thread(ticker);
    return ok;
  }
  bool enable(pl::mod::ModContext &) { return true; }
  bool disable(pl::mod::ModContext &) {
    std::lock_guard<std::mutex> lock(g_m);
    g_enabled = false;
    overlayHide();
    stopTyping();
    g_open = false;
    return true;
  }
  bool unload(pl::mod::ModContext &) {
    g_shutting = true;
    g_enabled = false;
    jbShutdown();
    overlayDestroy();
    pl::modmenu::unregisterButton(kButtonId);
    if (g_ticker.joinable()) g_ticker.join();
    pl::modmenu::submitDrawCommands(kModuleId, {});
    pl::modmenu::unregisterModule(kModuleId);
    return true;
  }
};

namespace {
PhoneMod g_mod;
}
PL_REGISTER_MOD(PhoneMod, g_mod)
