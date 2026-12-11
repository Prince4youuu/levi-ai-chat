// AI Chat - a LeviLauncher (Android) native module.
// Adds an "AI Chat" module to the in-game Levi menu: toggle it on/off, pick
// Claude or ChatGPT, type a message, tap Send, and the conversation is drawn
// on the game HUD.

#include <android/log.h>
#include <jni.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <chrono>
#include <cmath>
#include <functional>
#include <thread>
#include <utility>
#include <vector>

#include <pl/Mod.hpp>
#include <pl/ModMenu.hpp>

namespace {

constexpr const char *kTag = "LeviAiChat";
constexpr const char *kModuleId = "ai_chat.module";        // chat screen
constexpr const char *kSettingsId = "ai_chat.settings";    // settings screen (API key etc.)

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, kTag, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, kTag, __VA_ARGS__)

// ---------------------------------------------------------------------------
// Settings (typed by the player in the menu, saved to the mod's data folder)
// ---------------------------------------------------------------------------

struct Settings {
  int provider = 0; // 0 = Claude, 1 = ChatGPT, 2 = Groq (free), 3 = Gemini (free)
  std::string apiKey;
  std::string model; // empty = default for the provider
  std::string persona =
      "You are a fun, friendly Minecraft buddy chatting with a player inside "
      "the game. Keep replies short (1-3 sentences), playful, and helpful. "
      "Use plain text, no markdown.";
  int textSize = 16;
  int posX = 0;
  int posY = 65;
  int maxLines = 8;
  bool showHud = true;
  bool speak = false; // read replies out loud (phone's built-in voice)
  bool companion = true; // show the ghost friend
  int voicePitch = 100;  // percent
  int voiceRate = 100;   // percent
};

struct ChatLine {
  bool fromUser;
  std::string text;
};

std::mutex g_mutex;
Settings g_settings;
std::string g_pendingMessage;                      // text box contents
std::vector<ChatLine> g_display;                   // what the HUD shows
std::vector<std::pair<std::string, std::string>> g_convo; // role, text (API)
std::string g_status;                              // "Thinking..." etc.
std::atomic<bool> g_enabled{false};
std::atomic<bool> g_busy{false};
std::atomic<bool> g_shuttingDown{false};
JavaVM *g_vm = nullptr;
std::string g_settingsPath;
std::vector<std::thread> g_workers;
std::thread g_ticker;

const char *kDefaultClaudeModel = "claude-haiku-5-5";
const char *kDefaultOpenAiModel = "gpt-4o-mini";
const char *kDefaultGroqModel = "llama-3.3-70b-versatile";
const char *kDefaultGeminiModel = "gemini-3.6-flash";

// ---------------------------------------------------------------------------
// Tiny helpers: JSON escape / extract, settings file
// ---------------------------------------------------------------------------

std::string jsonEscape(std::string_view in) {
  std::string out;
  out.reserve(in.size() + 8);
  for (unsigned char c : in) {
    switch (c) {
    case '"': out += "\\\""; break;
    case '\\': out += "\\\\"; break;
    case '\n': out += "\\n"; break;
    case '\r': out += "\\r"; break;
    case '\t': out += "\\t"; break;
    default:
      if (c < 0x20) {
        static const char *hex = "0123456789abcdef";
        out += "\\u00";
        out += hex[(c >> 4) & 0xF];
        out += hex[c & 0xF];
      } else {
        out += static_cast<char>(c);
      }
    }
  }
  return out;
}

void appendUtf8(std::string &out, uint32_t cp) {
  if (cp < 0x80) {
    out += static_cast<char>(cp);
  } else if (cp < 0x800) {
    out += static_cast<char>(0xC0 | (cp >> 6));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += static_cast<char>(0xE0 | (cp >> 12));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (cp >> 18));
    out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  }
}

bool parseHex4(const std::string &s, size_t pos, uint32_t &value) {
  if (pos + 4 > s.size()) return false;
  value = 0;
  for (size_t i = 0; i < 4; ++i) {
    const char c = s[pos + i];
    value <<= 4;
    if (c >= '0' && c <= '9') value |= static_cast<uint32_t>(c - '0');
    else if (c >= 'a' && c <= 'f') value |= static_cast<uint32_t>(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F') value |= static_cast<uint32_t>(c - 'A' + 10);
    else return false;
  }
  return true;
}

// Finds `"key" : "string value"` and returns the decoded string.
// Skips occurrences of the key that are not followed by ':' and a string.
bool extractJsonString(const std::string &json, const std::string &key,
                       std::string &result) {
  const std::string needle = "\"" + key + "\"";
  size_t pos = 0;
  while ((pos = json.find(needle, pos)) != std::string::npos) {
    size_t i = pos + needle.size();
    pos = i;
    while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
    if (i >= json.size() || json[i] != ':') continue;
    ++i;
    while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
    if (i >= json.size() || json[i] != '"') continue;
    ++i;
    std::string out;
    while (i < json.size()) {
      const char c = json[i];
      if (c == '"') {
        result = std::move(out);
        return true;
      }
      if (c == '\\' && i + 1 < json.size()) {
        const char n = json[i + 1];
        i += 2;
        switch (n) {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': out += '\r'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case '/': out += '/'; break;
        case '\\': out += '\\'; break;
        case '"': out += '"'; break;
        case 'u': {
          uint32_t cp = 0;
          if (!parseHex4(json, i, cp)) break;
          i += 4;
          if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 <= json.size() &&
              json[i] == '\\' && json[i + 1] == 'u') {
            uint32_t low = 0;
            if (parseHex4(json, i + 2, low) && low >= 0xDC00 && low <= 0xDFFF) {
              cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
              i += 6;
            }
          }
          appendUtf8(out, cp);
          break;
        }
        default: out += n; break;
        }
        continue;
      }
      out += c;
      ++i;
    }
    return false;
  }
  return false;
}

int toInt(std::string_view v, int fallback) {
  const std::string s(v);
  char *end = nullptr;
  const long n = std::strtol(s.c_str(), &end, 10);
  if (end == s.c_str()) return fallback;
  return static_cast<int>(n);
}

bool toBool(std::string_view v, bool fallback) {
  if (v == "true" || v == "1") return true;
  if (v == "false" || v == "0") return false;
  return fallback;
}

std::string trim(std::string s) {
  const auto notSpace = [](unsigned char c) { return !std::isspace(c); };
  s.erase(s.begin(), std::find_if(s.begin(), s.end(), notSpace));
  s.erase(std::find_if(s.rbegin(), s.rend(), notSpace).base(), s.end());
  return s;
}

// Settings file: one "key=value" per line; newlines in values stored as \n.
std::string encodeLine(const std::string &v) {
  std::string o;
  for (char c : v) {
    if (c == '\n') o += "\\n";
    else if (c == '\\') o += "\\\\";
    else if (c != '\r') o += c;
  }
  return o;
}

