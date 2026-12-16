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

#ifdef __ANDROID__
#define LEVI_ATTACH(e) g_vm->AttachCurrentThread(e, nullptr)
#else
#define LEVI_ATTACH(e) g_vm->AttachCurrentThread(reinterpret_cast<void **>(e), nullptr)
#endif

namespace {

constexpr const char *kTag = "LeviImagine";
constexpr const char *kModuleId = "ai_imagine.module";
constexpr const char *kButtonId = "ai_imagine.btn_open";
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, kTag, __VA_ARGS__)

using DrawCmd = pl::modmenu::DrawCommand;
using DrawType = pl::modmenu::DrawCommandType;
using CmdList = std::vector<DrawCmd>;

JavaVM *g_vm = nullptr;
std::mutex g_mutex;
std::vector<std::thread> g_workers;
std::atomic<bool> g_shuttingDown{false}, g_enabled{false}, g_busy{false}, g_open{false}, g_typing{false};
std::string g_dataDir, g_prompt, g_status = "Type what you want to see, then tap Make picture.";
std::string g_imgId;
int g_imgW = 0, g_imgH = 0, g_imgGen = 0;

// settings
int g_style = 0, g_size = 0;
std::string g_key;

const char *kStyles[] = {"Anime", "Realistic photo", "Pixel art", "Minecraft blocky", "Fantasy painting", "Cute chibi", "Plain"};
const char *kStyleText[] = {"anime style, vibrant, detailed, masterpiece", "ultra realistic photo, natural light, sharp focus",
                            "pixel art, 16-bit, retro game sprite", "minecraft style, blocky voxel world, cubes",
                            "fantasy digital painting, epic, dramatic light", "cute chibi kawaii illustration, pastel colors", ""};
const char *kSizes[] = {"Square", "Wide", "Tall"};
const int kSizeW[] = {640, 768, 448}, kSizeH[] = {640, 432, 768};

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
    else if (c == ' ') o += "%20";
    else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
  }
  return o;
}

void saveSettings() {
  if (g_dataDir.empty()) return;
  std::ofstream f(g_dataDir + "/settings.txt", std::ios::trunc);
  std::lock_guard<std::mutex> lock(g_mutex);
  f << "style=" << g_style << "\nsize=" << g_size << "\nkey=" << g_key << "\n";
}
void loadSettings() {
  std::ifstream f(g_dataDir + "/settings.txt");
  std::string line;
  while (std::getline(f, line)) {
    const size_t e = line.find('=');
    if (e == std::string::npos) continue;
    const std::string k = line.substr(0, e), v = line.substr(e + 1);
    if (k == "style") g_style = std::clamp(std::atoi(v.c_str()), 0, 6);
    else if (k == "size") g_size = std::clamp(std::atoi(v.c_str()), 0, 2);
    else if (k == "key") g_key = v;
  }
}

struct HttpRes { int status = 0; std::string body, error; };

