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
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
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
struct Lay { Rect panel, close, list, input, send, pic, vid, mic; };
Lay layout(float W, float H) {
  Lay l;
  const float pw = std::min(W - 16.0f, 460.0f), ph = std::min(H - 16.0f, 420.0f);
  l.panel = {8, std::max(8.0f, H * 0.06f), pw, ph};
  l.close = {l.panel.x + pw - 78, l.panel.y + 8, 70, 30};
  l.list = {l.panel.x + 8, l.panel.y + 46, pw - 16, ph - 46 - 100};
  const float bw = (pw - 16 - 16) / 3.0f;
  l.pic = {l.panel.x + 8, l.panel.y + ph - 94, bw, 36};
  l.vid = {l.panel.x + 8 + bw + 8, l.panel.y + ph - 94, bw, 36};
  l.mic = {l.panel.x + 8 + 2 * (bw + 8), l.panel.y + ph - 94, bw, 36};
  l.input = {l.panel.x + 8, l.panel.y + ph - 48, pw - 16 - 78, 40};
  l.send = {l.panel.x + pw - 8 - 70, l.panel.y + ph - 48, 70, 40};
  return l;
}
void surface(float &w, float &h) {
  auto sz = pl::modmenu::getHudSurfaceSize();
  w = sz.width < 200.0f ? 1280.0f : sz.width;
  h = sz.height < 200.0f ? 720.0f : sz.height;
}

bool isMine(const std::string &text) {
  return text.rfind(g_name + ":", 0) == 0;
}