std::string decodeLine(const std::string &v) {
  std::string o;
  for (size_t i = 0; i < v.size(); ++i) {
    if (v[i] == '\\' && i + 1 < v.size()) {
      o += (v[i + 1] == 'n') ? '\n' : v[i + 1];
      ++i;
    } else {
      o += v[i];
    }
  }
  return o;
}

void saveSettings() {
  if (g_settingsPath.empty()) return;
  Settings s;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    s = g_settings;
  }
  std::ofstream f(g_settingsPath, std::ios::trunc);
  if (!f) return;
  f << "provider=" << s.provider << "\n";
  f << "apiKey=" << encodeLine(s.apiKey) << "\n";
  f << "model=" << encodeLine(s.model) << "\n";
  f << "persona=" << encodeLine(s.persona) << "\n";
  f << "textSize=" << s.textSize << "\n";
  f << "posX=" << s.posX << "\n";
  f << "posY=" << s.posY << "\n";
  f << "maxLines=" << s.maxLines << "\n";
  f << "showHud=" << (s.showHud ? "true" : "false") << "\n";
  f << "speak=" << (s.speak ? "true" : "false") << "\n";
  f << "companion=" << (s.companion ? "true" : "false") << "\n";
  f << "voicePitch=" << s.voicePitch << "\n";
  f << "voiceRate=" << s.voiceRate << "\n";
}

