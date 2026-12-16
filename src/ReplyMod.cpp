// Reply Helper - reads the game chat from a screenshot and suggests replies you can tap to copy.
#include <android/log.h>
#include <jni.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>
#include <dlfcn.h>

#include <pl/Mod.hpp>
#include <pl/memory/Hook.hpp>
#include <pl/Input.hpp>
#include <pl/ModMenu.hpp>
#include <pl/ModMenuConfig.hpp>

#ifdef __ANDROID__
#define LEVI_ATTACH(e) g_vm->AttachCurrentThread(e, nullptr)
#else
#define LEVI_ATTACH(e) g_vm->AttachCurrentThread(reinterpret_cast<void **>(e), nullptr)
#endif

namespace {

constexpr const char *kTag = "LeviReply";
constexpr const char *kModuleId = "reply_helper.module";
constexpr const char *kButtonId = "reply_helper.btn_open";
constexpr const char *kModel = "gemini-3.6-flash";
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, kTag, __VA_ARGS__)

using DrawCmd = pl::modmenu::DrawCommand;
using DrawType = pl::modmenu::DrawCommandType;
using CmdList = std::vector<DrawCmd>;

JavaVM *g_vm = nullptr;
std::mutex g_mutex;
std::vector<std::thread> g_workers;
std::thread g_ticker;
std::atomic<bool> g_shuttingDown{false}, g_enabled{false}, g_busy{false}, g_open{false}, g_typing{false};
std::atomic<bool> g_capReq{false}, g_capDone{false}, g_capFail{false}, g_hide{false};
std::string g_capB64;
std::string g_dataDir, g_key, g_idea;
std::string g_status = "Tap 'Read chat' while a player is talking to you.";
std::string g_seen;
std::string g_replies[3];
int g_copied = -1;
int g_tone = 0, g_lang = 0, g_interval = 30;
bool g_auto = false;

const char *kTones[] = {"Friendly", "Funny", "Short", "Cool", "Polite"};
const char *kToneText[] = {"friendly and warm", "funny and playful", "very short (max 5 words)", "cool and chill", "polite and respectful"};
const char *kLangs[] = {"Same as chat", "Hinglish", "English", "Hindi"};
const char *kLangText[] = {"the same language and style as the chat message you reply to", "Hinglish (Hindi written in English letters)",
                           "English", "Hindi (Devanagari)"};

std::string trim(std::string s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
  size_t i = 0;
  while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
  return s.substr(i);
}

void saveSettings() {
  if (g_dataDir.empty()) return;
  std::ofstream f(g_dataDir + "/settings.txt", std::ios::trunc);
  std::lock_guard<std::mutex> lock(g_mutex);
  f << "tone=" << g_tone << "\nlang=" << g_lang << "\nauto=" << (g_auto ? 1 : 0) << "\ninterval=" << g_interval
    << "\nkey=" << g_key << "\n";
}
void loadSettings() {
  std::ifstream f(g_dataDir + "/settings.txt");
  std::string line;
  while (std::getline(f, line)) {
    const size_t e = line.find('=');
    if (e == std::string::npos) continue;
    const std::string k = line.substr(0, e), v = line.substr(e + 1);
    if (k == "tone") g_tone = std::clamp(std::atoi(v.c_str()), 0, 4);
    else if (k == "lang") g_lang = std::clamp(std::atoi(v.c_str()), 0, 3);
    else if (k == "auto") g_auto = v == "1";
    else if (k == "interval") g_interval = std::clamp(std::atoi(v.c_str()), 10, 120);
    else if (k == "key") g_key = v;
  }
}

std::string jsonEscape(std::string_view in) {
  std::string o;
  for (unsigned char c : in) {
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += static_cast<char>(c);
    }
  }
  return o;
}

// Reads the JSON string that starts at s[pos] == '"'; returns it unescaped and moves pos past the closing quote.
std::string readJsonString(const std::string &s, size_t &pos) {
  std::string o;
  if (pos >= s.size() || s[pos] != '"') return o;
  ++pos;
  while (pos < s.size() && s[pos] != '"') {
    const char c = s[pos++];
    if (c != '\\' || pos >= s.size()) { o += c; continue; }
    const char n = s[pos++];
    switch (n) {
      case 'n': o += '\n'; break;
      case 't': o += '\t'; break;
      case 'r': break;
      case 'u': {
        if (pos + 4 > s.size()) break;
        unsigned cp = static_cast<unsigned>(std::strtoul(s.substr(pos, 4).c_str(), nullptr, 16));
        pos += 4;
        if (cp >= 0xD800 && cp < 0xDC00 && pos + 6 <= s.size() && s[pos] == '\\' && s[pos + 1] == 'u') {
          const unsigned lo = static_cast<unsigned>(std::strtoul(s.substr(pos + 2, 4).c_str(), nullptr, 16));
          pos += 6;
          cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
        }
        if (cp < 0x80) o += static_cast<char>(cp);
        else if (cp < 0x800) { o += static_cast<char>(0xC0 | (cp >> 6)); o += static_cast<char>(0x80 | (cp & 63)); }
        else if (cp < 0x10000) { o += static_cast<char>(0xE0 | (cp >> 12)); o += static_cast<char>(0x80 | ((cp >> 6) & 63)); o += static_cast<char>(0x80 | (cp & 63)); }
        else { o += static_cast<char>(0xF0 | (cp >> 18)); o += static_cast<char>(0x80 | ((cp >> 12) & 63)); o += static_cast<char>(0x80 | ((cp >> 6) & 63)); o += static_cast<char>(0x80 | (cp & 63)); }
        break;
      }
      default: o += n;
    }
  }
  if (pos < s.size()) ++pos;
  return o;
}

