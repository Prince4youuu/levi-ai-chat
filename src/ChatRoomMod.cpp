// AI Imagine - type what you want, a free AI paints it and shows it on your game screen.
#include <android/log.h>
#include <jni.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include <stb_image.h>
#include <stb_image_write.h>

#include <pl/Mod.hpp>
#include <pl/Input.hpp>
#include <pl/ModMenu.hpp>
#include <pl/ModMenuConfig.hpp>

#ifdef __ANDROID__
#define LEVI_ATTACH(e) g_vm->AttachCurrentThread(e, nullptr)
#else
#define LEVI_ATTACH(e) g_vm->AttachCurrentThread(reinterpret_cast<void **>(e), nullptr)
#endif

namespace {

constexpr const char *kModuleId = "levi_chat.module";
constexpr const char *kButtonId = "levi_chat.btn_open";

using DrawCmd = pl::modmenu::DrawCommand;
using DrawType = pl::modmenu::DrawCommandType;
using CmdList = std::vector<DrawCmd>;

JavaVM *g_vm = nullptr;
std::mutex g_mutex;
std::vector<std::thread> g_workers;
std::atomic<bool> g_shuttingDown{false}, g_enabled{false}, g_open{false}, g_typing{false};
std::string g_dataDir, g_input, g_name = "Player", g_room, g_lastId, g_err;
std::string g_myId, g_inboxLast, g_customHex;
int g_theme = 0, g_opacity = 88, g_panelSize = 1, g_panelSide = 0;
struct Msg {
  std::string id, text, url, mime;
  int kind = 0; // 0 text, 1 image, 2 voice, 3 file/video
  long size = 0;
  std::string imgId;
  int w = 0, h = 0;
  bool loading = false, failed = false;
};
std::vector<Msg> g_msgs;
std::atomic<bool> g_recording{false}, g_recStop{false}, g_playing{false}, g_playStop{false}, g_sending{false};
std::string g_viewId, g_playingId;
int g_imgCounter = 0;
std::vector<std::string> g_seen;
std::atomic<int> g_unread{0};
std::thread g_poller;

std::string trim(std::string s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
  size_t i = 0;
  while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
  return s.substr(i);
}
std::string urlEncode(const std::string &t) {
  static const char *hex = "0123456789ABCDEF";
  std::string o;
  for (unsigned char c : t) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += static_cast<char>(c);
    else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
  }
  return o;
}
std::string topic() {
  std::string r;
  for (unsigned char c : g_room) if (std::isalnum(c)) r += static_cast<char>(std::tolower(c));
  return r.size() < 4 ? std::string() : "levichat" + r;
}
std::string cleanIdEarly(const std::string &s) {
  std::string o;
  for (unsigned char c : s) if (std::isalnum(c) || c == '_') o += static_cast<char>(std::tolower(c));
  if (o.size() > 20) o.resize(20);
  return o;
}
void saveSettings() {
  if (g_dataDir.empty()) return;
  std::ofstream f(g_dataDir + "/settings.txt", std::ios::trunc);
  std::lock_guard<std::mutex> lock(g_mutex);
  f << "name=" << g_name << "\nroom=" << g_room << "\nmyid=" << g_myId << "\ninbox=" << g_inboxLast << "\ntheme=" << g_theme << "\nopacity=" << g_opacity << "\npsize=" << g_panelSize << "\npside=" << g_panelSide << "\naccent=" << g_customHex << "\n";
}
void loadSettings() {
  std::ifstream f(g_dataDir + "/settings.txt");
  std::string line;
  while (std::getline(f, line)) {
    const size_t e = line.find('=');
    if (e == std::string::npos) continue;
    const std::string k = line.substr(0, e), v = line.substr(e + 1);
    if (k == "name" && !v.empty()) g_name = v;
    else if (k == "room") g_room = v;
    else if (k == "myid") g_myId = cleanIdEarly(v);
    else if (k == "inbox") g_inboxLast = v;
    else if (k == "theme") g_theme = std::clamp(std::atoi(v.c_str()), 0, 4);
    else if (k == "opacity") g_opacity = std::clamp(std::atoi(v.c_str()), 30, 100);
    else if (k == "psize") g_panelSize = std::clamp(std::atoi(v.c_str()), 0, 2);
    else if (k == "pside") g_panelSide = std::clamp(std::atoi(v.c_str()), 0, 2);
    else if (k == "accent") g_customHex = v;
  }
}

// Minimal JSON string extraction ("key":"value") with unescape.
bool jsonStr(const std::string &j, const std::string &key, std::string &out) {
  const std::string pat = "\"" + key + "\":\"";
  size_t p = j.find(pat);
  if (p == std::string::npos) return false;
  p += pat.size();
  out.clear();
  while (p < j.size()) {
    char c = j[p];
    if (c == '"') return true;
    if (c == '\\' && p + 1 < j.size()) {
      char n = j[++p];
      if (n == 'n') out += '\n';
      else if (n == 't') out += ' ';
      else if (n == 'u' && p + 4 < j.size()) {
        unsigned cp = static_cast<unsigned>(std::strtoul(j.substr(p + 1, 4).c_str(), nullptr, 16));
        p += 4;
        if (cp < 0x80) out += static_cast<char>(cp);
        else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 63)); }
        else { out += static_cast<char>(0xE0 | (cp >> 12)); out += static_cast<char>(0x80 | ((cp >> 6) & 63)); out += static_cast<char>(0x80 | (cp & 63)); }
      } else out += n;
    } else out += c;
    ++p;
  }
  return false;
}

struct HttpRes { int status = 0; std::string body, error; };

using Headers = std::vector<std::pair<std::string, std::string>>;
HttpRes httpReq(const std::string &url, const std::string &method, const std::string &body, int readMs,
                const Headers &headers = {}, size_t maxBytes = 1024u * 1024u) {
  HttpRes res;
  if (!g_vm) { res.error = "Java not ready"; return res; }
  JNIEnv *env = nullptr;
  bool attached = false;
  const jint st = g_vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6);
  if (st == JNI_EDETACHED) {
    if (LEVI_ATTACH(&env) != JNI_OK) { res.error = "attach failed"; return res; }
    attached = true;
  } else if (st != JNI_OK || !env) {
    res.error = "env failed";
    return res;
  }
  env->PushLocalFrame(96);
  auto failed = [&](const char *what) {
    if (env->ExceptionCheck()) { env->ExceptionClear(); res.error = std::string("Network error (") + what + ")"; return true; }
    return false;
  };
  do {
    jclass cURL = env->FindClass("java/net/URL");
    jmethodID ctor = env->GetMethodID(cURL, "<init>", "(Ljava/lang/String;)V");
    jmethodID open = env->GetMethodID(cURL, "openConnection", "()Ljava/net/URLConnection;");
    if (failed("url class")) break;
    jobject u = env->NewObject(cURL, ctor, env->NewStringUTF(url.c_str()));
    if (failed("url") || !u) break;
    jobject conn = env->CallObjectMethod(u, open);
    if (failed("open") || !conn) break;
    jclass cH = env->FindClass("java/net/HttpURLConnection");
    jmethodID setM = env->GetMethodID(cH, "setRequestMethod", "(Ljava/lang/String;)V");
    jmethodID setP = env->GetMethodID(cH, "setRequestProperty", "(Ljava/lang/String;Ljava/lang/String;)V");
    jmethodID setCT = env->GetMethodID(cH, "setConnectTimeout", "(I)V");
    jmethodID setRT = env->GetMethodID(cH, "setReadTimeout", "(I)V");
    jmethodID setDO = env->GetMethodID(cH, "setDoOutput", "(Z)V");
    jmethodID getOut = env->GetMethodID(cH, "getOutputStream", "()Ljava/io/OutputStream;");
    jmethodID getCode = env->GetMethodID(cH, "getResponseCode", "()I");
    jmethodID getIn = env->GetMethodID(cH, "getInputStream", "()Ljava/io/InputStream;");
    jmethodID getErr = env->GetMethodID(cH, "getErrorStream", "()Ljava/io/InputStream;");
    jmethodID disc = env->GetMethodID(cH, "disconnect", "()V");
    if (failed("methods")) break;
    env->CallVoidMethod(conn, setM, env->NewStringUTF(method.c_str()));
    env->CallVoidMethod(conn, setCT, 10000);
    env->CallVoidMethod(conn, setRT, readMs);
    env->CallVoidMethod(conn, setP, env->NewStringUTF("Content-Type"), env->NewStringUTF("text/plain; charset=utf-8"));
    for (const auto &h : headers)
      env->CallVoidMethod(conn, setP, env->NewStringUTF(h.first.c_str()), env->NewStringUTF(h.second.c_str()));
    if (failed("headers")) break;
    if (method == "POST" || method == "PUT") {
      env->CallVoidMethod(conn, setDO, JNI_TRUE);
      jobject os = env->CallObjectMethod(conn, getOut);
      if (failed("send") || !os) break;
      jclass cOs = env->FindClass("java/io/OutputStream");
      jmethodID wr = env->GetMethodID(cOs, "write", "([B)V");
      jmethodID cl = env->GetMethodID(cOs, "close", "()V");
      jbyteArray arr = env->NewByteArray(static_cast<jsize>(body.size()));
      env->SetByteArrayRegion(arr, 0, static_cast<jsize>(body.size()), reinterpret_cast<const jbyte *>(body.data()));
      env->CallVoidMethod(os, wr, arr);
      env->CallVoidMethod(os, cl);
      if (failed("write")) break;
    }
    res.status = env->CallIntMethod(conn, getCode);
    if (failed("response")) break;
    jobject in = env->CallObjectMethod(conn, res.status >= 400 ? getErr : getIn);
    if (env->ExceptionCheck()) { env->ExceptionClear(); in = nullptr; }
    if (in) {
      jclass cIn = env->FindClass("java/io/InputStream");
      jmethodID rd = env->GetMethodID(cIn, "read", "([B)I");
      jmethodID cl = env->GetMethodID(cIn, "close", "()V");
      jbyteArray buf = env->NewByteArray(8192);
      std::vector<jbyte> chunk(8192);
      while (true) {
        const jint n = env->CallIntMethod(in, rd, buf);
        if (env->ExceptionCheck()) { env->ExceptionClear(); break; }
        if (n <= 0) break;
        env->GetByteArrayRegion(buf, 0, n, chunk.data());
        res.body.append(reinterpret_cast<const char *>(chunk.data()), static_cast<size_t>(n));
        if (res.body.size() > maxBytes) break;
      }
      env->CallVoidMethod(in, cl);
      if (env->ExceptionCheck()) env->ExceptionClear();
    }
    env->CallVoidMethod(conn, disc);
    if (env->ExceptionCheck()) env->ExceptionClear();
  } while (false);
  env->PopLocalFrame(nullptr);
  if (attached) g_vm->DetachCurrentThread();
  return res;
}

// ---------------------------------------------------------------- state + drawing helpers
struct Friend { std::string id, nick; };
std::vector<Friend> g_friends;
std::map<std::string, std::vector<Msg>> g_dm;
std::map<std::string, int> g_dmUnread;
std::string g_chan;
std::atomic<int> g_tab{0}; // 0 chat, 1 friends
int g_localCounter = 0;

void draw();
void spawn(std::function<void()> fn);

struct Pal { uint32_t border, bg, accent, btn, row, rowHi, hint, mine, other, inBg, green; };
const Pal kPals[5] = {
    {0xFF6D5BD0u, 0x201A33u, 0xFFEC4899u, 0xFF7C6FC4u, 0xFF3B3160u, 0xFF5B4B8Au, 0xFFCCCCFFu, 0xFFB7E4FFu, 0xFFFFE0F0u, 0xFFEDE7FAu, 0xFF3DBE7Au},
    {0xFFF472B6u, 0x3A1A2Eu, 0xFFFF5FA2u, 0xFFD45A9Au, 0xFF5A2B48u, 0xFF7A3A60u, 0xFFFFD0E8u, 0xFFFFE7A8u, 0xFFFFFFFFu, 0xFFFFF0F6u, 0xFF3DBE7Au},
    {0xFF38BDF8u, 0x0F2538u, 0xFF0EA5E9u, 0xFF2F7FB0u, 0xFF1C3F5Cu, 0xFF2B5C82u, 0xFFBFE6FFu, 0xFFA7F3D0u, 0xFFE0F2FEu, 0xFFE8F6FFu, 0xFF22C55Eu},
    {0xFF4ADE80u, 0x13261Cu, 0xFF22C55Eu, 0xFF3F8F5Au, 0xFF21402Du, 0xFF2F5E40u, 0xFFCFF5DAu, 0xFFFDE68Au, 0xFFE8FFEFu, 0xFFEAFBEFu, 0xFFEC4899u},
    {0xFF8B8BA8u, 0x0B0B12u, 0xFFA78BFAu, 0xFF4B4B6Bu, 0xFF1B1B2Au, 0xFF2E2E48u, 0xFFC0C0E0u, 0xFF9AE6B4u, 0xFFF0F0F0u, 0xFFE6E6F2u, 0xFF22C55Eu}};
// Current palette: chosen theme + optional custom accent colour + see-through level.
Pal T() {
  Pal p = kPals[std::clamp(g_theme, 0, 4)];
  std::string h = g_customHex;
  if (!h.empty() && h[0] == '#') h.erase(0, 1);
  if (h.size() == 6) {
    char *end = nullptr;
    const unsigned long rgb = std::strtoul(h.c_str(), &end, 16);
    if (end && *end == 0) { p.accent = 0xFF000000u | static_cast<uint32_t>(rgb); p.border = p.accent; }
  }
  const uint32_t a = static_cast<uint32_t>(std::clamp(g_opacity, 30, 100) * 255 / 100);
  p.bg = (a << 24) | (p.bg & 0x00FFFFFFu);
  return p;
}

std::string cleanId(const std::string &s) {
  std::string o;
  for (unsigned char c : s) if (std::isalnum(c) || c == '_') o += static_cast<char>(std::tolower(c));
  if (o.size() > 20) o.resize(20);
  return o;
}
std::string inboxTopic(const std::string &id) { return "levichatu" + id; }
std::string outTopic() { return g_chan.empty() ? topic() : inboxTopic(g_chan); }
std::string nickOf(const std::string &id) { // g_mutex held
  for (const Friend &f : g_friends) if (f.id == id) return f.nick;
  return id;
}
std::vector<Msg> &chanVec() { return g_chan.empty() ? g_msgs : g_dm[g_chan]; } // g_mutex held
std::string safeField(std::string s) { for (char &c : s) if (c == '|' || c == '\n' || c == '\r') c = ' '; return s; }

void saveFriends() { // g_mutex held
  std::ofstream f(g_dataDir + "/friends.txt", std::ios::trunc);
  for (const Friend &fr : g_friends) f << fr.id << "|" << fr.nick << "\n";
}
void loadFriends() {
  std::ifstream f(g_dataDir + "/friends.txt");
  std::string line;
  while (std::getline(f, line)) {
    const size_t b = line.find('|');
    if (b == std::string::npos || b == 0) continue;
    g_friends.push_back({line.substr(0, b), line.substr(b + 1)});
  }
  for (const Friend &fr : g_friends) {
    std::ifstream h(g_dataDir + "/dm_" + fr.id + ".txt");
    std::vector<std::string> lines;
    while (std::getline(h, line)) if (!line.empty()) lines.push_back(line);
    for (size_t i = lines.size() > 40 ? lines.size() - 40 : 0; i < lines.size(); ++i) {
      Msg m;
      m.id = "h" + std::to_string(++g_localCounter);
      m.text = lines[i];
      g_dm[fr.id].push_back(m);
    }
  }
}
void logDm(const std::string &id, const std::string &line) { // any thread
  std::ofstream f(g_dataDir + "/dm_" + id + ".txt", std::ios::app);
  f << line << "\n";
}
void ensureFriend(const std::string &id, const std::string &nick) { // g_mutex held
  for (const Friend &f : g_friends) if (f.id == id) return;
  g_friends.push_back({id, nick.empty() ? id : safeField(nick).substr(0, 16)});
  saveFriends();
}

