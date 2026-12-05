// Deadly Alliance's ONLINE entry and its online menu's drawing (mk3d/online.h), for a game the launcher's PLAY started
// (MK3D_MENUS=1). The game never had online play, so the entry is a ninth one.
//
// The main menu is menu 1 of the game's menu system: its record at 0x268D74 (item table, x, y of row 0, selection
// 0x268D84, the row being drawn 0x268D88, the rows' step), its table at 0x2371C0 of 12-byte items (name, draw
// callback(name, x, y, selected), confirm callback), ended by a null name. All eight items draw through sub_000CD880
// and sub_000E2BF0: a label is a pair of pictures (256 x 64 and 64 x 64, P8: the bar with the dragon and the item's
// name on it), shown for the selected row only; the names burning above the bowl are one ready-made animation of all
// eight (two sprites of the main menu's group, 256 x 256 and 256 x 64 below it, 20 frames of P8 pictures whose glow
// moves). A ninth row has neither. The table is copied with ONLINE after KONTENT (item 8: the items keep their
// numbers, which the confirmation, the autopilots and the tests go by), and ONLINE is shown first, at the top
// (2026-12-05, the owner's: "move the online button from the bottom to the top and make it look like it was always
// a part of the menu"): the rows' y (the record's) and the two name sprites go one row (37 lines) lower, and ONLINE's
// row is drawn here where row 0 was (LayOut). The game's drawing never sees row 8 (its picture cache has eight
// places). Up and down step through the items in a ring, so the ring as shown, ONLINE, ARCADE ... KONTENT, is the
// same: up from ARCADE is ONLINE, down from ONLINE ARCADE, down from KONTENT ONLINE again. The cursor starts where
// the game starts it, on ARCADE.
//
// ONLINE's name above the bowl is made of the names' own art, frame by frame as the animation shows them (FireName):
// O, N and E of KONQUEST and L and I of PLAYER PROFILE, each with its dark edge, set side by side where ARCADE's line
// was, and the haze around the names made again for those letters (two box blurs of their lettering, radius 7, the
// gain fitted on KONQUEST's line of the same frame: that is how the names' own haze measures). Each frame's picture
// goes to the renderer once and into the frame with the names' draw. ONLINE's label, shown when it is selected, is
// made of the game's own label art as the game runs: the bar of KONTENT's label with its name taken off, and on it
// the letters O, N and E of KONTENT, L of PLAYER PROFILE and I of OPTIONS (MakeLabel). Those three labels are drawn
// once out of sight for it (the renderer's draw filter gives their textures and palettes), the result goes to the
// renderer as a picture and is put into the frame before the menu's texts are drawn. Until they are made, and if the
// art is not as expected, the entry's name is written in the game's text font.
//
// Confirming ONLINE (sub_000E3CC0, the main menu's confirmation, with the selection on our row; events.cpp) opens
// the online menu. While that is up the main menu draws nothing (its pictures and texts are taken away once, its
// rows' drawing skipped) and its idle timer (task 0x2040, to the attract screen after 45 s) is started again and again.
//
// The menu's text is the game's own: text objects of a type of ours (sub_00068950 left, sub_00068A10 centred,
// sub_000689A0 right aligned: type, font, text, x, y; the colour at +0x3C, the position as floats at +0x10, +0x14),
// made again whenever what the menu shows changes; its sounds are the menus' (sub_00123A20). Since 2026-12-04 (the
// owner's: "DA only: the ONLINE menu's text gets bigger and bolder") its items and titles are in the game's own menu
// letters (fonts 3 and 4, where they are loaded; font 0 else), and every text is written twice, the second a little
// to the right (Look, its test switches).
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/log.h"
#include "cpu/x86_ops.h"
#include "game/events.h"
#include "game/onlineui.h"
#include "gpu/backend.h"
#include "gpu/state.h"
#include "gpu/texture.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "mk3d/online.h"
#include "xdk/d3d8.h"

X86_EXTERN_FUNC(__imp__sub_000CD880);
X86_EXTERN_FUNC(__imp__sub_00068E50);

