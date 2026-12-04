// Scorpion's GET OVER HERE! for an opponent found (spear.h).
#include "mk3d/spear.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "mk3d/volume.h"
#include "xdk/hle.h"

namespace mk3d::spear {
namespace {

constexpr const char* kBank = "\\Device\\CdRom0\\sndsxbox\\c_scorpion.msx";
constexpr uint32_t kStream = 4;  // GET OVER HERE!

uint32_t U32(const std::vector<uint8_t>& d, size_t at) {
    uint32_t v = 0;
    if (at <= d.size() && d.size() - at >= 4) std::memcpy(&v, d.data() + at, 4);
    return v;
}
uint16_t U16(const std::vector<uint8_t>& d, size_t at) {
    uint16_t v = 0;
    if (at <= d.size() && d.size() - at >= 2) std::memcpy(&v, d.data() + at, 2);
    return v;
}

struct Line {
    std::vector<uint8_t> blocks;  // the ADPCM blocks, whole ones only
    uint32_t rate = 0;
    uint16_t channels = 0;
};

// the stream out of the bank (tools/py/msxbank.py read_table, header_end, wave_format); why not, else ""
std::string Load(Line& out) {
    std::vector<uint8_t> d;
    if (!kernel::ReadGameFile(kBank, d)) return "no bank";
    uint32_t hdr = 0, data = 0, size = 0;
    bool found = false;
    const uint32_t version = U32(d, 0);
    if (version == 1) {
        // [0x04] streams, 12-byte entries from 0x18 (id, offset, size); each stream a whole RIFF WAVE, data at +0x30
        const uint32_t n = std::min<uint32_t>(U32(d, 4), 4096);
        for (uint32_t i = 0; i < n && !found; i++) {
            const size_t e = 0x18 + size_t(12) * i;
            const uint32_t sz = U32(d, e + 8);
            if (!sz) break;
            if ((U32(d, e) & 0xFFFF) != kStream || sz < 0x30) continue;
            hdr = U32(d, e + 4);
            data = hdr + 0x30;
            size = sz - 0x30;
            found = true;
        }
    } else if (version == 2) {
        // [0x04] streams plus one, [0x14] the resident block's size, 24-byte entries from 0x34 (id, data offset,
        // size, the RIFF/fmt header's offset, 40, resident: its data offset counts from the end of the file's header,
        // on its 0x800 boundary)
        const uint32_t count = U32(d, 4), n = count ? std::min<uint32_t>(count - 1, 4096) : 0;
        uint32_t end = 0x34 + 24 * n;
        for (uint32_t i = 0; i < n; i++) end = std::max(end, U32(d, 0x34 + size_t(24) * i + 12) + 40);
        const uint32_t resident_at = U32(d, 0x14) ? (end + 0x7FF) / 0x800 * 0x800 : 0;
        for (uint32_t i = 0; i < n && !found; i++) {
            const size_t e = 0x34 + size_t(24) * i;
            if ((U32(d, e) & 0xFFFF) != kStream) continue;
            hdr = U32(d, e + 12);
            data = U32(d, e + 4) + (U32(d, e + 20) ? resident_at : 0);
            size = U32(d, e + 8);
            found = true;
        }
    } else {
        return "a bank of version " + std::to_string(version);
    }
    if (!found) return "no stream " + std::to_string(kStream);
    if (hdr > d.size() || d.size() - hdr < 28 || std::memcmp(d.data() + hdr, "RIFF", 4) != 0 ||
        std::memcmp(d.data() + hdr + 8, "WAVEfmt ", 8) != 0)
        return "no RIFF header";
    const uint16_t tag = U16(d, hdr + 20), channels = U16(d, hdr + 22);
    const uint32_t rate = U32(d, hdr + 24);
    if (tag != 0x69 || channels < 1 || channels > 2 || rate < 8000 || rate > 48000) return "not Xbox ADPCM";
    const uint32_t block = 36u * channels;
    if (data > d.size() || d.size() - data < size || size < block) return "its data outside the bank";
    size -= size % block;
    out.blocks.assign(d.begin() + data, d.begin() + data + size);
    out.rate = rate;
    out.channels = channels;
    return {};
}

uint32_t g_buffer = 0;  // our sound buffer, made once (its blocks stay in guest memory of ours for good)
bool g_failed = false;

bool Make(X86Context& ctx) {
    Line line;
    if (const std::string why = Load(line); !why.empty()) {
        LOGR("online: no GET OVER HERE! (%s stream %u: %s)", kBank, kStream, why.c_str());
        return false;
    }
    const uint32_t bytes = uint32_t(line.blocks.size());
    // the runtime's own pool (as its buffers' objects), not the game's memory: the format, the buffer's description,
    // its pointer, then the blocks
    const uint32_t at = mem::AllocSystem(64 + bytes, 16);
    if (!at) return false;
    const uint32_t wfx = at, desc = at + 24, out = at + 48, data = at + 64;
    std::memset(kernel::HostPtr(at), 0, 64);
    std::memcpy(kernel::HostPtr(data), line.blocks.data(), bytes);
    // WAVEFORMATEX and its samples per block: Xbox ADPCM, 64 frames in 36 bytes a channel
    kernel::W16(wfx, 0x69);
    kernel::W16(wfx + 2, line.channels);
    kernel::W32(wfx + 4, line.rate);
    kernel::W32(wfx + 8, line.rate * 36u * line.channels / 64u);
    kernel::W16(wfx + 12, uint16_t(36u * line.channels));
    kernel::W16(wfx + 14, 4);
    kernel::W16(wfx + 16, 2);
    kernel::W16(wfx + 18, 64);
    // DSBUFFERDESC: its size, flags, bytes (none: the blocks are ours, SetBufferData), format, mix bins (none: front
    // left and right)
    kernel::W32(desc, 24);
    kernel::W32(desc + 12, wfx);
#if HAS_DirectSoundCreateBuffer
    const uint32_t made = kernel::CallGuest(ctx, SYM(DirectSoundCreateBuffer), {desc, out});
#else
    // (Deception links no DirectSoundCreateBuffer: the IDirectSound method, whose object the runtime does not read)
    const uint32_t made = kernel::CallGuest(ctx, SYM(IDirectSound_CreateSoundBuffer), {0, desc, out, 0});
#endif
    const uint32_t buffer = kernel::R32(out);
    if (made != 0 || !buffer) {
        LOGR("online: GET OVER HERE! has no sound buffer (%08X)", made);
        return false;
    }
    kernel::CallGuest(ctx, SYM(IDirectSoundBuffer_SetBufferData), {buffer, data, bytes});
    g_buffer = buffer;
    LOGR("online: GET OVER HERE! from %s stream %u: buffer %08X, %u bytes, %u Hz, %u ch", kBank, kStream, buffer, bytes,
         line.rate, line.channels);
    return true;
}

}  // namespace

void Play(X86Context& ctx) {
    if (g_failed) return;
    if (!g_buffer && !Make(ctx)) {
        g_failed = true;
        return;
    }
    // as loud as the game's own fighter voices are now (its category float: the game's level, the VOICES slider)
    const float level = volume::Factor(volume::kVoices);
    const int32_t hundredths =
        level <= 0.0001f ? -10000 : std::clamp(int32_t(std::lround(2000.0 * std::log10(double(level)))), -10000, 0);
    kernel::CallGuest(ctx, SYM(IDirectSoundBuffer_SetVolume), {g_buffer, uint32_t(hundredths)});
    kernel::CallGuest(ctx, SYM(IDirectSoundBuffer_Play), {g_buffer, 0, 0, 2});  // DSBPLAY_FROMSTART
    LOGR("online: GET OVER HERE! (%d mB)", int(hundredths));
}

}  // namespace mk3d::spear