void dRect(CmdList &v, float x, float y, float w, float h, float rad, uint32_t col) {
  DrawCmd c;
  c.type = DrawType::RectFilled;
  c.x = x; c.y = y; c.w = w; c.h = h; c.x3 = rad; c.color = col;
  v.push_back(std::move(c));
}
void dCircle(CmdList &v, float x, float y, float r, uint32_t col) {
  DrawCmd c;
  c.type = DrawType::CircleFilled;
  c.x = x; c.y = y; c.size = r; c.color = col;
  v.push_back(std::move(c));
}
void dText(CmdList &v, float x, float y, float size, uint32_t col, const std::string &t, float align = 0.0f) {
  DrawCmd c;
  c.type = DrawType::Text;
  c.x = x; c.y = y; c.size = size; c.color = col; c.text = t; c.w = align;
  v.push_back(std::move(c));
}
struct Rect {
  float x = 0, y = 0, w = 0, h = 0;
  bool has(float px, float py) const { return px >= x && px <= x + w && py >= y && py <= y + h; }
};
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
void surface(float &w, float &h) {
  auto sz = pl::modmenu::getHudSurfaceSize();
  w = sz.width < 200.0f ? 1280.0f : sz.width;
  h = sz.height < 200.0f ? 720.0f : sz.height;
}
bool isMine(const std::string &text) { return text.rfind(g_name + ":", 0) == 0; }

// ---------------------------------------------------------------- games
// (chess engine and 2048 come from the AI Chat pack; here they also play against friends)
struct CPos {
  int8_t b[64];
  bool w = true;
  int castle = 15; // 1 white king side, 2 white queen side, 4 black king side, 8 black queen side
  int ep = -1;
};
struct CMove { int8_t f = 0, t = 0, promo = 0; };

CPos csStart() {
  CPos p{};
  const int8_t back[8] = {4, 2, 3, 5, 6, 3, 2, 4};
  for (int c = 0; c < 8; ++c) {
    p.b[c] = static_cast<int8_t>(-back[c]);
    p.b[8 + c] = -1;
    p.b[48 + c] = 1;
    p.b[56 + c] = back[c];
    for (int r = 2; r < 6; ++r) p.b[r * 8 + c] = 0;
  }
  return p;
}

bool csAttacked(const CPos &p, int sq, bool byW) {
  static const int N[8][2] = {{-2, -1}, {-2, 1}, {-1, -2}, {-1, 2}, {1, -2}, {1, 2}, {2, -1}, {2, 1}};
  static const int K[8][2] = {{-1, -1}, {-1, 0}, {-1, 1}, {0, -1}, {0, 1}, {1, -1}, {1, 0}, {1, 1}};
  const int r = sq / 8, c = sq % 8, sg = byW ? 1 : -1;
  const int pr = byW ? r + 1 : r - 1;
  for (int dc = -1; dc <= 1; dc += 2)
    if (pr >= 0 && pr < 8 && c + dc >= 0 && c + dc < 8 && p.b[pr * 8 + c + dc] == sg) return true;
  for (auto &d : N) {
    const int rr = r + d[0], cc = c + d[1];
    if (rr >= 0 && rr < 8 && cc >= 0 && cc < 8 && p.b[rr * 8 + cc] == 2 * sg) return true;
  }
  for (auto &d : K) {
    const int rr = r + d[0], cc = c + d[1];
    if (rr >= 0 && rr < 8 && cc >= 0 && cc < 8 && p.b[rr * 8 + cc] == 6 * sg) return true;
  }
  for (int k = 0; k < 8; ++k) {
    const bool diag = (K[k][0] != 0 && K[k][1] != 0);
    int rr = r + K[k][0], cc = c + K[k][1];
    while (rr >= 0 && rr < 8 && cc >= 0 && cc < 8) {
      const int v = p.b[rr * 8 + cc];
      if (v != 0) {
        if ((v > 0) == byW) {
          const int t = std::abs(v);
          if (t == 5 || (diag && t == 3) || (!diag && t == 4)) return true;
        }
        break;
      }
      rr += K[k][0];
      cc += K[k][1];
    }
  }
  return false;
}

bool csInCheck(const CPos &p, bool white) {
  const int8_t king = white ? 6 : -6;
  for (int i = 0; i < 64; ++i)
    if (p.b[i] == king) return csAttacked(p, i, !white);
  return false;
}

void csPseudo(const CPos &p, std::vector<CMove> &mv) {
  static const int N[8][2] = {{-2, -1}, {-2, 1}, {-1, -2}, {-1, 2}, {1, -2}, {1, 2}, {2, -1}, {2, 1}};
  static const int K[8][2] = {{-1, -1}, {-1, 0}, {-1, 1}, {0, -1}, {0, 1}, {1, -1}, {1, 0}, {1, 1}};
  auto add = [&](int f, int t, int promo = 0) { mv.push_back({static_cast<int8_t>(f), static_cast<int8_t>(t), static_cast<int8_t>(promo)}); };
  for (int sq = 0; sq < 64; ++sq) {
    const int v = p.b[sq];
    if (v == 0 || (v > 0) != p.w) continue;
    const int r = sq / 8, c = sq % 8, t = std::abs(v);
    if (t == 1) {
      const int dir = p.w ? -1 : 1, start = p.w ? 6 : 1, last = p.w ? 0 : 7;
      const int r1 = r + dir;
      if (r1 < 0 || r1 > 7) continue;
      if (p.b[r1 * 8 + c] == 0) {
        add(sq, r1 * 8 + c, r1 == last ? 5 : 0);
        if (r == start && p.b[(r + 2 * dir) * 8 + c] == 0) add(sq, (r + 2 * dir) * 8 + c);
      }
      for (int dc = -1; dc <= 1; dc += 2) {
        const int cc = c + dc;
        if (cc < 0 || cc > 7) continue;
        const int to = r1 * 8 + cc, tv = p.b[to];
        if ((tv != 0 && (tv > 0) != p.w) || to == p.ep) add(sq, to, r1 == last ? 5 : 0);
      }
    } else if (t == 2 || t == 6) {
      const auto &D = (t == 2) ? N : K;
      for (int k = 0; k < 8; ++k) {
        const int rr = r + D[k][0], cc = c + D[k][1];
        if (rr < 0 || rr > 7 || cc < 0 || cc > 7) continue;
        const int tv = p.b[rr * 8 + cc];
        if (tv == 0 || (tv > 0) != p.w) add(sq, rr * 8 + cc);
      }
      if (t == 6) {
        if (p.w && sq == 60 && !csAttacked(p, 60, false)) {
          if ((p.castle & 1) && p.b[61] == 0 && p.b[62] == 0 && p.b[63] == 4 && !csAttacked(p, 61, false) && !csAttacked(p, 62, false)) add(60, 62);
          if ((p.castle & 2) && p.b[59] == 0 && p.b[58] == 0 && p.b[57] == 0 && p.b[56] == 4 && !csAttacked(p, 59, false) && !csAttacked(p, 58, false)) add(60, 58);
        }
        if (!p.w && sq == 4 && !csAttacked(p, 4, true)) {
          if ((p.castle & 4) && p.b[5] == 0 && p.b[6] == 0 && p.b[7] == -4 && !csAttacked(p, 5, true) && !csAttacked(p, 6, true)) add(4, 6);
          if ((p.castle & 8) && p.b[3] == 0 && p.b[2] == 0 && p.b[1] == 0 && p.b[0] == -4 && !csAttacked(p, 3, true) && !csAttacked(p, 2, true)) add(4, 2);
        }
      }
    } else {
      for (int k = 0; k < 8; ++k) {
        const bool diag = (K[k][0] != 0 && K[k][1] != 0);
        if ((t == 3 && !diag) || (t == 4 && diag)) continue;
        int rr = r + K[k][0], cc = c + K[k][1];
        while (rr >= 0 && rr < 8 && cc >= 0 && cc < 8) {
          const int tv = p.b[rr * 8 + cc];
          if (tv == 0) {
            add(sq, rr * 8 + cc);
          } else {
            if ((tv > 0) != p.w) add(sq, rr * 8 + cc);
            break;
          }
          rr += K[k][0];
          cc += K[k][1];
        }
      }
    }
  }
}

CPos csApply(const CPos &p, const CMove &m) {
  CPos q = p;
  const int v = q.b[m.f], t = std::abs(v);
  q.ep = -1;
  if (t == 1 && m.t == p.ep && (m.f % 8) != (m.t % 8) && p.b[m.t] == 0) q.b[p.w ? m.t + 8 : m.t - 8] = 0; // en passant
  if (t == 1 && std::abs(m.t - m.f) == 16) q.ep = (m.f + m.t) / 2;
  if (t == 6 && std::abs(m.t - m.f) == 2) { // castling: move the rook too
    if (m.t == 62) { q.b[61] = q.b[63]; q.b[63] = 0; }
    else if (m.t == 58) { q.b[59] = q.b[56]; q.b[56] = 0; }
    else if (m.t == 6) { q.b[5] = q.b[7]; q.b[7] = 0; }
    else if (m.t == 2) { q.b[3] = q.b[0]; q.b[0] = 0; }
  }
  q.b[m.t] = static_cast<int8_t>(m.promo ? (v > 0 ? m.promo : -m.promo) : v);
  q.b[m.f] = 0;
  for (int s : {m.f, m.t}) {
    if (s == 60) q.castle &= ~3;
    if (s == 4) q.castle &= ~12;
    if (s == 63) q.castle &= ~1;
    if (s == 56) q.castle &= ~2;
    if (s == 7) q.castle &= ~4;
    if (s == 0) q.castle &= ~8;
  }
  q.w = !p.w;
  return q;
}

void csLegal(const CPos &p, std::vector<CMove> &out) {
  std::vector<CMove> ps;
  csPseudo(p, ps);
  out.clear();
  for (const auto &m : ps) {
    const CPos q = csApply(p, m);
    if (!csInCheck(q, p.w)) out.push_back(m);
  }
}

int csEval(const CPos &p) {
  static const int val[7] = {0, 100, 320, 330, 500, 900, 0};
  int sc = 0;
  for (int i = 0; i < 64; ++i) {
    const int v = p.b[i];
    if (!v) continue;
    const int t = std::abs(v), r = i / 8, c = i % 8;
    int s = val[t];
    const float dc = std::fabs(static_cast<float>(c) - 3.5f), dr = std::fabs(static_cast<float>(r) - 3.5f);
    const int center = static_cast<int>(6.0f - 2.0f * std::max(dc, dr));
    if (t == 2 || t == 3) s += center * 4;
    if (t == 5) s += center;
    if (t == 1) s += (v > 0 ? (6 - r) : (r - 1)) * 6 + (c >= 2 && c <= 5 ? 3 : 0);
    if (t == 6) s += (r == (v > 0 ? 7 : 0)) ? 8 : 0;
    sc += v > 0 ? s : -s;
  }
  return sc;
}

int csMoveScore(const CPos &p, const CMove &m) {
  static const int val[7] = {0, 100, 320, 330, 500, 900, 2000};
  const int vic = std::abs(p.b[m.t]), att = std::abs(p.b[m.f]);
  int s = vic ? 10 * val[vic] - val[att] / 10 + 1000 : 0;
  if (m.promo) s += 800;
  return s;
}

long g_csNodes = 0;
const long kCsMaxNodes = 700000;

int csQuiet(const CPos &p, int alpha, int beta, int qd) {
  const int sign = p.w ? 1 : -1;
  const int stand = sign * csEval(p);
  if (stand >= beta) return beta;
  if (stand > alpha) alpha = stand;
  if (qd == 0 || g_csNodes > kCsMaxNodes) return alpha;
  std::vector<CMove> mv;
  csLegal(p, mv);
  std::vector<CMove> caps;
  for (const auto &m : mv)
    if (p.b[m.t] != 0 || m.promo) caps.push_back(m);
  std::sort(caps.begin(), caps.end(), [&](const CMove &a, const CMove &b) { return csMoveScore(p, a) > csMoveScore(p, b); });
  for (const auto &m : caps) {
    ++g_csNodes;
    const int sc = -csQuiet(csApply(p, m), -beta, -alpha, qd - 1);
    if (sc >= beta) return beta;
    if (sc > alpha) alpha = sc;
  }
  return alpha;
}

int csSearch(const CPos &p, int depth, int alpha, int beta, int ply) {
  ++g_csNodes;
  std::vector<CMove> mv;
  csLegal(p, mv);
  if (mv.empty()) return csInCheck(p, p.w) ? -30000 + ply : 0;
  if (depth <= 0 || g_csNodes > kCsMaxNodes) return depth <= 0 ? csQuiet(p, alpha, beta, 3) : (p.w ? 1 : -1) * csEval(p);
  std::sort(mv.begin(), mv.end(), [&](const CMove &a, const CMove &b) { return csMoveScore(p, a) > csMoveScore(p, b); });
  for (const auto &m : mv) {
    const int sc = -csSearch(csApply(p, m), depth - 1, -beta, -alpha, ply + 1);
    if (sc >= beta) return beta;
    if (sc > alpha) alpha = sc;
  }
  return alpha;
}

uint32_t g_gameRng = 2463534242u;
uint32_t gameRand() {
  g_gameRng ^= g_gameRng << 13;
  g_gameRng ^= g_gameRng >> 17;
  g_gameRng ^= g_gameRng << 5;
  return g_gameRng;
}

bool csBest(const CPos &p, int level, CMove &best) {
  std::vector<CMove> mv;
  csLegal(p, mv);
  if (mv.empty()) return false;
  g_csNodes = 0;
  const int depth = 1 + std::clamp(level, 0, 3);
  std::sort(mv.begin(), mv.end(), [&](const CMove &a, const CMove &b) { return csMoveScore(p, a) > csMoveScore(p, b); });
  std::vector<std::pair<int, size_t>> sc;
  for (size_t i = 0; i < mv.size(); ++i) {
    const int s = -csSearch(csApply(p, mv[i]), depth - 1, -31000, 31000, 1);
    sc.push_back({s + (level == 0 ? static_cast<int>(gameRand() % 140) : static_cast<int>(gameRand() % 6)), i});
  }
  std::sort(sc.begin(), sc.end(), [](auto &a, auto &b) { return a.first > b.first; });
  best = mv[sc[0].second];
  return true;
}



struct ChessGame {
  CPos pos = csStart();
  std::vector<CPos> hist;
  int sel = -1, lastF = -1, lastT = -1, level = 1, gen = 0;
  std::vector<CMove> targets;
  bool humanWhite = true, over = false, mp = false;
  std::string status = "Your move (white)";
};
ChessGame g_chess;
std::atomic<bool> g_chessThink{false};
bool g_gameOpen = false;
int g_gameKind = 0; // 0 chess, 1 2048, 2 tic-tac-toe, 3 connect 4

struct G2048 {
  int g[16] = {0};
  int score = 0, best = 0;
  bool over = false, started = false;
};
G2048 g_2048;