void loadSettings() {
  if (g_settingsPath.empty()) return;
  std::ifstream f(g_settingsPath);
  if (!f) return;
  Settings s;
  std::string line;
  while (std::getline(f, line)) {
    const auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string k = line.substr(0, eq);
    const std::string v = decodeLine(line.substr(eq + 1));
    if (k == "provider") s.provider = std::clamp(toInt(v, 0), 0, 3);
    else if (k == "apiKey") s.apiKey = v;
    else if (k == "model") s.model = v;
    else if (k == "persona" && !v.empty()) s.persona = v;
    else if (k == "textSize") s.textSize = std::clamp(toInt(v, 16), 10, 32);
    else if (k == "posX") s.posX = std::clamp(toInt(v, 0), 0, 100);
    else if (k == "posY") s.posY = std::clamp(toInt(v, 65), 0, 100);
    else if (k == "maxLines") s.maxLines = std::clamp(toInt(v, 8), 3, 20);
    else if (k == "showHud") s.showHud = toBool(v, true);
    else if (k == "speak") s.speak = toBool(v, false);
    else if (k == "companion") s.companion = toBool(v, true);
    else if (k == "voicePitch") s.voicePitch = std::clamp(toInt(v, 100), 50, 200);
    else if (k == "voiceRate") s.voiceRate = std::clamp(toInt(v, 100), 50, 200);
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  g_settings = s;
}

// ---------------------------------------------------------------------------
// HTTPS POST through Android's built-in HttpURLConnection (via JNI)
// ---------------------------------------------------------------------------

struct HttpResult {
  int status = -1;
  std::string body;
  std::string error;
};

HttpResult httpPost(const std::string &url,
                    const std::vector<std::pair<std::string, std::string>> &headers,
                    const std::string &body) {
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
    if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) {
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

    env->CallVoidMethod(conn, setMethod, env->NewStringUTF("POST"));
    env->CallVoidMethod(conn, setConnTimeout, 15000);
    env->CallVoidMethod(conn, setReadTimeout, 60000);
    env->CallVoidMethod(conn, setDoOutput, JNI_TRUE);
    if (failed("setup")) break;
    for (const auto &h : headers) {
      env->CallVoidMethod(conn, setProp, env->NewStringUTF(h.first.c_str()),
                          env->NewStringUTF(h.second.c_str()));
    }
    if (failed("headers")) break;

    // Write the request body (raw UTF-8 bytes).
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

// ---------------------------------------------------------------------------
// HUD drawing
// ---------------------------------------------------------------------------

std::vector<std::string> wrapText(const std::string &text, size_t maxChars) {
  std::vector<std::string> lines;
  std::string current;
  auto flush = [&]() {
    lines.push_back(current);
    current.clear();
  };
  size_t i = 0;
  while (i < text.size()) {
    if (text[i] == '\n') {
      flush();
      ++i;
      continue;
    }
    size_t j = i;
    while (j < text.size() && text[j] != ' ' && text[j] != '\n') ++j;
    std::string word = text.substr(i, j - i);
    // Count UTF-8 characters, not bytes.
    auto charCount = [](const std::string &s) {
      size_t n = 0;
      for (unsigned char c : s)
        if ((c & 0xC0) != 0x80) ++n;
      return n;
    };
    while (charCount(word) > maxChars) { // hard-split very long words
      size_t cut = 0, seen = 0;
      while (cut < word.size() && seen < maxChars) {
        ++cut;
        while (cut < word.size() && (static_cast<unsigned char>(word[cut]) & 0xC0) == 0x80) ++cut;
        ++seen;
      }
      if (!current.empty()) flush();
      current = word.substr(0, cut);
      flush();
      word = word.substr(cut);
    }
    if (!current.empty() && charCount(current) + 1 + charCount(word) > maxChars) flush();
    if (!current.empty()) current += ' ';
    current += word;
    i = j;
    while (i < text.size() && text[i] == ' ') ++i;
  }
  if (!current.empty() || lines.empty()) flush();
  return lines;
}

// ---------------------------------------------------------------------------
// The ghost friend + full chat screen (all drawn with simple shapes)
// ---------------------------------------------------------------------------

using DrawCmd = pl::modmenu::DrawCommand;
using DrawType = pl::modmenu::DrawCommandType;
using CmdList = std::vector<DrawCmd>;

enum Emotion { EmoIdle = 0, EmoHappy, EmoSad, EmoSurprised, EmoAngry, EmoLove,
               EmoScared, EmoLaugh, EmoShy, EmoThinking };

std::atomic<bool> g_screenOpen{false};
std::atomic<int> g_scroll{0};
std::atomic<int> g_emotion{EmoIdle};
std::atomic<double> g_emotionUntil{0.0};
std::atomic<double> g_talkUntil{0.0};

double nowSec() {
  using namespace std::chrono;
  static const auto start = steady_clock::now();
  return duration<double>(steady_clock::now() - start).count();
}

void dCircle(CmdList &v, float x, float y, float r, uint32_t col) {
  DrawCmd c;
  c.type = DrawType::CircleFilled;
  c.x = x; c.y = y; c.size = r; c.color = col;
  v.push_back(std::move(c));
}
void dRect(CmdList &v, float x, float y, float w, float h, float rad, uint32_t col) {
  DrawCmd c;
  c.type = DrawType::RectFilled;
  c.x = x; c.y = y; c.w = w; c.h = h; c.x3 = rad; c.color = col;
  v.push_back(std::move(c));
}
void dLine(CmdList &v, float x1, float y1, float x2, float y2, float width, uint32_t col) {
  DrawCmd c;
  c.type = DrawType::Line;
  c.x = x1; c.y = y1; c.w = x2 - x1; c.h = y2 - y1; c.size = width; c.color = col;
  v.push_back(std::move(c));
}
void dTri(CmdList &v, float x1, float y1, float x2, float y2, float x3, float y3, uint32_t col) {
  DrawCmd c;
  c.type = DrawType::TriangleFilled;
  c.x = x1; c.y = y1; c.w = x2; c.h = y2; c.x3 = x3; c.y3 = y3; c.color = col;
  v.push_back(std::move(c));
}
// align: 0 = left, -1 = right, -2 = centre
void dText(CmdList &v, float x, float y, float size, uint32_t col, const std::string &t,
           float align = 0.0f) {
  DrawCmd c;
  c.type = DrawType::Text;
  c.x = x; c.y = y; c.size = size; c.color = col; c.text = t; c.w = align;
  v.push_back(std::move(c));
}
void dHeart(CmdList &v, float x, float y, float S, uint32_t col) {
  dCircle(v, x - S * 0.5f, y - S * 0.3f, S * 0.55f, col);
  dCircle(v, x + S * 0.5f, y - S * 0.3f, S * 0.55f, col);
  dTri(v, x - S * 1.02f, y - S * 0.05f, x + S * 1.02f, y - S * 0.05f, x, y + S * 1.1f, col);
}
void dSparkle(CmdList &v, float x, float y, float r, uint32_t col) {
  dLine(v, x - r, y, x + r, y, r * 0.35f, col);
  dLine(v, x, y - r, x, y + r, r * 0.35f, col);
}

const char *emotionName(int e) {
  switch (e) {
  case EmoHappy: return "happy";
  case EmoSad: return "sad";
  case EmoSurprised: return "surprised";
  case EmoAngry: return "grumpy";
  case EmoLove: return "in love";
  case EmoScared: return "scared";
  case EmoLaugh: return "laughing";
  case EmoShy: return "shy";
  case EmoThinking: return "thinking...";
  default: return "chilling";
  }
}

int currentEmotion(double t) {
  if (g_busy.load()) return EmoThinking;
  if (t < g_emotionUntil.load()) return g_emotion.load();
  return EmoIdle;
}

void drawGhost(CmdList &v, float cx, float cy, float k, double t, int emo, bool talking) {
  const uint32_t kDark = 0xFF2B2B45u;
  const uint32_t kMouth = 0xFF8A2D4Fu;
  const float ft = static_cast<float>(t);
  cy += std::sin(ft * 2.2f) * 6.0f * k; // floating

  dCircle(v, cx, cy + 10 * k, 66 * k, 0x22A8E6FFu); // soft glow
  dCircle(v, cx, cy + 10 * k, 54 * k, 0x30A8E6FFu);

  // pigtails
  const float sway = std::sin(ft * 3.0f) * 4.0f * k;
  dCircle(v, cx - 47 * k, cy + 2 * k + sway, 13 * k, 0xE8BFE3FFu);
  dCircle(v, cx + 47 * k, cy + 2 * k - sway, 13 * k, 0xE8BFE3FFu);

  // body + wavy hem
  dRect(v, cx - 40 * k, cy, 80 * k, 52 * k, 6 * k, 0xEEFFFFFFu);
  for (int i = -1; i <= 1; ++i)
    dCircle(v, cx + static_cast<float>(i) * 26.7f * k,
            cy + 52 * k + std::sin(ft * 4.0f + static_cast<float>(i)) * 3.0f * k,
            14 * k, 0xEEFFFFFFu);

  // arms (wave when excited)
  const bool excited = emo == EmoHappy || emo == EmoLaugh || emo == EmoLove;
  const float wave = excited ? std::sin(ft * 9.0f) * 10.0f * k : std::sin(ft * 2.0f) * 3.0f * k;
  dCircle(v, cx - 50 * k, cy + 32 * k + std::sin(ft * 2.0f) * 3.0f * k, 11 * k, 0xEEFFFFFFu);
  dCircle(v, cx + 50 * k, (excited ? cy + 8 * k : cy + 30 * k) + wave, 11 * k, 0xEEFFFFFFu);

  // head
  dCircle(v, cx, cy, 42 * k, 0xF8FFFFFFu);

  // bow
  dTri(v, cx + 22 * k, cy - 40 * k, cx + 8 * k, cy - 52 * k, cx + 8 * k, cy - 30 * k, 0xFFFF7BB0u);
  dTri(v, cx + 22 * k, cy - 40 * k, cx + 36 * k, cy - 52 * k, cx + 36 * k, cy - 30 * k, 0xFFFF7BB0u);
  dCircle(v, cx + 22 * k, cy - 40 * k, 4.5f * k, 0xFFFF4F93u);

  // cheeks
  uint32_t blush = 0x66FF7A9Au;
  if (emo == EmoShy || emo == EmoLove) blush = 0xAAFF5C84u;
  if (emo == EmoAngry) blush = 0x99FF4040u;
  dCircle(v, cx - 28 * k, cy + 12 * k, 7.5f * k, blush);
  dCircle(v, cx + 28 * k, cy + 12 * k, 7.5f * k, blush);

  // eyes
  const bool blink = std::fmod(ft, 3.4f) < 0.14f;
  for (int side = -1; side <= 1; side += 2) {
    const float sd = static_cast<float>(side);
    const float ex = cx + sd * 16 * k;
    const float ey = cy - 4 * k;
    switch (emo) {
    case EmoHappy:
    case EmoLaugh:
      dLine(v, ex - 7 * k, ey + 3 * k, ex, ey - 4 * k, 2.6f * k, kDark);
      dLine(v, ex, ey - 4 * k, ex + 7 * k, ey + 3 * k, 2.6f * k, kDark);
      break;
    case EmoLove: {
      const float S = 8.0f * k * (1.0f + 0.12f * std::sin(ft * 8.0f));
      dHeart(v, ex, ey, S, 0xFFFF4F93u);
      break;
    }
    case EmoSurprised:
      dCircle(v, ex, ey, 8.5f * k, kDark);
      dCircle(v, ex + 2.5f * k, ey - 3 * k, 3 * k, 0xFFFFFFFFu);
      dLine(v, ex - 6 * k, ey - 15 * k, ex + 6 * k, ey - 15 * k, 2.2f * k, kDark);
      break;
    case EmoScared:
      dCircle(v, ex, ey, 9 * k, kDark);
      dCircle(v, ex, ey, 6.5f * k, 0xFFFFFFFFu);
      dCircle(v, ex + std::sin(ft * 20.0f) * 1.8f * k, ey, 2.8f * k, kDark);
      break;
    case EmoShy:
      dCircle(v, ex, ey + 2 * k, 5.5f * k, kDark);
      dCircle(v, ex + 1.6f * k, ey, 1.8f * k, 0xFFFFFFFFu);
      break;
    default:
      if (blink) {
        dLine(v, ex - 6.5f * k, ey, ex + 6.5f * k, ey, 2.6f * k, kDark);
      } else {
        const float lx = emo == EmoThinking ? 2.5f * k : 0.0f;
        const float ly = emo == EmoThinking ? -2.5f * k : 0.0f;
        dCircle(v, ex + lx, ey + ly, 6.8f * k, kDark);
        dCircle(v, ex + lx + 2.2f * k, ey + ly - 2.6f * k, 2.3f * k, 0xFFFFFFFFu);
        dCircle(v, ex + lx - 2 * k, ey + ly + 2.5f * k, 1.2f * k, 0xAAFFFFFFu);
      }
      break;
    }
    if (emo == EmoSad) {
      dLine(v, ex - sd * 7 * k, ey - 9 * k, ex + sd * 6 * k, ey - 14 * k, 2.2f * k, kDark);
      if (side == -1)
        dCircle(v, ex - 2 * k, ey + 11 * k + std::fmod(ft * 14.0f, 14.0f) * k, 3.2f * k, 0xCC6EC8FFu);
    }
    if (emo == EmoAngry)
      dLine(v, ex - sd * 7 * k, ey - 14 * k, ex + sd * 6 * k, ey - 8 * k, 2.6f * k, kDark);
  }

  // mouth
  const float mx = cx, my = cy + 16 * k;
  if (talking) {
    const float open = std::sin(ft * 18.0f) * 0.5f + 0.5f;
    dCircle(v, mx, my + 3 * k, (3.0f + 4.0f * open) * k, kMouth);
  } else {
    switch (emo) {
    case EmoSad:
      dLine(v, mx - 6 * k, my + 5 * k, mx, my, 2.2f * k, kMouth);
      dLine(v, mx, my, mx + 6 * k, my + 5 * k, 2.2f * k, kMouth);
      break;
    case EmoSurprised:
      dCircle(v, mx, my + 3 * k, 4.2f * k, kMouth);
      break;
    case EmoAngry:
      dLine(v, mx - 6 * k, my + 4 * k, mx + 6 * k, my + 2 * k, 2.4f * k, kMouth);
      break;
    case EmoLaugh:
      dRect(v, mx - 10 * k, my - 1 * k, 20 * k, 11 * k, 5.5f * k, kMouth);
      dCircle(v, mx, my + 8 * k, 4 * k, 0xFFFF7B8Fu);
      break;
    case EmoScared:
      dLine(v, mx - 8 * k, my + 3 * k, mx - 4 * k, my, 2.0f * k, kMouth);
      dLine(v, mx - 4 * k, my, mx, my + 3 * k, 2.0f * k, kMouth);
      dLine(v, mx, my + 3 * k, mx + 4 * k, my, 2.0f * k, kMouth);
      dLine(v, mx + 4 * k, my, mx + 8 * k, my + 3 * k, 2.0f * k, kMouth);
      break;
    case EmoThinking:
      dLine(v, mx - 4 * k, my + 3 * k, mx + 5 * k, my + 3 * k, 2.2f * k, kMouth);
      break;
    default:
      dLine(v, mx - 7 * k, my, mx - 3 * k, my + 3.5f * k, 2.2f * k, kMouth);
      dLine(v, mx - 3 * k, my + 3.5f * k, mx + 3 * k, my + 3.5f * k, 2.2f * k, kMouth);
      dLine(v, mx + 3 * k, my + 3.5f * k, mx + 7 * k, my, 2.2f * k, kMouth);
      break;
    }
  }

  // little extras
  if (emo == EmoLove) {
    const float r = std::fmod(ft * 28.0f, 60.0f);
    dHeart(v, cx + 50 * k + std::sin(ft * 3.0f) * 6 * k, cy - 30 * k - r * k, 7 * k, 0xCCFF4F93u);
    const float r2 = std::fmod(ft * 28.0f + 30.0f, 60.0f);
    dHeart(v, cx - 52 * k + std::sin(ft * 3.0f + 2.0f) * 6 * k, cy - 30 * k - r2 * k, 5 * k, 0xAAFF86B6u);
  }
  if (emo == EmoHappy || emo == EmoLaugh) {
    const float a = 0.6f + 0.4f * std::sin(ft * 6.0f);
    dSparkle(v, cx - 58 * k, cy - 34 * k, 8 * k * a, 0xFFFFE680u);
    dSparkle(v, cx + 60 * k, cy - 50 * k, 6 * k * (1.2f - a * 0.4f), 0xFFFFE680u);
  }
  if (emo == EmoScared) dCircle(v, cx + 38 * k, cy - 22 * k + std::fmod(ft * 10.0f, 8.0f) * k, 3.8f * k, 0xCC6EC8FFu);
  if (emo == EmoSurprised) dText(v, cx + 52 * k, cy - 40 * k, 30 * k, 0xFFFFE680u, "!");
  if (emo == EmoThinking) {
    for (int i = 0; i < 3; ++i) {
      const float ph = std::fmod(ft * 2.0f + static_cast<float>(i) * 0.33f, 1.0f);
      dCircle(v, cx + (48 + 10 * static_cast<float>(i)) * k, cy - (30 + 8 * static_cast<float>(i)) * k,
              (2.5f + 2.5f * (ph < 0.5f ? ph : 1.0f - ph) * 2.0f) * k, 0xCCFFFFFFu);
    }
  }
}

void drawChatScreen(CmdList &v, const Settings &s, const std::vector<ChatLine> &display,
                    const std::string &status, float W, float H, double t) {
  const float px = W * 0.05f, py = H * 0.05f, pw = W * 0.90f, ph = H * 0.90f;
  dRect(v, px - 2, py - 2, pw + 4, ph + 4, 20, 0xFF8A7CFFu);
  dRect(v, px, py, pw, ph, 18, 0xF015172Bu);
  dRect(v, px, py, pw, 46, 18, 0xFF2B2F5Cu);

  const int emo = currentEmotion(t);
  dText(v, px + 20, py + 31, 22, 0xFFFFFFFFu, "Boo - your ghost friend");
  dText(v, px + pw - 20, py + 31, 18, 0xFFBFB8FFu, std::string("mood: ") + emotionName(emo), -1.0f);

  // ghost on the left
  const float leftW = std::min(pw * 0.30f, 300.0f);
  const float k = std::clamp(std::min(leftW / 135.0f, (ph - 170.0f) / 210.0f), 0.5f, 2.2f);
  const float gcx = px + leftW / 2.0f;
  const float gcy = py + 46 + (ph - 46 - 70) * 0.45f;
  drawGhost(v, gcx, gcy, k, t, emo, t < g_talkUntil.load());
  dText(v, gcx, gcy + 100 * k, 17, 0xFFBFB8FFu, emotionName(emo), -2.0f);

  // chat area
  const float ax = px + leftW + 10, aw = pw - leftW - 30;
  const float ay = py + 56, ah = ph - 56 - 84;
  dRect(v, ax, ay, aw, ah, 12, 0x33000000u);

  const float bs = static_cast<float>(std::clamp(s.textSize, 14, 24));
  const float lineH = bs * 1.35f;
  const size_t maxChars = static_cast<size_t>(std::max(10.0f, (aw * 0.78f - 24.0f) / (bs * 0.55f)));

  struct Bubble {
    bool user;
    std::vector<std::string> lines;
    float w, h;
  };
  std::vector<Bubble> bubbles;
  auto addBubble = [&](bool user, const std::string &text) {
    Bubble b;
    b.user = user;
    b.lines = wrapText(text, maxChars);
    size_t longest = 1;
    for (const auto &l : b.lines) longest = std::max(longest, l.size());
    b.w = std::min(aw - 20.0f, static_cast<float>(longest) * bs * 0.55f + 24.0f);
    b.h = static_cast<float>(b.lines.size()) * lineH + 16.0f;
    bubbles.push_back(std::move(b));
  };
  for (const auto &line : display) addBubble(line.fromUser, line.text);
  if (!status.empty()) addBubble(false, status);

  float total = 8.0f;
  for (const auto &b : bubbles) total += b.h + 8.0f;
  const int maxScroll = static_cast<int>(std::max(0.0f, total - ah));
  int scroll = std::clamp(g_scroll.load(), 0, maxScroll);
  g_scroll = scroll;

  if (bubbles.empty()) {
    dText(v, ax + aw / 2, ay + ah / 2, 20, 0xFFBFB8FFu, "Say hi to Boo! Tap Type, write, then Send.", -2.0f);
  }
  float cursor = ay + ah - 8.0f + static_cast<float>(scroll);
  for (size_t i = bubbles.size(); i-- > 0;) {
    const Bubble &b = bubbles[i];
    const float top = cursor - b.h;
    if (top >= ay + 2 && cursor <= ay + ah - 2) {
      const float bx = b.user ? ax + aw - 10 - b.w : ax + 10;
      dRect(v, bx, top, b.w, b.h, 12, b.user ? 0xFF6A5BE0u : 0xFF353A72u);
      for (size_t li = 0; li < b.lines.size(); ++li)
        dText(v, bx + 12, top + 8 + bs * 0.95f + static_cast<float>(li) * lineH, bs, 0xFFFFFFFFu, b.lines[li]);
    }
    cursor = top - 8.0f;
  }
  if (scroll > 0) dText(v, ax + aw - 12, ay + 20, 14, 0xFFFFE680u, "older messages (Down = newest)", -1.0f);

  // input bar
  std::string pending;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    pending = g_pendingMessage;
  }
  const float ibx = ax, iby = py + ph - 72, ibw = aw, ibh = 46;
  dRect(v, ibx, iby, ibw, ibh, 14, 0xFF23264Au);
  const size_t fit = static_cast<size_t>(std::max(8.0f, (ibw - 40) / (bs * 0.55f)));
  if (pending.empty()) {
    dText(v, ibx + 14, iby + 30, 18, 0xFF8F93C9u, "Tap Type to write a message...");
  } else {
    std::string shown = pending;
    if (shown.size() > fit) shown = shown.substr(shown.size() - fit);
    if (std::fmod(t, 1.0) < 0.5) shown += "|";
    dText(v, ibx + 14, iby + 30, 18, 0xFFFFFFFFu, shown);
  }
  dText(v, px + pw / 2, py + ph - 10, 14, 0xFF8F93C9u,
        "Buttons: Type = write | Send | Up/Down = history | Chat = close", -2.0f);
}

void refreshHud() {
  Settings s;
  std::vector<ChatLine> display;
  std::string status;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    s = g_settings;
    display = g_display;
    status = g_status;
  }

  if (!g_enabled.load()) {
    pl::modmenu::submitDrawCommands(kModuleId, {});
    return;
  }

  pl::modmenu::HudSurfaceSize surface = pl::modmenu::getHudSurfaceSize();
  if (surface.width < 200.0f) surface.width = 1280.0f;
  if (surface.height < 200.0f) surface.height = 720.0f;
  const double t = nowSec();

  CmdList cmds;
  if (g_screenOpen.load()) {
    drawChatScreen(cmds, s, display, status, surface.width, surface.height, t);
    pl::modmenu::submitDrawCommands(kModuleId, cmds);
    return;
  }

  if (s.showHud) {
    const float size = static_cast<float>(s.textSize);
    const float lineH = size * 1.3f;
    const float pad = 8.0f;
    const float panelW = std::max(260.0f, surface.width * 0.42f);
    const size_t maxChars =
        static_cast<size_t>(std::max(12.0f, (panelW - pad * 2) / (size * 0.55f)));

    struct Row {
      uint32_t color;
      std::string text;
    };
    std::vector<Row> rows;
    for (const auto &line : display) {
      const std::string full = (line.fromUser ? "You: " : "AI: ") + line.text;
      for (const auto &piece : wrapText(full, maxChars))
        rows.push_back({line.fromUser ? 0xFF7FD6FFu : 0xFF8CFFB4u, piece});
    }
    if (!status.empty()) rows.push_back({0xFFFFE08Au, status});

    const size_t maxRows = static_cast<size_t>(s.maxLines);
    if (rows.size() > maxRows) rows.erase(rows.begin(), rows.end() - static_cast<long>(maxRows));
    if (rows.empty()) rows.push_back({0xFFCCCCCCu, "AI Chat ready - tap the Chat button for the chat screen."});

    const float panelH = pad * 2 + lineH * static_cast<float>(rows.size());
    const float x = (surface.width - panelW) * static_cast<float>(s.posX) / 100.0f;
    const float y = (surface.height - panelH) * static_cast<float>(s.posY) / 100.0f;

    dRect(cmds, x, y, panelW, panelH, 8.0f, 0x99000000u);
    for (size_t i = 0; i < rows.size(); ++i)
      dText(cmds, x + pad, y + pad + size + lineH * static_cast<float>(i), size, rows[i].color, rows[i].text);
  }

  if (s.companion) {
    drawGhost(cmds, surface.width - 80.0f, surface.height * 0.62f, 0.7f, t,
              currentEmotion(t), t < g_talkUntil.load());
  }
  pl::modmenu::submitDrawCommands(kModuleId, cmds);
}

