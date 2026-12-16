// English Tutor - learn English from Hinglish while you play: teacher, advanced dictionary, quiz, chat explainer.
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

constexpr const char *kTag = "LeviTutor";
constexpr const char *kModuleId = "english_tutor.module";
constexpr const char *kButtonId = "english_tutor.btn_open";
constexpr const char *kModel = "gemini-3.6-flash";
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, kTag, __VA_ARGS__)

using DrawCmd = pl::modmenu::DrawCommand;
using DrawType = pl::modmenu::DrawCommandType;
using CmdList = std::vector<DrawCmd>;

JavaVM *g_vm = nullptr;
std::mutex g_mutex;
std::vector<std::thread> g_workers;
std::atomic<bool> g_shuttingDown{false}, g_enabled{false}, g_busy{false}, g_open{false}, g_typing{false};
std::atomic<bool> g_capReq{false}, g_capDone{false}, g_capFail{false}, g_hide{false};
std::string g_capB64;
std::string g_dataDir, g_key;
std::string g_in[2];                 // typed text for Teach and Dictionary
std::string g_res[4];                // result text per tab
std::string g_status;
int g_tab = 0, g_level = 0, g_scroll = 0;
int g_score = 0, g_total = 0;
// quiz
std::string g_qText, g_qOpt[4], g_qWhy;
int g_qAns = -1, g_qPick = -1;