std::string jsonStringField(const std::string &s, const std::string &key) {
  const std::string pat = "\"" + key + "\"";
  size_t p = s.find(pat);
  if (p == std::string::npos) return "";
  p += pat.size();
  while (p < s.size() && (s[p] == ' ' || s[p] == ':' || s[p] == '\n')) ++p;
  return readJsonString(s, p);
}

// ---------------------------------------------------------------- http (same helper as AI Chat)
// ---------------------------------------------------------------------------

struct HttpResult {
  int status = -1;
  std::string body;
  std::string error;
};

HttpResult httpPost(const std::string &url,
                    const std::vector<std::pair<std::string, std::string>> &headers,
                    const std::string &body, bool get = false) {
  HttpResult result;
  if (!g_vm) {
    result.error = "JavaVM not available";
    return result;
  }

  JNIEnv *env = nullptr;
  bool attached = false;
  const jint envStatus =
      g_vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6);
  if (envStatus == JNI_EDETACHED) {
#ifdef __ANDROID__
    if (LEVI_ATTACH(&env) != JNI_OK) {
#else
    if (g_vm->AttachCurrentThread(reinterpret_cast<void **>(&env), nullptr) !=
        JNI_OK) {
#endif
      result.error = "Could not attach to Java";
      return result;
    }
    attached = true;
  } else if (envStatus != JNI_OK || env == nullptr) {
    result.error = "Could not get Java environment";
    return result;
  }

  env->PushLocalFrame(128);

  // Any pending Java exception aborts the request with a readable message.
  auto failed = [&](const char *what) {
    if (env->ExceptionCheck()) {
      env->ExceptionClear();
      result.error = std::string("Network error (") + what + ")";
      return true;
    }
    return false;
  };

  do {
    jclass cURL = env->FindClass("java/net/URL");
    if (failed("URL class") || !cURL) break;
    jmethodID urlCtor = env->GetMethodID(cURL, "<init>", "(Ljava/lang/String;)V");
    jmethodID openConn =
        env->GetMethodID(cURL, "openConnection", "()Ljava/net/URLConnection;");
    if (failed("URL methods") || !urlCtor || !openConn) break;

    jstring jurl = env->NewStringUTF(url.c_str());
    jobject urlObj = env->NewObject(cURL, urlCtor, jurl);
    if (failed("URL") || !urlObj) break;
    jobject conn = env->CallObjectMethod(urlObj, openConn);
    if (failed("open") || !conn) break;

    jclass cHttp = env->FindClass("java/net/HttpURLConnection");
    if (failed("HttpURLConnection class") || !cHttp) break;
    jmethodID setMethod =
        env->GetMethodID(cHttp, "setRequestMethod", "(Ljava/lang/String;)V");
    jmethodID setProp = env->GetMethodID(
        cHttp, "setRequestProperty", "(Ljava/lang/String;Ljava/lang/String;)V");
    jmethodID setConnTimeout = env->GetMethodID(cHttp, "setConnectTimeout", "(I)V");
    jmethodID setReadTimeout = env->GetMethodID(cHttp, "setReadTimeout", "(I)V");
    jmethodID setDoOutput = env->GetMethodID(cHttp, "setDoOutput", "(Z)V");
    jmethodID getOut =
        env->GetMethodID(cHttp, "getOutputStream", "()Ljava/io/OutputStream;");
    jmethodID getCode = env->GetMethodID(cHttp, "getResponseCode", "()I");
    jmethodID getIn =
        env->GetMethodID(cHttp, "getInputStream", "()Ljava/io/InputStream;");
    jmethodID getErr =
        env->GetMethodID(cHttp, "getErrorStream", "()Ljava/io/InputStream;");
    jmethodID disconnect = env->GetMethodID(cHttp, "disconnect", "()V");
    if (failed("HttpURLConnection methods")) break;

    env->CallVoidMethod(conn, setMethod, env->NewStringUTF(get ? "GET" : "POST"));
    env->CallVoidMethod(conn, setConnTimeout, 15000);
    env->CallVoidMethod(conn, setReadTimeout, 60000);
    if (!get) env->CallVoidMethod(conn, setDoOutput, JNI_TRUE);
    if (failed("setup")) break;
    for (const auto &h : headers) {
      env->CallVoidMethod(conn, setProp, env->NewStringUTF(h.first.c_str()),
                          env->NewStringUTF(h.second.c_str()));
    }
    if (failed("headers")) break;

    // Write the request body (raw UTF-8 bytes).
    if (!get) {
      jobject out = env->CallObjectMethod(conn, getOut);
      if (failed("connect") || !out) break;
      jclass cOut = env->FindClass("java/io/OutputStream");
      jmethodID outWrite = env->GetMethodID(cOut, "write", "([B)V");
      jmethodID outClose = env->GetMethodID(cOut, "close", "()V");
      jbyteArray bodyBytes = env->NewByteArray(static_cast<jsize>(body.size()));
      env->SetByteArrayRegion(bodyBytes, 0, static_cast<jsize>(body.size()),
                              reinterpret_cast<const jbyte *>(body.data()));
      env->CallVoidMethod(out, outWrite, bodyBytes);
      env->CallVoidMethod(out, outClose);
      if (failed("send")) break;
    }

    result.status = env->CallIntMethod(conn, getCode);
    if (failed("response")) break;

    jobject in = env->CallObjectMethod(
        conn, result.status >= 400 ? getErr : getIn);
    if (env->ExceptionCheck()) {
      env->ExceptionClear();
      in = nullptr;
    }
    if (in) {
      jclass cIn = env->FindClass("java/io/InputStream");
      jmethodID inRead = env->GetMethodID(cIn, "read", "([B)I");
      jmethodID inClose = env->GetMethodID(cIn, "close", "()V");
      jbyteArray buf = env->NewByteArray(4096);
      std::vector<jbyte> chunk(4096);
      while (true) {
        const jint n = env->CallIntMethod(in, inRead, buf);
        if (env->ExceptionCheck()) {
          env->ExceptionClear();
          break;
        }
        if (n <= 0) break;
        env->GetByteArrayRegion(buf, 0, n, chunk.data());
        result.body.append(reinterpret_cast<const char *>(chunk.data()),
                           static_cast<size_t>(n));
        if (result.body.size() > 1024 * 1024) break;
      }
      env->CallVoidMethod(in, inClose);
      if (env->ExceptionCheck()) env->ExceptionClear();
    }
    env->CallVoidMethod(conn, disconnect);
    if (env->ExceptionCheck()) env->ExceptionClear();
  } while (false);

  env->PopLocalFrame(nullptr);
  if (attached) g_vm->DetachCurrentThread();
  return result;
}