void setStatus(const std::string &status) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_status = status;
  }
  refreshHud();
}

void addDisplay(bool fromUser, const std::string &text) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_display.push_back({fromUser, text});
    if (g_display.size() > 100) g_display.erase(g_display.begin());
  }
  refreshHud();
}

// ---------------------------------------------------------------------------
// Talking to the AI
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Voice output: Android's built-in TextToSpeech (via JNI). Best effort.
// ---------------------------------------------------------------------------

jobject g_tts = nullptr; // global ref, guarded by g_ttsMutex
std::mutex g_ttsMutex;

JNIEnv *attachEnv(bool &attached) {
  attached = false;
  if (!g_vm) return nullptr;
  JNIEnv *env = nullptr;
  const jint st = g_vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6);
  if (st == JNI_OK) return env;
  if (st != JNI_EDETACHED) return nullptr;
#ifdef __ANDROID__
  if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return nullptr;
#else
  if (g_vm->AttachCurrentThread(reinterpret_cast<void **>(&env), nullptr) != JNI_OK)
    return nullptr;
#endif
  attached = true;
  return env;
}

void speakText(const std::string &textIn, int emo) {
  int pitchPct = 100, ratePct = 100;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    pitchPct = g_settings.voicePitch;
    ratePct = g_settings.voiceRate;
  }
  float pitch = static_cast<float>(pitchPct) / 100.0f;
  float rate = static_cast<float>(ratePct) / 100.0f;
  switch (emo) {
  case EmoHappy: pitch *= 1.12f; break;
  case EmoLaugh: pitch *= 1.2f; rate *= 1.1f; break;
  case EmoSad: pitch *= 0.85f; rate *= 0.85f; break;
  case EmoSurprised: pitch *= 1.25f; break;
  case EmoAngry: pitch *= 0.9f; rate *= 1.1f; break;
  case EmoLove: pitch *= 1.08f; rate *= 0.92f; break;
  case EmoScared: pitch *= 1.2f; rate *= 1.15f; break;
  case EmoShy: pitch *= 1.05f; rate *= 0.9f; break;
  default: break;
  }
  pitch = std::clamp(pitch, 0.3f, 2.5f);
  rate = std::clamp(rate, 0.3f, 2.5f);
  std::string text = textIn;
  if (text.size() > 700) text.resize(700);
  bool attached = false;
  JNIEnv *env = attachEnv(attached);
  if (!env) return;
  env->PushLocalFrame(32);
  auto clearEx = [&]() {
    if (env->ExceptionCheck()) env->ExceptionClear();
  };

  std::lock_guard<std::mutex> lock(g_ttsMutex);
  if (!g_tts) {
    jclass at = env->FindClass("android/app/ActivityThread");
    jobject app = nullptr;
    if (at) {
      jmethodID cur = env->GetStaticMethodID(at, "currentApplication",
                                             "()Landroid/app/Application;");
      if (cur) app = env->CallStaticObjectMethod(at, cur);
    }
    clearEx();
    jclass ttsCls = env->FindClass("android/speech/tts/TextToSpeech");
    jmethodID ctor = ttsCls ? env->GetMethodID(
        ttsCls, "<init>",
        "(Landroid/content/Context;Landroid/speech/tts/TextToSpeech$OnInitListener;)V")
                            : nullptr;
    clearEx();
    if (app && ctor) {
      jobject obj = env->NewObject(ttsCls, ctor, app, static_cast<jobject>(nullptr));
      clearEx();
      if (obj) g_tts = env->NewGlobalRef(obj);
    }
  }
  if (g_tts) {
    jclass ttsCls = env->GetObjectClass(g_tts);
    jmethodID speak = env->GetMethodID(
        ttsCls, "speak",
        "(Ljava/lang/CharSequence;ILandroid/os/Bundle;Ljava/lang/String;)I");
    clearEx();
    jmethodID setPitch = env->GetMethodID(ttsCls, "setPitch", "(F)I");
    jmethodID setRate = env->GetMethodID(ttsCls, "setSpeechRate", "(F)I");
    clearEx();
    if (speak) {
      jstring jt = env->NewStringUTF(text.c_str());
      jstring id = env->NewStringUTF("ai_chat");
      // The voice engine starts up in the background: retry for a few seconds.
      for (int i = 0; i < 24 && !g_shuttingDown.load(); ++i) {
        if (setPitch) env->CallIntMethod(g_tts, setPitch, static_cast<double>(pitch));
        if (setRate) env->CallIntMethod(g_tts, setRate, static_cast<double>(rate));
        clearEx();
        const jint r = env->CallIntMethod(g_tts, speak, jt, 0,
                                          static_cast<jobject>(nullptr), id);
        clearEx();
        if (r == 0) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
      }
    }
  }
  env->PopLocalFrame(nullptr);
  if (attached) g_vm->DetachCurrentThread();
}

