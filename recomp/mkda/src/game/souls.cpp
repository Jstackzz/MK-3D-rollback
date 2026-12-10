// The screaming souls of Shang Tsung's two palace arenas (Palace Grounds, arena 12, and Shang Tsung's Palace, arena
// 13) at half their volume, for everyone, in every mode. Their wail is one sound, the same bytes in both arenas' banks:
// sndsxbox\bg_outsideshangpalace.msx stream 3 and bg_shang_palace.msx stream 1 (Xbox ADPCM, 16 kHz, mono, 2.0 s, 287
// blocks; the banks' .mbx play it with a random pitch of -1 to +2 or -1 to 0 semitones). The banks' other sounds
// (Palace Grounds' two low rumbles) stay as they are.
//
// When the game opens one of the two banks, it gets a copy instead (ExeDir()\sounds\<bank>.msx, made from the game's
// own file and written only when it differs): the wail decoded as the game plays it, every sample halved (-6 dB) and
// encoded again in the same blocks, so the bank keeps its size and table. A bank whose wail is not those bytes (another
// copy of the game) is left as it is. Nothing in the simulation changes: only the sound mixer reads a sound's bytes, as
// with the jukebox's music (mk3d/jukebox.h), so the games of a match stay in sync whatever each one plays.
#include <process.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

#include "app/app.h"
#include "core/log.h"
#include "mk3d/openhook.h"