namespace mkda::onlineui {
namespace {

constexpr uint32_t kTextLeft = 0x68950, kTextCentre = 0x68A10, kTextRight = 0x689A0;  // (type, font, text, x, y)
constexpr uint32_t kDeleteTexts = 0x68C20;    // (type)
constexpr uint32_t kDeleteSprites = 0x722B0;  // (group)
constexpr uint32_t kSound = 0x123A20;         // (id)
constexpr uint32_t kRestartIdle = 0xE23C0;    // the main menu's idle timer from the start
constexpr uint32_t kMenuTable = 0x2371C0, kMenuRecord = 0x268D74, kSelection = 0x268D84, kRowDrawn = 0x268D88;
constexpr uint32_t kDescribed = 0x2E83F0;     // the row whose description is written (the game writes it anew when
                                              // the selection is another)
constexpr uint32_t kLabelSprites = 0x2E8370;  // per row: the label's two pictures (sprite, its id, sprite, its id)
constexpr uint32_t kMenuSprites = 0x205A, kMenuTexts = 0x205B;  // the main menu's own picture group and text type
constexpr uint32_t kOurTexts = 0x20A1, kOurLabel = 0x20A2;      // text types of ours
constexpr uint32_t kRows = 8, kOurRow = 8;
// the record's y of row 0 (it counts up; a row is drawn kStep lower than the one before) and the rows' step, as the
// game has them; ONLINE's row is drawn at kGameRowY, the others from one step lower
constexpr uint32_t kRowY = 0x268D80, kRowStep = 0x268D8C;
constexpr uint32_t kGameRowY = 0x177, kStep = 0x25;
// the names' animation: its sprite (and id) at kNamesSprite while the main menu is up; a sprite of the group has the
// group at +8, its picture at +0x10, x and y (the bottom edge, counting up) at +0x14 and +0x18, and is a heap block
// whose header (next block, previous block, size, flags) is the 16 bytes before it. The lower part (256 x 64) is
// a block beside it.
constexpr uint32_t kNamesSprite = 0x2E82E4;
constexpr uint32_t kNamesX = 0x41, kNamesY = 0xB8, kNamesLowY = 0x78;
constexpr int kLine = 18;  // font 0's height in the 480 lines
constexpr uint32_t kFonts = 0x266018, kFontCount = 13;  // the fonts' table, 8 bytes a font: its record (the texture
                                                         // first, its height at +8), then its file's id
constexpr uint32_t kSlots = 96, kSlotBytes = 192;
// the online menu's fonts (Looks): a menu item in the game's own menus' letters (font 3, 23 lines high), small print
// as before (font 0, 17), a title in their bigger cut (font 4, 27); each text written twice, the second 0.6 of the
// 640 across to the right: bolder
constexpr uint32_t kItemFont = 3, kSmallFont = 0, kTitleFont = 4;
constexpr float kBold = 0.6f;

uint32_t g_pool = 0;     // guest memory for the menu's texts
uint32_t g_data = 0;     // and for the nine-item table and the entry's words
bool g_table = false;    // the nine-item table is in place
bool g_ours = false;     // the online menu is up: the main menu draws nothing
bool g_described = false;  // our row's description is written

uint32_t Guest(uint32_t& pool, uint32_t size) {
    if (!pool) {
        pool = mem::AllocSystem(size);
        if (pool) std::memset(kernel::HostPtr(pool), 0, size);
    }
    return pool;
}

// the entry's words in guest memory: 0 the item's name, 1.. the description's lines
uint32_t Word(int slot, const char* text) {
    const uint32_t at = Guest(g_data, 0x800) + 0x200 + uint32_t(slot) * 64;
    char* p = static_cast<char*>(kernel::HostPtr(at));
    if (!*p) std::snprintf(p, 64, "%s", text);
    return at;
}

// a sprite of the main menu's group at x, its y one of the two given (as the game puts it, or already lower)
bool NamesSprite(uint32_t s, uint32_t y, uint32_t lower) {
    if (!s || !mem::IsCommitted(s) || !mem::IsCommitted(s + 0x1C)) return false;
    const uint32_t at = kernel::R32(s + 0x18);
    return kernel::R32(s + 8) == kMenuSprites && kernel::R32(s + 0x14) == kNamesX && (at == y || at == lower);
}

// ONLINE first: the rows (the record's y), their labels and the names above the bowl one row lower, every row drawn
// (the main menu makes its sprites again whenever it comes up, the rows' labels among them, at the y the record had)
void LayOut() {
    if (kernel::R32(kRowY) == kGameRowY && kernel::R32(kRowStep) == kStep) kernel::W32(kRowY, kGameRowY - kStep);
    for (uint32_t row = 0; row < kRows; row++)
        for (uint32_t half = 0; half < 2; half++) {
            const uint32_t s = kernel::R32(kLabelSprites + row * 0x10 + half * 8), was = kGameRowY - row * kStep;
            if (s && mem::IsCommitted(s) && mem::IsCommitted(s + 0x1C) && kernel::R32(s + 8) == kMenuSprites &&
                kernel::R32(s + 0x18) == was)
                kernel::W32(s + 0x18, was - kStep);
        }
    const uint32_t top = kernel::R32(kNamesSprite);
    if (!NamesSprite(top, kNamesY, kNamesY - kStep)) return;
    if (kernel::R32(top + 0x18) == kNamesY) kernel::W32(top + 0x18, kNamesY - kStep);
    // the lower part: looked for once for each names sprite the menu makes (a sprite of an earlier menu, let go,
    // still reads as one), among the heap blocks after it, then before it, where the game put it
    static uint32_t low = 0, low_of = 0, low_id = 0;
    const uint32_t id = kernel::R32(kNamesSprite + 4);
    if (top != low_of || id != low_id || !low) {
        low = 0, low_of = top, low_id = id;
        for (int way = 0; way < 2 && !low; way++) {
            uint32_t s = top;
            for (int i = 0; i < 8 && !low; i++) {
                if (!mem::IsCommitted(s - 0x10)) break;
                const uint32_t next = kernel::R32(s - 0x10 + uint32_t(way) * 4);
                if (!next || !mem::IsCommitted(next)) break;
                s = next + 0x10;
                if (NamesSprite(s, kNamesLowY, kNamesLowY)) low = s;
            }
        }
        static bool told = false;
        if (!low && !told) {
            told = true;
            LOGR("online: the names' lower part was not found beside their sprite %08X", top);
        }
    }
    if (low && kernel::R32(low + 0x18) == kNamesLowY) kernel::W32(low + 0x18, kNamesLowY - kStep);
}

// the main menu's table with a ninth item, ONLINE, after KONTENT (its callbacks ARCADE's: one draw callback and one
// plain confirmation serve the lot); it is shown first (LayOut)
void NineItems() {
    if (g_table || kernel::R32(kMenuRecord) != kMenuTable || !Guest(g_data, 0x800)) return;
    std::memcpy(kernel::HostPtr(g_data), kernel::HostPtr(kMenuTable), kRows * 12);
    kernel::W32(g_data + kRows * 12, Word(0, "     ONLINE     "));
    kernel::W32(g_data + kRows * 12 + 4, kernel::R32(kMenuTable + 4));
    kernel::W32(g_data + kRows * 12 + 8, kernel::R32(kMenuTable + 8));
    kernel::W32(g_data + (kRows + 1) * 12, 0);
    kernel::W32(kMenuRecord, g_data);
    g_table = true;
    LOGR("online: the main menu has a ninth entry, ONLINE");
}

// A font can be written with: the fonts' table (0x266018, 8 bytes a font: sub_00068950 reads [font*8+0x266018]) has
// its record, and the record its texture (its first word, which a text object takes as it is made, sub_00151A40). The
// texture is gone between two screens (the main menu coming up, a fight loading), and writing then reads through a
// null. At the main menu only fonts 0 (17 lines high), 3 (23) and 4 (27) have theirs.
bool FontReady(uint32_t font) {
    if (font >= kFontCount) return false;
    const uint32_t record = kernel::R32(kFonts + 8 * font);
    return record && mem::IsCommitted(record) && kernel::R32(record) != 0;
}
bool FontReady() { return FontReady(0); }

// a font's height in the 480 lines (its record's), font 0's where it has none that makes sense
int FontHeight(uint32_t font) {
    const uint32_t record = font < kFontCount ? kernel::R32(kFonts + 8 * font) : 0;
    const int h = record && mem::IsCommitted(record + 8) ? int(kernel::R32(record + 8)) : 0;
    return h >= 8 && h <= 64 ? h : kLine;
}

// The grids' cells and the chat (the menu's style 3) are written in font 8, a serif one with small letters (font 0 has
// none, and is wide): the game's fights and its Konquest write in it. It is taken from the game's font bank, which is
// in memory at the main menu, as the game's own screens take theirs (sub_000688D0, which does nothing while it is
// taken), and let go with every font at the next screen change (sub_00068AF0). The widths of fonts 0, 8 and 4 (the
// titles'), ' ' to '~', as the game's own measure gives them (sub_00151900: a letter's at its record + 4 * letter -
// 0x73); 0 where the font has no letter (font 8 draws the controller's buttons for most signs, and a cross for '_').
constexpr uint32_t kLoadFont = 0x688D0, kCellFont = 8;
constexpr uint8_t kFont0Widths[95] = {
    6,  9,  15, 0,  0,  29, 0,  8,  8,  8,  0,  0,  10, 12, 9,  16, 15, 10, 14, 14, 14, 14, 14, 14, 14, 14, 9,  11,
    0,  0,  0,  16, 0,  15, 16, 15, 16, 13, 13, 15, 16, 7,  13, 16, 13, 17, 17, 16, 15, 17, 16, 16, 14, 16, 16, 18,
    15, 16, 14, 0,  0,  0,  0,  14, 12, 0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0};
constexpr uint8_t kFont8Widths[95] = {
    13, 5,  7,  0,  0,  13, 0,  5,  8,  7,  0,  0,  5,  6,  5,  8,  11, 7,  11, 10, 11, 10, 11, 11, 11, 10, 6,  6,
    0,  0,  0,  9,  0,  15, 14, 14, 16, 14, 13, 16, 16, 7,  11, 14, 13, 19, 14, 16, 14, 15, 15, 13, 15, 14, 14, 21,
    14, 14, 12, 0,  0,  0,  0,  0,  0,  11, 11, 10, 11, 10, 9,  11, 13, 7,  7,  13, 7,  18, 12, 11, 11, 11, 9,  9,
    8,  12, 11, 16, 12, 11, 9,  0,  0,  0,  0};
constexpr uint8_t kFont4Widths[95] = {
    26, 14, 18, 0,  0,  30, 0,  12, 0,  0,  0,  0,  12, 20, 13, 21, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 13, 13,
    0,  0,  0,  22, 0,  24, 21, 22, 24, 21, 19, 24, 23, 12, 19, 24, 20, 28, 20, 25, 21, 26, 22, 20, 22, 23, 20, 28,
    21, 20, 20, 0,  0,  0,  0,  23, 0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0};

bool CellFontReady(X86Context& ctx) {
    if (!FontReady(kCellFont)) kernel::CallGuest(ctx, kLoadFont, {kCellFont});
    return FontReady(kCellFont);
}

uint32_t Text(X86Context& ctx, uint32_t type, int align, uint32_t text, int x, int y, uint32_t argb, uint32_t font = 0,
              float right = 0) {
    if (!FontReady(font)) return 0;
    const uint32_t make = align == 1 ? kTextCentre : align == 2 ? kTextRight : kTextLeft;
    const uint32_t obj = kernel::CallGuest(ctx, make, {type, font, text, uint32_t(x), uint32_t(y)});
    if (obj && mem::IsCommitted(obj + 0x3C)) kernel::W32(obj + 0x3C, argb);
    if (obj && right != 0 && mem::IsCommitted(obj + 0x14)) {
        float at;
        const uint32_t bits = kernel::R32(obj + 0x10);
        std::memcpy(&at, &bits, 4);
        at += right;
        uint32_t moved;
        std::memcpy(&moved, &at, 4);
        kernel::W32(obj + 0x10, moved);
    }
    return obj;
}

// The online menu's fonts (a menu item, small print, a title: mk3d::online::Text's styles) and how far to the right
// each text is written again, in the 640 lines across (0: once). MKDA_TEST_ONLINE_FONT=<item>[,<small>[,<title>]] tries
// other fonts, MKDA_TEST_ONLINE_BOLD=<offset> another offset.
struct Look {
    uint32_t font[3] = {kItemFont, kSmallFont, kTitleFont};
    float bold = kBold;
};
const Look& Looks() {
    static const Look look = [] {
        Look l;
        if (const char* v = std::getenv("MKDA_TEST_ONLINE_FONT"); v && *v) {
            int f[3] = {-1, -1, -1};
            const int n = std::sscanf(v, "%d,%d,%d", &f[0], &f[1], &f[2]);
            for (int i = 0; i < 3; i++) {
                const int pick = i < n ? f[i] : f[0];
                if (pick >= 0 && pick < int(kFontCount)) l.font[i] = uint32_t(pick);
            }
        }
        if (const char* v = std::getenv("MKDA_TEST_ONLINE_BOLD"); v && *v) l.bold = float(std::atof(v));
        LOGR("online: the menu in fonts %u, %u, %u (items, small print, titles), written again %.2f to the right",
             l.font[0], l.font[1], l.font[2], double(l.bold));
        return l;
    }();
    return look;
}

void Hide(X86Context& ctx) { kernel::CallGuest(ctx, kDeleteTexts, {kOurTexts}); }

void Show(X86Context& ctx, const std::vector<mk3d::online::Text>& lines) {
    if (!Guest(g_pool, kSlots * kSlotBytes)) return;
    if (!FontReady()) return;  // between two screens: the menu is shown again a moment later
    kernel::CallGuest(ctx, kDeleteTexts, {kOurTexts});
    const bool menu = g_ours && kernel::R32(kMainTask) == kMainMenuTask;
    const Look& look = Looks();
    const size_t n = std::min<size_t>(lines.size(), kSlots);
    const bool cells =
        std::any_of(lines.begin(), lines.begin() + ptrdiff_t(n), [](const auto& t) { return t.style == 3; });
    const bool serif = cells && CellFontReady(ctx);
    static bool told = false;
    if (cells && !serif && !told) {
        told = true;
        LOGR("online: font 8 could not be had for the grids: their cells in font 0");
    }
    for (size_t i = 0; i < n; i++) {
        const mk3d::online::Text& t = lines[i];
        const uint32_t at = g_pool + uint32_t(i) * kSlotBytes;
        char* text = static_cast<char*>(kernel::HostPtr(at));
        std::snprintf(text, kSlotBytes, "%s", t.s.c_str());
        // the style's font where it is loaded (font 0 is wherever the menu is written); a grid's cell and the chat
        // (style 3) in font 8, else in font 0's capitals (it has no small letters, and stands its letters lower)
        const bool cell = t.style == 3;
        uint32_t font = cell ? (serif ? kCellFont : 0) : look.font[std::clamp(t.style, 0, 2)];
        if (!FontReady(font)) font = 0;
        if (cell && font != kCellFont)
            for (char* c = text; *c; c++) *c = char(std::toupper(static_cast<unsigned char>(*c)));
        // over the main menu its profile bar keeps the bottom left: the menu's bottom lines go beside it
        // (right aligned at the frame's edge: this font is wide)
        const bool beside = menu && t.align == 1 && t.y >= 410;
        // (a title in a bigger font than font 0 a little lower, by half the difference: clear of the card's rank
        // line beside OPPONENT FOUND; a cell's line where the grids measured its letters' middle)
        const int lower = t.style == 2 ? std::max(0, FontHeight(font) - kLine) / 2 : 0;
        const int x = beside ? 628 : int(t.x);
        const int y = cell ? 480 - int(t.y) - kLine + (font == kCellFont ? 0 : 5)
                           : 480 - int(t.y) - FontHeight(font) - lower;  // the game's y counts up
        Text(ctx, kOurTexts, beside ? 2 : t.align, at, x, y, t.argb, font);
        if (look.bold != 0) Text(ctx, kOurTexts, beside ? 2 : t.align, at, x, y, t.argb, font, look.bold);
    }
    // over the main menu: its idle timer would send the game to its attract screen
    if (menu) kernel::CallGuest(ctx, kRestartIdle, {});
}

void Sound(X86Context& ctx, int which) {
    static const uint32_t id[] = {0x46D, 0x472, 0x1D2, 0x470};  // move, confirm, back, refused
    kernel::CallGuest(ctx, kSound, {id[which & 3]});
}

// the main menu's own pictures and texts away while the online menu is up; back by themselves when it closes (the
// game makes a picture again whose cached one is gone, and writes the description for a selection it has not written)
void Backdrop(X86Context& ctx, bool ours) {
    g_ours = ours;
    g_described = false;
    // (never "not written" for our row: the game's own description of a row it does not know reads a null list)
    kernel::W32(kDescribed, kernel::R32(kSelection) == kOurRow ? kOurRow : 9);
    if (!ours || kernel::R32(kMainTask) != kMainMenuTask) return;
    kernel::CallGuest(ctx, kDeleteSprites, {kMenuSprites});
    kernel::CallGuest(ctx, kDeleteTexts, {kMenuTexts});
    kernel::CallGuest(ctx, kDeleteTexts, {kOurLabel});
}

// ---- ONLINE's label, made of the game's own label art ----

constexpr int kLabelW = 320, kLabelH = 64;       // a label: its 256 x 64 picture and its 64 x 64 one, side by side
constexpr int kFromRow = 5;                      // the labels the letters come from: rows 5, 6 and 7
constexpr uint32_t kPictureSelected = 0x3F1;     // the renderer's picture ids: the label's, the names' frames'
constexpr uint32_t kPictureFire = 0x400, kFireFrames = 24;
constexpr float kAway = 7000.0f;                 // where those labels are drawn out of sight, 1000 apart

struct Bgra {
    uint8_t b, g, r, a;
};
std::vector<Bgra> g_art[3];   // rows 5, 6, 7: PLAYER PROFILE, OPTIONS, KONTENT, 320 x 64 once both halves are in
bool g_half[3][2] = {};       // their halves taken
int g_label = 0;              // 0 not made yet, 1 made (the pictures are the renderer's), -1 the art is not as expected
bool g_label_selected = false, g_label_wanted = false, g_label_next = false;  // this frame's (main thread)
float g_label_top = 0;        // our row's top in the frame's 480 lines

uint32_t Crc(const uint8_t* p, size_t n) {
    static uint32_t table[256];
    static const bool made = [] {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        return true;
    }();
    (void)made;
    uint32_t crc = ~0u;
    for (size_t i = 0; i < n; i++) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

// a PNG of 8-bit RGBA, its data stored (not packed): the renderer reads pictures from files
bool WritePng(const std::filesystem::path& file, int w, int h, const std::vector<Bgra>& px) {
    std::vector<uint8_t> raw;
    for (int y = 0; y < h; y++) {
        raw.push_back(0);
        for (int x = 0; x < w; x++) {
            const Bgra& c = px[size_t(y * w + x)];
            raw.insert(raw.end(), {c.r, c.g, c.b, c.a});
        }
    }
    std::vector<uint8_t> z = {0x78, 0x01};
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) {
        a = (a + v) % 65521;
        b = (b + a) % 65521;
    }
    for (size_t at = 0; at < raw.size(); at += 65535) {
        const size_t n = std::min<size_t>(65535, raw.size() - at);
        z.push_back(at + n == raw.size() ? 1 : 0);
        z.insert(z.end(), {uint8_t(n), uint8_t(n >> 8), uint8_t(~n), uint8_t(~n >> 8)});
        z.insert(z.end(), raw.begin() + ptrdiff_t(at), raw.begin() + ptrdiff_t(at + n));
    }
    const uint32_t adler = b << 16 | a;
    z.insert(z.end(), {uint8_t(adler >> 24), uint8_t(adler >> 16), uint8_t(adler >> 8), uint8_t(adler)});
    std::ofstream out(file, std::ios::binary);
    if (!out) return false;
    auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
        std::vector<uint8_t> body(type, type + 4);
        body.insert(body.end(), data.begin(), data.end());
        const uint32_t n = uint32_t(data.size()), crc = Crc(body.data(), body.size());
        const uint8_t len[4] = {uint8_t(n >> 24), uint8_t(n >> 16), uint8_t(n >> 8), uint8_t(n)};
        const uint8_t sum[4] = {uint8_t(crc >> 24), uint8_t(crc >> 16), uint8_t(crc >> 8), uint8_t(crc)};
        out.write(reinterpret_cast<const char*>(len), 4);
        out.write(reinterpret_cast<const char*>(body.data()), std::streamsize(body.size()));
        out.write(reinterpret_cast<const char*>(sum), 4);
    };
    static const uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    out.write(reinterpret_cast<const char*>(kSignature), 8);
    chunk("IHDR", {uint8_t(w >> 24), uint8_t(w >> 16), uint8_t(w >> 8), uint8_t(w), uint8_t(h >> 24), uint8_t(h >> 16),
                   uint8_t(h >> 8), uint8_t(h), 8, 6, 0, 0, 0});
    chunk("IDAT", z);
    chunk("IEND", {});
    return bool(out);
}

// where the pictures made for the renderer go: the session's folder, else the temporary one
std::filesystem::path PictureDir() {
    std::error_code ec;
    if (const wchar_t* d = _wgetenv(L"MK3D_SESSION_DIR"); d && *d) return d;
    return std::filesystem::temp_directory_path(ec);
}

// a label's lettering is grey (silver, darker through its middle); its bar is dark red and the letters' edge black:
// grey enough and light enough is lettering
bool Letter(const Bgra& c, int over = 85, int spread = 60) {
    const int low = std::min({c.r, c.g, c.b}), high = std::max({c.r, c.g, c.b});
    return low > over && high - low < spread;
}

// the letters of a label, left to right: the runs of columns with lettering between the dragon and the bar's horn
std::vector<std::pair<int, int>> Letters(const std::vector<Bgra>& art) {
    std::vector<std::pair<int, int>> runs;
    int start = -1;
    for (int x = 74; x <= 279; x++) {
        int lit = 0;  // (two pixels of it in a column: the bar's own silver rim is above and below these rows)
        for (int y = 18; y < 46; y++) lit += Letter(art[size_t(y * kLabelW + x)]);
        const bool any = lit >= 2;
        if (any && start < 0) start = x;
        if ((!any || x == 279) && start >= 0) {
            runs.push_back({start, x - 1});
            start = -1;
        }
    }
    return runs;
}

// ONLINE's two pictures from the three labels' art; false when a label's letters do not count up as its name's
bool MakeLabel() {
    const std::vector<Bgra>&profile = g_art[0], &options = g_art[1], &kontent = g_art[2];
    const auto lp = Letters(profile), lo = Letters(options), lk = Letters(kontent);
    if (std::getenv("MKDA_TEST_LABEL_ART")) {
        std::error_code ec;
        const std::filesystem::path dir = std::getenv("MKDA_TEST_LABEL_ART");
        WritePng(dir / "art-profile.png", kLabelW, kLabelH, profile);
        WritePng(dir / "art-options.png", kLabelW, kLabelH, options);
        WritePng(dir / "art-kontent.png", kLabelW, kLabelH, kontent);
    }
    if (lp.size() != 13 || lo.size() != 7 || lk.size() != 7) {
        LOGR("online: the labels' letters do not count up (%zu, %zu, %zu for 13, 7, 7): ONLINE in the text font",
             lp.size(), lo.size(), lk.size());
        return false;
    }
    struct Piece {
        const std::vector<Bgra>* art;
        std::pair<int, int> run;
    };
    const Piece word[6] = {{&kontent, lk[1]}, {&kontent, lk[2]}, {&profile, lp[1]},
                           {&options, lo[3]}, {&kontent, lk[2]}, {&kontent, lk[4]}};  // O N L I N E
    // the letters' spacing: KONTENT's own, on average
    int gaps = 0;
    for (size_t i = 1; i < lk.size(); i++) gaps += lk[i].first - lk[i - 1].second - 1;
    const int gap = std::max(2, gaps / 6);
    int width = gap * 5;
    for (const Piece& p : word) width += p.run.second - p.run.first + 1;
    const int centre = (lk.front().first + lk.back().second) / 2;
    // the bar with nothing written on it: KONTENT's, its name's columns filled with the bar's clear stretch right of
    // the name, to and fro
    std::vector<Bgra> bar = kontent;
    const int name0 = lk.front().first - 3, name1 = lk.back().second + 3, clear0 = name1 + 2, clear1 = 276;
    if (clear1 - clear0 < 12) {
        LOGR("online: no clear stretch of the bar beside KONTENT's name: ONLINE in the text font");
        return false;
    }
    for (int x = name0, k = 0; x <= name1; x++, k++) {
        const int span = clear1 - clear0, at = k % (2 * span);
        const int from = clear0 + (at < span ? at : 2 * span - 1 - at);
        for (int y = 0; y < kLabelH; y++) bar[size_t(y * kLabelW + x)] = kontent[size_t(y * kLabelW + from)];
    }
    int x = centre - width / 2;
    for (const Piece& p : word) {
        const int w = p.run.second - p.run.first + 1;
        for (int dx = -2; dx < w + 2; dx++) {
            for (int y = 16; y < 48; y++) {
                const int sx = p.run.first + dx, tx = x + dx;
                if (sx < 0 || sx >= kLabelW || tx < 0 || tx >= kLabelW) continue;
                const Bgra c = (*p.art)[size_t(y * kLabelW + sx)];
                // the letter itself, and its dark edge: what is dark within two pixels of the lettering
                const bool take = Letter(c, 55, 90);
                bool edge = false;
                if (!take && c.r < 20) {
                    for (int oy = -2; oy <= 2 && !edge; oy++)
                        for (int ox = -2; ox <= 2 && !edge; ox++) {
                            const int nx = sx + ox, ny = y + oy;
                            if (nx < p.run.first - 1 || nx > p.run.second + 1 || ny < 0 || ny >= kLabelH) continue;
                            edge = Letter((*p.art)[size_t(ny * kLabelW + nx)], 55, 90);
                        }
                }
                if (!take && !edge) continue;
                bar[size_t(y * kLabelW + tx)] = Bgra{c.b, c.g, c.r, 255};
            }
        }
        x += w + gap;
    }
    const std::filesystem::path selected = PictureDir() / "online-label.png";
    if (!WritePng(selected, kLabelW, kLabelH, bar)) return false;
    gpu::SetPicture(kPictureSelected, selected);
    LOGR("online: ONLINE's label made of the game's label art (%d wide, letters %d apart)", width, gap);
    return true;
}

// ---- ONLINE's name above the bowl, made of the names' own art ----

constexpr int kTex = 256;                 // the names' upper picture, 256 x 256
constexpr int kFirePad = 16, kEdge = 2, kHaze = 7;
struct NameLine {
    int top, bottom;  // its lettering's rows in the picture
};
constexpr NameLine kArcadeLine{22, 45}, kKonquestLine{130, 157}, kProfileLine{202, 225};
struct Cut {
    int left, right;  // its columns, right not included (measured on the pictures: the middle of the gaps)
    const NameLine* line;
};
const Cut kFireWord[6] = {{70, 92, &kKonquestLine}, {92, 117, &kKonquestLine}, {33, 51, &kProfileLine},
                          {202, 212, &kProfileLine}, {92, 117, &kKonquestLine}, {158, 172, &kKonquestLine}};  // ONLINE

uint32_t g_fire_data[kFireFrames] = {};  // the frames' pictures (their texture data) made so far, in picture order
int g_fire_made = 0;
bool g_fire_bad = false;  // the art is not as expected: ONLINE in the text font
int g_fire_wait = 0;      // main menu frames with no frame of the names seen yet
int g_fire_x = 0;         // ARCADE's middle in the picture, where ONLINE's goes

// the names' lettering: their body and orange rim (the haze around them is dark)
bool Lit(const Bgra& c) { return c.r >= 28 && c.a > 120; }

// a box mean of radius r, in place (rows, then columns; outside is 0)
void BoxMean(std::vector<float>& m, int w, int h, int r) {
    std::vector<float> line(size_t(std::max(w, h)) + 1);
    const float n = float(2 * r + 1);
    for (int pass = 0; pass < 2; pass++) {
        const int len = pass ? h : w, count = pass ? w : h;
        for (int k = 0; k < count; k++) {
            auto at = [&](int i) -> float& { return pass ? m[size_t(i * w + k)] : m[size_t(k * w + i)]; };
            line[0] = 0;
            for (int i = 0; i < len; i++) line[size_t(i) + 1] = line[size_t(i)] + at(i);
            for (int i = 0; i < len; i++) {
                const int lo = std::max(0, i - r), hi = std::min(len, i + r + 1);
                at(i) = (line[size_t(hi)] - line[size_t(lo)]) / n;
            }
        }
    }
}

// ONLINE's picture from one frame of the names' upper picture (256 x 256): false when the art is not as expected
bool FireName(const std::vector<Bgra>& art, const std::filesystem::path& file, int& width) {
    auto px = [&](int x, int y) -> const Bgra& { return art[size_t(y * kTex + x)]; };
    // the lines it takes letters from have lettering where they should, and nothing is lit above ARCADE's
    auto lit_in = [&](const NameLine& l, int x0, int x1) {
        int n = 0;
        for (int y = l.top; y <= l.bottom; y++)
            for (int x = x0; x < x1; x++) n += Lit(px(x, y));
        return n;
    };
    for (const Cut& c : kFireWord)
        if (lit_in(*c.line, c.left, c.right) < 20) return false;
    if (lit_in(kArcadeLine, 0, kTex) < 150 || lit_in({0, kArcadeLine.top - 4}, 0, kTex) != 0) return false;
    // ARCADE's middle
    int lo = kTex, hi = -1;
    for (int y = kArcadeLine.top; y <= kArcadeLine.bottom; y++)
        for (int x = 0; x < kTex; x++)
            if (Lit(px(x, y))) lo = std::min(lo, x), hi = std::max(hi, x);
    g_fire_x = (lo + hi) / 2;
    // the haze's gain on KONQUEST's line: the least squares of the haze away from its letters against the blur
    std::vector<float> lit(size_t(kTex * kTex));
    for (int i = 0; i < kTex * kTex; i++) lit[size_t(i)] = Lit(art[size_t(i)]) ? 1.0f : 0.0f;
    std::vector<float> blur = lit;
    BoxMean(blur, kTex, kTex, kHaze);
    BoxMean(blur, kTex, kTex, kHaze);
    double ab = 0, bb = 0;
    for (int y = kKonquestLine.top - 12; y < kKonquestLine.bottom + 13; y++)
        for (int x = 3; x < kTex - 3; x++) {
            bool near = false;
            for (int dy = -3; dy <= 3 && !near; dy++)
                for (int dx = -3; dx <= 3 && !near; dx++) near = lit[size_t((y + dy) * kTex + x + dx)] != 0;
            if (near) continue;
            const double b = blur[size_t(y * kTex + x)];
            ab += double(px(x, y).a) * b;
            bb += b * b;
        }
    const float gain = bb > 0 ? float(ab / bb) : 0;
    if (gain < 50 || gain > 400) return false;
    // the letters, each with its dark edge (what is within kEdge of its lettering, in its own columns and line)
    const int core = kKonquestLine.bottom - kKonquestLine.top + 1, h = core + 2 * kFirePad;
    int w = 2 * kFirePad;
    for (const Cut& c : kFireWord) w += c.right - c.left;
    std::vector<Bgra> out(size_t(w * h), Bgra{0, 0, 0, 0});
    std::vector<uint8_t> own(size_t(w * h), 0);
    int x = kFirePad;
    for (const Cut& c : kFireWord) {
        const int top = c.line->top - kFirePad;
        auto letter = [&](int sx, int sy) {
            return sx >= c.left && sx < c.right && sy >= c.line->top - 3 && sy < c.line->top + core + 3 && Lit(px(sx, sy));
        };
        for (int dy = 0; dy < h; dy++)
            for (int sx = c.left; sx < c.right; sx++) {
                const int sy = top + dy;
                bool take = false;
                for (int oy = -kEdge; oy <= kEdge && !take; oy++)
                    for (int ox = -kEdge; ox <= kEdge && !take; ox++) take = letter(sx + ox, sy + oy);
                if (!take) continue;
                const size_t at = size_t(dy * w + x + sx - c.left);
                out[at] = px(sx, sy);
                own[at] = 1;
            }
        x += c.right - c.left;
    }
    // the haze made again for these letters, under them
    std::vector<float> haze(size_t(w * h));
    for (size_t i = 0; i < haze.size(); i++) haze[i] = Lit(out[i]) ? 1.0f : 0.0f;
    BoxMean(haze, w, h, kHaze);
    BoxMean(haze, w, h, kHaze);
    for (size_t i = 0; i < haze.size(); i++) {
        const int a = std::min(255, int(gain * haze[i] + 0.5f));
        if (own[i] && out[i].a >= a) continue;
        out[i] = Bgra{0, 0, uint8_t(a * 18 / 100), uint8_t(a)};
    }
    width = w;
    return WritePng(file, w, h, out);
}

// a frame of the names' upper picture being drawn: its ONLINE picture (made the first time the frame is seen) goes
// into the frame first, its lettering's rows where ARCADE's line was before the names went one row lower
void FireFrame(const gpu::State& s, const uint8_t* vertices, uint32_t stride) {
    gpu::TextureDesc d;
    if (!gpu::Describe(s.textures[0], d) || d.format != 0x0B || d.width != uint32_t(kTex) ||
        d.height != uint32_t(kTex) || !d.data || !mem::IsCommitted(d.data))
        return;
    float x0 = 1e9f, y0 = 1e9f;
    for (int i = 0; i < 4; i++) {
        float v[2];
        std::memcpy(v, vertices + size_t(i) * stride, 8);
        x0 = std::min(x0, v[0]);
        y0 = std::min(y0, v[1]);
    }
    if (x0 != float(kNamesX)) return;
    static int widths[kFireFrames] = {};
    int n = 0;
    while (n < g_fire_made && g_fire_data[n] != d.data) n++;
    if (n == g_fire_made) {
        // (the main menu loads the names again when it comes back, maybe elsewhere: the pictures made over then)
        if (g_fire_made == int(kFireFrames)) n = g_fire_made = 0;
        if (!mem::IsCommitted(s.palettes[0] + 4)) return;
        const uint32_t colours = mem::VirtualFromPhysical(kernel::R32(s.palettes[0] + 4));
        if (!mem::IsCommitted(colours)) return;
        std::vector<uint8_t> raw;
        uint32_t pitch = 0;
        gpu::DecodeLevel(d, 0, 0, static_cast<const uint8_t*>(kernel::HostPtr(d.data)),
                         static_cast<const uint32_t*>(kernel::HostPtr(colours)), raw, pitch);
        if (raw.size() < size_t(kTex) * kTex * 4 || pitch < uint32_t(kTex) * 4) return;
        std::vector<Bgra> art(size_t(kTex * kTex));
        for (int y = 0; y < kTex; y++) std::memcpy(&art[size_t(y * kTex)], &raw[size_t(y) * pitch], size_t(kTex) * 4);
        char name[40];
        std::snprintf(name, sizeof name, "online-name-%02d.png", n);
        if (!FireName(art, PictureDir() / name, widths[n])) {
            g_fire_bad = true;
            LOGR("online: the names' art is not as expected: ONLINE above the bowl in the text font");
            return;
        }
        gpu::SetPicture(kPictureFire + uint32_t(n), PictureDir() / name);
        g_fire_data[n] = d.data;
        g_fire_made++;
        if (g_fire_made == 1) LOGR("online: ONLINE above the bowl made of the names' art (%d wide)", widths[n]);
    }
    const float left = x0 + float(g_fire_x - widths[n] / 2);
    const float top = y0 + float(kArcadeLine.top - kFirePad) - float(kStep);
    const float h = float(kKonquestLine.bottom - kKonquestLine.top + 1 + 2 * kFirePad);
    d3d::DrawPicture(kPictureFire + uint32_t(n), left, top, left + float(widths[n]), top + h);
}

// the renderer's draws (the draw filter, on the game's thread): the three labels' textures as they are drawn, in
// their rows or out of sight; ONLINE's name with the names above the bowl; and ONLINE's label, when it is selected,
// into the frame before the first text of the main menu
void Spy(const gpu::State& s, uint32_t, uint32_t count, const uint8_t* vertices, uint32_t stride) {
    if (g_label_next) {
        g_label_next = false;
        d3d::DrawPicture(kPictureSelected, 20.0f, g_label_top, 20.0f + kLabelW, g_label_top + kLabelH);
    }
    if (!vertices || stride < 8 || count != 4 || !s.textures[0] || !s.palettes[0]) return;
    if (!g_fire_bad && !g_ours && kernel::R32(kMainTask) == kMainMenuTask) FireFrame(s, vertices, stride);
    if (g_label) return;
    float x0 = 0;
    std::memcpy(&x0, vertices, 4);
    int row = -1, half = -1;
    if (x0 >= kAway - 1) {
        row = int((x0 - kAway + 1) / 1000.0f);
        half = (x0 - kAway - float(row) * 1000.0f) > 128.0f ? 1 : 0;
    } else if (x0 == 20.0f || x0 == 276.0f) {
        row = int(kernel::R32(kSelection)) - kFromRow;
        half = x0 == 276.0f ? 1 : 0;
    }
    if (row < 0 || row > 2 || g_half[row][half]) return;
    gpu::TextureDesc d;
    if (!gpu::Describe(s.textures[0], d) || d.format != 0x0B || d.height != uint32_t(kLabelH) ||
        d.width != (half ? 64u : 256u) || !d.data || !mem::IsCommitted(d.data) || !mem::IsCommitted(s.palettes[0] + 4))
        return;
    const uint32_t colours = mem::VirtualFromPhysical(kernel::R32(s.palettes[0] + 4));
    if (!mem::IsCommitted(colours)) return;
    std::vector<uint8_t> px;
    uint32_t pitch = 0;
    gpu::DecodeLevel(d, 0, 0, static_cast<const uint8_t*>(kernel::HostPtr(d.data)),
                     static_cast<const uint32_t*>(kernel::HostPtr(colours)), px, pitch);
    if (px.size() < size_t(d.width) * kLabelH * 4 || pitch < d.width * 4) return;
    std::vector<Bgra>& art = g_art[row];
    art.resize(size_t(kLabelW * kLabelH));
    for (int y = 0; y < kLabelH; y++)
        std::memcpy(&art[size_t(y * kLabelW + (half ? 256 : 0))], &px[size_t(y) * pitch], size_t(d.width) * 4);
    g_half[row][half] = true;
    for (const auto& r : g_half)
        if (!r[0] || !r[1]) return;
    g_label = MakeLabel() ? 1 : -1;
}

// each frame, once the game's rows are drawn: the labels still to take are shown out of sight this frame (a label not
// selected is hidden by the game each frame, flag 8 of its two pictures); a label taken, or selected, is in its row
void ShowLabelsAway() {
    for (int i = 0; i < 3; i++) {
        const uint32_t row = uint32_t(kFromRow + i);
        const uint32_t first = kernel::R32(kLabelSprites + row * 0x10), second = kernel::R32(kLabelSprites + row * 0x10 + 8);
        if (!first || !second || !mem::IsCommitted(first + 0x18) || !mem::IsCommitted(second + 0x18)) continue;
        const bool take = !g_label && !(g_half[i][0] && g_half[i][1]) && kernel::R32(kSelection) != row;
        const int x = take ? int(kAway) + i * 1000 : 0x14;
        if (int(kernel::R32(first + 0x14)) != x) kernel::W32(first + 0x14, uint32_t(x));
        if (int(kernel::R32(second + 0x14)) != x + 256) kernel::W32(second + 0x14, uint32_t(x + 256));
        if (take) {
            kernel::W32(first + 0xC, kernel::R32(first + 0xC) & ~8u);
            kernel::W32(second + 0xC, kernel::R32(second + 0xC) & ~8u);
        }
    }
}

const bool g_installed = [] {
    // its frame is the menu's 640 x 480; its fonts' sizes for the menu's grids (the capitals' middles measured on its
    // captures, a title's with the 5 lines Show drops it by)
    mk3d::online::Install({.show = &Show,
                           .hide = &Hide,
                           .sound = &Sound,
                           .backdrop = &Backdrop,
                           .ready = &FontReady,
                           .menu = {.line = float(kLine), .middle = 8.7f, .widths = kFont0Widths},
                           .cells = {.line = 19, .middle = 4, .widths = kFont8Widths},
                           .title = {.line = 27, .middle = 15.3f, .widths = kFont4Widths}});
    mk3d::online::SetDrawSpy(&Spy);
    return true;
}();

}  // namespace