void shutdownTts() {
  bool attached = false;
  JNIEnv *env = attachEnv(attached);
  std::lock_guard<std::mutex> lock(g_ttsMutex);
  if (env && g_tts) {
    jclass c = env->GetObjectClass(g_tts);
    jmethodID stop = env->GetMethodID(c, "stop", "()I");
    jmethodID shut = env->GetMethodID(c, "shutdown", "()V");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (stop) env->CallIntMethod(g_tts, stop);
    if (shut) env->CallVoidMethod(g_tts, shut);
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteGlobalRef(g_tts);
  }
  g_tts = nullptr;
  if (env && attached) g_vm->DetachCurrentThread();
}

const std::string kEmotionRule =
    " You are also a cute friendly ghost companion named Boo with real feelings. "
    "Begin EVERY reply with exactly one emotion tag in square brackets, chosen from: "
    "[happy] [sad] [surprised] [angry] [love] [scared] [laugh] [shy], "
    "then your short reply.";

int parseEmotion(std::string &reply) {
  size_t i = 0;
  while (i < reply.size() && std::isspace(static_cast<unsigned char>(reply[i]))) ++i;
  int emo = -1;
  if (i < reply.size() && reply[i] == '[') {
    const size_t end = reply.find(']', i);
    if (end != std::string::npos && end - i <= 12) {
      std::string tag = reply.substr(i + 1, end - i - 1);
      for (auto &c : tag) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      if (tag == "happy") emo = EmoHappy;
      else if (tag == "sad") emo = EmoSad;
      else if (tag == "surprised") emo = EmoSurprised;
      else if (tag == "angry") emo = EmoAngry;
      else if (tag == "love") emo = EmoLove;
      else if (tag == "scared") emo = EmoScared;
      else if (tag == "laugh") emo = EmoLaugh;
      else if (tag == "shy") emo = EmoShy;
      if (emo >= 0 || tag.size() <= 10) {
        reply = trim(reply.substr(end + 1));
        if (emo < 0) emo = EmoHappy;
      }
    }
  }
  if (emo < 0) { // no tag: guess from the words
    std::string low = reply;
    for (auto &c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (low.find("haha") != std::string::npos || low.find("lol") != std::string::npos) emo = EmoLaugh;
    else if (low.find("sorry") != std::string::npos || low.find("sad") != std::string::npos) emo = EmoSad;
    else if (low.find("wow") != std::string::npos || low.find("whoa") != std::string::npos) emo = EmoSurprised;
    else if (low.find("love") != std::string::npos) emo = EmoLove;
    else if (low.find('!') != std::string::npos) emo = EmoHappy;
    else emo = EmoIdle;
  }
  return emo;
}

void askAi(const std::string &userText) {
  Settings s;
  std::vector<std::pair<std::string, std::string>> convo;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    s = g_settings;
    g_convo.emplace_back("user", userText);
    if (g_convo.size() > 16) g_convo.erase(g_convo.begin(), g_convo.end() - 16);
    // The API needs the conversation to start with a user turn.
    while (!g_convo.empty() && g_convo.front().first != "user") g_convo.erase(g_convo.begin());
    convo = g_convo;
  }

  const bool claude = s.provider == 0;
  const char *defaultModel = kDefaultClaudeModel;
  if (s.provider == 1) defaultModel = kDefaultOpenAiModel;
  else if (s.provider == 2) defaultModel = kDefaultGroqModel;
  else if (s.provider == 3) defaultModel = kDefaultGeminiModel;
  const std::string model = !trim(s.model).empty() ? trim(s.model) : defaultModel;

  std::string url;
  std::vector<std::pair<std::string, std::string>> headers;
  std::string body;
  const std::string key = trim(s.apiKey);

  if (claude) {
    url = "https://api.anthropic.com/v1/messages";
    headers = {{"content-type", "application/json"},
               {"x-api-key", key},
               {"anthropic-version", "2023-06-01"}};
    body = "{\"model\":\"" + jsonEscape(model) + "\",\"max_tokens\":400,\"system\":\"" +
           jsonEscape(s.persona + kEmotionRule) + "\",\"messages\":[";
  } else {
    // ChatGPT, Groq and Gemini all speak the OpenAI chat format.
    url = "https://api.openai.com/v1/chat/completions";
    if (s.provider == 2) url = "https://api.groq.com/openai/v1/chat/completions";
    else if (s.provider == 3)
      url = "https://generativelanguage.googleapis.com/v1beta/openai/chat/completions";
    headers = {{"content-type", "application/json"},
               {"Authorization", "Bearer " + key}};
    body = "{\"model\":\"" + jsonEscape(model) +
           "\",\"messages\":[{\"role\":\"system\",\"content\":\"" +
           jsonEscape(s.persona + kEmotionRule) + "\"}";
  }
  for (size_t i = 0; i < convo.size(); ++i) {
    if (claude && i > 0) body += ",";
    if (!claude) body += ",";
    body += "{\"role\":\"" + convo[i].first + "\",\"content\":\"" +
            jsonEscape(convo[i].second) + "\"}";
  }
  body += "]}";

  const HttpResult res = httpPost(url, headers, body);

  std::string reply;
  std::string error;
  if (!res.error.empty()) {
    error = res.error;
  } else if (res.status >= 200 && res.status < 300) {
    if (!extractJsonString(res.body, claude ? "text" : "content", reply) || reply.empty())
      error = "Empty reply from the AI";
  } else {
    std::string msg;
    extractJsonString(res.body, "message", msg);
    error = "Error " + std::to_string(res.status) + (msg.empty() ? "" : ": " + msg);
    if (res.status == 401) error = "Error 401: API key rejected. Check your key.";
  }

  if (g_shuttingDown.load()) return;

  int emo = EmoIdle;
  if (error.empty()) {
    emo = parseEmotion(reply);
    if (reply.empty()) reply = "...";
    const double t = nowSec();
    g_emotion = emo;
    g_emotionUntil = t + 10.0;
    g_talkUntil = t + std::min(8.0, 1.0 + static_cast<double>(reply.size()) * 0.06);
  }

  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (error.empty()) {
      g_convo.emplace_back("assistant", reply);
    } else if (!g_convo.empty() && g_convo.back().first == "user") {
      g_convo.pop_back(); // keep the API history alternating
    }
    g_status.clear();
  }
  if (error.empty()) {
    addDisplay(false, reply);
    bool say;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      say = g_settings.speak;
    }
    if (say) {
      try {
        speakText(reply, emo);
      } catch (...) {
      }
    }
  } else {
    addDisplay(false, "[" + error + "]");
  }
  LOGI("request done (status %d)", res.status);
}

