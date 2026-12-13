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
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <pl/Mod.hpp>
#include <pl/Input.hpp>
#include <pl/ModMenu.hpp>
#include <pl/ModMenuConfig.hpp>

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
std::vector<std::string> g_msgs;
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
void saveSettings() {
  if (g_dataDir.empty()) return;
  std::ofstream f(g_dataDir + "/settings.txt", std::ios::trunc);
  std::lock_guard<std::mutex> lock(g_mutex);
  f << "name=" << g_name << "\nroom=" << g_room << "\n";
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

HttpRes httpReq(const std::string &url, const std::string &method, const std::string &body, int readMs) {
  HttpRes res;
  if (!g_vm) { res.error = "Java not ready"; return res; }
  JNIEnv *env = nullptr;
  bool attached = false;
  const jint st = g_vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6);
  if (st == JNI_EDETACHED) {
    if (g_vm->AttachCurrentThread(reinterpret_cast<void **>(&env), nullptr) != JNI_OK) { res.error = "attach failed"; return res; }
    attached = true;
  } else if (st != JNI_OK || !env) {
    res.error = "env failed";
    return res;
  }
  env->PushLocalFrame(64);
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
    if (method == "POST") {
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
        if (res.body.size() > 1024u * 1024u) break;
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

// ---------------------------------------------------------------- drawing
void dRect(CmdList &v, float x, float y, float w, float h, float rad, uint32_t col) {
  DrawCmd c;
  c.type = DrawType::RectFilled;
  c.x = x; c.y = y; c.w = w; c.h = h; c.x3 = rad; c.color = col;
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
void button(CmdList &v, const Rect &r, uint32_t bg, const std::string &label, float size = 15) {
  dRect(v, r.x, r.y, r.w, r.h, std::min(r.h / 2, 14.0f), bg);
  dText(v, r.x + r.w / 2, r.y + r.h / 2 + size * 0.35f, size, 0xFFFFFFFFu, label, -2.0f);
}
struct Lay { Rect panel, close, list, input, send; };
Lay layout(float W, float H) {
  Lay l;
  const float pw = std::min(W - 16.0f, 440.0f), ph = std::min(H - 16.0f, 380.0f);
  l.panel = {8, std::max(8.0f, H * 0.1f), pw, ph};
  l.close = {l.panel.x + pw - 78, l.panel.y + 8, 70, 30};
  l.list = {l.panel.x + 8, l.panel.y + 46, pw - 16, ph - 46 - 56};
  l.input = {l.panel.x + 8, l.panel.y + ph - 48, pw - 16 - 78, 40};
  l.send = {l.panel.x + pw - 8 - 70, l.panel.y + ph - 48, 70, 40};
  return l;
}
void surface(float &w, float &h) {
  auto sz = pl::modmenu::getHudSurfaceSize();
  w = sz.width < 200.0f ? 1280.0f : sz.width;
  h = sz.height < 200.0f ? 720.0f : sz.height;
}

void draw() {
  CmdList v;
  float W, H;
  surface(W, H);
  if (g_enabled.load() && g_open.load()) {
    const Lay l = layout(W, H);
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    dRect(v, l.panel.x - 2, l.panel.y - 2, l.panel.w + 4, l.panel.h + 4, 18, 0xCC6D5BD0u);
    dRect(v, l.panel.x, l.panel.y, l.panel.w, l.panel.h, 16, 0xD8201A33u);
    const std::string tp = topic();
    dText(v, l.panel.x + 12, l.panel.y + 30, 19, 0xFFFFFFFFu, tp.empty() ? "Friends Chat - set a room code" : "Room: " + g_room);
    button(v, l.close, 0xFFE5484Du, "Close", 14);
    std::vector<std::string> msgs;
    std::string err;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      msgs = g_msgs; err = g_err;
    }
    if (tp.empty()) msgs = {"Open the mod menu > Friends Chat and type a Room code (4+ letters/numbers). Tell your friends the same code!"};
    const size_t per = std::max<size_t>(10, static_cast<size_t>(l.list.w / 8.3f));
    std::vector<std::string> lines;
    for (size_t i = msgs.size() > 30 ? msgs.size() - 30 : 0; i < msgs.size(); ++i) {
      const std::string &m = msgs[i];
      for (size_t p = 0; p < m.size();) {
        size_t n = std::min(per, m.size() - p);
        while (n < m.size() - p && n > 1 && (static_cast<unsigned char>(m[p + n]) & 0xC0) == 0x80) --n;
        lines.push_back((p ? "  " : "") + m.substr(p, n));
        p += n;
      }
    }
    const size_t maxLines = static_cast<size_t>(l.list.h / 21.0f);
    const size_t start = lines.size() > maxLines ? lines.size() - maxLines : 0;
    float y = l.list.y + 16;
    for (size_t i = start; i < lines.size(); ++i, y += 21) {
      const bool mine = lines[i].rfind(g_name + ":", 0) == 0;
      dText(v, l.list.x + 4, y, 16, mine ? 0xFFB7E4FFu : 0xFFFFE0F0u, lines[i]);
    }
    if (!err.empty()) dText(v, l.list.x + 4, l.list.y + l.list.h - 2, 13, 0xFFFFB4B4u, err);
    dRect(v, l.input.x, l.input.y, l.input.w, l.input.h, 12, g_typing.load() ? 0xFFFFFFFFu : 0xFFEDE7FAu);
    std::string it;
    { std::lock_guard<std::mutex> lock(g_mutex); it = g_input; }
    const size_t keep = static_cast<size_t>(l.input.w / 9.0f);
    if (it.size() > keep) { size_t cut = it.size() - keep; while (cut < it.size() && (static_cast<unsigned char>(it[cut]) & 0xC0) == 0x80) ++cut; it = it.substr(cut); }
    const bool empty = it.empty();
    if (g_typing.load() && std::fmod(t, 1.0) < 0.5) it += "|";
    dText(v, l.input.x + 10, l.input.y + 26, 16, empty && !g_typing.load() ? 0xFF9A8FC0u : 0xFF3A2A4Eu,
          empty && !g_typing.load() ? "Tap here and type..." : it);
    button(v, l.send, 0xFFEC4899u, "Send", 16);
  } else if (g_enabled.load() && g_unread.load() > 0) {
    dRect(v, W / 2 - 90, 10, 180, 30, 15, 0xE06D5BD0u);
    dText(v, W / 2, 31, 15, 0xFFFFFFFFu, "New chat message (" + std::to_string(g_unread.load()) + ")", -2.0f);
  }
  pl::modmenu::submitDrawCommands(kModuleId, v);
}

// ---------------------------------------------------------------- network
void addMsg(const std::string &m) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_msgs.push_back(m);
  if (g_msgs.size() > 80) g_msgs.erase(g_msgs.begin());
}
void setErr(const std::string &e) { std::lock_guard<std::mutex> lock(g_mutex); g_err = e; }

void pollLoop() {
  std::string curTopic;
  while (!g_shuttingDown.load()) {
    const std::string tp = g_enabled.load() ? topic() : std::string();
    if (tp.empty()) {
      curTopic.clear();
      for (int i = 0; i < 10 && !g_shuttingDown.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(200));
      continue;
    }
    if (tp != curTopic) {
      curTopic = tp;
      std::lock_guard<std::mutex> lock(g_mutex);
      g_lastId.clear(); g_msgs.clear(); g_seen.clear();
    }
    std::string since;
    { std::lock_guard<std::mutex> lock(g_mutex); since = g_lastId.empty() ? "10m" : g_lastId; }
    HttpRes r = httpReq("https://ntfy.sh/" + curTopic + "/json?poll=1&since=" + urlEncode(since), "GET", "", 15000);
    if (!r.error.empty()) setErr("No internet / server busy");
    else if (r.status == 429) setErr("Too many requests, slowing down...");
    else if (r.status >= 400) setErr("Chat server error " + std::to_string(r.status));
    else {
      setErr("");
      bool got = false;
      size_t p = 0;
      while (p < r.body.size()) {
        size_t e = r.body.find('\n', p);
        if (e == std::string::npos) e = r.body.size();
        const std::string line = r.body.substr(p, e - p);
        p = e + 1;
        std::string ev, id, msg;
        if (!jsonStr(line, "event", ev) || ev != "message") continue;
        if (!jsonStr(line, "id", id) || !jsonStr(line, "message", msg)) continue;
        {
          std::lock_guard<std::mutex> lock(g_mutex);
          g_lastId = id;
          if (std::find(g_seen.begin(), g_seen.end(), id) != g_seen.end()) continue;
          g_seen.push_back(id);
          if (g_seen.size() > 200) g_seen.erase(g_seen.begin());
        }
        addMsg(msg);
        if (!g_open.load() && msg.rfind(g_name + ":", 0) != 0) ++g_unread;
        got = true;
      }
      if (got) draw();
    }
    const int waitMs = g_open.load() ? 2500 : 6000;
    for (int i = 0; i < waitMs / 100 && !g_shuttingDown.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}

void sendMessage() {
  std::string text, tp;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    text = trim(g_input);
    g_input.clear();
  }
  tp = topic();
  if (text.empty() || tp.empty()) { draw(); return; }
  const std::string full = g_name + ": " + text;
  std::lock_guard<std::mutex> wl(g_mutex);
  g_workers.emplace_back([full, tp]() {
    HttpRes r = httpReq("https://ntfy.sh/" + tp, "POST", full, 15000);
    if (!r.error.empty()) setErr("Couldn't send: check internet");
    else if (r.status >= 400) setErr("Couldn't send (error " + std::to_string(r.status) + ")");
    else setErr("");
    draw();
  });
  draw();
}

// ---------------------------------------------------------------- input
void startTyping() { g_typing = true; pl::input::showKeyboard(); draw(); }
void stopTyping() { if (g_typing.exchange(false)) pl::input::hideKeyboard(); draw(); }

struct Touch { bool active = false; int pointer = -1, target = 0; } g_touch;

bool onTouch(const pl::input::TouchEvent &e) {
  if (g_shuttingDown.load() || !g_enabled.load() || !g_open.load()) return false;
  float w, h;
  surface(w, h);
  const Lay l = layout(w, h);
  const bool isDown = e.action == 0 || e.action == 5, isUp = e.action == 1 || e.action == 6;
  if (g_touch.active) {
    if (e.pointerId != g_touch.pointer) return false;
    if (isUp) {
      const int t = g_touch.target;
      g_touch.active = false;
      if (t == 1 && l.close.has(e.x, e.y)) { stopTyping(); g_open = false; draw(); }
      else if (t == 2 && l.input.has(e.x, e.y)) startTyping();
      else if (t == 3 && l.send.has(e.x, e.y)) sendMessage();
    } else if (e.action == 3) {
      g_touch.active = false;
    }
    return true;
  }
  if (!isDown || !l.panel.has(e.x, e.y)) return false;
  int t = 0;
  if (l.close.has(e.x, e.y)) t = 1;
  else if (l.input.has(e.x, e.y)) t = 2;
  else if (l.send.has(e.x, e.y)) t = 3;
  g_touch = {true, e.pointerId, t};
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
  if (!enabled) { g_open = false; stopTyping(); }
  draw();
}
void onConfigChanged(std::string_view moduleId, std::string_view key, std::string_view value) {
  if (moduleId != kModuleId) return;
  if (key == "name") {
    std::string n = trim(std::string(value));
    for (char &c : n) if (c == ':') c = ' ';
    { std::lock_guard<std::mutex> lock(g_mutex); g_name = n.empty() ? "Player" : n.substr(0, 16); }
    saveSettings();
  } else if (key == "room") {
    { std::lock_guard<std::mutex> lock(g_mutex); g_room = trim(std::string(value)); }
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
    using pl::modmenu::ConfigType;
    const bool ok =
        pl::modmenu::ModuleBuilder(kModuleId, "Friends Chat")
            .description("Text chat with friends in any world. Everyone types the SAME room code. Then tap the Chat icon.")
            .defaultEnabled(false)
            .hideInHudEditor(true)
            .onToggle(onToggle)
            .config("name", "Your name", ConfigType::Text, g_name)
            .config("room", "Room code (same for all friends, 4+ letters/numbers)", ConfigType::Text, g_room)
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
PL_REGISTER_MOD(ChatRoomMod, g_mod)