namespace mkda {
namespace {

namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

constexpr uint32_t kWailBytes = 0x47B8;  // 287 blocks of 36 bytes (one channel)
constexpr uint32_t kWailHash = 0x6F4BA746;  // FNV-1a of those bytes
constexpr uint32_t kWailRate = 16000;

struct Bank {
    const char* suffix;  // the normalised Xbox path's end
    const char* file;    // the copy's name
    uint32_t stream;     // the wail's id in the bank
};
constexpr Bank kBanks[] = {
    {"\\SNDSXBOX\\BG_OUTSIDESHANGPALACE.MSX", "bg_outsideshangpalace.msx", 3},  // Palace Grounds
    {"\\SNDSXBOX\\BG_SHANG_PALACE.MSX", "bg_shang_palace.msx", 1},              // Shang Tsung's Palace
};

constexpr int kIndex[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
constexpr int kStep[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,    31,
    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,   130,   143,
    157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,   544,   598,   658,
    724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,
    3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

uint32_t R32(const Bytes& d, size_t at) {
    uint32_t v = 0;
    std::memcpy(&v, d.data() + at, 4);
    return v;
}

int Delta(int step, int n) {
    int d = step >> 3;
    if (n & 1) d += step >> 2;
    if (n & 2) d += step >> 1;
    if (n & 4) d += step;
    return n & 8 ? -d : d;
}

// one channel of Xbox ADPCM blocks (36 bytes: the first sample, the step index, then 64 nibbles) to 64 samples a
// block, as the runtime's decoder plays them (tools/py/msxbank.py decode)
std::vector<int> Decode(const uint8_t* data, uint32_t blocks) {
    std::vector<int> out(size_t(blocks) * 64);
    for (uint32_t b = 0; b < blocks; b++) {
        const uint8_t* at = data + b * 36;
        int pred = int16_t(at[0] | at[1] << 8), idx = std::min<int>(at[2], 88);
        out[b * 64] = pred;
        for (int s = 0; s < 63; s++) {
            const int n = (at[4 + s / 2] >> ((s & 1) * 4)) & 15;
            pred = std::clamp(pred + Delta(kStep[idx], n), -32768, 32767);
            idx = std::clamp(idx + kIndex[n], 0, 88);
            out[b * 64 + 1 + s] = pred;
        }
    }
    return out;
}

// the samples back to the same blocks (tools/py/msxbank.py encode: each block's 64th nibble heads for the next one's
// first sample)
void Encode(const std::vector<int>& samples, uint8_t* data, uint32_t blocks) {
    int idx = 0;
    for (uint32_t b = 0; b < blocks; b++) {
        uint8_t* at = data + b * 36;
        int pred = samples[b * 64];
        at[0] = uint8_t(pred & 0xFF);
        at[1] = uint8_t((pred >> 8) & 0xFF);
        at[2] = uint8_t(idx);
        at[3] = 0;
        std::memset(at + 4, 0, 32);
        for (int s = 0; s < 64; s++) {
            const size_t next = size_t(b) * 64 + 1 + s;
            const int want = next < samples.size() ? samples[next] : pred;
            const int step = kStep[idx];
            int diff = want - pred, n = 0;
            if (diff < 0) n = 8, diff = -diff;
            if (diff >= step) n |= 4, diff -= step;
            if (diff >= step >> 1) n |= 2, diff -= step >> 1;
            if (diff >= step >> 2) n |= 1;
            pred = std::clamp(pred + Delta(step, n), -32768, 32767);
            idx = std::clamp(idx + kIndex[n], 0, 88);
            at[4 + s / 2] |= uint8_t(n << ((s & 1) * 4));
        }
    }
}

// the bank with its wail at half volume; false when the bank is not the one this was made for
bool Quieter(Bytes& d, uint32_t stream) {
    if (d.size() < 0x18 || R32(d, 0) != 1) return false;  // version 1 (tools/py/msxbank.py read_table)
    const uint32_t count = R32(d, 4);
    for (uint32_t i = 0; i < count && 0x18 + 12 * (i + 1) <= d.size(); i++) {
        const size_t e = 0x18 + 12 * i;
        if ((R32(d, e) & 0xFFFF) != stream) continue;
        const uint32_t off = R32(d, e + 4), size = R32(d, e + 8);
        if (size != kWailBytes + 0x30 || size_t(off) + size > d.size()) return false;
        // a RIFF WAVE of Xbox ADPCM (0x69), one channel, 16 kHz, then its data
        if (std::memcmp(d.data() + off, "RIFF", 4) != 0 || (R32(d, off + 20) & 0xFFFF) != 0x69 ||
            (R32(d, off + 20) >> 16) != 1 || R32(d, off + 24) != kWailRate)
            return false;
        uint8_t* data = d.data() + off + 0x30;
        uint32_t h = 2166136261u;
        for (uint32_t k = 0; k < kWailBytes; k++) h = (h ^ data[k]) * 16777619u;
        if (h != kWailHash) return false;
        const uint32_t blocks = kWailBytes / 36;
        std::vector<int> s = Decode(data, blocks);
        for (int& v : s) v /= 2;  // -6 dB
        Encode(s, data, blocks);
        return true;
    }
    return false;
}

// the file in ExeDir()\sounds, written only when it differs (two games on one PC make the same bytes)
bool Keep(const fs::path& dir, const std::string& name, const Bytes& data, fs::path& out) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    out = dir / name;
    auto same = [&] {
        std::ifstream f(out, std::ios::binary);
        if (!f) return false;
        const Bytes old((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        return old == data;
    };
    if (same()) return true;
    const fs::path tmp = dir / (name + "." + std::to_string(_getpid()) + ".tmp");
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()))) return false;
    }
    fs::rename(tmp, out, ec);
    if (!ec) return true;
    fs::remove(tmp, ec);
    return same();  // another game wrote it a moment before
}

std::mutex g_lock;
std::string g_made[std::size(kBanks)];  // the copy each bank opens instead, once made
bool g_tried[std::size(kBanks)] = {};

bool OpenHook(const std::string& xbox, std::string& host) {
    for (size_t b = 0; b < std::size(kBanks); b++) {
        const std::string suffix = kBanks[b].suffix;
        if (xbox.size() < suffix.size() || xbox.compare(xbox.size() - suffix.size(), suffix.size(), suffix) != 0)
            continue;
        std::lock_guard<std::mutex> lock(g_lock);
        if (!g_tried[b]) {
            g_tried[b] = true;
            Bytes d;
            if (std::ifstream f{fs::path(host), std::ios::binary}; !host.empty() && f)
                d.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
            fs::path out;
            if (d.empty()) LOGR("souls: %s not read, its souls as they are", kBanks[b].file);
            else if (!Quieter(d, kBanks[b].stream))
                LOGR("souls: %s is not the bank this knows, its souls as they are", kBanks[b].file);
            else if (!Keep(app::ExeDir() / "sounds", kBanks[b].file, d, out))
                LOGR("souls: %s could not be written, its souls as they are", out.string().c_str());
            else {
                g_made[b] = out.string();
                LOGR("souls: %s with the screaming souls at half volume", kBanks[b].file);
            }
        }
        if (g_made[b].empty()) return false;
        host = g_made[b];
        return true;
    }
    return false;
}

// MKDA_TEST_SOULS_KEEP=1 (tests): the banks as the game has them, to measure against
const bool g_installed = [] {
    if (std::getenv("MKDA_TEST_SOULS_KEEP")) return false;
    mk3d::AddOpenHook(OpenHook);
    return true;
}();

}  // namespace
}  // namespace mkda
