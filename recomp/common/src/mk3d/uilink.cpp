// The game's end of the online menu's contract with the launcher (uilink.h).
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "mk3d/uilink.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>

#include "core/log.h"

namespace mk3d::uilink {

const Json& Json::operator[](const char* key) const {
    static const Json none;
    if (kind != kObject) return none;
    auto it = o.find(key);
    return it == o.end() ? none : it->second;
}
std::string Json::Str() const { return kind == kString ? s : std::string(); }
int64_t Json::Int() const { return kind == kNumber ? int64_t(std::llround(n)) : 0; }
bool Json::Bool() const { return kind == kBool ? b : kind == kNumber ? n != 0 : false; }

namespace {

// a small JSON reader: objects, arrays, strings (with their escapes, as UTF-8), numbers, true, false, null

class Reader {
 public:
  explicit Reader(const std::string& text) : p_(text.data()), end_(text.data() + text.size()) {}

  bool Parse(Json& out) {
    if (!Value(out, 0)) return false;
    Space();
    return p_ == end_;
  }

 private:
  const char* p_;
  const char* end_;

  void Space() {
    while (p_ < end_ && (*p_ == ' ' || *p_ == '\t' || *p_ == '\r' || *p_ == '\n')) p_++;
  }
  bool Literal(const char* word) {
    const size_t n = std::strlen(word);
    if (size_t(end_ - p_) < n || std::memcmp(p_, word, n) != 0) return false;
    p_ += n;
    return true;
  }
  static void Utf8(uint32_t c, std::string& out) {
    if (c < 0x80) {
      out += char(c);
    } else if (c < 0x800) {
      out += char(0xC0 | (c >> 6));
      out += char(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
      out += char(0xE0 | (c >> 12));
      out += char(0x80 | ((c >> 6) & 0x3F));
      out += char(0x80 | (c & 0x3F));
    } else {
      out += char(0xF0 | (c >> 18));
      out += char(0x80 | ((c >> 12) & 0x3F));
      out += char(0x80 | ((c >> 6) & 0x3F));
      out += char(0x80 | (c & 0x3F));
    }
  }
  bool Hex4(uint32_t& v) {
    if (end_ - p_ < 4) return false;
    v = 0;
    for (int i = 0; i < 4; i++) {
      const char c = *p_++;
      v <<= 4;
      if (c >= '0' && c <= '9')
        v |= uint32_t(c - '0');
      else if (c >= 'a' && c <= 'f')
        v |= uint32_t(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F')
        v |= uint32_t(c - 'A' + 10);
      else
        return false;
    }
    return true;
  }
  bool String(std::string& out) {
    if (p_ >= end_ || *p_ != '"') return false;
    p_++;
    while (p_ < end_ && *p_ != '"') {
      char c = *p_++;
      if (c != '\\') {
        out += c;
        continue;
      }
      if (p_ >= end_) return false;
      c = *p_++;
      switch (c) {
        case '"': out += '"'; break;
        case '\\': out += '\\'; break;
        case '/': out += '/'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'u': {
          uint32_t v = 0;
          if (!Hex4(v)) return false;
          if (v >= 0xD800 && v < 0xDC00 && end_ - p_ >= 6 && p_[0] == '\\' && p_[1] == 'u') {
            p_ += 2;
            uint32_t lo = 0;
            if (!Hex4(lo)) return false;
            v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00);
          }
          Utf8(v, out);
          break;
        }
        default: return false;
      }
    }
    if (p_ >= end_) return false;
    p_++;
    return true;
  }
  bool Value(Json& v, int depth) {
    if (depth > 32) return false;
    Space();
    if (p_ >= end_) return false;
    const char c = *p_;
    if (c == '{') {
      p_++;
      v.kind = Json::kObject;
      Space();
      if (p_ < end_ && *p_ == '}') {
        p_++;
        return true;
      }
      for (;;) {
        Space();
        std::string key;
        if (!String(key)) return false;
        Space();
        if (p_ >= end_ || *p_++ != ':') return false;
        if (!Value(v.o[key], depth + 1)) return false;
        Space();
        if (p_ < end_ && *p_ == ',') {
          p_++;
          continue;
        }
        if (p_ < end_ && *p_ == '}') {
          p_++;
          return true;
        }
        return false;
      }
    }
    if (c == '[') {
      p_++;
      v.kind = Json::kArray;
      Space();
      if (p_ < end_ && *p_ == ']') {
        p_++;
        return true;
      }
      for (;;) {
        v.a.emplace_back();
        if (!Value(v.a.back(), depth + 1)) return false;
        Space();
        if (p_ < end_ && *p_ == ',') {
          p_++;
          continue;
        }
        if (p_ < end_ && *p_ == ']') {
          p_++;
          return true;
        }
        return false;
      }
    }
    if (c == '"') {
      v.kind = Json::kString;
      return String(v.s);
    }
    if (Literal("true")) {
      v.kind = Json::kBool;
      v.b = true;
      return true;
    }
    if (Literal("false")) {
      v.kind = Json::kBool;
      return true;
    }
    if (Literal("null")) return true;
    char* stop = nullptr;
    const std::string num(p_, size_t(std::min<ptrdiff_t>(end_ - p_, 40)));
    v.n = std::strtod(num.c_str(), &stop);
    if (stop == num.c_str()) return false;
    v.kind = Json::kNumber;
    p_ += stop - num.c_str();
    return true;
  }
};

std::wstring g_ui, g_ask;
bool g_on = false;
std::mutex g_lock;  // the reading, the asks
std::shared_ptr<const Json> g_now = std::make_shared<Json>();
bool g_seen = false, g_fresh = false;
std::string g_last_text;
int64_t g_last_t = -1;
std::chrono::steady_clock::time_point g_t_moved, g_last_read;
bool g_bad_logged = false;
std::deque<std::string> g_queue;  // asks not written yet
int g_count = 0;                  // asks written

std::wstring EnvW(const wchar_t* name) {
    wchar_t buf[4096];
    const DWORD n = GetEnvironmentVariableW(name, buf, DWORD(std::size(buf)));
    return n > 0 && n < std::size(buf) ? std::wstring(buf, n) : std::wstring();
}

bool ReadAll(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    out.clear();
    char buf[16384];
    DWORD got = 0;
    bool ok = true;
    while (out.size() < (4u << 20)) {
        if (!ReadFile(h, buf, sizeof buf, &got, nullptr)) {
            ok = false;
            break;
        }
        if (!got) break;
        out.append(buf, got);
    }
    CloseHandle(h);
    if (out.size() >= 3 && uint8_t(out[0]) == 0xEF && uint8_t(out[1]) == 0xBB && uint8_t(out[2]) == 0xBF) out.erase(0, 3);
    return ok;
}

void ReadUi() {
    std::string text;
    if (ReadAll(g_ui, text) && !text.empty() && text != g_last_text) {
        auto j = std::make_shared<Json>();
        if (Reader(text).Parse(*j) && j->kind == Json::kObject) {
            g_last_text = text;
            g_bad_logged = false;
            const int64_t t = (*j)["t"].Int();
            if (t != g_last_t) {
                g_last_t = t;
                g_t_moved = std::chrono::steady_clock::now();
            }
            std::lock_guard<std::mutex> lock(g_lock);
            const std::string was = (*g_now)["account"]["state"].Str() + ", search " + (*g_now)["queue"]["state"].Str();
            const std::string now = (*j)["account"]["state"].Str() + ", search " + (*j)["queue"]["state"].Str();
            if (!g_seen || was != now) LOGR("uilink: ui.json: account %s", now.c_str());
            g_seen = true;
            g_now = std::move(j);
        } else if (!g_bad_logged) {
            g_bad_logged = true;  // half written, or not JSON: the last good reading stands
            LOGR("uilink: ui.json could not be read as JSON (%zu bytes): the last reading stands", text.size());
        }
    }
    const bool fresh = g_last_t >= 0 && std::chrono::steady_clock::now() - g_t_moved < std::chrono::seconds(5);
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_fresh != fresh) LOGR("uilink: the launcher %s", fresh ? "answers" : "does not answer (no new t for 5 s)");
    g_fresh = fresh;
}

// the next ask once the launcher took the last one (ask.txt is gone: renamed to ask.txt.taken); g_lock held
void WriteAsk() {
    if (g_queue.empty() || GetFileAttributesW(g_ask.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    const std::string line = "ask n=" + std::to_string(g_count + 1) + " " + g_queue.front();
    const std::wstring tmp = g_ask + L".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) return;
    const std::string text = line + "\n";
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
    bool moved = false;
    for (int i = 0; i < 20 && !moved; i++) {
        moved = MoveFileExW(tmp.c_str(), g_ask.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
        if (!moved) Sleep(5);
    }
    if (!moved) return;
    g_count++;
    g_queue.pop_front();
    // a chat line is the player's own words: its verb alone in the log
    const size_t chat = line.find(" lobby_chat ");
    LOGR("uilink: %s", chat == std::string::npos ? line.c_str() : line.substr(0, chat + 11).c_str());
}

const bool g_init = [] {
    const char* net = std::getenv("MK3D_NET");
    const char* menus = std::getenv("MK3D_MENUS");
    if (!net || std::strcmp(net, "1") != 0 || !menus || std::strcmp(menus, "1") != 0) return false;
    const std::wstring dir = EnvW(L"MK3D_SESSION_DIR");
    if (dir.empty()) return false;
    g_ui = dir + L"/ui.json";
    g_ask = dir + L"/ask.txt";
    g_on = true;
    return true;
}();

}  // namespace

bool On() { return g_on; }

void Poll(bool often) {
    if (!g_on) return;
    const auto now = std::chrono::steady_clock::now();
    if (now - g_last_read >= std::chrono::milliseconds(often ? 100 : 1000)) {
        g_last_read = now;
        ReadUi();
    }
    std::lock_guard<std::mutex> lock(g_lock);
    WriteAsk();
}

Reading Now() {
    std::lock_guard<std::mutex> lock(g_lock);
    return {g_now, g_seen, g_fresh};
}

std::string Encode(const std::string& text) {
    std::string out;
    char hex[4];
    for (unsigned char c : text) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-') {
            out += char(c);
        } else {
            std::snprintf(hex, sizeof hex, "%%%02X", c);
            out += hex;
        }
    }
    return out;
}

void Ask(const std::string& verb, const std::vector<std::pair<std::string, std::string>>& keys) {
    if (!g_on) return;
    std::string line = verb;
    for (const auto& [k, v] : keys) line += " " + k + "=" + Encode(v);
    std::lock_guard<std::mutex> lock(g_lock);
    // a queue that does not grow without end while the launcher does not take them: the oldest go
    if (g_queue.size() >= 32) g_queue.pop_front();
    g_queue.push_back(line);
    // a chat line is the player's own words: not in the log
    LOGI("uilink: ask queued: %s", verb == "lobby_chat" ? "lobby_chat" : line.c_str());
    WriteAsk();
}

bool Settled() {
    std::lock_guard<std::mutex> lock(g_lock);
    return g_queue.empty() && GetFileAttributesW(g_ask.c_str()) == INVALID_FILE_ATTRIBUTES;
}

int AsksSent() {
    std::lock_guard<std::mutex> lock(g_lock);
    return g_count;
}

}  // namespace mk3d::uilink
