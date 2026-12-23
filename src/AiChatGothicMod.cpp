// AI Chat Gothic (copy of AI Chat with the Gothic look) - a LeviLauncher (Android) native module.
// Adds an "AI Chat Gothic" module to the in-game Levi menu: toggle it on/off, pick
// Claude or ChatGPT, type a message, tap Send, and the conversation is drawn
// on the game HUD.

#include <android/log.h>
#include <jni.h>

#include <algorithm>
#include <atomic>
#include "waifu_assets.h"
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <deque>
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

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include <stb_image.h>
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
#include "AiChatGothicFrames.h"

namespace {

constexpr const char *kTag = "LeviAiChat";
constexpr const char *kModuleId = "ai_chat_gothic.module";        // chat screen
constexpr const char *kSettingsId = "ai_chat_gothic.settings";
constexpr const char *kMusicId = "ai_chat_gothic.music";       // music player
constexpr const char *kStyleId = "ai_chat_gothic.style";       // look of your friend + theme    // settings screen (API key etc.)

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, kTag, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, kTag, __VA_ARGS__)

// ---------------------------------------------------------------------------
// Settings (typed by the player in the menu, saved to the mod's data folder)
// ---------------------------------------------------------------------------

struct Settings {
  int provider = 0; // 0 Claude, 1 ChatGPT, 2 Groq, 3 Gemini, 4 OpenRouter, 5 Cerebras, 6 Mistral
  std::string apiKey;   // legacy (old versions); migrated into keys[]
  std::string voiceKey; // legacy
  std::string keys[7];  // one saved key per provider, so switching is smooth
  int musicVol = 35;       // music player volume (separate from the game)
  bool musicShuffle = false;
  bool musicHud = true;    // show music buttons next to the friend
  std::string radioUrl;    // optional internet radio stream
  std::string jamendoId;   // optional free Jamendo client id (more songs in search)
  std::string musicQuery;  // search text typed in the menu
  bool autoReact = false; // friend watches the screen and reacts by herself
  int reactEvery = 40;    // seconds between checks
  int opacity = 70;     // chat box opacity %
  std::string model; // empty = default for the provider
  std::string persona =
      "You are a fun, friendly Minecraft buddy chatting with a player inside "
      "the game. Keep replies short (1-3 sentences), playful, and helpful. "
      "Use plain text, no markdown.";
  int textSize = 16;
  int posX = 0;
  int posY = 65;
  int maxLines = 8;
  bool showHud = false; // old chat-log panel (the speech bubble replaces it)
  bool speak = true; // read replies out loud (phone's built-in voice)
  bool companion = true; // show the ghost friend
  int voicePitch = 125;  // percent (higher = cuter, softer voice)
  int voiceRate = 100;   // percent
  int ver = 0;           // settings version (2 = waifu stickers are the default look)
  int character = 2;     // 0 = ghost Boo, 1 = girl Mimi, 2 = my own picture (Gothic girl by default)
  bool closeMenu = true; // close the mod menu after Send
  bool lookLive = false; // capture the game screen directly (experimental)
  std::string name;      // friend's name (empty = default)
  int hairColor = 0, hairStyle = 0, eyeColor = 0, outfit = 0;
  int accessory = 0, pet = 1, theme = 5;
  int friendX = 88, friendY = 40, friendSize = 100; // where she stands (percent)
  int mode = 2;          // 0 = stay, 1 = fly like a bee, 2 = walk with me
  bool picKey = true;    // cut the background out of my picture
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
double g_reactBackoff = 0.0;
std::atomic<bool> g_lookKeep{false}, g_listening{false}, g_micStop{false}, g_voiceTurn{false};
float gUiAlpha = 1.0f;
std::atomic<bool> g_shuttingDown{false};
JavaVM *g_vm = nullptr;
std::string g_settingsPath;
std::vector<std::thread> g_workers;
std::thread g_ticker;

const char *kDefaultClaudeModel = "claude-haiku-5-5";
const char *kDefaultOpenAiModel = "gpt-4o-mini";
const char *kDefaultGroqModel = "openai/gpt-oss-120b";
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
  for (int i = 0; i < 7; ++i) f << "key" << i << "=" << encodeLine(s.keys[i]) << "\n";
  f << "opacity=" << s.opacity << "\n";
  f << "autoReact=" << (s.autoReact ? 1 : 0) << "\n";
  f << "reactEvery=" << s.reactEvery << "\n";
  f << "model=" << encodeLine(s.model) << "\n";
  f << "persona=" << encodeLine(s.persona) << "\n";
  f << "ver=2\n";
  f << "musicVol=" << s.musicVol << "\n";
  f << "musicShuffle=" << (s.musicShuffle ? 1 : 0) << "\n";
  f << "musicHud=" << (s.musicHud ? 1 : 0) << "\n";
  f << "radioUrl=" << encodeLine(s.radioUrl) << "\n";
  f << "jamendoId=" << encodeLine(s.jamendoId) << "\n";
  f << "textSize=" << s.textSize << "\n";
  f << "posX=" << s.posX << "\n";
  f << "posY=" << s.posY << "\n";
  f << "maxLines=" << s.maxLines << "\n";
  f << "logPanel=" << (s.showHud ? "true" : "false") << "\n";
  f << "speak=" << (s.speak ? "true" : "false") << "\n";
  f << "companion=" << (s.companion ? "true" : "false") << "\n";
  f << "voicePitch=" << s.voicePitch << "\n";
  f << "voiceRate=" << s.voiceRate << "\n";
  f << "character=" << s.character << "\n";
  f << "closeMenu=" << (s.closeMenu ? "true" : "false") << "\n";
  f << "lookLive=" << (s.lookLive ? "true" : "false") << "\n";
  f << "name=" << encodeLine(s.name) << "\n";
  f << "hairColor=" << s.hairColor << "\nhairStyle=" << s.hairStyle << "\neyeColor=" << s.eyeColor
    << "\noutfit=" << s.outfit << "\naccessory=" << s.accessory << "\npet=" << s.pet
    << "\ntheme=" << s.theme << "\nfriendX=" << s.friendX << "\nfriendY=" << s.friendY
    << "\nfriendSize=" << s.friendSize << "\nmode=" << s.mode
    << "\npicKey=" << (s.picKey ? "true" : "false") << "\n";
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
    if (k == "provider") s.provider = std::clamp(toInt(v, 0), 0, 6);
    else if (k == "apiKey") s.apiKey = v;
    else if (k == "voiceKey") s.voiceKey = v;
    else if (k.size() == 4 && k.rfind("key", 0) == 0 && k[3] >= '0' && k[3] <= '6') s.keys[k[3] - '0'] = v;
    else if (k == "autoReact") s.autoReact = toInt(v, 0) != 0;
    else if (k == "reactEvery") s.reactEvery = std::clamp(toInt(v, 40), 15, 180);
    else if (k == "opacity") s.opacity = std::clamp(toInt(v, 70), 10, 100);
    else if (k == "model") s.model = v;
    else if (k == "persona" && !v.empty()) s.persona = v;
    else if (k == "textSize") s.textSize = std::clamp(toInt(v, 16), 10, 32);
    else if (k == "posX") s.posX = std::clamp(toInt(v, 0), 0, 100);
    else if (k == "posY") s.posY = std::clamp(toInt(v, 65), 0, 100);
    else if (k == "maxLines") s.maxLines = std::clamp(toInt(v, 8), 3, 20);
    else if (k == "logPanel") s.showHud = toBool(v, false);
    else if (k == "speak") s.speak = toBool(v, false);
    else if (k == "companion") s.companion = toBool(v, true);
    else if (k == "voicePitch") s.voicePitch = std::clamp(toInt(v, 100), 50, 200);
    else if (k == "voiceRate") s.voiceRate = std::clamp(toInt(v, 100), 50, 200);
    else if (k == "character") s.character = std::clamp(toInt(v, 1), 0, 4);
    else if (k == "ver") s.ver = toInt(v, 0);
    else if (k == "musicVol") s.musicVol = std::clamp(toInt(v, 35), 0, 100);
    else if (k == "musicShuffle") s.musicShuffle = toInt(v, 0) != 0;
    else if (k == "musicHud") s.musicHud = toInt(v, 1) != 0;
    else if (k == "radioUrl") s.radioUrl = v;
    else if (k == "jamendoId") s.jamendoId = v;
    else if (k == "mode") s.mode = std::clamp(toInt(v, 2), 0, 2);
    else if (k == "picKey") s.picKey = toBool(v, true);
    else if (k == "closeMenu") s.closeMenu = toBool(v, true);
    else if (k == "lookLive") s.lookLive = toBool(v, false);
    else if (k == "name") s.name = v;
    else if (k == "hairColor") s.hairColor = std::clamp(toInt(v, 0), 0, 9);
    else if (k == "hairStyle") s.hairStyle = std::clamp(toInt(v, 0), 0, 4);
    else if (k == "eyeColor") s.eyeColor = std::clamp(toInt(v, 0), 0, 5);
    else if (k == "outfit") s.outfit = std::clamp(toInt(v, 0), 0, 8);
    else if (k == "accessory") s.accessory = std::clamp(toInt(v, 0), 0, 5);
    else if (k == "pet") s.pet = std::clamp(toInt(v, 1), 0, 3);
    else if (k == "theme") s.theme = std::clamp(toInt(v, 0), 0, 5);
    else if (k == "friendX") s.friendX = std::clamp(toInt(v, 88), 0, 100);
    else if (k == "friendY") s.friendY = std::clamp(toInt(v, 40), 0, 100);
    else if (k == "friendSize") s.friendSize = std::clamp(toInt(v, 100), 50, 200);
  }
  if (s.ver < 2) s.character = 2; // upgrade: start with the Gothic girl
  if (!s.apiKey.empty() && s.keys[std::clamp(s.provider, 0, 6)].empty()) s.keys[std::clamp(s.provider, 0, 6)] = s.apiKey;
  if (!s.voiceKey.empty() && s.keys[2].empty()) s.keys[2] = s.voiceKey;
  s.apiKey.clear();
  s.voiceKey.clear();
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
               EmoScared, EmoLaugh, EmoShy, EmoThinking, EmoWink, EmoSleepy, EmoExcited, EmoSmug, EmoCry,
               EmoPout };

std::atomic<bool> g_screenOpen{false};
std::atomic<bool> g_barOpen{false};   // small typing bar on the game screen
std::atomic<bool> g_typing{false};    // keyboard is up and feeds the text box
std::atomic<double> g_bubbleUntil{0.0};
std::atomic<int> g_sendCount{0};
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

std::string charNameOf(const Settings &s) {
  if (!s.name.empty()) return s.name;
  return s.character == 0 ? "Boo" : "Mimi";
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
  case EmoWink: return "winking";
  case EmoSleepy: return "sleepy";
  case EmoExcited: return "excited";
  case EmoSmug: return "smug";
  case EmoCry: return "crying";
  case EmoPout: return "pouting";
  default: return "chilling";
  }
}

// the older ghost/girl drawings know ten feelings; map the new ones onto them
int legacyEmo(int e) {
  switch (e) {
  case EmoWink: case EmoSmug: return EmoHappy;
  case EmoExcited: return EmoLaugh;
  case EmoCry: return EmoSad;
  case EmoPout: return EmoAngry;
  case EmoSleepy: return EmoIdle;
  default: return e;
  }
}

int currentEmotion(double t) {
  if (g_busy.load()) return EmoThinking;
  if (t < g_emotionUntil.load()) return g_emotion.load();
  return EmoIdle;
}

float gGait = 0.0f, gGaitI = 0.0f; // walk cycle phase / strength (draw thread only)