std::string base64Encode(const std::string &in) {
  static const char *tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((in.size() + 2) / 3 * 4);
  size_t i = 0;
  while (i + 2 < in.size()) {
    const unsigned n = (static_cast<unsigned char>(in[i]) << 16) | (static_cast<unsigned char>(in[i + 1]) << 8) |
                       static_cast<unsigned char>(in[i + 2]);
    out += tbl[(n >> 18) & 63]; out += tbl[(n >> 12) & 63]; out += tbl[(n >> 6) & 63]; out += tbl[n & 63];
    i += 3;
  }
  if (i + 1 == in.size()) {
    const unsigned n = static_cast<unsigned char>(in[i]) << 16;
    out += tbl[(n >> 18) & 63]; out += tbl[(n >> 12) & 63]; out += "==";
  } else if (i + 2 == in.size()) {
    const unsigned n = (static_cast<unsigned char>(in[i]) << 16) | (static_cast<unsigned char>(in[i + 1]) << 8);
    out += tbl[(n >> 18) & 63]; out += tbl[(n >> 12) & 63]; out += tbl[(n >> 6) & 63]; out += '=';
  }
  return out;
}

void jpgSink(void *ctx, void *data, int size) {
  static_cast<std::string *>(ctx)->append(static_cast<const char *>(data), static_cast<size_t>(size));
}

// RGBA (top row first) -> downscaled JPEG -> base64
bool encodeJpegB64(const unsigned char *rgba, int w, int h, std::string &out) {
  if (w <= 0 || h <= 0) return false;
  const int maxEdge = 768;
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
      for (int c = 0; c < 3; ++c) o[c] = static_cast<unsigned char>(sum[c] / n);
    }
  }
  std::string jpg;
  if (!stbi_write_jpg_to_func(jpgSink, &jpg, nw, nh, 3, rgb.data(), 72) || jpg.empty()) return false;
  out = base64Encode(jpg);
  return true;
}


// ---------------------------------------------------------------- screen capture (frame just before the swap)
using SwapFn = unsigned (*)(void *, void *);
SwapFn g_origSwap = nullptr;
pl::memory::HookHandle g_swapHook;
bool g_swapTried = false;