void g2048Spawn() {
  int empty[16], n = 0;
  for (int i = 0; i < 16; ++i)
    if (!g_2048.g[i]) empty[n++] = i;
  if (!n) return;
  g_2048.g[empty[gameRand() % static_cast<uint32_t>(n)]] = (gameRand() % 10 == 0) ? 4 : 2;
}
void g2048New() {
  const int best = g_2048.best;
  g_2048 = G2048();
  g_2048.best = best;
  g_2048.started = true;
  g2048Spawn();
  g2048Spawn();
}
void g2048Move(int dir) { // 0 left 1 right 2 up 3 down
  if (g_2048.over) return;
  bool changed = false;
  for (int i = 0; i < 4; ++i) {
    int idx[4];
    for (int k = 0; k < 4; ++k)
      idx[k] = dir == 0 ? i * 4 + k : dir == 1 ? i * 4 + 3 - k : dir == 2 ? k * 4 + i : (3 - k) * 4 + i;
    int line[4], n = 0;
    for (int k = 0; k < 4; ++k)
      if (g_2048.g[idx[k]]) line[n++] = g_2048.g[idx[k]];
    int out[4] = {0, 0, 0, 0}, o = 0;
    for (int k = 0; k < n; ++k) {
      if (k + 1 < n && line[k] == line[k + 1]) {
        out[o++] = line[k] * 2;
        g_2048.score += line[k] * 2;
        ++k;
      } else {
        out[o++] = line[k];
      }
    }
    for (int k = 0; k < 4; ++k) {
      if (g_2048.g[idx[k]] != out[k]) changed = true;
      g_2048.g[idx[k]] = out[k];
    }
  }
  if (!changed) return;
  g2048Spawn();
  g_2048.best = std::max(g_2048.best, g_2048.score);
  bool can = false;
  for (int i = 0; i < 16 && !can; ++i) {
    if (!g_2048.g[i]) can = true;
    if (i % 4 < 3 && g_2048.g[i] == g_2048.g[i + 1]) can = true;
    if (i < 12 && g_2048.g[i] == g_2048.g[i + 4]) can = true;
  }
  g_2048.over = !can;
}



std::mutex g_gameMutex;

// Multiplayer link with one friend.
struct Mp { bool active = false; std::string fid, fname; int game = -1; } g_mp;
std::string g_pendingFid;
int g_pendingGame = -1;
int g_gameFriend = 0;
std::atomic<int> g_mmGame{-1};
std::chrono::steady_clock::time_point g_mmStart, g_mmPost;
void startMatchmaking();
void cancelMatchmaking();
const char *kGameKey[4] = {"chess", "2048", "ttt", "c4"};
const char *kGameLabel[4] = {"Chess", "2048", "Tic-Tac-Toe", "Connect 4"};

void sendGameMsg(const std::string &toId, const std::string &game, const std::string &cmd, const std::string &arg);

struct Ttt { int c[9] = {0}; int turn = 1, human = 1, level = 1, winner = 0; bool over = false, mp = false; std::string status = "Your move (X)"; };
Ttt g_ttt;
struct C4 { int c[42] = {0}; int turn = 1, human = 1, level = 1, winner = 0; bool over = false, mp = false; std::string status = "Your move (red)"; };
C4 g_c4;

// ---- chess flow
void chessAfterMove() { // g_gameMutex held
  std::vector<CMove> mv;
  csLegal(g_chess.pos, mv);
  const bool chk = csInCheck(g_chess.pos, g_chess.pos.w);
  const bool humanTurn = g_chess.pos.w == g_chess.humanWhite;
  if (mv.empty()) {
    g_chess.over = true;
    g_chess.status = chk ? (humanTurn ? "Checkmate - you lose" : "Checkmate - YOU WIN!") : "Stalemate - draw";
  } else {
    const std::string other = g_chess.mp ? g_mp.fname + "'s move" : "Thinking...";
    g_chess.status = std::string(humanTurn ? "Your move" : other) + (chk ? " - CHECK!" : "");
  }
}

void chessAiRun(int gen) {
  g_chessThink = true;
  CPos pos;
  int level;
  {
    std::lock_guard<std::mutex> lock(g_gameMutex);
    pos = g_chess.pos;
    level = g_chess.level;
  }
  CMove m;
  const bool ok = csBest(pos, level, m);
  {
    std::lock_guard<std::mutex> lock(g_gameMutex);
    if (ok && gen == g_chess.gen && !g_shuttingDown.load()) {
      g_chess.hist.push_back(g_chess.pos);
      g_chess.pos = csApply(g_chess.pos, m);
      g_chess.lastF = m.f;
      g_chess.lastT = m.t;
      g_chess.sel = -1;
      g_chess.targets.clear();
      chessAfterMove();
    }
  }
  g_chessThink = false;
  draw();
}

void spawn(std::function<void()> fn);

void chessStartAi() { // g_gameMutex held
  const int gen = g_chess.gen;
  g_chess.status = "Thinking...";
  spawn([gen]() {
    while (g_chessThink.load() && !g_shuttingDown.load()) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    chessAiRun(gen);
  });
}

void chessNew() { // g_gameMutex held
  const bool hw = g_chess.humanWhite;
  const int lvl = g_chess.level, gen = g_chess.gen + 1;
  g_chess = ChessGame();
  g_chess.humanWhite = hw;
  g_chess.level = lvl;
  g_chess.gen = gen;
  g_chess.status = hw ? "Your move (white)" : "I start...";
  if (!hw) chessStartAi();
}

void chessTap(int sq) { // g_gameMutex held
  if (g_chess.over || g_chessThink.load() || g_chess.pos.w != g_chess.humanWhite) return;
  if (g_chess.sel >= 0) {
    for (const auto &m : g_chess.targets) {
      if (m.t == sq) {
        g_chess.hist.push_back(g_chess.pos);
        g_chess.pos = csApply(g_chess.pos, m);
        g_chess.lastF = m.f;
        g_chess.lastT = m.t;
        g_chess.sel = -1;
        g_chess.targets.clear();
        chessAfterMove();
        if (g_chess.mp) sendGameMsg(g_mp.fid, "chess", "mv", std::to_string(m.f) + "," + std::to_string(m.t));
        else if (!g_chess.over) chessStartAi();
        return;
      }
    }
  }
  const int v = g_chess.pos.b[sq];
  if (v != 0 && (v > 0) == g_chess.humanWhite) {
    g_chess.sel = sq;
    std::vector<CMove> all;
    csLegal(g_chess.pos, all);
    g_chess.targets.clear();
    for (const auto &m : all)
      if (m.f == sq) g_chess.targets.push_back(m);
  } else {
    g_chess.sel = -1;
    g_chess.targets.clear();
  }
}

// ---- tic-tac-toe
int tttWinner(const int *c) {
  static const int L[8][3] = {{0,1,2},{3,4,5},{6,7,8},{0,3,6},{1,4,7},{2,5,8},{0,4,8},{2,4,6}};
  for (auto &l : L) if (c[l[0]] && c[l[0]] == c[l[1]] && c[l[1]] == c[l[2]]) return c[l[0]];
  return 0;
}
int tttMinimax(int *c, int turn, int me) {
  const int w = tttWinner(c);
  if (w) return w == me ? 10 : -10;
  bool any = false;
  int best = turn == me ? -100 : 100;
  for (int i = 0; i < 9; ++i) if (!c[i]) {
    any = true;
    c[i] = turn;
    const int s = tttMinimax(c, 3 - turn, me);
    c[i] = 0;
    best = turn == me ? std::max(best, s) : std::min(best, s);
  }
  return any ? best : 0;
}
void tttUpdate() { // g_gameMutex held
  g_ttt.winner = tttWinner(g_ttt.c);
  bool full = true;
  for (int i = 0; i < 9; ++i) if (!g_ttt.c[i]) full = false;
  if (g_ttt.winner) { g_ttt.over = true; g_ttt.status = g_ttt.winner == g_ttt.human ? "YOU WIN!" : (g_ttt.mp ? "You lose" : "I win!"); }
  else if (full) { g_ttt.over = true; g_ttt.status = "Draw"; }
  else g_ttt.status = g_ttt.turn == g_ttt.human ? "Your move" : (g_ttt.mp ? g_mp.fname + "'s move" : "Thinking...");
}
void tttNew() { // g_gameMutex held
  const int lv = g_ttt.level;
  g_ttt = Ttt();
  g_ttt.level = lv;
  tttUpdate();
}
void tttAi() { // g_gameMutex held, phone is O (or X if human is O)
  if (g_ttt.over || g_ttt.mp || g_ttt.turn == g_ttt.human) return;
  const int me = g_ttt.turn;
  int bestI = -1, bestS = -1000;
  std::vector<int> freeC;
  for (int i = 0; i < 9; ++i) if (!g_ttt.c[i]) freeC.push_back(i);
  if (freeC.empty()) return;
  if (g_ttt.level == 0 || (g_ttt.level == 1 && gameRand() % 3 == 0)) {
    bestI = freeC[gameRand() % freeC.size()];
  } else {
    for (int i : freeC) {
      g_ttt.c[i] = me;
      const int s = tttMinimax(g_ttt.c, 3 - me, me) + static_cast<int>(gameRand() % 2);
      g_ttt.c[i] = 0;
      if (s > bestS) { bestS = s; bestI = i; }
    }
  }
  g_ttt.c[bestI] = me;
  g_ttt.turn = 3 - me;
  tttUpdate();
}
void tttTap(int cell) { // g_gameMutex held
  if (g_ttt.over || cell < 0 || cell > 8 || g_ttt.c[cell] || g_ttt.turn != g_ttt.human) return;
  g_ttt.c[cell] = g_ttt.human;
  g_ttt.turn = 3 - g_ttt.human;
  tttUpdate();
  if (g_ttt.mp) sendGameMsg(g_mp.fid, "ttt", "mv", std::to_string(cell));
  else tttAi();
}

// ---- connect 4 (7 columns x 6 rows, index = row*7+col, row 0 = top)
int c4Winner(const int *c) {
  static const int D[4][2] = {{0,1},{1,0},{1,1},{1,-1}};
  for (int r = 0; r < 6; ++r) for (int q = 0; q < 7; ++q) {
    const int v = c[r * 7 + q];
    if (!v) continue;
    for (auto &d : D) {
      int k = 1;
      for (; k < 4; ++k) {
        const int rr = r + d[0] * k, qq = q + d[1] * k;
        if (rr < 0 || rr > 5 || qq < 0 || qq > 6 || c[rr * 7 + qq] != v) break;
      }
      if (k == 4) return v;
    }
  }
  return 0;
}
int c4Drop(int *c, int col, int who) {
  if (col < 0 || col > 6) return -1;
  for (int r = 5; r >= 0; --r) if (!c[r * 7 + col]) { c[r * 7 + col] = who; return r; }
  return -1;
}
int c4Score(const int *c, int me) {
  static const int D[4][2] = {{0,1},{1,0},{1,1},{1,-1}};
  int s = 0;
  for (int r = 0; r < 6; ++r) for (int q = 0; q < 7; ++q) for (auto &d : D) {
    int mine = 0, theirs = 0, ok = 1;
    for (int k = 0; k < 4; ++k) {
      const int rr = r + d[0] * k, qq = q + d[1] * k;
      if (rr < 0 || rr > 5 || qq < 0 || qq > 6) { ok = 0; break; }
      const int v = c[rr * 7 + qq];
      if (v == me) ++mine; else if (v) ++theirs;
    }
    if (!ok) continue;
    if (mine && !theirs) s += mine == 3 ? 5 : mine == 2 ? 2 : 0;
    if (theirs && !mine) s -= theirs == 3 ? 6 : theirs == 2 ? 2 : 0;
  }
  for (int r = 0; r < 6; ++r) if (c[r * 7 + 3] == me) s += 3;
  return s;
}
int c4Search(int *c, int depth, int alpha, int beta, int turn, int me) {
  const int w = c4Winner(c);
  if (w) return w == me ? 100000 + depth : -100000 - depth;
  if (depth == 0) return c4Score(c, me);
  bool any = false;
  int best = turn == me ? -1000000 : 1000000;
  static const int order[7] = {3, 2, 4, 1, 5, 0, 6};
  for (int col : order) {
    const int r = c4Drop(c, col, turn);
    if (r < 0) continue;
    any = true;
    const int s = c4Search(c, depth - 1, alpha, beta, 3 - turn, me);
    c[r * 7 + col] = 0;
    if (turn == me) { best = std::max(best, s); alpha = std::max(alpha, s); }
    else { best = std::min(best, s); beta = std::min(beta, s); }
    if (alpha >= beta) break;
  }
  return any ? best : 0;
}
void c4Update() { // g_gameMutex held
  g_c4.winner = c4Winner(g_c4.c);
  bool full = true;
  for (int i = 0; i < 7; ++i) if (!g_c4.c[i]) full = false;
  if (g_c4.winner) { g_c4.over = true; g_c4.status = g_c4.winner == g_c4.human ? "YOU WIN!" : (g_c4.mp ? "You lose" : "I win!"); }
  else if (full) { g_c4.over = true; g_c4.status = "Draw"; }
  else g_c4.status = g_c4.turn == g_c4.human ? "Your move" : (g_c4.mp ? g_mp.fname + "'s move" : "Thinking...");
}
void c4New() { // g_gameMutex held
  const int lv = g_c4.level;
  g_c4 = C4();
  g_c4.level = lv;
  c4Update();
}
void c4Ai() { // g_gameMutex held
  if (g_c4.over || g_c4.mp || g_c4.turn == g_c4.human) return;
  const int me = g_c4.turn;
  const int depth = g_c4.level == 0 ? 1 : g_c4.level == 1 ? 3 : g_c4.level == 2 ? 5 : 7;
  int bestCol = -1, bestS = -10000000;
  static const int order[7] = {3, 2, 4, 1, 5, 0, 6};
  for (int col : order) {
    const int r = c4Drop(g_c4.c, col, me);
    if (r < 0) continue;
    int s = c4Search(g_c4.c, depth, -1000000, 1000000, 3 - me, me);
    g_c4.c[r * 7 + col] = 0;
    if (g_c4.level == 0) s += static_cast<int>(gameRand() % 200);
    if (s > bestS) { bestS = s; bestCol = col; }
  }
  if (bestCol >= 0) { c4Drop(g_c4.c, bestCol, me); g_c4.turn = 3 - me; }
  c4Update();
}
void c4Tap(int col) { // g_gameMutex held
  if (g_c4.over || g_c4.turn != g_c4.human) return;
  if (c4Drop(g_c4.c, col, g_c4.human) < 0) return;
  g_c4.turn = 3 - g_c4.human;
  c4Update();
  if (g_c4.mp) sendGameMsg(g_mp.fid, "c4", "mv", std::to_string(col));
  else c4Ai();
}

// ---- multiplayer plumbing
int gameIndex(const std::string &k) { for (int i = 0; i < 4; ++i) if (k == kGameKey[i]) return i; return -1; }

void startMp(const std::string &fid, const std::string &fname, int game, bool first) { // g_gameMutex held
  g_mp = {true, fid, fname, game};
  g_gameKind = game;
  g_gameOpen = true;
  if (game == 0) {
    g_chess.gen++;
    const int g = g_chess.gen;
    g_chess = ChessGame();
    g_chess.gen = g;
    g_chess.mp = true;
    g_chess.humanWhite = first;
    g_chess.status = first ? "Your move (white)" : fname + "'s move";
  } else if (game == 2) {
    g_ttt = Ttt();
    g_ttt.mp = true;
    g_ttt.human = first ? 1 : 2;
    tttUpdate();
  } else if (game == 3) {
    g_c4 = C4();
    g_c4.mp = true;
    g_c4.human = first ? 1 : 2;
    c4Update();
  }
}