const char *kTabs[] = {"Teach me", "Dictionary", "Quiz", "Chat"};
const char *kLevels[] = {"Beginner", "Medium", "Advanced"};
const char *kLevelText[] = {
    "BEGINNER: use only very simple everyday words, short sentences, explain like to a school kid",
    "INTERMEDIATE: natural everyday English, explain phrasal verbs and small grammar rules",
    "ADVANCED: idioms, nuance, formal versus casual wording, richer vocabulary"};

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
  f << "level=" << g_level << "\nscore=" << g_score << "\ntotal=" << g_total << "\nkey=" << g_key << "\n";
}
void loadSettings() {
  std::ifstream f(g_dataDir + "/settings.txt");
  std::string line;
  while (std::getline(f, line)) {
    const size_t e = line.find('=');
    if (e == std::string::npos) continue;
    const std::string k = line.substr(0, e), v = line.substr(e + 1);
    if (k == "level") g_level = std::clamp(std::atoi(v.c_str()), 0, 2);
    else if (k == "score") g_score = std::max(0, std::atoi(v.c_str()));
    else if (k == "total") g_total = std::max(0, std::atoi(v.c_str()));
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

struct Line { std::string text; size_t label = 0; };

// Word-wraps text to `px` pixels. A short "Label:" at the start of a paragraph is remembered so it can be coloured.
std::vector<Line> wrapText(const std::string &s, float px, float size) {
  std::vector<Line> out;
  const size_t maxc = static_cast<size_t>(std::max(6.0f, px / (size * 0.52f)));
  size_t start = 0;
  while (start <= s.size()) {
    size_t nl = s.find('\n', start);
    if (nl == std::string::npos) nl = s.size();
    std::string para = s.substr(start, nl - start);
    start = nl + 1;
    size_t label = 0;
    const size_t colon = para.find(':');
    if (colon != std::string::npos && colon > 0 && colon <= 18 && std::isupper(static_cast<unsigned char>(para[0]))) label = colon + 1;
    bool first = true;
    while (!para.empty()) {
      size_t cut = para.size();
      if (cut > maxc) {
        cut = maxc;
        const size_t sp = para.rfind(' ', maxc);
        if (sp != std::string::npos && sp > maxc / 3) cut = sp;
        while (cut < para.size() && (static_cast<unsigned char>(para[cut]) & 0xC0) == 0x80) ++cut;
      }
      Line ln;
      ln.text = para.substr(0, cut);
      ln.label = first ? label : 0;
      out.push_back(std::move(ln));
      first = false;
      para = para.substr(cut);
      while (!para.empty() && para[0] == ' ') para.erase(0, 1);
    }
    if (nl >= s.size()) break;
    if (first) out.push_back({});
  }
  return out;
}

struct Lay { Rect panel, close, tab[4], level, input, action, result, opt[4]; };
Lay layout(float W, float H) {
  Lay l;
  const float pw = std::min(W - 16.0f, 860.0f), ph = std::min(H - 16.0f, 580.0f);
  l.panel = {(W - pw) / 2, (H - ph) / 2, pw, ph};
  const float x = l.panel.x + 12, iw = pw - 24, y = l.panel.y;
  l.close = {l.panel.x + pw - 92, y + 8, 80, 34};
  const float lvw = iw * 0.19f, tw = (iw - lvw - 24.0f) / 4.0f;
  for (int i = 0; i < 4; ++i) l.tab[i] = {x + static_cast<float>(i) * (tw + 6), y + 50, tw, 36};
  l.level = {x + iw - lvw, y + 50, lvw, 36};
  l.input = {x, y + 96, iw * 0.70f, 42};
  l.action = {x + iw * 0.72f, y + 96, iw * 0.28f, 42};
  l.result = {x, y + 148, iw, ph - 160};
  for (int i = 0; i < 4; ++i) l.opt[i] = {x + 8, l.result.y + 118 + 44.0f * static_cast<float>(i), iw - 16, 38};
  return l;
}

std::string placeholder() {
  switch (g_tab) {
    case 0: return "Hinglish mein likho jo English mein bolna hai (e.g. mujhe diamond chahiye), phir 'Teach me' dabao.\nYa apni English likho, mistakes theek kar dunga.";
    case 1: return "Koi bhi word likho - English ya Hinglish (e.g. 'brave' ya 'khushi'). Meaning, pronunciation, examples, synonyms sab milega.";
    case 2: return "'New question' dabao. Aapke level ka ek chhota quiz aayega.";
    default: return "Game mein koi player English mein baat kar raha hai? 'Read chat' dabao, main Hinglish mein samjhaunga aur reply bhi bataunga.";
  }
}

void drawImpl() {
  CmdList v;
  if (g_enabled.load() && g_open.load() && !g_hide.load()) {
    pl::modmenu::HudSurfaceSize sz = pl::modmenu::getHudSurfaceSize();
    const float w = sz.width < 200.0f ? 1280.0f : sz.width, h = sz.height < 200.0f ? 720.0f : sz.height;
    const Lay l = layout(w, h);
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    std::string res, status, in, qText, qOpt[4], qWhy;
    int tab, qAns, qPick, scroll, score, total;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      tab = g_tab; res = g_res[g_tab]; status = g_status; in = g_in[g_tab < 2 ? g_tab : 0];
      qText = g_qText; qWhy = g_qWhy; qAns = g_qAns; qPick = g_qPick; scroll = g_scroll; score = g_score; total = g_total;
      for (int i = 0; i < 4; ++i) qOpt[i] = g_qOpt[i];
    }
    const bool busy = g_busy.load();
    softShadow(v, l.panel.x, l.panel.y, l.panel.w, l.panel.h, 20);
    dRect(v, l.panel.x - 3, l.panel.y - 3, l.panel.w + 6, l.panel.h + 6, 22, 0xFFF59E0Bu);
    dRect(v, l.panel.x, l.panel.y, l.panel.w, l.panel.h, 20, 0xF2141A24u);
    dRect(v, l.panel.x, l.panel.y, l.panel.w, 46, 20, 0xFF3A2A12u);
    dRect(v, l.panel.x, l.panel.y + 24, l.panel.w, 22, 0, 0xFF3A2A12u);
    dText(v, l.panel.x + 16, l.panel.y + 36, 24, 0xFFFFFFFFu, "English Tutor");
    if (total > 0) dText(v, l.panel.x + 200, l.panel.y + 36, 15, 0xFFFCD34Du, "Quiz score: " + std::to_string(score) + "/" + std::to_string(total));
    button(v, l.close, 0xFFE5484Du, "Close", 15);
    for (int i = 0; i < 4; ++i) button(v, l.tab[i], i == tab ? 0xFFF59E0Bu : 0xFF2B3446u, kTabs[i], 15);
    button(v, l.level, 0xFF3B4A8Au, kLevels[g_level], 14);
    if (tab < 2) {
      const bool typing = g_typing.load();
      dRect(v, l.input.x, l.input.y, l.input.w, l.input.h, 14, typing ? 0xFFFFFFFFu : 0xFF2B3446u);
      std::string it = in.empty() ? (tab == 0 ? "Type here (Hinglish or English)..." : "Type a word...") : in;
      if (typing && std::fmod(t, 1.0) < 0.5) it += "|";
      if (typing && it.size() > 44) it = it.substr(it.size() - 44);
      dText(v, l.input.x + 12, l.input.y + 28, 16, typing ? 0xFF1B2733u : (in.empty() ? 0xFF7E8DA0u : 0xFFFFFFFFu), fit(it, l.input.w - 24, 16));
    }
    const char *act = tab == 0 ? "Teach me" : tab == 1 ? "Meaning" : tab == 2 ? "New question" : "Read chat";
    const Rect ar = tab < 2 ? l.action : Rect{l.input.x, l.input.y, l.input.w + l.action.w + 12, l.input.h};
    button(v, ar, busy ? 0xFF4A5A66u : 0xFF16A394u, busy ? "Thinking..." : act, 18);
    dRect(v, l.result.x, l.result.y, l.result.w, l.result.h, 16, 0xFF1B2332u);
    if (tab == 2 && !qText.empty()) {
      const auto q = wrapText(qText, l.result.w - 28, 19);
      for (size_t i = 0; i < q.size() && i < 4; ++i) dText(v, l.result.x + 14, l.result.y + 28 + 26.0f * static_cast<float>(i), 19, 0xFFFFFFFFu, q[i].text);
      for (int i = 0; i < 4; ++i) {
        uint32_t col = 0xFF2B3446u;
        if (qPick >= 0) { if (i == qAns) col = 0xFF1F7A4Du; else if (i == qPick) col = 0xFF9B2C35u; }
        dRect(v, l.opt[i].x, l.opt[i].y, l.opt[i].w, l.opt[i].h, 12, col);
        dText(v, l.opt[i].x + 14, l.opt[i].y + 26, 17, 0xFFFFFFFFu, fit(std::string(1, static_cast<char>('A' + i)) + ")  " + qOpt[i], l.opt[i].w - 28, 17));
      }
      if (qPick >= 0) {
        dText(v, l.result.x + 14, l.opt[3].y + 62, 18, qPick == qAns ? 0xFF86EFACu : 0xFFFCA5A5u, qPick == qAns ? "Sahi jawab!" : std::string("Galat. Sahi answer: ") + static_cast<char>('A' + qAns));
        const auto wy = wrapText(qWhy, l.result.w - 28, 15);
        for (size_t i = 0; i < wy.size() && i < 3; ++i) dText(v, l.result.x + 14, l.opt[3].y + 86 + 20.0f * static_cast<float>(i), 15, 0xFFB8C7D6u, wy[i].text);
      }
    } else {
      const bool empty = res.empty();
      const auto lines = wrapText(empty ? (status.empty() ? placeholder() : status) : res, l.result.w - 28, 17);
      const int vis = static_cast<int>((l.result.h - 18) / 24.0f);
      const int maxScroll = std::max(0, static_cast<int>(lines.size()) - vis);
      const int sc = std::clamp(scroll, 0, maxScroll);
      for (int i = 0; i < vis && sc + i < static_cast<int>(lines.size()); ++i) {
        const Line &ln = lines[static_cast<size_t>(sc + i)];
        const float y = l.result.y + 28 + 24.0f * static_cast<float>(i);
        if (empty) { dText(v, l.result.x + 14, y, 17, 0xFF9FB0C3u, ln.text); continue; }
        if (ln.label > 0 && ln.label <= ln.text.size()) {
          dText(v, l.result.x + 14, y, 17, 0xFFFBBF24u, ln.text.substr(0, ln.label));
          dText(v, l.result.x + 14 + static_cast<float>(ln.label) * 17 * 0.52f + 6, y, 17, 0xFFFFFFFFu, ln.text.substr(ln.label));
        } else {
          dText(v, l.result.x + 14, y, 17, 0xFFFFFFFFu, ln.text);
        }
      }
      if (maxScroll > 0) {
        const float bh = std::max(24.0f, (l.result.h - 16) * static_cast<float>(vis) / static_cast<float>(lines.size()));
        const float by = l.result.y + 8 + (l.result.h - 16 - bh) * static_cast<float>(sc) / static_cast<float>(maxScroll);
        dRect(v, l.result.x + l.result.w - 8, by, 4, bh, 2, 0x88FFFFFFu);
      }
    }
    if (busy)
      for (int i = 0; i < 3; ++i) {
        const float k = static_cast<float>(std::fmod(t * 2.0 + i * 0.33, 1.0));
        dCircle(v, l.result.x + l.result.w - 60 + static_cast<float>(i) * 18, l.result.y + 22 - std::sin(k * 3.14159f) * 7, 5, 0xFFF59E0Bu);
      }
  }
  pl::modmenu::submitDrawCommands(kModuleId, v);
}

void draw() {
  try { drawImpl(); } catch (...) { pl::modmenu::submitDrawCommands(kModuleId, {}); }
}

void setStatus(const std::string &s) {
  { std::lock_guard<std::mutex> lock(g_mutex); g_status = s; }
  draw();
}

// Plain text answer from Gemini, or an error message.
bool askGemini(const std::string &key, const std::string &prompt, const std::string &imageB64, std::string &out, std::string &err) {
  std::string parts = "{\"text\":\"" + jsonEscape(prompt) + "\"}";
  if (!imageB64.empty()) parts += ",{\"inline_data\":{\"mime_type\":\"image/jpeg\",\"data\":\"" + imageB64 + "\"}}";
  const std::string body = "{\"contents\":[{\"parts\":[" + parts + "]}],\"generationConfig\":{\"temperature\":0.7}}";
  const HttpResult r = httpPost(std::string("https://generativelanguage.googleapis.com/v1beta/models/") + kModel + ":generateContent",
                                {{"Content-Type", "application/json"}, {"x-goog-api-key", key}}, body);
  if (!r.error.empty()) { err = r.error + ". Internet check karo."; return false; }
  if (r.status == 400 || r.status == 401 || r.status == 403) { err = "Gemini key mein problem (error " + std::to_string(r.status) + "). Menu mein key check karo."; return false; }
  if (r.status == 404) { err = "AI model nahi mila (error 404). Mod update chahiye."; return false; }
  if (r.status == 429) { err = "Bahut zyada requests. Thodi der ruko aur dobara try karo."; return false; }
  if (r.status < 200 || r.status >= 300) { err = "Server error " + std::to_string(r.status) + ". Dobara try karo."; return false; }
  size_t p = r.body.find("\"text\"");
  if (p == std::string::npos) { err = "AI ne kuch nahi bheja. Dobara try karo."; return false; }
  p += 6;
  while (p < r.body.size() && (r.body[p] == ' ' || r.body[p] == ':')) ++p;
  out = readJsonString(r.body, p);
  // plain-text panel: drop markdown marks
  out.erase(std::remove(out.begin(), out.end(), '*'), out.end());
  out.erase(std::remove(out.begin(), out.end(), '#'), out.end());
  out = trim(out);
  return !out.empty();
}

std::string rules() {
  return std::string("You are a kind English teacher for a Hindi speaker who is playing Minecraft. ") + kLevelText[g_level] +
         ". Explain in simple Hinglish (Hindi written in English/Roman letters, NEVER Devanagari). Plain text only: no markdown, no asterisks, no bullet symbols. "
         "Use EXACTLY the labels given, each on its own line. Keep it compact.";
}

void parseQuiz(const std::string &t) {
  std::string q, opt[4], why;
  int ans = -1;
  size_t start = 0;
  while (start < t.size()) {
    size_t nl = t.find('\n', start);
    if (nl == std::string::npos) nl = t.size();
    const std::string ln = trim(t.substr(start, nl - start));
    start = nl + 1;
    if (ln.rfind("Q:", 0) == 0) q = trim(ln.substr(2));
    else if (ln.size() > 2 && ln[1] == ')' && ln[0] >= 'A' && ln[0] <= 'D') opt[ln[0] - 'A'] = trim(ln.substr(2));
    else if (ln.rfind("ANSWER:", 0) == 0) { const std::string a = trim(ln.substr(7)); if (!a.empty() && a[0] >= 'A' && a[0] <= 'D') ans = a[0] - 'A'; }
    else if (ln.rfind("WHY:", 0) == 0) why = trim(ln.substr(4));
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  if (q.empty() || ans < 0 || opt[0].empty() || opt[1].empty()) { g_qText.clear(); g_status = "Question samajh nahi aaya. Dobara 'New question' dabao."; return; }
  g_qText = q; g_qWhy = why; g_qAns = ans; g_qPick = -1;
  for (int i = 0; i < 4; ++i) g_qOpt[i] = opt[i];
  g_status.clear();
}

void run() {
  if (g_busy.exchange(true)) return;
  std::string key, in;
  int tab, level;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    key = trim(g_key); tab = g_tab; level = g_level; in = trim(g_in[tab < 2 ? tab : 0]);
  }
  (void)level;
  if (key.empty()) { setStatus("Pehle free Gemini key daalo: Mod menu > English Tutor > key (aistudio.google.com/apikey)."); g_busy = false; return; }
  if (tab < 2 && in.empty()) { setStatus(tab == 0 ? "Pehle kuch likho, phir Teach me dabao." : "Pehle ek word likho."); g_busy = false; return; }
  { std::lock_guard<std::mutex> lock(g_mutex); g_scroll = 0; g_res[tab].clear(); g_status = "Soch raha hu..."; }
  draw();
  std::lock_guard<std::mutex> wl(g_mutex);
  g_workers.emplace_back([=]() {
    std::string prompt, img;
    if (tab == 0) {
      prompt = rules() + "\nThe student wrote: \"" + in + "\"\nIf it is Hinglish/Hindi, give the best natural English. If it is English with mistakes, correct it. Format:\n"
               "English: <natural English sentence>\nEasy version: <simpler English, same meaning>\nMatlab: <Hinglish explanation of how the sentence is built>\n"
               "Tip: <one grammar or vocabulary tip>\nBolna kaise hai: <how to pronounce the hard words, in Roman letters>\nGame example: <one similar sentence using Minecraft words>\n"
               "Other ways: <2 other ways to say it, one casual and one polite>";
    } else if (tab == 1) {
      prompt = rules() + "\nThe student looks up this word or phrase: \"" + in + "\"\nIf it is a Hinglish/Hindi word, give the best English word(s) for it first. Format:\n"
               "Word: <English word>\nType: <noun/verb/adjective...>\nBolna kaise hai: <pronunciation respelling in Roman letters, with syllables>\nMeaning: <simple English meaning>\nMatlab: <meaning in Hinglish>\n"
               "Example 1: <English sentence> = <Hinglish meaning>\nExample 2: <English sentence> = <Hinglish meaning>\nSynonyms: <3-5 words>\nOpposite: <1-3 words>\n"
               "Word family: <related forms like noun/verb/adverb>\nYaad rakhne ka trick: <a fun memory trick>\nGalti jo log karte hain: <a common mistake>\n"
               "Advanced: <collocations, idioms or origin - only if useful>";
    } else if (tab == 2) {
      static const char *topics[] = {"grammar (tenses)", "vocabulary meaning", "prepositions", "sentence correction", "opposite words", "everyday conversation", "Minecraft game words", "articles a/an/the"};
      const int pick = static_cast<int>(std::chrono::steady_clock::now().time_since_epoch().count() % 8);
      prompt = rules() + "\nCreate ONE multiple-choice English quiz question about " + topics[pick] +
               ". Make the wrong options believable. Format exactly:\nQ: <question>\nA) <option>\nB) <option>\nC) <option>\nD) <option>\nANSWER: <letter>\nWHY: <short Hinglish explanation>";
    } else {
      prompt = rules() + "\nThis is a Minecraft screenshot. Read the newest 2-3 in-game chat messages. For each message use this format:\n"
               "Message: <what the player wrote>\nMatlab: <meaning in Hinglish>\nNaye words: <hard words with Hinglish meaning>\nReply idea: <a short English reply> = <Hinglish meaning>\n"
               "If no chat is visible write: Chat nahi dikh raha. Chat kholo ya message aane ka wait karo.";
      bool ok = false;
      if (installSwapHook()) {
        g_hide = true;
        draw();
        std::this_thread::sleep_for(std::chrono::milliseconds(260));
        g_capDone = false; g_capFail = false; g_capReq = true;
        for (int i = 0; i < 150 && !g_capDone.load() && !g_capFail.load() && !g_shuttingDown.load(); ++i)
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
        g_capReq = false;
        ok = g_capDone.load();
        g_hide = false;
        draw();
      }
      if (!ok) { setStatus("Game screen capture nahi ho paya is device pe."); g_busy = false; return; }
      std::lock_guard<std::mutex> lock(g_mutex);
      img = g_capB64;
    }
    std::string text, err;
    if (askGemini(key, prompt, img, text, err)) {
      if (tab == 2) parseQuiz(text);
      else { std::lock_guard<std::mutex> lock(g_mutex); g_res[tab] = text; g_status.clear(); }
    } else {
      setStatus(err);
    }
    g_busy = false;
    draw();
  });
}

void pickAnswer(int i) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_qAns < 0 || g_qPick >= 0 || g_qText.empty()) return;
    g_qPick = i;
    ++g_total;
    if (i == g_qAns) ++g_score;
  }
  saveSettings();
  draw();
}