// One visible row of the chat list (a text line or a media block).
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
    else if (m.kind == 2 || m.kind == 3) blockH = 36;
    if (used + blockH + 21.0f * static_cast<float>(lines.size()) > l.list.h) break;
    if (blockH > 0) {
      Row b; b.msgId = m.id; b.type = 1; b.m = m;
      b.r = {0, 0, 0, blockH};
      rev.push_back(b);
      used += blockH + 4;
    }
    for (size_t li = lines.size(); li-- > 0;) {
      Row t; t.msgId = m.id; t.type = 0; t.text = lines[li]; t.r = {0, 0, 0, 21};
      t.m.text = m.text;
      rev.push_back(t);
      used += 21;
    }
  }
  std::reverse(rev.begin(), rev.end());
  float y = l.list.y + l.list.h - used;
  for (Row &r : rev) {
    r.r.y = y; r.r.x = l.list.x + 4;
    if (r.type == 1) {
      r.r.y = y + 2;
      if (r.m.kind == 1) {
        float tw = 130, th = 96;
        if (r.m.w > 0 && r.m.h > 0) {
          const float sc = std::min(130.0f / static_cast<float>(r.m.w), 96.0f / static_cast<float>(r.m.h));
          tw = static_cast<float>(r.m.w) * sc; th = static_cast<float>(r.m.h) * sc;
        }
        r.r.w = tw; r.r.h = th;
      } else { r.r.w = 190; r.r.h = 32; }
      y += (r.m.kind == 1 ? 104.0f : 36.0f) + 4.0f;
    } else {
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

void draw() {
  CmdList v;
  float W, H;
  surface(W, H);
  if (g_enabled.load() && g_open.load()) {
    const Lay l = layout(W, H);
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    dRect(v, l.panel.x - 2, l.panel.y - 2, l.panel.w + 4, l.panel.h + 4, 18, 0xCC6D5BD0u);
    dRect(v, l.panel.x, l.panel.y, l.panel.w, l.panel.h, 16, 0xE0201A33u);
    const std::string tp = topic();
    dText(v, l.panel.x + 12, l.panel.y + 30, 19, 0xFFFFFFFFu, tp.empty() ? "Friends Chat - set a room code" : "Room: " + g_room);
    button(v, l.close, 0xFFE5484Du, "Close", 14);
    std::vector<Msg> msgs;
    std::string err, view;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      msgs = g_msgs; err = g_err; view = g_viewId;
    }
    if (tp.empty()) { msgs.clear(); Msg m; m.id = "help"; m.text = "Open mod menu > Friends Chat and type a Room code (4+ letters/numbers). Tell your friends the same code!"; msgs.push_back(m); }
    const Msg *viewMsg = nullptr;
    if (!view.empty()) for (const Msg &m : msgs) if (m.id == view && !m.imgId.empty()) viewMsg = &m;
    if (viewMsg) {
      DrawCmd c;
      c.type = DrawType::Image;
      const float sc = std::min(l.list.w / static_cast<float>(viewMsg->w), l.list.h / static_cast<float>(viewMsg->h));
      c.w = static_cast<float>(viewMsg->w) * sc; c.h = static_cast<float>(viewMsg->h) * sc;
      c.x = l.list.x + (l.list.w - c.w) / 2; c.y = l.list.y + (l.list.h - c.h) / 2;
      c.color = 0xFFFFFFFFu; c.imageId = viewMsg->imgId;
      v.push_back(std::move(c));
      dText(v, l.list.x + l.list.w / 2, l.list.y + 14, 13, 0xFFCCCCFFu, "(tap anywhere to go back)", -2.0f);
    } else {
      for (const Row &r : buildRows(l, msgs)) {
        if (r.type == 0) {
          dText(v, l.list.x + 4, r.r.y + 16, 16, isMine(r.m.text) ? 0xFFB7E4FFu : 0xFFFFE0F0u, r.text);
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
            dRect(v, r.r.x, r.r.y, r.r.w, r.r.h, 10, 0xFF3B3160u);
            dText(v, r.r.x + r.r.w / 2, r.r.y + r.r.h / 2 + 5, 14, 0xFFCCCCFFu,
                  m.failed ? "Picture expired" : "Loading...", -2.0f);
          }
        } else if (m.kind == 2) {
          const bool playing = g_playing.load() && g_playingId == m.id;
          std::string lab = playing ? "Stop" : "Play voice";
          const long secs = m.size > 44 ? (m.size - 44) / 32000 : 0;
          if (!playing && secs > 0) lab += " " + std::to_string(secs) + "s";
          button(v, r.r, playing ? 0xFFE5484Du : 0xFF22A06Bu, lab, 15);
        } else {
          button(v, r.r, 0xFF3B82F6u, "Open file (" + fmtSize(m.size) + ")", 15);
        }
      }
    }
    if (!err.empty()) dText(v, l.list.x + 4, l.list.y + l.list.h + 14, 13, 0xFFFFD0A0u, err);
    button(v, l.pic, 0xFF7C6FC4u, "Photo", 15);
    button(v, l.vid, 0xFF7C6FC4u, "Video", 15);
    button(v, l.mic, g_recording.load() ? 0xFFE5484Du : 0xFF7C6FC4u,
           g_recording.load() ? "Stop & send" : "Voice", 15);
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
  for (unsigned char c : g_name) o += (c >= 32 && c < 127 && c != ':') ? static_cast<char>(c) : '?';
  return o;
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
    for (Msg &m : g_msgs) if (m.id == id) { m.loading = false; m.failed = imgId.empty(); m.imgId = imgId; m.w = w; m.h = h; }
  }
  draw();
}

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
        Msg m;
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
        {
          std::lock_guard<std::mutex> lock(g_mutex);
          g_lastId = id;
          if (std::find(g_seen.begin(), g_seen.end(), id) != g_seen.end()) continue;
          g_seen.push_back(id);
          if (g_seen.size() > 200) g_seen.erase(g_seen.begin());
          g_msgs.push_back(m);
          if (g_msgs.size() > 60) g_msgs.erase(g_msgs.begin());
        }
        if (m.kind == 1) spawn([id, url = m.url]() { downloadImage(id, url); });
        if (!g_open.load() && !isMine(msg)) ++g_unread;
        got = true;
      }
      if (got) setErr("");
      draw();
    }
    const int waitMs = g_open.load() ? 2500 : 6000;
    for (int i = 0; i < waitMs / 100 && !g_shuttingDown.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}