void drawGhost(CmdList &v, float cx, float cy, float k, double t, int emo, bool talking) {
  emo = legacyEmo(emo);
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


struct HairPal { uint32_t main, dark; };
const HairPal kHair[10] = {{0xFFFF9EC7u, 0xFFF27DB0u}, {0xFFC3A6FFu, 0xFFA98BF2u}, {0xFF8FE3C8u, 0xFF6CCBAEu},
                          {0xFF8FD3FFu, 0xFF6DB8F0u}, {0xFFB8896Bu, 0xFF9A6E52u}, {0xFF4A4458u, 0xFF353043u},
                          {0xFFFFD98Au, 0xFFF2C46Au}, {0xFFFF7A7Au, 0xFFE55F5Fu}, {0xFFE3DDEBu, 0xFFC9C0D6u}, {0xFFD2C4F4u, 0xFFB7A6EAu}};
const uint32_t kEyes[6] = {0xFF7B61FFu, 0xFF4DA3FFu, 0xFF3DC98Au, 0xFFFF6FA8u, 0xFF9A6240u, 0xFFFFB82Eu};
const HairPal kOutfit[9] = {{0xFF9A86FFu, 0xFFB5A6FFu}, {0xFFFF8FB8u, 0xFFFFB0CFu}, {0xFF7FD9B5u, 0xFFA3E8CCu},
                            {0xFF6DB8F0u, 0xFF9BD0FAu}, {0xFFE85D75u, 0xFFF08A9Cu}, {0xFF4A4458u, 0xFF625B72u},
                            {0xFFFFC857u, 0xFFFFD98Au}, {0xFFF5F0FFu, 0xFFFFFFFFu}, {0xFFA8D8D8u, 0xFFC8B8F0u}};

void drawPet(CmdList &v, int pet, float px, float py, float k, double t) {
  const float ft = static_cast<float>(t);
  py -= std::fabs(std::sin(ft * 5.0f + 1.0f)) * 4.0f * k;
  const uint32_t dark = 0xFF3A2A4Eu;
  if (pet == 1) { // chick
    dCircle(v, px, py, 11 * k, 0xFFFFE08Au);
    dCircle(v, px - 4 * k, py + 3 * k, 5 * k, 0xFFFFD166u);
    dCircle(v, px + 4 * k, py - 3 * k, 1.7f * k, dark);
    dTri(v, px + 10 * k, py - 1 * k, px + 17 * k, py + 2 * k, px + 10 * k, py + 4.5f * k, 0xFFFF9F43u);
    dCircle(v, px + 1 * k, py + 4 * k, 2.5f * k, 0x66FF7A9Au);
  } else if (pet == 2) { // bunny plush
    dRect(v, px - 9 * k, py - 28 * k, 7 * k, 19 * k, 3.5f * k, 0xFFFFFFFFu);
    dRect(v, px + 2 * k, py - 28 * k, 7 * k, 19 * k, 3.5f * k, 0xFFFFFFFFu);
    dRect(v, px - 7.5f * k, py - 25 * k, 4 * k, 13 * k, 2 * k, 0xFFFFB6D1u);
    dRect(v, px + 3.5f * k, py - 25 * k, 4 * k, 13 * k, 2 * k, 0xFFFFB6D1u);
    dCircle(v, px, py, 13 * k, 0xFFFFFFFFu);
    dCircle(v, px - 4.5f * k, py - 2 * k, 1.7f * k, dark);
    dCircle(v, px + 4.5f * k, py - 2 * k, 1.7f * k, dark);
    dCircle(v, px, py + 2 * k, 1.8f * k, 0xFFFF7B8Fu);
  } else if (pet == 3) { // kitty
    dTri(v, px - 12 * k, py - 4 * k, px - 10 * k, py - 20 * k, px - 1 * k, py - 10 * k, 0xFFC9C0D6u);
    dTri(v, px + 12 * k, py - 4 * k, px + 10 * k, py - 20 * k, px + 1 * k, py - 10 * k, 0xFFC9C0D6u);
    dCircle(v, px, py, 13 * k, 0xFFC9C0D6u);
    dCircle(v, px - 4.5f * k, py - 1 * k, 1.8f * k, dark);
    dCircle(v, px + 4.5f * k, py - 1 * k, 1.8f * k, dark);
    dCircle(v, px, py + 2.5f * k, 1.6f * k, 0xFFFF7B8Fu);
    dLine(v, px - 14 * k, py + 1 * k, px - 7 * k, py + 2 * k, 1 * k, dark);
    dLine(v, px + 14 * k, py + 1 * k, px + 7 * k, py + 2 * k, 1 * k, dark);
  }
}

void drawGirl(CmdList &v, const Settings &st, float cx, float cy, float k, double t, int emo,
              bool talking) {
  emo = legacyEmo(emo);
  const HairPal hp = kHair[std::clamp(st.hairColor, 0, 9)];
  const HairPal op = kOutfit[std::clamp(st.outfit, 0, 8)];
  const uint32_t kIris = kEyes[std::clamp(st.eyeColor, 0, 5)];
  const uint32_t kDark = 0xFF3A2A4Eu, kSkin = 0xFFFFE6D6u, kMouth = 0xFF9B3558u;
  const uint32_t kHairC = hp.main, kHairDark = hp.dark, kDress = op.main;
  const int style = std::clamp(st.hairStyle, 0, 4);
  const float ft = static_cast<float>(t);
  const bool excited = emo == EmoHappy || emo == EmoLaugh || emo == EmoLove;
  const float hop = std::fabs(std::sin(ft * (excited ? 6.0f : 2.4f))) * (excited ? 9.0f : 4.0f) * k;
  const float tilt = std::sin(ft * 1.7f) * 3.0f * k; // head sways side to side
  const float groundY = cy + 124 * k;
  cy -= hop;
  const float sway = std::sin(ft * 3.2f) * 5.0f * k;
  const float hx0 = cx + tilt;

  dRect(v, cx - 34 * k, groundY - 2 * k, 68 * k, 9 * k, 4.5f * k, 0x22000000u);

  if (st.pet > 0) drawPet(v, st.pet, cx - 58 * k, groundY - 12 * k, k, t);

  // ---- hair behind the body ----
  dCircle(v, hx0, cy + 6 * k, 52 * k, kHairDark);
  switch (style) {
  case 0: // twin buns: short side locks
    dRect(v, hx0 - 54 * k, cy, 22 * k, 56 * k, 11 * k, kHairDark);
    dRect(v, hx0 + 32 * k, cy, 22 * k, 56 * k, 11 * k, kHairDark);
    dCircle(v, hx0 - 52 * k + sway, cy + 60 * k, 12 * k, kHairC);
    dCircle(v, hx0 + 52 * k - sway, cy + 60 * k, 12 * k, kHairC);
    break;
  case 1: // long twin tails
    dLine(v, hx0 - 52 * k, cy - 18 * k, hx0 - 66 * k + sway, cy + 78 * k, 24 * k, kHairDark);
    dLine(v, hx0 + 52 * k, cy - 18 * k, hx0 + 66 * k - sway, cy + 78 * k, 24 * k, kHairDark);
    dCircle(v, hx0 - 66 * k + sway, cy + 80 * k, 12 * k, kHairC);
    dCircle(v, hx0 + 66 * k - sway, cy + 80 * k, 12 * k, kHairC);
    break;
  case 2: // long straight
    dRect(v, hx0 - 56 * k, cy - 6 * k, 112 * k, 112 * k, 30 * k, kHairDark);
    break;
  case 3: // side ponytail
    dLine(v, hx0 + 46 * k, cy - 26 * k, hx0 + 70 * k + sway, cy + 62 * k, 28 * k, kHairDark);
    dCircle(v, hx0 + 70 * k + sway, cy + 66 * k, 14 * k, kHairC);
    dRect(v, hx0 - 54 * k, cy, 20 * k, 40 * k, 10 * k, kHairDark);
    break;
  default: // wavy bob
    dCircle(v, hx0, cy + 8 * k, 57 * k, kHairDark);
    for (int i = -3; i <= 3; ++i)
      dCircle(v, hx0 + static_cast<float>(i) * 17 * k, cy + (38 + ((i & 1) ? 7 : 0)) * k +
                  std::sin(ft * 2.5f + static_cast<float>(i)) * 1.5f * k, 12 * k, kHairDark);
    break;
  }

  // ---- legs + shoes ----
  const float gs0 = std::sin(gGait), gs1 = -gs0;
  const float lx0 = gs0 * 9.0f * gGaitI * k, lx1 = gs1 * 9.0f * gGaitI * k;
  const float lf0 = std::max(0.0f, std::cos(gGait)) * 7.0f * gGaitI * k;
  const float lf1 = std::max(0.0f, -std::cos(gGait)) * 7.0f * gGaitI * k;
  const uint32_t shoeC = st.outfit == 8 ? 0xFFC9B8F0u : 0xFFFF6F91u;
  dRect(v, cx - 17 * k + lx0, cy + 88 * k, 11 * k, 28 * k + hop - lf0, 5 * k, kSkin);
  dRect(v, cx + 6 * k + lx1, cy + 88 * k, 11 * k, 28 * k + hop - lf1, 5 * k, kSkin);
  dCircle(v, cx - 12 * k + lx0, groundY - 4 * k - lf0, 9 * k, shoeC);
  dCircle(v, cx + 12 * k + lx1, groundY - 4 * k - lf1, 9 * k, shoeC);

  // ---- dress ----
  dRect(v, cx - 26 * k, cy + 42 * k, 52 * k, 50 * k, 15 * k, kDress);
  dRect(v, cx - 36 * k, cy + 76 * k, 72 * k, 16 * k, 8 * k, op.dark);
  dTri(v, cx - 10 * k, cy + 44 * k, cx + 10 * k, cy + 44 * k, cx, cy + 58 * k, 0xFFFFFFFFu);
  dCircle(v, cx, cy + 60 * k, 4 * k, 0xFFFFD166u);
  if (st.outfit == 8) { // maid: white apron, frill hem, bows
    dRect(v, cx - 17 * k, cy + 54 * k, 34 * k, 36 * k, 10 * k, 0xFFFFFFFFu);
    for (int i = -4; i <= 4; ++i) dCircle(v, cx + static_cast<float>(i) * 8.5f * k, cy + 92 * k, 5.5f * k, 0xFFFFFFFFu);
    dTri(v, cx, cy + 46 * k, cx - 13 * k, cy + 38 * k, cx - 13 * k, cy + 54 * k, 0xFFFF9EC7u);
    dTri(v, cx, cy + 46 * k, cx + 13 * k, cy + 38 * k, cx + 13 * k, cy + 54 * k, 0xFFFF9EC7u);
    dCircle(v, cx, cy + 46 * k, 4 * k, 0xFFF27DB0u);
    dCircle(v, cx - 8 * k, cy + 80 * k, 3.5f * k, 0xFFFF9EC7u);
  }

  // ---- arms ----
  const float wave = excited ? std::sin(ft * 10.0f) * 12.0f * k : std::sin(ft * 2.0f) * 3.0f * k;
  const float armS = std::sin(gGait) * 9.0f * gGaitI * k;
  dLine(v, cx - 24 * k, cy + 52 * k, cx - 38 * k + armS * 0.5f, cy + 72 * k + std::sin(ft * 2.0f) * 3 * k, 9 * k, kSkin);
  dCircle(v, cx - 38 * k + armS * 0.5f, cy + 74 * k + std::sin(ft * 2.0f) * 3 * k, 6.5f * k, kSkin);
  const float hx = cx + 42 * k - armS * 0.5f, hy = excited ? cy + 36 * k + wave : cy + 74 * k + wave * 0.3f;
  dLine(v, cx + 24 * k, cy + 52 * k, hx, hy, 9 * k, kSkin);
  dCircle(v, hx, hy, 6.5f * k, kSkin);

  // long straight: locks fall in front of the shoulders
  if (style == 2) {
    dRect(v, hx0 - 52 * k, cy + 6 * k, 17 * k, 80 * k, 8 * k, kHairC);
    dRect(v, hx0 + 35 * k, cy + 6 * k, 17 * k, 80 * k, 8 * k, kHairC);
  }

  // ---- head ----
  dCircle(v, hx0, cy, 46 * k, kSkin);

  // cat ears sit behind the fringe
  if (st.accessory == 2) {
    dTri(v, hx0 - 42 * k, cy - 22 * k, hx0 - 36 * k, cy - 64 * k, hx0 - 10 * k, cy - 40 * k, kHairDark);
    dTri(v, hx0 + 42 * k, cy - 22 * k, hx0 + 36 * k, cy - 64 * k, hx0 + 10 * k, cy - 40 * k, kHairDark);
    dTri(v, hx0 - 37 * k, cy - 32 * k, hx0 - 34 * k, cy - 55 * k, hx0 - 19 * k, cy - 40 * k, 0xFFFFB6D1u);
    dTri(v, hx0 + 37 * k, cy - 32 * k, hx0 + 34 * k, cy - 55 * k, hx0 + 19 * k, cy - 40 * k, 0xFFFFB6D1u);
  }
  if (style == 0) { // buns
    dCircle(v, hx0 - 40 * k, cy - 42 * k, 16 * k, kHairC);
    dCircle(v, hx0 + 40 * k, cy - 42 * k, 16 * k, kHairC);
    dCircle(v, hx0 - 40 * k, cy - 30 * k, 5 * k, 0xFFFFD166u);
    dCircle(v, hx0 + 40 * k, cy - 30 * k, 5 * k, 0xFFFFD166u);
  } else if (style == 1) { // tail bands
    dCircle(v, hx0 - 50 * k, cy - 14 * k, 7 * k, 0xFFFFD166u);
    dCircle(v, hx0 + 50 * k, cy - 14 * k, 7 * k, 0xFFFFD166u);
  } else if (style == 3) {
    dCircle(v, hx0 + 46 * k, cy - 26 * k, 7 * k, 0xFFFFD166u);
  }

  // fringe
  dCircle(v, hx0 - 28 * k, cy - 32 * k, 21 * k, kHairC);
  dCircle(v, hx0, cy - 38 * k, 24 * k, kHairC);
  dCircle(v, hx0 + 28 * k, cy - 32 * k, 21 * k, kHairC);
  dTri(v, hx0 - 12 * k, cy - 20 * k, hx0 + 4 * k, cy - 20 * k, hx0 - 4 * k, cy - 4 * k, kHairC);
  dTri(v, hx0 + 8 * k, cy - 22 * k, hx0 + 24 * k, cy - 20 * k, hx0 + 18 * k, cy - 8 * k, kHairC);
  dTri(v, hx0 - 38 * k, cy - 18 * k, hx0 - 22 * k, cy - 22 * k, hx0 - 32 * k, cy - 4 * k, kHairC);
  if (style == 4) { // bob side locks
    dCircle(v, hx0 - 44 * k, cy - 6 * k, 12 * k, kHairC);
    dCircle(v, hx0 + 44 * k, cy - 6 * k, 12 * k, kHairC);
  }

  if (st.outfit == 8) { // ruffled maid headband + mint hair bows
    for (int i = -4; i <= 4; ++i)
      dCircle(v, hx0 + static_cast<float>(i) * 9.5f * k, cy - 50 * k + std::fabs(static_cast<float>(i)) * 1.8f * k, 7 * k, 0xFFFFFFFFu);
    dCircle(v, hx0 - 40 * k, cy - 12 * k, 6 * k, 0xFF9ED8D0u);
    dCircle(v, hx0 + 40 * k, cy - 12 * k, 6 * k, 0xFF9ED8D0u);
  }

  // accessories
  switch (st.accessory) {
  case 0: // bow
    dTri(v, hx0 + 32 * k, cy - 38 * k, hx0 + 16 * k, cy - 50 * k, hx0 + 16 * k, cy - 26 * k, 0xFFFF5C8Au);
    dTri(v, hx0 + 32 * k, cy - 38 * k, hx0 + 48 * k, cy - 50 * k, hx0 + 48 * k, cy - 26 * k, 0xFFFF5C8Au);
    dCircle(v, hx0 + 32 * k, cy - 38 * k, 5 * k, 0xFFFF3D75u);
    break;
  case 1: // flower
    for (int i = 0; i < 5; ++i) {
      const float a = static_cast<float>(i) * 1.2566f;
      dCircle(v, hx0 + 32 * k + std::cos(a) * 8 * k, cy - 36 * k + std::sin(a) * 8 * k, 6 * k, 0xFFFFFFFFu);
    }
    dCircle(v, hx0 + 32 * k, cy - 36 * k, 5 * k, 0xFFFFD166u);
    break;
  case 3: // star clip
    dSparkle(v, hx0 + 22 * k, cy - 34 * k, 6.5f * k, 0xFFFFE680u);
    break;
  case 4: // straw hat
    dRect(v, hx0 - 58 * k, cy - 50 * k, 116 * k, 13 * k, 6.5f * k, 0xFFE9C77Bu);
    dRect(v, hx0 - 36 * k, cy - 80 * k, 72 * k, 34 * k, 12 * k, 0xFFF3D690u);
    dRect(v, hx0 - 36 * k, cy - 56 * k, 72 * k, 9 * k, 0, 0xFF7FD9B5u);
    dCircle(v, hx0 + 22 * k, cy - 56 * k, 6 * k, 0xFFFFFFFFu);
    dCircle(v, hx0 + 22 * k, cy - 56 * k, 3 * k, 0xFFFFD166u);
    break;
  default:
    break;
  }

  // cheeks
  uint32_t blush = 0x77FF7A9Au;
  if (emo == EmoShy || emo == EmoLove) blush = 0xBBFF5C84u;
  if (emo == EmoAngry) blush = 0xAAFF5050u;
  dCircle(v, hx0 - 29 * k, cy + 15 * k, 8 * k, blush);
  dCircle(v, hx0 + 29 * k, cy + 15 * k, 8 * k, blush);

  // eyes (big and sparkly)
  const bool blink = std::fmod(ft + 1.3f, 3.6f) < 0.13f;
  for (int side = -1; side <= 1; side += 2) {
    const float sd = static_cast<float>(side);
    const float ex = hx0 + sd * 18 * k, ey = cy + 2 * k;
    auto bigEye = [&](float r, float lookX, float lookY) {
      dCircle(v, ex, ey, r + 1.6f * k, kDark);
      dCircle(v, ex, ey, r, kIris);
      dCircle(v, ex + lookX, ey + lookY + 1.5f * k, r * 0.62f, 0xFF2E2150u);
      dCircle(v, ex + 3.2f * k + lookX, ey - 3.6f * k + lookY, r * 0.34f, 0xFFFFFFFFu);
      dCircle(v, ex - 3 * k + lookX, ey + 3.4f * k + lookY, r * 0.17f, 0xCCFFFFFFu);
    };
    switch (emo) {
    case EmoHappy:
    case EmoLaugh:
      dLine(v, ex - 8 * k, ey + 4 * k, ex, ey - 5 * k, 3 * k, kDark);
      dLine(v, ex, ey - 5 * k, ex + 8 * k, ey + 4 * k, 3 * k, kDark);
      break;
    case EmoLove: {
      const float S = 9.5f * k * (1.0f + 0.12f * std::sin(ft * 8.0f));
      dHeart(v, ex, ey, S, 0xFFFF4F93u);
      break;
    }
    case EmoSurprised:
      bigEye(11.5f * k, 0, 0);
      break;
    case EmoScared:
      bigEye(10 * k, std::sin(ft * 22.0f) * 1.5f * k, 0);
      break;
    case EmoShy:
      bigEye(8.5f * k, -sd * 2 * k, 3 * k);
      break;
    default:
      if (blink) dLine(v, ex - 8 * k, ey + 1 * k, ex + 8 * k, ey + 1 * k, 3 * k, kDark);
      else bigEye(9.5f * k, emo == EmoThinking ? 2.5f * k : 0.0f, emo == EmoThinking ? -3.0f * k : 0.0f);
      break;
    }
    if (emo == EmoSad) {
      dLine(v, ex - sd * 8 * k, ey - 13 * k, ex + sd * 7 * k, ey - 19 * k, 2.6f * k, kDark);
      dCircle(v, ex - sd * 3 * k, ey + 14 * k + std::fmod(ft * 16.0f, 16.0f) * k, 3.6f * k, 0xCC6EC8FFu);
    }
    if (emo == EmoAngry)
      dLine(v, ex - sd * 8 * k, ey - 19 * k, ex + sd * 7 * k, ey - 12 * k, 3 * k, kDark);
  }

  // mouth
  const float mx = hx0, my = cy + 24 * k;
  if (talking) {
    const float open = std::sin(ft * 17.0f) * 0.5f + 0.5f;
    dCircle(v, mx, my + 3 * k, (3.0f + 4.0f * open) * k, kMouth);
  } else {
    switch (emo) {
    case EmoSad:
      dLine(v, mx - 6 * k, my + 5 * k, mx, my, 2.4f * k, kMouth);
      dLine(v, mx, my, mx + 6 * k, my + 5 * k, 2.4f * k, kMouth);
      break;
    case EmoSurprised:
      dCircle(v, mx, my + 3 * k, 4.5f * k, kMouth);
      break;
    case EmoAngry:
      dLine(v, mx - 6 * k, my + 4 * k, mx + 6 * k, my + 2 * k, 2.6f * k, kMouth);
      break;
    case EmoLaugh:
      dRect(v, mx - 10 * k, my - 2 * k, 20 * k, 12 * k, 6 * k, kMouth);
      dCircle(v, mx, my + 8 * k, 4 * k, 0xFFFF7B8Fu);
      break;
    case EmoScared:
      dLine(v, mx - 8 * k, my + 3 * k, mx - 4 * k, my, 2.2f * k, kMouth);
      dLine(v, mx - 4 * k, my, mx, my + 3 * k, 2.2f * k, kMouth);
      dLine(v, mx, my + 3 * k, mx + 4 * k, my, 2.2f * k, kMouth);
      dLine(v, mx + 4 * k, my, mx + 8 * k, my + 3 * k, 2.2f * k, kMouth);
      break;
    default: // cute "w" mouth
      dLine(v, mx - 7 * k, my, mx - 3.5f * k, my + 4 * k, 2.2f * k, kMouth);
      dLine(v, mx - 3.5f * k, my + 4 * k, mx, my, 2.2f * k, kMouth);
      dLine(v, mx, my, mx + 3.5f * k, my + 4 * k, 2.2f * k, kMouth);
      dLine(v, mx + 3.5f * k, my + 4 * k, mx + 7 * k, my, 2.2f * k, kMouth);
      break;
    }
  }

  // extras
  if (emo == EmoLove) {
    const float r = std::fmod(ft * 28.0f, 60.0f);
    dHeart(v, cx + 56 * k + std::sin(ft * 3.0f) * 6 * k, cy - 20 * k - r * k, 8 * k, 0xCCFF4F93u);
    const float r2 = std::fmod(ft * 28.0f + 30.0f, 60.0f);
    dHeart(v, cx - 58 * k + std::sin(ft * 3.0f + 2.0f) * 6 * k, cy - 20 * k - r2 * k, 6 * k, 0xAAFF86B6u);
  }
  if (emo == EmoHappy || emo == EmoLaugh) {
    const float a = 0.6f + 0.4f * std::sin(ft * 6.0f);
    dSparkle(v, cx - 64 * k, cy - 40 * k, 9 * k * a, 0xFFFFE680u);
    dSparkle(v, cx + 66 * k, cy - 56 * k, 7 * k * (1.2f - a * 0.4f), 0xFFFFE680u);
  }
  if (emo == EmoScared) dCircle(v, cx + 46 * k, cy - 20 * k + std::fmod(ft * 10.0f, 8.0f) * k, 4 * k, 0xCC6EC8FFu);
  if (emo == EmoSurprised) dText(v, cx + 58 * k, cy - 46 * k, 32 * k, 0xFFFFE680u, "!");
  if (emo == EmoAngry) dText(v, cx + 50 * k, cy - 46 * k, 26 * k, 0xFFFF5050u, "#");
  if (emo == EmoThinking) {
    for (int i = 0; i < 3; ++i) {
      const float ph = std::fmod(ft * 2.0f + static_cast<float>(i) * 0.33f, 1.0f);
      dCircle(v, cx + (54 + 11 * static_cast<float>(i)) * k, cy - (34 + 9 * static_cast<float>(i)) * k,
              (2.8f + 2.8f * (ph < 0.5f ? ph : 1.0f - ph) * 2.0f) * k, 0xDDFFFFFFu);
    }
  }
  const float tw = 0.5f + 0.5f * std::sin(ft * 2.5f);
  dSparkle(v, cx - 70 * k, cy + 30 * k, 5 * k * tw, 0xAAFFFFFFu);
  dSparkle(v, cx + 72 * k, cy + 10 * k, 4 * k * (1.0f - tw), 0xAAFFFFFFu);
}

// ---------------------------------------------------------------------------
// "My picture": load a PNG/JPG the player picks, cut the background out, draw it
// ---------------------------------------------------------------------------

uint32_t fadeColor(uint32_t c, float a);

struct PicSlot {
  std::string id;
  int w = 0, h = 0;
  bool ready = false;
};
PicSlot g_pic[6];
std::mutex g_picMutex;
std::atomic<int> g_picGen{0};

std::string picFilePath(int slot) {
  if (g_settingsPath.empty()) return {};
  return (std::filesystem::path(g_settingsPath).parent_path() / ("friend" + std::to_string(slot) + ".img")).string();
}

bool decodePicture(int slot, const std::vector<unsigned char> &bytes, bool removeBg) {
  if (slot < 0 || slot > 5) return false;
  int w = 0, h = 0, comp = 0;
  unsigned char *raw = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &comp, 4);
  if (!raw) return false;
  std::vector<unsigned char> px(raw, raw + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
  stbi_image_free(raw);

  // shrink to at most 420 px on the long side (box filter)
  const int maxEdge = 420;
  if (std::max(w, h) > maxEdge) {
    const float sc = static_cast<float>(maxEdge) / static_cast<float>(std::max(w, h));
    const int nw = std::max(1, static_cast<int>(static_cast<float>(w) * sc));
    const int nh = std::max(1, static_cast<int>(static_cast<float>(h) * sc));
    std::vector<unsigned char> out(static_cast<size_t>(nw) * static_cast<size_t>(nh) * 4);
    for (int y = 0; y < nh; ++y) {
      const int y0 = y * h / nh, y1 = std::max(y0 + 1, (y + 1) * h / nh);
      for (int x = 0; x < nw; ++x) {
        const int x0 = x * w / nw, x1 = std::max(x0 + 1, (x + 1) * w / nw);
        unsigned sum[4] = {0, 0, 0, 0};
        unsigned n = 0;
        for (int yy = y0; yy < y1; ++yy)
          for (int xx = x0; xx < x1; ++xx) {
            const unsigned char *p = &px[(static_cast<size_t>(yy) * static_cast<size_t>(w) + static_cast<size_t>(xx)) * 4];
            for (int c = 0; c < 4; ++c) sum[c] += p[c];
            ++n;
          }
        unsigned char *o = &out[(static_cast<size_t>(y) * static_cast<size_t>(nw) + static_cast<size_t>(x)) * 4];
        for (int c = 0; c < 4; ++c) o[c] = static_cast<unsigned char>(sum[c] / n);
      }
    }
    px.swap(out);
    w = nw;
    h = nh;
  }

  auto at = [&](int x, int y) { return &px[(static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4]; };

  // already transparent around the edges (a cut-out PNG)? then leave it alone
  if (at(0, 0)[3] < 200 || at(w - 1, 0)[3] < 200 || at(0, h - 1)[3] < 200 || at(w - 1, h - 1)[3] < 200)
    removeBg = false;

  if (removeBg) {
    const unsigned char *c4[4] = {at(0, 0), at(w - 1, 0), at(0, h - 1), at(w - 1, h - 1)};
    int mean[3] = {0, 0, 0};
    for (auto *c : c4)
      for (int i = 0; i < 3; ++i) mean[i] += c[i];
    for (int &m : mean) m /= 4;
    bool agree = true;
    for (auto *c : c4) {
      const int d = std::abs(c[0] - mean[0]) + std::abs(c[1] - mean[1]) + std::abs(c[2] - mean[2]);
      if (d > 90) agree = false;
    }
    if (agree) {
      auto dist = [&](const unsigned char *p) {
        return std::abs(p[0] - mean[0]) + std::abs(p[1] - mean[1]) + std::abs(p[2] - mean[2]);
      };
      std::vector<unsigned char> seen(static_cast<size_t>(w) * static_cast<size_t>(h), 0);
      std::vector<int> stack;
      auto push = [&](int x, int y) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
        if (seen[idx]) return;
        if (dist(at(x, y)) > 70) return;
        seen[idx] = 1;
        stack.push_back(static_cast<int>(idx));
      };
      for (int x = 0; x < w; ++x) { push(x, 0); push(x, h - 1); }
      for (int y = 0; y < h; ++y) { push(0, y); push(w - 1, y); }
      while (!stack.empty()) {
        const int idx = stack.back();
        stack.pop_back();
        const int x = idx % w, y = idx / w;
        push(x + 1, y); push(x - 1, y); push(x, y + 1); push(x, y - 1);
      }
      for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
          const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
          if (seen[idx]) {
            at(x, y)[3] = 0;
          } else {
            bool edge = false;
            for (int dy = -1; dy <= 1 && !edge; ++dy)
              for (int dx = -1; dx <= 1; ++dx) {
                const int nx = x + dx, ny = y + dy;
                if (nx >= 0 && ny >= 0 && nx < w && ny < h &&
                    seen[static_cast<size_t>(ny) * static_cast<size_t>(w) + static_cast<size_t>(nx)]) {
                  edge = true;
                  break;
                }
              }
            if (edge && dist(at(x, y)) < 140) at(x, y)[3] = 120;
          }
        }
    }
  }

  // crop empty margins
  int minX = w, minY = h, maxX = -1, maxY = -1;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
      if (at(x, y)[3] > 20) {
        minX = std::min(minX, x); maxX = std::max(maxX, x);
        minY = std::min(minY, y); maxY = std::max(maxY, y);
      }
  if (maxX < minX || maxY < minY) return false;
  const int cw = maxX - minX + 1, ch = maxY - minY + 1;
  std::vector<unsigned char> crop(static_cast<size_t>(cw) * static_cast<size_t>(ch) * 4);
  for (int y = 0; y < ch; ++y)
    std::copy_n(at(minX, minY + y), static_cast<size_t>(cw) * 4, &crop[static_cast<size_t>(y) * static_cast<size_t>(cw) * 4]);

  const int gen = ++g_picGen;
  const std::string id = "ai_chat_gothic.friend." + std::to_string(slot) + "." + std::to_string(gen);
  if (!pl::modmenu::registerImage(id, crop, cw, ch)) return false;
  {
    std::lock_guard<std::mutex> lock(g_picMutex);
    g_pic[slot].id = id;
    g_pic[slot].w = cw;
    g_pic[slot].h = ch;
    g_pic[slot].ready = true;
  }
  return true;
}

// Base64 -> bytes (for the girl pictures built into the module).
std::vector<unsigned char> base64Decode(const char *in) {
  std::vector<unsigned char> out;
  int val = 0, bits = -8;
  for (const char *p = in; *p; ++p) {
    const char c = *p;
    int v;
    if (c >= 'A' && c <= 'Z') v = c - 'A';
    else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
    else if (c >= '0' && c <= '9') v = c - '0' + 52;
    else if (c == '+') v = 62;
    else if (c == '/') v = 63;
    else continue;
    val = (val << 6) | v;
    bits += 6;
    if (bits >= 0) {
      out.push_back(static_cast<unsigned char>((val >> bits) & 0xFF));
      bits -= 8;
    }
  }
  return out;
}

// Fill any empty picture slot with the built-in Gothic girl, so she shows up with no setup.
void loadGothicFrames() {
  for (int slot = 0; slot < 6; ++slot) {
    {
      std::lock_guard<std::mutex> lock(g_picMutex);
      if (g_pic[slot].ready) continue;
    }
    const std::vector<unsigned char> bytes = base64Decode(kGothicFrameB64[slot]);
    decodePicture(slot, bytes, false);
  }
}

bool loadPictureFile(int slot, bool removeBg) {
  const std::string path = picFilePath(slot);
  if (path.empty()) return false;
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  if (bytes.empty()) return false;
  return decodePicture(slot, bytes, removeBg);
}

bool anyPictureReady() {
  std::lock_guard<std::mutex> lock(g_picMutex);
  return g_pic[0].ready;
}

// Which picture fits the feeling? Falls back to the normal one.
int pictureSlotFor(int emo) {
  int want = 0;
  switch (emo) {
  case EmoHappy: case EmoLaugh: case EmoLove: case EmoExcited: case EmoWink: want = 1; break;
  case EmoCry: want = 4; break;
  case EmoPout: want = 5; break;
  case EmoSad: want = 2; break;
  case EmoAngry: want = 3; break;
  case EmoScared: want = 4; break;
  case EmoShy: case EmoThinking: case EmoSurprised: want = 5; break;
  default: want = 0; break;
  }
  std::lock_guard<std::mutex> lock(g_picMutex);
  if (g_pic[want].ready) return want;
  if (g_pic[0].ready) return 0;
  return -1;
}

// ---------------------------------------------------------------------------
// Bee mode: she flies in lazy loops around the player and drifts with the camera
// ---------------------------------------------------------------------------

std::atomic<double> g_pathT{0.0};
std::atomic<double> g_lastDrawT{0.0};
std::atomic<float> g_lookAccX{0.0f}, g_lookAccY{0.0f};
std::atomic<float> g_offX{0.0f}, g_offY{0.0f};
std::atomic<bool> g_walking{false};
float gHop = 0.0f, gSway = 0.0f, gSquash = 0.0f; // walk-cycle motion in units of k (draw thread only)
std::atomic<float> g_fx{0.0f}, g_fy{0.0f}, g_fk{0.0f}; // where she was last drawn (for taps)
std::atomic<double> g_tapT{-100.0};
std::atomic<int> g_tapCount{0};
std::atomic<double> g_lastTap{-100.0};

struct FlyPoint {
  float x, y;
};
FlyPoint flyPoint(float W, float H, double pt, float offX, float offY) {
  const float a = static_cast<float>(pt) * 0.62f;
  const float r = 0.86f + 0.14f * std::sin(static_cast<float>(pt) * 0.37f);
  const float cx0 = W * 0.5f, cy0 = H * 0.40f;
  FlyPoint p;
  p.x = cx0 + W * 0.21f * r * std::cos(a) + std::sin(static_cast<float>(pt) * 9.0f) * 3.0f + offX;
  p.y = cy0 + H * 0.14f * r * std::sin(a) + std::sin(static_cast<float>(pt) * 1.9f) * H * 0.02f +
        std::sin(static_cast<float>(pt) * 7.3f) * 4.0f + offY;
  return p;
}

// Called every frame: advances the flight clock and eases the camera drift.
void stepFlight(double t) {
  double last = g_lastDrawT.exchange(t);
  double dt = t - last;
  if (dt < 0 || dt > 0.2) dt = 0.04;
  g_pathT = g_pathT.load() + dt * (g_walking.load() ? 2.1 : 1.0);
  float ax = g_lookAccX.load(), ay = g_lookAccY.load();
  const float tx = std::clamp(-ax * 0.5f, -110.0f, 110.0f);
  const float ty = std::clamp(-ay * 0.5f, -80.0f, 80.0f);
  g_offX = g_offX.load() + (tx - g_offX.load()) * 0.14f;
  g_offY = g_offY.load() + (ty - g_offY.load()) * 0.14f;
  g_lookAccX = ax * 0.88f;
  g_lookAccY = ay * 0.88f;
}

void drawWings(CmdList &v, float cx, float cy, float k, double t, bool fast) {
  const float ft = static_cast<float>(t);
  const float flap = 0.25f + 0.75f * std::fabs(std::sin(ft * (fast ? 30.0f : 20.0f)));
  for (int side = -1; side <= 1; side += 2) {
    const float sd = static_cast<float>(side);
    const float ang = 0.15f + 0.65f * flap; // wing angle up from horizontal
    for (int part = 0; part < 2; ++part) {
      const float len = (part == 0 ? 70.0f : 48.0f) * k;
      const float a = ang + (part == 0 ? 0.0f : -0.55f);
      const float tx = cx + sd * (30 * k + std::cos(a) * len);
      const float ty = cy - std::sin(a) * len * 0.9f;
      for (int i = 1; i <= 4; ++i) {
        const float f = static_cast<float>(i) / 4.0f;
        dCircle(v, cx + sd * 30 * k + (tx - cx - sd * 30 * k) * f, cy + (ty - cy) * f,
                (7.0f + 14.0f * f) * k * (part == 0 ? 1.0f : 0.8f), 0xB8F4FBFFu);
      }
    }
  }
}

void drawFlightTrail(CmdList &v, float W, float H, double pt, float k, float offX, float offY) {
  for (int i = 7; i >= 1; --i) {
    const FlyPoint p = flyPoint(W, H, pt - static_cast<double>(i) * 0.05, offX, offY);
    const float a = 1.0f - static_cast<float>(i) / 8.0f;
    if (i % 2 == 0) dSparkle(v, p.x, p.y + 40 * k, (3.0f + 4.0f * a) * k, fadeColor(0xFFFFE680u, a * 0.8f));
    else dCircle(v, p.x, p.y + 40 * k, (2.0f + 3.0f * a) * k, fadeColor(0xFFFFFFFFu, a * 0.6f));
  }
}

void drawEmotionFx(CmdList &v, float cx, float topY, float k, double t, int emo) {
  const float ft = static_cast<float>(t);
  if (emo == EmoLove) {
    const float r = std::fmod(ft * 28.0f, 60.0f);
    dHeart(v, cx + 40 * k + std::sin(ft * 3.0f) * 6 * k, topY + 10 * k - r * k, 8 * k, 0xCCFF4F93u);
    const float r2 = std::fmod(ft * 28.0f + 30.0f, 60.0f);
    dHeart(v, cx - 42 * k + std::sin(ft * 3.0f + 2.0f) * 6 * k, topY + 10 * k - r2 * k, 6 * k, 0xAAFF86B6u);
  }
  if (emo == EmoHappy || emo == EmoLaugh) {
    const float a = 0.6f + 0.4f * std::sin(ft * 6.0f);
    dSparkle(v, cx - 50 * k, topY + 10 * k, 9 * k * a, 0xFFFFE680u);
    dSparkle(v, cx + 52 * k, topY - 6 * k, 7 * k * (1.2f - a * 0.4f), 0xFFFFE680u);
  }
  if (emo == EmoSad) dCircle(v, cx + 24 * k, topY + 60 * k + std::fmod(ft * 16.0f, 30.0f) * k, 4 * k, 0xCC6EC8FFu);
  if (emo == EmoScared) dCircle(v, cx + 40 * k, topY + 20 * k + std::fmod(ft * 10.0f, 12.0f) * k, 4 * k, 0xCC6EC8FFu);
  if (emo == EmoSurprised) dText(v, cx + 44 * k, topY + 14 * k, 32 * k, 0xFFFFE680u, "!");
  if (emo == EmoAngry) dText(v, cx + 40 * k, topY + 14 * k, 26 * k, 0xFFFF5050u, "#");
  if (emo == EmoThinking) {
    for (int i = 0; i < 3; ++i) {
      const float ph = std::fmod(ft * 2.0f + static_cast<float>(i) * 0.33f, 1.0f);
      dCircle(v, cx + (44 + 11 * static_cast<float>(i)) * k, topY + (14 - 9 * static_cast<float>(i)) * k,
              (2.8f + 2.8f * (ph < 0.5f ? ph : 1.0f - ph) * 2.0f) * k, 0xDDFFFFFFu);
    }
  }
}

void drawPicture(CmdList &v, const Settings &, float cx, float cy, float k, double t, int emo,
                 bool talking) {
  const int slot = pictureSlotFor(emo);
  if (slot < 0) return;
  std::string id;
  int pw, ph;
  {
    std::lock_guard<std::mutex> lock(g_picMutex);
    id = g_pic[slot].id;
    pw = g_pic[slot].w;
    ph = g_pic[slot].h;
  }
  const float ft = static_cast<float>(t);
  const float aspect = static_cast<float>(std::max(1, pw)) / static_cast<float>(std::max(1, ph));
  float h = 215.0f * k;
  float w = h * aspect;
  if (w > 260.0f * k) {
    w = 260.0f * k;
    h = w / aspect;
  }
  const bool excited = emo == EmoHappy || emo == EmoLaugh || emo == EmoLove;
  const float hop = std::fabs(std::sin(ft * (excited ? 6.0f : 2.4f))) * (excited ? 9.0f : 4.0f) * k;
  const float pulse = (talking ? 0.045f * std::sin(ft * 17.0f) : 0.02f * std::sin(ft * 2.4f)) + gSquash;
  const float w2 = w * (1.0f + pulse), h2 = h * (1.0f - pulse);
  const float bottom = cy + 119 * k + gHop * k; // gHop is negative when she is in the air
  const float top = bottom - h2 - hop;
  const float air = std::max(0.0f, -gHop * k) + hop;
  dRect(v, cx - w * 0.3f, cy + 117 * k, w * 0.6f * (1.0f - std::min(0.3f, air / (300.0f * k))), 9 * k, 4.5f * k, 0x33000000u);
  DrawCmd c;
  c.type = DrawType::Image;
  c.x = cx - w2 / 2;
  c.y = top;
  c.w = w2;
  c.h = h2;
  c.color = 0xFFFFFFFFu;
  c.imageId = id;
  v.push_back(std::move(c));
  drawEmotionFx(v, cx, top, k, t, emo);
}

// Walk mode: she strolls along the ground near the bottom of the screen, walks faster
// (with a hop-hop gait) while you push the move stick, and stands/wanders when you stop.
struct WalkState {
  float x = -1.0f, dir = 1.0f, intensity = 0.0f, phase = 0.0f;
  double last = 0.0, nextSwitch = 0.0;
  bool moving = true;
};
WalkState g_walk;

float rnd01(double t) {
  const double x = std::sin(t * 12.9898) * 43758.5453;
  return static_cast<float>(x - std::floor(x));
}