void startSend() {
  if (g_busy.exchange(true)) return; // already waiting for a reply

  std::string text;
  Settings s;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    text = trim(g_pendingMessage);
    s = g_settings;
  }
  if (text.empty()) {
    g_busy = false;
    return;
  }
  if (text.size() > 600) text.resize(600);
  if (trim(s.apiKey).empty()) {
    g_busy = false;
    addDisplay(false, "[Paste your API key in the AI Chat settings first]");
    return;
  }

  addDisplay(true, text);
  setStatus("AI is thinking...");

  std::lock_guard<std::mutex> lock(g_mutex);
  g_workers.emplace_back([text]() {
    try {
      askAi(text);
    } catch (...) {
      if (!g_shuttingDown.load()) addDisplay(false, "[Something went wrong]");
    }
    g_busy = false;
  });
}

void clearChat() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_display.clear();
    g_convo.clear();
    g_status.clear();
  }
  refreshHud();
}

// ---------------------------------------------------------------------------
// Menu callbacks
// ---------------------------------------------------------------------------

void onToggle(std::string_view moduleId, bool enabled) {
  if (moduleId != kModuleId) return;
  g_enabled = enabled;
  refreshHud();
}

void onConfigChanged(std::string_view moduleId, std::string_view key,
                     std::string_view value) {
  if (moduleId != kModuleId && moduleId != kSettingsId) return;

  bool persist = true;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (key == "provider") g_settings.provider = std::clamp(toInt(value, 0), 0, 3);
    else if (key == "apiKey") g_settings.apiKey = std::string(value);
    else if (key == "model") g_settings.model = std::string(value);
    else if (key == "persona") {
      if (!trim(std::string(value)).empty()) g_settings.persona = std::string(value);
    } else if (key == "textSize") g_settings.textSize = std::clamp(toInt(value, 16), 10, 32);
    else if (key == "posX") g_settings.posX = std::clamp(toInt(value, 0), 0, 100);
    else if (key == "posY") g_settings.posY = std::clamp(toInt(value, 65), 0, 100);
    else if (key == "maxLines") g_settings.maxLines = std::clamp(toInt(value, 8), 3, 20);
    else if (key == "showHud") g_settings.showHud = toBool(value, true);
    else if (key == "speak") g_settings.speak = toBool(value, false);
    else if (key == "companion") g_settings.companion = toBool(value, true);
    else if (key == "voicePitch") g_settings.voicePitch = std::clamp(toInt(value, 100), 50, 200);
    else if (key == "voiceRate") g_settings.voiceRate = std::clamp(toInt(value, 100), 50, 200);
    else if (key == "message") {
      g_pendingMessage = std::string(value);
      persist = false;
    } else {
      persist = false;
    }
  }

  if (key == "send") {
    if (toBool(value, true)) startSend();
    return;
  }
  if (key == "clear") {
    clearChat();
    return;
  }
  if (persist) saveSettings();
  refreshHud();
}