// ---------------------------------------------------------------- input
void startTyping() { g_typing = true; pl::input::showKeyboard(); draw(); }
void stopTyping() { if (g_typing.exchange(false)) pl::input::hideKeyboard(); draw(); }

struct Touch { bool active = false; int pointer = -1, target = 0; float lastY = 0, accum = 0; } g_touch;

bool onTouch(const pl::input::TouchEvent &e) {
  if (g_shuttingDown.load() || !g_enabled.load() || !g_open.load()) return false;
  pl::modmenu::HudSurfaceSize sz = pl::modmenu::getHudSurfaceSize();
  const float w = sz.width < 200.0f ? 1280.0f : sz.width, h = sz.height < 200.0f ? 720.0f : sz.height;
  const Lay l = layout(w, h);
  const bool isDown = e.action == 0 || e.action == 5, isUp = e.action == 1 || e.action == 6;
  const int tab = g_tab;
  const Rect actionRect = tab < 2 ? l.action : Rect{l.input.x, l.input.y, l.input.w + l.action.w + 12, l.input.h};
  auto hit = [&](int t) {
    switch (t) {
      case 1: return l.close.has(e.x, e.y);
      case 2: case 3: case 4: case 5: return l.tab[t - 2].has(e.x, e.y);
      case 6: return l.level.has(e.x, e.y);
      case 7: return tab < 2 && l.input.has(e.x, e.y);
      case 8: return actionRect.has(e.x, e.y);
      case 9: return l.result.has(e.x, e.y);
      case 10: case 11: case 12: case 13: return tab == 2 && l.opt[t - 10].has(e.x, e.y);
      default: return false;
    }
  };
  if (g_touch.active) {
    if (e.pointerId != g_touch.pointer) return false;
    if (e.action == 2 && g_touch.target == 9) {
      g_touch.accum += g_touch.lastY - e.y;
      g_touch.lastY = e.y;
      const int steps = static_cast<int>(g_touch.accum / 24.0f);
      if (steps != 0) {
        g_touch.accum -= static_cast<float>(steps) * 24.0f;
        { std::lock_guard<std::mutex> lock(g_mutex); g_scroll = std::max(0, g_scroll + steps); }
        draw();
      }
      return true;
    }
    if (isUp) {
      const int t = g_touch.target;
      g_touch.active = false;
      if (t > 0 && t != 9 && hit(t)) {
        if (t == 1) { stopTyping(); g_open = false; draw(); }
        else if (t >= 2 && t <= 5) { stopTyping(); { std::lock_guard<std::mutex> lock(g_mutex); g_tab = t - 2; g_scroll = 0; } draw(); }
        else if (t == 6) { g_level = (g_level + 1) % 3; saveSettings(); draw(); }
        else if (t == 7) { if (g_typing.load()) stopTyping(); else startTyping(); }
        else if (t == 8) { stopTyping(); run(); }
        else if (t >= 10) pickAnswer(t - 10);
      }
    } else if (e.action == 3) {
      g_touch.active = false;
    }
    return true;
  }
  if (!isDown || !l.panel.has(e.x, e.y)) return false;
  int t = 0;
  for (int i = 1; i <= 13; ++i) if (hit(i)) { t = i; break; }
  g_touch = {true, e.pointerId, t, e.y, 0};
  return true;
}