// returns the x position (feet line y is H*0.84); sets gHop/gSway/gSquash
float stepWalk(double t, float W, float H, double tapT) {
  WalkState &w = g_walk;
  double dt = t - w.last;
  w.last = t;
  if (dt < 0 || dt > 0.2) dt = 0.04;
  const float sc = H / 720.0f;
  const float xmin = W * 0.16f, xmax = W * 0.60f;
  if (w.x < 0) w.x = W * 0.35f;
  const bool playerWalks = g_walking.load();
  if (!playerWalks && t > w.nextSwitch) {
    w.moving = !w.moving || rnd01(t) < 0.25f;
    if (rnd01(t * 1.7) < 0.5f) w.dir = -w.dir;
    w.nextSwitch = t + 1.8 + 2.5 * rnd01(t * 3.1);
  }
  const bool go = playerWalks || w.moving;
  const float target = playerWalks ? 1.0f : (go ? 0.45f : 0.0f);
  w.intensity += (target - w.intensity) * 0.12f;
  const float speed = (30.0f + 150.0f * w.intensity) * sc;
  if (go) w.x += w.dir * speed * static_cast<float>(dt);
  if (w.x > xmax) { w.x = xmax; w.dir = -1.0f; }
  if (w.x < xmin) { w.x = xmin; w.dir = 1.0f; }
  w.phase += static_cast<float>(dt) * (5.0f + 9.0f * w.intensity);
  gGait = w.phase;
  gGaitI = w.intensity;
  const float step = std::fabs(std::sin(w.phase));
  gHop = -step * 9.0f * w.intensity;
  gSway = std::sin(w.phase) * 4.0f * w.intensity;
  gSquash = (std::cos(w.phase * 2.0f) * 0.035f) * w.intensity;
  const float since = static_cast<float>(t - tapT);
  if (since >= 0 && since < 0.9f) { // tapped: little jump
    gHop -= std::fabs(std::sin(since * 9.0f)) * 38.0f * (1.0f - since / 0.9f);
    gSquash += 0.05f * std::sin(since * 18.0f) * (1.0f - since / 0.9f);
  }
  return w.x;
}

// ---------------------------------------------------------------------------
// Blocky "game style" character: little Minecraft-like cubes with a pixel face
// ---------------------------------------------------------------------------
struct P2 {
  float x, y;
};
uint32_t shadeCol(uint32_t c, float f) {
  auto ch = [&](int sh) {
    return std::clamp(static_cast<int>(static_cast<float>((c >> sh) & 0xFF) * f), 0, 255);
  };
  return (c & 0xFF000000u) | (static_cast<uint32_t>(ch(16)) << 16) | (static_cast<uint32_t>(ch(8)) << 8) |
         static_cast<uint32_t>(ch(0));
}
void dQuad(CmdList &v, P2 a, P2 b, P2 c, P2 d, uint32_t col) {
  dTri(v, a.x, a.y, b.x, b.y, c.x, c.y, col);
  dTri(v, a.x, a.y, c.x, c.y, d.x, d.y, col);
}
// p = TL, TR, BR, BL of the front face; the cube's depth is pushed up and to the right.
void dExtrude(CmdList &v, const P2 p[4], float depth, uint32_t col) {
  const float ox = depth * 0.5f, oy = -depth * 0.35f;
  const uint32_t dark = shadeCol(col, 0.7f), light = shadeCol(col, 1.1f);
  P2 q[4];
  for (int i = 0; i < 4; ++i) q[i] = {p[i].x + ox, p[i].y + oy};
  dQuad(v, q[0], q[1], q[2], q[3], dark);
  for (int i = 3; i >= 0; --i) {
    const int j = (i + 1) % 4;
    dQuad(v, p[i], p[j], q[j], q[i], i == 0 ? light : dark);
  }
  dQuad(v, p[0], p[1], p[2], p[3], col);
}
void dBox(CmdList &v, float x, float y, float w, float h, float depth, uint32_t col) {
  const P2 p[4] = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
  dExtrude(v, p, depth, col);
}
// A limb from a pivot to a foot point, split in coloured segments (t0..t1 along the limb).
void dLimb(CmdList &v, P2 pv, P2 ft, float w, float depth, float t0, float t1, uint32_t col) {
  const float dx = ft.x - pv.x, dy = ft.y - pv.y;
  const float len = std::max(0.001f, std::sqrt(dx * dx + dy * dy));
  const float nx = dy / len * w * 0.5f, ny = -dx / len * w * 0.5f;
  const P2 a{pv.x + dx * t0, pv.y + dy * t0}, b{pv.x + dx * t1, pv.y + dy * t1};
  const P2 p[4] = {{a.x - nx, a.y - ny}, {a.x + nx, a.y + ny}, {b.x + nx, b.y + ny}, {b.x - nx, b.y - ny}};
  dExtrude(v, p, depth, col);
}

void drawBlocky(CmdList &v, const Settings &st, float cx, float cy, float k, double t, int emo, bool talking) {
  const HairPal hp = kHair[std::clamp(st.hairColor, 0, 9)];
  const HairPal op = kOutfit[std::clamp(st.outfit, 0, 8)];
  const uint32_t iris = kEyes[std::clamp(st.eyeColor, 0, 5)];
  const uint32_t skin = 0xFFFFE0CCu, ink = 0xFF3A2A4Eu, pink = 0xFFFF8FB0u, white = 0xFFFFFFFFu;
  const uint32_t browC = shadeCol(hp.dark, 0.62f), mouthC = 0xFF8E2F4Eu;
  const float ft = static_cast<float>(t);
  const float u = 6.2f * k;
  const float feet = cy + 119.0f * k;
  const float legLen = 8.0f * u, legTop = feet - legLen;
  const float bodyTop = legTop - 8.0f * u;
  const bool happyish = emo == EmoHappy || emo == EmoLaugh || emo == EmoExcited || emo == EmoLove || emo == EmoWink;

  // whole-head motion that belongs to a feeling
  float shake = 0.0f, nod = 0.0f, tilt = 0.0f;
  if (emo == EmoAngry || emo == EmoPout) shake = std::sin(ft * 40.0f) * 0.14f * u;
  if (emo == EmoScared) shake = std::sin(ft * 48.0f) * 0.22f * u;
  if (emo == EmoSleepy) nod = (0.9f + 0.7f * std::sin(ft * 1.1f)) * u;
  if (emo == EmoSmug || emo == EmoShy) tilt = 0.5f * u;
  if (emo == EmoThinking) tilt = -0.4f * u;
  if (emo == EmoCry) shake = std::sin(ft * 22.0f) * 0.12f * u;
  const float hx = cx - 5.0f * u + std::sin(ft * 1.7f) * 0.22f * u + shake + tilt;
  const float hy = bodyTop - 9.0f * u + nod + std::sin(ft * 2.6f) * 0.12f * u;

  dRect(v, cx - 7 * u, feet - 0.5f * u, 14 * u, 2.2f * u, 1.1f * u, 0x33000000u);

  // cat tail (behind everything)
  if (st.accessory == 2) {
    const float swayAmp = happyish ? 0.75f : (emo == EmoSad || emo == EmoCry) ? 0.08f : 0.4f;
    const float swayRate = happyish ? 6.0f : 2.4f;
    P2 pt{cx + 3.4f * u, bodyTop + 6.0f * u};
    float ang = (emo == EmoSad || emo == EmoCry) ? 1.7f : 0.95f; // from straight up, towards the right
    if (emo == EmoAngry || emo == EmoPout) ang = 0.35f;
    for (int i = 0; i < 4; ++i) {
      ang += std::sin(ft * swayRate - static_cast<float>(i) * 0.7f) * swayAmp * 0.3f;
      const P2 nx{pt.x + std::sin(ang) * 2.6f * u, pt.y - std::cos(ang) * 2.6f * u};
      dLimb(v, pt, nx, 1.9f * u - static_cast<float>(i) * 0.15f * u, 1.7f * u, 0.0f, 1.0f, i == 3 ? white : hp.dark);
      pt = nx;
    }
  }

  // hair behind the head and shoulders
  dBox(v, hx - 0.9f * u, hy + 1.0f * u, 11.8f * u, 12.5f * u, 3.0f * u, hp.dark);

  // legs
  const float sw = std::sin(gGait) * gGaitI * 0.85f;
  const uint32_t stocking = 0xFFF6F0FFu, shoe = shadeCol(op.dark, 0.95f);
  for (int side = 0; side < 2; ++side) {
    const float sgn = side == 0 ? 1.0f : -1.0f;
    const float th = sw * sgn;
    const P2 pv{cx + (side == 0 ? -1.9f : 1.9f) * u, legTop};
    const P2 ft2{pv.x - std::sin(th) * legLen * 0.5f, pv.y + std::cos(th) * legLen + std::sin(th) * legLen * 0.35f -
                 std::max(0.0f, std::sin(th)) * 1.1f * u};
    dLimb(v, pv, ft2, 3.0f * u, 3.0f * u, 0.0f, 0.66f, stocking);
    dLimb(v, pv, ft2, 3.3f * u, 3.5f * u, 0.66f, 1.0f, shoe);
  }

  // body
  dBox(v, cx - 3.5f * u, bodyTop, 7.0f * u, 5.2f * u, 3.6f * u, op.main);
  dBox(v, cx - 4.6f * u, bodyTop + 5.0f * u, 9.2f * u, 3.4f * u, 4.6f * u, op.dark);
  if (st.outfit == 8) {
    dRect(v, cx - 2.2f * u, bodyTop + 1.2f * u, 4.4f * u, 6.6f * u, 0, white);
    dRect(v, cx - 1.9f * u, bodyTop + 0.0f * u, 3.8f * u, 1.5f * u, 0, pink);
    dRect(v, cx - 0.45f * u, bodyTop + 0.3f * u, 0.9f * u, 0.9f * u, 0, shadeCol(pink, 0.8f));
    for (int i = 0; i < 5; ++i)
      dRect(v, cx - 4.6f * u + static_cast<float>(i) * 1.85f * u, bodyTop + 7.5f * u, 1.6f * u, 0.9f * u, 0, white);
  }

  // arms: pose depends on the feeling
  const float aLen = 7.0f * u;
  for (int side = 0; side < 2; ++side) {
    const float sgn = side == 0 ? -1.0f : 1.0f;
    const P2 pv{cx + (side == 0 ? -4.6f : 4.6f) * u, bodyTop + 0.8f * u};
    P2 foot;
    const float th = sw * sgn * 1.1f;
    foot = {pv.x - std::sin(th) * aLen * 0.5f + (side == 0 ? -0.3f : 0.3f) * u, pv.y + std::cos(th) * aLen + std::sin(th) * aLen * 0.35f};
    if (emo == EmoExcited) {
      const float phi = 2.55f + 0.4f * std::sin(ft * 14.0f + static_cast<float>(side) * 1.6f);
      foot = {pv.x + (side == 0 ? -1.0f : 1.0f) * std::sin(phi) * aLen, pv.y - std::cos(phi) * aLen * -1.0f};
    } else if ((emo == EmoHappy || emo == EmoLaugh || emo == EmoWink) && side == 1) {
      const float phi = 2.5f + 0.45f * std::sin(ft * 11.0f);
      foot = {pv.x + std::sin(phi) * aLen, pv.y - std::cos(phi) * aLen * -1.0f};
    } else if (emo == EmoLove || emo == EmoShy) {
      foot = {hx + (side == 0 ? 1.6f : 8.4f) * u, hy + 7.6f * u};
    } else if (emo == EmoCry) {
      foot = {hx + (side == 0 ? 2.6f : 7.4f) * u, hy + 6.2f * u + std::sin(ft * 22.0f) * 0.2f * u};
    } else if (emo == EmoScared) {
      foot = {hx + (side == 0 ? 3.3f : 6.7f) * u, hy + 9.2f * u};
    } else if (emo == EmoThinking && side == 1) {
      foot = {hx + 6.2f * u, hy + 9.4f * u};
    } else if (emo == EmoSmug) {
      foot = {pv.x + (side == 0 ? -2.6f : 2.6f) * u, pv.y + 3.6f * u}; // hands on hips
    } else if (emo == EmoAngry || emo == EmoPout) {
      foot = {pv.x + (side == 0 ? -1.6f : 1.6f) * u, pv.y + aLen * 0.92f};
    }
    dLimb(v, pv, foot, 2.6f * u, 2.8f * u, 0.0f, 0.4f, op.main);
    dLimb(v, pv, foot, 2.4f * u, 2.8f * u, 0.4f, 0.86f, skin);
    dLimb(v, pv, foot, 2.7f * u, 3.0f * u, 0.86f, 1.0f, white);
  }

  // head with a soft outline so she pops against the game
  dBox(v, hx - 0.3f * u, hy - 0.3f * u, 10.6f * u, 10.6f * u, 9.4f * u, shadeCol(op.dark, 0.8f));
  dBox(v, hx, hy, 10.0f * u, 10.0f * u, 9.0f * u, skin);

  // hair cap, locks, bangs, ahoge
  dBox(v, hx - 0.3f * u, hy - 0.4f * u, 10.6f * u, 3.2f * u, 9.6f * u, hp.main);
  dRect(v, hx - 0.3f * u, hy + 2.4f * u, 1.7f * u, 6.4f * u, 0, hp.main);
  dRect(v, hx + 8.6f * u, hy + 2.4f * u, 1.7f * u, 6.4f * u, 0, hp.main);
  dQuad(v, {hx + 10.0f * u, hy + 2.4f * u}, {hx + 14.5f * u, hy - 0.75f * u}, {hx + 14.5f * u, hy + 5.6f * u},
        {hx + 10.0f * u, hy + 8.8f * u}, shadeCol(hp.main, 0.75f));
  const float bangSway = std::sin(ft * 1.9f) * 0.12f * u;
  dRect(v, hx + 1.3f * u, hy + 2.6f * u, 2.6f * u, 2.1f * u + bangSway, 0, hp.main);
  dRect(v, hx + 4.2f * u, hy + 2.6f * u, 1.7f * u, 1.3f * u, 0, hp.main);
  dRect(v, hx + 6.2f * u, hy + 2.6f * u, 2.5f * u, 2.4f * u - bangSway, 0, hp.main);
  dRect(v, hx + 1.3f * u, hy + 2.6f * u, 2.6f * u, 0.5f * u, 0, shadeCol(hp.dark, 1.08f)); // pastel streak
  dRect(v, hx + 6.2f * u, hy + 2.6f * u, 2.5f * u, 0.5f * u, 0, shadeCol(hp.dark, 1.08f));
  { // ahoge
    const P2 a0{hx + 5.0f * u, hy - 0.3f * u}, a1{hx + 5.8f * u + std::sin(ft * 3.0f) * 0.4f * u, hy - 2.7f * u};
    dLimb(v, a0, a1, 0.9f * u, 0.9f * u, 0.0f, 1.0f, hp.main);
  }
  if (st.outfit == 8) { // maid headband + mint hair clips
    for (int i = 0; i < 10; ++i) dRect(v, hx + static_cast<float>(i) * 1.0f * u, hy - 1.0f * u, 1.0f * u, 1.0f * u, 0, white);
    dRect(v, hx - 0.7f * u, hy + 2.0f * u, 1.2f * u, 1.2f * u, 0, 0xFF9ED8D0u);
    dRect(v, hx + 9.5f * u, hy + 2.0f * u, 1.2f * u, 1.2f * u, 0, 0xFF9ED8D0u);
  }
  if (st.accessory == 2) { // cat ears that twitch
    const float flick = std::fmod(ft + 1.0f, 4.6f) < 0.35f ? -std::fabs(std::sin(ft * 30.0f)) * 0.7f * u : 0.0f;
    const float perk = (emo == EmoSurprised || emo == EmoExcited) ? -0.7f * u : (emo == EmoSad || emo == EmoCry || emo == EmoScared) ? 0.7f * u : 0.0f;
    dBox(v, hx + 0.2f * u, hy - 2.8f * u + flick + perk, 2.8f * u, 2.8f * u, 1.4f * u, hp.dark);
    dBox(v, hx + 7.0f * u, hy - 2.8f * u + perk, 2.8f * u, 2.8f * u, 1.4f * u, hp.dark);
    dRect(v, hx + 0.9f * u, hy - 2.0f * u + flick + perk, 1.4f * u, 1.7f * u, 0, 0xFFFFB6D1u);
    dRect(v, hx + 7.7f * u, hy - 2.0f * u + perk, 1.4f * u, 1.7f * u, 0, 0xFFFFB6D1u);
  } else if (st.accessory == 0) {
    dRect(v, hx + 7.0f * u, hy + 0.1f * u, 3.0f * u, 2.2f * u, 0, 0xFFFF5C8Au);
    dRect(v, hx + 8.2f * u, hy + 0.7f * u, 0.9f * u, 0.9f * u, 0, 0xFFD6336Cu);
  }

  // ---------------- face ----------------
  const float ey = hy + 4.1f * u;
  const float gazeT = ft * 0.6f;
  float gx = std::sin(gazeT) * 0.22f * u, gy = 0.0f;
  if (emo == EmoThinking) { gx = 0.45f * u; gy = -0.5f * u; }
  if (emo == EmoShy) { gx = -0.45f * u; gy = 0.45f * u; }
  if (emo == EmoSad) gy = 0.3f * u;
  const bool blink = std::fmod(ft + 1.3f, 3.6f) < 0.13f;
  auto eyeFull = [&](float ex, float w, float h, float lid, float shrinkPupil) {
    dRect(v, ex - 0.18f * u, ey - 0.18f * u, w + 0.36f * u, h + 0.36f * u, 0.6f * u, ink);
    dRect(v, ex, ey, w, h, 0.45f * u, white);
    dRect(v, ex + 0.12f * u + gx, ey + 0.22f * u + gy, w - 0.24f * u, h - 0.28f * u, 0.5f * u, shadeCol(iris, 0.78f));
    dRect(v, ex + 0.12f * u + gx, ey + h * 0.5f + gy, w - 0.24f * u, h * 0.5f - 0.06f * u, 0.5f * u, iris);
    const float pw = 1.0f * u * shrinkPupil;
    dRect(v, ex + w / 2 - pw / 2 + gx, ey + h * 0.3f + gy, pw, 1.4f * u * shrinkPupil, 0.4f * u, ink);
    dCircle(v, ex + 0.75f * u + gx * 0.6f, ey + 0.8f * u, 0.55f * u, white);
    dCircle(v, ex + w - 0.7f * u + gx * 0.4f, ey + h - 0.8f * u, 0.3f * u, white);
    dRect(v, ex - 0.25f * u, ey - 0.25f * u, w + 0.5f * u, 0.5f * u, 0, ink);
    if (lid > 0.0f) {
      dRect(v, ex - 0.2f * u, ey - 0.2f * u, w + 0.4f * u, lid * h, 0, skin);
      dRect(v, ex - 0.25f * u, ey + lid * h - 0.2f * u, w + 0.5f * u, 0.4f * u, 0, ink);
    }
  };
  auto eyeArcUp = [&](float ex, float w) { // ^ ^ happy eye
    dLine(v, ex - 0.1f * u, ey + 1.8f * u, ex + w / 2, ey + 0.5f * u, 0.55f * u, ink);
    dLine(v, ex + w / 2, ey + 0.5f * u, ex + w + 0.1f * u, ey + 1.8f * u, 0.55f * u, ink);
  };
  auto eyeClosedLine = [&](float ex, float w) { dRect(v, ex - 0.1f * u, ey + 1.5f * u, w + 0.2f * u, 0.5f * u, 0.25f * u, ink); };
  for (int side = 0; side < 2; ++side) {
    const float ex = hx + (side == 0 ? 1.5f : 6.1f) * u, w = 2.4f * u, h = 3.0f * u;
    const bool left = side == 0;
    if (blink && !(happyish && emo != EmoWink) && emo != EmoCry && emo != EmoSleepy) {
      eyeClosedLine(ex, w);
    } else if (emo == EmoHappy || emo == EmoLaugh) {
      eyeArcUp(ex, w);
    } else if (emo == EmoWink) {
      if (left) eyeArcUp(ex, w); else eyeFull(ex, w, h, 0.0f, 1.0f);
    } else if (emo == EmoExcited) {
      dRect(v, ex - 0.18f * u, ey - 0.18f * u, w + 0.36f * u, h + 0.36f * u, 0.6f * u, ink);
      dRect(v, ex, ey, w, h, 0.45f * u, shadeCol(iris, 0.8f));
      dSparkle(v, ex + w / 2, ey + h / 2, 1.5f * u * (0.85f + 0.2f * std::sin(ft * 9.0f + static_cast<float>(side))), white);
    } else if (emo == EmoLove) {
      dHeart(v, ex + w / 2, ey + h / 2 + 0.1f * u, 1.35f * u * (1.0f + 0.14f * std::sin(ft * 8.0f)), 0xFFFF4F93u);
    } else if (emo == EmoCry) {
      dLine(v, ex - 0.1f * u, ey + 0.8f * u, ex + w + 0.1f * u, ey + 1.9f * u * (left ? 1.0f : 1.0f), 0.5f * u, ink);
      dLine(v, ex + w + 0.1f * u, ey + 0.8f * u, ex - 0.1f * u, ey + 1.9f * u, 0.5f * u, ink);
      const float drop = std::fmod(ft * 2.2f + static_cast<float>(side) * 0.5f, 1.0f);
      dRect(v, ex + w / 2 - 0.35f * u, ey + 2.2f * u, 0.7f * u, (2.6f + 2.0f * drop) * u, 0.35f * u, 0xCC7FD0FFu);
      dCircle(v, ex + w / 2, ey + (5.0f + 1.5f * drop) * u, 0.45f * u, 0xCC7FD0FFu);
    } else if (emo == EmoSleepy) {
      const float lidv = 0.62f + 0.3f * std::sin(ft * 1.1f);
      eyeFull(ex, w, h, std::clamp(lidv, 0.3f, 0.95f), 1.0f);
    } else if (emo == EmoSmug) {
      eyeFull(ex, w, h, 0.42f, 1.0f);
    } else if (emo == EmoScared) {
      dRect(v, ex - 0.1f * u, ey - 0.1f * u, w + 0.2f * u, h + 0.2f * u, 0.5f * u, ink);
      dRect(v, ex, ey, w, h, 0.4f * u, white);
      dRect(v, ex + w / 2 - 0.4f * u, ey + h / 2 - 0.4f * u, 0.8f * u, 0.8f * u, 0.4f * u, ink);
    } else if (emo == EmoSurprised) {
      eyeFull(ex - 0.2f * u, w + 0.4f * u, h + 0.6f * u, 0.0f, 0.6f);
    } else if (emo == EmoPout || emo == EmoAngry) {
      eyeFull(ex, w, h * 0.85f, 0.0f, 1.0f);
    } else {
      eyeFull(ex, w, h, 0.0f, 1.0f);
    }
    // eyebrows
    const float bx0 = hx + (left ? 1.2f : 6.0f) * u, bx1 = bx0 + 2.8f * u;
    float inner = 0.0f, outer = 0.0f, lift = 0.0f; // y offsets in u (negative = up)
    const bool innerRight = left;
    if (emo == EmoAngry || emo == EmoPout) { inner = 0.7f; outer = -0.5f; }
    else if (emo == EmoSad || emo == EmoCry || emo == EmoScared) { inner = -0.7f; outer = 0.5f; }
    else if (emo == EmoSurprised) lift = -0.8f;
    else if (emo == EmoSmug) { if (left) lift = 0.15f; else { lift = -0.6f; outer = -0.2f; } }
    else if (emo == EmoThinking) { if (!left) lift = -0.8f; }
    else if (emo == EmoSleepy) lift = 0.5f;
    else if (emo == EmoShy) { inner = -0.3f; outer = 0.2f; }
    const float yi = ey - 1.1f * u + (inner + lift) * u, yo = ey - 1.1f * u + (outer + lift) * u;
    dLine(v, innerRight ? bx0 : bx1, innerRight ? yo : yo, innerRight ? bx1 : bx0, yi, 0.45f * u, browC);
  }
  // cheeks
  float blushA = 0.55f;
  uint32_t blushC = 0xFFFF8FB0u;
  if (emo == EmoShy || emo == EmoLove || emo == EmoWink) blushA = 0.95f;
  if (emo == EmoAngry) { blushC = 0xFFFF5050u; blushA = 0.8f; }
  if (emo == EmoScared) { blushC = 0xFF9ED8FFu; blushA = 0.7f; }
  dRect(v, hx + 0.7f * u, ey + 3.3f * u, 2.2f * u, 1.0f * u, 0.5f * u, fadeColor(blushC, blushA));
  dRect(v, hx + 7.1f * u, ey + 3.3f * u, 2.2f * u, 1.0f * u, 0.5f * u, fadeColor(blushC, blushA));
  if (emo == EmoShy || emo == EmoLove) {
    for (int i = 0; i < 3; ++i) {
      dLine(v, hx + (0.9f + i * 0.7f) * u, ey + 3.4f * u, hx + (1.2f + i * 0.7f) * u, ey + 4.2f * u, 0.18f * u, fadeColor(0xFFFF5C84u, 0.9f));
      dLine(v, hx + (7.3f + i * 0.7f) * u, ey + 3.4f * u, hx + (7.6f + i * 0.7f) * u, ey + 4.2f * u, 0.18f * u, fadeColor(0xFFFF5C84u, 0.9f));
    }
  }
  // mouth
  const float mx = hx + 5.0f * u, my = hy + 7.6f * u;
  const bool open = talking && std::sin(ft * 17.0f) > -0.2f;
  auto mouthOpen = [&](float w, float h) {
    dRect(v, mx - w / 2, my, w, h, std::min(w, h) * 0.45f, mouthC);
    dRect(v, mx - w * 0.3f, my + h * 0.55f, w * 0.6f, h * 0.45f, h * 0.2f, pink);
  };
  if (open) {
    mouthOpen(2.0f * u, (0.8f + 0.9f * std::fabs(std::sin(ft * 17.0f))) * u);
  } else if (emo == EmoLaugh) {
    mouthOpen(3.6f * u, 2.1f * u);
  } else if (emo == EmoExcited) {
    mouthOpen(3.2f * u, 2.3f * u);
  } else if (emo == EmoHappy) {
    mouthOpen(2.6f * u, 1.4f * u);
  } else if (emo == EmoLove) {
    mouthOpen(1.6f * u, 1.2f * u);
  } else if (emo == EmoWink) {
    dLine(v, mx - 1.3f * u, my, mx, my + 0.6f * u, 0.4f * u, mouthC);
    dLine(v, mx, my + 0.6f * u, mx + 1.3f * u, my, 0.4f * u, mouthC);
    dRect(v, mx + 0.1f * u, my + 0.5f * u, 1.2f * u, 1.4f * u, 0.5f * u, pink); // tongue out
  } else if (emo == EmoCry) {
    mouthOpen(2.8f * u, 1.7f * u + 0.3f * u * std::sin(ft * 20.0f));
  } else if (emo == EmoSad) {
    dLine(v, mx - 1.2f * u, my + 0.9f * u, mx, my + 0.2f * u, 0.4f * u, mouthC);
    dLine(v, mx, my + 0.2f * u, mx + 1.2f * u, my + 0.9f * u, 0.4f * u, mouthC);
  } else if (emo == EmoAngry) {
    dRect(v, mx - 1.4f * u, my + 0.1f * u, 2.8f * u, 0.9f * u, 0.2f * u, mouthC);
    dTri(v, mx - 1.2f * u, my + 0.1f * u, mx - 0.4f * u, my + 0.1f * u, mx - 0.8f * u, my + 0.8f * u, white);
    dTri(v, mx + 0.4f * u, my + 0.1f * u, mx + 1.2f * u, my + 0.1f * u, mx + 0.8f * u, my + 0.8f * u, white);
  } else if (emo == EmoPout) {
    dRect(v, mx - 0.7f * u, my + 0.3f * u, 1.4f * u, 0.45f * u, 0.2f * u, mouthC);
    for (int sd = 0; sd < 2; ++sd) {
      const float pxc = hx + (sd == 0 ? 1.3f : 8.7f) * u;
      dCircle(v, pxc, my + 0.1f * u, 1.45f * u, 0x55FFB6C8u);
    }
  } else if (emo == EmoSurprised) {
    dRect(v, mx - 0.7f * u, my, 1.4f * u, 1.7f * u, 0.7f * u, mouthC);
  } else if (emo == EmoScared) {
    for (int i = 0; i < 4; ++i)
      dLine(v, mx - 1.4f * u + static_cast<float>(i) * 0.7f * u, my + (i % 2 ? 0.5f : 0.0f) * u,
            mx - 0.7f * u + static_cast<float>(i) * 0.7f * u, my + (i % 2 ? 0.0f : 0.5f) * u, 0.3f * u, mouthC);
  } else if (emo == EmoSmug) {
    dLine(v, mx - 1.3f * u, my + 0.5f * u, mx + 1.5f * u, my - 0.1f * u, 0.4f * u, mouthC);
    dLine(v, mx + 1.5f * u, my - 0.1f * u, mx + 1.9f * u, my - 0.5f * u, 0.3f * u, mouthC);
  } else if (emo == EmoSleepy) {
    const float bubble = 0.5f + 0.5f * std::sin(ft * 1.1f);
    dRect(v, mx - 0.5f * u, my + 0.1f * u, 1.0f * u, 0.8f * u, 0.4f * u, mouthC);
    dCircle(v, mx + 1.3f * u, my + 0.2f * u, (0.4f + 1.2f * bubble) * u, 0x77CFEFFFu);
  } else if (emo == EmoShy) {
    for (int i = 0; i < 3; ++i)
      dLine(v, mx - 1.2f * u + static_cast<float>(i) * 0.8f * u, my + (i % 2 ? 0.4f : 0.0f) * u,
            mx - 0.4f * u + static_cast<float>(i) * 0.8f * u, my + (i % 2 ? 0.0f : 0.4f) * u, 0.3f * u, mouthC);
  } else if (emo == EmoThinking) {
    dRect(v, mx + 0.4f * u, my + 0.1f * u, 1.0f * u, 0.9f * u, 0.45f * u, mouthC);
  } else { // idle: tiny cat mouth ":3"
    dLine(v, mx - 1.2f * u, my + 0.1f * u, mx - 0.6f * u, my + 0.7f * u, 0.32f * u, mouthC);
    dLine(v, mx - 0.6f * u, my + 0.7f * u, mx, my + 0.1f * u, 0.32f * u, mouthC);
    dLine(v, mx, my + 0.1f * u, mx + 0.6f * u, my + 0.7f * u, 0.32f * u, mouthC);
    dLine(v, mx + 0.6f * u, my + 0.7f * u, mx + 1.2f * u, my + 0.1f * u, 0.32f * u, mouthC);
  }

  // feeling props
  if (emo == EmoAngry || emo == EmoPout) { // anger vein
    const float vx = hx + 8.2f * u, vy = hy + 0.6f * u, sc = 0.55f * u * (1.0f + 0.15f * std::sin(ft * 14.0f));
    for (int i = 0; i < 2; ++i) {
      const float sgn = i == 0 ? 1.0f : -1.0f;
      dLine(v, vx + sgn * sc, vy, vx + sgn * sc * 2.0f, vy, 0.35f * u, 0xFFFF3B3Bu);
      dLine(v, vx, vy + sgn * sc, vx, vy + sgn * sc * 2.0f, 0.35f * u, 0xFFFF3B3Bu);
    }
  }
  if (emo == EmoScared || emo == EmoShy || emo == EmoThinking) { // sweat drop
    const float sy = hy + 1.5f * u + std::fmod(ft * 1.2f, 1.0f) * 1.0f * u;
    dCircle(v, hx + 9.6f * u, sy + 0.8f * u, 0.55f * u, 0xDD7FD0FFu);
    dTri(v, hx + 9.1f * u, sy + 0.7f * u, hx + 10.1f * u, sy + 0.7f * u, hx + 9.6f * u, sy - 0.6f * u, 0xDD7FD0FFu);
  }
  if (emo == EmoScared) { // shiver lines
    for (int i = 0; i < 3; ++i) dLine(v, hx + (2.0f + i * 2.5f) * u, hy + 1.2f * u, hx + (2.0f + i * 2.5f) * u, hy + 2.2f * u, 0.25f * u, 0xAA7FA8FFu);
  }
  if (emo == EmoSleepy) { // floating Z z z
    for (int i = 0; i < 3; ++i) {
      const float ph = std::fmod(ft * 0.7f + static_cast<float>(i) * 0.33f, 1.0f);
      dText(v, hx + (10.5f + i * 0.9f) * u, hy + (1.0f - ph * 4.5f) * u, (0.9f + 0.5f * static_cast<float>(i)) * u * 1.6f,
            fadeColor(0xFFFFFFFFu, 1.0f - ph), i == 1 ? "Z" : "z");
    }
  }
  if (emo == EmoExcited || emo == EmoWink || emo == EmoSmug) {
    const float a = 0.6f + 0.4f * std::sin(ft * 7.0f);
    dSparkle(v, hx - 1.4f * u, hy + 1.0f * u, 1.1f * u * a, 0xFFFFE680u);
    dSparkle(v, hx + 11.6f * u, hy + 3.0f * u, 0.9f * u * (1.3f - a * 0.5f), 0xFFFFE680u);
  }
  drawEmotionFx(v, hx + 5.0f * u, hy - 3.0f * u, k, t, emo);
}