// An incoming move from the friend.
void mpMove(const std::string &fid, const std::string &game, const std::string &arg) {
  std::lock_guard<std::mutex> lock(g_gameMutex);
  if (!g_mp.active || g_mp.fid != fid || gameIndex(game) != g_mp.game) return;
  if (g_mp.game == 0 && g_chess.mp && !g_chess.over && g_chess.pos.w != g_chess.humanWhite) {
    const size_t cm = arg.find(',');
    if (cm == std::string::npos) return;
    const int f = std::atoi(arg.c_str()), t = std::atoi(arg.c_str() + cm + 1);
    std::vector<CMove> all;
    csLegal(g_chess.pos, all);
    for (const auto &m : all) if (m.f == f && m.t == t) {
      g_chess.hist.push_back(g_chess.pos);
      g_chess.pos = csApply(g_chess.pos, m);
      g_chess.lastF = m.f; g_chess.lastT = m.t;
      g_chess.sel = -1; g_chess.targets.clear();
      chessAfterMove();
      break;
    }
  } else if (g_mp.game == 2 && g_ttt.mp && !g_ttt.over && g_ttt.turn != g_ttt.human) {
    const int cell = std::atoi(arg.c_str());
    if (cell >= 0 && cell < 9 && !g_ttt.c[cell]) { g_ttt.c[cell] = 3 - g_ttt.human; g_ttt.turn = g_ttt.human; tttUpdate(); }
  } else if (g_mp.game == 3 && g_c4.mp && !g_c4.over && g_c4.turn != g_c4.human) {
    if (c4Drop(g_c4.c, std::atoi(arg.c_str()), 3 - g_c4.human) >= 0) { g_c4.turn = g_c4.human; c4Update(); }
  }
}

// ---- game panel UI
struct GameLay { Rect panel, tab[4], close, board, c[8]; float cell = 0; };
GameLay gameLayout(float W, float H) {
  GameLay g;
  const float pw = std::min(W - 16.0f, 840.0f), ph = std::min(H - 16.0f, 600.0f);
  g.panel = {(W - pw) / 2, (H - ph) / 2, pw, ph};
  const float tw = std::min(110.0f, (pw - 130.0f) / 4.0f - 6.0f);
  for (int i = 0; i < 4; ++i) g.tab[i] = {g.panel.x + 10 + static_cast<float>(i) * (tw + 6), g.panel.y + 8, tw, 38};
  g.close = {g.panel.x + pw - 90, g.panel.y + 8, 80, 38};
  const float availH = ph - 62.0f;
  const float side = std::max(120.0f, std::min(availH - 6.0f, pw - 220.0f));
  g.board = {g.panel.x + 10, g.panel.y + 54, side, side};
  g.cell = side / 8.0f;
  const float cx = g.board.x + side + 12, cw = g.panel.x + pw - 10 - cx;
  const float gap = std::min(46.0f, (ph - 54.0f - 64.0f) / 7.0f);
  for (int i = 0; i < 8; ++i) g.c[i] = {cx, g.panel.y + 54 + (i ? 64.0f + static_cast<float>(i - 1) * gap : 0.0f), cw, std::min(40.0f, gap - 4)};
  return g;
}

int chessSquareAt(const GameLay &g, float x, float y, bool humanWhite) {
  if (!g.board.has(x, y)) return -1;
  int dc = static_cast<int>((x - g.board.x) / g.cell), dr = static_cast<int>((y - g.board.y) / g.cell);
  dc = std::clamp(dc, 0, 7);
  dr = std::clamp(dr, 0, 7);
  const int r = humanWhite ? dr : 7 - dr, c = humanWhite ? dc : 7 - dc;
  return r * 8 + c;
}

std::string friendLabel(); // defined later

void challengeFriend(); // defined later

void gameTouch(float sx, float sy, float ex, float ey, float W, float H) {
  const GameLay g = gameLayout(W, H);
  bool doChallenge = false, doFind = false;
  {
    std::lock_guard<std::mutex> lock(g_gameMutex);
    if (g.close.has(ex, ey)) { g_gameOpen = false; return; }
    for (int i = 0; i < 4; ++i)
      if (g.tab[i].has(ex, ey)) {
        g_gameKind = i;
        if (i == 1 && !g_2048.started) g2048New();
        return;
      }
    const bool pick = g.c[5].has(ex, ey), chal = g.c[6].has(ex, ey), find = g.c[7].has(ex, ey);
    if (pick) { g_gameFriend++; return; }
    if (find && g_gameKind != 1) { doFind = true; }
    else
    if (chal && g_gameKind != 1) { doChallenge = true; }
    else if (g_gameKind == 0) {
      if (g.board.has(ex, ey)) {
        chessTap(chessSquareAt(g, ex, ey, g_chess.humanWhite));
      } else if (g.c[1].has(ex, ey)) {
        g_mp.active = false;
        g_chess.mp = false;
        g_chess.gen++;
        chessNew();
      } else if (g.c[2].has(ex, ey) && !g_chess.mp) {
        g_chess.level = (g_chess.level + 1) % 4;
      } else if (g.c[3].has(ex, ey) && !g_chess.mp) {
        g_chess.humanWhite = !g_chess.humanWhite;
        chessNew();
      } else if (g.c[4].has(ex, ey) && !g_chess.mp) {
        if (!g_chessThink.load() && g_chess.hist.size() >= 2) {
          g_chess.pos = g_chess.hist[g_chess.hist.size() - 2];
          g_chess.hist.resize(g_chess.hist.size() - 2);
          g_chess.sel = -1; g_chess.targets.clear(); g_chess.lastF = g_chess.lastT = -1; g_chess.over = false;
          g_chess.gen++;
          chessAfterMove();
        }
      }
    } else if (g_gameKind == 1) {
      if (g.board.has(sx, sy) || g.board.has(ex, ey)) {
        const float dx = ex - sx, dy = ey - sy;
        if (std::max(std::fabs(dx), std::fabs(dy)) > 36.0f) {
          if (std::fabs(dx) > std::fabs(dy)) g2048Move(dx > 0 ? 1 : 0);
          else g2048Move(dy > 0 ? 3 : 2);
        }
      }
      if (g.c[1].has(ex, ey)) g2048Move(2);
      else if (g.c[2].has(ex, ey)) g2048Move(0);
      else if (g.c[3].has(ex, ey)) g2048Move(1);
      else if (g.c[4].has(ex, ey)) g2048Move(3);
      else if (g.c[5].has(ex, ey)) g2048New();
    } else if (g_gameKind == 2) {
      if (g.board.has(ex, ey)) {
        const int cc = std::clamp(static_cast<int>((ex - g.board.x) / (g.board.w / 3)), 0, 2);
        const int rr = std::clamp(static_cast<int>((ey - g.board.y) / (g.board.h / 3)), 0, 2);
        tttTap(rr * 3 + cc);
      } else if (g.c[1].has(ex, ey)) { g_mp.active = false; g_ttt.mp = false; tttNew(); }
      else if (g.c[2].has(ex, ey) && !g_ttt.mp) { g_ttt.level = (g_ttt.level + 1) % 3; }
      else if (g.c[3].has(ex, ey) && !g_ttt.mp) { g_ttt.human = 3 - g_ttt.human; const int lv = g_ttt.level; const int h = g_ttt.human; g_ttt = Ttt(); g_ttt.level = lv; g_ttt.human = h; tttUpdate(); if (h == 2) tttAi(); }
    } else if (g_gameKind == 3) {
      if (g.board.has(ex, ey)) {
        c4Tap(std::clamp(static_cast<int>((ex - g.board.x) / (g.board.w / 7)), 0, 6));
      } else if (g.c[1].has(ex, ey)) { g_mp.active = false; g_c4.mp = false; c4New(); }
      else if (g.c[2].has(ex, ey) && !g_c4.mp) { g_c4.level = (g_c4.level + 1) % 4; }
      else if (g.c[3].has(ex, ey) && !g_c4.mp) { g_c4.human = 3 - g_c4.human; const int lv = g_c4.level; const int h = g_c4.human; g_c4 = C4(); g_c4.level = lv; g_c4.human = h; c4Update(); if (h == 2) c4Ai(); }
    }
  }
  if (doChallenge) challengeFriend();
  if (doFind) { if (g_mmGame.load() >= 0) cancelMatchmaking(); else startMatchmaking(); }
  draw();
}

void dTri(CmdList &v, float x1, float y1, float x2, float y2, float x3, float y3, uint32_t col) {
  DrawCmd c;
  c.type = DrawType::TriangleFilled;
  c.x = x1; c.y = y1; c.w = x2; c.h = y2; c.x3 = x3; c.y3 = y3; c.color = col;
  v.push_back(std::move(c));
}

// A chess piece drawn from simple shapes. (cx, cy) = centre of the square, s = square size.
// type 1 pawn, 2 knight, 3 bishop, 4 rook, 5 queen, 6 king. g grows every shape a little (used for the outline).
void drawShape(CmdList &v, float cx, float cy, float s, int type, uint32_t col, float g, uint32_t cut) {
  auto R = [&](float x0, float y0, float x1, float y1, float rad) {
    dRect(v, cx + (x0 - g) * s, cy + (y0 - g) * s, (x1 - x0 + 2 * g) * s, (y1 - y0 + 2 * g) * s, rad * s, col);
  };
  auto C = [&](float x, float y, float r) { dCircle(v, cx + x * s, cy + y * s, (r + g) * s, col); };
  auto T = [&](float x1, float y1, float x2, float y2, float x3, float y3) {
    // grow the triangle away from its centre
    const float mx = (x1 + x2 + x3) / 3, my = (y1 + y2 + y3) / 3;
    auto gx = [&](float x) { return x + (x >= mx ? g : -g); };
    auto gy = [&](float y) { return y + (y >= my ? g : -g); };
    dTri(v, cx + gx(x1) * s, cy + gy(y1) * s, cx + gx(x2) * s, cy + gy(y2) * s, cx + gx(x3) * s, cy + gy(y3) * s, col);
  };
  R(-0.30f, 0.26f, 0.30f, 0.36f, 0.04f); // base
  switch (type) {
    case 1: // pawn
      C(0, -0.20f, 0.12f);
      T(-0.17f, 0.27f, 0.17f, 0.27f, 0, -0.10f);
      R(-0.14f, 0.12f, 0.14f, 0.27f, 0.02f);
      break;
    case 2: // knight
      T(-0.22f, 0.27f, 0.22f, 0.27f, 0.02f, -0.30f);
      T(-0.30f, 0.00f, 0.02f, -0.32f, 0.10f, 0.12f);
      T(0.02f, -0.34f, 0.12f, -0.20f, 0.17f, -0.36f);
      if (g == 0 && cut) dCircle(v, cx - 0.02f * s, cy - 0.15f * s, 0.035f * s, cut);
      break;
    case 3: // bishop
      T(-0.19f, 0.27f, 0.19f, 0.27f, 0, -0.14f);
      C(0, -0.22f, 0.12f);
      C(0, -0.36f, 0.05f);
      if (g == 0 && cut) dRect(v, cx - 0.01f * s, cy - 0.30f * s, 0.03f * s, 0.11f * s, 0, cut);
      break;
    case 4: // rook
      R(-0.17f, -0.12f, 0.17f, 0.27f, 0.02f);
      R(-0.24f, -0.26f, 0.24f, -0.12f, 0.02f);
      R(-0.24f, -0.36f, -0.12f, -0.24f, 0.0f);
      R(-0.06f, -0.36f, 0.06f, -0.24f, 0.0f);
      R(0.12f, -0.36f, 0.24f, -0.24f, 0.0f);
      break;
    case 5: // queen
      T(-0.24f, 0.27f, 0.24f, 0.27f, 0, -0.14f);
      R(-0.22f, -0.02f, 0.22f, 0.27f, 0.03f);
      C(-0.22f, -0.20f, 0.06f); C(-0.11f, -0.28f, 0.06f); C(0, -0.32f, 0.07f); C(0.11f, -0.28f, 0.06f); C(0.22f, -0.20f, 0.06f);
      T(-0.22f, -0.14f, 0.22f, -0.14f, 0, 0.04f);
      break;
    default: // king
      T(-0.22f, 0.27f, 0.22f, 0.27f, 0, -0.16f);
      R(-0.20f, 0.00f, 0.20f, 0.27f, 0.03f);
      C(0, -0.20f, 0.10f);
      R(-0.025f, -0.42f, 0.025f, -0.26f, 0.0f);
      R(-0.09f, -0.37f, 0.09f, -0.32f, 0.0f);
      break;
  }
}
void drawPiece(CmdList &v, float cx, float cy, float s, int type, bool white) {
  const uint32_t fill = white ? 0xFFFFF7E8u : 0xFF3A2F52u;
  const uint32_t edge = white ? 0xFF5A4B7Au : 0xFFE9D8FFu;
  dRect(v, cx - 0.26f * s, cy + 0.34f * s, 0.52f * s, 0.07f * s, 0.035f * s, 0x2A000000u); // soft shadow
  drawShape(v, cx, cy, s, type, edge, 0.03f, 0);
  drawShape(v, cx, cy, s, type, fill, 0.0f, edge);
}

void gbtn(CmdList &v, const Rect &r, uint32_t bg, const std::string &t) { button(v, r, bg, t, 15); }