void captureFrame(void *dpy, void *surf) {
  using QueryFn = unsigned (*)(void *, void *, int, int *);
  using ReadFn = void (*)(int, int, int, int, unsigned, unsigned, void *);
  using GetIntFn = void (*)(unsigned, int *);
  using BindFn = void (*)(unsigned, unsigned);
  auto query = reinterpret_cast<QueryFn>(dlsym(RTLD_DEFAULT, "eglQuerySurface"));
  auto readPx = reinterpret_cast<ReadFn>(dlsym(RTLD_DEFAULT, "glReadPixels"));
  auto getInt = reinterpret_cast<GetIntFn>(dlsym(RTLD_DEFAULT, "glGetIntegerv"));
  auto bindFb = reinterpret_cast<BindFn>(dlsym(RTLD_DEFAULT, "glBindFramebuffer"));
  if (!query || !readPx || !getInt || !bindFb) { g_capFail = true; return; }
  int w = 0, h = 0;
  query(dpy, surf, 0x3057, &w);
  query(dpy, surf, 0x3056, &h);
  if (w <= 0 || h <= 0 || w > 8000 || h > 8000) { g_capFail = true; return; }
  int prev = 0;
  getInt(0x8CAA, &prev);
  bindFb(0x8CA8, 0);
  std::vector<unsigned char> px(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
  readPx(0, 0, w, h, 0x1908, 0x1401, px.data());
  bindFb(0x8CA8, static_cast<unsigned>(prev));
  std::vector<unsigned char> flipped(px.size());
  const size_t row = static_cast<size_t>(w) * 4;
  for (int y = 0; y < h; ++y)
    std::copy_n(&px[static_cast<size_t>(h - 1 - y) * row], row, &flipped[static_cast<size_t>(y) * row]);
  bool any = false;
  for (size_t i = 0; i < flipped.size() && !any; i += 4097)
    if (flipped[i] || flipped[i + 1 < flipped.size() ? i + 1 : i]) any = true;
  std::string b64;
  if (!any || !encodeJpegB64(flipped.data(), w, h, b64)) { g_capFail = true; return; }
  { std::lock_guard<std::mutex> lock(g_mutex); g_capB64 = std::move(b64); }
  g_capDone = true;
}

unsigned hkSwap(void *dpy, void *surf) {
  if (!g_shuttingDown.load() && g_capReq.exchange(false)) captureFrame(dpy, surf);
  return g_origSwap ? g_origSwap(dpy, surf) : 0u;
}

bool installSwapHook() {
  if (g_swapHook.installed()) return true;
  if (g_swapTried) return false;
  g_swapTried = true;
  void *target = dlsym(RTLD_DEFAULT, "eglSwapBuffers");
  if (!target) return false;
  g_swapHook = pl::memory::HookHandle(target, reinterpret_cast<void *>(&hkSwap),
                                      reinterpret_cast<pl::memory::FuncPtr *>(&g_origSwap));
  return g_swapHook.installed();
}

// ---------------------------------------------------------------- drawing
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
  if (t.empty()) return;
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
// Cuts text to what fits in `px` pixels (about 0.52 of the font size per character); adds ".." when cut.
std::string fit(const std::string &s, float px, float size) {
  const size_t maxc = static_cast<size_t>(std::max(4.0f, px / (size * 0.52f)));
  size_t n = 0, i = 0;
  while (i < s.size() && n < maxc) {
    ++i;
    while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) ++i;
    ++n;
  }
  return i >= s.size() ? s : s.substr(0, i) + "..";
}

struct Lay { Rect panel, close, read, tone, lang, chip[3], idea, write; };
Lay layout(float W, float H) {
  Lay l;
  const float pw = std::min(W - 16.0f, 820.0f), ph = 332.0f;
  l.panel = {(W - pw) / 2, std::max(8.0f, H - ph - 10.0f), pw, ph};
  const float x = l.panel.x + 12, iw = pw - 24, y = l.panel.y;
  l.close = {l.panel.x + pw - 92, y + 8, 80, 34};
  l.read = {x, y + 48, iw * 0.42f, 40};
  l.tone = {x + iw * 0.44f, y + 48, iw * 0.27f, 40};
  l.lang = {x + iw * 0.73f, y + 48, iw * 0.27f, 40};
  for (int i = 0; i < 3; ++i) l.chip[i] = {x, y + 130 + 46.0f * static_cast<float>(i), iw, 40};
  l.idea = {x, y + ph - 54, iw * 0.68f, 42};
  l.write = {x + iw * 0.70f, y + ph - 54, iw * 0.30f, 42};
  return l;
}