// ---------------------------------------------------------------------------
// Mod lifecycle
// ---------------------------------------------------------------------------

class AiChatMod {
public:
  bool load(pl::mod::ModContext &context) {
    g_vm = context.javaVm();
    g_shuttingDown = false;
    try {
      std::filesystem::create_directories(context.dataDir());
    } catch (...) {
    }
    g_settingsPath = (context.dataDir() / "settings.txt").string();
    loadSettings();

    Settings s;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      s = g_settings;
    }

    using pl::modmenu::ConfigType;

    // Screen 1: chat only. Nothing sensitive is shown here, so it is safe to record.
    const bool chatOk =
        pl::modmenu::ModuleBuilder(kModuleId, "AI Chat")
            .description("Chat screen. Switch ON to show the chat on screen. "
                         "API key and options are in 'AI Chat Settings'.")
            .defaultEnabled(false)
            .onToggle(onToggle)
            .config("message", "Your message", ConfigType::Text, "")
            .config("send", "Send", ConfigType::Button, "true")
            .config("clear", "Clear chat", ConfigType::Button, "true")
            .onConfigChanged(onConfigChanged)
            .registerModule();

    // Screen 2: settings. The API key box stays hidden until you switch on
    // "Show API key box".
    const bool settingsOk =
        pl::modmenu::ModuleBuilder(kSettingsId, "AI Chat Settings")
            .description("Provider, API key and look of the chat. "
                         "The switch on this card does nothing.")
            .defaultEnabled(false)
            .hideInHudEditor(true)
            .config("provider", "AI provider", ConfigType::Radio,
                    std::to_string(s.provider),
                    "Claude,ChatGPT,Groq (free),Gemini (free)")
            .config("editKey", "Show API key box", ConfigType::Toggle, "false")
            .config("apiKey", "API key (stays on this phone)", ConfigType::Text,
                    s.apiKey, "", "", "editKey")
            .config("model", "Model (blank = default)", ConfigType::Text, s.model)
            .config("persona", "AI personality", ConfigType::Text, s.persona)
            .config("showHud", "Show chat on screen", ConfigType::Toggle,
                    s.showHud ? "true" : "false")
            .config("speak", "Voice: read replies out loud", ConfigType::Toggle,
                    s.speak ? "true" : "false")
            .config("companion", "Show ghost friend", ConfigType::Toggle,
                    s.companion ? "true" : "false")
            .config("voicePitch", "Voice pitch (%)", ConfigType::SliderInt,
                    std::to_string(s.voicePitch), "50", "200")
            .config("voiceRate", "Voice speed (%)", ConfigType::SliderInt,
                    std::to_string(s.voiceRate), "50", "200")
            .config("textSize", "Text size", ConfigType::SliderInt,
                    std::to_string(s.textSize), "10", "32")
            .config("maxLines", "Lines shown", ConfigType::SliderInt,
                    std::to_string(s.maxLines), "3", "20")
            .config("posX", "Position left-right", ConfigType::SliderInt,
                    std::to_string(s.posX), "0", "100")
            .config("posY", "Position up-down", ConfigType::SliderInt,
                    std::to_string(s.posY), "0", "100")
            .onConfigChanged(onConfigChanged)
            .registerModule();
    // On-screen buttons (drag them where you like in the HUD editor).
    auto makeBtn = [](const char *id, const char *name, const char *label,
                      std::function<void()> fn) {
      (void)pl::modmenu::ButtonBuilder(id, name)
          .moduleId(kModuleId)
          .label(label)
          .behavior(pl::modmenu::ButtonBehavior::Click)
          .onEvent([fn](std::string_view, pl::modmenu::ButtonEvent ev, float) {
            if (ev == pl::modmenu::ButtonEvent::Click) fn();
          })
          .registerButton();
    };
    makeBtn("ai_chat.btn_open", "AI Chat: open/close chat screen", "Chat", []() {
      g_screenOpen = !g_screenOpen.load();
      g_scroll = 0;
      refreshHud();
    });
    makeBtn("ai_chat.btn_type", "AI Chat: type a message", "Type",
            []() { pl::modmenu::requestOpenMenu(); });
    makeBtn("ai_chat.btn_send", "AI Chat: send message", "Send", []() { startSend(); });
    makeBtn("ai_chat.btn_up", "AI Chat: older messages", "Up", []() {
      g_scroll = g_scroll.load() + 90;
      refreshHud();
    });
    makeBtn("ai_chat.btn_down", "AI Chat: newer messages", "Down", []() {
      g_scroll = std::max(0, g_scroll.load() - 90);
      refreshHud();
    });