void appendIn(const std::string &t) {
  std::string clean;
  for (unsigned char c : t) if (c >= 32) clean.push_back(static_cast<char>(c));
  if (clean.empty()) return;
  { std::lock_guard<std::mutex> lock(g_mutex); std::string &s = g_in[g_tab < 2 ? g_tab : 0]; if (s.size() + clean.size() > 240) return; s += clean; }
  draw();
}
bool onText(const pl::input::TextInputEvent &e) {
  if (g_shuttingDown.load() || !g_typing.load() || !g_enabled.load()) return false;
  std::string text;
  bool send = false;
  for (char c : e.text) { if (c == '\n' || c == '\r') send = true; else text.push_back(c); }
  appendIn(text);
  if (send) { stopTyping(); run(); }
  return true;
}
bool onKey(const pl::input::KeyEvent &e) {
  if (g_shuttingDown.load() || !g_typing.load() || !g_enabled.load()) return false;
  if (e.keyCode == 67) {
    if (e.isKeyDown) {
      {
        std::lock_guard<std::mutex> lock(g_mutex);
        std::string &s = g_in[g_tab < 2 ? g_tab : 0];
        size_t n = s.size();
        if (n) { --n; while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n; s.erase(n); }
      }
      draw();
    }
    return true;
  }
  if (e.keyCode == 66 || e.keyCode == 160) { if (e.isKeyDown) { stopTyping(); run(); } return true; }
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
  else if (key == "level") { g_level = std::clamp(std::atoi(v.c_str()), 0, 2); saveSettings(); draw(); }
  else if (key == "openPanel") { g_open = true; draw(); }
}