// Upload a file (PUT) as an attachment with a caption.
void uploadFile(const std::string &data, const std::string &fname, const std::string &caption) {
  const std::string tp = topic();
  if (tp.empty()) { setErr("Set a room code first"); draw(); return; }
  if (data.empty() || data.size() > 14u * 1024u * 1024u) { setErr("File too big (max 14 MB)"); draw(); return; }
  g_sending = true;
  setErr("Sending...");
  draw();
  Headers hd = {{"Filename", fname}, {"Message", asciiName() + ": " + caption}};
  HttpRes r = httpReq("https://ntfy.sh/" + tp, "PUT", data, 120000, hd);
  if (!r.error.empty()) setErr("Couldn't send: check internet");
  else if (r.status == 413) setErr("File too big for the free server");
  else if (r.status == 429) setErr("Too many uploads, wait a bit");
  else if (r.status >= 400) setErr("Couldn't send (error " + std::to_string(r.status) + ")");
  else setErr("");
  g_sending = false;
  draw();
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
  spawn([full, tp]() {
    HttpRes r = httpReq("https://ntfy.sh/" + tp, "POST", full, 15000);
    if (!r.error.empty()) setErr("Couldn't send: check internet");
    else if (r.status >= 400) setErr("Couldn't send (error " + std::to_string(r.status) + ")");
    else setErr("");
    draw();
  });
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
  if (topic().empty()) { setErr("Set a room code first"); draw(); return; }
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
  if (topic().empty()) { setErr("Set a room code first"); draw(); return; }
  pl::input::openDocument("video/*", [](const pl::input::DocumentResult &r) {
    if (!r.success) return;
    std::vector<unsigned char> bytes = readAll(r.path, 14u * 1024u * 1024u);
    if (bytes.empty()) { setErr("Video too big (max 14 MB) or unreadable"); draw(); return; }
    const std::string fn = safeFileName(r.displayName, "video.mp4");
    spawn([b = std::move(bytes), fn]() { uploadFile(std::string(b.begin(), b.end()), fn, "[video] " + fn); });
  });
}

void toggleVoice() {
  if (topic().empty()) { setErr("Set a room code first"); draw(); return; }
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
    for (const Msg &x : g_msgs) if (x.id == id) { m = x; found = true; }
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
  } else {
    spawn([url = m.url]() { openUrl(url); });
  }
}

// ---------------------------------------------------------------- input
void startTyping() { g_typing = true; pl::input::showKeyboard(); draw(); }
void stopTyping() { if (g_typing.exchange(false)) pl::input::hideKeyboard(); draw(); }

struct Touch { bool active = false; int pointer = -1, target = 0; std::string arg; } g_touch;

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
      const std::string arg = g_touch.arg;
      g_touch.active = false;
      if (t == 1 && l.close.has(e.x, e.y)) { stopTyping(); g_open = false; draw(); }
      else if (t == 2 && l.input.has(e.x, e.y)) startTyping();
      else if (t == 3 && l.send.has(e.x, e.y)) sendMessage();
      else if (t == 4 && l.pic.has(e.x, e.y)) pickPhoto();
      else if (t == 5 && l.vid.has(e.x, e.y)) pickVideo();
      else if (t == 6 && l.mic.has(e.x, e.y)) toggleVoice();
      else if (t == 7) tapMedia(arg);
      else if (t == 8) { { std::lock_guard<std::mutex> lock(g_mutex); g_viewId.clear(); } draw(); }
    } else if (e.action == 3) {
      g_touch.active = false;
    }
    return true;
  }
  if (!isDown || !l.panel.has(e.x, e.y)) return false;
  int t = 0;
  std::string arg;
  bool viewing;
  { std::lock_guard<std::mutex> lock(g_mutex); viewing = !g_viewId.empty(); }
  if (l.close.has(e.x, e.y)) t = 1;
  else if (l.input.has(e.x, e.y)) t = 2;
  else if (l.send.has(e.x, e.y)) t = 3;
  else if (l.pic.has(e.x, e.y)) t = 4;
  else if (l.vid.has(e.x, e.y)) t = 5;
  else if (l.mic.has(e.x, e.y)) t = 6;
  else if (viewing && l.list.has(e.x, e.y)) t = 8;
  else if (l.list.has(e.x, e.y)) {
    std::vector<Msg> msgs;
    { std::lock_guard<std::mutex> lock(g_mutex); msgs = g_msgs; }
    for (const Row &r : buildRows(l, msgs))
      if (r.type == 1 && r.r.has(e.x, e.y)) { t = 7; arg = r.msgId; }
  }
  g_touch = {true, e.pointerId, t, arg};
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
  if (!enabled) { g_open = false; stopTyping(); g_recStop = true; g_playStop = true; }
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
PL_REGISTER_MOD(ChatRoomMod, g_mod)