// ---- Built-in waifu stickers (16 faces) ----
std::string g_wfId[26];
int g_wfW = 280, g_wfH = 302;
std::atomic<bool> g_wfReady{false};

void loadWaifu() {
  int ok = 0;
  for (int i = 0; i < 26 && !g_shuttingDown.load(); ++i) {
    int w = 0, h = 0, comp = 0;
    unsigned char *raw = stbi_load_from_memory(waifu::kImgs[i].data, static_cast<int>(waifu::kImgs[i].size), &w, &h, &comp, 4);
    if (!raw) continue;
    std::vector<unsigned char> px(raw, raw + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    stbi_image_free(raw);
    const std::string id = "ai_chat_gothic.waifu." + std::to_string(i) + "." + std::to_string(++g_picGen);
    if (pl::modmenu::registerImage(id, px, w, h)) {
      g_wfId[i] = id;
      g_wfW = w;
      g_wfH = h;
      ++ok;
    }
  }
  g_wfReady = ok >= 16 && !g_wfId[0].empty();
}

// Which sticker shows which feeling (0-based index into the pack's first 16).
int waifuFor(int emo, double t) {
  switch (emo) {
  case EmoHappy: return 1;
  case EmoSad: return 6;
  case EmoSurprised: return 10;
  case EmoAngry: return 15;
  case EmoLove: return 7;
  case EmoScared: return 11;
  case EmoLaugh: return 8;
  case EmoShy: return std::fmod(t, 5.0) < 2.6 ? 5 : 12;
  case EmoThinking: return 13;
  case EmoWink: return 4;
  case EmoSleepy: return 3;
  case EmoExcited: return 14;
  case EmoSmug: return 9;
  case EmoCry: return 6;
  case EmoPout: return 2;
  default: return 0;
  }
}

void drawWaifu(CmdList &v, float cx, float cy, float k, double t, int emo, bool talking) {
  static int cur = 0, prev = 0, lastEmo = -1;
  static double switchT = -10.0, emoT = 0.0;
  static bool backMode = false;
  if (emo != lastEmo) { lastEmo = emo; emoT = t; }
  const double held = t - emoT;
  // walking away from the camera: she shows her back while she walks
  if (gGaitI > 0.5f) backMode = true;
  else if (gGaitI < 0.2f) backMode = false;
  int want = waifuFor(emo, t);
  const bool backOk = g_wfId[16].size() > 0 && g_wfId[25].size() > 0;
  if (backOk) {
    if (backMode && emo != EmoSad && emo != EmoCry && emo != EmoScared && emo != EmoSurprised && emo != EmoSleepy) {
      want = (emo == EmoHappy || emo == EmoLaugh || emo == EmoExcited || emo == EmoWink) ? 24
           : emo == EmoAngry || emo == EmoPout ? 25
           : emo == EmoLove ? 21
           : (std::fmod(t, 8.0) < 5.0 ? 16 : 23);
    } else if (!backMode) {
      if (emo == EmoPout && held > 2.5) want = 19;     // hmph, turns away
      else if (emo == EmoAngry && held > 3.0) want = 25;
      else if (emo == EmoLove && held > 3.0) want = 21;
      else if (emo == EmoScared && held > 2.5) want = 20; // shivers
      else if (emo == EmoShy && held > 5.0) want = 22;
    }
  }
  if (want != cur) {
    prev = cur;
    cur = want;
    switchT = t;
  }
  const float ft = static_cast<float>(t);
  const float aspect = static_cast<float>(g_wfW) / static_cast<float>(std::max(1, g_wfH));
  const float h = 250.0f * k, w = h * aspect;
  const float since = static_cast<float>(t - switchT);
  const float pop = since < 0.4f ? std::sin(std::min(1.0f, since / 0.4f) * 3.14159f) * (1.0f - since / 0.4f) * 0.16f : 0.0f;

  const bool glad = emo == EmoHappy || emo == EmoLaugh || emo == EmoExcited || emo == EmoWink;
  float hop = 0.0f, dx = 0.0f, breath = 0.025f * std::sin(ft * 2.2f);
  if (glad) hop = std::fabs(std::sin(ft * (emo == EmoExcited ? 7.0f : 4.6f))) * (emo == EmoExcited ? 16.0f : 9.0f) * k;
  if (emo == EmoAngry || emo == EmoPout) dx = std::sin(ft * 38.0f) * 2.2f * k;
  if (emo == EmoScared || emo == EmoCry) dx = std::sin(ft * 50.0f) * 1.8f * k;
  if (emo == EmoLove || emo == EmoShy) breath = 0.045f * std::sin(ft * 5.0f);
  if (emo == EmoSleepy) { breath = 0.05f * std::sin(ft * 1.1f); dx = std::sin(ft * 0.9f) * 5.0f * k; }
  if (emo == EmoThinking) dx = std::sin(ft * 1.3f) * 4.0f * k;
  if (emo == EmoSmug) dx = std::sin(ft * 1.6f) * 3.0f * k;
  const float talk = talking ? 0.05f * std::sin(ft * 16.0f) : 0.0f;
  const float pulse = breath + talk + pop + gSquash;
  const float w2 = w * (1.0f - pulse * 0.6f), h2 = h * (1.0f + pulse);
  const float bottom = cy + 119.0f * k + gHop * k;
  const float top = bottom - h2 - hop;
  const float air = std::max(0.0f, -gHop * k) + hop;
  dRect(v, cx - w * 0.3f, cy + 117 * k, w * 0.6f * (1.0f - std::min(0.3f, air / (300.0f * k))), 9 * k, 4.5f * k, 0x33000000u);
  auto put = [&](int idx, float a) {
    if (g_wfId[idx].empty()) return;
    DrawCmd c;
    c.type = DrawType::Image;
    c.x = cx - w2 / 2 + dx;
    c.y = top;
    c.w = w2;
    c.h = h2;
    c.color = fadeColor(0xFFFFFFFFu, a);
    c.imageId = g_wfId[idx];
    v.push_back(std::move(c));
  };
  const float fade = std::clamp(since / 0.16f, 0.0f, 1.0f);
  if (fade < 1.0f && prev != cur) put(prev, 1.0f - fade);
  put(cur, fade < 1.0f && prev != cur ? fade : 1.0f);
}

void drawFriend(CmdList &v, const Settings &st, float cx, float cy, float k, double t, int emo,
                bool talking) {
  const bool picture = st.character == 2 && anyPictureReady();
  const bool waifu = st.character == 4 && g_wfReady.load();
  cx += gSway * k;
  if (st.mode == 1) { // little translucent bee wings behind her back
    const float torso = st.character == 0 ? 10.0f : (st.character == 2 || st.character == 4) ? 30.0f : 36.0f;
    drawWings(v, cx, cy + torso * k, k, t, g_walking.load());
  }
  if (waifu) drawWaifu(v, cx, cy, k, t, emo, talking);
  else if (picture) drawPicture(v, st, cx, cy, k, t, emo, talking);
  else if (st.character == 3) drawBlocky(v, st, cx, cy + gHop * k, k, t, emo, talking);
  else if (st.character == 0) drawGhost(v, cx, cy + gHop * k, k, t, emo, talking);
  else drawGirl(v, st, cx, cy + gHop * k, k, t, emo, talking);
}

struct Theme {
  uint32_t border, bg, title, titleText, area, bubAI, bubAIText, bubUser, bubUserText, input,
      inputText, hint, accent;
};
const Theme kThemes[6] = {
    {0xFFFF8FB8u, 0xF5FFF1F7u, 0xFFFFB3D1u, 0xFF7A2E55u, 0x66FFFFFFu, 0xFFFFFFFFu, 0xFF5A3A55u,
     0xFFFF8FB8u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFF5A3A55u, 0xFFB07A9Eu, 0xFFE0508Fu},
    {0xFFA98BF2u, 0xF5F5F0FFu, 0xFFCDBBFFu, 0xFF4A3380u, 0x66FFFFFFu, 0xFFFFFFFFu, 0xFF4A3A6Au,
     0xFF9A86FFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFF4A3A6Au, 0xFF8F80B8u, 0xFF7B61FFu},
    {0xFF6CCBAEu, 0xF5EFFFF8u, 0xFF9FE6CDu, 0xFF1F6B55u, 0x66FFFFFFu, 0xFFFFFFFFu, 0xFF2F5A4Eu,
     0xFF55C2A0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFF2F5A4Eu, 0xFF6FA897u, 0xFF2FA37Fu},
    {0xFF6DB8F0u, 0xF5EEF8FFu, 0xFF9BD0FAu, 0xFF1F4F7Au, 0x66FFFFFFu, 0xFFFFFFFFu, 0xFF2E4A66u,
     0xFF5AA9EEu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFF2E4A66u, 0xFF7A9DBBu, 0xFF2F86D6u},
    {0xFF8A7CFFu, 0xF015172Bu, 0xFF2B2F5Cu, 0xFFFFFFFFu, 0x33000000u, 0xFF353A72u, 0xFFFFFFFFu,
     0xFF6A5BE0u, 0xFFFFFFFFu, 0xFF23264Au, 0xFFFFFFFFu, 0xFF8F93C9u, 0xFFFFE680u},
    // Gothic: near-black, blood red edges, bone-white text
    {0xFF8B0000u, 0xF2120A14u, 0xFF2A0A14u, 0xFFE8D9C5u, 0x66000000u, 0xFF24121Cu, 0xFFE8D9C5u,
     0xFF6E0F1Eu, 0xFFF5E6D3u, 0xFF1B0F17u, 0xFFE8D9C5u, 0xFF7A5C66u, 0xFFB0122Eu}};

struct Rect {
  float x = 0, y = 0, w = 0, h = 0;
  bool has(float px, float py) const { return px >= x && px <= x + w && py >= y && py <= y + h; }
};

#include "ui_style.h"

struct ScreenLayout {
  Rect panel, close, input, send, area;
  float leftW;
};
ScreenLayout screenLayout(float W, float H) {
  ScreenLayout L;
  L.panel = {W * 0.05f, H * 0.05f, W * 0.90f, H * 0.90f};
  L.leftW = std::min(L.panel.w * 0.30f, 300.0f);
  L.close = {L.panel.x + L.panel.w - 54, L.panel.y + 5, 44, 36};
  const float ax = L.panel.x + L.leftW + 10, aw = L.panel.w - L.leftW - 30;
  L.input = {ax, L.panel.y + 54, aw, 46};
  L.send = {ax + aw - 112, L.panel.y + 58, 106, 38};
  L.area = {ax, L.panel.y + 110, aw, L.panel.h - 110 - 34};
  return L;
}

// Gothic GUI: three tabs along the bottom of the full screen (History / Chat / Settings).
Rect gothicTab(const ScreenLayout &L, int i) {
  const float w = 118.0f, gap = 8.0f;
  const float total = 3 * w + 2 * gap;
  return {L.panel.x + (L.panel.w - total) / 2.0f + static_cast<float>(i) * (w + gap),
          L.panel.y + L.panel.h - 33.0f, w, 27.0f};
}

// ---------------------------------------------------------------------------
// Screen look: the AI can see a screenshot (from the gallery, or captured from the game)
// ---------------------------------------------------------------------------
std::string g_attachB64;               // JPEG (base64) waiting to be sent with the next message
std::string g_capB64;                  // result of the live capture
std::atomic<bool> g_hideHud{false};
std::atomic<bool> g_capReq{false}, g_capDone{false}, g_capFail{false};
std::atomic<bool> g_looking{false};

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

bool hasAttachment() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return !g_attachB64.empty();
}

// ---------------------------------------------------------------------------
// Word suggestions (the phone keyboard's own suggestions are switched off by the launcher)
// ---------------------------------------------------------------------------
const char *const kWords[] = {
    "about","above","after","again","against","all","also","always","and","another","answer","any","are","armor",
    "around","ask","attack","awesome","axe","back","bed","before","best","better","between","big","biome","block",
    "blocks","boat","bow","break","bridge","build","building","buy","can","cave","chest","chicken","choose","clock",
    "close","coal","cold","come","command","cool","cow","craft","creeper","creative","cute","damage","dark",
    "day","dead","death","diamond","diamonds","different","dig","door","dragon","drop","easy","eat","emerald",
    "enchant","enchanting","end","ender","enemy","enough","explain","explore","fast","favorite","find","fire","first",
    "fish","food","for","friend","friends","from","fun","game","get","give","gold","good","great","grass","hard",
    "have","health","hello","help","here","hide","hit","home","horse","house","how","hunger","iron","island","item",
    "items","just","keep","kill","know","lava","learn","let","level","life","light","like","little","look","lost",
    "love","make","map","mine","mining","mob","mobs","money","more","most","move","much","music","name","need",
    "nether","never","night","not","now","ocean","off","old","open","other","over","pickaxe","pig","place","play",
    "player","please","portal","potion","pretty","protect","quick","rain","really","red","redstone","remember",
    "right","run","safe","sand","say","see","server","sheep","shield","show","skeleton","sleep","small","smart",
    "something","soon","speed","spider","spawn","stone","story","strong","sword","take","tell","thank","thanks",
    "that","the","their","then","there","these","thing","think","this","time","today","tool","tools","torch",
    "town","tree","trick","trust","try","use","very","village","villager","wait","walk","want","water","way",
    "weapon","what","when","where","which","while","who","why","will","wood","world","wow","yes","you","your",
    "zombie","achha","accha","aur","bahut","banao","batao","bhai","bhi","chahiye","dekh","dekho","dikha","haan",
    "hai","hoga","kaise","kaisa","kahan","karo","kaun","kya","kyun","kyu","madad","mera","meri","mujhe","nahi",
    "samajh","theek","tumhara","tumhare","tum","yaar","abhi","wala","wali","bolo","sunao","khelo","chalo"};
struct Typo { const char *bad, *good; };
const Typo kTypos[] = {{"teh","the"},{"dont","don't"},{"cant","can't"},{"wont","won't"},{"im","I'm"},{"ive","I've"},
                       {"thx","thanks"},{"pls","please"},{"plz","please"},{"wat","what"},{"waht","what"},
                       {"recieve","receive"},{"definately","definitely"},{"adn","and"},{"taht","that"},
                       {"wiht","with"},{"becuase","because"},{"freind","friend"},{"minecraf","minecraft"},
                       {"creaper","creeper"},{"diamnd","diamond"},{"zombi","zombie"}};

std::vector<std::string> g_learned; // words from your own messages (guarded by g_mutex)

std::string lowerStr(std::string v) {
  for (auto &c : v) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return v;
}
bool isWordChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '\'' || c == '-'; }

size_t editDist1(const std::string &a, const std::string &b) { // 0/1/2 (2 = "more")
  if (a == b) return 0;
  if (std::abs(static_cast<int>(a.size()) - static_cast<int>(b.size())) > 1) return 2;
  size_t i = 0;
  while (i < a.size() && i < b.size() && a[i] == b[i]) ++i;
  if (a.size() == b.size()) {
    if (a.compare(i + 1, std::string::npos, b, i + 1, std::string::npos) == 0) return 1;
    if (i + 1 < a.size() && a[i] == b[i + 1] && a[i + 1] == b[i] &&
        a.compare(i + 2, std::string::npos, b, i + 2, std::string::npos) == 0) return 1;
    return 2;
  }
  const std::string &lg = a.size() > b.size() ? a : b, &sh = a.size() > b.size() ? b : a;
  return lg.compare(i + 1, std::string::npos, sh, i, std::string::npos) == 0 ? 1 : 2;
}

// the word being typed at the end of `pending`
std::string trailingWord(const std::string &pending) {
  size_t e = pending.size(), b = e;
  while (b > 0 && isWordChar(pending[b - 1])) --b;
  return pending.substr(b, e - b);
}

std::vector<std::string> suggestionsFor(const std::string &pending, const std::vector<std::string> &learned) {
  std::vector<std::string> out;
  const std::string word = trailingWord(pending);
  if (word.size() < 2) return out;
  const std::string low = lowerStr(word);
  const bool cap = std::isupper(static_cast<unsigned char>(word[0])) != 0;
  auto add = [&](const std::string &w) {
    if (out.size() >= 3 || lowerStr(w) == low) return;
    std::string x = w;
    if (cap && !x.empty()) x[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(x[0])));
    for (auto &o : out) if (o == x) return;
    out.push_back(x);
  };
  std::vector<std::string> pre;
  for (const auto &w : learned) if (w.rfind(low, 0) == 0) pre.push_back(w);
  for (const char *w : kWords) if (std::string(w).rfind(low, 0) == 0) pre.emplace_back(w);
  std::stable_sort(pre.begin(), pre.end(), [](const std::string &a, const std::string &b) { return a.size() < b.size(); });
  for (const auto &w : pre) add(w);
  if (out.size() < 3 && low.size() >= 3) { // typo fix: one letter off
    for (const auto &w : learned) if (editDist1(low, w) == 1) add(w);
    for (const char *w : kWords) if (editDist1(low, w) == 1) add(w);
  }
  return out;
}

void applySuggestion(int idx) {
  std::lock_guard<std::mutex> lock(g_mutex);
  const auto sg = suggestionsFor(g_pendingMessage, g_learned);
  if (idx < 0 || idx >= static_cast<int>(sg.size())) return;
  const std::string word = trailingWord(g_pendingMessage);
  g_pendingMessage.resize(g_pendingMessage.size() - word.size());
  g_pendingMessage += sg[static_cast<size_t>(idx)] + " ";
}

void learnWords(const std::string &text) {
  std::lock_guard<std::mutex> lock(g_mutex);
  std::string cur;
  auto flush = [&]() {
    if (cur.size() >= 3 && cur.size() <= 20) {
      const std::string w = lowerStr(cur);
      if (std::find(g_learned.begin(), g_learned.end(), w) == g_learned.end()) {
        g_learned.push_back(w);
        if (g_learned.size() > 400) g_learned.erase(g_learned.begin());
      }
    }
    cur.clear();
  };
  for (char c : text) {
    if (std::isalpha(static_cast<unsigned char>(c))) cur.push_back(c);
    else flush();
  }
  flush();
}

// replace a known typo when the user finishes a word with a space
void autoCorrectLastWord() {
  std::lock_guard<std::mutex> lock(g_mutex);
  std::string &p = g_pendingMessage;
  if (p.empty() || p.back() != ' ') return;
  std::string head = p.substr(0, p.size() - 1);
  const std::string word = trailingWord(head);
  if (word.empty()) return;
  const std::string low = lowerStr(word);
  for (const auto &t : kTypos) {
    if (low == t.bad) {
      head.resize(head.size() - word.size());
      std::string good = t.good;
      if (std::isupper(static_cast<unsigned char>(word[0])) && good[0] != 'I')
        good[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(good[0])));
      p = head + good + " ";
      return;
    }
  }
}

// ---- Music player state (engine is further down) ----
struct Song { std::string file, title; };
std::mutex g_musicMutex;
std::vector<Song> g_songs;
std::deque<int> g_musicCmds; // 1 play/pause 2 next 3 prev 4 stop 5 volume 6 radio 7 remove current 8 clear all 9 added
std::string g_musicTitle;
struct Res { std::string title, artist, url; };
std::vector<Res> g_results;
bool g_resultsOpen = false;
std::atomic<bool> g_searchBusy{false}, g_searchMode{false};
std::string g_searchMsg;
Res g_playReq;
std::atomic<bool> g_musicPlaying{false};
std::atomic<int> g_musicCount{0};
void musicCmd(int c) {
  std::lock_guard<std::mutex> lock(g_musicMutex);
  g_musicCmds.push_back(c);
}
std::string musicTitleNow() {
  std::lock_guard<std::mutex> lock(g_musicMutex);
  return g_musicTitle;
}