void drawGames(CmdList &v, float W, float H) {
  const GameLay g = gameLayout(W, H);
  std::lock_guard<std::mutex> lock(g_gameMutex);
  const Pal P = T();
  const uint32_t kAcc = P.accent, kBtn = P.btn;
  softShadow(v, g.panel.x, g.panel.y, g.panel.w, g.panel.h, 20);
  dRect(v, g.panel.x - 3, g.panel.y - 3, g.panel.w + 6, g.panel.h + 6, 22, T().border);
  dRect(v, g.panel.x, g.panel.y, g.panel.w, g.panel.h, 20, T().bg);
  for (int i = 0; i < 4; ++i) gbtn(v, g.tab[i], g_gameKind == i ? kAcc : kBtn, kGameLabel[i]);
  button(v, g.close, 0xFFE5484Du, "Close", 16);
  const float bx = g.board.x, by = g.board.y, cs = g.cell;
  const std::string fl = friendLabel();
  const bool mpOn = g_mp.active && g_mp.game == g_gameKind;
  auto statusLines = [&](const std::string &s1, const std::string &s2) {
    dText(v, g.c[0].x, g.c[0].y + 16, 17, 0xFFFFFFFFu, s1);
    dText(v, g.c[0].x, g.c[0].y + 40, 13, T().hint, s2);
  };
  auto friendButtons = [&]() {
    gbtn(v, g.c[5], kBtn, fl);
    gbtn(v, g.c[6], T().green, "Challenge");
    gbtn(v, g.c[7], g_mmGame.load() == g_gameKind ? 0xFFE5484Du : 0xFFF59E0Bu, g_mmGame.load() == g_gameKind ? "Searching... (cancel)" : "Find random player");
  };
  if (g_gameKind == 0) {
    const ChessGame &c = g_chess;
    dRect(v, bx - 5, by - 5, cs * 8 + 10, cs * 8 + 10, 10, P.border);
    int kingSq = -1;
    if (csInCheck(c.pos, c.pos.w)) for (int i = 0; i < 64; ++i) if (c.pos.b[i] == (c.pos.w ? 6 : -6)) kingSq = i;
    for (int dr = 0; dr < 8; ++dr)
      for (int dc = 0; dc < 8; ++dc) {
        const int r = c.humanWhite ? dr : 7 - dr, cc = c.humanWhite ? dc : 7 - dc, sq = r * 8 + cc;
        const bool lightSq = ((r + cc) % 2 == 0);
        uint32_t col = lightSq ? 0xFFF1E4D3u : 0xFF9C7BB5u;
        if (sq == c.lastF || sq == c.lastT) col = lightSq ? 0xFFF6E88Au : 0xFFD9C45Au;
        if (sq == kingSq) col = 0xFFE5707Au;
        if (sq == c.sel) col = 0xFF7FD9B5u;
        const float sx0 = bx + static_cast<float>(dc) * cs, sy0 = by + static_cast<float>(dr) * cs;
        dRect(v, sx0, sy0, cs, cs, 0, col);
        // coordinates on the edge of the board
        if (dc == 0) dText(v, sx0 + 3, sy0 + cs * 0.24f, std::max(10.0f, cs * 0.22f), lightSq ? 0xFF9C7BB5u : 0xFFF1E4D3u, std::string(1, static_cast<char>('8' - r)));
        if (dr == 7) dText(v, sx0 + cs - 4, sy0 + cs - 4, std::max(10.0f, cs * 0.22f), lightSq ? 0xFF9C7BB5u : 0xFFF1E4D3u, std::string(1, static_cast<char>('a' + cc)), -1.0f);
        const float pxc = sx0 + cs * 0.5f, pyc = sy0 + cs * 0.5f;
        for (const auto &m : c.targets)
          if (m.t == sq && !c.pos.b[sq]) dCircle(v, pxc, pyc, cs * 0.13f, 0xAA3DBE7Au);
        const int pv = c.pos.b[sq];
        if (pv) drawPiece(v, pxc, pyc - cs * 0.03f, cs * 1.1f, std::abs(pv), pv > 0);
        for (const auto &m : c.targets)
          if (m.t == sq && pv) { // capture ring
            dRect(v, sx0, sy0, cs, cs * 0.09f, 0, 0xCCE5484Du);
            dRect(v, sx0, sy0 + cs * 0.91f, cs, cs * 0.09f, 0, 0xCCE5484Du);
            dRect(v, sx0, sy0, cs * 0.09f, cs, 0, 0xCCE5484Du);
            dRect(v, sx0 + cs * 0.91f, sy0, cs * 0.09f, cs, 0, 0xCCE5484Du);
          }
      }
    static const char *lv[4] = {"Easy", "Medium", "Hard", "Expert"};
    statusLines(c.status, c.mp ? "With " + g_mp.fname + "  You: " + (c.humanWhite ? "White" : "Black")
                               : std::string("Level: ") + lv[c.level] + "  You: " + (c.humanWhite ? "White" : "Black"));
    gbtn(v, g.c[1], kAcc, mpOn ? "Play phone" : "New game");
    if (!c.mp) {
      gbtn(v, g.c[2], kBtn, std::string("Level: ") + lv[c.level]);
      gbtn(v, g.c[3], kBtn, c.humanWhite ? "Play Black" : "Play White");
      gbtn(v, g.c[4], kBtn, "Undo");
    }
    friendButtons();
  } else if (g_gameKind == 1) {
    dRect(v, bx, by, g.board.w, g.board.h, 14, 0xFFA38C9Cu);
    const float tcs = g.board.w / 4.0f;
    for (int i = 0; i < 16; ++i) {
      const float tx = bx + static_cast<float>(i % 4) * tcs + 4, ty = by + static_cast<float>(i / 4) * tcs + 4;
      const int val = g_2048.g[i];
      uint32_t col = 0xFFCDB8C4u;
      if (val) {
        static const uint32_t pal[12] = {0xFFFFF0F5u, 0xFFFFD9E6u, 0xFFFFC2D6u, 0xFFFFA8C5u, 0xFFFF8FB8u, 0xFFF47FB0u,
                                         0xFFD59BEBu, 0xFFB69CF0u, 0xFF8FB4F5u, 0xFF7FD0E8u, 0xFF7FD9B5u, 0xFFF6E27Au};
        int lg = 0;
        for (int t = val; t > 1; t >>= 1) ++lg;
        col = pal[std::clamp(lg - 1, 0, 11)];
      }
      dRect(v, tx, ty, tcs - 8, tcs - 8, 10, col);
      if (val) dText(v, tx + (tcs - 8) / 2, ty + (tcs - 8) / 2 + tcs * 0.13f, val >= 1024 ? tcs * 0.28f : tcs * 0.36f, 0xFF3A2A4Eu, std::to_string(val), -2.0f);
    }
    if (g_2048.over) {
      dRect(v, bx, by + g.board.h / 2 - 30, g.board.w, 60, 12, 0xCC3A2A4Eu);
      dText(v, bx + g.board.w / 2, by + g.board.h / 2 + 10, 28, 0xFFFFFFFFu, "Game over!", -2.0f);
    }
    statusLines("Score " + std::to_string(g_2048.score), "Best " + std::to_string(g_2048.best) + "  (swipe or buttons)");
    gbtn(v, g.c[1], kAcc, "Up");
    gbtn(v, g.c[2], kBtn, "Left");
    gbtn(v, g.c[3], kBtn, "Right");
    gbtn(v, g.c[4], kAcc, "Down");
    gbtn(v, g.c[5], T().green, "New game");
  } else if (g_gameKind == 2) {
    const float cw = g.board.w / 3.0f;
    dRect(v, bx, by, g.board.w, g.board.h, 14, T().row);
    for (int i = 0; i < 9; ++i) {
      const float tx = bx + static_cast<float>(i % 3) * cw + 4, ty = by + static_cast<float>(i / 3) * cw + 4;
      dRect(v, tx, ty, cw - 8, cw - 8, 12, 0xFF54488Cu);
      if (g_ttt.c[i]) dText(v, tx + (cw - 8) / 2, ty + (cw - 8) * 0.72f, cw * 0.62f, g_ttt.c[i] == 1 ? 0xFFFF8FB8u : 0xFF7FD0E8u, g_ttt.c[i] == 1 ? "X" : "O", -2.0f);
    }
    static const char *lv[3] = {"Easy", "Medium", "Hard"};
    statusLines(g_ttt.status, g_ttt.mp ? "With " + g_mp.fname + "  You: " + (g_ttt.human == 1 ? "X (first)" : "O")
                                       : std::string("Level: ") + lv[std::min(g_ttt.level, 2)] + "  You: " + (g_ttt.human == 1 ? "X" : "O"));
    gbtn(v, g.c[1], kAcc, mpOn ? "Play phone" : "New game");
    if (!g_ttt.mp) {
      gbtn(v, g.c[2], kBtn, std::string("Level: ") + lv[std::min(g_ttt.level, 2)]);
      gbtn(v, g.c[3], kBtn, g_ttt.human == 1 ? "Play O" : "Play X");
    }
    friendButtons();
  } else {
    const float cw = g.board.w / 7.0f, ch = g.board.h / 6.0f * 0.86f;
    dRect(v, bx, by, g.board.w, ch * 6 + 8, 14, 0xFF3B5FD0u);
    for (int i = 0; i < 42; ++i) {
      const float cx = bx + static_cast<float>(i % 7) * cw + cw / 2, cy = by + 4 + static_cast<float>(i / 7) * ch + ch / 2;
      dCircle(v, cx, cy, std::min(cw, ch) * 0.42f, g_c4.c[i] == 1 ? 0xFFE5484Du : g_c4.c[i] == 2 ? 0xFFF6E27Au : 0xFF1B2A63u);
    }
    static const char *lv[4] = {"Easy", "Medium", "Hard", "Expert"};
    statusLines(g_c4.status, g_c4.mp ? "With " + g_mp.fname + "  You: " + (g_c4.human == 1 ? "Red (first)" : "Yellow")
                                     : std::string("Level: ") + lv[g_c4.level] + "  You: " + (g_c4.human == 1 ? "Red" : "Yellow") + "  (tap a column)");
    gbtn(v, g.c[1], kAcc, mpOn ? "Play phone" : "New game");
    if (!g_c4.mp) {
      gbtn(v, g.c[2], kBtn, std::string("Level: ") + lv[g_c4.level]);
      gbtn(v, g.c[3], kBtn, g_c4.human == 1 ? "Play Yellow" : "Play Red");
    }
    friendButtons();
  }
}

// ---------------------------------------------------------------- chat panel drawing
struct Lay { Rect panel, close, tab[3], list, input, send, btn[4]; int nbtn = 3; };
Lay layout(float W, float H, int nbtn) {
  Lay l;
  l.nbtn = nbtn;
  const float sc = g_panelSize == 0 ? 0.85f : g_panelSize == 2 ? 1.2f : 1.0f;
  const float pw = std::min(W - 16.0f, 460.0f * sc), ph = std::min(H - 16.0f, 440.0f * sc);
  const float px = g_panelSide == 1 ? (W - pw) / 2 : g_panelSide == 2 ? W - pw - 8 : 8.0f;
  l.panel = {px, std::max(8.0f, H * 0.05f), pw, ph};
  l.close = {l.panel.x + pw - 78, l.panel.y + 8, 70, 30};
  const float tw = (pw - 16 - 12) / 3.0f;
  for (int i = 0; i < 3; ++i) l.tab[i] = {l.panel.x + 8 + static_cast<float>(i) * (tw + 6), l.panel.y + 44, tw, 30};
  l.list = {l.panel.x + 8, l.panel.y + 80, pw - 16, ph - 80 - 100};
  const float bw = (pw - 16 - 8.0f * static_cast<float>(nbtn - 1)) / static_cast<float>(nbtn);
  for (int i = 0; i < 4; ++i) l.btn[i] = {l.panel.x + 8 + static_cast<float>(i) * (bw + 8), l.panel.y + ph - 94, bw, 36};
  l.input = {l.panel.x + 8, l.panel.y + ph - 48, pw - 16 - 78, 40};
  l.send = {l.panel.x + pw - 8 - 70, l.panel.y + ph - 48, 70, 40};
  return l;
}
int btnCount() { return g_chan.empty() ? 3 : 4; }

struct Row { std::string msgId; int type = 0; std::string text; Rect r; Msg m; };
std::vector<Row> buildRows(const Lay &l, const std::vector<Msg> &msgs) {
  const size_t per = std::max<size_t>(10, static_cast<size_t>(l.list.w / 8.3f));
  std::vector<Row> rev; // newest first
  float used = 0;
  for (size_t mi = msgs.size(); mi-- > 0;) {
    const Msg &m = msgs[mi];
    std::vector<std::string> lines;
    for (size_t p = 0; p < m.text.size();) {
      size_t n = std::min(per, m.text.size() - p);
      while (n < m.text.size() - p && n > 1 && (static_cast<unsigned char>(m.text[p + n]) & 0xC0) == 0x80) --n;
      lines.push_back((p ? "  " : "") + m.text.substr(p, n));
      p += n;
    }
    float blockH = 0;
    if (m.kind == 1) blockH = 104;
    else if (m.kind >= 2) blockH = 36;
    if (used + blockH + 21.0f * static_cast<float>(lines.size()) > l.list.h) break;
    if (blockH > 0) {
      Row b; b.msgId = m.id; b.type = 1; b.m = m;
      rev.push_back(b);
      used += blockH + 4;
    }
    for (size_t li = lines.size(); li-- > 0;) {
      Row t; t.msgId = m.id; t.type = 0; t.text = lines[li];
      t.m.text = m.text;
      rev.push_back(t);
      used += 21;
    }
  }
  std::reverse(rev.begin(), rev.end());
  float y = l.list.y + l.list.h - used;
  for (Row &r : rev) {
    r.r.x = l.list.x + 4;
    if (r.type == 1) {
      r.r.y = y + 2;
      if (r.m.kind == 1) {
        float tw = 130, th = 96;
        if (r.m.w > 0 && r.m.h > 0) {
          const float sc = std::min(130.0f / static_cast<float>(r.m.w), 96.0f / static_cast<float>(r.m.h));
          tw = static_cast<float>(r.m.w) * sc; th = static_cast<float>(r.m.h) * sc;
        }
        r.r.w = tw; r.r.h = th;
      } else { r.r.w = 220; r.r.h = 32; }
      y += (r.m.kind == 1 ? 104.0f : 36.0f) + 4.0f;
    } else {
      r.r.y = y; r.r.w = l.list.w; r.r.h = 21;
      y += 21;
    }
  }
  return rev;
}

std::string fmtSize(long b) {
  char buf[32];
  if (b > 1024 * 1024) std::snprintf(buf, sizeof buf, "%.1f MB", static_cast<double>(b) / 1048576.0);
  else std::snprintf(buf, sizeof buf, "%ld KB", b / 1024 + 1);
  return buf;
}

Rect friendRow(const Lay &l, size_t i) { return {l.list.x, l.list.y + 28 + static_cast<float>(i) * 40.0f, l.list.w - 44, 36}; }
Rect friendDel(const Lay &l, size_t i) { return {l.list.x + l.list.w - 40, l.list.y + 28 + static_cast<float>(i) * 40.0f, 40, 36}; }

std::string friendLabel() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_friends.empty()) return "Add friends first";
  return "To: " + g_friends[static_cast<size_t>(g_gameFriend) % g_friends.size()].nick;
}