void draw() {
  CmdList v;
  if (g_enabled.load() && g_open.load() && !g_hide.load()) {
    pl::modmenu::HudSurfaceSize sz = pl::modmenu::getHudSurfaceSize();
    const float w = sz.width < 200.0f ? 1280.0f : sz.width, h = sz.height < 200.0f ? 720.0f : sz.height;
    const Lay l = layout(w, h);
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    std::string status, seen, idea, rep[3];
    int copied;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      status = g_status; seen = g_seen; idea = g_idea; copied = g_copied;
      for (int i = 0; i < 3; ++i) rep[i] = g_replies[i];
    }
    softShadow(v, l.panel.x, l.panel.y, l.panel.w, l.panel.h, 20);
    dRect(v, l.panel.x - 3, l.panel.y - 3, l.panel.w + 6, l.panel.h + 6, 22, 0xFF3FB8AFu);
    dRect(v, l.panel.x, l.panel.y, l.panel.w, l.panel.h, 20, 0xF0101820u);
    dRect(v, l.panel.x, l.panel.y, l.panel.w, 46, 20, 0xFF16424Cu);
    dRect(v, l.panel.x, l.panel.y + 24, l.panel.w, 22, 0, 0xFF16424Cu);
    dText(v, l.panel.x + 16, l.panel.y + 34, 24, 0xFFFFFFFFu, "Reply Helper");
    button(v, l.close, 0xFFE5484Du, "Close", 15);
    const bool busy = g_busy.load();
    button(v, l.read, busy ? 0xFF4A5A66u : 0xFF16A394u, busy ? "Reading..." : "Read chat", 18);
    button(v, l.tone, 0xFF3B4A8Au, std::string(kTones[g_tone]), 15);
    button(v, l.lang, 0xFF3B4A8Au, std::string(kLangs[g_lang]), 14);
    const std::string head = !seen.empty() ? "Chat: " + seen : status;
    dText(v, l.panel.x + 14, l.panel.y + 108, 15, 0xFFB8C7D6u, fit(head, l.panel.w - 28, 15));
    if (!seen.empty() && !status.empty()) dText(v, l.panel.x + 14, l.panel.y + 124 - 2, 12, 0xFF7E93A6u, fit(status, l.panel.w - 28, 12));
    for (int i = 0; i < 3; ++i) {
      const bool has = !rep[i].empty();
      const bool done = copied == i;
      dRect(v, l.chip[i].x, l.chip[i].y, l.chip[i].w, l.chip[i].h, 14, done ? 0xFF1F7A4Du : (has ? 0xFF22303Cu : 0xFF1A242Eu));
      dText(v, l.chip[i].x + 14, l.chip[i].y + 26, 17, has ? 0xFFFFFFFFu : 0xFF5B6B79u,
            has ? fit(rep[i], l.chip[i].w - 110, 17) : "...");
      if (has) dText(v, l.chip[i].x + l.chip[i].w - 96, l.chip[i].y + 26, 14, done ? 0xFFBFF5D6u : 0xFF7ED6CDu, done ? "Copied!" : "Tap to copy");
    }
    const bool typing = g_typing.load();
    dRect(v, l.idea.x, l.idea.y, l.idea.w, l.idea.h, 14, typing ? 0xFFFFFFFFu : 0xFF22303Cu);
    std::string it = idea.empty() ? "Write your own idea... (tap)" : idea;
    if (typing && std::fmod(t, 1.0) < 0.5) it += "|";
    if (it.size() > 40 && typing) it = it.substr(it.size() - 40);
    dText(v, l.idea.x + 12, l.idea.y + 27, 16, typing ? 0xFF1B2733u : (idea.empty() ? 0xFF6D7F8Fu : 0xFFFFFFFFu), fit(it, l.idea.w - 24, 16));
    button(v, l.write, busy ? 0xFF4A5A66u : 0xFFEC4899u, "Write for me", 15);
    if (busy)
      for (int i = 0; i < 3; ++i) {
        const float k = static_cast<float>(std::fmod(t * 2.0 + i * 0.33, 1.0));
        dCircle(v, l.panel.x + l.panel.w - 130 + static_cast<float>(i) * 18, l.panel.y + 28 - std::sin(k * 3.14159f) * 7, 5, 0xFF3FB8AFu);
      }
  }
  pl::modmenu::submitDrawCommands(kModuleId, v);
}

void setStatus(const std::string &s) {
  { std::lock_guard<std::mutex> lock(g_mutex); g_status = s; }
  draw();
}

// ---------------------------------------------------------------- clipboard
void copyToClipboard(const std::string &text) {
  std::thread([text]() {
    if (!g_vm) return;
    JNIEnv *env = nullptr;
    bool at = false;
    const jint st = g_vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6);
    if (st == JNI_EDETACHED) { if (LEVI_ATTACH(&env) != JNI_OK) return; at = true; }
    else if (st != JNI_OK || !env) return;
    env->PushLocalFrame(32);
    auto clr = [&]() { if (env->ExceptionCheck()) env->ExceptionClear(); };
    do {
      jclass atc = env->FindClass("android/app/ActivityThread"); clr(); if (!atc) break;
      jmethodID cur = env->GetStaticMethodID(atc, "currentApplication", "()Landroid/app/Application;"); clr(); if (!cur) break;
      jobject app = env->CallStaticObjectMethod(atc, cur); clr(); if (!app) break;
      jclass ctxc = env->FindClass("android/content/Context");
      jmethodID gss = env->GetMethodID(ctxc, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;"); clr(); if (!gss) break;
      jobject cm = env->CallObjectMethod(app, gss, env->NewStringUTF("clipboard")); clr(); if (!cm) break;
      jclass cd = env->FindClass("android/content/ClipData");
      jmethodID npt = env->GetStaticMethodID(cd, "newPlainText", "(Ljava/lang/CharSequence;Ljava/lang/CharSequence;)Landroid/content/ClipData;"); clr(); if (!npt) break;
      jobject clip = env->CallStaticObjectMethod(cd, npt, env->NewStringUTF("reply"), env->NewStringUTF(text.c_str())); clr(); if (!clip) break;
      jclass cmc = env->FindClass("android/content/ClipboardManager");
      jmethodID spc = env->GetMethodID(cmc, "setPrimaryClip", "(Landroid/content/ClipData;)V"); clr(); if (!spc) break;
      env->CallVoidMethod(cm, spc, clip); clr();
    } while (false);
    env->PopLocalFrame(nullptr);
    if (at) g_vm->DetachCurrentThread();
  }).detach();
}

// ---------------------------------------------------------------- AI
std::string promptRules() {
  return std::string("Write 3 different short chat replies (each under 60 characters, natural, like a real player, no emojis spam). Tone: ") +
         kToneText[g_tone] + ". Language: " + kLangText[g_lang] + ".";
}