struct CompactLayout {
  Rect bar, barSend, barClose, friendHit, pillChat, pillHist, pillLook, pillMic, pillGame, pillMus[6], resRow[8], chip[3];
  float cx, cy, k, groundY;
};
CompactLayout compactLayout(const Settings &s, float W, float H) {
  CompactLayout L;
  const bool girl = s.character != 0;
  L.k = 0.75f * (H / 720.0f) * static_cast<float>(s.friendSize) / 100.0f;
  const float k = L.k;
  const float halfW = (girl ? 80.0f : 70.0f) * k;
  L.cx = std::clamp(W * static_cast<float>(s.friendX) / 100.0f, halfW + 4, W - halfW - 4);
  const float below = (girl ? 124.0f : 78.0f) * k; // head centre -> feet
  const float top = (girl ? 96.0f : 70.0f) * k;
  L.cy = std::clamp(H * static_cast<float>(s.friendY) / 100.0f, top + 8, H - below - 52);
  L.groundY = L.cy + below;
  L.friendHit = {L.cx - halfW, L.cy - top, halfW * 2, top + below + 6};
  L.friendHit = {0, 0, 0, 0}; // her tap area is tracked live (she moves)
  const float py = L.groundY + 10;
  L.pillChat = {L.cx - 72, py, 64, 30};
  L.pillHist = {L.cx + 2, py, 84, 30};
  L.pillHist.x = L.cx + 2;
  L.pillGame = {std::min(L.cx + 90, W - 80), py, 72, 30};
  L.pillLook = {L.cx - 128, py + 36, 150, 30};
  L.pillMic = {L.cx + 28, py + 36, 100, 30};
  {
    const float bwid[6] = {50, 50, 62, 50, 48, 48};
    const float total = 50 + 50 + 62 + 50 + 48 + 48 + 5 * 4;
    const float mx = std::min(L.cx - 132, W - 8 - total), my = py + 72;
    float x = std::max(4.0f, mx);
    for (int i = 0; i < 6; ++i) { L.pillMus[i] = {x, my, bwid[i], 30}; x += bwid[i] + 4; }
    const float rw = std::min(380.0f, W * 0.5f), rx = 12, ry = std::max(10.0f, H * 0.2f);
    for (int i = 0; i < 8; ++i) L.resRow[i] = {rx, ry + static_cast<float>(i) * 38, rw, 34};
  }
  const float bw = std::min(W * 0.74f, 860.0f);
  L.bar = {(W - bw) / 2, std::max(8.0f, H * 0.04f), bw, 56};
  L.barClose = {L.bar.x + L.bar.w - 56, L.bar.y + 8, 48, 40};
  L.barSend = {L.barClose.x - 8 - 110, L.bar.y + 8, 110, 40};
  {
    const float cw = std::min(230.0f, (L.bar.w - 16) / 3.0f);
    for (int i = 0; i < 3; ++i) L.chip[i] = {L.bar.x + static_cast<float>(i) * (cw + 8), L.bar.y + L.bar.h + 8, cw, 36};
  }
  // Only "Chat" stays on the screen. History / Games / Look / Mic / Music live inside the chat bar.
  const Rect off = {-1000.0f, -1000.0f, 0.0f, 0.0f};
  if (g_barOpen.load()) {
    const float ty = L.chip[0].y + 44.0f;
    float x = L.bar.x;
    L.pillHist = {x, ty, 90, 34}; x += 98;
    L.pillGame = {x, ty, 80, 34}; x += 88;
    L.pillLook = {x, ty, 170, 34}; x += 178;
    L.pillMic = {x, ty, 80, 34};
    const float bwid[6] = {50, 50, 62, 50, 48, 48};
    float mxp = L.bar.x;
    for (int i = 0; i < 6; ++i) { L.pillMus[i] = {mxp, ty + 42.0f, bwid[i], 30}; mxp += bwid[i] + 4; }
  } else {
    L.pillHist = L.pillGame = L.pillLook = L.pillMic = off;
    for (int i = 0; i < 6; ++i) L.pillMus[i] = off;
  }
  return L;
}

uint32_t fadeColor(uint32_t c, float a) {
  const uint32_t al = static_cast<uint32_t>(static_cast<float>(c >> 24) * std::clamp(a, 0.0f, 1.0f));
  return (al << 24) | (c & 0x00FFFFFFu);
}

std::string tailFit(const std::string &text, size_t fit) {
  if (text.size() <= fit) return text;
  size_t start = text.size() - fit;
  while (start < text.size() && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80) ++start;
  return text.substr(start);
}

void drawButton(CmdList &v, const Rect &r, uint32_t bg, uint32_t fg, const std::string &label, float size) {
  const float rad = std::min(r.h / 2, 16.0f);
  dRect(v, r.x, r.y + 2, r.w, r.h, rad, fadeColor(0x66000000u, 0.45f + 0.55f * gUiAlpha));
  dRect(v, r.x, r.y, r.w, r.h, rad, fadeColor(bg, 0.45f + 0.55f * gUiAlpha));
  dRect(v, r.x + 2, r.y + 2, r.w - 4, r.h * 0.46f, rad * 0.8f, fadeColor(0x1EFFFFFFu, 0.45f + 0.55f * gUiAlpha));
  dText(v, r.x + r.w / 2, r.y + r.h / 2 + size * 0.35f, size, fg, label, -2.0f);
}

// ===========================================================================
// Mini games you can play while AFK: Chess (vs the phone) and 2048
// ===========================================================================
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
  bool humanWhite = true, over = false;
  std::string status = "Your move (white)";
};
ChessGame g_chess;
std::atomic<bool> g_chessThink{false};
bool g_gameOpen = false;
int g_gameKind = 0; // 0 chess, 1 2048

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
std::vector<std::thread> g_gameThreads;

void chessAfterMove() { // g_gameMutex held
  std::vector<CMove> mv;
  csLegal(g_chess.pos, mv);
  const bool chk = csInCheck(g_chess.pos, g_chess.pos.w);
  const bool humanTurn = g_chess.pos.w == g_chess.humanWhite;
  if (mv.empty()) {
    g_chess.over = true;
    g_chess.status = chk ? (humanTurn ? "Checkmate - I win! Tap New game" : "Checkmate - YOU WIN!") : "Stalemate - draw";
  } else {
    g_chess.status = std::string(humanTurn ? "Your move" : "Thinking...") + (chk ? " - CHECK!" : "");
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
  g_chessThink = false;
}

void chessStartAi() { // g_gameMutex held
  const int gen = g_chess.gen;
  g_chess.status = "Thinking...";
  std::lock_guard<std::mutex> lock(g_mutex);
  g_workers.emplace_back([gen]() {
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
        if (!g_chess.over) chessStartAi();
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

struct GameLay {
  Rect panel, tab[2], close, board, c[6];
  float cell = 0;
};
GameLay gameLayout(float W, float H) {
  GameLay g;
  const float pw = std::min(W - 16.0f, 840.0f), ph = std::min(H - 16.0f, 600.0f);
  g.panel = {(W - pw) / 2, (H - ph) / 2, pw, ph};
  g.tab[0] = {g.panel.x + 10, g.panel.y + 8, 110, 38};
  g.tab[1] = {g.panel.x + 126, g.panel.y + 8, 110, 38};
  g.close = {g.panel.x + pw - 100, g.panel.y + 8, 90, 38};
  const float availH = ph - 62.0f;
  const float side = std::max(120.0f, std::min(availH - 6.0f, pw - 220.0f));
  g.board = {g.panel.x + 10, g.panel.y + 54, side, side};
  g.cell = side / 8.0f;
  const float cx = g.board.x + side + 12, cw = g.panel.x + pw - 10 - cx;
  for (int i = 0; i < 6; ++i) g.c[i] = {cx, g.panel.y + 54 + 64.0f + static_cast<float>(i) * 50.0f, cw, 42};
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

void gameTouch(float sx, float sy, float ex, float ey, float W, float H) {
  const GameLay g = gameLayout(W, H);
  std::lock_guard<std::mutex> lock(g_gameMutex);
  if (g.close.has(ex, ey)) { g_gameOpen = false; return; }
  for (int i = 0; i < 2; ++i)
    if (g.tab[i].has(ex, ey)) {
      g_gameKind = i;
      if (i == 1 && !g_2048.started) g2048New();
      return;
    }
  if (g_gameKind == 0) {
    if (g.board.has(ex, ey)) {
      chessTap(chessSquareAt(g, ex, ey, g_chess.humanWhite));
    } else if (g.c[1].has(ex, ey)) {
      g_chess.gen++;
      chessNew();
    } else if (g.c[2].has(ex, ey)) {
      g_chess.level = (g_chess.level + 1) % 4;
    } else if (g.c[3].has(ex, ey)) {
      g_chess.humanWhite = !g_chess.humanWhite;
      chessNew();
    } else if (g.c[4].has(ex, ey)) {
      if (!g_chessThink.load() && g_chess.hist.size() >= 2) {
        g_chess.pos = g_chess.hist[g_chess.hist.size() - 2];
        g_chess.hist.resize(g_chess.hist.size() - 2);
        g_chess.sel = -1; g_chess.targets.clear(); g_chess.lastF = g_chess.lastT = -1; g_chess.over = false;
        g_chess.gen++;
        chessAfterMove();
      } else if (!g_chessThink.load() && g_chess.hist.size() == 1 && g_chess.humanWhite) {
        g_chess = [&]() { ChessGame n; n.humanWhite = g_chess.humanWhite; n.level = g_chess.level; n.gen = g_chess.gen + 1; return n; }();
      }
    }
  } else {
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
  }
}

void drawGames(CmdList &v, const Theme &th, float W, float H) {
  const GameLay g = gameLayout(W, H);
  std::lock_guard<std::mutex> lock(g_gameMutex);
  const float a = std::max(0.78f, gUiAlpha);
  uiFrame(v, g.panel, fadeColor(th.border, a), fadeColor(th.bg, a));
  uiBadge(v, g.panel.x + 6, g.panel.y + 6, 17, th.accent, 0);
  drawButton(v, g.tab[0], g_gameKind == 0 ? th.accent : th.border, 0xFFFFFFFFu, "Chess", 18);
  drawButton(v, g.tab[1], g_gameKind == 1 ? th.accent : th.border, 0xFFFFFFFFu, "2048", 18);
  drawButton(v, g.close, 0xFFE5484Du, 0xFFFFFFFFu, "Close", 17);
  const float bx = g.board.x, by = g.board.y, cs = g.cell;
  if (g_gameKind == 0) {
    const ChessGame &c = g_chess;
    static const char *names = "PNBRQK";
    for (int dr = 0; dr < 8; ++dr)
      for (int dc = 0; dc < 8; ++dc) {
        const int r = c.humanWhite ? dr : 7 - dr, cc = c.humanWhite ? dc : 7 - dc, sq = r * 8 + cc;
        uint32_t col = ((r + cc) % 2 == 0) ? 0xFFF3E1E8u : 0xFFB98FAAu;
        if (sq == c.lastF || sq == c.lastT) col = 0xFFF6E27Au;
        if (sq == c.sel) col = 0xFF7FD9B5u;
        dRect(v, bx + static_cast<float>(dc) * cs, by + static_cast<float>(dr) * cs, cs, cs, 0, col);
        for (const auto &m : c.targets)
          if (m.t == sq) dCircle(v, bx + (static_cast<float>(dc) + 0.5f) * cs, by + (static_cast<float>(dr) + 0.5f) * cs, cs * (c.pos.b[sq] ? 0.42f : 0.14f), c.pos.b[sq] ? 0x66E5484Du : 0xAA3DBE7Au);
        const int pv = c.pos.b[sq];
        if (pv) {
          const float pxc = bx + (static_cast<float>(dc) + 0.5f) * cs, pyc = by + (static_cast<float>(dr) + 0.5f) * cs;
          const bool white = pv > 0;
          dCircle(v, pxc, pyc, cs * 0.39f, 0xFF3A2A4Eu);
          dCircle(v, pxc, pyc, cs * 0.34f, white ? 0xFFFFFFFFu : 0xFF3F3556u);
          dText(v, pxc, pyc + cs * 0.2f, cs * 0.52f, white ? 0xFF3A2A4Eu : 0xFFFFFFFFu, std::string(1, names[std::abs(pv) - 1]), -2.0f);
        }
      }
    static const char *lv[4] = {"Easy", "Medium", "Hard", "Expert"};
    dText(v, g.c[0].x, g.c[0].y + 16, 17, th.titleText, c.status);
    dText(v, g.c[0].x, g.c[0].y + 40, 14, th.hint, std::string("Level: ") + lv[c.level] + "   You: " + (c.humanWhite ? "White" : "Black"));
    drawButton(v, g.c[1], th.accent, 0xFFFFFFFFu, "New game", 16);
    drawButton(v, g.c[2], th.border, 0xFFFFFFFFu, std::string("Level: ") + lv[c.level], 16);
    drawButton(v, g.c[3], th.border, 0xFFFFFFFFu, c.humanWhite ? "Play Black" : "Play White", 16);
    drawButton(v, g.c[4], th.border, 0xFFFFFFFFu, "Undo", 16);
  } else {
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
    dText(v, g.c[0].x, g.c[0].y + 16, 17, th.titleText, "Score " + std::to_string(g_2048.score));
    dText(v, g.c[0].x, g.c[0].y + 40, 14, th.hint, "Best " + std::to_string(g_2048.best) + "  (swipe or use buttons)");
    drawButton(v, g.c[1], th.accent, 0xFFFFFFFFu, "Up", 16);
    drawButton(v, g.c[2], th.border, 0xFFFFFFFFu, "Left", 16);
    drawButton(v, g.c[3], th.border, 0xFFFFFFFFu, "Right", 16);
    drawButton(v, g.c[4], th.accent, 0xFFFFFFFFu, "Down", 16);
    drawButton(v, g.c[5], 0xFF3DBE7Au, 0xFFFFFFFFu, "New game", 16);
  }
}

// Gothic atmosphere: slow snow and dark falling petals (the "withering" look).
// Stateless: every flake's position comes from its index and the clock.
void drawSeasonFx(CmdList &v, float W, float H, double t, float strength) {
  if (W <= 0.0f || H <= 0.0f) return;
  const int count = 46;
  for (int i = 0; i < count; ++i) {
    const float fi = static_cast<float>(i);
    const float seedX = std::fmod(fi * 0.6180339f, 1.0f);
    const float seedY = std::fmod(fi * 0.3819660f + 0.25f, 1.0f);
    const bool petal = (i % 3) == 0;
    const float speed = petal ? 0.035f : 0.060f + 0.02f * std::fmod(fi * 0.7f, 1.0f);
    const float sway = std::sin(static_cast<float>(t) * (0.6f + 0.1f * fi) + fi) * (petal ? 26.0f : 10.0f);
    float fy = std::fmod(seedY + static_cast<float>(t) * speed, 1.0f);
    float fx = std::fmod(seedX + 0.02f * std::sin(static_cast<float>(t) * 0.2f + fi), 1.0f);
    if (fx < 0.0f) fx += 1.0f;
    if (fy < 0.0f) fy += 1.0f;
    const float x = fx * W + sway;
    const float y = fy * H;
    const float size = petal ? 6.0f + 3.0f * std::fmod(fi * 0.37f, 1.0f) : 1.5f + 2.0f * std::fmod(fi * 0.53f, 1.0f);
    const uint32_t a = static_cast<uint32_t>(std::clamp(strength, 0.0f, 1.0f) * (petal ? 150.0f : 200.0f));
    const uint32_t col = petal ? ((a << 24) | 0x5A2A7Au) : ((a << 24) | 0xEADCF5u);
    if (petal) dRect(v, x, y, size * 1.6f, size, size * 0.5f, col);
    else dCircle(v, x, y, size, col);
  }
}

void drawChatScreen(CmdList &v, const Settings &s, const std::vector<ChatLine> &display,
                    const std::string &status, float W, float H, double t) {
  if (s.theme == 5) drawSeasonFx(v, W, H, t, 0.9f);
  const ScreenLayout L = screenLayout(W, H);
  const float px = L.panel.x, py = L.panel.y, pw = L.panel.w, ph = L.panel.h;
  Theme th = kThemes[std::clamp(s.theme, 0, 5)];
  th.bg = fadeColor(th.bg, gUiAlpha); th.title = fadeColor(th.title, gUiAlpha); th.area = fadeColor(th.area, gUiAlpha);
  th.bubAI = fadeColor(th.bubAI, gUiAlpha); th.bubUser = fadeColor(th.bubUser, gUiAlpha);
  th.input = fadeColor(th.input, gUiAlpha); th.border = fadeColor(th.border, 0.4f + 0.6f * gUiAlpha);
  const std::string who = charNameOf(s);
  uiFrame(v, L.panel, th.border, th.bg, 18);
  uiBadge(v, px + 6, py + 6, 17, th.accent, 0);
  dRect(v, px, py, pw, 46, 18, th.title);

  const int emo = currentEmotion(t);
  dText(v, px + 20, py + 31, 22, th.titleText, who + " - your cute friend");
  dText(v, L.close.x - 10, py + 31, 18, th.titleText, std::string("mood: ") + emotionName(emo), -1.0f);
  drawButton(v, L.close, th.border, 0xFFFFFFFFu, "X", 20);

  // friend on the left
  const float leftW = L.leftW;
  const bool girl = s.character != 0;
  const float k = std::clamp(std::min(leftW / 145.0f, (ph - 150.0f) / (girl ? 215.0f : 210.0f)), 0.5f, 2.2f);
  const float gcx = px + leftW / 2.0f;
  const float gcy = girl ? py + 46 + (ph - 46 - 70) * 0.5f - 36 * k
                         : py + 46 + (ph - 46 - 70) * 0.45f;
  drawFriend(v, s, gcx, gcy, k, t, emo, t < g_talkUntil.load());
  dText(v, gcx, gcy + (girl ? 150 : 100) * k, 17, th.hint, emotionName(emo), -2.0f);

  // input bar (top, so the keyboard never hides it)
  std::string pending;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    pending = g_pendingMessage;
  }
  const bool typing = g_typing.load();
  dRect(v, L.input.x - 2, L.input.y - 2, L.input.w + 4, L.input.h + 4, 16, typing ? th.accent : th.border);
  dRect(v, L.input.x, L.input.y, L.input.w, L.input.h, 14, th.input);
  const size_t fitIn = static_cast<size_t>(std::max(8.0f, (L.input.w - 140) / 10.0f));
  if (pending.empty() && !typing) {
    dText(v, L.input.x + 14, L.input.y + 30, 18, th.hint, "Tap here to type a message...");
  } else {
    std::string shown = tailFit(pending, fitIn);
    if (typing && std::fmod(t, 1.0) < 0.5) shown += "|";
    dText(v, L.input.x + 14, L.input.y + 30, 18, th.inputText, shown);
  }
  drawButton(v, L.send, th.accent, 0xFFFFFFFFu, "Send", 18);

  // chat area
  const float ax = L.area.x, aw = L.area.w, ay = L.area.y, ah = L.area.h;
  dRect(v, ax, ay, aw, ah, 12, th.area);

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

  if (bubbles.empty())
    dText(v, ax + aw / 2, ay + ah / 2, 20, th.hint, "Say hi to " + who + "!", -2.0f);
  float cursor = ay + ah - 8.0f + static_cast<float>(scroll);
  for (size_t i = bubbles.size(); i-- > 0;) {
    const Bubble &b = bubbles[i];
    const float top = cursor - b.h;
    if (top >= ay + 2 && cursor <= ay + ah - 2) {
      const float bx = b.user ? ax + aw - 10 - b.w : ax + 10;
      dRect(v, bx, top, b.w, b.h, 14, b.user ? th.bubUser : th.bubAI);
      for (size_t li = 0; li < b.lines.size(); ++li)
        dText(v, bx + 12, top + 8 + bs * 0.95f + static_cast<float>(li) * lineH, bs,
              b.user ? th.bubUserText : th.bubAIText, b.lines[li]);
    }
    cursor = top - 8.0f;
  }
  if (scroll > 0) dText(v, ax + aw - 12, ay + 20, 14, th.accent, "older messages - drag down for newer", -1.0f);
  if (s.theme == 5) {
    static const char *tabNames[3] = {"History", "Chat", "Settings"};
    for (int i = 0; i < 3; ++i)
      drawButton(v, gothicTab(L, i), i == 1 ? th.accent : th.border, 0xFFE8D9C5u, tabNames[i], 14);
  } else {
    dText(v, px + pw / 2, py + ph - 10, 14, th.hint, "Tap the bar to type | drag the chat to scroll | X = close", -2.0f);
  }
}

// The everyday view: she stands on your screen, her reply pops up above her head,
// and a small typing bar appears at the top when you tap her.
void drawCompact(CmdList &v, const Settings &s, const std::vector<ChatLine> &display,
                 const std::string &status, float W, float H, double t) {
  if (s.theme == 5) drawSeasonFx(v, W, H, t, 0.45f);
  const CompactLayout L = compactLayout(s, W, H);
  Theme th = kThemes[std::clamp(s.theme, 0, 5)];
  th.input = fadeColor(th.input, gUiAlpha);
  const uint32_t rawBorder = th.border;
  th.border = fadeColor(th.border, 0.4f + 0.6f * gUiAlpha);
  const int emo = currentEmotion(t);
  const bool girl = s.character != 0;

  float fx = L.cx, fy = L.cy, fk = L.k;
  gHop = gSway = gSquash = 0.0f;
  gGaitI = 0.0f;
  if (s.companion && s.mode == 1) {
    stepFlight(t);
    const double pt = g_pathT.load();
    const float ox = g_offX.load(), oy = g_offY.load();
    fk = 0.72f * (H / 720.0f) * static_cast<float>(s.friendSize) / 100.0f;
    const FlyPoint p = flyPoint(W, H, pt, ox, oy);
    fx = std::clamp(p.x, 40.0f, W - 40.0f);
    fy = std::clamp(p.y, 90.0f * fk, H - 120.0f * fk);
    drawFlightTrail(v, W, H, pt, fk, ox, oy);
  } else if (s.companion && s.mode == 2) {
    fk = 0.8f * (H / 720.0f) * static_cast<float>(s.friendSize) / 100.0f;
    fx = stepWalk(t, W, H, g_tapT.load());
    fy = H * 0.84f - 119.0f * fk;
  }
  if (s.companion) {
    g_fx = fx;
    g_fy = fy;
    g_fk = fk;
  } else {
    g_fk = 0.0f;
  }
  if (s.companion) {
    drawFriend(v, s, fx, fy, fk, t, emo, t < g_talkUntil.load());
    if (s.theme == 5) { // Gothic: a round-cornered dark bubble instead of the plain pill
      dRect(v, L.pillChat.x, L.pillChat.y, L.pillChat.w, L.pillChat.h, 15.0f, 0xFF8B0000u);
      dText(v, L.pillChat.x + 14.0f, L.pillChat.y + 7.0f, 15.0f, 0xFFE8D9C5u, "Chat");
    } else {
      drawButton(v, L.pillChat, th.accent, 0xFFFFFFFFu, "Chat", 15);
    }
    if (g_barOpen.load()) {
    drawButton(v, L.pillHist, th.border, 0xFFFFFFFFu, "History", 15);
    drawButton(v, L.pillGame, th.accent, 0xFFFFFFFFu, "Games", 15);
    drawButton(v, L.pillLook, g_lookKeep.load() ? 0xFF3DBE7Au : th.border, 0xFFFFFFFFu,
               g_looking.load() ? "Looking..." : (g_lookKeep.load() ? "Screen ON (tap=off)" : "Look at screen"), 14);
    drawButton(v, L.pillMic, g_listening.load() ? 0xFFE5484Du : th.accent, 0xFFFFFFFFu,
               g_listening.load() ? "Stop" : "Mic", 15);
    }
    if (s.musicHud && g_barOpen.load()) {
      const bool pl = g_musicPlaying.load();
      drawButton(v, L.pillMus[0], th.accent, 0xFFFFFFFFu, g_searchBusy.load() ? "..." : "Find", 13);
      drawButton(v, L.pillMus[1], th.border, 0xFFFFFFFFu, "Prev", 13);
      drawButton(v, L.pillMus[2], pl ? 0xFF3DBE7Au : th.accent, 0xFFFFFFFFu, pl ? "Pause" : "Play", 13);
      drawButton(v, L.pillMus[3], th.border, 0xFFFFFFFFu, "Next", 13);
      drawButton(v, L.pillMus[4], th.border, 0xFFFFFFFFu, "Vol-", 13);
      drawButton(v, L.pillMus[5], th.border, 0xFFFFFFFFu, "Vol+", 13);
      std::string mt = musicTitleNow();
      if (mt.size() > 34) mt = mt.substr(0, 33) + "~";
      dText(v, L.pillMus[0].x + 2, L.pillMus[0].y + 36, 14, 0xFFFFFFFFu, (pl ? "Now: " : "Music: ") + mt + "  (" + std::to_string(s.musicVol) + "%)");
    }
    {
      std::vector<Res> rs;
      bool open;
      std::string msg;
      {
        std::lock_guard<std::mutex> lock(g_musicMutex);
        rs = g_results;
        open = g_resultsOpen;
        msg = g_searchMsg;
      }
      if (open) {
        drawButton(v, L.resRow[0], 0xFFE5484Du, 0xFFFFFFFFu, g_searchBusy.load() ? "Searching..." : (rs.empty() ? (msg.empty() ? "No songs found - tap to close" : msg) : "Tap a song to play  (tap here to close)"), 15);
        for (size_t i = 0; i < rs.size() && i < 7; ++i) {
          std::string tt = rs[i].title + (rs[i].artist.empty() ? "" : " - " + rs[i].artist);
          if (tt.size() > 38) tt = tt.substr(0, 37) + "~";
          drawButton(v, L.resRow[i + 1], th.accent, 0xFFFFFFFFu, std::to_string(i + 1) + ". " + tt, 14);
        }
      }
    }

    // speech bubble above her head
    std::string text;
    float alpha = 1.0f;
    if (g_listening.load()) {
      text = "Listening... speak now (tap Mic to stop)";
    } else if (!status.empty()) {
      const int n = static_cast<int>(std::fmod(t * 2.5, 3.0)) + 1;
      text = std::string(static_cast<size_t>(n), '.');
    } else if (t < g_bubbleUntil.load()) {
      for (size_t i = display.size(); i-- > 0;)
        if (!display[i].fromUser) {
          text = display[i].text;
          break;
        }
      alpha = static_cast<float>(std::clamp(g_bubbleUntil.load() - t, 0.0, 1.0));
    }
    if (!text.empty()) {
      const float bs = std::clamp(static_cast<float>(s.textSize), 14.0f, 22.0f) * std::max(0.8f, H / 720.0f);
      const float maxW = std::min(W * 0.36f, 420.0f);
      const size_t maxChars = static_cast<size_t>(std::max(8.0f, (maxW - 24.0f) / (bs * 0.55f)));
      auto lines = wrapText(text, maxChars);
      if (lines.size() > 7) {
        lines.resize(7);
        lines.back() += "...";
      }
      size_t longest = 1;
      for (const auto &l : lines) longest = std::max(longest, l.size());
      const float bw = std::min(maxW, static_cast<float>(longest) * bs * 0.55f + 24.0f);
      const float lh = bs * 1.3f;
      const float bh = static_cast<float>(lines.size()) * lh + 16.0f;
      const float headTop = fy - (s.character == 4 ? 138.0f : s.character == 2 ? 115.0f : s.character == 3 ? 62.0f : girl ? 78.0f : 58.0f) * fk - 14.0f;
      const float bx = std::clamp(fx - bw / 2, 8.0f, W - bw - 8.0f);
      const float by = std::max(8.0f, headTop - bh - 12.0f);
      dRect(v, bx - 2, by - 2, bw + 4, bh + 4, 16, fadeColor(rawBorder, alpha * (0.4f + 0.6f * gUiAlpha)));
      dRect(v, bx, by, bw, bh, 14, fadeColor(0xFFFFFFFFu, alpha * gUiAlpha));
      const float tx = std::clamp(fx, bx + 20, bx + bw - 20);
      dTri(v, tx - 9, by + bh - 1, tx + 9, by + bh - 1, fx, std::min(headTop + 4, by + bh + 16), fadeColor(0xFFFFFFFFu, alpha * gUiAlpha));
      for (size_t i = 0; i < lines.size(); ++i)
        dText(v, bx + 12, by + 8 + bs * 0.95f + static_cast<float>(i) * lh, bs,
              fadeColor(0xFF4A3550u, alpha), lines[i]);
    }
  }

  if (g_barOpen.load()) {
    std::string pending;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      pending = g_pendingMessage;
    }
    dRect(v, L.bar.x - 2, L.bar.y - 2, L.bar.w + 4, L.bar.h + 4, 20, fadeColor(th.accent, 0.4f + 0.6f * gUiAlpha));
    dRect(v, L.bar.x, L.bar.y, L.bar.w, L.bar.h, 18, th.input);
    const size_t fit = static_cast<size_t>(std::max(8.0f, (L.barSend.x - L.bar.x - 30) / 10.0f));
    if (pending.empty()) {
      dText(v, L.bar.x + 16, L.bar.y + 36, 20, th.hint, g_searchMode.load() ? "Search a song or artist..." : "Type your message...");
    } else {
      std::string shown = tailFit(pending, fit);
      if (std::fmod(t, 1.0) < 0.5) shown += "|";
      dText(v, L.bar.x + 16, L.bar.y + 36, 20, th.inputText, shown);
    }
    drawButton(v, L.barSend, th.accent, 0xFFFFFFFFu, "Send", 19);
    drawButton(v, L.barClose, th.border, 0xFFFFFFFFu, "X", 19);
    std::vector<std::string> learned;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      learned = g_learned;
    }
    const auto sg = suggestionsFor(pending, learned);
    for (size_t i = 0; i < sg.size(); ++i) drawButton(v, L.chip[i], th.accent, 0xFFFFFFFFu, sg[i], 19);
  }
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
  gUiAlpha = static_cast<float>(std::clamp(s.opacity, 10, 100)) / 100.0f;

  if (!g_enabled.load() || g_hideHud.load()) {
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
    if (rows.empty()) rows.push_back({0xFFCCCCCCu, "AI Chat Gothic ready."});

    const float panelH = pad * 2 + lineH * static_cast<float>(rows.size());
    const float x = (surface.width - panelW) * static_cast<float>(s.posX) / 100.0f;
    const float y = (surface.height - panelH) * static_cast<float>(s.posY) / 100.0f;

    dRect(cmds, x, y, panelW, panelH, 8.0f, 0x99000000u);
    for (size_t i = 0; i < rows.size(); ++i)
      dText(cmds, x + pad, y + pad + size + lineH * static_cast<float>(i), size, rows[i].color, rows[i].text);
  }

  drawCompact(cmds, s, display, status, surface.width, surface.height, t);
  if (g_gameOpen) drawGames(cmds, kThemes[std::clamp(s.theme, 0, 5)], surface.width, surface.height);
  pl::modmenu::submitDrawCommands(kModuleId, cmds);
}

void pushChatSchema() {
  std::string pending, status, last, who;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    who = charNameOf(g_settings);
    pending = g_pendingMessage;
    status = g_status;
    for (size_t i = g_display.size(); i-- > 0;)
      if (!g_display[i].fromUser) {
        last = g_display[i].text;
        break;
      }
  }
  if (last.size() > 700) last = last.substr(0, 700) + "...";
  using namespace pl::modmenu;
  ConfigSchemaBuilder b;
  b.category("chat", "Chat").defaultCategory("chat");
  ConfigNodeV2 msg;
  msg.id = "message";
  msg.key = "message";
  msg.category = "chat";
  msg.title = "Your message";
  msg.type = ConfigControlTypeV2::Text;
  msg.placeholder = "Type here, then tap Send";
  msg.maxLength = 600;
  msg.currentValue = pending;
  msg.hasCurrentValue = true;
  b.node(msg);
  ConfigNodeV2 send;
  send.id = "send";
  send.key = "send";
  send.category = "chat";
  send.title = "Send";
  send.type = ConfigControlTypeV2::Button;
  b.node(send);
  ConfigNodeV2 reply;
  reply.id = "reply";
  reply.category = "chat";
  reply.type = ConfigControlTypeV2::Info;
  reply.title = status.empty() ? who + " says:" : who + " is thinking...";
  reply.description = last.empty() ? "(no reply yet)" : last;
  b.node(reply);
  ConfigNodeV2 clear;
  clear.id = "clear";
  clear.key = "clear";
  clear.category = "chat";
  clear.title = "Clear chat";
  clear.type = ConfigControlTypeV2::Button;
  b.node(clear);
  ConfigNodeV2 count;
  count.id = "count";
  count.category = "chat";
  count.type = ConfigControlTypeV2::Info;
  count.title = "Messages sent: " + std::to_string(g_sendCount.load());
  b.node(count);
  setConfigSchemaJson(kModuleId, b.toJson());
}

void setStatus(const std::string &status) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_status = status;
  }
  refreshHud();
  pushChatSchema();
}