void draw() {
  CmdList v;
  float W, H;
  surface(W, H);
  if (g_enabled.load() && g_open.load()) {
    const Lay l = layout(W, H, btnCount());
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    softShadow(v, l.panel.x, l.panel.y, l.panel.w, l.panel.h, 16);
    dRect(v, l.panel.x - 2, l.panel.y - 2, l.panel.w + 4, l.panel.h + 4, 18, T().border);
    dRect(v, l.panel.x, l.panel.y, l.panel.w, l.panel.h, 16, T().bg);
    const std::string tp = topic();
    std::vector<Msg> msgs;
    std::vector<Friend> friends;
    std::map<std::string, int> unread;
    std::string err, view, chan, myId;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      msgs = chanVec(); friends = g_friends; unread = g_dmUnread; err = g_err; view = g_viewId; chan = g_chan; myId = g_myId;
    }
    const int tab = g_tab.load();
    std::string title = tp.empty() ? "Friends Chat" : "Room: " + g_room;
    if (!chan.empty()) for (const Friend &f : friends) if (f.id == chan) title = "Chat with " + f.nick;
    if (tab == 1) title = "Friends";
    dText(v, l.panel.x + 12, l.panel.y + 30, 19, 0xFFFFFFFFu, title);
    button(v, l.close, 0xFFE5484Du, "Close", 14);
    int totalUnread = 0;
    for (const auto &u : unread) totalUnread += u.second;
    button(v, l.tab[0], tab == 0 ? T().accent : T().btn, chan.empty() ? "Room" : "Chat", 14);
    button(v, l.tab[1], tab == 1 ? T().accent : T().btn, totalUnread ? "Friends (" + std::to_string(totalUnread) + ")" : "Friends", 14);
    button(v, l.tab[2], T().green, "Games", 14);

    if (tab == 1) {
      dText(v, l.list.x + 4, l.list.y + 16, 14, T().hint, myId.empty() ? "Set YOUR ID in mod menu > Friends Chat" : "My ID: " + myId);
      for (size_t i = 0; i < friends.size() && l.list.y + 28 + static_cast<float>(i + 1) * 40.0f < l.list.y + l.list.h + 40; ++i) {
        const Rect r = friendRow(l, i);
        const int u = unread.count(friends[i].id) ? unread[friends[i].id] : 0;
        dRect(v, r.x, r.y, r.w, r.h, 12, u ? T().rowHi : T().row);
        dText(v, r.x + 12, r.y + 24, 16, 0xFFFFFFFFu, friends[i].nick + "  (" + friends[i].id + ")" + (u ? "  *" + std::to_string(u) : ""));
        button(v, friendDel(l, i), 0xFF8A3B4Au, "x", 15);
      }
      if (friends.empty()) dText(v, l.list.x + 4, l.list.y + 60, 15, T().hint, "No friends yet. Type their ID below and tap Add.");
    } else {
      const Msg *viewMsg = nullptr;
      if (!view.empty()) for (const Msg &m : msgs) if (m.id == view && !m.imgId.empty()) viewMsg = &m;
      if (tp.empty() && chan.empty()) { msgs.clear(); Msg m; m.id = "help"; m.text = "Open mod menu > Friends Chat: set a Room code (4+ letters/numbers) and your ID. Tell friends the same room code!"; msgs.push_back(m); }
      if (viewMsg) {
        DrawCmd c;
        c.type = DrawType::Image;
        const float sc = std::min(l.list.w / static_cast<float>(viewMsg->w), l.list.h / static_cast<float>(viewMsg->h));
        c.w = static_cast<float>(viewMsg->w) * sc; c.h = static_cast<float>(viewMsg->h) * sc;
        c.x = l.list.x + (l.list.w - c.w) / 2; c.y = l.list.y + (l.list.h - c.h) / 2;
        c.color = 0xFFFFFFFFu; c.imageId = viewMsg->imgId;
        v.push_back(std::move(c));
        dText(v, l.list.x + l.list.w / 2, l.list.y + 14, 13, T().hint, "(tap anywhere to go back)", -2.0f);
      } else {
        for (const Row &r : buildRows(l, msgs)) {
          if (r.type == 0) {
            dText(v, l.list.x + 4, r.r.y + 16, 16, isMine(r.m.text) ? T().mine : T().other, r.text);
            continue;
          }
          const Msg &m = r.m;
          if (m.kind == 1) {
            if (!m.imgId.empty()) {
              DrawCmd c;
              c.type = DrawType::Image;
              c.x = r.r.x; c.y = r.r.y; c.w = r.r.w; c.h = r.r.h; c.color = 0xFFFFFFFFu; c.imageId = m.imgId;
              v.push_back(std::move(c));
            } else {
              dRect(v, r.r.x, r.r.y, r.r.w, r.r.h, 10, T().row);
              dText(v, r.r.x + r.r.w / 2, r.r.y + r.r.h / 2 + 5, 14, T().hint, m.failed ? "Picture expired" : "Loading...", -2.0f);
            }
          } else if (m.kind == 2) {
            const bool playing = g_playing.load() && g_playingId == m.id;
            std::string lab = playing ? "Stop" : "Play voice";
            const long secs = m.size > 44 ? (m.size - 44) / 32000 : 0;
            if (!playing && secs > 0) lab += " " + std::to_string(secs) + "s";
            button(v, r.r, playing ? 0xFFE5484Du : 0xFF22A06Bu, lab, 15);
          } else if (m.kind == 4) {
            button(v, r.r, T().accent, "Join room " + m.url, 15);
          } else if (m.kind == 5) {
            button(v, r.r, T().green, "Accept game", 15);
          } else {
            button(v, r.r, 0xFF3B82F6u, "Open file (" + fmtSize(m.size) + ")", 15);
          }
        }
      }
      button(v, l.btn[0], T().btn, "Photo", 15);
      button(v, l.btn[1], T().btn, "Video", 15);
      button(v, l.btn[2], g_recording.load() ? 0xFFE5484Du : T().btn, g_recording.load() ? "Stop & send" : "Voice", 15);
      if (!chan.empty()) button(v, l.btn[3], T().accent, "Invite", 15);
    }
    if (!err.empty()) dText(v, l.list.x + 4, l.list.y + l.list.h + 14, 13, 0xFFFFD0A0u, err);
    dRect(v, l.input.x, l.input.y, l.input.w, l.input.h, 12, g_typing.load() ? 0xFFFFFFFFu : T().inBg);
    std::string it;
    { std::lock_guard<std::mutex> lock(g_mutex); it = g_input; }
    const size_t keep = static_cast<size_t>(l.input.w / 9.0f);
    if (it.size() > keep) { size_t cut = it.size() - keep; while (cut < it.size() && (static_cast<unsigned char>(it[cut]) & 0xC0) == 0x80) ++cut; it = it.substr(cut); }
    const bool empty = it.empty();
    if (g_typing.load() && std::fmod(t, 1.0) < 0.5) it += "|";
    dText(v, l.input.x + 10, l.input.y + 26, 16, empty && !g_typing.load() ? 0xFF9A8FC0u : 0xFF3A2A4Eu,
          empty && !g_typing.load() ? (tab == 1 ? "Friend's ID..." : "Tap here and type...") : it);
    button(v, l.send, T().accent, tab == 1 ? "Add" : "Send", 16);
  } else if (g_enabled.load() && g_unread.load() > 0 && !g_gameOpen) {
    dRect(v, W / 2 - 90, 10, 180, 30, 15, T().border);
    dText(v, W / 2, 31, 15, 0xFFFFFFFFu, "New chat message (" + std::to_string(g_unread.load()) + ")", -2.0f);
  }
  if (g_enabled.load() && g_gameOpen) {
    drawGames(v, W, H);
    std::string err;
    { std::lock_guard<std::mutex> lock(g_mutex); err = g_err; }
    if (!err.empty()) {
      const GameLay g = gameLayout(W, H);
      dText(v, g.panel.x + 16, g.panel.y + g.panel.h - 10, 14, 0xFFFFD0A0u, err);
    }
  }
  pl::modmenu::submitDrawCommands(kModuleId, v);
}

// ---------------------------------------------------------------- helpers: JNI
JNIEnv *attachEnv(bool &attached) {
  attached = false;
  if (!g_vm) return nullptr;
  JNIEnv *env = nullptr;
  const jint st = g_vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6);
  if (st == JNI_OK) return env;
  if (st == JNI_EDETACHED && LEVI_ATTACH(&env) == JNI_OK) {
    attached = true;
    return env;
  }
  return nullptr;
}

// Open a link in the phone's browser / video player.
void openUrl(const std::string &url) {
  bool at = false;
  JNIEnv *env = attachEnv(at);
  if (!env) return;
  env->PushLocalFrame(32);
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
    jclass uric = env->FindClass("android/net/Uri");
    jmethodID parse = env->GetStaticMethodID(uric, "parse", "(Ljava/lang/String;)Landroid/net/Uri;");
    clr();
    jobject uri = env->CallStaticObjectMethod(uric, parse, env->NewStringUTF(url.c_str()));
    clr();
    jclass ic = env->FindClass("android/content/Intent");
    jmethodID ictor = env->GetMethodID(ic, "<init>", "(Ljava/lang/String;Landroid/net/Uri;)V");
    jmethodID addF = env->GetMethodID(ic, "addFlags", "(I)Landroid/content/Intent;");
    clr();
    if (!uri || !ictor || !addF) break;
    jobject in = env->NewObject(ic, ictor, env->NewStringUTF("android.intent.action.VIEW"), uri);
    clr();
    if (!in) break;
    env->CallObjectMethod(in, addF, 0x10000000);
    clr();
    jclass appc = env->GetObjectClass(app);
    jmethodID sa = env->GetMethodID(appc, "startActivity", "(Landroid/content/Intent;)V");
    clr();
    if (sa) env->CallVoidMethod(app, sa, in);
    clr();
  } while (false);
  env->PopLocalFrame(nullptr);
  if (at) g_vm->DetachCurrentThread();
}

void playFile(const std::string &path, const std::string &id) {
  bool at = false;
  JNIEnv *env = attachEnv(at);
  if (!env) return;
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
    clr();
    jobject mp = ctor ? env->NewObject(mpc, ctor) : nullptr;
    clr();
    if (mp && setDS && prep && start && stop && rel && isPl) {
      env->CallVoidMethod(mp, setDS, env->NewStringUTF(path.c_str()));
      bool ok = !env->ExceptionCheck();
      clr();
      if (ok) { env->CallVoidMethod(mp, prep); ok = !env->ExceptionCheck(); clr(); }
      if (ok) { env->CallVoidMethod(mp, start); ok = !env->ExceptionCheck(); clr(); }
      if (ok) {
        { std::lock_guard<std::mutex> lock(g_mutex); g_playingId = id; }
        g_playing = true;
        draw();
        for (int i = 0; i < 1200 && !g_shuttingDown.load() && !g_playStop.load(); ++i) {
          std::this_thread::sleep_for(std::chrono::milliseconds(100));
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
  g_playing = false;
  g_playStop = false;
  draw();
}

// Record from the mic until stopped (max 25 s). Returns 16 kHz mono PCM.
bool recordPcm(std::vector<int16_t> &pcm) {
  bool at = false;
  JNIEnv *env = attachEnv(at);
  if (!env) return false;
  env->PushLocalFrame(32);
  auto clr = [&]() { if (env->ExceptionCheck()) env->ExceptionClear(); };
  bool recOk = false;
  jclass ar = env->FindClass("android/media/AudioRecord");
  clr();
  if (ar) {
    jmethodID minSz = env->GetStaticMethodID(ar, "getMinBufferSize", "(III)I");
    jmethodID ctor = env->GetMethodID(ar, "<init>", "(IIIII)V");
    clr();
    if (minSz && ctor) {
      jint mb = env->CallStaticIntMethod(ar, minSz, 16000, 16, 2);
      clr();
      if (mb < 3200) mb = 3200;
      jobject rec = env->NewObject(ar, ctor, 1, 16000, 16, 2, mb * 4);
      clr();
      if (rec) {
        jmethodID getState = env->GetMethodID(ar, "getState", "()I");
        jmethodID start = env->GetMethodID(ar, "startRecording", "()V");
        jmethodID stop = env->GetMethodID(ar, "stop", "()V");
        jmethodID rel = env->GetMethodID(ar, "release", "()V");
        jmethodID readM = env->GetMethodID(ar, "read", "([SII)I");
        clr();
        if (getState && start && stop && rel && readM && env->CallIntMethod(rec, getState) == 1) {
          clr();
          env->CallVoidMethod(rec, start);
          clr();
          recOk = true;
          jshortArray arr = env->NewShortArray(1600);
          std::vector<jshort> tmp(1600);
          const auto t0 = std::chrono::steady_clock::now();
          while (!g_shuttingDown.load() && !g_recStop.load()) {
            const jint n = env->CallIntMethod(rec, readM, arr, 0, 1600);
            clr();
            if (n <= 0) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); continue; }
            env->GetShortArrayRegion(arr, 0, n, tmp.data());
            pcm.insert(pcm.end(), tmp.begin(), tmp.begin() + n);
            if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(25)) break;
          }
          env->CallVoidMethod(rec, stop);
          clr();
        }
        if (getState) { if (rel) env->CallVoidMethod(rec, rel); clr(); }
      }
    }
  }
  env->PopLocalFrame(nullptr);
  if (at) g_vm->DetachCurrentThread();
  return recOk;
}

// ---------------------------------------------------------------- network
void setErr(const std::string &e) { std::lock_guard<std::mutex> lock(g_mutex); g_err = e; }
void spawn(std::function<void()> fn) {
  std::lock_guard<std::mutex> wl(g_mutex);
  if (g_shuttingDown.load()) return;
  g_workers.emplace_back(std::move(fn));
}

std::string asciiName() {
  std::string o;
  for (unsigned char c : g_name) o += (c >= 32 && c < 127 && c != ':' && c != '|') ? static_cast<char>(c) : '?';
  return o;
}

Msg *findMsgLocked(const std::string &id) { // g_mutex held
  for (Msg &m : g_msgs) if (m.id == id) return &m;
  for (auto &kv : g_dm) for (Msg &m : kv.second) if (m.id == id) return &m;
  return nullptr;
}

void downloadImage(const std::string &id, const std::string &url) {
  HttpRes r = httpReq(url, "GET", "", 20000, {}, 4u * 1024u * 1024u);
  int w = 0, h = 0, comp = 0;
  unsigned char *raw = nullptr;
  if (r.error.empty() && r.status >= 200 && r.status < 300)
    raw = stbi_load_from_memory(reinterpret_cast<const unsigned char *>(r.body.data()), static_cast<int>(r.body.size()), &w, &h, &comp, 4);
  std::string imgId;
  if (raw) {
    std::vector<unsigned char> px(raw, raw + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    stbi_image_free(raw);
    int n;
    { std::lock_guard<std::mutex> lock(g_mutex); n = ++g_imgCounter; }
    imgId = "levi_chat.img." + std::to_string(n);
    if (!pl::modmenu::registerImage(imgId, px, w, h)) imgId.clear();
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (Msg *m = findMsgLocked(id)) { m->loading = false; m->failed = imgId.empty(); m->imgId = imgId; m->w = w; m->h = h; }
  }
  draw();
}

bool parseMsg(const std::string &line, Msg &m) {
  std::string ev, id, msg;
  if (!jsonStr(line, "event", ev) || ev != "message") return false;
  if (!jsonStr(line, "id", id) || !jsonStr(line, "message", msg)) return false;
  m.id = id;
  m.text = msg;
  const size_t ap = line.find("\"attachment\":{");
  if (ap != std::string::npos) {
    const std::string sub = line.substr(ap);
    jsonStr(sub, "url", m.url);
    jsonStr(sub, "type", m.mime);
    const size_t sp = sub.find("\"size\":");
    if (sp != std::string::npos) m.size = std::atol(sub.c_str() + sp + 7);
    if (m.mime.rfind("image/", 0) == 0) m.kind = 1;
    else if (m.mime.rfind("audio/", 0) == 0) m.kind = 2;
    else m.kind = 3;
    if (m.url.empty()) m.kind = 0;
    if (m.kind == 1) m.loading = true;
  }
  return true;
}

std::vector<std::string> splitBar(const std::string &s, size_t maxParts) {
  std::vector<std::string> out;
  size_t p = 0;
  while (out.size() + 1 < maxParts) {
    const size_t b = s.find('|', p);
    if (b == std::string::npos) break;
    out.push_back(s.substr(p, b - p));
    p = b + 1;
  }
  out.push_back(s.substr(p));
  return out;
}

void sendRaw(const std::string &topicName, const std::string &payload) {
  spawn([topicName, payload]() {
    HttpRes r = httpReq("https://ntfy.sh/" + topicName, "POST", payload, 15000);
    if (!r.error.empty()) setErr("Couldn't send: check internet");
    else if (r.status >= 400) setErr("Couldn't send (error " + std::to_string(r.status) + ")");
    draw();
  });
}

void sendGameMsg(const std::string &toId, const std::string &game, const std::string &cmd, const std::string &arg) {
  if (g_myId.empty()) return;
  sendRaw(inboxTopic(toId), "G|" + g_myId + "|" + safeField(asciiName()) + "|" + game + "|" + cmd + "|" + arg);
}

void challengeFriend() {
  std::string fid, nick;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_myId.empty()) { g_err = "Set YOUR ID in the mod menu first"; return; }
    if (g_friends.empty()) { g_err = "Add a friend first (Friends tab)"; return; }
    const Friend &f = g_friends[static_cast<size_t>(g_gameFriend) % g_friends.size()];
    fid = f.id; nick = f.nick;
    g_err = "Challenge sent to " + nick + ". Waiting for them to accept...";
  }
  const int gi = g_gameKind;
  g_pendingFid = fid;
  g_pendingGame = gi;
  sendGameMsg(fid, kGameKey[gi], "ch", "");
}