// Sends the request to Gemini; returns the model's text or an error message in `err`.
bool askGemini(const std::string &key, const std::string &prompt, const std::string &imageB64, std::string &out, std::string &err) {
  std::string parts = "{\"text\":\"" + jsonEscape(prompt) + "\"}";
  if (!imageB64.empty()) parts += ",{\"inline_data\":{\"mime_type\":\"image/jpeg\",\"data\":\"" + imageB64 + "\"}}";
  const std::string body = "{\"contents\":[{\"parts\":[" + parts + "]}],\"generationConfig\":{\"temperature\":0.9,\"responseMimeType\":\"application/json\"}}";
  const HttpResult r = httpPost(std::string("https://generativelanguage.googleapis.com/v1beta/models/") + kModel + ":generateContent",
                                {{"Content-Type", "application/json"}, {"x-goog-api-key", key}}, body);
  if (!r.error.empty()) { err = r.error + ". Check your internet."; return false; }
  if (r.status == 400 || r.status == 401 || r.status == 403) { err = "Gemini key problem (error " + std::to_string(r.status) + "). Check the key in the Reply Helper menu."; return false; }
  if (r.status == 404) { err = "The AI model name was not found (error 404). The mod needs an update."; return false; }
  if (r.status == 429) { err = "Too many requests. Wait a bit and try again."; return false; }
  if (r.status < 200 || r.status >= 300) { err = "Server error " + std::to_string(r.status) + ". Try again."; return false; }
  size_t p = r.body.find("\"text\"");
  if (p == std::string::npos) { err = "The AI sent nothing back. Try again."; return false; }
  p += 6;
  while (p < r.body.size() && (r.body[p] == ' ' || r.body[p] == ':')) ++p;
  out = readJsonString(r.body, p);
  return !out.empty();
}

void applyReplies(const std::string &json, bool keepSeen) {
  std::string seen = keepSeen ? "" : jsonStringField(json, "chat");
  std::string rep[3];
  const size_t a = json.find("\"replies\"");
  int n = 0;
  if (a != std::string::npos) {
    size_t p = json.find('[', a);
    while (p != std::string::npos && p < json.size() && n < 3) {
      const size_t q = json.find('"', p);
      const size_t close = json.find(']', p);
      if (q == std::string::npos || (close != std::string::npos && close < q)) break;
      size_t pos = q;
      rep[n] = trim(readJsonString(json, pos));
      if (!rep[n].empty()) ++n;
      p = pos;
    }
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!keepSeen) g_seen = seen;
  for (int i = 0; i < 3; ++i) g_replies[i] = rep[i];
  g_copied = -1;
}