void addDisplay(bool fromUser, const std::string &text) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_display.push_back({fromUser, text});
    if (g_display.size() > 100) g_display.erase(g_display.begin());
  }
  refreshHud();
  pushChatSchema();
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

bool g_voicePicked = false;
// Pick a soft female-sounding voice from the phone's speech engine, if it has one.
template <class F> void pickSweetVoice(JNIEnv *env, F &&clearEx) {
  jclass ttsCls = env->GetObjectClass(g_tts);
  jmethodID getVoices = env->GetMethodID(ttsCls, "getVoices", "()Ljava/util/Set;");
  jmethodID setVoice = env->GetMethodID(ttsCls, "setVoice", "(Landroid/speech/tts/Voice;)I");
  clearEx();
  if (!getVoices || !setVoice) { g_voicePicked = true; return; }
  jobject set = env->CallObjectMethod(g_tts, getVoices);
  clearEx();
  if (!set) return; // engine still starting: try again next time
  env->PushLocalFrame(600);
  jclass setCls = env->FindClass("java/util/Set");
  jmethodID toArr = env->GetMethodID(setCls, "toArray", "()[Ljava/lang/Object;");
  jclass voiceCls = env->FindClass("android/speech/tts/Voice");
  jmethodID vName = voiceCls ? env->GetMethodID(voiceCls, "getName", "()Ljava/lang/String;") : nullptr;
  jmethodID vLoc = voiceCls ? env->GetMethodID(voiceCls, "getLocale", "()Ljava/util/Locale;") : nullptr;
  jclass locCls = env->FindClass("java/util/Locale");
  jmethodID lLang = locCls ? env->GetMethodID(locCls, "getLanguage", "()Ljava/lang/String;") : nullptr;
  jmethodID lCountry = locCls ? env->GetMethodID(locCls, "getCountry", "()Ljava/lang/String;") : nullptr;
  clearEx();
  jobject best = nullptr;
  int bestScore = 0;
  if (toArr && vName && vLoc && lLang && lCountry) {
    jobjectArray arr = static_cast<jobjectArray>(env->CallObjectMethod(set, toArr));
    clearEx();
    const jsize n = arr ? env->GetArrayLength(arr) : 0;
    for (jsize i = 0; i < n && i < 400; ++i) {
      jobject vo = env->GetObjectArrayElement(arr, i);
      jstring jn = static_cast<jstring>(env->CallObjectMethod(vo, vName));
      jobject loc = env->CallObjectMethod(vo, vLoc);
      clearEx();
      std::string name, lang, country;
      auto str = [&](jstring js) {
        std::string r;
        if (js) { const char *c = env->GetStringUTFChars(js, nullptr); if (c) { r = c; env->ReleaseStringUTFChars(js, c); } }
        return r;
      };
      name = str(jn);
      if (loc) {
        lang = str(static_cast<jstring>(env->CallObjectMethod(loc, lLang)));
        country = str(static_cast<jstring>(env->CallObjectMethod(loc, lCountry)));
      }
      clearEx();
      for (auto &c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      int sc = 0;
      if (lang == "en") sc += 3;
      if (country == "IN") sc += 2;
      if (name.find("female") != std::string::npos) sc += 10;
      if (name.find("-x-ena") != std::string::npos || name.find("-x-ene") != std::string::npos ||
          name.find("-x-tpf") != std::string::npos || name.find("-x-gba") != std::string::npos ||
          name.find("-x-iob") != std::string::npos || name.find("-x-hia") != std::string::npos) sc += 6;
      if (name.find("male") != std::string::npos && name.find("female") == std::string::npos) sc -= 20;
      if (name.find("network") != std::string::npos) sc -= 2; // offline voices are safer
      if (lang != "en") sc -= 6;
      if (sc > bestScore) { bestScore = sc; best = vo; }
    }
    if (best) {
      env->CallIntMethod(g_tts, setVoice, best);
      clearEx();
    }
  }
  env->PopLocalFrame(nullptr);
  g_voicePicked = true;
}

void speakText(const std::string &textIn, int emo) {
  int pitchPct = 100, ratePct = 100;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    pitchPct = g_settings.voicePitch;
    ratePct = g_settings.voiceRate;
  }
  float pitch = static_cast<float>(pitchPct) / 100.0f * 1.2f; // sweet and cute
  float rate = static_cast<float>(ratePct) / 100.0f * 0.96f;
  switch (emo) {
  case EmoHappy: pitch *= 1.12f; break;
  case EmoLaugh: pitch *= 1.2f; rate *= 1.1f; break;
  case EmoSad: pitch *= 0.85f; rate *= 0.85f; break;
  case EmoSurprised: pitch *= 1.25f; break;
  case EmoAngry: pitch *= 0.9f; rate *= 1.1f; break;
  case EmoLove: pitch *= 1.08f; rate *= 0.92f; break;
  case EmoScared: pitch *= 1.2f; rate *= 1.15f; break;
  case EmoShy: pitch *= 1.05f; rate *= 0.9f; break;
  case EmoWink: pitch *= 1.1f; rate *= 0.95f; break;
  case EmoExcited: pitch *= 1.2f; rate *= 1.12f; break;
  case EmoSmug: pitch *= 1.02f; rate *= 0.88f; break;
  case EmoSleepy: pitch *= 0.92f; rate *= 0.72f; break;
  case EmoCry: pitch *= 1.0f; rate *= 0.8f; break;
  case EmoPout: pitch *= 1.1f; rate *= 0.9f; break;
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
        if (!g_voicePicked) pickSweetVoice(env, clearEx);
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

std::string emotionRule(int character, const std::string &who) {
  return std::string(" You are also a cute, playful ") +
         (character == 0 ? "ghost companion named " : character == 1 ? "chibi girl companion named " : "cute companion named ") + who +
         " with real feelings. Begin EVERY reply with exactly one emotion tag in square "
         "brackets, chosen from: [happy] [sad] [surprised] [angry] [love] [scared] "
         "[laugh] [shy] [wink] [sleepy] [excited] [smug] [cry] [pout], then your short reply.";
}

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
      else if (tag == "wink") emo = EmoWink;
      else if (tag == "sleepy") emo = EmoSleepy;
      else if (tag == "excited") emo = EmoExcited;
      else if (tag == "smug") emo = EmoSmug;
      else if (tag == "cry") emo = EmoCry;
      else if (tag == "pout") emo = EmoPout;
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

// --- live capture: grab the frame just before the game swaps buffers ---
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
  if (!query || !readPx || !getInt || !bindFb) {
    g_capFail = true;
    return;
  }
  int w = 0, h = 0;
  query(dpy, surf, 0x3057, &w);
  query(dpy, surf, 0x3056, &h);
  if (w <= 0 || h <= 0 || w > 8000 || h > 8000) {
    g_capFail = true;
    return;
  }
  int prev = 0;
  getInt(0x8CAA, &prev); // GL_READ_FRAMEBUFFER_BINDING
  bindFb(0x8CA8, 0);
  std::vector<unsigned char> px(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
  readPx(0, 0, w, h, 0x1908, 0x1401, px.data());
  bindFb(0x8CA8, static_cast<unsigned>(prev));
  // GL rows start at the bottom: flip
  std::vector<unsigned char> flipped(px.size());
  const size_t row = static_cast<size_t>(w) * 4;
  for (int y = 0; y < h; ++y)
    std::copy_n(&px[static_cast<size_t>(h - 1 - y) * row], row, &flipped[static_cast<size_t>(y) * row]);
  bool any = false;
  for (size_t i = 0; i < flipped.size() && !any; i += 4097)
    if (flipped[i] || flipped[i + 1 < flipped.size() ? i + 1 : i]) any = true;
  std::string b64;
  if (!any || !encodeJpegB64(flipped.data(), w, h, b64)) {
    g_capFail = true;
    return;
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_capB64 = std::move(b64);
  }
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

void captureScreenWorker(bool quiet) {
  if (g_looking.exchange(true)) return;
  setStatus("Looking at your screen...");
  bool ok = false;
  if (installSwapHook()) {
    g_hideHud = true; // keep our own buttons out of the picture
    refreshHud();
    std::this_thread::sleep_for(std::chrono::milliseconds(260));
    g_capDone = false;
    g_capFail = false;
    g_capReq = true;
    for (int i = 0; i < 150 && !g_capDone.load() && !g_capFail.load() && !g_shuttingDown.load(); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    g_capReq = false;
    ok = g_capDone.load();
    g_hideHud = false;
    if (ok) {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_attachB64 = g_capB64;
    }
  }
  setStatus("");
  if (!g_shuttingDown.load() && !quiet)
    addDisplay(false, ok ? "Got it, I can see your screen! Now ask me about it."
                         : "I couldn't grab the game screen on this device. Turn off the live-look "
                           "option and use a gallery screenshot instead.");
  g_looking = false;
}

void attachFromGallery() {
  pl::input::openDocument("image/*", [](const pl::input::DocumentResult &r) {
    if (!r.success) return;
    std::vector<unsigned char> bytes;
    {
      std::ifstream f(r.path, std::ios::binary); // deleted after this callback: read now
      if (f) bytes.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }
    if (bytes.empty() || bytes.size() > 20u * 1024u * 1024u) {
      addDisplay(false, "Couldn't read that screenshot.");
      return;
    }
    std::lock_guard<std::mutex> wl(g_mutex);
    g_workers.emplace_back([bytes = std::move(bytes)]() {
      int w = 0, h = 0, c = 0;
      unsigned char *raw = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &c, 4);
      std::string b64;
      const bool ok = raw && encodeJpegB64(raw, w, h, b64);
      if (raw) stbi_image_free(raw);
      if (ok) {
        {
          std::lock_guard<std::mutex> lock(g_mutex);
          g_attachB64 = std::move(b64);
        }
        addDisplay(false, "Screenshot attached! Ask me about it.");
      } else {
        addDisplay(false, "Couldn't read that screenshot. Use a PNG or JPG.");
      }
    });
  });
}

void askAi(const std::string &userText, bool react = false) {
  Settings s;
  std::vector<std::pair<std::string, std::string>> convo;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    s = g_settings;
    if (!react) g_convo.emplace_back("user", userText);
    if (g_convo.size() > 16) g_convo.erase(g_convo.begin(), g_convo.end() - 16);
    // The API needs the conversation to start with a user turn.
    while (!g_convo.empty() && g_convo.front().first != "user") g_convo.erase(g_convo.begin());
    convo = g_convo;
    if (react) convo = {{"user", userText}};
  }
  if (!react && g_lookKeep.load() && s.lookLive) {
    captureScreenWorker(true); // fresh screenshot for every message
    setStatus("AI is thinking...");
  }
  std::string image;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!react && g_lookKeep.load()) image = g_attachB64; // Look stays ON for every message until switched off
    else image.swap(g_attachB64);                // otherwise used for this message only
  }
  if (react && (image.empty() || s.provider == 2 || s.provider == 5)) return;
  if (!image.empty() && (s.provider == 2 || s.provider == 5)) {
    setStatus("");
    addDisplay(false, "[This provider can't look at pictures. Switch the provider to Gemini (free) or Claude "
                      "in AI Chat settings, then press Look again.]");
    g_convo.pop_back();
    return;
  }

  const bool claude = s.provider == 0;
  const char *defaultModel = kDefaultClaudeModel;
  if (s.provider == 1) defaultModel = kDefaultOpenAiModel;
  else if (s.provider == 2) defaultModel = kDefaultGroqModel;
  else if (s.provider == 3) defaultModel = kDefaultGeminiModel;
  else if (s.provider == 4) defaultModel = "openrouter/free";
  else if (s.provider == 5) defaultModel = "gpt-oss-120b";
  else if (s.provider == 6) defaultModel = "mistral-small-latest";
  std::string model = trim(s.model);
  // A model name from another provider (e.g. "gemini-..." while on Groq) can never work.
  auto lower = [](std::string v) {
    for (auto &c : v) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return v;
  };
  {
    const std::string m = lower(model);
    const bool foreign = (s.provider != 3 && m.rfind("gemini", 0) == 0) ||
                         (s.provider != 0 && m.rfind("claude", 0) == 0) ||
                         (s.provider != 1 && m.rfind("gpt-", 0) == 0 && m.rfind("gpt-oss", 0) != 0) ||
                         (s.provider == 5 && m.find('/') != std::string::npos) ||
                         (s.provider == 6 && (m.find('/') != std::string::npos || m.rfind("gpt", 0) == 0));
    if (model.empty() || foreign) model = defaultModel;
  }

  std::string url;
  std::vector<std::pair<std::string, std::string>> headers;
  const std::string key = trim(s.keys[std::clamp(s.provider, 0, 6)]);
  const std::string system = s.persona + emotionRule(s.character, charNameOf(s)) +
      (react ? std::string(" You are secretly watching the player's Minecraft screen like a friend sitting next to them. "
          "React to what is happening right now (a chat message from another player, winning, losing, dying, taking damage, "
          "a mob, a build, loot, a funny moment) with ONE short natural sentence in your own style and an emotion tag. "
          "Do not describe the screen. If nothing interesting is happening, reply exactly [none].")
        : std::string()) +
      (image.empty() ? std::string() : std::string(" The player attached a screenshot of their Minecraft screen. Answer about what you can see in it, in at most three short sentences."));

  if (claude) {
    url = "https://api.anthropic.com/v1/messages";
    headers = {{"content-type", "application/json"},
               {"x-api-key", key},
               {"anthropic-version", "2023-06-01"}};
  } else {
    // ChatGPT, Groq and Gemini all speak the OpenAI chat format.
    url = "https://api.openai.com/v1/chat/completions";
    if (s.provider == 2) url = "https://api.groq.com/openai/v1/chat/completions";
    else if (s.provider == 3)
      url = "https://generativelanguage.googleapis.com/v1beta/openai/chat/completions";
    else if (s.provider == 4) url = "https://openrouter.ai/api/v1/chat/completions";
    else if (s.provider == 5) url = "https://api.cerebras.ai/v1/chat/completions";
    else if (s.provider == 6) url = "https://api.mistral.ai/v1/chat/completions";
    headers = {{"content-type", "application/json"},
               {"Authorization", "Bearer " + key}};
  }

  auto buildBody = [&](const std::string &m) {
    std::string body;
    if (claude) {
      body = "{\"model\":\"" + jsonEscape(m) + "\",\"max_tokens\":400,\"system\":\"" +
             jsonEscape(system) + "\",\"messages\":[";
    } else {
      body = "{\"model\":\"" + jsonEscape(m) + "\"";
      if (s.provider == 2 && m.rfind("openai/gpt-oss", 0) == 0)
        body += ",\"reasoning_effort\":\"low\",\"max_completion_tokens\":600";
      body += ",\"messages\":[{\"role\":\"system\",\"content\":\"" + jsonEscape(system) + "\"}";
    }
    for (size_t i = 0; i < convo.size(); ++i) {
      if (claude && i > 0) body += ",";
      if (!claude) body += ",";
      const bool withImg = !image.empty() && i + 1 == convo.size() && convo[i].first == "user";
      if (!withImg) {
        body += "{\"role\":\"" + convo[i].first + "\",\"content\":\"" +
                jsonEscape(convo[i].second) + "\"}";
      } else if (claude) {
        body += "{\"role\":\"user\",\"content\":[{\"type\":\"image\",\"source\":{\"type\":\"base64\","
                "\"media_type\":\"image/jpeg\",\"data\":\"" + image + "\"}},{\"type\":\"text\",\"text\":\"" +
                jsonEscape(convo[i].second) + "\"}]}";
      } else {
        body += "{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\"" + jsonEscape(convo[i].second) +
                "\"},{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:image/jpeg;base64," + image + "\"}}]}";
      }
    }
    body += "]}";
    return body;
  };

  // Groq retires models often: if the model is gone, quietly try the current ones.
  std::vector<std::string> candidates{model};
  if (s.provider == 2)
    for (const char *m : {"openai/gpt-oss-120b", "openai/gpt-oss-20b", "qwen/qwen3.8-27b"})
      if (model != m) candidates.emplace_back(m);
  if (s.provider == 5)
    for (const char *m : {"gpt-oss-120b", "qwen-3.8-27b", "llama3.1-8b"})
      if (model != m) candidates.emplace_back(m);

  HttpResult res;
  for (size_t ci = 0; ci < candidates.size(); ++ci) {
    model = candidates[ci];
    res = httpPost(url, headers, buildBody(model));
    const bool modelGone = (s.provider == 2 || s.provider == 5) && (res.status == 404 || res.status == 400) &&
                           lower(res.body).find("model") != std::string::npos;
    if (!modelGone) break;
  }
  if (res.status >= 200 && res.status < 300 && (s.provider == 2 || s.provider == 5) && model != trim(s.model)) {
    { // remember the model that works
      std::lock_guard<std::mutex> lock(g_mutex);
      g_settings.model = model;
    }
    saveSettings();
  }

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
    else if (res.status == 429)
      error = "Daily free limit reached for " + model +
              ". Try another free provider (OpenRouter, Cerebras, Groq, Mistral) or wait a bit.";
    else if (error.size() > 220) error.resize(220);
  }

  if (g_shuttingDown.load()) return;
  if (react) {
    if (!error.empty()) { g_reactBackoff = nowSec() + 240.0; return; }
    std::string low = reply;
    for (auto &c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (low.find("[none]") != std::string::npos || trim(reply).empty()) return;
  }

  int emo = EmoIdle;
  if (!error.empty()) {
    g_emotion = EmoSad;
    g_emotionUntil = nowSec() + 8.0;
    g_bubbleUntil = nowSec() + 12.0;
  }
  if (error.empty()) {
    emo = parseEmotion(reply);
    if (reply.empty()) reply = "...";
    const double t = nowSec();
    g_emotion = emo;
    g_emotionUntil = t + 10.0;
    g_talkUntil = t + std::min(8.0, 1.0 + static_cast<double>(reply.size()) * 0.06);
    g_bubbleUntil = t + std::clamp(6.0 + static_cast<double>(reply.size()) * 0.06, 6.0, 24.0);
  }

  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (react) {
    } else if (error.empty()) {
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
    if (g_voiceTurn.exchange(false)) say = true;
    if (say) {
      try {
        speakText(reply, emo);
      } catch (...) {
      }
    }
  } else {
    g_voiceTurn = false;
    addDisplay(false, "[" + error + "]");
  }
  LOGI("request done (status %d)", res.status);
}

void startSend(bool fromMenu = true) {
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
  learnWords(text);
  if (trim(s.keys[std::clamp(s.provider, 0, 6)]).empty()) {
    g_busy = false;
    addDisplay(false, "[Paste your API key in the AI Chat settings first]");
    return;
  }

  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_pendingMessage.clear(); // empty the text box for the next message
  }
  ++g_sendCount;
  addDisplay(true, text);
  setStatus("AI is thinking...");

  std::lock_guard<std::mutex> lock(g_mutex);
  if (s.closeMenu && fromMenu) {
    g_workers.emplace_back([]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(450));
      if (!g_shuttingDown.load()) pl::modmenu::requestCloseMenu();
    });
  }
  g_workers.emplace_back([text]() {
    try {
      askAi(text);
    } catch (...) {
      if (!g_shuttingDown.load()) addDisplay(false, "[Something went wrong]");
    }
    g_busy = false;
  });
}

// ---- Music player: plays the songs you add, with its own volume ----
std::string musicDir() {
  if (g_settingsPath.empty()) return {};
  return (std::filesystem::path(g_settingsPath).parent_path() / "music").string();
}
void savePlaylist() {
  const std::string dir = musicDir();
  if (dir.empty()) return;
  std::ofstream f(std::filesystem::path(dir) / "list.txt", std::ios::trunc);
  std::lock_guard<std::mutex> lock(g_musicMutex);
  for (const auto &sg : g_songs) f << sg.file << "\t" << sg.title << "\n";
  g_musicCount = static_cast<int>(g_songs.size());
}
void loadPlaylist() {
  const std::string dir = musicDir();
  if (dir.empty()) return;
  std::ifstream f(std::filesystem::path(dir) / "list.txt");
  std::string line;
  std::lock_guard<std::mutex> lock(g_musicMutex);
  g_songs.clear();
  while (std::getline(f, line)) {
    const size_t t = line.find('\t');
    if (t == std::string::npos) continue;
    Song sg{line.substr(0, t), line.substr(t + 1)};
    if (std::filesystem::exists(sg.file)) g_songs.push_back(sg);
  }
  g_musicCount = static_cast<int>(g_songs.size());
}
void musicNote(const std::string &m) { addDisplay(false, "[Music] " + m); }

void addSongFromPhone() {
  pl::input::openDocument("audio/*", [](const pl::input::DocumentResult &r) {
    if (!r.success) return;
    const std::string dir = musicDir();
    if (dir.empty()) return;
    try {
      std::filesystem::create_directories(dir);
    } catch (...) {
    }
    std::string name = r.displayName.empty() ? "Song" : r.displayName;
    std::string ext = ".mp3", title = name;
    const size_t dot = name.rfind('.');
    if (dot != std::string::npos && name.size() - dot <= 6) {
      ext = name.substr(dot);
      title = name.substr(0, dot);
    }
    if (title.size() > 60) title.resize(60);
    const std::string dest = (std::filesystem::path(dir) / ("s" + std::to_string(static_cast<long long>(nowSec() * 1000.0)) + ext)).string();
    {
      std::ifstream in(r.path, std::ios::binary); // deleted after this callback: copy now
      std::ofstream out(dest, std::ios::binary | std::ios::trunc);
      if (!in || !out) {
        musicNote("Couldn't read that song.");
        return;
      }
      out << in.rdbuf();
    }
    {
      std::lock_guard<std::mutex> lock(g_musicMutex);
      g_songs.push_back({dest, title});
    }
    savePlaylist();
    musicCmd(9);
    musicNote("Added: " + title + " (" + std::to_string(g_musicCount.load()) + " songs). Tap Add again for more.");
  });
}

// ---- Search free music online (Audius + optional Jamendo) and play it ----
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