const char *kIconSvg =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 128 128'>"
    "<defs><linearGradient id='g' x1='0' y1='0' x2='1' y2='1'><stop offset='0' stop-color='#fbbf24'/><stop offset='1' stop-color='#f97316'/></linearGradient></defs>"
    "<rect width='128' height='128' rx='28' fill='url(#g)'/>"
    "<path d='M24 38 L64 44 L64 98 L24 92Z' fill='#fff'/><path d='M104 38 L64 44 L64 98 L104 92Z' fill='#fff' opacity='.92'/>"
    "<rect x='32' y='56' width='24' height='5' rx='2.5' fill='#f59e0b'/><rect x='32' y='68' width='24' height='5' rx='2.5' fill='#f59e0b'/><rect x='32' y='80' width='24' height='5' rx='2.5' fill='#f59e0b'/>"
    "<rect x='72' y='56' width='24' height='5' rx='2.5' fill='#f59e0b'/><rect x='72' y='68' width='24' height='5' rx='2.5' fill='#f59e0b'/><rect x='72' y='80' width='24' height='5' rx='2.5' fill='#f59e0b'/>"
    "<path d='M96 14 l3 8 8 3 -8 3 -3 8 -3 -8 -8 -3 8 -3z' fill='#fff'/></svg>";

} // namespace