HttpRes httpGet(const std::string &url, const std::vector<std::pair<std::string, std::string>> &headers) {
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
    jmethodID getCode = env->GetMethodID(cH, "getResponseCode", "()I");
    jmethodID getIn = env->GetMethodID(cH, "getInputStream", "()Ljava/io/InputStream;");
    jmethodID getErr = env->GetMethodID(cH, "getErrorStream", "()Ljava/io/InputStream;");
    jmethodID disc = env->GetMethodID(cH, "disconnect", "()V");
    if (failed("methods")) break;
    env->CallVoidMethod(conn, setM, env->NewStringUTF("GET"));
    env->CallVoidMethod(conn, setCT, 20000);
    env->CallVoidMethod(conn, setRT, 120000);
    for (const auto &h : headers)
      env->CallVoidMethod(conn, setP, env->NewStringUTF(h.first.c_str()), env->NewStringUTF(h.second.c_str()));
    if (failed("setup")) break;
    res.status = env->CallIntMethod(conn, getCode);
    if (failed("response")) break;
    jobject in = env->CallObjectMethod(conn, res.status >= 400 ? getErr : getIn);
    if (env->ExceptionCheck()) { env->ExceptionClear(); in = nullptr; }
    if (in) {
      jclass cIn = env->FindClass("java/io/InputStream");
      jmethodID rd = env->GetMethodID(cIn, "read", "([B)I");
      jmethodID cl = env->GetMethodID(cIn, "close", "()V");
      jbyteArray buf = env->NewByteArray(16384);
      std::vector<jbyte> chunk(16384);
      while (true) {
        const jint n = env->CallIntMethod(in, rd, buf);
        if (env->ExceptionCheck()) { env->ExceptionClear(); break; }
        if (n <= 0) break;
        env->GetByteArrayRegion(buf, 0, n, chunk.data());
        res.body.append(reinterpret_cast<const char *>(chunk.data()), static_cast<size_t>(n));
        if (res.body.size() > 8u * 1024u * 1024u) break;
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

struct Lay { Rect panel, image, prompt, make, typeBtn, style, size, yt, close; };
Lay layout(float W, float H) {
  Lay l;
  const float pw = std::min(W - 16.0f, 860.0f), ph = std::min(H - 16.0f, 600.0f);
  l.panel = {(W - pw) / 2, (H - ph) / 2, pw, ph};
  const float side = std::min(ph - 70.0f, pw - 250.0f);
  l.image = {l.panel.x + 12, l.panel.y + 54, side, side};
  const float cx = l.image.x + side + 12, cw = l.panel.x + pw - 12 - cx;
  l.prompt = {cx, l.panel.y + 54, cw, 96};
  l.typeBtn = {cx, l.panel.y + 160, cw, 40};
  l.make = {cx, l.panel.y + 208, cw, 44};
  l.style = {cx, l.panel.y + 262, cw, 40};
  l.size = {cx, l.panel.y + 310, cw, 40};
  l.yt = {cx, l.panel.y + 358, cw, 40};
  l.close = {l.panel.x + pw - 96, l.panel.y + 8, 86, 36};
  return l;
}

void draw() {
  CmdList v;
  if (g_enabled.load() && g_open.load()) {
    const float W = 1280.0f, H = 720.0f;
    pl::modmenu::HudSurfaceSize sz = pl::modmenu::getHudSurfaceSize();
    const float w = sz.width < 200.0f ? W : sz.width, h = sz.height < 200.0f ? H : sz.height;
    const Lay l = layout(w, h);
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    softShadow(v, l.panel.x, l.panel.y, l.panel.w, l.panel.h, 20);
    dRect(v, l.panel.x - 3, l.panel.y - 3, l.panel.w + 6, l.panel.h + 6, 22, 0xFFB69CF0u);
    dRect(v, l.panel.x, l.panel.y, l.panel.w, l.panel.h, 20, 0xF2F4EEFFu);
    dRect(v, l.panel.x, l.panel.y, l.panel.w, 46, 20, 0xFFE3D8FBu);
    dRect(v, l.panel.x, l.panel.y + 24, l.panel.w, 22, 0, 0xFFE3D8FBu);
    dText(v, l.panel.x + 16, l.panel.y + 36, 24, 0xFF5B4B8Au, "AI Imagine");
    button(v, l.close, 0xFFE5484Du, "Close", 16);
    dRect(v, l.image.x, l.image.y, l.image.w, l.image.h, 14, 0xFFDCD3F2u);
    std::string id, status, prompt;
    int iw, ih;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      id = g_imgId; iw = g_imgW; ih = g_imgH; status = g_status; prompt = g_prompt;
    }
    if (!id.empty() && iw > 0 && ih > 0) {
      const float sc = std::min(l.image.w / static_cast<float>(iw), l.image.h / static_cast<float>(ih));
      DrawCmd c;
      c.type = DrawType::Image;
      c.w = static_cast<float>(iw) * sc;
      c.h = static_cast<float>(ih) * sc;
      c.x = l.image.x + (l.image.w - c.w) / 2;
      c.y = l.image.y + (l.image.h - c.h) / 2;
      c.color = 0xFFFFFFFFu;
      c.imageId = id;
      v.push_back(std::move(c));
    } else {
      dText(v, l.image.x + l.image.w / 2, l.image.y + l.image.h / 2, 20, 0xFF7B6BA8u, "Your picture shows here", -2.0f);
    }
    if (g_busy.load()) { // spinner dots
      for (int i = 0; i < 3; ++i) {
        const float k = static_cast<float>(std::fmod(t * 2.0 + i * 0.33, 1.0));
        dCircle(v, l.image.x + l.image.w / 2 + static_cast<float>(i - 1) * 26, l.image.y + l.image.h - 30 - std::sin(k * 3.14159f) * 12, 7, 0xFF8B5CF6u);
      }
    }
    dRect(v, l.prompt.x, l.prompt.y, l.prompt.w, l.prompt.h, 12, g_typing.load() ? 0xFFFFFFFFu : 0xFFEDE7FAu);
    std::string pt = prompt.empty() ? "Tap 'Type prompt' (e.g. a castle on a floating island)" : prompt;
    if (g_typing.load() && std::fmod(t, 1.0) < 0.5) pt += "|";
    // simple wrap
    size_t per = std::max<size_t>(12, static_cast<size_t>(l.prompt.w / 9.5f));
    float ty = l.prompt.y + 24;
    for (size_t p = 0; p < pt.size() && ty < l.prompt.y + l.prompt.h - 4; p += per, ty += 22)
      dText(v, l.prompt.x + 10, ty, 17, prompt.empty() ? 0xFF9A8FC0u : 0xFF3A2A4Eu, pt.substr(p, per));
    button(v, l.typeBtn, 0xFF8B5CF6u, g_typing.load() ? "Done typing" : "Type prompt", 17);
    button(v, l.make, g_busy.load() ? 0xFFB5A8D8u : 0xFFEC4899u, g_busy.load() ? "Painting..." : "Make picture", 19);
    button(v, l.style, 0xFF7C6FC4u, std::string("Style: ") + kStyles[g_style], 15);
    button(v, l.size, 0xFF7C6FC4u, std::string("Shape: ") + kSizes[g_size], 15);
    button(v, l.yt, 0xFFE5484Du, "Search on YouTube", 15);
    std::string st = status;
    size_t per2 = std::max<size_t>(14, static_cast<size_t>(l.prompt.w / 8.5f));
    float sy = l.panel.y + 420;
    for (size_t p = 0; p < st.size() && sy < l.panel.y + l.panel.h - 8; p += per2, sy += 20)
      dText(v, l.prompt.x, sy, 15, 0xFF5B4B8Au, st.substr(p, per2));
  }
  pl::modmenu::submitDrawCommands(kModuleId, v);
}

// ---------------------------------------------------------------- generating
void setStatus(const std::string &s) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_status = s;
}

void generate() {
  if (g_busy.exchange(true)) return;
  std::string prompt, key;
  int style, size;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    prompt = trim(g_prompt);
    key = trim(g_key);
    style = g_style;
    size = g_size;
  }
  if (prompt.empty()) {
    setStatus("Type a prompt first.");
    g_busy = false;
    draw();
    return;
  }
  setStatus("Painting your picture... (10-40 sec)");
  draw();
  std::lock_guard<std::mutex> wl(g_mutex);
  g_workers.emplace_back([=]() {
    std::string full = prompt;
    if (kStyleText[style][0]) full += ", " + std::string(kStyleText[style]);
    const int seed = static_cast<int>(std::chrono::steady_clock::now().time_since_epoch().count() % 1000000);
    std::string url;
    std::vector<std::pair<std::string, std::string>> hdr = {{"Accept", "image/*"}};
    const std::string params = "?width=" + std::to_string(kSizeW[size]) + "&height=" + std::to_string(kSizeH[size]) +
                               "&nologo=true&seed=" + std::to_string(seed);
    if (key.empty()) {
      url = "https://image.pollinations.ai/prompt/" + urlEncode(full) + params;
    } else {
      url = "https://gen.pollinations.ai/image/" + urlEncode(full) + params;
      hdr.push_back({"Authorization", "Bearer " + key});
    }
    HttpRes r = httpGet(url, hdr);
    std::string msg;
    bool ok = false;
    if (!r.error.empty()) {
      msg = r.error + ". Check your internet.";
    } else if (r.status == 429) {
      msg = "Too many requests. Wait ~20 seconds and try again.";
    } else if (r.status == 401 || r.status == 403) {
      msg = "The free service asked for a key (error " + std::to_string(r.status) + "). Get a free key at auth.pollinations.ai and paste it in the AI Imagine menu.";
    } else if (r.status < 200 || r.status >= 300) {
      msg = "Server error " + std::to_string(r.status) + ". Try again in a bit.";
    } else {
      int w = 0, h = 0, comp = 0;
      unsigned char *raw = stbi_load_from_memory(reinterpret_cast<const unsigned char *>(r.body.data()), static_cast<int>(r.body.size()), &w, &h, &comp, 4);
      if (!raw) {
        msg = "Got a reply, but it was not a picture. Try again.";
      } else {
        std::vector<unsigned char> px(raw, raw + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
        stbi_image_free(raw);
        const std::string id = "ai_imagine.img." + std::to_string(++g_imgGen);
        if (pl::modmenu::registerImage(id, px, w, h)) {
          std::lock_guard<std::mutex> lock(g_mutex);
          g_imgId = id; g_imgW = w; g_imgH = h;
          ok = true;
        } else {
          msg = "Couldn't show the picture.";
        }
      }
    }
    setStatus(ok ? "Done! Tap Make picture again for a new one." : msg);
    g_busy = false;
    draw();
  });
}

// ---------------------------------------------------------------- input
void startTyping() { g_typing = true; pl::input::showKeyboard(); draw(); }
void stopTyping() { if (g_typing.exchange(false)) pl::input::hideKeyboard(); draw(); }

struct Touch { bool active = false; int pointer = -1, target = 0; } g_touch;

// Opens YouTube (app or browser) with the prompt as the search text. Leaves the game, so the user must come back.
void openYoutube() {
  std::string q;
  { std::lock_guard<std::mutex> lock(g_mutex); q = g_prompt; }
  const std::string url = "https://www.youtube.com/results?search_query=" + urlEncode(q.empty() ? std::string("minecraft") : q);
  std::thread([url]() {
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
      jclass uric = env->FindClass("android/net/Uri");
      jmethodID parse = env->GetStaticMethodID(uric, "parse", "(Ljava/lang/String;)Landroid/net/Uri;"); clr();
      jobject uri = env->CallStaticObjectMethod(uric, parse, env->NewStringUTF(url.c_str())); clr();
      jclass ic = env->FindClass("android/content/Intent");
      jmethodID ictor = env->GetMethodID(ic, "<init>", "(Ljava/lang/String;Landroid/net/Uri;)V");
      jmethodID addF = env->GetMethodID(ic, "addFlags", "(I)Landroid/content/Intent;"); clr();
      if (!uri || !ictor || !addF) break;
      jobject in = env->NewObject(ic, ictor, env->NewStringUTF("android.intent.action.VIEW"), uri); clr();
      if (!in) break;
      env->CallObjectMethod(in, addF, 0x10000000); clr();
      jclass appc = env->GetObjectClass(app);
      jmethodID sa = env->GetMethodID(appc, "startActivity", "(Landroid/content/Intent;)V"); clr();
      if (sa) env->CallVoidMethod(app, sa, in);
      clr();
    } while (false);
    env->PopLocalFrame(nullptr);
    if (at) g_vm->DetachCurrentThread();
  }).detach();
}