void musicSearch(const std::string &query) {
  if (g_searchBusy.exchange(true)) return;
  {
    std::lock_guard<std::mutex> lock(g_musicMutex);
    g_results.clear();
    g_resultsOpen = true;
    g_searchMsg.clear();
  }
  std::string jam;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    jam = trim(g_settings.jamendoId);
  }
  std::vector<Res> out;
  const std::string q = urlEncode(query);
  const std::vector<std::pair<std::string, std::string>> hdr = {{"Accept", "application/json"}};
  // Audius (free, no key)
  {
    const HttpResult r = httpPost("https://api.audius.co/v1/tracks/search?query=" + q + "&limit=8&app_name=LeviAiChat", hdr, "", true);
    if (r.error.empty() && r.status >= 200 && r.status < 300) {
      const std::string &b = r.body;
      size_t pos = 0;
      while (out.size() < 8 && (pos = b.find("\"title\":\"", pos)) != std::string::npos) {
        // track id = closest "id":"..." before the title
        const size_t idp = b.rfind("\"id\":\"", pos);
        std::string id, title, artist;
        if (idp != std::string::npos) {
          const size_t e = b.find('"', idp + 6);
          if (e != std::string::npos) id = b.substr(idp + 6, e - idp - 6);
        }
        extractJsonString(b.substr(pos, 400), "title", title);
        const size_t np = b.find("\"name\":\"", pos);
        if (np != std::string::npos && np - pos < 3000) extractJsonString(b.substr(np, 200), "name", artist);
        pos += 9;
        if (id.empty() || title.empty() || id.size() > 16) continue;
        bool dup = false;
        for (const auto &o : out) dup = dup || o.url.find("/" + id + "/") != std::string::npos;
        if (dup) continue;
        out.push_back({title, artist, "https://api.audius.co/v1/tracks/" + id + "/stream?app_name=LeviAiChat"});
      }
    }
  }
  // Jamendo (free Creative Commons music) if the user added a client id
  if (!jam.empty()) {
    const HttpResult r = httpPost("https://api.jamendo.com/v3.0/tracks/?client_id=" + urlEncode(jam) + "&format=json&limit=6&audioformat=mp32&search=" + q, hdr, "", true);
    if (r.error.empty() && r.status >= 200 && r.status < 300) {
      const std::string &b = r.body;
      size_t pos = 0;
      while ((pos = b.find("{\"id\":\"", pos)) != std::string::npos) {
        size_t nx = b.find("{\"id\":\"", pos + 5);
        if (nx == std::string::npos) nx = b.size();
        const std::string chunk = b.substr(pos, nx - pos);
        pos = nx;
        std::string name, artist, audio;
        extractJsonString(chunk, "name", name);
        extractJsonString(chunk, "artist_name", artist);
        extractJsonString(chunk, "audio", audio);
        if (!name.empty() && audio.rfind("http", 0) == 0) out.push_back({name, artist, audio});
        if (out.size() >= 14) break;
      }
    }
  }
  if (out.size() > 7) out.resize(7);
  {
    std::lock_guard<std::mutex> lock(g_musicMutex);
    g_results = out;
    g_searchMsg = out.empty() ? "Nothing found / no internet - tap to close" : "";
  }
  g_searchBusy = false;
}


void musicLoop() {
  bool attached = false;
  JNIEnv *env = attachEnv(attached);
  if (!env) return;
  auto clearEx = [&]() { if (env->ExceptionCheck()) env->ExceptionClear(); };
  jclass local = env->FindClass("android/media/MediaPlayer");
  clearEx();
  if (!local) { if (attached) g_vm->DetachCurrentThread(); return; }
  jclass mpc = static_cast<jclass>(env->NewGlobalRef(local));
  env->DeleteLocalRef(local);
  const jmethodID ctor = env->GetMethodID(mpc, "<init>", "()V");
  const jmethodID setDS = env->GetMethodID(mpc, "setDataSource", "(Ljava/lang/String;)V");
  const jmethodID prepare = env->GetMethodID(mpc, "prepare", "()V");
  const jmethodID start = env->GetMethodID(mpc, "start", "()V");
  const jmethodID pause = env->GetMethodID(mpc, "pause", "()V");
  const jmethodID stop = env->GetMethodID(mpc, "stop", "()V");
  const jmethodID release = env->GetMethodID(mpc, "release", "()V");
  const jmethodID setVol = env->GetMethodID(mpc, "setVolume", "(FF)V");
  const jmethodID isPl = env->GetMethodID(mpc, "isPlaying", "()Z");
  clearEx();
  jobject mp = nullptr;
  bool paused = false, radio = false;
  int idx = -1, resIdx = -1;
  auto gain = [&]() {
    int v;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      v = g_settings.musicVol;
    }
    const float f = static_cast<float>(v) / 100.0f;
    return f * f;
  };
  auto killMp = [&]() {
    if (mp) {
      env->CallVoidMethod(mp, stop);
      clearEx();
      env->CallVoidMethod(mp, release);
      clearEx();
      env->DeleteGlobalRef(mp);
      mp = nullptr;
    }
    g_musicPlaying = false;
    paused = false;
  };
  auto playSource = [&](const std::string &src, const std::string &title) -> bool {
    killMp();
    if (!ctor || !setDS || !prepare || !start || !setVol) return false;
    env->PushLocalFrame(16);
    jobject loc = env->NewObject(mpc, ctor);
    clearEx();
    bool ok = false;
    if (loc) {
      mp = env->NewGlobalRef(loc);
      jstring js = env->NewStringUTF(src.c_str());
      env->CallVoidMethod(mp, setDS, js);
      if (!env->ExceptionCheck()) {
        env->CallVoidMethod(mp, prepare);
        if (!env->ExceptionCheck()) {
          const float g = gain();
          env->CallVoidMethod(mp, setVol, g, g);
          env->CallVoidMethod(mp, start);
          ok = !env->ExceptionCheck();
        }
      }
      clearEx();
    }
    env->PopLocalFrame(nullptr);
    if (!ok) {
      killMp();
      return false;
    }
    g_musicPlaying = true;
    paused = false;
    std::lock_guard<std::mutex> lock(g_musicMutex);
    g_musicTitle = title;
    return true;
  };
  auto songCount = [&]() { std::lock_guard<std::mutex> lock(g_musicMutex); return static_cast<int>(g_songs.size()); };
  auto playIdx = [&](int i) {
    Song sg;
    {
      std::lock_guard<std::mutex> lock(g_musicMutex);
      if (i < 0 || i >= static_cast<int>(g_songs.size())) return false;
      sg = g_songs[static_cast<size_t>(i)];
    }
    radio = false;
    idx = i;
    if (playSource(sg.file, sg.title)) return true;
    musicNote("Couldn't play: " + sg.title + " (unsupported file?)");
    return false;
  };
  auto step = [&](int dir) {
    const int n = songCount();
    if (n == 0) { killMp(); return; }
    bool shuf;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      shuf = g_settings.musicShuffle;
    }
    int nxt;
    if (shuf && n > 1 && dir > 0) {
      nxt = static_cast<int>(nowSec() * 1000.0) % n;
      if (nxt == idx) nxt = (nxt + 1) % n;
    } else {
      nxt = ((idx < 0 ? (dir > 0 ? -1 : 0) : idx) + dir + n) % n;
    }
    for (int tries = 0; tries < n; ++tries) {
      if (playIdx(nxt)) return;
      nxt = (nxt + 1) % n;
    }
  };

  while (!g_shuttingDown.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    int cmd = 0;
    {
      std::lock_guard<std::mutex> lock(g_musicMutex);
      if (!g_musicCmds.empty()) {
        cmd = g_musicCmds.front();
        g_musicCmds.pop_front();
      }
    }
    if (cmd >= 100) {
      Res rq;
      {
        std::lock_guard<std::mutex> lock(g_musicMutex);
        rq = g_playReq;
      }
      resIdx = cmd - 100;
      radio = true;
      musicNote("Loading: " + rq.title + "...");
      if (!playSource(rq.url, rq.title + (rq.artist.empty() ? "" : " - " + rq.artist))) {
        radio = false;
        resIdx = -1;
        musicNote("Couldn't stream that one. Try another.");
      }
    } else if (cmd == 1) {
      if (!mp) {
        if (songCount() == 0) musicNote("No songs yet. Open Music Player in the menu and tap Add song.");
        else step(1);
      } else if (paused) {
        env->CallVoidMethod(mp, start);
        clearEx();
        paused = false;
        g_musicPlaying = true;
      } else {
        env->CallVoidMethod(mp, pause);
        clearEx();
        paused = true;
        g_musicPlaying = false;
      }
    } else if (cmd == 2 || cmd == 3) {
      if (radio && resIdx >= 0) { // walk through the search results
        Res rq;
        bool have = false;
        const int ni = resIdx + (cmd == 2 ? 1 : -1);
        {
          std::lock_guard<std::mutex> lock(g_musicMutex);
          if (ni >= 0 && ni < static_cast<int>(g_results.size())) { rq = g_results[static_cast<size_t>(ni)]; have = true; }
        }
        if (have) {
          resIdx = ni;
          if (!playSource(rq.url, rq.title + (rq.artist.empty() ? "" : " - " + rq.artist))) musicNote("Couldn't stream that one.");
        }
      } else if (radio) {
        killMp();
      } else {
        step(cmd == 2 ? 1 : -1);
      }
    } else if (cmd == 4) {
      killMp();
      std::lock_guard<std::mutex> lock(g_musicMutex);
      g_musicTitle.clear();
    } else if (cmd == 5) {
      if (mp && setVol) {
        const float g = gain();
        env->CallVoidMethod(mp, setVol, g, g);
        clearEx();
      }
    } else if (cmd == 6) {
      std::string url;
      {
        std::lock_guard<std::mutex> lock(g_mutex);
        url = trim(g_settings.radioUrl);
      }
      if (url.empty()) {
        musicNote("Paste a radio stream link first (Music Player > Radio link).");
      } else {
        radio = true;
        resIdx = -1;
        musicNote("Connecting to radio...");
        if (!playSource(url, "Radio")) {
          radio = false;
          musicNote("Radio didn't start. Check the link (it must be a direct stream URL).");
        }
      }
    } else if (cmd == 7) {
      std::string file;
      {
        std::lock_guard<std::mutex> lock(g_musicMutex);
        if (idx >= 0 && idx < static_cast<int>(g_songs.size()) && !radio) {
          file = g_songs[static_cast<size_t>(idx)].file;
          g_songs.erase(g_songs.begin() + idx);
        }
      }
      if (!file.empty()) {
        std::error_code ec;
        std::filesystem::remove(file, ec);
        savePlaylist();
        const bool wasPlaying = mp != nullptr;
        killMp();
        idx = -1;
        if (wasPlaying) step(1);
        musicNote("Removed.");
      }
    } else if (cmd == 8) {
      killMp();
      {
        std::lock_guard<std::mutex> lock(g_musicMutex);
        for (const auto &sg : g_songs) {
          std::error_code ec;
          std::filesystem::remove(sg.file, ec);
        }
        g_songs.clear();
        g_musicTitle.clear();
      }
      idx = -1;
      savePlaylist();
      musicNote("Playlist cleared.");
    } else if (cmd == 9) {
      if (!mp && songCount() == 1) step(1);
    }
    if (mp && !paused && isPl) { // song finished? go to the next one
      const jboolean playing = env->CallBooleanMethod(mp, isPl);
      clearEx();
      if (!playing) {
        bool have = false;
        Res rq;
        if (radio && resIdx >= 0) { // a streamed song ended: play the next search result
          std::lock_guard<std::mutex> lock(g_musicMutex);
          if (resIdx + 1 < static_cast<int>(g_results.size())) { rq = g_results[static_cast<size_t>(resIdx + 1)]; have = true; }
        }
        if (have) {
          ++resIdx;
          if (!playSource(rq.url, rq.title + (rq.artist.empty() ? "" : " - " + rq.artist))) killMp();
        } else if (radio) {
          killMp();
          musicNote("Stream ended.");
        } else {
          step(1);
        }
      }
    }
  }
  killMp();
  env->DeleteGlobalRef(mpc);
  if (attached) g_vm->DetachCurrentThread();
}


// ---- Voice assistant: record the mic, turn speech into text with free Groq Whisper, send it ----
void voiceWorker() {
  if (g_listening.exchange(true)) return;
  g_micStop = false;
  auto fail = [&](const std::string &msg) {
    g_listening = false;
    addDisplay(false, "[" + msg + "]");
    g_emotion = EmoSad;
    g_emotionUntil = nowSec() + 4.0;
    g_bubbleUntil = nowSec() + 8.0;
  };
  // Which provider turns speech into text? The one you chat with if it can, else any saved free key.
  std::string key;
  int sttProv = -1;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const int cur = g_settings.provider;
    std::vector<int> order;
    if (cur == 2 || cur == 3 || cur == 6) order.push_back(cur);
    for (int p : {2, 6, 3}) if (p != cur) order.push_back(p);
    for (int p : order) {
      const std::string k = trim(g_settings.keys[p]);
      if (!k.empty()) { key = k; sttProv = p; break; }
    }
  }
  if (sttProv < 0) {
    fail("Mic needs a free key: Groq, Mistral or Gemini. Turn on 'Show API key box' in AI Chat Settings and paste "
         "any one of them.");
    return;
  }
  bool attached = false;
  JNIEnv *env = attachEnv(attached);
  if (!env) {
    fail("Mic is not available");
    return;
  }
  env->PushLocalFrame(32);
  auto clearEx = [&]() {
    if (env->ExceptionCheck()) env->ExceptionClear();
  };
  std::vector<int16_t> pcm;
  bool recOk = false;
  std::string why = "Allow Microphone permission for LeviLauncher (phone Settings > Apps), then try again.";
  jclass ar = env->FindClass("android/media/AudioRecord");
  clearEx();
  if (ar) {
    jmethodID minSz = env->GetStaticMethodID(ar, "getMinBufferSize", "(III)I");
    jmethodID ctor = env->GetMethodID(ar, "<init>", "(IIIII)V");
    clearEx();
    if (minSz && ctor) {
      jint mb = env->CallStaticIntMethod(ar, minSz, 16000, 16, 2);
      clearEx();
      if (mb < 3200) mb = 3200;
      jobject rec = env->NewObject(ar, ctor, 1, 16000, 16, 2, mb * 4);
      clearEx();
      if (rec) {
        jmethodID getState = env->GetMethodID(ar, "getState", "()I");
        jmethodID start = env->GetMethodID(ar, "startRecording", "()V");
        jmethodID stop = env->GetMethodID(ar, "stop", "()V");
        jmethodID release = env->GetMethodID(ar, "release", "()V");
        jmethodID readM = env->GetMethodID(ar, "read", "([SII)I");
        clearEx();
        if (getState && start && stop && release && readM && env->CallIntMethod(rec, getState) == 1) {
          clearEx();
          env->CallVoidMethod(rec, start);
          clearEx();
          jshortArray arr = env->NewShortArray(1600);
          bool spoke = false;
          const double t0 = nowSec();
          double lastVoice = t0;
          recOk = true;
          while (!g_shuttingDown.load() && !g_micStop.load()) {
            const jint n = env->CallIntMethod(rec, readM, arr, 0, 1600);
            clearEx();
            if (n <= 0) {
              std::this_thread::sleep_for(std::chrono::milliseconds(20));
              if (nowSec() - t0 > 2.0 && pcm.empty()) break;
              continue;
            }
            std::vector<jshort> tmp(static_cast<size_t>(n));
            env->GetShortArrayRegion(arr, 0, n, tmp.data());
            double sum = 0;
            for (jshort x : tmp) sum += static_cast<double>(x) * x;
            const double rms = std::sqrt(sum / n);
            for (jshort x : tmp) pcm.push_back(x);
            const double now = nowSec();
            if (rms > 900.0) {
              spoke = true;
              lastVoice = now;
            }
            if (spoke && now - lastVoice > 1.3) break;
            if (!spoke && now - t0 > 7.0) break;
            if (now - t0 > 14.0) break;
          }
          env->CallVoidMethod(rec, stop);
          clearEx();
          if (!spoke) pcm.clear();
        }
        if (getState) {
          if (release) env->CallVoidMethod(rec, release);
          clearEx();
        }
      }
    }
  }
  env->PopLocalFrame(nullptr);
  if (attached) g_vm->DetachCurrentThread();
  g_listening = false;
  if (g_shuttingDown.load()) return;
  if (!recOk) {
    fail(why);
    return;
  }
  if (pcm.size() < 8000) {
    addDisplay(false, "[I didn't hear anything. Tap Mic and speak.]");
    return;
  }

  // WAV (16 kHz mono 16-bit)
  std::string wav;
  const uint32_t dataLen = static_cast<uint32_t>(pcm.size() * 2);
  auto put32 = [&](uint32_t x) { for (int i = 0; i < 4; ++i) wav.push_back(static_cast<char>((x >> (8 * i)) & 0xFF)); };
  auto put16 = [&](uint16_t x) { wav.push_back(static_cast<char>(x & 0xFF)); wav.push_back(static_cast<char>(x >> 8)); };
  wav += "RIFF"; put32(36 + dataLen); wav += "WAVEfmt "; put32(16); put16(1); put16(1);
  put32(16000); put32(32000); put16(2); put16(16); wav += "data"; put32(dataLen);
  for (int16_t x : pcm) put16(static_cast<uint16_t>(x));

  setStatus("Listening to what you said...");
  HttpResult res;
  std::string text;
  if (sttProv == 3) { // Gemini understands audio in the chat call
    const std::string b64 = base64Encode(wav);
    const std::string gbody =
        "{\"model\":\"" + std::string(kDefaultGeminiModel) + "\",\"messages\":[{\"role\":\"user\",\"content\":["
        "{\"type\":\"text\",\"text\":\"Transcribe this audio exactly as spoken. Reply with only the words, nothing else.\"},"
        "{\"type\":\"input_audio\",\"input_audio\":{\"data\":\"" + b64 + "\",\"format\":\"wav\"}}]}]}";
    res = httpPost("https://generativelanguage.googleapis.com/v1beta/openai/chat/completions",
                   {{"content-type", "application/json"}, {"Authorization", "Bearer " + key}}, gbody);
  } else {
    const std::string bd = "----LeviAiChatBoundary7f3a";
    std::string body;
    auto field = [&](const char *n, const char *val) {
      body += "--" + bd + "\r\nContent-Disposition: form-data; name=\"" + n + "\"\r\n\r\n" + val + "\r\n";
    };
    field("model", sttProv == 6 ? "voxtral-mini-latest" : "whisper-large-v3-turbo");
    if (sttProv == 2) { field("response_format", "json"); field("temperature", "0"); }
    body += "--" + bd + "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"voice.wav\"\r\n"
            "Content-Type: audio/wav\r\n\r\n";
    body += wav;
    body += "\r\n--" + bd + "--\r\n";
    res = httpPost(sttProv == 6 ? "https://api.mistral.ai/v1/audio/transcriptions"
                                : "https://api.groq.com/openai/v1/audio/transcriptions",
                   {{"content-type", "multipart/form-data; boundary=" + bd}, {"Authorization", "Bearer " + key}},
                   body);
  }
  setStatus("");
  if (g_shuttingDown.load()) return;
  if (!res.error.empty()) {
    fail("Mic error: " + res.error);
    return;
  }
  if (res.status == 401) {
    fail("Mic: that key was rejected. Check it in AI Chat Settings.");
    return;
  }
  if (res.status < 200 || res.status >= 300 || !extractJsonString(res.body, sttProv == 3 ? "content" : "text", text)) {
    fail("Mic: couldn't understand (error " + std::to_string(res.status) + ")");
    return;
  }
  text = trim(text);
  if (text.empty()) {
    addDisplay(false, "[I didn't catch that. Try again.]");
    return;
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_pendingMessage = text;
  }
  g_voiceTurn = true;
  startSend(false);
}


void clearChat() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_display.clear();
    g_convo.clear();
    g_status.clear();
  }
  refreshHud();
  pushChatSchema();
}

// ---------------------------------------------------------------------------
// On-screen typing: taps, keyboard and text go straight to the chat bar
// ---------------------------------------------------------------------------

void appendPending(const std::string &text) {
  std::string clean;
  for (unsigned char c : text)
    if (c >= 32 || c == '\t') clean.push_back(static_cast<char>(c));
  if (clean.empty()) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_pendingMessage.size() + clean.size() > 600) return;
  g_pendingMessage += clean;
}

void backspacePending() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_pendingMessage.empty()) return;
  size_t n = g_pendingMessage.size() - 1;
  while (n > 0 && (static_cast<unsigned char>(g_pendingMessage[n]) & 0xC0) == 0x80) --n;
  g_pendingMessage.erase(n);
}

void uiStartTyping() {
  g_typing = true;
  pl::input::showKeyboard();
}

void uiStopTyping() {
  if (g_typing.exchange(false)) pl::input::hideKeyboard();
}

void uiOpenBar() {
  g_screenOpen = false;
  g_barOpen = true;
  uiStartTyping();
}

void uiCloseBar() {
  g_barOpen = false;
  g_searchMode = false;
  uiStopTyping();
}

void musicSearch(const std::string &query);

void startMusicSearchBar() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_pendingMessage.clear();
  }
  g_searchMode = true;
  uiOpenBar();
}

void uiSend() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (trim(g_pendingMessage).empty()) return; // nothing to send: keep typing
  }
  if (g_searchMode.exchange(false)) {
    std::string q;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      q = trim(g_pendingMessage);
      g_pendingMessage.clear();
      g_workers.emplace_back([q]() { musicSearch(q); });
    }
    uiStopTyping();
    g_barOpen = false;
    return;
  }
  startSend(false);
  g_bubbleUntil = nowSec() + 30.0;
  uiStopTyping();
  g_barOpen = false;
}

struct TouchTrack {
  bool active = false;
  int pointer = -1;
  float sx = 0, sy = 0, ly = 0;
  bool moved = false;
  int target = 0; // 1 area drag, 2 close, 3 send, 4 input, 5 friend/chat pill, 6 history pill, 7 bar close, 8 block
};
TouchTrack g_touch;

bool onTouchInner(const pl::input::TouchEvent &e);

struct LookPtr { bool on = false; float x = 0, y = 0; bool joystick = false; };
LookPtr g_look[10];

// Watches touches that go to the game (not consumed by us) so the bee can sway with the camera.
bool onTouch(const pl::input::TouchEvent &e) {
  if (g_shuttingDown.load() || !g_enabled.load()) return false;
  const bool consumed = onTouchInner(e);
  if (consumed || e.pointerId < 0 || e.pointerId >= 10) return consumed;
  LookPtr &lp = g_look[e.pointerId];
  pl::modmenu::HudSurfaceSize sz = pl::modmenu::getHudSurfaceSize();
  const float W = sz.width < 200.0f ? 1280.0f : sz.width;
  const float H = sz.height < 200.0f ? 720.0f : sz.height;
  if (e.action == 0 || e.action == 5) {
    lp.on = true;
    lp.x = e.x;
    lp.y = e.y;
    lp.joystick = e.x < W * 0.4f && e.y > H * 0.35f;
    if (lp.joystick) g_walking = true;
  } else if (e.action == 2 && lp.on) {
    if (!lp.joystick) {
      g_lookAccX = g_lookAccX.load() + (e.x - lp.x);
      g_lookAccY = g_lookAccY.load() + (e.y - lp.y);
    }
    lp.x = e.x;
    lp.y = e.y;
  } else if (e.action == 1 || e.action == 6 || e.action == 3) {
    if (lp.on && lp.joystick) {
      bool any = false;
      lp.on = false;
      for (auto &o : g_look) any = any || (o.on && o.joystick);
      g_walking = any;
    }
    lp.on = false;
  }
  return false;
}