    // Animation ticker for the ghost.
    g_ticker = std::thread([]() {
      while (!g_shuttingDown.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (g_enabled.load() && !g_shuttingDown.load()) {
          bool anim;
          {
            std::lock_guard<std::mutex> lock(g_mutex);
            anim = g_settings.companion;
          }
          if (anim || g_screenOpen.load()) refreshHud();
        }
      }
    });

    const bool ok = chatOk && settingsOk;
    LOGI("load: module registered = %d", ok ? 1 : 0);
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
    if (g_ticker.joinable()) g_ticker.join();
    for (const char *id : {"ai_chat.btn_open", "ai_chat.btn_type", "ai_chat.btn_send",
                           "ai_chat.btn_up", "ai_chat.btn_down"})
      pl::modmenu::unregisterButton(id);
    std::vector<std::thread> workers;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      workers.swap(g_workers);
    }
    for (auto &t : workers)
      if (t.joinable()) t.join();
    shutdownTts();
    pl::modmenu::submitDrawCommands(kModuleId, {});
    pl::modmenu::unregisterModule(kModuleId);
    pl::modmenu::unregisterModule(kSettingsId);
    return true;
  }
};

AiChatMod g_mod;

} // namespace

PL_REGISTER_MOD(AiChatMod, g_mod)