bool onTouch(const pl::input::TouchEvent &e) {
  if (g_shuttingDown.load() || !g_enabled.load() || !g_open.load()) return false;
  pl::modmenu::HudSurfaceSize sz = pl::modmenu::getHudSurfaceSize();
  const float w = sz.width < 200.0f ? 1280.0f : sz.width, h = sz.height < 200.0f ? 720.0f : sz.height;
  const Lay l = layout(w, h);
  const bool isDown = e.action == 0 || e.action == 5, isUp = e.action == 1 || e.action == 6;
  if (g_touch.active) {
    if (e.pointerId != g_touch.pointer) return false;
    if (isUp) {
      const int t = g_touch.target;
      g_touch.active = false;
      if (t == 1 && l.close.has(e.x, e.y)) { stopTyping(); g_open = false; draw(); }
      else if (t == 2 && l.typeBtn.has(e.x, e.y)) { if (g_typing.load()) stopTyping(); else startTyping(); }
      else if (t == 3 && l.make.has(e.x, e.y)) { stopTyping(); generate(); }
      else if (t == 4 && l.style.has(e.x, e.y)) { g_style = (g_style + 1) % 7; saveSettings(); draw(); }
      else if (t == 5 && l.size.has(e.x, e.y)) { g_size = (g_size + 1) % 3; saveSettings(); draw(); }
      else if (t == 6 && l.prompt.has(e.x, e.y)) startTyping();
      else if (t == 7 && l.yt.has(e.x, e.y)) { stopTyping(); openYoutube(); }
    } else if (e.action == 3) {
      g_touch.active = false;
    }
    return true;
  }
  if (!isDown || !l.panel.has(e.x, e.y)) return false;
  int t = 0;
  if (l.close.has(e.x, e.y)) t = 1;
  else if (l.typeBtn.has(e.x, e.y)) t = 2;
  else if (l.make.has(e.x, e.y)) t = 3;
  else if (l.style.has(e.x, e.y)) t = 4;
  else if (l.size.has(e.x, e.y)) t = 5;
  else if (l.yt.has(e.x, e.y)) t = 7;
  else if (l.prompt.has(e.x, e.y)) t = 6;
  g_touch = {true, e.pointerId, t};
  return true;
}