bool onTouchInner(const pl::input::TouchEvent &e) {
  if (g_shuttingDown.load() || !g_enabled.load()) return false;
  const int act = e.action;
  const bool isDown = act == 0 || act == 5;
  const bool isUp = act == 1 || act == 6;
  const bool isMove = act == 2;
  const bool isCancel = act == 3;

  if (g_touch.active) {
    if (e.pointerId != g_touch.pointer) return false;
    if (isMove) {
      if (std::fabs(e.y - g_touch.sy) > 14.0f || std::fabs(e.x - g_touch.sx) > 14.0f) g_touch.moved = true;
      if (g_touch.target == 1 && g_touch.moved) {
        g_scroll = g_scroll.load() + static_cast<int>(e.y - g_touch.ly);
        if (g_scroll.load() < 0) g_scroll = 0;
      }
      g_touch.ly = e.y;
      return true;
    }
    if (isCancel) {
      g_touch.active = false;
      return true;
    }
    if (isUp) {
      const int target = g_touch.target;
      const bool moved = g_touch.moved;
      g_touch.active = false;
      if (target == 50) { // game panel: taps and swipes
        pl::modmenu::HudSurfaceSize gsz = pl::modmenu::getHudSurfaceSize();
        gameTouch(g_touch.sx, g_touch.sy, e.x, e.y, gsz.width < 200.0f ? 1280.0f : gsz.width, gsz.height < 200.0f ? 720.0f : gsz.height);
        return true;
      }
      if (!moved) {
        switch (target) {
        case 51: g_gameOpen = !g_gameOpen; break;
        case 2: // close full screen
          g_screenOpen = false;
          uiStopTyping();
          break;
        case 3:
          uiSend();
          break;
        case 4:
          uiStartTyping();
          break;
        case 5:
          if (g_barOpen.load()) uiCloseBar();
          else uiOpenBar();
          break;
        case 9: { // poke her: she reacts
          const double now = nowSec();
          static const int kReact[] = {EmoHappy, EmoLove, EmoSurprised, EmoLaugh, EmoShy, EmoWink, EmoExcited, EmoSmug};
          if (now - g_lastTap.load() < 1.6) ++g_tapCount; else g_tapCount = 1;
          g_lastTap = now;
          g_tapT = now;
          const int pick = static_cast<int>(rnd01(now) * 8.0f) % 8;
          g_emotion = g_tapCount.load() >= 5 ? static_cast<int>(EmoAngry) : kReact[pick];
          g_emotionUntil = now + 2.2;
          break;
        }
        case 20: case 21: case 22:
          applySuggestion(target - 20);
          break;
        case 30:
        case 31: case 32: case 33: case 34: case 35: case 36: case 37: {
          std::lock_guard<std::mutex> lock(g_musicMutex);
          if (target == 30) {
            g_resultsOpen = false;
          } else if (target - 31 < static_cast<int>(g_results.size())) {
            g_playReq = g_results[static_cast<size_t>(target - 31)];
            g_musicCmds.push_back(100 + (target - 31)); // 100+i = play result i
          }
          break;
        }
        case 40: startMusicSearchBar(); break;
        case 41: musicCmd(3); break;
        case 42: musicCmd(1); break;
        case 43: musicCmd(2); break;
        case 44:
        case 45: {
          {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_settings.musicVol = std::clamp(g_settings.musicVol + (target == 45 ? 10 : -10), 0, 100);
          }
          saveSettings();
          musicCmd(5);
          break;
        }
        case 14: // Mic
          if (g_listening.load()) {
            g_micStop = true;
          } else if (!g_busy.load()) {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_workers.emplace_back(voiceWorker);
          }
          break;
        case 13: { // Look at screen: attach / remove
          bool live;
          {
            std::lock_guard<std::mutex> lock(g_mutex);
            live = g_settings.lookLive;
          }
          if (g_lookKeep.load() || hasAttachment()) {
            g_lookKeep = false;
            std::lock_guard<std::mutex> lock(g_mutex);
            g_attachB64.clear();
          } else if (live) {
            g_lookKeep = true;
            std::lock_guard<std::mutex> lock(g_mutex);
            g_workers.emplace_back([]() { captureScreenWorker(false); });
          } else {
            g_lookKeep = true;
            attachFromGallery();
          }
          break;
        }
        case 6:
          g_barOpen = false;
          uiStopTyping();
          g_scroll = 0;
          g_screenOpen = true;
          break;
        case 7:
          uiCloseBar();
          break;
        case 8: // tapped elsewhere on the big screen: just put the keyboard away
          uiStopTyping();
          break;
        case 60: // History: scroll to the oldest messages
          uiStopTyping();
          g_scroll = 100000;
          break;
        case 61: // Chat: back to the newest message
          uiStopTyping();
          g_scroll = 0;
          break;
        case 62: // Settings: these live in the Levi menu
          uiStopTyping();
          addDisplay(false, "Settings: open the Levi menu and pick 'AI Chat Gothic Settings'.");
          break;
        default:
          break;
        }
      }
      return true;
    }
    return true;
  }

  if (!isDown) return false;

  Settings s;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    s = g_settings;
  }
  pl::modmenu::HudSurfaceSize sz = pl::modmenu::getHudSurfaceSize();
  const float W = sz.width < 200.0f ? 1280.0f : sz.width;
  const float H = sz.height < 200.0f ? 720.0f : sz.height;

  int target = 0;
  if (g_gameOpen && gameLayout(W, H).panel.has(e.x, e.y)) {
    target = 50;
  } else if (g_screenOpen.load()) {
    const ScreenLayout L = screenLayout(W, H);
    if (!L.panel.has(e.x, e.y)) return false;
    if (L.close.has(e.x, e.y)) target = 2;
    else if (L.send.has(e.x, e.y)) target = 3;
    else if (L.input.has(e.x, e.y)) target = 4;
    else if (L.area.has(e.x, e.y)) target = 1;
    else if (s.theme == 5 && gothicTab(L, 0).has(e.x, e.y)) target = 60;
    else if (s.theme == 5 && gothicTab(L, 1).has(e.x, e.y)) target = 61;
    else if (s.theme == 5 && gothicTab(L, 2).has(e.x, e.y)) target = 62;
    else target = 8;
  } else {
    const CompactLayout L = compactLayout(s, W, H);
    if (g_barOpen.load() && L.barClose.has(e.x, e.y)) target = 7;
    else if (g_barOpen.load() && L.barSend.has(e.x, e.y)) target = 3;
    else if (g_barOpen.load() && L.bar.has(e.x, e.y)) target = 4;
    else if (g_barOpen.load() && [&]() {
      std::vector<std::string> learned;
      std::string pend;
      {
        std::lock_guard<std::mutex> lock(g_mutex);
        learned = g_learned;
        pend = g_pendingMessage;
      }
      const size_t n = suggestionsFor(pend, learned).size();
      for (size_t i = 0; i < n; ++i)
        if (L.chip[i].has(e.x, e.y)) { target = 20 + static_cast<int>(i); return true; }
      return false;
    }()) {}
    else if (s.companion && L.pillHist.has(e.x, e.y)) target = 6;
    else if (s.companion && L.pillGame.has(e.x, e.y)) target = 51;
    else if (s.companion && L.pillLook.has(e.x, e.y)) target = 13;
    else if (s.companion && L.pillMic.has(e.x, e.y)) target = 14;
    else if (s.companion && s.musicHud &&
             [&]() {
               for (int i = 0; i < 6; ++i) {
                 if (L.pillMus[i].has(e.x, e.y)) {
                   target = 40 + i;
                   return true;
                 }
               }
               return false;
             }()) {
    }
    else if ([&]() {
               bool open;
               size_t n;
               {
                 std::lock_guard<std::mutex> lock(g_musicMutex);
                 open = g_resultsOpen;
                 n = g_results.size();
               }
               if (!open) return false;
               for (size_t i = 0; i < 8 && i <= n; ++i) {
                 if (L.resRow[i].has(e.x, e.y)) {
                   target = 30 + static_cast<int>(i);
                   return true;
                 }
               }
               return false;
             }()) {
    }
    else if (s.companion && L.pillChat.has(e.x, e.y)) target = 5;
    else if (s.companion && g_fk.load() > 0.0f) {
      const float k = g_fk.load(), fx = g_fx.load(), fy = g_fy.load();
      if (std::fabs(e.x - fx) < 80.0f * k && e.y > fy - 120.0f * k && e.y < fy + 125.0f * k) target = 9;
    }
  }
  if (target == 0) return false;

  g_touch.active = true;
  g_touch.pointer = e.pointerId;
  g_touch.sx = e.x;
  g_touch.sy = e.y;
  g_touch.ly = e.y;
  g_touch.moved = false;
  g_touch.target = target;
  return true;
}

bool onText(const pl::input::TextInputEvent &e) {
  if (g_shuttingDown.load() || !g_typing.load() || !g_enabled.load()) return false;
  std::string text;
  bool send = false;
  for (char c : e.text) {
    if (c == '\n' || c == '\r') send = true;
    else text.push_back(c);
  }
  appendPending(text);
  if (!text.empty() && text.back() == ' ') autoCorrectLastWord();
  if (send) uiSend();
  return true;
}

bool onKey(const pl::input::KeyEvent &e) {
  if (g_shuttingDown.load() || !g_typing.load() || !g_enabled.load()) return false;
  if (e.keyCode == 67) { // backspace
    if (e.isKeyDown) backspacePending();
    return true;
  }
  if (e.keyCode == 66 || e.keyCode == 160) { // enter
    if (e.isKeyDown) uiSend();
    return true;
  }
  if (e.keyCode == 4) { // back: put the keyboard away
    if (e.isKeyDown) uiStopTyping();
    return true;
  }
  if (e.keyCode == 0 && e.unicodeChar >= 32) {
    if (e.isKeyDown) {
      std::string u;
      const unsigned int c = e.unicodeChar;
      if (c < 0x80) u.push_back(static_cast<char>(c));
      else if (c < 0x800) {
        u.push_back(static_cast<char>(0xC0 | (c >> 6)));
        u.push_back(static_cast<char>(0x80 | (c & 0x3F)));
      } else if (c < 0x10000) {
        u.push_back(static_cast<char>(0xE0 | (c >> 12)));
        u.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        u.push_back(static_cast<char>(0x80 | (c & 0x3F)));
      } else {
        u.push_back(static_cast<char>(0xF0 | (c >> 18)));
        u.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
        u.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        u.push_back(static_cast<char>(0x80 | (c & 0x3F)));
      }
      appendPending(u);
    }
    return true;
  }
  return false;
}

// ---------------------------------------------------------------------------
// Menu callbacks
// ---------------------------------------------------------------------------

void onToggle(std::string_view moduleId, bool enabled) {
  if (moduleId != kModuleId) return;
  g_enabled = enabled;
  if (!enabled) {
    g_barOpen = false;
    g_screenOpen = false;
    uiStopTyping();
  }
  refreshHud();
}

void onConfigChanged(std::string_view moduleId, std::string_view key,
                     std::string_view value) {
  if (moduleId != kModuleId && moduleId != kSettingsId && moduleId != kStyleId && moduleId != kMusicId) return;

  bool persist = true;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (key == "provider") g_settings.provider = std::clamp(toInt(value, 0), 0, 6);
    else if (key == "apiKey") g_settings.apiKey = std::string(value);
    else if (key.size() == 4 && key.rfind("key", 0) == 0 && key[3] >= '0' && key[3] <= '6') g_settings.keys[key[3] - '0'] = std::string(value);
    else if (key == "musicVol") g_settings.musicVol = std::clamp(toInt(value, 35), 0, 100);
    else if (key == "musicShuffle") g_settings.musicShuffle = toBool(value, false);
    else if (key == "musicHud") g_settings.musicHud = toBool(value, true);
    else if (key == "radioUrl") g_settings.radioUrl = std::string(value);
    else if (key == "jamendoId") g_settings.jamendoId = std::string(value);
    else if (key == "musicQuery") { g_settings.musicQuery = std::string(value); persist = false; }
    else if (key == "autoReact") g_settings.autoReact = toBool(value, false);
    else if (key == "reactEvery") g_settings.reactEvery = std::clamp(toInt(value, 40), 15, 180);
    else if (key == "opacity") g_settings.opacity = std::clamp(toInt(value, 70), 10, 100);
    else if (key == "model") g_settings.model = std::string(value);
    else if (key == "persona") {
      if (!trim(std::string(value)).empty()) g_settings.persona = std::string(value);
    } else if (key == "textSize") g_settings.textSize = std::clamp(toInt(value, 16), 10, 32);
    else if (key == "posX") g_settings.posX = std::clamp(toInt(value, 0), 0, 100);
    else if (key == "posY") g_settings.posY = std::clamp(toInt(value, 65), 0, 100);
    else if (key == "maxLines") g_settings.maxLines = std::clamp(toInt(value, 8), 3, 20);
    else if (key == "logPanel") g_settings.showHud = toBool(value, false);
    else if (key == "speak") g_settings.speak = toBool(value, false);
    else if (key == "companion") g_settings.companion = toBool(value, true);
    else if (key == "voicePitch") g_settings.voicePitch = std::clamp(toInt(value, 100), 50, 200);
    else if (key == "voiceRate") g_settings.voiceRate = std::clamp(toInt(value, 100), 50, 200);
    else if (key == "character") g_settings.character = std::clamp(toInt(value, 1), 0, 4);
    else if (key == "mode") g_settings.mode = std::clamp(toInt(value, 2), 0, 2);
    else if (key == "picKey") g_settings.picKey = toBool(value, true);
    else if (key == "closeMenu") g_settings.closeMenu = toBool(value, true);
    else if (key == "lookLive") g_settings.lookLive = toBool(value, false);
    else if (key == "name") g_settings.name = trim(std::string(value)).substr(0, 20);
    else if (key == "hairColor") g_settings.hairColor = std::clamp(toInt(value, 0), 0, 9);
    else if (key == "hairStyle") g_settings.hairStyle = std::clamp(toInt(value, 0), 0, 4);
    else if (key == "eyeColor") g_settings.eyeColor = std::clamp(toInt(value, 0), 0, 5);
    else if (key == "outfit") g_settings.outfit = std::clamp(toInt(value, 0), 0, 8);
    else if (key == "accessory") g_settings.accessory = std::clamp(toInt(value, 0), 0, 5);
    else if (key == "pet") g_settings.pet = std::clamp(toInt(value, 1), 0, 3);
    else if (key == "theme") g_settings.theme = std::clamp(toInt(value, 0), 0, 5);
    else if (key == "friendX") g_settings.friendX = std::clamp(toInt(value, 88), 0, 100);
    else if (key == "friendY") g_settings.friendY = std::clamp(toInt(value, 40), 0, 100);
    else if (key == "friendSize") g_settings.friendSize = std::clamp(toInt(value, 100), 50, 200);
    else if (key == "message") {
      g_pendingMessage = std::string(value);
      persist = false;
    } else {
      persist = false;
    }
  }

  if (key == "picKey" && anyPictureReady()) {
    std::lock_guard<std::mutex> wl(g_mutex);
    g_workers.emplace_back([]() {
      bool rb;
      {
        std::lock_guard<std::mutex> lock(g_mutex);
        rb = g_settings.picKey;
      }
      for (int i = 0; i < 6 && !g_shuttingDown.load(); ++i) loadPictureFile(i, rb);
    });
  }
  if (key == "musicAdd") addSongFromPhone();
  else if (key == "musicPlay") musicCmd(1);
  else if (key == "musicNext") musicCmd(2);
  else if (key == "musicPrev") musicCmd(3);
  else if (key == "musicStop") musicCmd(4);
  else if (key == "musicRemove") musicCmd(7);
  else if (key == "musicClear") musicCmd(8);
  else if (key == "musicRadio") musicCmd(6);
  else if (key == "musicSearch") {
    std::string q;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      q = trim(g_settings.musicQuery);
      if (!q.empty()) g_workers.emplace_back([q]() { musicSearch(q); });
    }
    if (q.empty()) musicNote("Type what to search first.");
  }
  else if (key == "musicVol") musicCmd(5);
  if (key == "presetWaifu") {
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_settings.character = 4;
    }
    saveSettings();
    addDisplay(false, "Waifu stickers on!");
  }
  if (key == "presetBlock") {
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_settings.character = 3;
      g_settings.hairColor = 9;
      g_settings.hairStyle = 4;
      g_settings.eyeColor = 1;
      g_settings.outfit = 8;
      g_settings.accessory = 2;
    }
    saveSettings();
    addDisplay(false, "Blocky look applied!");
  }
  if (key == "preset") {
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_settings.character = 1;
      g_settings.hairColor = 9;
      g_settings.hairStyle = 4;
      g_settings.eyeColor = 1;
      g_settings.outfit = 8;
      g_settings.accessory = 2;
      g_settings.pet = 0;
    }
    saveSettings();
    addDisplay(false, "Doll look applied!");
  }
  if (key.size() == 8 && key.substr(0, 7) == "pickPic") {
    const int slot = std::clamp(key[7] - '0', 0, 5);
    pl::input::openDocument("image/*", [slot](const pl::input::DocumentResult &r) {
      if (!r.success) {
        addDisplay(false, "Picture not picked.");
        return;
      }
      std::vector<unsigned char> bytes;
      {
        std::ifstream f(r.path, std::ios::binary); // file is deleted after this callback, read now
        if (f) bytes.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
      }
      if (bytes.empty() || bytes.size() > 16u * 1024u * 1024u) {
        addDisplay(false, "Couldn't read that picture. Use a PNG or JPG under 16 MB.");
        return;
      }
      const std::string dst = picFilePath(slot);
      if (!dst.empty()) {
        std::ofstream o(dst, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
      }
      std::lock_guard<std::mutex> wl(g_mutex);
      g_workers.emplace_back([bytes = std::move(bytes), slot]() {
        bool rb;
        {
          std::lock_guard<std::mutex> lock(g_mutex);
          rb = g_settings.picKey;
        }
        if (g_shuttingDown.load()) return;
        if (decodePicture(slot, bytes, rb)) {
          if (slot == 0) {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_settings.character = 2;
          }
          saveSettings();
          addDisplay(false, slot == 0 ? "Picture loaded! She looks like your picture now." : "Extra picture loaded!");
        } else {
          addDisplay(false, "Couldn't read that picture. Use a PNG or JPG (not WebP).");
        }
      });
    });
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
    g_settingsPath = (context.dataDir() / "settings_gothic.txt").string();
    loadSettings();
    loadGothicFrames();
    {
      std::lock_guard<std::mutex> wl(g_mutex);
      loadPlaylist();
      g_workers.emplace_back([]() { musicLoop(); });
      g_workers.emplace_back([]() { loadWaifu(); });
      g_workers.emplace_back([]() {
        bool rb;
        {
          std::lock_guard<std::mutex> lock(g_mutex);
          rb = g_settings.picKey;
        }
        for (int i = 0; i < 6 && !g_shuttingDown.load(); ++i) loadPictureFile(i, rb);
      });
    }

    Settings s;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      s = g_settings;
    }

    using pl::modmenu::ConfigType;

    // Screen 1: chat only. Nothing sensitive is shown here, so it is safe to record.
    const bool chatOk =
        pl::modmenu::ModuleBuilder(kModuleId, "AI Chat Gothic")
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
        pl::modmenu::ModuleBuilder(kSettingsId, "AI Chat Gothic Settings")
            .description("FREE keys: Groq console.groq.com/keys | Gemini aistudio.google.com/app/apikey | "
                         "Mistral console.mistral.ai/api-keys | Cerebras cloud.cerebras.ai | "
                         "PAID: Claude console.anthropic.com/settings/keys | ChatGPT platform.openai.com/api-keys. "
                         "Provider, API key and look of the chat. "
                         "The switch on this card does nothing.")
            .defaultEnabled(false)
            .hideInHudEditor(true)
            .config("provider", "Pick your AI (FREE ones are marked)", ConfigType::Radio,
                    std::to_string(s.provider),
                    "Claude,ChatGPT,Groq (free),Gemini (free),OpenRouter (free),Cerebras (free),Mistral (free)")
            .config("editKey", "Show key boxes (to paste your key)", ConfigType::Toggle, "false")
            .config("key0", "Key: Claude", ConfigType::Text, s.keys[0], "", "", "editKey")
            .config("key1", "Key: ChatGPT", ConfigType::Text, s.keys[1], "", "", "editKey")
            .config("key2", "Key: Groq (also used by Mic)", ConfigType::Text, s.keys[2], "", "", "editKey")
            .config("key3", "Key: Gemini (also used by Mic)", ConfigType::Text, s.keys[3], "", "", "editKey")
            .config("key4", "Key: OpenRouter", ConfigType::Text, s.keys[4], "", "", "editKey")
            .config("key5", "Key: Cerebras", ConfigType::Text, s.keys[5], "", "", "editKey")
            .config("key6", "Key: Mistral (also used by Mic)", ConfigType::Text, s.keys[6], "", "", "editKey")
            .config("model", "Model (leave empty = easy default)", ConfigType::Text, s.model)
            .config("persona", "How the AI talks", ConfigType::Text, s.persona)
            .config("logPanel", "Also show the old chat log", ConfigType::Toggle,
                    s.showHud ? "true" : "false")
            .config("speak", "Voice: read replies out loud", ConfigType::Toggle,
                    s.speak ? "true" : "false")
            .config("closeMenu", "Close menu after Send", ConfigType::Toggle,
                    s.closeMenu ? "true" : "false")
            .config("lookLive", "Look button: capture game screen (experimental)", ConfigType::Toggle,
                    s.lookLive ? "true" : "false")
            .config("autoReact", "Friend reacts to my gameplay by herself (watches screen)", ConfigType::Toggle,
                    s.autoReact ? "true" : "false")
            .config("reactEvery", "How often she looks (seconds)", ConfigType::SliderInt,
                    std::to_string(s.reactEvery), "15", "180")
            .config("companion", "Show friend on screen", ConfigType::Toggle,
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
    if (chatOk) pushChatSchema();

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
    makeBtn("ai_chat_gothic.btn_open", "AI Chat Gothic: open typing bar", "Chat", []() {
      if (g_barOpen.load()) uiCloseBar();
      else uiOpenBar();
    });

    // Taps on her, the keyboard and typed text all land on the on-screen chat bar.
    pl::input::registerTouchCallback(onTouch);
    pl::input::registerKeyCallback(onKey);
    pl::input::registerTextInputCallback(onText);

    // Auto-react: she glances at the game every now and then and reacts by herself.
    g_workers.emplace_back([]() {
      double next = nowSec() + 25.0;
      while (!g_shuttingDown.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        Settings cs;
        {
          std::lock_guard<std::mutex> lock(g_mutex);
          cs = g_settings;
        }
        const double now = nowSec();
        if (!cs.autoReact || !g_enabled.load()) { next = now + 15.0; continue; }
        if (now < next || now < g_reactBackoff) continue;
        next = now + static_cast<double>(cs.reactEvery);
        if (trim(cs.keys[std::clamp(cs.provider, 0, 6)]).empty() || cs.provider == 2 || cs.provider == 5) continue;
        if (g_screenOpen.load() || g_barOpen.load() || g_listening.load() || g_looking.load() || g_lookKeep.load()) continue;
        if (g_busy.exchange(true)) continue;
        try {
          captureScreenWorker(true);
          askAi("[auto] This is my current game screen. React as my friend.", true);
        } catch (...) {
        }
        g_busy = false;
      }
    });

    // Animation ticker for the ghost.
    g_ticker = std::thread([]() {
      while (!g_shuttingDown.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        if (g_enabled.load() && !g_shuttingDown.load()) {
          bool anim;
          {
            std::lock_guard<std::mutex> lock(g_mutex);
            anim = g_settings.companion;
          }
          if (anim || g_screenOpen.load() || g_barOpen.load()) refreshHud();
        }
      }
    });

    // Screen 3: make your friend look the way you like.
    const bool styleOk =
        pl::modmenu::ModuleBuilder(kStyleId, "AI Chat Gothic Style")
            .description("Pick your friend's look, pet and the chat colours. "
                         "The switch on this card does nothing.")
            .defaultEnabled(false)
            .hideInHudEditor(true)
            .config("character", "Her look", ConfigType::Radio,
                    std::to_string(s.character), "Ghost,Chibi girl,My picture,Blocky (game style),Waifu stickers (cute)")
            .config("preset", "Apply doll look (pastel maid, cat ears)", ConfigType::Button, "true")
            .config("presetWaifu", "Use waifu stickers (big, cute, 16 faces)", ConfigType::Button, "true")
            .config("presetBlock", "Apply blocky game look (pastel maid)", ConfigType::Button, "true")
            .config("pickPic0", "Picture: normal (gallery)", ConfigType::Button, "true")
            .config("pickPic1", "Picture: happy", ConfigType::Button, "true")
            .config("pickPic2", "Picture: sad", ConfigType::Button, "true")
            .config("pickPic3", "Picture: angry", ConfigType::Button, "true")
            .config("pickPic4", "Picture: crying / scared", ConfigType::Button, "true")
            .config("pickPic5", "Picture: pout / shy / thinking", ConfigType::Button, "true")
            .config("picKey", "Remove picture background", ConfigType::Toggle,
                    s.picKey ? "true" : "false")
            .config("mode", "How she moves", ConfigType::Radio, std::to_string(s.mode),
                    "Stay in place,Fly like a bee,Walk with me")
            .config("name", "Name (blank = default)", ConfigType::Text, s.name)
            .config("hairStyle", "Hair style", ConfigType::Radio,
                    std::to_string(s.hairStyle),
                    "Twin buns,Twin tails,Long,Side ponytail,Wavy bob")
            .config("hairColor", "Hair colour", ConfigType::Radio,
                    std::to_string(s.hairColor),
                    "Pink,Lavender,Mint,Sky,Brown,Black,Blonde,Red,Silver,Pastel")
            .config("eyeColor", "Eye colour", ConfigType::Radio,
                    std::to_string(s.eyeColor), "Violet,Blue,Green,Pink,Brown,Gold")
            .config("outfit", "Outfit colour", ConfigType::Radio,
                    std::to_string(s.outfit),
                    "Lavender,Pink,Mint,Sky,Red,Black,Yellow,White")
            .config("accessory", "Accessory", ConfigType::Radio,
                    std::to_string(s.accessory),
                    "Bow,Flower,Cat ears,Star clip,Straw hat,None")
            .config("pet", "Pet", ConfigType::Radio, std::to_string(s.pet),
                    "None,Chick,Bunny,Kitty")
            .config("friendX", "Move her left / right (%)", ConfigType::SliderInt,
                    std::to_string(s.friendX), "0", "100")
            .config("friendY", "Move her up / down (%)", ConfigType::SliderInt,
                    std::to_string(s.friendY), "0", "100")
            .config("friendSize", "Her size (%)", ConfigType::SliderInt,
                    std::to_string(s.friendSize), "50", "200")
            .config("opacity", "Chat box see-through (lower = clearer)", ConfigType::SliderInt,
                    std::to_string(s.opacity), "10", "100")
            .config("theme", "Colour (Gothic = dark)", ConfigType::Radio,
                    std::to_string(s.theme),
                    "Pastel pink,Lavender,Mint,Sky,Midnight,Gothic")
            .onConfigChanged(onConfigChanged)
            .registerModule();
    const bool musicOk =
        pl::modmenu::ModuleBuilder(kMusicId, "Music Player")
            .description("Play your own songs while you play. Volume is separate from the game. "
                         "The switch on this card does nothing.")
            .defaultEnabled(false)
            .hideInHudEditor(true)
            .config("musicAdd", "Add a song from my phone (tap again for more)", ConfigType::Button, "true")
            .config("musicQuery", "Search free music online (type a song/artist)", ConfigType::Text, s.musicQuery)
            .config("musicSearch", "Search now (results show on the left of the screen)", ConfigType::Button, "true")
            .config("jamendoId", "Jamendo client id (optional, free, adds more songs)", ConfigType::Text, s.jamendoId, "", "", "")
            .config("musicPlay", "Play / Pause", ConfigType::Button, "true")
            .config("musicPrev", "Previous song", ConfigType::Button, "true")
            .config("musicNext", "Next song", ConfigType::Button, "true")
            .config("musicStop", "Stop", ConfigType::Button, "true")
            .config("musicVol", "Music volume (separate from game volume)", ConfigType::SliderInt,
                    std::to_string(s.musicVol), "0", "100")
            .config("musicShuffle", "Shuffle", ConfigType::Toggle, s.musicShuffle ? "true" : "false")
            .config("musicHud", "Show music buttons next to my friend", ConfigType::Toggle, s.musicHud ? "true" : "false")
            .config("radioUrl", "Internet radio link (optional, direct stream URL)", ConfigType::Text, s.radioUrl)
            .config("musicRadio", "Play radio", ConfigType::Button, "true")
            .config("musicRemove", "Remove the current song", ConfigType::Button, "true")
            .config("musicClear", "Delete all songs", ConfigType::Button, "true")
            .onConfigChanged(onConfigChanged)
            .registerModule();
    const bool ok = chatOk && settingsOk && styleOk && musicOk;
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
    uiStopTyping();
    pl::modmenu::unregisterButton("ai_chat_gothic.btn_open");
    std::vector<std::thread> workers;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      workers.swap(g_workers);
    }
    for (auto &t : workers)
      if (t.joinable()) t.join();
    shutdownTts();
    g_swapHook.reset();
    pl::modmenu::submitDrawCommands(kModuleId, {});
    pl::modmenu::unregisterModule(kModuleId);
    pl::modmenu::unregisterModule(kSettingsId);
    pl::modmenu::unregisterModule(kStyleId);
    pl::modmenu::unregisterModule(kMusicId);
    return true;
  }
};

AiChatMod g_mod;

} // namespace

#ifdef LEVI_SUITE
bool suite_aichat_load(pl::mod::ModContext &c) { return g_mod.load(c); }
bool suite_aichat_enable(pl::mod::ModContext &c) { return g_mod.enable(c); }
bool suite_aichat_disable(pl::mod::ModContext &c) { return g_mod.disable(c); }
bool suite_aichat_unload(pl::mod::ModContext &c) { return g_mod.unload(c); }
#else
PL_REGISTER_MOD(AiChatMod, g_mod)
#endif