bool TakeConfirm(X86Context& ctx, int item) {
    if (!mk3d::online::Enabled() || !g_table || item != int(kOurRow)) return false;
    LOGR("event: the ONLINE entry confirmed: the online menu");
    kernel::CallGuest(ctx, kSound, {0x472});
    mk3d::online::Enter();
    return true;
}

}  // namespace mkda::onlineui

// a main menu row is drawn (name, x, y, selected)
X86_FUNC(sub_000CD880) {
    using namespace mkda::onlineui;
    if (!mk3d::online::Enabled()) {
        __imp__sub_000CD880(ctx, base);
        return;
    }
    NineItems();
    g_label_wanted = false;
    if (g_ours) {  // the online menu is up: nothing of the main menu
        ctx.esp += 4;
        return;
    }
    if (g_table) LayOut();
    if (kernel::R32(kSelection) == kOurRow) kernel::W32(kDescribed, kOurRow);  // its description is ours to write
    if (kernel::R32(kRowDrawn) != kOurRow) {
        __imp__sub_000CD880(ctx, base);
        return;
    }
    // our row, the last one drawn, shown first (where row 0 was, one step above the game's rows): the entry's
    // label when selected (its name above the bowl is drawn with the others' names), its description beside the menu
    const int x = int(kernel::R32(ctx.esp + 8));
    const int y = int(kernel::R32(kRowY)) == int(kGameRowY - kStep) ? int(kGameRowY) : int(kernel::R32(ctx.esp + 12));
    const bool selected = kernel::R32(ctx.esp + 16) != 0;
    ShowLabelsAway();
    kernel::CallGuest(ctx, kDeleteTexts, {kOurLabel});
    if (selected && g_label == 1) {
        g_label_wanted = true;
        g_label_selected = selected;
        g_label_top = float(480 - y - 64);  // a label's picture stands on its row's y (which counts up), 64 lines tall
    } else if (selected || g_fire_bad || (!g_fire_made && ++g_fire_wait > 60)) {  // (never made: not drawn at x)
        Text(ctx, kOurLabel, 1, Word(0, "") + 5, x + 168, y + 6, selected ? 0xFFFFF4D8 : 0xFFC8782A);
    }
    if (selected && !g_described) {
        kernel::CallGuest(ctx, kDeleteTexts, {kMenuTexts});
        const char* lines[] = {"PLAY RANKED AND", "KASUAL MATCHES,", "LOBBIES AND", "ONLINE PRACTICE"};
        for (int i = 0; i < 4; i++) Text(ctx, kMenuTexts, 1, Word(1 + i, lines[i]), 0x1D1, 0x96 - i * 0x12, 0xFFFFFFFF);
        g_described = true;
    } else if (!selected) {
        g_described = false;
    }
    ctx.esp += 4;
}

// the text objects are drawn, after the menus' pictures: ONLINE's label goes into the frame before the first of
// them; and the online menu may want the picture dimmed behind its own texts (a match found)
X86_FUNC(sub_00068E50) {
    using namespace mkda::onlineui;
    if (g_label_wanted && kernel::R32(mkda::kMainTask) == mkda::kMainMenuTask) g_label_next = true;
    g_label_wanted = false;
    mk3d::online::TextDrawBegins();
    __imp__sub_00068E50(ctx, base);
}