void handleGame(const std::string &fid, const std::string &game, const std::string &cmd, const std::string &arg) {
  const int gi = gameIndex(game);
  if (gi < 0 || gi == 1) return;
  if (cmd == "ch" && g_mmGame.load() == gi) { // we are searching for a random match: accept at once
    std::string nick;
    { std::lock_guard<std::mutex> lock(g_mutex); nick = nickOf(fid); g_err = "Matched with " + nick + "!"; }
    g_mmGame = -1;
    { std::lock_guard<std::mutex> lock(g_gameMutex); startMp(fid, nick, gi, false); }
    sendGameMsg(fid, game, "ac", "");
  } else if (cmd == "ch") {
    Msg m;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      m.id = "c" + std::to_string(++g_localCounter);
      m.kind = 5;
      m.url = game;
      m.mime = fid;
      m.text = nickOf(fid) + " challenges you to " + kGameLabel[gi] + "!";
      g_dm[fid].push_back(m);
      g_dmUnread[fid]++;
    }
    ++g_unread;
  } else if (cmd == "ac") {
    if (g_pendingFid == fid && g_pendingGame == gi) {
      std::string nick;
      { std::lock_guard<std::mutex> lock(g_mutex); nick = nickOf(fid); g_err = ""; }
      {
        std::lock_guard<std::mutex> lock(g_gameMutex);
        startMp(fid, nick, gi, true);
      }
      g_pendingFid.clear();
      g_pendingGame = -1;
    }
  } else if (cmd == "mv") {
    mpMove(fid, game, arg);
  }
}

void handleInbox(const Msg &base) {
  const std::string &text = base.text;
  if (text.size() < 3 || text[1] != '|') return;
  const char k = text[0];
  const std::vector<std::string> p = splitBar(text, k == 'G' ? 6 : 4);
  if (p.size() < 4) return;
  const std::string fid = cleanId(p[1]);
  if (fid.empty() || fid == g_myId) return;
  const std::string fname = safeField(p[2]).substr(0, 16);
  if (k == 'M') {
    Msg m = base;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      ensureFriend(fid, fname);
      m.text = nickOf(fid) + ": " + p[3];
      g_dm[fid].push_back(m);
      if (g_dm[fid].size() > 60) g_dm[fid].erase(g_dm[fid].begin());
      if (!(g_open.load() && g_tab.load() == 0 && g_chan == fid)) g_dmUnread[fid]++;
    }
    if (m.kind == 0) logDm(fid, m.text);
    else if (m.kind == 1) spawn([id = m.id, url = m.url]() { downloadImage(id, url); });
    if (!(g_open.load() && g_tab.load() == 0 && g_chan == fid)) ++g_unread;
  } else if (k == 'I') {
    Msg m;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      ensureFriend(fid, fname);
      m.id = base.id;
      m.kind = 4;
      m.url = p[3];
      m.mime = fid;
      m.text = nickOf(fid) + " invites you to a room";
      g_dm[fid].push_back(m);
      g_dmUnread[fid]++;
    }
    ++g_unread;
  } else if (k == 'G' && p.size() >= 6) {
    { std::lock_guard<std::mutex> lock(g_mutex); ensureFriend(fid, fname); }
    handleGame(fid, p[3], p[4], p[5]);
  }
}

void cancelMatchmaking() {
  g_mmGame = -1;
  setErr("Search cancelled");
}
void postSearch() {
  const int gi = g_mmGame.load();
  if (gi < 0 || g_myId.empty()) return;
  sendRaw(std::string("levichatmm") + kGameKey[gi], "Q|" + g_myId + "|" + safeField(asciiName()));
  g_mmPost = std::chrono::steady_clock::now();
}
void startMatchmaking() {
  if (g_myId.empty()) { setErr("Set YOUR ID in the mod menu first"); return; }
  g_mmGame = g_gameKind;
  g_mmStart = std::chrono::steady_clock::now();
  setErr("Searching for a random player... (up to 60 s)");
  postSearch();
}
// While searching: look at the public lobby for another searcher of the same game.
void matchmakingStep() {
  const int gi = g_mmGame.load();
  if (gi < 0) return;
  const auto now = std::chrono::steady_clock::now();
  if (now - g_mmStart > std::chrono::seconds(60)) { g_mmGame = -1; setErr("No one found. Try again in a bit."); draw(); return; }
  if (now - g_mmPost > std::chrono::seconds(12)) postSearch();
  HttpRes r = httpReq(std::string("https://ntfy.sh/levichatmm") + kGameKey[gi] + "/json?poll=1&since=40s", "GET", "", 12000);
  if (!r.error.empty() || r.status >= 400) return;
  size_t p = 0;
  int others = 0;
  bool sameId = false;
  while (p < r.body.size() && g_mmGame.load() == gi) {
    size_t e = r.body.find('\n', p);
    if (e == std::string::npos) e = r.body.size();
    const std::string line = r.body.substr(p, e - p);
    p = e + 1;
    Msg m;
    if (!parseMsg(line, m)) continue;
    const std::vector<std::string> parts = splitBar(m.text, 3);
    if (parts.size() < 3 || parts[0] != "Q") continue;
    const std::string fid = cleanId(parts[1]);
    if (fid.empty()) continue;
    if (fid == g_myId) { sameId = true; continue; }
    ++others;
    if (g_myId < fid) { // the smaller ID starts the game, the other side auto-accepts
      std::string nick = safeField(parts[2]).substr(0, 16);
      { std::lock_guard<std::mutex> lock(g_mutex); ensureFriend(fid, nick); g_err = "Found " + nick + "! Starting..."; }
      g_pendingFid = fid;
      g_pendingGame = gi;
      g_mmGame = -1;
      sendGameMsg(fid, kGameKey[gi], "ch", "");
      draw();
      return;
    }
  }
  if (g_mmGame.load() == gi) {
    if (sameId && others == 0) setErr("Another phone uses the SAME ID as you. Give each phone a different ID (mod menu).");
    else setErr(others ? "Found " + std::to_string(others) + " player(s), connecting..." : "Searching for a random player... (up to 60 s)");
    draw();
  }
}

void pollOnce(const std::string &topicName, bool inbox) {
  std::string since;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    since = inbox ? (g_inboxLast.empty() ? "12h" : g_inboxLast) : (g_lastId.empty() ? "10m" : g_lastId);
  }
  HttpRes r = httpReq("https://ntfy.sh/" + topicName + "/json?poll=1&since=" + urlEncode(since), "GET", "", 15000);
  if (!r.error.empty()) { setErr("No internet / server busy"); return; }
  if (r.status == 429) { setErr("Too many requests, slowing down..."); return; }
  if (r.status >= 400) { setErr("Chat server error " + std::to_string(r.status)); return; }
  size_t p = 0;
  bool got = false;
  while (p < r.body.size()) {
    size_t e = r.body.find('\n', p);
    if (e == std::string::npos) e = r.body.size();
    const std::string line = r.body.substr(p, e - p);
    p = e + 1;
    Msg m;
    if (!parseMsg(line, m)) continue;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      if (inbox) g_inboxLast = m.id; else g_lastId = m.id;
      if (std::find(g_seen.begin(), g_seen.end(), m.id) != g_seen.end()) continue;
      g_seen.push_back(m.id);
      if (g_seen.size() > 300) g_seen.erase(g_seen.begin());
      if (!inbox) {
        g_msgs.push_back(m);
        if (g_msgs.size() > 60) g_msgs.erase(g_msgs.begin());
      }
    }
    got = true;
    if (inbox) { handleInbox(m); continue; }
    if (m.kind == 1) spawn([id = m.id, url = m.url]() { downloadImage(id, url); });
    if (!(g_open.load() && g_tab.load() == 0 && g_chan.empty()) && !isMine(m.text)) ++g_unread;
  }
  if (inbox && got) saveSettings();
  if (got) setErr("");
  draw();
}

void pollLoop() {
  std::string curTopic;
  while (!g_shuttingDown.load()) {
    if (!g_enabled.load()) {
      for (int i = 0; i < 10 && !g_shuttingDown.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(200));
      continue;
    }
    const std::string tp = topic();
    if (!tp.empty()) {
      if (tp != curTopic) {
        curTopic = tp;
        std::lock_guard<std::mutex> lock(g_mutex);
        g_lastId.clear(); g_msgs.clear();
      }
      pollOnce(tp, false);
    }
    if (!g_myId.empty()) pollOnce(inboxTopic(g_myId), true);
    matchmakingStep();
    const int waitMs = g_mmGame.load() >= 0 ? 2000 : g_open.load() ? 2500 : 6000;
    for (int i = 0; i < waitMs / 100 && !g_shuttingDown.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}

// Upload a file (PUT) as an attachment to the current chat (room or friend).
void uploadFile(const std::string &data, const std::string &fname, const std::string &caption) {
  const std::string tp = outTopic();
  if (tp.empty()) { setErr("Set a room code (or pick a friend) first"); draw(); return; }
  if (!g_chan.empty() && g_myId.empty()) { setErr("Set YOUR ID in the mod menu first"); draw(); return; }
  if (data.empty() || data.size() > 14u * 1024u * 1024u) { setErr("File too big (max 14 MB)"); draw(); return; }
  g_sending = true;
  setErr("Sending...");
  draw();
  const std::string head = g_chan.empty() ? asciiName() + ": " + caption : "M|" + g_myId + "|" + safeField(asciiName()) + "|" + caption;
  Headers hd = {{"Filename", fname}, {"Message", head}};
  HttpRes r = httpReq("https://ntfy.sh/" + tp, "PUT", data, 120000, hd);
  if (!r.error.empty()) setErr("Couldn't send: check internet");
  else if (r.status == 413) setErr("File too big for the free server");
  else if (r.status == 429) setErr("Too many uploads, wait a bit");
  else if (r.status >= 400) setErr("Couldn't send (error " + std::to_string(r.status) + ")");
  else {
    setErr("");
    if (!g_chan.empty()) {
      std::lock_guard<std::mutex> lock(g_mutex);
      Msg m; m.id = "l" + std::to_string(++g_localCounter); m.text = g_name + ": " + caption + " (sent)";
      g_dm[g_chan].push_back(m);
    }
  }
  g_sending = false;
  draw();
}

void sendMessage() {
  const int tab = g_tab.load();
  std::string text;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    text = trim(g_input);
    g_input.clear();
  }
  if (text.empty()) { draw(); return; }
  if (tab == 1) { // add friend
    const std::string id = cleanId(text);
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      if (id.size() < 3) g_err = "ID must be 3+ letters/numbers";
      else if (id == g_myId) g_err = "That's your own ID";
      else { ensureFriend(id, id); g_err = "Added " + id; }
    }
    draw();
    return;
  }
  if (g_chan.empty()) {
    const std::string tp = topic();
    if (tp.empty()) { draw(); return; }
    sendRaw(tp, g_name + ": " + text);
  } else {
    if (g_myId.empty()) { setErr("Set YOUR ID in the mod menu first"); draw(); return; }
    sendRaw(inboxTopic(g_chan), "M|" + g_myId + "|" + safeField(asciiName()) + "|" + text);
    const std::string line = g_name + ": " + text;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      Msg m; m.id = "l" + std::to_string(++g_localCounter); m.text = line;
      g_dm[g_chan].push_back(m);
    }
    logDm(g_chan, line);
  }
  draw();
}

void sendInvite() {
  if (g_chan.empty()) return;
  if (g_myId.empty()) { setErr("Set YOUR ID in the mod menu first"); draw(); return; }
  if (topic().empty()) { setErr("Set a Room code first (mod menu)"); draw(); return; }
  sendRaw(inboxTopic(g_chan), "I|" + g_myId + "|" + safeField(asciiName()) + "|" + g_room);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    Msg m; m.id = "l" + std::to_string(++g_localCounter); m.text = g_name + ": invited to room " + g_room;
    g_dm[g_chan].push_back(m);
    g_err = "Invite sent";
  }
  draw();
}

void jpgSink(void *ctx, void *data, int size) {
  static_cast<std::string *>(ctx)->append(static_cast<const char *>(data), static_cast<size_t>(size));
}

bool makeJpeg(const std::vector<unsigned char> &bytes, std::string &jpg) {
  int w = 0, h = 0, c = 0;
  unsigned char *rgba = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &c, 4);
  if (!rgba) return false;
  const int maxEdge = 640;
  int nw = w, nh = h;
  if (std::max(w, h) > maxEdge) {
    const float sc = static_cast<float>(maxEdge) / static_cast<float>(std::max(w, h));
    nw = std::max(1, static_cast<int>(static_cast<float>(w) * sc));
    nh = std::max(1, static_cast<int>(static_cast<float>(h) * sc));
  }
  std::vector<unsigned char> rgb(static_cast<size_t>(nw) * static_cast<size_t>(nh) * 3);
  for (int y = 0; y < nh; ++y) {
    const int y0 = y * h / nh, y1 = std::max(y0 + 1, (y + 1) * h / nh);
    for (int x = 0; x < nw; ++x) {
      const int x0 = x * w / nw, x1 = std::max(x0 + 1, (x + 1) * w / nw);
      unsigned sum[3] = {0, 0, 0}, n = 0;
      for (int yy = y0; yy < y1; ++yy)
        for (int xx = x0; xx < x1; ++xx) {
          const unsigned char *p = rgba + (static_cast<size_t>(yy) * static_cast<size_t>(w) + static_cast<size_t>(xx)) * 4;
          sum[0] += p[0]; sum[1] += p[1]; sum[2] += p[2];
          ++n;
        }
      unsigned char *o = &rgb[(static_cast<size_t>(y) * static_cast<size_t>(nw) + static_cast<size_t>(x)) * 3];
      for (int k = 0; k < 3; ++k) o[k] = static_cast<unsigned char>(sum[k] / n);
    }
  }
  stbi_image_free(rgba);
  return stbi_write_jpg_to_func(jpgSink, &jpg, nw, nh, 3, rgb.data(), 80) && !jpg.empty();
}

std::string safeFileName(const std::string &n, const std::string &fallback) {
  std::string o;
  for (unsigned char c : n) if (std::isalnum(c) || c == '.' || c == '_' || c == '-') o += static_cast<char>(c);
  if (o.size() < 3) o = fallback;
  if (o.size() > 40) o = o.substr(o.size() - 40);
  return o;
}

std::vector<unsigned char> readAll(const std::string &path, size_t maxBytes) {
  std::vector<unsigned char> b;
  std::ifstream f(path, std::ios::binary);
  if (!f) return b;
  b.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  if (b.size() > maxBytes) b.clear();
  return b;
}

void pickPhoto() {
  if (outTopic().empty()) { setErr("Set a room code (or pick a friend) first"); draw(); return; }
  pl::input::openDocument("image/*", [](const pl::input::DocumentResult &r) {
    if (!r.success) return;
    std::vector<unsigned char> bytes = readAll(r.path, 25u * 1024u * 1024u); // deleted after callback
    if (bytes.empty()) { setErr("Couldn't read that photo"); draw(); return; }
    spawn([b = std::move(bytes)]() {
      std::string jpg;
      if (!makeJpeg(b, jpg)) { setErr("Use a PNG or JPG photo"); draw(); return; }
      uploadFile(jpg, "photo.jpg", "[photo]");
    });
  });
}

void pickVideo() {
  if (outTopic().empty()) { setErr("Set a room code (or pick a friend) first"); draw(); return; }
  pl::input::openDocument("video/*", [](const pl::input::DocumentResult &r) {
    if (!r.success) return;
    std::vector<unsigned char> bytes = readAll(r.path, 14u * 1024u * 1024u);
    if (bytes.empty()) { setErr("Video too big (max 14 MB) or unreadable"); draw(); return; }
    const std::string fn = safeFileName(r.displayName, "video.mp4");
    spawn([b = std::move(bytes), fn]() { uploadFile(std::string(b.begin(), b.end()), fn, "[video] " + fn); });
  });
}