void readChat(bool quiet) {
  if (g_busy.exchange(true)) return;
  std::string key;
  { std::lock_guard<std::mutex> lock(g_mutex); key = trim(g_key); }
  if (key.empty()) {
    setStatus("Paste your free Gemini key in the Reply Helper menu first (aistudio.google.com/apikey).");
    g_busy = false;
    return;
  }
  std::lock_guard<std::mutex> wl(g_mutex);
  g_workers.emplace_back([quiet, key]() {
    if (!quiet) setStatus("Looking at the chat...");
    bool ok = false;
    if (installSwapHook()) {
      g_hide = true;
      draw();
      std::this_thread::sleep_for(std::chrono::milliseconds(260));
      g_capDone = false;
      g_capFail = false;
      g_capReq = true;
      for (int i = 0; i < 150 && !g_capDone.load() && !g_capFail.load() && !g_shuttingDown.load(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      g_capReq = false;
      ok = g_capDone.load();
      g_hide = false;
      draw();
    }
    if (!ok) {
      if (!g_shuttingDown.load()) setStatus("Couldn't grab the game screen on this device.");
      g_busy = false;
      return;
    }
    std::string img;
    { std::lock_guard<std::mutex> lock(g_mutex); img = g_capB64; }
    const std::string prompt =
        "This is a screenshot of Minecraft. Read the in-game chat messages (usually in a corner of the screen). "
        "Find the newest message that someone sent to the player (or the newest message). " + promptRules() +
        " Answer ONLY with JSON like {\"chat\":\"short summary: who said what\",\"replies\":[\"a\",\"b\",\"c\"]}. "
        "If no chat is visible answer {\"chat\":\"\",\"replies\":[]}.";
    std::string text, err;
    if (askGemini(key, prompt, img, text, err)) {
      applyReplies(text, false);
      std::string seen;
      { std::lock_guard<std::mutex> lock(g_mutex); seen = g_seen; }
      setStatus(seen.empty() ? "I can't see any chat. Open the chat or wait for a message, then try again."
                             : "Tap a reply to copy it, then paste it in the game chat.");
    } else if (!quiet || err.find("key") != std::string::npos) {
      setStatus(err.empty() ? "The AI answer was empty. Try again." : err);
    }
    g_busy = false;
  });
}

void writeForMe() {
  if (g_busy.exchange(true)) return;
  std::string key, idea, seen;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    key = trim(g_key); idea = trim(g_idea); seen = g_seen;
  }
  if (key.empty()) { setStatus("Paste your free Gemini key in the Reply Helper menu first."); g_busy = false; return; }
  if (idea.empty()) { setStatus("Type what you want to say (any words, even rough), then tap Write for me."); g_busy = false; return; }
  setStatus("Writing...");
  std::lock_guard<std::mutex> wl(g_mutex);
  g_workers.emplace_back([key, idea, seen]() {
    const std::string prompt =
        "A Minecraft player wants to say this in the game chat: \"" + idea + "\". " +
        (seen.empty() ? std::string() : "Context, the last chat message was: \"" + seen + "\". ") +
        "Write 3 different versions of the message. " + promptRules() +
        " Answer ONLY with JSON like {\"replies\":[\"a\",\"b\",\"c\"]}.";
    std::string text, err;
    if (askGemini(key, prompt, "", text, err)) {
      applyReplies(text, true);
      setStatus("Tap a version to copy it, then paste it in the game chat.");
    } else {
      setStatus(err.empty() ? "The AI answer was empty. Try again." : err);
    }
    g_busy = false;
  });
}

// ---------------------------------------------------------------- input
void startTyping() { g_typing = true; pl::input::showKeyboard(); draw(); }
void stopTyping() { if (g_typing.exchange(false)) pl::input::hideKeyboard(); draw(); }

struct Touch { bool active = false; int pointer = -1, target = 0; } g_touch;

bool onTouch(const pl::input::TouchEvent &e) {
  if (g_shuttingDown.load() || !g_enabled.load() || !g_open.load()) return false;
  pl::modmenu::HudSurfaceSize sz = pl::modmenu::getHudSurfaceSize();
  const float w = sz.width < 200.0f ? 1280.0f : sz.width, h = sz.height < 200.0f ? 720.0f : sz.height;
  const Lay l = layout(w, h);
  const bool isDown = e.action == 0 || e.action == 5, isUp = e.action == 1 || e.action == 6;
  auto hit = [&](int t) {
    switch (t) {
      case 1: return l.close.has(e.x, e.y);
      case 2: return l.read.has(e.x, e.y);
      case 3: return l.tone.has(e.x, e.y);
      case 4: return l.lang.has(e.x, e.y);
      case 5: case 6: case 7: return l.chip[t - 5].has(e.x, e.y);
      case 8: return l.idea.has(e.x, e.y);
      case 9: return l.write.has(e.x, e.y);
      default: return false;
    }
  };
  if (g_touch.active) {
    if (e.pointerId != g_touch.pointer) return false;
    if (isUp) {
      const int t = g_touch.target;
      g_touch.active = false;
      if (t > 0 && hit(t)) {
        if (t == 1) { stopTyping(); g_open = false; draw(); }
        else if (t == 2) { stopTyping(); readChat(false); }
        else if (t == 3) { g_tone = (g_tone + 1) % 5; saveSettings(); draw(); }
        else if (t == 4) { g_lang = (g_lang + 1) % 4; saveSettings(); draw(); }
        else if (t >= 5 && t <= 7) {
          std::string txt;
          { std::lock_guard<std::mutex> lock(g_mutex); txt = g_replies[t - 5]; if (!txt.empty()) g_copied = t - 5; }
          if (!txt.empty()) { copyToClipboard(txt); setStatus("Copied! Paste it in the game chat (long-press the chat box)."); }
        }
        else if (t == 8) { if (g_typing.load()) stopTyping(); else startTyping(); }
        else if (t == 9) { stopTyping(); writeForMe(); }
      }
    } else if (e.action == 3) {
      g_touch.active = false;
    }
    return true;
  }
  if (!isDown || !l.panel.has(e.x, e.y)) return false;
  int t = 0;
  for (int i = 1; i <= 9; ++i) if (hit(i)) { t = i; break; }
  g_touch = {true, e.pointerId, t};
  return true;
}

void appendIdea(const std::string &t) {
  std::string clean;
  for (unsigned char c : t) if (c >= 32) clean.push_back(static_cast<char>(c));
  if (clean.empty()) return;
  { std::lock_guard<std::mutex> lock(g_mutex); if (g_idea.size() + clean.size() > 200) return; g_idea += clean; }
  draw();
}
bool onText(const pl::input::TextInputEvent &e) {
  if (g_shuttingDown.load() || !g_typing.load() || !g_enabled.load()) return false;
  std::string text;
  bool send = false;
  for (char c : e.text) { if (c == '\n' || c == '\r') send = true; else text.push_back(c); }
  appendIdea(text);
  if (send) { stopTyping(); writeForMe(); }
  return true;
}
bool onKey(const pl::input::KeyEvent &e) {
  if (g_shuttingDown.load() || !g_typing.load() || !g_enabled.load()) return false;
  if (e.keyCode == 67) {
    if (e.isKeyDown) {
      {
        std::lock_guard<std::mutex> lock(g_mutex);
        size_t n = g_idea.size();
        if (n) { --n; while (n > 0 && (static_cast<unsigned char>(g_idea[n]) & 0xC0) == 0x80) --n; g_idea.erase(n); }
      }
      draw();
    }
    return true;
  }
  if (e.keyCode == 66 || e.keyCode == 160) { if (e.isKeyDown) { stopTyping(); writeForMe(); } return true; }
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
  const std::string v(value);
  if (key == "gkey") { { std::lock_guard<std::mutex> lock(g_mutex); g_key = v; } saveSettings(); }
  else if (key == "tone") { g_tone = std::clamp(std::atoi(v.c_str()), 0, 4); saveSettings(); draw(); }
  else if (key == "lang") { g_lang = std::clamp(std::atoi(v.c_str()), 0, 3); saveSettings(); draw(); }
  else if (key == "auto") { g_auto = v == "true"; saveSettings(); }
  else if (key == "interval") { g_interval = std::clamp(std::atoi(v.c_str()), 10, 120); saveSettings(); }
  else if (key == "openPanel") { g_open = true; draw(); }
}

const char *kIconSvg =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 128 128'>"
    "<defs><linearGradient id='g' x1='0' y1='0' x2='1' y2='1'><stop offset='0' stop-color='#2dd4bf'/><stop offset='1' stop-color='#3b82f6'/></linearGradient></defs>"
    "<rect width='128' height='128' rx='28' fill='url(#g)'/>"
    "<rect x='22' y='28' width='64' height='42' rx='14' fill='#fff'/><path d='M36 68 L30 88 L52 70Z' fill='#fff'/>"
    "<rect x='46' y='56' width='62' height='40' rx='14' fill='#fff' opacity='.9'/><path d='M92 94 L100 110 L78 96Z' fill='#fff' opacity='.9'/>"
    "<circle cx='40' cy='49' r='4' fill='#14b8a6'/><circle cx='54' cy='49' r='4' fill='#14b8a6'/><circle cx='68' cy='49' r='4' fill='#14b8a6'/></svg>";

} // namespace