void appendPrompt(const std::string &t) {
  std::string clean;
  for (unsigned char c : t) if (c >= 32) clean.push_back(static_cast<char>(c));
  if (clean.empty()) return;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_prompt.size() + clean.size() > 400) return;
    g_prompt += clean;
  }
  draw();
}
bool onText(const pl::input::TextInputEvent &e) {
  if (g_shuttingDown.load() || !g_typing.load() || !g_enabled.load()) return false;
  std::string text;
  bool send = false;
  for (char c : e.text) { if (c == '\n' || c == '\r') send = true; else text.push_back(c); }
  appendPrompt(text);
  if (send) { stopTyping(); generate(); }
  return true;
}
bool onKey(const pl::input::KeyEvent &e) {
  if (g_shuttingDown.load() || !g_typing.load() || !g_enabled.load()) return false;
  if (e.keyCode == 67) {
    if (e.isKeyDown) {
      {
        std::lock_guard<std::mutex> lock(g_mutex);
        size_t n = g_prompt.size();
        if (n) {
          --n;
          while (n > 0 && (static_cast<unsigned char>(g_prompt[n]) & 0xC0) == 0x80) --n;
          g_prompt.erase(n);
        }
      }
      draw();
    }
    return true;
  }
  if (e.keyCode == 66 || e.keyCode == 160) { if (e.isKeyDown) { stopTyping(); generate(); } return true; }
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
  if (key == "prompt") {
    { std::lock_guard<std::mutex> lock(g_mutex); g_prompt = std::string(value); }
    draw();
  } else if (key == "style") {
    g_style = std::clamp(std::atoi(std::string(value).c_str()), 0, 6);
    saveSettings();
  } else if (key == "size") {
    g_size = std::clamp(std::atoi(std::string(value).c_str()), 0, 2);
    saveSettings();
  } else if (key == "pkey") {
    { std::lock_guard<std::mutex> lock(g_mutex); g_key = std::string(value); }
    saveSettings();
  } else if (key == "make") {
    g_open = true;
    generate();
  } else if (key == "openPanel") {
    g_open = true;
    draw();
  }
}