void toggleVoice() {
  if (outTopic().empty()) { setErr("Set a room code (or pick a friend) first"); draw(); return; }
  if (g_recording.load()) { g_recStop = true; return; }
  g_recStop = false;
  g_recording = true;
  setErr("Recording... tap 'Stop & send' (max 25 s)");
  draw();
  spawn([]() {
    std::vector<int16_t> pcm;
    const bool ok = recordPcm(pcm);
    g_recording = false;
    if (g_shuttingDown.load()) return;
    if (!ok) { setErr("Mic blocked: allow Microphone for LeviLauncher in phone Settings > Apps"); draw(); return; }
    if (pcm.size() < 8000) { setErr("Too short, nothing sent"); draw(); return; }
    std::string wav;
    const uint32_t dl = static_cast<uint32_t>(pcm.size() * 2);
    auto p32 = [&](uint32_t x) { for (int i = 0; i < 4; ++i) wav.push_back(static_cast<char>((x >> (8 * i)) & 0xFF)); };
    auto p16 = [&](uint16_t x) { wav.push_back(static_cast<char>(x & 0xFF)); wav.push_back(static_cast<char>(x >> 8)); };
    wav += "RIFF"; p32(36 + dl); wav += "WAVEfmt "; p32(16); p16(1); p16(1); p32(16000); p32(32000); p16(2); p16(16);
    wav += "data"; p32(dl);
    for (int16_t x : pcm) p16(static_cast<uint16_t>(x));
    uploadFile(wav, "voice.wav", "[voice message]");
  });
}

void tapMedia(const std::string &id) {
  Msg m;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (Msg *x = findMsgLocked(id)) { m = *x; found = true; }
  }
  if (!found) return;
  if (m.kind == 1) {
    if (!m.imgId.empty()) { std::lock_guard<std::mutex> lock(g_mutex); g_viewId = id; }
    draw();
  } else if (m.kind == 2) {
    if (g_playing.load()) {
      const bool same = g_playingId == id;
      g_playStop = true;
      if (same) return;
      for (int i = 0; i < 30 && g_playing.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    spawn([id, url = m.url]() {
      setErr("Loading voice...");
      draw();
      HttpRes r = httpReq(url, "GET", "", 30000, {}, 2u * 1024u * 1024u);
      if (!r.error.empty() || r.status >= 400 || r.body.empty()) { setErr("Voice expired or no internet"); draw(); return; }
      setErr("");
      const std::string path = g_dataDir + "/play.wav";
      { std::ofstream f(path, std::ios::binary | std::ios::trunc); f.write(r.body.data(), static_cast<std::streamsize>(r.body.size())); }
      playFile(path, id);
    });
  } else if (m.kind == 4) { // join a room from an invite
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_room = trim(m.url);
      g_chan.clear();
      g_err = "Joined room " + g_room;
    }
    g_tab = 0;
    saveSettings();
    draw();
  } else if (m.kind == 5) { // accept a game challenge
    const int gi = gameIndex(m.url);
    if (gi < 0) return;
    std::string nick;
    { std::lock_guard<std::mutex> lock(g_mutex); nick = nickOf(m.mime); }
    {
      std::lock_guard<std::mutex> lock(g_gameMutex);
      startMp(m.mime, nick, gi, false);
    }
    sendGameMsg(m.mime, m.url, "ac", "");
    draw();
  } else {
    spawn([url = m.url]() { openUrl(url); });
  }
}

// ---------------------------------------------------------------- input
void startTyping() { g_typing = true; pl::input::showKeyboard(); draw(); }
void stopTyping() { if (g_typing.exchange(false)) pl::input::hideKeyboard(); draw(); }

struct Touch { bool active = false; int pointer = -1, target = 0; std::string arg; float sx = 0, sy = 0; } g_touch;

void openChannel(const std::string &id) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_chan = id;
    g_dmUnread[id] = 0;
    g_viewId.clear();
    g_err.clear();
    int total = 0;
    for (const auto &u : g_dmUnread) total += u.second;
    if (total == 0) g_unread = 0;
  }
  g_tab = 0;
  draw();
}

bool onTouch(const pl::input::TouchEvent &e) {
  if (g_shuttingDown.load() || !g_enabled.load()) return false;
  if (!g_open.load() && !g_gameOpen) return false;
  float w, h;
  surface(w, h);
  const bool isDown = e.action == 0 || e.action == 5, isUp = e.action == 1 || e.action == 6;
  if (g_touch.active) {
    if (e.pointerId != g_touch.pointer) return false;
    if (e.action == 3) { g_touch.active = false; return true; }
    if (!isUp) return true;
    g_touch.active = false;
    if (g_touch.target == 100) { gameTouch(g_touch.sx, g_touch.sy, e.x, e.y, w, h); return true; }
    const Lay l = layout(w, h, btnCount());
    const int t = g_touch.target;
    const std::string arg = g_touch.arg;
    if (t == 1 && l.close.has(e.x, e.y)) { stopTyping(); g_open = false; draw(); }
    else if (t == 2 && l.input.has(e.x, e.y)) startTyping();
    else if (t == 3 && l.send.has(e.x, e.y)) sendMessage();
    else if (t == 4 && l.btn[0].has(e.x, e.y)) pickPhoto();
    else if (t == 5 && l.btn[1].has(e.x, e.y)) pickVideo();
    else if (t == 6 && l.btn[2].has(e.x, e.y)) toggleVoice();
    else if (t == 7) tapMedia(arg);
    else if (t == 8) { { std::lock_guard<std::mutex> lock(g_mutex); g_viewId.clear(); } draw(); }
    else if (t == 9 && l.tab[0].has(e.x, e.y)) { openChannel(""); }
    else if (t == 10 && l.tab[1].has(e.x, e.y)) { g_tab = 1; { std::lock_guard<std::mutex> lock(g_mutex); g_viewId.clear(); } draw(); }
    else if (t == 11 && l.tab[2].has(e.x, e.y)) { { std::lock_guard<std::mutex> lock(g_gameMutex); g_gameOpen = true; } draw(); }
    else if (t == 12 && l.btn[3].has(e.x, e.y)) sendInvite();
    else if (t == 13) openChannel(arg);
    else if (t == 14) {
      { std::lock_guard<std::mutex> lock(g_mutex);
        g_friends.erase(std::remove_if(g_friends.begin(), g_friends.end(), [&](const Friend &f) { return f.id == arg; }), g_friends.end());
        saveFriends();
        if (g_chan == arg) g_chan.clear(); }
      draw();
    }
    return true;
  }
  if (!isDown) return false;
  // game panel (on top)
  if (g_gameOpen) {
    const GameLay g = gameLayout(w, h);
    if (g.panel.has(e.x, e.y)) { g_touch = {true, e.pointerId, 100, "", e.x, e.y}; return true; }
  }
  if (!g_open.load()) return false;
  const Lay l = layout(w, h, btnCount());
  if (!l.panel.has(e.x, e.y)) return false;
  int t = 0;
  std::string arg;
  bool viewing;
  { std::lock_guard<std::mutex> lock(g_mutex); viewing = !g_viewId.empty(); }
  const int tab = g_tab.load();
  if (l.close.has(e.x, e.y)) t = 1;
  else if (l.input.has(e.x, e.y)) t = 2;
  else if (l.send.has(e.x, e.y)) t = 3;
  else if (l.tab[0].has(e.x, e.y)) t = 9;
  else if (l.tab[1].has(e.x, e.y)) t = 10;
  else if (l.tab[2].has(e.x, e.y)) t = 11;
  else if (tab == 1) {
    std::vector<Friend> fr;
    { std::lock_guard<std::mutex> lock(g_mutex); fr = g_friends; }
    for (size_t i = 0; i < fr.size(); ++i) {
      if (friendDel(l, i).has(e.x, e.y)) { t = 14; arg = fr[i].id; }
      else if (friendRow(l, i).has(e.x, e.y)) { t = 13; arg = fr[i].id; }
    }
  } else if (l.btn[0].has(e.x, e.y)) t = 4;
  else if (l.btn[1].has(e.x, e.y)) t = 5;
  else if (l.btn[2].has(e.x, e.y)) t = 6;
  else if (l.nbtn == 4 && l.btn[3].has(e.x, e.y)) t = 12;
  else if (viewing && l.list.has(e.x, e.y)) t = 8;
  else if (l.list.has(e.x, e.y)) {
    std::vector<Msg> msgs;
    { std::lock_guard<std::mutex> lock(g_mutex); msgs = chanVec(); }
    for (const Row &r : buildRows(l, msgs))
      if (r.type == 1 && r.r.has(e.x, e.y)) { t = 7; arg = r.msgId; }
  }
  g_touch = {true, e.pointerId, t, arg, e.x, e.y};
  return true;
}

bool onText(const pl::input::TextInputEvent &e) {
  if (g_shuttingDown.load() || !g_typing.load() || !g_enabled.load()) return false;
  bool send = false;
  std::string clean;
  for (char c : e.text) { if (c == '\n' || c == '\r') send = true; else if (static_cast<unsigned char>(c) >= 32) clean.push_back(c); }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_input.size() + clean.size() <= 300) g_input += clean;
  }
  if (send) sendMessage(); else draw();
  return true;
}
bool onKey(const pl::input::KeyEvent &e) {
  if (g_shuttingDown.load() || !g_typing.load() || !g_enabled.load()) return false;
  if (e.keyCode == 67) {
    if (e.isKeyDown) {
      {
        std::lock_guard<std::mutex> lock(g_mutex);
        size_t n = g_input.size();
        if (n) {
          --n;
          while (n > 0 && (static_cast<unsigned char>(g_input[n]) & 0xC0) == 0x80) --n;
          g_input.erase(n);
        }
      }
      draw();
    }
    return true;
  }
  if (e.keyCode == 66 || e.keyCode == 160) { if (e.isKeyDown) sendMessage(); return true; }
  if (e.keyCode == 4) { if (e.isKeyDown) stopTyping(); return true; }
  return false;
}

void onToggle(std::string_view moduleId, bool enabled) {
  if (moduleId != kModuleId) return;
  g_enabled = enabled;
  if (!enabled) { g_open = false; g_gameOpen = false; stopTyping(); g_recStop = true; g_playStop = true; }
  draw();
}
void onConfigChanged(std::string_view moduleId, std::string_view key, std::string_view value) {
  if (moduleId != kModuleId) return;
  if (key == "name") {
    std::string n = trim(std::string(value));
    for (char &c : n) if (c == ':' || c == '|') c = ' ';
    { std::lock_guard<std::mutex> lock(g_mutex); g_name = n.empty() ? "Player" : n.substr(0, 16); }
    saveSettings();
  } else if (key == "room") {
    { std::lock_guard<std::mutex> lock(g_mutex); g_room = trim(std::string(value)); }
    saveSettings();
    draw();
  } else if (key == "myid") {
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      const std::string id = cleanId(std::string(value));
      if (id != g_myId) { g_myId = id; g_inboxLast.clear(); }
    }
    saveSettings();
  } else if (key == "theme" || key == "opacity" || key == "psize" || key == "pside" || key == "accent") {
    const std::string val(value);
    if (key == "theme") g_theme = std::clamp(std::atoi(val.c_str()), 0, 4);
    else if (key == "opacity") g_opacity = std::clamp(std::atoi(val.c_str()), 30, 100);
    else if (key == "psize") g_panelSize = std::clamp(std::atoi(val.c_str()), 0, 2);
    else if (key == "pside") g_panelSide = std::clamp(std::atoi(val.c_str()), 0, 2);
    else g_customHex = trim(val);
    saveSettings();
    draw();
  } else if (key == "openPanel") {
    g_open = true; g_unread = 0; draw();
  }
}

const char *kIconSvg =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 128 128'>"
    "<defs><linearGradient id='g' x1='0' y1='0' x2='1' y2='1'><stop offset='0' stop-color='#38bdf8'/><stop offset='1' stop-color='#8b5cf6'/></linearGradient></defs>"
    "<rect width='128' height='128' rx='28' fill='url(#g)'/>"
    "<path d='M24 32 h62 a10 10 0 0 1 10 10 v28 a10 10 0 0 1 -10 10 h-34 l-18 16 v-16 h-10 a10 10 0 0 1 -10 -10 v-28 a10 10 0 0 1 10 -10z' fill='#fff'/>"
    "<circle cx='42' cy='56' r='5' fill='#8b5cf6'/><circle cx='60' cy='56' r='5' fill='#8b5cf6'/><circle cx='78' cy='56' r='5' fill='#8b5cf6'/>"
    "<path d='M92 82 h18 a8 8 0 0 1 8 8 v12 a8 8 0 0 1 -8 8 h-4 v10 l-12 -10 h-2 a8 8 0 0 1 -8 -8 v-12 a8 8 0 0 1 8 -8z' fill='#fde68a'/></svg>";

} // namespace

class ChatRoomMod {
public:
  bool load(pl::mod::ModContext &context) {
    g_vm = context.javaVm();
    g_shuttingDown = false;
    try { std::filesystem::create_directories(context.dataDir()); } catch (...) {}
    g_dataDir = context.dataDir().string();
    loadSettings();
    loadFriends();
    using pl::modmenu::ConfigType;
    const bool ok =
        pl::modmenu::ModuleBuilder(kModuleId, "Friends Chat")
            .description("Text chat with friends in any world. Everyone types the SAME room code. Then tap the Chat icon.")
            .defaultEnabled(false)
            .hideInHudEditor(true)
            .onToggle(onToggle)
            .config("name", "Your name", ConfigType::Text, g_name)
            .config("room", "Room code (same for all friends, 4+ letters/numbers)", ConfigType::Text, g_room)
            .config("myid", "Your ID for friends and private chat (e.g. mimi_77)", ConfigType::Text, g_myId)
            .config("theme", "Look: colour theme", ConfigType::Radio, std::to_string(g_theme),
                    "Violet Night,Candy Pink,Ocean,Forest,Midnight")
            .config("openPanel", "Open chat", ConfigType::Button, "true")
            .onConfigChanged(onConfigChanged)
            .registerModule();
    (void)pl::modmenu::ButtonBuilder(kButtonId, "Friends Chat")
        .moduleId(kModuleId)
        .label("Chat")
        .behavior(pl::modmenu::ButtonBehavior::Click)
        .svgIcon(kIconSvg, true)
        .onEvent([](std::string_view, pl::modmenu::ButtonEvent ev, float) {
          if (ev == pl::modmenu::ButtonEvent::Click) {
            g_open = !g_open.load();
            if (g_open.load()) g_unread = 0; else stopTyping();
            draw();
          }
        })
        .registerButton();
    pl::input::registerTouchCallback(onTouch);
    pl::input::registerKeyCallback(onKey);
    pl::input::registerTextInputCallback(onText);
    g_poller = std::thread(pollLoop);
    return ok;
  }
  bool enable(pl::mod::ModContext &) { return true; }
  bool disable(pl::mod::ModContext &) {
    g_enabled = false;
    pl::modmenu::submitDrawCommands(kModuleId, {});
    return true;
  }
  bool unload(pl::mod::ModContext &) {
    g_shuttingDown = true;
    g_enabled = false;
    stopTyping();
    g_recStop = true;
    g_playStop = true;
    pl::modmenu::unregisterButton(kButtonId);
    if (g_poller.joinable()) g_poller.join();
    std::vector<std::thread> w;
    { std::lock_guard<std::mutex> lock(g_mutex); w.swap(g_workers); }
    for (auto &t : w) if (t.joinable()) t.join();
    pl::modmenu::submitDrawCommands(kModuleId, {});
    pl::modmenu::unregisterModule(kModuleId);
    return true;
  }
};

namespace {
ChatRoomMod g_mod;
}
#ifdef LEVI_SUITE
bool suite_chatroom_load(pl::mod::ModContext &c) { return g_mod.load(c); }
bool suite_chatroom_enable(pl::mod::ModContext &c) { return g_mod.enable(c); }
bool suite_chatroom_disable(pl::mod::ModContext &c) { return g_mod.disable(c); }
bool suite_chatroom_unload(pl::mod::ModContext &c) { return g_mod.unload(c); }
#else
PL_REGISTER_MOD(ChatRoomMod, g_mod)
#endif