class ReplyMod {
public:
  bool load(pl::mod::ModContext &context) {
    g_vm = context.javaVm();
    g_shuttingDown = false;
    try { std::filesystem::create_directories(context.dataDir()); } catch (...) {}
    g_dataDir = context.dataDir().string();
    loadSettings();
    using pl::modmenu::ConfigType;
    const bool ok =
        pl::modmenu::ModuleBuilder(kModuleId, "Reply Helper")
            .description("Reads the game chat and suggests replies you can tap to copy. Needs a free Gemini key.")
            .defaultEnabled(false)
            .onToggle(onToggle)
            .config("gkey", "Gemini key (free: aistudio.google.com/apikey)", ConfigType::Text, g_key)
            .config("openPanel", "Open Reply Helper", ConfigType::Button, "true")
            .config("tone", "Reply style", ConfigType::Radio, std::to_string(g_tone), "Friendly,Funny,Short,Cool,Polite")
            .config("lang", "Reply language", ConfigType::Radio, std::to_string(g_lang), "Same as chat,Hinglish,English,Hindi")
            .config("auto", "Auto-read chat (screen flickers briefly)", ConfigType::Toggle, g_auto ? "true" : "false")
            .config("interval", "Auto-read every (seconds)", ConfigType::SliderInt, std::to_string(g_interval), "10", "120")
            .onConfigChanged(onConfigChanged)
            .registerModule();
    (void)pl::modmenu::ButtonBuilder(kButtonId, "Reply Helper")
        .moduleId(kModuleId)
        .label("Replies")
        .behavior(pl::modmenu::ButtonBehavior::Click)
        .svgIcon(kIconSvg, true)
        .onEvent([](std::string_view, pl::modmenu::ButtonEvent ev, float) {
          if (ev == pl::modmenu::ButtonEvent::Click) { g_open = !g_open.load(); if (!g_open.load()) stopTyping(); draw(); }
        })
        .registerButton();
    pl::input::registerTouchCallback(onTouch);
    pl::input::registerKeyCallback(onKey);
    pl::input::registerTextInputCallback(onText);
    g_ticker = std::thread([]() {
      double next = 0;
      while (!g_shuttingDown.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (!g_enabled.load() || !g_auto || g_busy.load() || g_typing.load()) { if (next < now) next = now + 3; continue; }
        if (now >= next) { next = now + static_cast<double>(g_interval); readChat(true); }
      }
    });
    LOGI("load: %d", ok ? 1 : 0);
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
    if (g_ticker.joinable()) g_ticker.join();
    std::vector<std::thread> w;
    { std::lock_guard<std::mutex> lock(g_mutex); w.swap(g_workers); }
    for (auto &t : w) if (t.joinable()) t.join();
    pl::modmenu::submitDrawCommands(kModuleId, {});
    pl::modmenu::unregisterModule(kModuleId);
    return true;
  }
};

namespace {
ReplyMod g_mod;
}
#ifdef LEVI_SUITE
bool suite_reply_load(pl::mod::ModContext &c) { return g_mod.load(c); }
bool suite_reply_enable(pl::mod::ModContext &c) { return g_mod.enable(c); }
bool suite_reply_disable(pl::mod::ModContext &c) { return g_mod.disable(c); }
bool suite_reply_unload(pl::mod::ModContext &c) { return g_mod.unload(c); }
#else
PL_REGISTER_MOD(ReplyMod, g_mod)
#endif