// App icon (also used as the on-screen button): a paint brush + sparkles on a violet tile.
const char *kIconSvg =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 128 128'>"
    "<defs><linearGradient id='g' x1='0' y1='0' x2='1' y2='1'><stop offset='0' stop-color='#a78bfa'/><stop offset='1' stop-color='#ec4899'/></linearGradient></defs>"
    "<rect width='128' height='128' rx='28' fill='url(#g)'/>"
    "<rect x='26' y='30' width='76' height='60' rx='9' fill='#fff' opacity='.95'/>"
    "<circle cx='47' cy='50' r='8' fill='#fbbf24'/>"
    "<path d='M30 86 L56 58 L72 74 L84 62 L98 86 Z' fill='#7c3aed'/>"
    "<path d='M98 22 l4 10 10 4 -10 4 -4 10 -4 -10 -10 -4 10 -4z' fill='#fff'/>"
    "<path d='M22 98 l3 7 7 3 -7 3 -3 7 -3 -7 -7 -3 7 -3z' fill='#fff' opacity='.9'/></svg>";

} // namespace

class ImagineMod {
public:
  bool load(pl::mod::ModContext &context) {
    g_vm = context.javaVm();
    g_shuttingDown = false;
    try { std::filesystem::create_directories(context.dataDir()); } catch (...) {}
    g_dataDir = context.dataDir().string();
    loadSettings();
    using pl::modmenu::ConfigType;
    const bool ok =
        pl::modmenu::ModuleBuilder(kModuleId, "AI Imagine")
            .description("Make pictures with AI. Switch ON, then tap the AI Imagine icon (or 'Open panel'). Free, no key needed.")
            .defaultEnabled(false)
            .onToggle(onToggle)
            .config("prompt", "What should I draw?", ConfigType::Text, "")
            .config("make", "Make picture now", ConfigType::Button, "true")
            .config("openPanel", "Open the picture panel", ConfigType::Button, "true")
            .config("style", "Style", ConfigType::Radio, std::to_string(g_style),
                    "Anime,Realistic photo,Pixel art,Minecraft blocky,Fantasy painting,Cute chibi,Plain")
            .config("size", "Shape", ConfigType::Radio, std::to_string(g_size), "Square,Wide,Tall")
            .onConfigChanged(onConfigChanged)
            .registerModule();
    (void)pl::modmenu::ButtonBuilder(kButtonId, "AI Imagine")
        .moduleId(kModuleId)
        .label("Imagine")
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
ImagineMod g_mod;
}
#ifdef LEVI_SUITE
bool suite_imagine_load(pl::mod::ModContext &c) { return g_mod.load(c); }
bool suite_imagine_enable(pl::mod::ModContext &c) { return g_mod.enable(c); }
bool suite_imagine_disable(pl::mod::ModContext &c) { return g_mod.disable(c); }
bool suite_imagine_unload(pl::mod::ModContext &c) { return g_mod.unload(c); }
#else
PL_REGISTER_MOD(ImagineMod, g_mod)
#endif