class TutorMod {
public:
  bool load(pl::mod::ModContext &context) {
    g_vm = context.javaVm();
    g_shuttingDown = false;
    try { std::filesystem::create_directories(context.dataDir()); } catch (...) {}
    g_dataDir = context.dataDir().string();
    loadSettings();
    using pl::modmenu::ConfigType;
    const bool ok =
        pl::modmenu::ModuleBuilder(kModuleId, "English Tutor")
            .description("Learn English from Hinglish while you play: teacher, advanced dictionary, quiz and chat explainer. Needs a free Gemini key.")
            .defaultEnabled(false)
            .onToggle(onToggle)
            .config("gkey", "Gemini key (free: aistudio.google.com/apikey)", ConfigType::Text, g_key)
            .config("openPanel", "Open English Tutor", ConfigType::Button, "true")
            .config("level", "Level", ConfigType::Radio, std::to_string(g_level), "Beginner,Medium,Advanced")
            .onConfigChanged(onConfigChanged)
            .registerModule();
    (void)pl::modmenu::ButtonBuilder(kButtonId, "English Tutor")
        .moduleId(kModuleId)
        .label("Learn")
        .behavior(pl::modmenu::ButtonBehavior::Click)
        .svgIcon(kIconSvg, true)
        .onEvent([](std::string_view, pl::modmenu::ButtonEvent ev, float) {
          if (ev == pl::modmenu::ButtonEvent::Click) { g_open = !g_open.load(); if (!g_open.load()) stopTyping(); draw(); }
        })
        .registerButton();
    pl::input::registerTouchCallback(onTouch);
    pl::input::registerKeyCallback(onKey);
    pl::input::registerTextInputCallback(onText);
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
    std::vector<std::thread> w;
    { std::lock_guard<std::mutex> lock(g_mutex); w.swap(g_workers); }
    for (auto &t : w) if (t.joinable()) t.join();
    pl::modmenu::submitDrawCommands(kModuleId, {});
    pl::modmenu::unregisterModule(kModuleId);
    return true;
  }
};

namespace {
TutorMod g_mod;
}
#ifdef LEVI_SUITE
bool suite_tutor_load(pl::mod::ModContext &c) { return g_mod.load(c); }
bool suite_tutor_enable(pl::mod::ModContext &c) { return g_mod.enable(c); }
bool suite_tutor_disable(pl::mod::ModContext &c) { return g_mod.disable(c); }
bool suite_tutor_unload(pl::mod::ModContext &c) { return g_mod.unload(c); }
#else
PL_REGISTER_MOD(TutorMod, g_mod)
#endif
