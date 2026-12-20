// Costumes (costumes.h).
#include "game/costumes.h"
#include "game/costumes_maps.h"

#include <process.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#include "app/app.h"
#include "core/log.h"
#include "cpu/x86_ops.h"
#include "game/autopilot.h"
#include "game/events.h"
#include "game/frame.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "mk3d/openhook.h"

X86_EXTERN_FUNC(__imp__sub_00103150);

namespace mkda::costumes {
namespace {

namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

// the costume table (costumes.h): a row per character, the entries of its two costumes and of their other colours
constexpr uint32_t kTable = 0x243B40, kStride = 0x110, kFirst = 0x00, kSecond = 0x30, kFirstColours = 0x60,
                   kSecondColours = 0x70;
// the fighter's shared section's entry (sh_drahmin.sec: his mask's model, Dmask; sh_mavado.sec: Mavado's Hookswords),
// every costume's; the loader reads it right after the fighter's costume lookup (sub_00103250 -> sub_00103230)
constexpr uint32_t kShared = 0x80;
constexpr uint32_t kScorpion = 0, kJax = 1, kShangTsung = 2, kKungLao = 3, kLiMei = 4, kKenshi = 5, kCyrax = 6,
                   kHsuHao = 7, kSonya = 9, kRaiden = 10, kFrost = 11, kQuanChi = 12, kMavado = 13, kJohnnyCage = 14,
                   kKitana = 15, kReptile = 16, kNitara = 17, kDrahmin = 18, kSubZero = 19, kBoRaiCho = 20, kKano = 21;
// the game's logical buttons (frame.h): A and START (the picks), X and Y (square and triangle), LT, WHITE (L1)
constexpr uint32_t kButtonA = 0x40, kButtonStart = 0x800, kButtonSquare = 0x80, kButtonTriangle = 0x10,
                   kButtonLT = 0x4, kButtonL1 = 0x1;
constexpr uint32_t kHandicapOpen = 0x10;  // the costume word: this player's HANDICAP is up (sub_00110BA0, WHITE's)
// the select screen: each player's cursor slot (P1, P2), the grid of slots (a character index each, 0x18 its end)
constexpr uint32_t kSelectCursor[2] = {0x2EA660, 0x2EA65C};
constexpr uint32_t kGrid = 0x273E38, kGridStride = 0x2C, kGridSlots = 32;
// a player's own look of a costume: a Triangle or a Square look, with kLtLook one picked with LT held (kLookBits); both
// bits together the L1 look (L1 with START), which has no other look beside it (Fighter::Other)
constexpr uint32_t kLooks = kThird | kFourth, kLookBits = kLooks | kLtLook, kL1Look = kThird | kFourth;

// --- the looks: palette colours near a hue (and saturated enough) become another hue, saturation and value ---

struct Rule {
    double center, inner, outer, s_min;  // the colours it takes: hue within inner of center, fading out at outer
    double hue, sat, val, s_floor;       // what they become: that hue (below 0 their own), saturation * sat (at least
                                         // s_floor), value * val
    double v_max = 2.0;                  // and only up to this value, fading out 0.15 above it
};

// Raiden's teal (hue 160 to 200, value about 0.15 in the files: the game's lighting brightens it)
constexpr Rule kDeepBlue{185, 35, 60, 0.2, 228, 1.0, 1.3, 0.85};
constexpr Rule kRed{185, 35, 60, 0.2, 356, 1.0, 1.25, 0.85};
// Scorpion: the gold rims of his gear (sc_armor: shoulder pads, the plates on his thighs, knee guards; sc_pads: shin
// and forearm guards) orange
constexpr Rule kScorpionGearOrange{45, 18, 30, 0.3, 30, 1.2, 1.3, 0.9};
// Drahmin: the green of his mask's flat parts (Dflat) ivory (Crimson)
constexpr Rule kIvoryFlat{110, 30, 50, 0.2, 42, 0.3, 1.2, 0.17};
// Reptile's scales black: the teal green of his first costume's other colours, the yellow green of his damaged faces
// (his tan throat, eyes and teeth kept)
constexpr Rule kScalesBlack{110, 50, 65, 0.12, 100, 0.0, 0.3, 0.0};
// his first costume's own colours: their yellow green (hue 45 to 90; the tan throat, 15 to 40, kept)
constexpr Rule kYellowScalesBlack{95, 40, 55, 0.15, 100, 0.0, 0.3, 0.0};
// Nitara: the red of her boots black (Square) or dark purple (Triangle); her wings' brown a deep red (their black ribs
// stay dark), or first their darkest colours, the ribs and edges, purple (Triangle)
constexpr Rule kRedToBlack{355, 25, 40, 0.3, 0, 0.0, 0.45, 0.0};
constexpr Rule kRedToPurple{355, 25, 40, 0.3, 280, 0.6, 0.8, 0.45};
constexpr Rule kWingsRed{25, 30, 45, 0.15, 356, 1.4, 0.95, 0.6};
constexpr Rule kWingRibsPurple{25, 90, 120, -0.1, 282, 1.0, 1.9, 0.5, 0.07};
// Drahmin's mask in Bronze (sh_drahmin.sec's Dmask; kWhiteMaskBase first): its painted markings (every saturated
// colour) black; the greens of its flat parts (Dflat: the dark ones near black, the bright ones white) grey
constexpr Rule kBlackMarkings{0, 180, 180, 0.42, 0, 0.0, 0.12, 0.0};
constexpr Rule kWhiteFlat{110, 30, 50, 0.2, 0, 0.0, 1.2, 0.0};
// Kung Lao's hat band (KL_hat, in his shared section: a gold braid, hue 29 to 41, saturated, value 0.27 to 0.69; the
// crown's darkest browns share its hue, none above value 0.25): blue, then those dark crown colours (blue by then) grey
// again; or the dark yellow of his trousers
constexpr Rule kKungLaoBandBlue{36, 12, 22, 0.35, 226, 1.0, 1.0, 0.8};
constexpr Rule kKungLaoCrownGrey{226, 10, 20, 0.3, 0, 0.0, 1.0, 0.0, 0.12};
constexpr Rule kKungLaoBandYellow{36, 12, 22, 0.35, 38, 1.0, 1.0, 0.9};
// Li Mei: every pink or purple left in her trousers and sash once they are blue (crimson) (the white markings' pink
// shading, the black band's tint, a few texels at the edge of the side panel's trim) a grey of its value: hue 265 to
// 335, fading out at 255 and 345 (the new blue, hue 236 to 246, and crimson, 354 to 356, are outside it)
constexpr Rule kLiMeiPinkToGrey{300, 35, 45, 0.0, 0, 0.0, 1.0, 0.0};
// Kano: red (his edging, the stripes of his trousers, the gem on his harness) cobalt blue, a little lighter (blue looks
// darker than red at the same value)
constexpr Rule kKanoRedToCobalt{0, 25, 40, 0.3, 228, 0.95, 1.5, 0.6};


// every colour OUTSIDE a kept band (hue within inner of center, fading out at outer; saturation and value above s_min
// and v_min, fading over 0.08) becomes that hue and saturation, value * val
struct Except {
    double center, inner, outer, s_min, v_min;
    double hue, sat, val;
};
// Drahmin's cloth wraps maroon (Crimson: all of them; his chest's but its logo, gold by then: kCrimsonWrapsKeepGold
// keeps kRampGold's hues) or charcoal (Bronze: the red logo on his chest kept; the arms' wraps keep nothing, s_min
// past 1)
constexpr Except kCrimsonWraps{355, 18, 30, 2.0, 0.12, 352, 0.72, 0.5};
constexpr Except kCrimsonWrapsKeepGold{40, 8, 14, 0.35, 0.12, 352, 0.72, 0.5};
constexpr Except kBronzeCloth{355, 18, 30, 0.35, 0.12, 30, 0.08, 0.28};
constexpr Except kBronzeWraps{355, 18, 30, 2.0, 0.12, 30, 0.08, 0.28};
// Drahmin's mask in Crimson (sh_drahmin.sec's Dmask): its painted markings (every saturated colour: cyan, green,
// yellow, orange, the blue around its teeth, the red of its lips) red; then its pale green ground (little saturated)
// ivory
constexpr Rule kCrimsonMarkings{0, 180, 180, 0.42, 356, 1.0, 0.8, 0.75};
constexpr Except kCrimsonMaskBase{0, 180, 180, 0.5, 0.0, 42, 0.17, 1.05};
// his mask in Bronze: everything but its markings (the pale green ground, the teeth, the spikes) white, before the
// markings turn black (kBlackMarkings)
constexpr Except kWhiteMaskBase{0, 180, 180, 0.42, 0.0, 0, 0.0, 1.25};
// his gold in his white and gold, a wider band (hue 18 to 70, its pale and dark shades too): fewer white specks in it
constexpr Except kKeepGoldWide{44, 26, 34, 0.15, 0.12, 0, 0.0, 0.0};
// Reptile's bronze kept, the grey of his shoulder guards and the clasps beside it near black
constexpr Except kKeepBronze{35, 15, 25, 0.3, 0.1, 0, 0.0, 0.3};
// Sonya's first costume: her olive jacket (hue 73 to 100, saturation about 0.23) a deep green (Forest) or black (its
// patches, other colours, kept); her crop top (light grey, unsaturated) black or a cool light grey, her skin (hue about
// 31, saturated) kept
constexpr Rule kOliveToForest{88, 20, 30, 0.05, 118, 1.0, 1.0, 0.45};
constexpr Rule kOliveToBlack{88, 20, 30, 0.05, 0, 0.0, 0.38, 0.0};
constexpr Except kSonyaTopGrey{30, 15, 25, 0.28, 0.0, 220, 0.05, 0.85};
// her crop top white on her costume one (A; black until 2.0.29, kSonyaTopBlack{30, 15, 25, 0.28, 0.0, 0, 0.0, 0.22})
constexpr Except kSonyaTopWhite{30, 15, 25, 0.28, 0.0, 220, 0.02, 1.45};
// her first costume's other colours' crop top (purple: hue 298 to 314, saturation about 0.8, value 0.14 to 0.46) in
// her Blue jacket's blue (kRampSonyaVestBlue's hue, about 207), as bright as the jacket
constexpr Rule kSonyaPurpleToBlue{306, 25, 45, 0.3, 207, 1.2, 2.3, 0.9};
// Shang Tsung's robe, sashes, belt, boots (and hair) black, his gold (hue 23 to 69, saturated, not too dark) kept
constexpr Except kBlackButGold{46, 23, 26, 0.45, 0.2, 0, 0.0, 0.22};
// every colour black or dark purple (Nitara's jacket)
constexpr Except kAllBlack{0, 180, 180, 2.0, 0.0, 0, 0.0, 0.32};
constexpr Except kAllPurple{0, 180, 180, 2.0, 0.0, 280, 0.58, 0.55};
// every colour kept: a Rebuild's whole keep_class as the texture has it (Bo' Rai Cho's fur in Crimson / Black)
constexpr Except kKeepAll{0, 180, 180, -1.0, -1.0, 0, 0.0, 0.0};

// A texture made again by a map of its texels (costumes_maps.h, from its UV layout): each texel of a ramp's class keeps
// its brightness on that ramp of a new palette (64 entries each, 48 with four ramps), each kept texel (255, or a class
// past the ramps) its colour
struct Ramp {
    uint8_t dark[3], light[3];  // B G R as the palette holds them (the game's light makes them brighter)
};
constexpr Ramp kRampBlack{{4, 4, 5}, {58, 54, 50}}, kRampOrange{{0, 24, 70}, {10, 140, 255}},
               kRampGloveRed{{4, 4, 52}, {24, 26, 160}}, kRampWhite{{150, 153, 156}, {246, 248, 250}},
               kRampDeepBlack{{3, 3, 3}, {34, 32, 30}}, kRampGold{{5, 45, 70}, {80, 200, 250}};
// Frost: her gi's deep sapphire (narrow: one even colour; All Black's gi), jet black
constexpr Ramp kRampSapphire{{88, 26, 14}, {122, 40, 21}}, kRampJet{{4, 4, 4}, {44, 42, 40}};
// Jax's first costume's three looks, on its other colours (the grey-blue camouflage). Crimson / Charcoal: the
// camouflage near black with burgundy patches and charcoal ones, a deep red beret, dark gunmetal arms, a dark charcoal
// belt. Navy / Steel: the camouflage charcoal with navy patches and slate-blue ones, a navy beret, brushed silver arms,
// the same belt. Desert / Bronze: the camouflage tan with dark brown patches and sand ones, a tan beret, bronze arms, a
// dark brown belt. Measured in the game against the concept's colours (hue, saturation, value; the right-hand fighter's
// beret is lit about twice as bright as the left-hand one's, so the berets sit between): Crimson's beret 0, 0.74, 0.17
// on the left and 1, 0.78, 0.31 on the right (the concept's 1, 0.72, 0.25), its burgundy patches 358, 0.46, 0.21 (1,
// 0.43, 0.22); Navy's beret 226, 0.47, 0.14 on the left (229, 0.37, 0.17), its camouflage's three colours within 0.03
// of the concept's values; Desert's beret 29, 0.45, 0.47 on the right (30, 0.45, 0.46), its arms 31, 0.52, 0.39 (31,
// 0.56, 0.40), its belt 28, 0.54, 0.20 (22, 0.58, 0.20), its camouflage's three colours within 0.02 of the concept's
// values
constexpr Ramp kRampJaxCamoBlack{{3, 3, 4}, {38, 40, 44}}, kRampJaxBurgundy{{7, 7, 26}, {44, 44, 151}},
               kRampJaxCharcoal{{21, 22, 24}, {72, 76, 84}}, kRampJaxBeretRed{{2, 2, 10}, {20, 22, 110}},
               kRampJaxBeltCharcoal{{12, 12, 13}, {97, 101, 108}}, kRampJaxGunmetal{{8, 8, 8}, {112, 108, 106}},
               kRampJaxNavyCharcoal{{6, 4, 4}, {48, 40, 40}}, kRampJaxNavy{{18, 11, 10}, {112, 80, 70}},
               kRampJaxSlate{{44, 36, 34}, {138, 118, 112}}, kRampJaxBeretNavy{{8, 4, 3}, {80, 53, 46}},
               kRampJaxSteel{{24, 21, 20}, {235, 228, 225}}, kRampJaxTan{{20, 32, 46}, {88, 140, 198}},
               kRampJaxDarkBrown{{7, 12, 20}, {47, 74, 124}}, kRampJaxSand{{39, 59, 80}, {117, 177, 240}},
               kRampJaxBeretTan{{7, 11, 16}, {79, 120, 168}}, kRampJaxBeltBrown{{5, 9, 15}, {60, 92, 144}},
               kRampJaxBronze{{3, 8, 14}, {72, 132, 210}};
// Bo' Rai Cho's Crimson / Black, Navy / Ivory and Jade / Charcoal, the owner's concepts (with the owner's changes of
// 2026-12-05: the top of the trousers, the cloth above the band, black on Crimson / Black and ivory on Navy / Ivory;
// Crimson / Black's band round his waist black):
// - deep crimson: in the game hue 3, saturation 0.60, value 0.15 to 0.25 on his vest and hip panels (the concept's
//   swatch: hue 356, 0.60, 0.20)
// - deep navy: hue 229, saturation 0.34 to 0.40, value 0.12 to 0.18 (the concept's: 229 to 240, 0.29, 0.15)
// - deep jade: hue 99 to 105, saturation 0.33 to 0.36, value 0.12 to 0.20. The concept's green is a little olive
//   (93 to 100 on the figure, 0.3 to 0.4, 0.14 to 0.17). The game's cool light moves a green about 12 towards blue,
//   so the ramp itself is olive.
// - desert tan trousers (Navy / Ivory's, ivory until 2.0.10; the owner, 2026-12-05: "make bo rai chos ivory pants the
//   same desert color that you did for jax"): the base tan of Jax's Desert / Bronze camouflage as the game shows it,
//   the most common colour of his trousers in P1's light, hue 30, saturation 0.47, value 0.38. A ramp only sets the
//   ends a class's own brightness spreads over, so the tan is matched in the game: 2.0.10's ivory, {{63, 99, 135},
//   {157, 199, 227}} (hue 36, 0.46, 0.43 on Bo's trousers in the same light), scaled per channel (R 0.90, G 0.84,
//   B 0.88): his trousers then read hue 31, 0.47, 0.40 there. 2.0.9's ivory was one shade lighter, {{66, 108, 150},
//   {170, 220, 252}}
// - charcoal trousers: a warm dark grey, value 0.09 to 0.13
// - dark brown leather for Navy / Ivory's boots and bracer: hue 28 to 30, saturation 0.47 to 0.50, value 0.10 to 0.14
//   (the concept's: 26, 0.5, 0.16). Its boots one shade darker after 2.0.10 (the owner, 2026-12-05: "could you make
//   his boots one shade darker"): kRampBoBootBrown, the same ramp at 0.9 of its value (its hue and saturation
//   kept); the bracer keeps kRampBoDarkBrown
// - strap brown: the brown of the straps across his chest, for the straps the looks recolour. The band round his
//   waist reads hue 15, saturation 0.66, value 0.21 in it.
constexpr Ramp kRampBoCrimson{{9, 10, 32}, {76, 90, 214}}, kRampBoNavy{{13, 7, 6}, {158, 128, 127}},
               kRampBoJade{{7, 12, 8}, {98, 160, 135}}, kRampBoDesert{{56, 83, 121}, {138, 168, 204}},
               kRampBoCharcoal{{10, 11, 12}, {138, 155, 165}}, kRampBoDarkBrown{{6, 12, 22}, {60, 95, 140}},
               kRampBoStrap{{4, 6, 36}, {44, 70, 120}}, kRampBoBootBrown{{5, 11, 20}, {54, 86, 126}};
// - the brown of the strap over his shoulder, for the band round his waist (the sash) and the band's woven field
//   round his hips (the belt) on both looks after 2.0.16 (the owner, 2026-12-08, with a picture of Navy / Desert's
//   chest: "make the sash brown like in the photo and on both make his belt brown like in this photo like the same
//   color of brown"): that strap reads R G B 59 31 21 to 64 34 23 (hue 16, saturation 0.64, value 0.24) in the picture
//   and in the game. A rebuild spreads each class's own brightness over its ramp and the game lights each part its own
//   way, so each ramp is fitted in the game, side on to the camera as P1: the old ramp scaled per channel by that brown
//   over what the part read there. The belt read 49 26 17 in kRampBoStrap scaled to the sash's texels (too dark), the
//   sash 47 20 14 in kRampBoStrap (the game lights the sash redder, so its texels are a warmer brown than the belt's).
//   Both now read 60 32 21 to 63 35 23 there on both looks (hue 16 to 18, saturation 0.63 to 0.66), the belt's dark,
//   middle and light parts each within 3 of the strap's hue; from the front, in one frame, the belt has the shoulder
//   strap's hue and saturation (17, 0.64), darker in his belly's shadow
// - the boots' brown for Navy / Desert's fur (the owner, 2026-12-08: "on c4 make the color of the fur the same as his
//   boots"): kRampBoBootBrown scaled per channel so the fur's texels' median is the boots' (R G B 55 36 21). In the
//   game, side on, the fur's most common colour is the boots' (36 26 17 against 36 25 16); its lighter strands make
//   its median a little lighter
constexpr Ramp kRampBoBeltBrown{{7, 10, 52}, {75, 113, 176}}, kRampBoSashBrown{{6, 10, 47}, {69, 112, 156}},
               kRampBoFurBrown{{4, 9, 16}, {44, 70, 103}};
// Bo' Rai Cho's Rust / Burgundy / Charcoal (his second costume's TRIANGLE look since 2026-12-14, LT with SQUARE in
// 2.0.18 to 2.0.20, TRIANGLE and LT with START in the owner's rounds before that), the owner's concept with
// its swatches R G B 109 35 14, 71 14 20 and 39 35 32. A rebuild spreads each class's own brightness over its ramp, so
// each is matched in the game to the concept's figure, with the game's own grey fur the measure of the light: each part
// the concept's figure scaled by what the same part of Orange Red / Denim Blue (the owner's concept of 2026-12-08, a
// look deleted in the tenth round) read in the game over its concept's (the rust concept's fur at 0.89 of the orange
// one's brightness), side on as P1:
// - rust red: his vest reads R G B 39 13 6 (hue 13, saturation 0.85, value 0.15; the target 38 13 7)
// - deep burgundy, the sash's until the second round of 2026-12-14: the band round his waist read 37 9 11 (hue 356,
//   0.76, 0.15; the target 36 9 10) on {{3, 3, 27}, {30, 29, 89}}, the strap over his shoulder on
//   {{2, 2, 21}, {19, 18, 69}} and the vest's class 1 on {{11, 12, 52}, {32, 32, 110}}
// Its trousers and boots since 2026-12-14 in Bo' Rai Cho's colours in Deception (until then charcoal black trousers,
// R G B 16 15 13 in the game, with the band's lines and the medallion on his hip in the fur's grey, and the game's own
// boots a touch darker): his main costume there, the red vest with gold designs, in its own colours (boraicho.ssf),
// matched in the game. Each ramp was first fitted to Deception's texels (a least-squares line through their colours,
// each 2% of them by brightness, against the made texels' ramp positions at the same ranks), but Deception's light on
// him is warmer than DA's: the cloth round his legs, texels 97 82 65, reads 72 46 35 on its screen, and boots of the
// same texels read 77 70 59 in DA (hue 37, saturation 0.23, a grey beige). So each ramp's ends were then scaled per
// channel until the part's median colour on DA's screen is the same part's on Deception's, each the mean of the medians
// of a practice run's shots (in DA Player 1 in Mi Zong side on, from behind and fighting; in Deception Player 1 facing
// the camera, from the side and from behind): the boots within 4%, the trousers within 2 of 255 in each channel, the
// laces 15% lighter (thin, they are the least sure to measure). On Deception's screen:
// - his trousers (BRC_thigh, a dark check weave, its texels' median 27 25 20, hue 43, saturation 0.26, value 0.11): on
//   Deception's screen 17 9 6 (hue 17, 0.63, 0.07), a very dark brown; the made texels' median 32 15 9
// - the cloth wrapped round his legs from the knee to the ankle (BRC_legbtm, 97 82 65, hue 32, 0.33, 0.38): 72 46 35
//   (hue 17, 0.51, 0.28), a mid brown; made 89 52 39
// - the leather straps that bind it at the knee and the ankle (76 39 20, hue 20, 0.74, 0.30): 71 28 18 (hue 11, 0.75,
//   0.28, the band at his knee facing the camera), a red brown; made 111 40 22
// Since that day's second round (the owner: "take the gold color that's around his jug and make the outline on his
// pants the same color as well as the embroidery on the inside. But keep the inside color brown. Also make his sash the
// same color as his boots") the band round his hips has the jug's gold on its outline, its inner designs and the
// medallion at each hip, which sits on its woven field (kBo2PantsLines' class 3), the field itself staying the
// trousers' brown, and the whole sash has the boots' mid brown: the band round his waist and the strap over his
// shoulder (the leather's classes 1 and 2 in kBo2GourdJug), the cloth hanging from the band at the front and the strip
// down his vest (kBo2VestTongue's class 1). Each ramp is fitted in the game, part over target in the same shots (Player
// 1 in Mi Zong, side on and close, from behind and fighting), the mean of the shots' per-channel ratios:
// - the band's gold: on kRampBoJugGold it read 1.04 to 1.13 of the jug's gold from behind (its lines and designs sit a
//   little higher on their class than the jug's, their median at 0.52 of the ramp against 0.49), so kRampBoBandGold is
//   that ramp scaled down: now 1.00 to 1.03 (R G B 93 76 35 beside the jug's 93 76 34)
// - the sash: on kRampBoDeceptionWraps, the boots' ramp, the strap read 1.42 to 1.59 of the boots' leather, the band
//   1.06 to 1.42 and the hanging cloth 0.78 to 0.90 (its texels are among the vest's darkest, at 0.16 of the class, the
//   strip's at 0.36, so kRampBoWrapsVest has a raised dark end; its light end came down from {70, 94, 151} when the
//   belt joined the class, whose brightest 2 % is darker since); on these each reads 0.95 to 1.05 of the boots (the
//   band 53 32 26, the strap 52 32 26 and the cloth 52 32 27 beside the boots' 53 31 25), the strip a little lighter
//   (1.03 to 1.14 while fighting)
constexpr Ramp kRampBoRust{{2, 9, 42}, {37, 61, 160}}, kRampBoDeceptionTrousers{{5, 9, 19}, {17, 28, 56}},
               kRampBoDeceptionWraps{{21, 31, 59}, {79, 98, 154}},
               kRampBoDeceptionStraps{{2, 16, 61}, {60, 86, 204}},
               kRampBoWrapsSash{{17, 25, 50}, {62, 79, 131}}, kRampBoWrapsStrap{{14, 20, 40}, {51, 64, 105}},
               kRampBoWrapsVest{{31, 40, 72}, {64, 86, 139}};
// Shang Tsung's gold, for Bo' Rai Cho's Crimson / Black (the owner, 2026-12-07: "on bo rai cho's red and black ...
// make it so that everything yellow is gold ... the same color as shang tsung's gold"): his first costume's own gold
// (ShangTsungTexture2's trims, Texture1's belt buckle and chest ornament: 10955 texels of hue 30 to 62, saturation
// 0.45 and up), a least-squares line through their colours against their brightness from its 2nd to its 98th
// percentile, as a rebuild spreads a class: hue 40, saturation 0.68, value 0.60 at its middle (his texels there 40,
// 0.70, 0.61; their median 40, 0.75, 0.65), within 0.02 of his texels at a quarter and three quarters
constexpr Ramp kRampShangTsungGold{{6, 38, 71}, {91, 201, 235}};
// Bo' Rai Cho's jugs' gold, the designs and outline of the jug on his second costume's Rust / Burgundy / Charcoal (the
// owner, 2026-12-08: "the designs and the outline make it that same color that's on the costume three right now, that
// yellow", Crimson / Black's): Shang Tsung's gold from a quarter of its way up, its colour at 0.255 the dark end. A
// rebuild spreads a class's own brightness over its ramp: START's gourd's gold and the band's designs in kBo2GourdJug's
// class 3 sat lower on kRampShangTsungGold than the other colours' gold of Crimson / Black's gourd (the bands' median
// at 0.49 of it against 0.62: R G B 151 118 48 against 172 139 58), so the same gold reads 173 139 59 on this ramp
// Rust / Burgundy / Charcoal's band round his hips has it too since 2026-12-14, on its own ramp (kRampBoBandGold, this
// one scaled so both golds read the same in the game)
constexpr Ramp kRampBoJugGold{{28, 80, 113}, {91, 201, 235}}, kRampBoBandGold{{25, 72, 107}, {83, 181, 222}};
// Johnny Cage: a suit's red
constexpr Ramp kRampSuitRed{{8, 8, 72}, {44, 44, 225}};
// Reptile: his gi's deep forest green, his black scales; Nitara: crimson, dark purple (Kazuya's)
constexpr Ramp kRampForest{{4, 14, 3}, {48, 132, 40}}, kRampScales{{3, 3, 3}, {60, 64, 60}},
               kRampCrimson{{10, 4, 55}, {60, 45, 215}}, kRampPurple{{18, 5, 12}, {118, 50, 92}};
// Shang Tsung: a robe's white, mid grey in its folds
constexpr Ramp kRampRobeWhite{{112, 114, 118}, {242, 244, 246}};
// Shang Tsung's second costume: Gold Vest's vest in the belt's gold (the woven band's own colours: the vest's texels'
// mean colour lands on the belt's, RGB 165 119 55 against 175 126 57; hue 40, saturation 0.62 in the game), also Yellow
// Pants' trousers and ropes (the user's: its yellow the shade of Gold Vest's gold; its own rich yellow, hue 48 and
// saturation 0.87 in the game, until then), and his hair black with a sheen (also his cap, its headband and its badge:
// a palette's alpha does not hide a costume's texels, so the cap stays, black like his hair; and the rope closures
// across his chest); black metal (the bracelets, the cap's badge, the hair clip: a little shine kept) and black with
// the weave kept (the belt, the vest's collar, the braid's cuff); the edges of his arm bands in the vest's gold, its
// light half (on the bands' dark texels the whole ramp would make a brown line); Yellow Pants' trousers in the vest's
// gold narrowed (its ramp from 0.25 to 0.70, round the vest's texels' mean at 0.46: the same gold in the game, hue 39,
// saturation 0.6, value 0.4, but the velvet's blotches soft folds; on the whole ramp they were brown stains)
constexpr Ramp kRampShangBeltGold{{8, 48, 100}, {112, 204, 242}}, kRampShangHair{{4, 4, 5}, {78, 76, 74}},
               kRampShangBlackMetal{{4, 4, 4}, {96, 94, 92}}, kRampShangBlack{{4, 4, 4}, {60, 58, 56}},
               kRampShangGoldLine{{40, 110, 160}, {112, 204, 242}}, kRampShangGoldSoft{{34, 88, 136}, {81, 158, 200}};
// Sonya: her jacket in the blue of Nightwolf's trousers in Mortal Kombat 3 (the owner's picture: their median R G B 2 90
// 170, hue 208, saturation 0.99; in the game's light, which takes a third on her shaded side and a tenth on her lit one,
// the cloth's lands on either side of it), the body's a little deeper, as its texels sit higher in their range than the
// sleeves'; its lining's and cuffs' light grey, silver
constexpr Ramp kRampSonyaVestBlue{{170, 94, 0}, {255, 144, 4}}, kRampSonyaSleeveBlue{{182, 102, 0}, {255, 150, 6}};
constexpr Ramp kRampCuffGrey{{88, 88, 90}, {212, 212, 216}}, kRampSilver{{70, 70, 72}, {236, 236, 240}};
// the eagle on Sonya's Blue jacket's back a brighter red than the game's dark red brown
constexpr Ramp kRampSonyaEagleRed{{10, 10, 140}, {60, 60, 255}};
// Kung Lao: his trousers' and sash's matte deep blue and matte dark yellow (the concept's: a royal blue, a golden
// yellow)
constexpr Ramp kRampKungLaoBlue{{38, 7, 4}, {240, 62, 32}}, kRampKungLaoYellow{{0, 62, 118}, {12, 164, 255}};
// Hsu Hao: the concept's red (Johnny Cage's suit red, a little deeper and warmer: the graphic on Black's trousers), the
// Red look's very deep red, Kenshi's Red as the game shows it (the user's: its trousers and cap, hue 357, saturation
// 0.80, value 0.14 to 0.15 in the game beside Kenshi's 0.14; Kenshi's own ramp reads lighter on these trousers), a
// polished silver (dark reflections, white highlights: his thigh band and the strap round it), the Black look's
// trousers as black as his knee pads and boots (the user's: on kRampJet, theirs, the trousers read value 0.09 in the
// game against the knee pads' 0.02 and the boots' 0.035: the trousers' light grey cloth spreads over the whole ramp,
// the black leather keeps to its dark end; neutral, kRampJet's light end is a little blue)
constexpr Ramp kRampHsuHaoRed{{6, 7, 72}, {30, 34, 200}}, kRampHsuHaoDeepRed{{4, 3, 32}, {22, 20, 92}},
               kRampHsuHaoChrome{{52, 52, 54}, {255, 255, 255}}, kRampHsuHaoJet{{2, 2, 2}, {17, 17, 17}};
// Kenshi: Deep Blue's deep blue (hue 230, saturation 0.91, value 0.38 in the game on his plates) and Red's very deep
// red (the user's: hue 357, saturation 0.77, value 0.16 in the game on his plates, half his own costume's red, which
// the look had before), their blindfolds' lighter (the blindfold takes about a quarter of the light his plates do);
// both looks' knee pads and the plate over his crotch jet black with a little shine (they are armour: on kRampJet they
// would be lost in his jet black pants) and black suit (neutral: kRampBlack is a little blue)
constexpr Ramp kRampKenshiDeepBlue{{64, 8, 4}, {220, 64, 24}}, kRampKenshiBlindDeepBlue{{170, 40, 20}, {255, 130, 90}},
               kRampKenshiRed{{5, 4, 40}, {28, 26, 112}}, kRampKenshiBlindRed{{15, 12, 85}, {60, 55, 128}},
               kRampKenshiKneePads{{4, 4, 4}, {84, 82, 80}}, kRampKenshiSuit{{4, 4, 5}, {52, 54, 56}};
// Mavado: Kazuya's deep purple (darker and redder than kRampPurple on his leather; made deeper at the user's word after
// 2.0.5: more saturated and a little darker, its light end no longer lilac) and a deep red (hue 358 in the game; his
// coat's usual texels are its darkest, so a coat ramp's dark end is the colour seen); the emblem's black field (filled
// from the coat around it, then made again with the coat 3 texels around the emblem, smoothed): the part of the coat's
// ramp their brightness takes (0.14 to 0.36 of the way up), so that they meet the coat around them; Purple's red emblem
// (its strokes' shading kept: the game's own red is too dark to show on purple); Purple's trousers' top edge and its
// piping a darker purple (the piping is the brightest there); his silver shoulder armour, boots and buckle black, their
// shine kept
constexpr Ramp kRampMavadoPurple{{41, 2, 39}, {117, 23, 112}}, kRampMavadoRed{{8, 8, 66}, {44, 44, 192}},
               kRampMavadoPurplePatch{{51, 5, 49}, {68, 10, 65}}, kRampMavadoRedPatch{{13, 13, 83}, {21, 21, 112}},
               kRampMavadoEmblemRed{{8, 8, 90}, {50, 50, 230}}, kRampMavadoPurpleEdge{{36, 2, 34}, {84, 12, 80}},
               kRampMavadoMetal{{4, 4, 4}, {110, 108, 106}};
// Li Mei: one deep blue (crimson) on her top, trousers and sash: each texture's ramp puts it where that texture's usual
// cloth texels land (0.7 of the way up the top's, 0.09 up the trousers', 0.8 up the sash's), the top's and the sash's a
// little lighter (the game's light darkens them more than the trousers)
constexpr Ramp kRampLiMeiBlueTop{{66, 14, 18}, {200, 80, 76}}, kRampLiMeiBluePants{{126, 44, 42}, {250, 100, 90}},
               kRampLiMeiBlueSash{{54, 10, 14}, {186, 76, 72}}, kRampLiMeiRedTop{{14, 6, 84}, {62, 48, 236}},
               kRampLiMeiRedPants{{34, 25, 140}, {74, 61, 255}}, kRampLiMeiRedSash{{10, 2, 70}, {58, 44, 218}};
// Cyrax: amber orange, and a yellow warmer than the yellow jacket Jax had until 2.0.8 (the concept's golden yellow:
// the jacket's yellow looked olive on him)
constexpr Ramp kRampCyraxAmber{{0, 32, 118}, {22, 148, 255}}, kRampCyraxYellow{{0, 84, 140}, {34, 208, 255}};
// Kitana: a deep royal blue (her Deep Blue's bodice, shorts, mask and boots)
constexpr Ramp kRampKitanaDeepBlue{{56, 16, 6}, {170, 72, 30}};
// Sub-Zero: Deep Blue's royal blue; his shoulder design in it, its ornaments black (the game's dark ground blue, its
// blue dragon black: from blue to black); Sky Blue's
constexpr Ramp kRampSubZeroDeepBlue{{36, 6, 2}, {190, 40, 10}}, kRampSubZeroDeepBlueDesign{{150, 32, 8}, {10, 6, 5}},
               kRampSubZeroSkyBlue{{64, 28, 4}, {235, 150, 40}}, kRampSubZeroSkyBlueDesign{{200, 120, 30}, {12, 8, 5}};
// Quan Chi: a deep purple (redder than Kazuya's), a deep midnight sapphire blue (his cloth in Blue / Black)
constexpr Ramp kRampQuanChiPurple{{10, 2, 8}, {94, 26, 92}}, kRampQuanChiBlue{{20, 7, 5}, {140, 58, 44}};
// Kano: his skin (its colour fitted to his face's own, over the brightness his filled scalp and jaw take: they meet his
// face without a seam); cobalt blue
constexpr Ramp kRampKanoSkin{{53, 96, 194}, {93, 151, 212}}, kRampKanoCobalt{{40, 8, 4}, {200, 70, 30}};
constexpr uint8_t kKeep = 255;
struct Rebuild {
    const char* texture;
    const char* rename;
    const ClassMap* map;
    const Ramp* ramps[4];
    int ramp_count;
    const Except* keep = nullptr;  // texels of class keep_class whose colour is inside this band keep it
    int keep_class = 0;
    // classes (bit 1 << class) whose texels take the colour of the nearest texel of class fill_from (spreading out from
    // it): their marks gone
    uint32_t fill = 0;
    int fill_from = 0;
    // a ramp class whose texels' brightness is smoothed over a box of its own texels (2 * blur + 1 wide): one even
    // colour with soft shading
    int blur_class = -1;
    int blur = 0;
};

double Clamp(double x) { return x < 0 ? 0 : x > 1 ? 1 : x; }

void RgbToHsv(double r, double g, double b, double& h, double& s, double& v) {
    const double mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b));
    v = mx;
    s = mx <= 0 ? 0.0 : (mx - mn) / mx;
    if (mx == mn) h = 0.0;
    else if (mx == r) h = 60.0 * ((g - b) / (mx - mn));
    else if (mx == g) h = 60.0 * ((b - r) / (mx - mn)) + 120.0;
    else h = 60.0 * ((r - g) / (mx - mn)) + 240.0;
    if (h < 0) h += 360.0;
}

void HsvToRgb(double h, double s, double v, double& r, double& g, double& b) {
    h = std::fmod(h, 360.0);
    const double c = v * s, hp = h / 60.0, x = c * (1 - std::fabs(std::fmod(hp, 2.0) - 1)), m = v - c;
    if (hp < 1) r = c, g = x, b = 0;
    else if (hp < 2) r = x, g = c, b = 0;
    else if (hp < 3) r = 0, g = c, b = x;
    else if (hp < 4) r = 0, g = x, b = c;
    else if (hp < 5) r = x, g = 0, b = c;
    else r = c, g = 0, b = x;
    r += m, g += m, b += m;
}

double HueWeight(double h, double center, double inner, double outer) {
    double d = std::fmod(std::fabs(h - center), 360.0);
    d = std::min(d, 360.0 - d);
    if (d <= inner) return 1.0;
    if (d >= outer) return 0.0;
    return (outer - d) / (outer - inner);
}

uint8_t Byte(double x) { return uint8_t(std::floor(Clamp(x) * 255.0 + 0.5)); }

// one palette entry, B G R A
void Recolour(uint8_t* bgra, const Rule& rule) {
    const double r = bgra[2] / 255.0, g = bgra[1] / 255.0, b = bgra[0] / 255.0;
    double h, s, v;
    RgbToHsv(r, g, b, h, s, v);
    const double w = HueWeight(h, rule.center, rule.inner, rule.outer) * Clamp((s - rule.s_min) / 0.1) *
                     Clamp((rule.v_max + 0.15 - v) / 0.15);
    if (w <= 0) return;
    double nr, ng, nb;
    HsvToRgb(rule.hue < 0 ? h : rule.hue, Clamp(std::max(rule.s_floor, s * rule.sat)), Clamp(v * rule.val), nr, ng, nb);
    bgra[2] = Byte(r + (nr - r) * w);
    bgra[1] = Byte(g + (ng - g) * w);
    bgra[0] = Byte(b + (nb - b) * w);
}

// how far a colour is inside an Except's kept band, 0 to 1
double Kept(const uint8_t* bgra, const Except& e) {
    double h, s, v;
    RgbToHsv(bgra[2] / 255.0, bgra[1] / 255.0, bgra[0] / 255.0, h, s, v);
    return HueWeight(h, e.center, e.inner, e.outer) * Clamp((s - e.s_min) / 0.08 + 0.5) * Clamp((v - e.v_min) / 0.08 + 0.5);
}

void Recolour(uint8_t* bgra, const Except& e) {
    const double r = bgra[2] / 255.0, g = bgra[1] / 255.0, b = bgra[0] / 255.0;
    double h, s, v;
    RgbToHsv(r, g, b, h, s, v);
    const double w = 1.0 - Kept(bgra, e);
    if (w <= 0) return;
    double nr, ng, nb;
    HsvToRgb(e.hue, e.sat, Clamp(v * e.val), nr, ng, nb);
    bgra[2] = Byte(r + (nr - r) * w);
    bgra[1] = Byte(g + (ng - g) * w);
    bgra[0] = Byte(b + (nb - b) * w);
}

// --- the game's files: a .ssf is pieces (" CES" sections among them), a section items (models type 4, textures 3) ---

uint32_t U32(const Bytes& d, size_t at) {
    uint32_t v;
    std::memcpy(&v, d.data() + at, 4);
    return v;
}
void Put32(Bytes& d, size_t at, uint32_t v) { std::memcpy(d.data() + at, &v, 4); }

struct Item {
    uint32_t type, offset, size;
};

// the section at `at` (its items' offsets from there), false when it is not one
bool ReadSection(const Bytes& d, size_t at, size_t size, std::vector<Item>& items) {
    items.clear();
    if (size < 0x18 || at + size > d.size() || std::memcmp(d.data() + at, " CES", 4) != 0) return false;
    const uint32_t n = U32(d, at + 16);
    if (n > 4096 || 0x18 + 12 * size_t(n) > size) return false;
    for (uint32_t i = 0; i < n; i++) {
        const Item it{U32(d, at + 0x18 + 12 * i), U32(d, at + 0x1C + 12 * i), U32(d, at + 0x20 + 12 * i)};
        if (size_t(it.offset) + it.size > size) return false;
        items.push_back(it);
    }
    return true;
}

// a texture: [name length][name][w][h][1][size], then 92 bytes, 256 B G R A palette entries (8 bits a pixel), the
// pixels' size (u32), the pixels (swizzled); no smaller levels
struct Texture {
    size_t palette = 0, pixels = 0;
    uint32_t w = 0, h = 0;
};
bool ReadTexture(const Bytes& d, size_t base, size_t end, Texture& t) {
    const size_t n = d[base];
    const size_t blob = base + 1 + n + 16;
    if (blob + 92 + 1024 + 4 > end || d[blob + 3] != 8) return false;
    t.w = U32(d, base + 1 + n);
    t.h = U32(d, base + 1 + n + 4);
    t.palette = blob + 92;
    t.pixels = t.palette + 1024 + 4;
    return U32(d, t.palette + 1024) == t.w * t.h && t.pixels + size_t(t.w) * t.h <= end;
}
// an unnamed texture by its item number (1 the first), as the select screen's pictures have them
bool FindItem(const Bytes& d, size_t at, const std::vector<Item>& items, size_t number, Texture& t) {
    if (number < 1 || number > items.size() || (items[number - 1].type != 2 && items[number - 1].type != 3)) return false;
    const Item& it = items[number - 1];
    return ReadTexture(d, at + it.offset, at + it.offset + it.size, t);
}
// a texture by its name, or "#13" an unnamed one by its item number (a fighter's damaged faces)
bool FindTexture(const Bytes& d, size_t at, const std::vector<Item>& items, const std::string& name, Texture& t) {
    if (name.size() > 1 && name[0] == '#') return FindItem(d, at, items, size_t(std::atoi(name.c_str() + 1)), t);
    for (const Item& it : items) {
        if (it.type != 3) continue;
        const size_t base = at + it.offset;
        if (d[base] != name.size() || std::memcmp(d.data() + base + 1, name.data(), name.size()) != 0) continue;
        return ReadTexture(d, base, base + it.size, t);
    }
    return false;
}

// a texture's name and every material of the section's models naming it ([u32 padded length][ff ff 00 08][name]),
// the same length; how many it changed
int Rename(Bytes& d, size_t at, const std::vector<Item>& items, const std::string& from, const std::string& to) {
    if (from.size() != to.size()) return 0;
    int count = 0;
    Bytes pat(8 + from.size() + 1, 0);
    const uint32_t padded = uint32_t((from.size() + 4) & ~size_t(3));
    std::memcpy(pat.data(), &padded, 4);
    const uint8_t mark[4] = {0xFF, 0xFF, 0x00, 0x08};
    std::memcpy(pat.data() + 4, mark, 4);
    std::memcpy(pat.data() + 8, from.data(), from.size());
    for (const Item& it : items) {
        const size_t base = at + it.offset;
        if (it.type == 3 && d[base] == from.size() && std::memcmp(d.data() + base + 1, from.data(), from.size()) == 0) {
            std::memcpy(d.data() + base + 1, to.data(), to.size());
            count++;
        } else if (it.type == 4) {
            const auto first = d.begin() + base, last = d.begin() + base + it.size;
            for (auto p = std::search(first, last, pat.begin(), pat.end()); p != last;
                 p = std::search(p + 1, last, pat.begin(), pat.end())) {
                std::memcpy(&*p + 8, to.data(), to.size());
                count++;
            }
        }
    }
    return count;
}

struct Recolouring {
    const char* texture;
    const Rule* rule;               // a hue shift, or (null)
    const char* rename;             // null: it keeps its name (another change of the texture renames it)
    const Except* except = nullptr;  // every colour outside a band
};

// the recolourings in the section at `at`, in order; empty, or what failed
std::string Recolour(Bytes& d, size_t at, size_t size, const std::vector<Recolouring>& changes) {
    std::vector<Item> items;
    if (!ReadSection(d, at, size, items)) return "no section at " + std::to_string(at);
    for (const Recolouring& c : changes) {
        Texture t;
        if (!FindTexture(d, at, items, c.texture, t)) return std::string("no texture ") + c.texture;
        for (int i = 0; i < 256; i++) {
            if (c.rule) Recolour(d.data() + t.palette + 4 * i, *c.rule);
            if (c.except) Recolour(d.data() + t.palette + 4 * i, *c.except);
        }
        if (c.rename && Rename(d, at, items, c.texture, c.rename) < 2)
            return std::string("no material names ") + c.texture;
    }
    return {};
}

// the pixels' order: the bits of x and y interleaved, x first, the longer side's last bits alone
uint32_t Swizzle(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint32_t at = 0, bit = 0;
    for (uint32_t xb = 1, yb = 1; xb < w || yb < h;) {
        if (xb < w) {
            if (x & xb) at |= 1u << bit;
            bit++;
            xb <<= 1;
        }
        if (yb < h) {
            if (y & yb) at |= 1u << bit;
            bit++;
            yb <<= 1;
        }
    }
    return at;
}

double Luminance(const uint8_t* bgra) { return (0.114 * bgra[0] + 0.587 * bgra[1] + 0.299 * bgra[2]) / 255.0; }

// a texture made again by its map: ramp k takes palette per * k to per * k + per - 1 (per: 64, 48 with four ramps),
// each class's texels spread over their own brightness (the class's 2nd to 98th percentile; filled and smoothed first,
// should the Rebuild ask); the kept texels (255, or a class with no ramp) keep their colours, the most used of them in
// the palette's other entries, the rest the nearest of those; empty, or what failed
std::string RebuildTexture(Bytes& d, size_t at, size_t size, const Rebuild& r) {
    std::vector<Item> items;
    if (!ReadSection(d, at, size, items)) return "no section at " + std::to_string(at);
    Texture t;
    if (!FindTexture(d, at, items, r.texture, t)) return std::string("no texture ") + r.texture;
    if (t.w != r.map->w || t.h != r.map->h) return std::string("the map is not the size of ") + r.texture;
    if (r.ramp_count < 1 || r.ramp_count > 4) return std::string("no ramps for ") + r.texture;
    const size_t n = size_t(t.w) * t.h;
    std::vector<uint8_t> of;
    of.reserve(n);
    for (size_t i = 0; i < r.map->count; i++) of.insert(of.end(), r.map->runs[i][1], uint8_t(r.map->runs[i][0]));
    if (of.size() != n) return std::string("the map does not cover ") + r.texture;
    uint8_t pal[256][4];
    std::memcpy(pal, d.data() + t.palette, sizeof pal);
    double lum[256];
    for (int i = 0; i < 256; i++) lum[i] = Luminance(pal[i]);
    // each texel's colour, in rows as the map has them
    std::vector<uint8_t> idx(n);
    for (uint32_t y = 0; y < t.h; y++)
        for (uint32_t x = 0; x < t.w; x++) idx[size_t(y) * t.w + x] = d[t.pixels + Swizzle(x, y, t.w, t.h)];
    const int k = r.ramp_count, per = k <= 3 ? 64 : 48;
    if (r.fill) {
        // outward from class fill_from, one ring of neighbours at a time
        std::vector<uint32_t> queue;
        for (size_t m = 0; m < n; m++)
            if (of[m] == r.fill_from) queue.push_back(uint32_t(m));
        for (size_t q = 0; q < queue.size(); q++) {
            const uint32_t m = queue[q], x = m % t.w, y = m / t.w;
            const uint32_t next[4] = {x > 0 ? m - 1 : m, x + 1 < t.w ? m + 1 : m, y > 0 ? m - t.w : m,
                                      y + 1 < t.h ? m + t.w : m};
            for (const uint32_t j : next)
                if (j != m && of[j] < 32 && (r.fill >> of[j] & 1)) {
                    of[j] = uint8_t(r.fill_from);
                    idx[j] = idx[m];
                    queue.push_back(j);
                }
        }
    }
    if (r.keep)
        for (size_t m = 0; m < n; m++)
            if (of[m] == r.keep_class && Kept(pal[idx[m]], *r.keep) >= 0.5) of[m] = kKeep;
    // each texel's brightness; a smoothed class's the mean of its own texels around it, rows then columns
    std::vector<double> bright(n);
    for (size_t m = 0; m < n; m++) bright[m] = lum[idx[m]];
    if (r.blur > 0 && r.blur_class >= 0 && r.blur_class < k) {
        const int w = int(t.w), h = int(t.h), b = r.blur;
        std::vector<double> sum(n, 0.0), count(n, 0.0);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                double s = 0, c = 0;
                for (int i = std::max(0, x - b); i <= std::min(w - 1, x + b); i++)
                    if (const size_t j = size_t(y) * w + i; of[j] == r.blur_class) s += bright[j], c += 1;
                sum[size_t(y) * w + x] = s;
                count[size_t(y) * w + x] = c;
            }
        std::vector<double> smooth(bright);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const size_t m = size_t(y) * w + x;
                if (of[m] != r.blur_class) continue;
                double s = 0, c = 0;
                for (int i = std::max(0, y - b); i <= std::min(h - 1, y + b); i++)
                    s += sum[size_t(i) * w + x], c += count[size_t(i) * w + x];
                smooth[m] = s / c;  // the texel itself counts
            }
        bright.swap(smooth);
    }
    double lo[4] = {}, hi[4] = {};
    for (int c = 0; c < k; c++) {
        std::vector<double> vals;
        for (size_t m = 0; m < n; m++)
            if (of[m] == c) vals.push_back(bright[m]);
        if (vals.empty()) continue;
        std::sort(vals.begin(), vals.end());
        lo[c] = vals[vals.size() / 50];
        hi[c] = vals[vals.size() - 1 - vals.size() / 50];
    }
    // the kept colours: the most used first (then the lower index), as many as the palette has room for
    uint32_t used[256] = {};
    for (size_t m = 0; m < n; m++)
        if (of[m] >= k) used[idx[m]]++;
    std::vector<int> order;
    for (int i = 0; i < 256; i++)
        if (used[i]) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return used[a] > used[b]; });
    const size_t room = size_t(256 - per * k);
    if (order.size() > room) order.resize(room);
    int new_index[256];
    std::fill(std::begin(new_index), std::end(new_index), -1);
    for (size_t q = 0; q < order.size(); q++) new_index[order[q]] = int(per * k + q);
    auto nearest = [&](int i) {
        int best = -1, best_d = 0;
        for (int j : order) {
            int dist = 0;
            for (int q = 0; q < 3; q++) dist += (int(pal[i][q]) - int(pal[j][q])) * (int(pal[i][q]) - int(pal[j][q]));
            if (best < 0 || dist < best_d || (dist == best_d && j < best)) best = j, best_d = dist;
        }
        return new_index[best];
    };
    for (uint32_t y = 0; y < t.h; y++)
        for (uint32_t x = 0; x < t.w; x++) {
            const size_t m = size_t(y) * t.w + x;
            uint8_t& out = d[t.pixels + Swizzle(x, y, t.w, t.h)];
            if (of[m] >= k) {
                out = uint8_t(new_index[idx[m]] >= 0 ? new_index[idx[m]] : nearest(idx[m]));
            } else {
                const int c = of[m];
                const double v = Clamp((bright[m] - lo[c]) / std::max(1e-6, hi[c] - lo[c]));
                out = uint8_t(per * c + int(std::floor(v * (per - 1) + 0.5)));
            }
        }
    for (int c = 0; c < k; c++)
        for (int q = 0; q < per; q++) {
            uint8_t* e = d.data() + t.palette + 4 * (per * c + q);
            for (int ch = 0; ch < 3; ch++)
                e[ch] = uint8_t(std::floor(r.ramps[c]->dark[ch] +
                                           (r.ramps[c]->light[ch] - r.ramps[c]->dark[ch]) * (q / double(per - 1)) + 0.5));
            e[3] = 255;
        }
    for (size_t q = 0; q < order.size(); q++) std::memcpy(d.data() + t.palette + 4 * (per * k + q), pal[order[q]], 4);
    if (r.rename && Rename(d, at, items, r.texture, r.rename) < 2) return std::string("no material names ") + r.texture;
    return {};
}

// a section's rebuilt textures, then its recolourings; empty, or what failed
std::string Change(Bytes& d, size_t at, size_t size, const std::vector<Rebuild>& rebuild,
                   const std::vector<Recolouring>& recolour) {
    for (const Rebuild& r : rebuild)
        if (std::string why = RebuildTexture(d, at, size, r); !why.empty()) return why;
    return Recolour(d, at, size, recolour);
}

// --- the fighters ---

// a change of one of the costume's two sections in its file (the same sizes: nothing moves)
struct InPlace {
    bool colours;  // the other colours' section, else the costume's own
    std::vector<Rebuild> rebuild;
    std::vector<Recolouring> recolour;
};

// a look made from one of the costume's sections, put at the end of a copy of its file under the section id of the row
// that shows it (that row's models look for that id): for everyone in that row, or only for a player of the fighter
// there with kMirrorLook, kThird (a Triangle look) or kFourth (a Square look, costumes.h), with kLtLook too for a look
// picked with LT held (LtSquare: Frost's black gi, Scorpion's black gi since 2.0.25, on his second costume, START's;
// Bo' Rai Cho's Rust / Burgundy / Charcoal in 2.0.18 to 2.0.20; LtTriangle: none now), or both bits for one picked with
// L1 and START (L1Start: none now, Scorpion's black gi in 2.0.24). A look moves to another button by its Shown alone
enum class Shown { Always, Mirror, Triangle, Square, LtTriangle, LtSquare, L1Start };
// the costume word's bits a look is shown with (none: Always)
constexpr uint32_t Bits(Shown s) {
    switch (s) {
        case Shown::Mirror: return kMirrorLook;
        case Shown::Triangle: return kThird;
        case Shown::Square: return kFourth;
        case Shown::LtTriangle: return kThird | kLtLook;
        case Shown::LtSquare: return kFourth | kLtLook;
        case Shown::L1Start: return kL1Look;
        default: return 0;
    }
}
// a costume word wears a look shown so: Always, or its player picked it (kLookBits all as the look has them)
bool Wears(uint32_t w, Shown s) {
    if (s == Shown::Always) return true;
    return s == Shown::Mirror ? (w & kMirrorLook) != 0 : (w & kLookBits) == Bits(s);
}
// for the log: the button that picks a look with these bits, and the look's name
const char* Button(uint32_t bits) {
    const bool lt = (bits & kLtLook) != 0;
    if ((bits & kLooks) == kThird) return lt ? "LT+TRIANGLE" : "TRIANGLE";
    if ((bits & kLooks) == kFourth) return lt ? "LT+SQUARE" : "SQUARE";
    if (bits == kL1Look) return "L1+START";
    return "no button";
}
const char* LookName(uint32_t bits) {
    const bool lt = (bits & kLtLook) != 0;
    if ((bits & kLooks) == kThird) return lt ? "LT+Triangle" : "Triangle";
    if ((bits & kLooks) == kFourth) return lt ? "LT+Square" : "Square";
    if (bits == kL1Look) return "L1+START";
    return "no";
}
struct Look {
    bool from_colours;       // the section it starts from: the other colours' (true), else the costume's own
    bool to_colours;         // the row that shows it: the other colours' (true), else the costume's own
    Shown shown;
    const char* entry_name;  // its entry's name (the game's entries have one: "RAYDEN.SEC")
    std::vector<Rebuild> rebuild;       // first
    std::vector<Recolouring> recolour;  // then, in order
    // its own copy of the fighter's shared section (kShared), recoloured, for whoever's costume lookup lands on this
    // look (the copy keeps its section id: the models find it in that player's sections); none when empty
    const char* shared_name = nullptr;
    std::vector<Recolouring> shared;
};

struct Fighter {
    uint32_t character;
    const char* name;  // for the log
    bool second;       // the costume: the first (rows +0x00 and +0x60) or the second (+0x30 and +0x70)
    const char* file;  // its file (artxbox), with both its sections
    std::vector<InPlace> in_place;  // given to the game as `file`
    const char* looks_file;         // the copy of `file` with the looks at its end
    std::vector<Look> looks;
    // from the game's table at the first frame: the costume's two entries (its own, its other colours'), their list
    // (the file's: one for both) and their sections in the file
    uint32_t row = 0, entry[2] = {}, list = 0, off[2] = {}, size[2] = {};
    std::vector<uint32_t> look_entry;  // the looks' entries (guest memory)
    // the shared section (when a look has its own copy): the game's entry, its place in the file; the looks' copies'
    // entries (0: none)
    uint32_t shared_entry = 0, shared_off = 0, shared_size = 0;
    std::vector<uint32_t> look_shared_entry;
    bool ready = false;
    bool HasShared() const {
        return std::any_of(looks.begin(), looks.end(), [](const Look& l) { return !l.shared.empty(); });
    }
    // a look picked with these bits (kThird or kFourth, with kLtLook or not)
    bool Has(uint32_t bits) const {
        return bits && std::any_of(looks.begin(), looks.end(), [&](const Look& l) { return Bits(l.shown) == bits; });
    }
    // what the second to pick a look (its bits) wears when the other player has it already: the costume's other look on
    // the same buttons (Square and Triangle, LT+Square and LT+Triangle), or 0, the same look on both: there is no
    // other (the owner, 2026-12-19: "if two people pick costume three it should give the person who picked last costume
    // four and vice versa"; until 2.0.29 two on Bo' Rai Cho's TRIANGLE both wore it)
    uint32_t Other(uint32_t bits) const { return Has(bits ^ kLooks) ? bits ^ kLooks : 0; }
    uint32_t RowAt(bool colours) const {
        return row + (second ? (colours ? kSecondColours : kSecond) : (colours ? kFirstColours : kFirst));
    }
};

// Raiden's first costume, its teal (rd_blue, the cape, the hair's cape) a deeper blue (SQUARE) or red (TRIANGLE)
const std::vector<Recolouring> kRaidenDeepBlue = {
    {"rd_blue", &kDeepBlue, "rb_blue"}, {"rd_cape", &kDeepBlue, "rb_cape"}, {"rd_haircape", &kDeepBlue, "rb_haircape"}};
const std::vector<Recolouring> kRaidenRed = {
    {"rd_blue", &kRed, "r3_blue"}, {"rd_cape", &kRed, "r3_cape"}, {"rd_haircape", &kRed, "r3_haircape"}};
// Scorpion's first costume black with its own gold (SQUARE), or black and orange, his gear's gold rims orange too
// (TRIANGLE)
const std::vector<Rebuild> kScorpionBlackGold = {{"sc_gold", "s3_gold", &kScorpionGold, {&kRampBlack}, 1}};
const std::vector<Rebuild> kScorpionBlackOrange = {
    {"sc_gold", "s4_gold", &kScorpionGold, {&kRampBlack, &kRampOrange}, 2}};
// Scorpion's LT and SQUARE (the owner, 2026-12-15: "make the gi black but keep the embroideries yellow and the outline
// yellow ... the same yellow that Scorpion already has", on his second costume's own colours; on LT and START in
// 2.0.23, in the place of the game's other colours, back there since; on L1 and START in 2.0.24, then the owner,
// 2026-12-17: "make it LT+square"): his second costume's own (START: black trousers)
// with the gi (the vest and the apron) black, its studs as they are, its outline in that gi's own gold: the line
// through its cloth's colours, with the cloth's mean (R G B 150 117 50) where the outline's own weave has its mean. The
// rest as the game has it
constexpr Ramp kRampScorpionGiGold{{25, 80, 119}, {91, 179, 201}};
const std::vector<Rebuild> kScorpionBlackGi = {
    {"ap_alt_skull", "ap_abg_skull", &kScorpion2Gi, {&kRampBlack, &kRampScorpionGiGold}, 2}};
const std::vector<Recolouring> kScorpionGearToOrange = {{"sc_armor", &kScorpionGearOrange, "s4_armor"},
                                                        {"sc_pads", &kScorpionGearOrange, "s4_pads"}};
// Bo' Rai Cho's Rust / Burgundy / Charcoal, the owner's concept (2026-12-08, the second "for costume two"): his second
// costume's TRIANGLE look since 2026-12-14, in the place of Hot Pink / Black, deleted then (the owner: "just get rid of
// the pink skin and put his rust skin in there isntead for triangle"); LT with SQUARE in 2.0.18 to 2.0.20 (2026-12-10:
// "release the update with rust as LT+square"), TRIANGLE and LT with START in the rounds before that. Made from START's
// own colours as the game has them (its green vest and crimson trousers, their gourd copper with orange-gold bands),
// the costume's construction as it is ("keep the original costume construction and assets unchanged"):
// - rust red ("keeping the existing fabric pattern"): his vest, and the jug on his back (the owner's third round,
//   2026-12-08: "do the jug changes for the other costume, add in the gold design like how we currently have for
//   costume three"): its body (the leather's class 0 in kBo2GourdJug)
// - the jugs' gold (kRampBoJugGold, Crimson / Black's gold): the jug's designs and outline, its bands, the ring round
//   its base, the lines round it and the ornament band's circles and spine (the leather's class 3 in kBo2GourdJug);
//   and, since the second round of 2026-12-14 ("take the gold color that's around his jug and make the outline on his
//   pants the same color as well as the embroidery on the inside"), the band round his hips: its outline, its inner
//   designs and the medallion at each hip, which sits on it (kBo2PantsLines' class 3, kRampBoBandGold; the lit weave
//   beside the lines, its class 4, takes the field's brown)
// - his trousers' colour in Deception, a very dark brown (the owner, 2026-12-14: "make the pants and boots the same
//   color as he has it i deecption"; his trousers there have no lines or designs): his trousers, the cloth above the
//   band and the band's woven field ("keep the inside color brown"; kBo2PantsLines' classes 0 to 2), and until the
//   second round its lines and the medallion; until 2026-12-14 charcoal black ("preserving the existing pattern"), the
//   band's lines and the medallion in the fur's grey ("pants outlines and round ornaments: gray to match the fur")
// - the boots' mid brown (the owner, 2026-12-14's second round: "make his sash the same color as his boots"), the whole
//   sash, as the owner asked in the sixth round ("make sure that the whole sash get's changed"): the band round his
//   waist, the strap over his shoulder and across his back and chest, the cloth hanging from the band at the front (the
//   vest's tongue hanging from the ring, the game's brown wood on his other looks: kBo2VestTongue puts it in the class
//   of the vest's front strap, kRampBoWrapsVest) and that front strap, beside the buckles across his chest and round
//   his waist under the sash; deep burgundy until then ("diagonal sash, hanging sash, and waist belt ... matching front
//   and back"); and since 2.0.23 his belt, the buckled straps across his stomach and chest with their tabs (the owner,
//   2026-12-15: "change the belt on this skin and make it the same color as his sash"; kBo2VestTongue's class 1 too)
// - jet black with silver ("boots and wristbands: jet black with silver studs, spikes, and fasteners"): the studded
//   bracer (its studs the game's silver) and the straps round his wrists; his boots too, their wraps and buckles
//   silver, until the owner's eighth round (2026-12-09), then the game's own boots, from the ninth (the same day) to
//   2026-12-14 their brown a touch darker
// - the colours of his lower legs in Deception (2026-12-14), where cloth wrapped from the knee to the ankle and bound
//   with leather straps leaves his feet bare: his boots' leather (the shafts from the knee down and the feet) the
//   cloth's mid brown, the laces wrapped round them (the crossed straps, the strap the buckle fastens and the band) the
//   straps' red brown (kBo2BootLaces); their buckle, the studs on their flaps and their soles as the game has them
// - as they are: the fur ("fur trim: gray": the game's), the gold ("chest badge, buckles, and hanging gourd: gold":
//   the buckles across his chest, the medallion; the gourd on his back the game's, copper with its gold bands and
//   rings, until the third round), the stopper in the jug's mouth and the grey ring at its neck, the strap's buckle
//   and his hair tie (the leather's 255), the plate on the front of his belt, his hair, face and skin
const std::vector<Rebuild> kBoRaiChoRustBurgundy = {
    {.texture = "AltBRC_vest", .rename = "RstBRC_vest", .map = &kBo2VestTongue,
     .ramps = {&kRampBoRust, &kRampBoWrapsVest}, .ramp_count = 2, .fill = 1u << 4, .fill_from = 0},
    {.texture = "AltBRC_pants", .rename = "RstBRC_pants", .map = &kBo2PantsLines,
     .ramps = {&kRampBoDeceptionTrousers, &kRampBoDeceptionTrousers, &kRampBoDeceptionTrousers, &kRampBoBandGold},
     .ramp_count = 4, .fill = 1u << 4, .fill_from = 1},
    {"AltBRC_leather", "RstBRC_leather", &kBo2GourdJug,
     {&kRampBoRust, &kRampBoWrapsSash, &kRampBoWrapsStrap, &kRampBoJugGold}, 4},
    {"AltBRC_belly", "RstBRC_belly", &kBo2Bracer, {&kRampJet}, 1},
    {"AltBRC_boot", "RstBRC_boot", &kBo2BootLaces, {&kRampBoDeceptionWraps, &kRampBoDeceptionStraps}, 2}};
// Bo' Rai Cho's Crimson / Black, the owner's concept, on his second costume, made from its other colours (the game's
// navy vest and purple trousers: their gourd's bands and rings are a yellow gold, the START section's orange; the wraps
// round the boots a greyer tan; the plate on the belt brown, not black). His SQUARE look, as released in 2.0.17 (the
// owner's sixth round, 2026-12-09: "keep teh costuem three that is in the game currently"; Orange Red / Denim Blue, a
// look deleted in the tenth round, in its place from the second round to the fifth):
// - deep crimson: his vest and the gourd on his back (and until 2.0.16 the band's woven field round his hips)
// - the brown of the strap over his shoulder (after 2.0.16, the owner's picture): the band round his waist (the sash,
//   kRampBoSashBrown; jet black from 2026-12-05 until 2.0.16) and the band's woven field round his hips (under its
//   gold lines, kRampBoBeltBrown)
// - jet black: the strap at the front of his vest (the owner, 2026-12-05: "make his strap that goes around his waist
//   black", with the band round his waist until 2.0.16), the top of his trousers (the cloth above the band, at the
//   front, the sides and the back: crimson in the concept, black at the owner's word the same day) and the trousers
//   below the band
// - strap brown: the strap over his shoulder and across his back to the gourd and the one down his chest (the leather's
//   class 2: the strap strips' rows above the waist band's), in the brown of the straps across his chest
// - black leather: his boots, the studded bracer and the straps round his wrists
// - the vest's class 4 is the bare ground two texels round its cloth, filled from the cloth so its edge has no seam
// - Shang Tsung's gold (kRampShangTsungGold; the game's yellow until 2.0.12, the owner, 2026-12-07: "everything yellow
//   is gold"): every yellow part, the maps' gold classes: the vest's ring and buckles, the band's gold lines and the
//   medallion on his hip, the gourd's bands and rings, the back strap's buckle, his hair tie, the wraps round his boots
//   and their buckles
// - as they are: the fur round his neck and shoulders (the vest's class 2, kept whole by kKeepAll, its ramp unused as
//   in 2.0.16: the made vest is 2.0.16's byte for byte. The owner, 2026-12-08, had it black, then: "could you make the
//   fur on the black one back to white": the game's light grey), the straps across his chest, the plate on the front
//   of his belt, the bracer's studs, the gourd's grey neck ring
const std::vector<Rebuild> kBoRaiChoCrimsonBlack = {
    {.texture = "APAltBRC_vest", .rename = "APCrmBRC_vest", .map = &kBo2Vest,
     .ramps = {&kRampBoCrimson, &kRampJet, &kRampJet, &kRampShangTsungGold}, .ramp_count = 4, .keep = &kKeepAll,
     .keep_class = 2, .fill = 1u << 4, .fill_from = 0},
    {"APAltBRC_pants", "APCrmBRC_pants", &kBo2Pants,
     {&kRampJet, &kRampBoBeltBrown, &kRampJet, &kRampShangTsungGold}, 4},
    {"APAltBRC_leather", "APCrmBRC_leather", &kBo2Gourd,
     {&kRampBoCrimson, &kRampBoSashBrown, &kRampBoStrap, &kRampShangTsungGold}, 4},
    {"APAltBRC_boot", "APCrmBRC_boot", &kBo2Boot, {&kRampBlack, &kRampShangTsungGold}, 2},
    {"APAltBRC_belly", "APCrmBRC_belly", &kBo2Bracer, {&kRampBlack}, 1}};
// Bo' Rai Cho's Navy / Ivory, the owner's concept, on his second costume, made from its other colours (its trousers
// desert tan after 2.0.10, so it showed as Navy / Desert; its names here stay Navy / Ivory). His TRIANGLE look until
// 2.0.17; made but not shown after it (Hot Pink / Black in its place in 2.0.18 to 2.0.20, Rust / Burgundy / Charcoal
// since):
// - deep navy: his vest and the gourd (and until 2.0.16 the band's woven field round his hips)
// - desert tan (ivory until 2.0.10): the top of his trousers (the cloth above the band: navy in the concept, ivory at
//   the owner's word, 2026-12-05: "the top of his pants is ivory not the part with the blue and gold") and the trousers
//   below the band
// - strap brown: the vest's front strap and the straps across his back and chest (and until 2.0.16 the band round his
//   waist)
// - the brown of the strap over his shoulder (after 2.0.16, the owner's picture): the band round his waist (the sash,
//   kRampBoSashBrown) and the band's woven field round his hips (under its gold lines, kRampBoBeltBrown)
// - the boots' brown (after 2.0.16, kRampBoFurBrown): the fur round his neck and shoulders (the vest's class 2: grey
//   until 2.0.16. The owner, 2026-12-08: "on c4 make the color of the fur the same as his boots")
// - dark brown leather: the studded bracer and the wrist straps, and one shade darker (after 2.0.10) his boots
// - the gold (the game's yellow: the maps' gold classes are past its ramps) and the rest as they are
const std::vector<Rebuild> kBoRaiChoNavyIvory = {
    {.texture = "APAltBRC_vest", .rename = "APNvyBRC_vest", .map = &kBo2Vest,
     .ramps = {&kRampBoNavy, &kRampBoStrap, &kRampBoFurBrown}, .ramp_count = 3, .fill = 1u << 4, .fill_from = 0},
    {"APAltBRC_pants", "APNvyBRC_pants", &kBo2Pants, {&kRampBoDesert, &kRampBoBeltBrown, &kRampBoDesert}, 3},
    {"APAltBRC_leather", "APNvyBRC_leather", &kBo2Gourd, {&kRampBoNavy, &kRampBoSashBrown, &kRampBoStrap}, 3},
    {"APAltBRC_boot", "APNvyBRC_boot", &kBo2Boot, {&kRampBoBootBrown}, 1},
    {"APAltBRC_belly", "APNvyBRC_belly", &kBo2Bracer, {&kRampBoDarkBrown}, 1}};
// Bo' Rai Cho's Jade / Charcoal, the owner's concept, on his second costume, made from its other colours:
// - deep jade: his vest, the hip panels and the gourd
// - strap brown: the vest's front strap, the band round his waist and the straps across his back and chest
// - charcoal: the trousers below the band
// - black leather: his boots, the studded bracer and the wrist straps
// - the gold (the game's yellow), the fur and the rest as they are
const std::vector<Rebuild> kBoRaiChoJadeCharcoal = {
    {.texture = "APAltBRC_vest", .rename = "APJdeBRC_vest", .map = &kBo2Vest, .ramps = {&kRampBoJade, &kRampBoStrap},
     .ramp_count = 2, .fill = 1u << 4, .fill_from = 0},
    {"APAltBRC_pants", "APJdeBRC_pants", &kBo2Pants, {&kRampBoJade, &kRampBoJade, &kRampBoCharcoal}, 3},
    {"APAltBRC_leather", "APJdeBRC_leather", &kBo2Gourd, {&kRampBoJade, &kRampBoStrap, &kRampBoStrap}, 3},
    {"APAltBRC_boot", "APJdeBRC_boot", &kBo2Boot, {&kRampBlack}, 1},
    {"APAltBRC_belly", "APJdeBRC_belly", &kBo2Bracer, {&kRampBlack}, 1}};

// Jax's Crimson / Charcoal, Navy / Steel and Desert / Bronze, the concept's three, on his first costume's other colours
// (the grey-blue camouflage): the costume's own pieces, only their colours changed. Each recolours the camouflage by
// its tones (its base, its mid and dark patches, its light patches: the pattern is the game's), the beret, the knee
// pads and boots (jet black), the belt, the strap across his chest, the pouches and the bandolier's webbing (its brass
// bullets and the buckle kept) and his cybernetic arms' plates and the backs of his fists (the pistons' rods are drawn
// from the forearm plates, so they go with them). Kept: the black band round his knees, the beret's dark band, the
// arms' black mesh and fingers, the gold rings at his shoulders and wrists, the sole, his shades and the gun on his
// back (Jx_gun, in the shared section). Every texture a look changes is renamed
// Crimson / Charcoal: the camouflage's base near black, its mid and dark patches burgundy, its light patches charcoal;
// a deep red beret; dark gunmetal arms, the pistons' silver end caps kept (the silver joints); a dark charcoal belt
const std::vector<Rebuild> kJaxCrimsonCharcoal = {
    {.texture = "AP_jx_pants", .rename = "CR_jx_pants", .map = &kJax1Pants,
     .ramps = {&kRampJaxCamoBlack, &kRampJaxBurgundy, &kRampJaxBurgundy, &kRampJaxCharcoal}, .ramp_count = 4},
    {"ap_Jx_boot", "cr_Jx_boot", &kJax1Boot, {&kRampJaxBeretRed, &kRampJet, &kRampJet}, 3},
    {.texture = "Jx_belt", .rename = "Cr_belt", .map = &kJax1Belt,
     .ramps = {&kRampJaxBeltCharcoal, &kRampJaxBeltCharcoal, &kRampJaxBeltCharcoal, &kRampJaxBeltCharcoal},
     .ramp_count = 4},
    {"metal_arm", "crmet_arm", &kJax1Arm, {&kRampJaxGunmetal, &kRampJaxGunmetal}, 2}};
// Navy / Steel: the camouflage's base charcoal, its mid and dark patches navy, its light patches slate blue; a navy
// beret; brushed silver arms (the end caps the game's silver); the dark charcoal belt
const std::vector<Rebuild> kJaxNavySteel = {
    {.texture = "AP_jx_pants", .rename = "NV_jx_pants", .map = &kJax1Pants,
     .ramps = {&kRampJaxNavyCharcoal, &kRampJaxNavy, &kRampJaxNavy, &kRampJaxSlate}, .ramp_count = 4},
    {"ap_Jx_boot", "nv_Jx_boot", &kJax1Boot, {&kRampJaxBeretNavy, &kRampJet, &kRampJet}, 3},
    {.texture = "Jx_belt", .rename = "Nv_belt", .map = &kJax1Belt,
     .ramps = {&kRampJaxBeltCharcoal, &kRampJaxBeltCharcoal, &kRampJaxBeltCharcoal, &kRampJaxBeltCharcoal},
     .ramp_count = 4},
    {"metal_arm", "nvmet_arm", &kJax1Arm, {&kRampJaxSteel, &kRampJaxSteel}, 2}};
// Desert / Bronze: the camouflage's base tan, its mid and dark patches dark brown, its light patches sand; a tan beret;
// bronze arms with the pistons' end caps jet black (the dark joints); a dark brown belt
const std::vector<Rebuild> kJaxDesertBronze = {
    {.texture = "AP_jx_pants", .rename = "DS_jx_pants", .map = &kJax1Pants,
     .ramps = {&kRampJaxTan, &kRampJaxDarkBrown, &kRampJaxDarkBrown, &kRampJaxSand}, .ramp_count = 4},
    {"ap_Jx_boot", "ds_Jx_boot", &kJax1Boot, {&kRampJaxBeretTan, &kRampJet, &kRampJet}, 3},
    {.texture = "Jx_belt", .rename = "Ds_belt", .map = &kJax1Belt,
     .ramps = {&kRampJaxBeltBrown, &kRampJaxBeltBrown, &kRampJaxBeltBrown, &kRampJaxBeltBrown}, .ramp_count = 4},
    {"metal_arm", "dsmet_arm", &kJax1Arm, {&kRampJaxBronze, &kRampJaxBronze, &kRampJet}, 3}};

// Johnny Cage's White (SQUARE), the concept's, and Red/Black (TRIANGLE; the concept's Red/Gold until the user made its
// gold black and its bow tie red after 2.0.3), on his second costume's other colours (the white tuxedo): White a white
// jacket and trousers, the whole of its lapels and collar black (out to the lapels' seams and round the back of the
// neck), its trim (pocket slits, buttons) black, a black shirt and a white bow tie; Red/Black a red jacket and
// trousers, the inside of the jacket (the strip along its front edges, from the collar down: gold before) and its trim
// and seams black, a black shirt and a red bow tie (the suit's red). Both keep his sunglasses, hands and shoes
const std::vector<Rebuild> kCageWhite = {
    {"ap_tux_vest", "jw_tux_vest", &kCageVestWhite, {&kRampWhite, &kRampJet, &kRampJet}, 3},
    {"ap_altJC_sleeve", "jw_altJC_sleeve", &kCageSleeve, {&kRampWhite, &kRampWhite, &kRampJet}, 3},
    {"altJC_stuff", "jw_JC_stuff", &kCageShirt, {&kRampJet}, 1},
    {"altJC_pants", "jw_JC_pants", &kCagePants, {&kRampWhite}, 1}};
const std::vector<Rebuild> kCageRedBlack = {
    {"ap_tux_vest", "jr_tux_vest", &kCageVest, {&kRampSuitRed, &kRampJet, &kRampJet}, 3},
    {"ap_altJC_sleeve", "jr_altJC_sleeve", &kCageSleeve, {&kRampSuitRed, &kRampSuitRed, &kRampJet}, 3},
    {"altJC_stuff", "jr_JC_stuff", &kCageShirt, {&kRampJet}, 1},
    {"altJC_pants", "jr_JC_pants", &kCagePants, {&kRampSuitRed}, 1}};

// Drahmin's Bronze (SQUARE): his second costume's other colours (bronze metal already) with the wraps charcoal; his
// banner's border and glyphs keep those colours' red (grey green in 1.0.17 and 1.0.18); a white mask with black
// markings (his green one up to 2.0.0), in its own copy of his shared section (the mask's flat parts, Dflat, in both)
const std::vector<Recolouring> kDrahminBronze = {{"Dchestwrap", nullptr, "Bchestwrap", &kBronzeCloth},
                                                 {"Darmwrap", nullptr, "Barmwrap", &kBronzeWraps},
                                                 {"Dflat", &kWhiteFlat, "Wflat"}};
const std::vector<Recolouring> kDrahminBronzeMask = {
    {"Dmask", nullptr, "Wmask", &kWhiteMaskBase}, {"Wmask", &kBlackMarkings, nullptr}, {"Dflat", &kWhiteFlat, "Wflat"}};
// Drahmin's Crimson (TRIANGLE): his second costume itself (its grey metal) with maroon wraps, the logo on his chest
// gold (the red of its own was lost in the maroon), gold glyphs on his banner (its red border kept), and its own copy of
// his shared section for an ivory mask with red markings
const std::vector<Rebuild> kDrahminCrimsonRebuild = {
    {"Dloincloth", "Cloincloth", &kDrahminBannerGlyphs, {&kRampGold}, 1},
    {"Dchestwrap", "Cchestwrap", &kDrahminChestLogo, {&kRampGold}, 1}};
const std::vector<Recolouring> kDrahminCrimson = {{"Cchestwrap", nullptr, nullptr, &kCrimsonWrapsKeepGold},
                                                  {"Darmwrap", nullptr, "Carmwrap", &kCrimsonWraps},
                                                  {"Dflat", &kIvoryFlat, "Cflat"}};
const std::vector<Recolouring> kDrahminCrimsonMask = {
    {"Dmask", &kCrimsonMarkings, "Cmask"}, {"Cmask", nullptr, nullptr, &kCrimsonMaskBase}, {"Dflat", &kIvoryFlat, "Cflat"}};
// Shang Tsung's black and gold (SQUARE): everything of his outfit that is not gold black, his pants and
// his brown leather gloves all black (kShangHands), made from his first costume; his face (ShangTsungTexture3) untouched
const std::vector<Rebuild> kShangBlackGoldRebuild = {
    {"ShangTsungTexture1", "ShangTsungTexturY1", &kShangHands, {&kRampDeepBlack, &kRampDeepBlack}, 2, &kBlackButGold, 1}};
const std::vector<Recolouring> kShangBlackGold = {{"ShangTsungTexture2", nullptr, "ShangTsungTexturY2", &kBlackButGold}};
// Shang Tsung's white and gold (TRIANGLE): his Square look with its black white: his robe, sashes, sleeves, armour,
// pants, gloves, boots and greaves white (kShangHands, kShangRobe), every gold kept; his hair and face untouched
// Sonya's Blue (SQUARE) and Black (TRIANGLE), on her first costume. Blue (the owner, 2026-12-15, and from 2.0.30
// 2026-12-20: "for the blue costume the back and front of the jacket blue and make the sleves of the jacket white and
// the roll up sleves make it blue then make the inside of her jacket and make it white and amke the shirt blue and tek
// the eagle on the back of her jacket and make it white and the outline of the bird in red and make the red of the bird
// a brighter red"), made from her first costume's other colours, the only ones with the eagle on the jacket's back
// (their jacket white, its sleeves without patches, their crop top purple; all else the same as its own colours): the
// jacket (AP_sb_vest, AP_sb_vest_2) in the blue of Nightwolf's trousers, its sleeves white, its rolled cuffs the
// sleeves' blue (kRampSonyaSleeveBlue), its inside and collar white, the crop top the jacket's blue
// (kSonyaPurpleToBlue), the eagle's body and light feathers white, its dark red brown feathers and black outline a
// brighter red (kRampSonyaEagleRed), its beak and talons yellow as they are; the band at the jacket's hem white, its
// gold buckle kept, and her fingerless gloves white, their studs kept (the owner, the same day: "for the blue one make
// the band on the bottom of jacket where the buckle is and make it white and also make her gloves white"); her brass
// belt, black pants, choker and boots as the game has them. Until 2.0.30 Blue was made from her own colours: blue
// sleeves with her patches, light grey cuffs and lining, her own white crop top, no eagle (until 2.0.23 it was the
// concept's Forest, a deep green jacket and a black top). Black, the concept's: a black jacket, a light grey crop top,
// cuffs and lining, the metal of her belt, pouches and gloves silver, her patches, black pants, fingerless gloves,
// choker and boots kept
// Her first costume's own colours (A): Forest, the concept's (the owner, 2026-12-20: "make sonyas default costume one a
// green jacket with the white inside and green cuffs with a white shirt on the inside", then the same day "also in the
// green on emake the roll up sleves part her cuffs outside of her jacket and make it white"): the jacket's body (vest,
// vest_2) and sleeves (their patches kept) Forest's deep green (kOliveToForest), its rolled cuffs, inside and collar
// white (kRampWhite), her crop top white (kSonyaTopWhite); her brass belt, black pants, fingerless gloves, choker and
// boots kept. In 2.0.29 its sleeves and cuffs were white and its crop top black; in 2.0.24 to 2.0.28 A was the game's
// own with the jacket's inside and rolled cuffs white; until 2.0.23 Forest (a light grey inside and cuffs, a black top)
// was on SQUARE
const std::vector<Rebuild> kSonyaForestRebuild = {
    {"inner_vest", "sfner_vest", &kSonyaInnerVest, {&kRampWhite, &kRampWhite}, 2}};
const std::vector<Recolouring> kSonyaForest = {{"vest", &kOliveToForest, "sfst"},
                                               {"vest_2", &kOliveToForest, "sfst_2"},
                                               {"sleeve", &kOliveToForest, "sfeeve"},
                                               {"torso", nullptr, "sfrso", &kSonyaTopWhite}};
const std::vector<Rebuild> kSonyaBlueRebuild = {
    {"AP_inner_vest", "BL_inner_vest", &kSonyaInnerVest, {&kRampWhite, &kRampSonyaSleeveBlue}, 2},
    {"AP_sb_vest", "BL_sb_vest", &kSonyaJacketEagle, {&kRampSonyaVestBlue, &kRampWhite, &kRampSonyaEagleRed}, 3},
    {"AP_sb_vest_2", "BL_sb_vest_2", &kSonyaJacketEagle2, {&kRampSonyaVestBlue, &kRampWhite, &kRampSonyaEagleRed}, 3},
    {"AP_sb_sleeve", "BL_sb_sleeve", &kSonyaSleeveAll, {&kRampWhite}, 1},
    {"skin", "blkn", &kSonyaGloves, {&kRampWhite}, 1}};
const std::vector<Recolouring> kSonyaBlue = {{"AP_torso", &kSonyaPurpleToBlue, "BL_torso"}};
const std::vector<Rebuild> kSonyaBlackRebuild = {
    {"inner_vest", "skner_vest", &kSonyaInnerVest, {&kRampCuffGrey, &kRampCuffGrey}, 2},
    {"hair", "skir", &kSonyaMetal, {&kRampSilver}, 1}};
const std::vector<Recolouring> kSonyaBlack = {{"vest", &kOliveToBlack, "skst"},
                                              {"vest_2", &kOliveToBlack, "skst_2"},
                                              {"sleeve", &kOliveToBlack, "skeeve"},
                                              {"torso", nullptr, "skrso", &kSonyaTopGrey}};
const std::vector<Rebuild> kShangWhiteGoldRebuild = {
    {"ShangTsungTexture1", "ShangTsungTexturZ1", &kShangHands, {&kRampRobeWhite, &kRampRobeWhite}, 2, &kKeepGoldWide, 1},
    {"ShangTsungTexture2", "ShangTsungTexturZ2", &kShangRobe, {&kRampRobeWhite}, 1, &kKeepGoldWide, 0}};
// Shang Tsung's Gold Vest (SQUARE), the user's, on his second costume, made from its other colours (the game's navy):
// the vest in the belt's gold (smoothed: the velvet's blotches gone), the dragon on its back black like its ropes (the
// user's, after 2.0.3: the game's gold until then), its collar gold as it is; every rope black: the closures across his
// chest (the braid's tip too: the same texels), the rope trims round his armholes and the brown rope trim round his
// neck and down the vest's opening; a black line along the top of the belt; his arm bands edged in the vest's gold; his
// cap (it cannot be removed), its headband and its badge black like his hair, his hair and braid black; the trousers
// jet black with their emblem in its own gold (the dragon in a shield-shaped frame on the outer side of each hip, the
// frame's lines the piping down the front and back of each leg); the belt, the bracelets, the hair clip, the braid's
// cuff, calf wraps and shoes as they are
const std::vector<Rebuild> kShangGoldVest = {
    {.texture = "APAltSTvesthat", .rename = "APGldSTvesthat", .map = &kShang2VestHat,
     .ramps = {&kRampShangBeltGold, &kRampShangHair, &kRampShangHair}, .ramp_count = 3, .blur_class = 0, .blur = 2},
    {"APAltSTpants", "APGldSTpants", &kShang2Pants, {&kRampJet}, 1},
    {"APAltSTgold", "APGldSTgold", &kShang2GoldBlack, {&kRampShangHair, &kRampJet}, 2},
    {"APAltSThair", "APGldSThair", &kShang2Hair, {&kRampShangHair, &kRampShangHair}, 2},
    {"APAltSTlegborder", "APGldSTlegborder", &kShang2Legborder, {&kRampShangHair, &kRampShangGoldLine}, 2}};
// Shang Tsung's Yellow Pants (TRIANGLE), the user's, on his second costume, made from its other colours: every gold
// black (the belt, the bracelets, the vest's collar, the cap's badge, the hair clip, the braid's cuff) but the dragon
// on the vest's back, in the trousers' gold (the user's, after 2.0.3: black until then), the vest and the cap with its
// headband jet black (the cap kept: the user did not mention it); the trousers in Gold Vest's gold (smoothed, narrowed:
// one even gold with soft folds) with their emblem black; every rope that gold: the closures across his chest (the
// braid's tip too: the same texels), the rope trims round his armholes and the brown rope trim round his neck and down
// the vest's opening; a gold line along the top of the belt; his arm bands edged in gold as Gold Vest's are; his calf
// wraps white (the user's, after 2.0.3: their own beige until then); his brown hair and braid and his shoes as they are
const std::vector<Rebuild> kShangYellowPants = {
    {"APAltSTvesthat", "APYelSTvesthat", &kShang2VestHat, {&kRampJet, &kRampJet, &kRampShangBeltGold}, 3},
    {.texture = "APAltSTpants", .rename = "APYelSTpants", .map = &kShang2Pants,
     .ramps = {&kRampShangGoldSoft, &kRampJet}, .ramp_count = 2, .blur_class = 0, .blur = 3},
    {"APAltSTgold", "APYelSTgold", &kShang2GoldYellow,
     {&kRampShangBeltGold, &kRampShangBeltGold, &kRampShangBlackMetal, &kRampShangBlack}, 4},
    {"APAltSThair", "APYelSThair", &kShang2HairClip, {&kRampShangBlackMetal, &kRampJet}, 2},
    {"APAltSTlegborder", "APYelSTlegborder", &kShang2Legborder,
     {&kRampShangBeltGold, &kRampShangGoldLine, &kRampWhite}, 3}};

// Frost's black gi (LT with SQUARE; the owner, 2026-12-15: "make the gi black and make the leg strap black and the
// embroidery on her boots black, that's it, don't change the colour of the designs on her gi", "make the embroidery on
// her gloves black", "make her mask all black and make this LT + square", then "take the same colour blue as her
// embroidery and have it on the top outline of her mask"), on her first costume's own colours: the gi (the straps and
// the front panel), the belt round her leg with its tie, her mask, the lines on her boots and gloves and the light panel
// on each forearm black; a line along the mask's top edge in the blue of the gi's designs (kRampFrostDesign: the middle
// half of their texels, by brightness), the cheeks' only ("get rid of the outline on the nose piece"); those designs and
// the rest as the game has them
constexpr Ramp kRampFrostLine{{2, 2, 2}, {14, 15, 16}}, kRampFrostDesign{{144, 94, 61}, {198, 120, 93}};
const std::vector<Rebuild> kFrostBlackGi = {
    {"FR_belt", "FB_belt", &kFrostBlackBelt, {&kRampBlack, &kRampJet, &kRampDeepBlack, &kRampFrostDesign}, 4},
    {"FR_chest", "FB_chest", &kFrostBlackPanel, {&kRampBlack}, 1},
    {"FR_boot", "FB_boot", &kFrostBlackBoot, {&kRampFrostLine}, 1},
    {"FR_arms", "FB_arms", &kFrostBlackGloves, {&kRampFrostLine, &kRampDeepBlack}, 2}};
// Frost's All Black (Jet Black, SQUARE, the concept's) and Sky Blue (TRIANGLE), both made on her first costume: All
// Black's gi (the straps, the front panel, the mask) one deep sapphire blue, its marks and the Lin Kuei medallion on
// her strap gone (made of the nearest cloth, smoothed); her top, sleeves, gloves, pants and boots jet black; its gloves
// and boots all black (their lines and the forearms' light panels gone) and the belt around her leg and its tie black.
// Sky Blue (the concept's Deep Blue until 2.0.6, made Sub-Zero's sky blue at the user's word) the same with the gi, the
// belt and its tie and the lines of her gloves and boots in Sub-Zero's Sky Blue
const std::vector<Rebuild> kFrostJetBlack = {
    {.texture = "FR_belt", .rename = "FJ_belt", .map = &kFrostBelt,
     .ramps = {&kRampSapphire, &kRampJet, &kRampSapphire, &kRampJet}, .ramp_count = 4, .fill = 1u << 2 | 1u << 4,
     .fill_from = 0, .blur_class = 0, .blur = 4},
    {.texture = "FR_chest", .rename = "FJ_chest", .map = &kFrostChest, .ramps = {&kRampJet, &kRampSapphire},
     .ramp_count = 2, .fill = 1u << 2, .fill_from = 1, .blur_class = 1, .blur = 4},
    {.texture = "FR_arms", .rename = "FJ_arms", .map = &kFrostArms, .ramps = {&kRampJet}, .ramp_count = 1,
     .fill = 1u << 1 | 1u << 2, .fill_from = 0},
    {.texture = "FR_boot", .rename = "FJ_boot", .map = &kFrostBoot, .ramps = {&kRampJet}, .ramp_count = 1,
     .fill = 1u << 1, .fill_from = 0},
    {.texture = "FR_pants", .rename = "FJ_pants", .map = &kFrostPants, .ramps = {&kRampJet}, .ramp_count = 1}};
const std::vector<Rebuild> kFrostSkyBlue = {
    {.texture = "FR_belt", .rename = "FD_belt", .map = &kFrostBelt,
     .ramps = {&kRampSubZeroSkyBlue, &kRampSubZeroSkyBlue, &kRampSubZeroSkyBlue, &kRampSubZeroSkyBlue}, .ramp_count = 4,
     .fill = 1u << 2 | 1u << 4, .fill_from = 0, .blur_class = 0, .blur = 4},
    {.texture = "FR_chest", .rename = "FD_chest", .map = &kFrostChest, .ramps = {&kRampJet, &kRampSubZeroSkyBlue},
     .ramp_count = 2, .fill = 1u << 2, .fill_from = 1, .blur_class = 1, .blur = 4},
    {.texture = "FR_arms", .rename = "FD_arms", .map = &kFrostArms, .ramps = {&kRampJet, &kRampSubZeroSkyBlue},
     .ramp_count = 2, .fill = 1u << 2, .fill_from = 0},
    {.texture = "FR_boot", .rename = "FD_boot", .map = &kFrostBoot, .ramps = {&kRampJet, &kRampSubZeroSkyBlue},
     .ramp_count = 2},
    {.texture = "FR_pants", .rename = "FD_pants", .map = &kFrostPants, .ramps = {&kRampJet}, .ramp_count = 1}};

// Reptile's dark green and black (TRIANGLE; SQUARE in 1.0.21), the concept's, made on his first costume's other colours (the game's teal,
// grey metal): his gi (its front panels, hip panels, wrist guards, knee and shoulder plates) deep forest green, its
// inner shirt, edges and his sash black, his scales black (his damaged faces' too; his tan throat kept), his shin plates
// black; the grey metal (trims, belt medallion) and his black quilted shorts as they are. The maps are his first
// costume's: its other colours have the same layout
const std::vector<Rebuild> kReptileDarkGreenRebuild = {
    {"ap_cloth", "rx_cloth", &kReptileCloth, {&kRampForest, &kRampJet}, 2},
    {"ap_trim", "rx_trim", &kReptileTrim, {&kRampJet, &kRampForest}, 2},
    {"ap_metal_dull", "rx_metal_dull", &kReptileMetal, {&kRampForest, &kRampJet, &kRampScales}, 3}};
const std::vector<Recolouring> kReptileDarkGreen = {
    {"ap_hand_feet", &kScalesBlack, "rx_hand_feet"}, {"ap_arm_chest_tail", &kScalesBlack, "rx_arm_chest_tail"},
    {"ap_neck", &kScalesBlack, "rx_neck"},           {"ap_face", &kScalesBlack, "rx_face"},
    {"#13", &kScalesBlack, nullptr},                 {"#14", &kScalesBlack, nullptr},
    {"#15", &kScalesBlack, nullptr}};
// the same outfit on his first costume's own colours (SQUARE): its gi deep forest green, inner shirt, edges, sash and
// shin plates black, his yellow green scales black (his damaged faces' too; his tan throat kept), the bronze (trims,
// belt medallion) as it is, the grey of his shoulder guards near black
const std::vector<Rebuild> kReptileGoldRebuild = {
    {"cloth", "rpoth", &kReptileCloth, {&kRampForest, &kRampJet}, 2},
    {"trim", "rpim", &kReptileTrim, {&kRampJet, &kRampForest}, 2},
    {"metal_dull", "rptal_dull", &kReptileMetal, {&kRampForest, &kRampJet, &kRampScales}, 3}};
const std::vector<Recolouring> kReptileGold = {
    {"hand_feet", &kYellowScalesBlack, "rpnd_feet"}, {"arm_chest_tail", &kYellowScalesBlack, "rpm_chest_tail"},
    {"neck", &kYellowScalesBlack, "rpck"},           {"face", &kYellowScalesBlack, "rpce"},
    {"#13", &kYellowScalesBlack, nullptr},           {"#14", &kYellowScalesBlack, nullptr},
    {"#15", &kYellowScalesBlack, nullptr},           {"bronze", nullptr, "rponze", &kKeepBronze}};
// Nitara's black and red (SQUARE), the concept's, on her first costume: her jacket and sleeves black (its collar too),
// her top and lower garment crimson, her coat-tails' lining crimson with black edges, her wings deep red with a black
// outline (a band along every edge of their texture; the recolouring after renames it), her boots black with crimson
// cuffs (her choker black); her tights, the brown strap on her thigh and the gold as they are
const std::vector<Rebuild> kNitaraBlackRedRebuild = {
    {"torso_bra", "nbrso_bra", &kNitaraTorso, {&kRampJet, &kRampCrimson}, 2},
    {"vampi_face", "nbmpi_face", &kNitaraFace, {&kRampJet, &kRampCrimson}, 2},
    {"alt_skirt_lining", "nbt_skirt_lining", &kNitaraLining, {&kRampJet, &kRampCrimson}, 2},
    {"legs_tights", "nbgs_tights", &kNitaraLegs, {&kRampCrimson}, 1},
    {"wings", nullptr, &kNitaraWingsOutline, {&kRampJet}, 1}};
const std::vector<Recolouring> kNitaraBlackRed = {{"dress", nullptr, "nbess", &kAllBlack},
                                                  {"hair_shoes", &kRedToBlack, "nbir_shoes"},
                                                  {"wings", &kWingsRed, "nbngs"}};
// Nitara's dark purple and crimson (TRIANGLE), the concept's (Kazuya's purple): her Square look with its black dark
// purple (her jacket and collar, her coat-tails' edges, her boots and choker) and her wings' dark ribs and edges purple
const std::vector<Rebuild> kNitaraPurpleRebuild = {
    {"torso_bra", "ntrso_bra", &kNitaraTorso, {&kRampPurple, &kRampCrimson}, 2},
    {"vampi_face", "ntmpi_face", &kNitaraFace, {&kRampPurple, &kRampCrimson}, 2},
    {"alt_skirt_lining", "ntt_skirt_lining", &kNitaraLining, {&kRampPurple, &kRampCrimson}, 2},
    {"legs_tights", "ntgs_tights", &kNitaraLegs, {&kRampCrimson}, 1}};
const std::vector<Recolouring> kNitaraPurple = {{"dress", nullptr, "ntess", &kAllPurple},
                                                {"hair_shoes", &kRedToPurple, "ntir_shoes"},
                                                {"wings", &kWingRibsPurple, "ntngs"},
                                                {"ntngs", &kWingsRed, nullptr}};

// Kung Lao's Blue (SQUARE) and Dark Yellow (TRIANGLE), the concept's, on his second costume's own colours (teal): Blue
// his trousers and the sash across his chest and back (a strip of the trousers' texture, its gold trims as they are)
// matte deep blue, the gold dragon at his knees gone (made of the nearest cloth, smoothed), his shirt, the gloved
// forearm, the hanging front panel (its gold trims kept), the grey bracer on his bare forearm and his boots' leather
// wraps and straps black, the emblem on his shirt's back gone; Dark Yellow the same with the trousers and sash dark
// yellow and the front panel dark yellow with a black outline inside its gold trims. Both keep his red waist sash and
// ribbons, the gold (shoulder pad, arm bands, trims, the boots' gold) and the rope, and have their own copy of his
// shared section for the band of his hat (blue, or dark yellow), its crown black and its brim silver as they are
const std::vector<Rebuild> kKungLaoBlue = {
    {.texture = "KL_pants", .rename = "KB_pants", .map = &kKungLaoPants, .ramps = {&kRampKungLaoBlue}, .ramp_count = 1,
     .fill = 1u << 1, .fill_from = 0, .blur_class = 0, .blur = 3},
    {.texture = "KL_shirt", .rename = "KB_shirt", .map = &kKungLaoShirt, .ramps = {&kRampJet, &kRampJet, &kRampJet},
     .ramp_count = 3, .fill = 1u << 3, .fill_from = 0},
    {"KL_ribbon", "KB_ribbon", &kKungLaoRibbon, {&kRampJet}, 1},
    {"KL_hair_hat", "KB_hair_hat", &kKungLaoBracer, {&kRampJet}, 1}};
const std::vector<Recolouring> kKungLaoBlueHat = {{"KL_hat", &kKungLaoBandBlue, "KB_hat"},
                                                  {"KB_hat", &kKungLaoCrownGrey, nullptr}};
const std::vector<Rebuild> kKungLaoDarkYellow = {
    {.texture = "KL_pants", .rename = "KY_pants", .map = &kKungLaoPants, .ramps = {&kRampKungLaoYellow},
     .ramp_count = 1, .fill = 1u << 1, .fill_from = 0, .blur_class = 0, .blur = 3},
    {.texture = "KL_shirt", .rename = "KY_shirt", .map = &kKungLaoShirt,
     .ramps = {&kRampJet, &kRampKungLaoYellow, &kRampJet}, .ramp_count = 3, .fill = 1u << 3, .fill_from = 0,
     .blur_class = 1, .blur = 2},
    {"KL_ribbon", "KY_ribbon", &kKungLaoRibbon, {&kRampJet}, 1},
    {"KL_hair_hat", "KY_hair_hat", &kKungLaoBracer, {&kRampJet}, 1}};
const std::vector<Recolouring> kKungLaoDarkYellowHat = {{"KL_hat", &kKungLaoBandYellow, "KY_hat"}};

// Hsu Hao's Red / Black (SQUARE), the concept's, on his first costume, made from its other colours (the maroon ones:
// their trousers' texture is 256 texels square, the own colours' 128): very deep red trousers (the black painted
// between and inside their pieces made of the nearest red, smoothed) with the stripe down each outer seam black, a very
// deep red cap with its visor and piping black and its badge silver (white), the belt, knee pads and boots black, the
// chest harness and its device black; the buckle, the red core, the red rings on the shoulder piece and the belt's red
// loops as they are
const std::vector<Rebuild> kHsuHaoRedBlack = {
    {.texture = "APHH_legs", .rename = "RBHH_legs", .map = &kHsuHaoLegs,
     .ramps = {&kRampHsuHaoDeepRed, &kRampBlack, &kRampJet}, .ramp_count = 3, .fill = 1u << 3, .fill_from = 0,
     .blur_class = 0, .blur = 2},
    {"APHH_hat", "RBHH_hat", &kHsuHaoCap, {&kRampHsuHaoDeepRed, &kRampBlack, &kRampWhite}, 3},
    {"APHH_mech", "RBHH_mech", &kHsuHaoMech, {&kRampBlack}, 1}};
// Hsu Hao's Black / Red (TRIANGLE), the concept's, on his second costume's own colours (light grey trousers): jet black
// trousers, the same jet black as his knee pads and boots (the user's, after 2.0.3: kRampBlack's lighter, bluer black
// until then), the tribal graphic on the front of each thigh red (its other shape, on the outer side and back, gone:
// made of the nearest trousers), the thigh band polished silver and the spiked strap round it too, spikes and all, so
// the whole thing on his thigh is silver all the way round (the strap is drawn with the harness's texture: its shoulder
// piece, the ring round the core and the spikes on his shoulders and back turn silver with it), the belt (its studs
// kept), gloves, knee pads, boots and their light cuffs jet black, the rest of the chest harness black; the buckle and
// the red core as they are
const std::vector<Rebuild> kHsuHaoBlackRed = {
    {.texture = "AltHH_pants", .rename = "BlkHH_pants", .map = &kHsuHaoPants,
     .ramps = {&kRampHsuHaoJet, &kRampHsuHaoRed, &kRampHsuHaoChrome, &kRampJet}, .ramp_count = 4, .fill = 1u << 4,
     .fill_from = 0, .blur_class = 0, .blur = 1},
    {"AltHHmech", "BlkHHmech", &kHsuHaoMech2, {&kRampBlack, &kRampHsuHaoChrome}, 2}};

// Kenshi's Red (SQUARE) and Deep Blue (TRIANGLE), in place of the concept's Gold and Silver (the user's colours, one
// template in two colours), both made on his first costume's own colours (the game's red): his armour plates
// (shoulders, upper arms, forearms) and blindfold the look's colour (made again in Red too, renamed like every look's)
// but the knee pads and the plate over his crotch (the user's, after 2.0.3: the look's colour until then) jet black, a
// white sash with a dragon and an outline (its border strips; their glyphs black) in the colour, his shorts (the seat,
// the front of the hips, the crotch) and the back of his pants (the thighs' and lower legs' backs) in the colour, the
// front of his pants jet black, the pad on his left shoulder in the colour (his right shoulder's round pad black)
// (kKenshiArmorKnees, kKenshiLegsBack, kKenshiStuffPad); his undersuit, gloves, belt and boots black (the game's dark
// grey blue), the mark on the back of each glove and the design on the belt's front flap in the colour, the belt's
// buckles as they are
const std::vector<Rebuild> kKenshiDeepBlue = {
    {"hi-redarmor", "kd-redarmor", &kKenshiArmorKnees,
     {&kRampKenshiDeepBlue, &kRampKenshiKneePads, &kRampKenshiKneePads}, 3},
    {"hi-headband", "kd-headband", &kKenshiHeadband, {&kRampKenshiBlindDeepBlue}, 1},
    {"hi-sash", "kd-sash", &kKenshiSash, {&kRampKenshiDeepBlue, &kRampKenshiDeepBlue, &kRampJet, &kRampWhite}, 4},
    {"hi-legs", "kd-legs", &kKenshiLegsBack,
     {&kRampJet, &kRampKenshiDeepBlue, &kRampKenshiDeepBlue, &kRampKenshiSuit}, 4},
    {"hi-stuff", "kd-stuff", &kKenshiStuffPad, {&kRampKenshiSuit, &kRampKenshiDeepBlue, &kRampKenshiDeepBlue}, 3},
    {"hi-torso", "kd-torso", &kKenshiTorso, {&kRampKenshiSuit}, 1},
    {"hi-underarmor", "kd-underarmor", &kKenshiUnderarmor, {&kRampKenshiSuit}, 1}};
const std::vector<Rebuild> kKenshiRed = {
    {"hi-redarmor", "kr-redarmor", &kKenshiArmorKnees,
     {&kRampKenshiRed, &kRampKenshiKneePads, &kRampKenshiKneePads}, 3},
    {"hi-headband", "kr-headband", &kKenshiHeadband, {&kRampKenshiBlindRed}, 1},
    {"hi-sash", "kr-sash", &kKenshiSash, {&kRampKenshiRed, &kRampKenshiRed, &kRampJet, &kRampWhite}, 4},
    {"hi-legs", "kr-legs", &kKenshiLegsBack, {&kRampJet, &kRampKenshiRed, &kRampKenshiRed, &kRampKenshiSuit}, 4},
    {"hi-stuff", "kr-stuff", &kKenshiStuffPad, {&kRampKenshiSuit, &kRampKenshiRed, &kRampKenshiRed}, 3},
    {"hi-torso", "kr-torso", &kKenshiTorso, {&kRampKenshiSuit}, 1},
    {"hi-underarmor", "kr-underarmor", &kKenshiUnderarmor, {&kRampKenshiSuit}, 1}};

// Mavado's Deep Purple / Black (SQUARE), the concept's, and Deep Red / Black (TRIANGLE, the user's in place of the
// concept's White), both made on his first costume's own colours (black leather, the dark red lining): Purple his coat
// (its body, right sleeve and lapels) and trousers a deep purple, the emblem on the coat's back red, the coat's lining
// dark red as it is; Red his coat deep red, the emblem black, its lining black (all of it: a gradient from black to
// dark red, the coat's inside), his trousers the game's own black leather. Both: the emblem's black field and the seams
// across the coat's back gone (made of the coat around them; then the coat once more, renamed already: round the
// emblem smoothed), his long left glove and chest strap black, his shoulder armour, boots and the strap's buckle black
// metal; the studs and buttons silver as they are; and since 2026-12-09 the grips of his Hookswords black, in each
// look's own copy of his shared section (kMavadoBlackGrips)
const std::vector<Rebuild> kMavadoPurple = {
    {.texture = "mOVRCOAT", .rename = "pOVRCOAT", .map = &kMavadoCoat,
     .ramps = {&kRampMavadoPurple, &kRampBlack, &kRampMavadoEmblemRed}, .ramp_count = 3, .fill = 1u << 5 | 1u << 6,
     .fill_from = 0},
    {.texture = "pOVRCOAT", .rename = nullptr, .map = &kMavadoCoatEmblem, .ramps = {&kRampMavadoPurplePatch},
     .ramp_count = 1, .blur_class = 0, .blur = 3},
    {.texture = "mTUNIC", .rename = "pTUNIC", .map = &kMavadoTunic,
     .ramps = {&kRampMavadoPurple, &kRampMavadoPurpleEdge}, .ramp_count = 2},
    {.texture = "mSTUFF", .rename = "pSTUFF", .map = &kMavadoStuff, .ramps = {&kRampMavadoMetal}, .ramp_count = 1}};
const std::vector<Rebuild> kMavadoRed = {
    {.texture = "mOVRCOAT", .rename = "rOVRCOAT", .map = &kMavadoCoat,
     .ramps = {&kRampMavadoRed, &kRampBlack, &kRampJet}, .ramp_count = 3, .fill = 1u << 5 | 1u << 6, .fill_from = 0},
    {.texture = "rOVRCOAT", .rename = nullptr, .map = &kMavadoCoatEmblem, .ramps = {&kRampMavadoRedPatch},
     .ramp_count = 1, .blur_class = 0, .blur = 3},
    {.texture = "mSTUFF", .rename = "rSTUFF", .map = &kMavadoStuff, .ramps = {&kRampMavadoMetal}, .ramp_count = 1}};
const std::vector<Recolouring> kMavadoRedLining = {{"insidecoat", nullptr, "rnsidecoat", &kAllBlack}};
// Mavado's Hookswords' grips black on both looks (the owner, 2026-12-09: "could you make the grips on his hook swords
// for c3 and c4 black"): the swords are his shared section (sh_mavado.sec, every costume's), so each look has its own
// copy of it (as Drahmin's masks), whoever wears the look gets it, and the game's own costumes keep the game's brown
// grips. In the copy wp_hooksword's wood (its grips, x 0 to 58 and y 0 to 42 of 128: 36 palette entries of hue 15 to
// 25, saturation 0.55 and up, value up to 0.40) a neutral black, value * 0.55 (the wood's lightest 0.22, kRampBlack's
// light end, his long glove's black), its grain kept; the blades' metal (saturation 0.13 and below) and the swords'
// trail as they are. Two near black entries the wood shares with the swords' outlines stay black
constexpr Rule kMavadoGripsBlack{20, 15, 30, 0.25, 0, 0.0, 0.55, 0.0};
const std::vector<Recolouring> kMavadoBlackGrips = {{"wp_hooksword", &kMavadoGripsBlack, "bp_hooksword"}};

// Li Mei's Deep Blue / White (SQUARE) and Deep Red / White (TRIANGLE), the concept's, both made on her first costume's
// own colours: her pink top, purple and magenta trousers and pink waist sash one deep blue (crimson); the white flowers
// on her top white again (their lilac shading gone), the white markings on her trousers (their pink shading gone), her
// white cuffs and neckline, the black side panels and the black bands at the bottom of her trousers as they are
const std::vector<Rebuild> kLiMeiBlueRebuild = {
    {"LM_vest", "LB_vest", &kLiMeiVest, {&kRampLiMeiBlueTop, &kRampWhite}, 2},
    {"LM_pantsfinal", "LB_pantsfinal", &kLiMeiPants, {&kRampLiMeiBluePants}, 1},
    {"LM_chestsash", "LB_chestsash", &kLiMeiSash, {&kRampLiMeiBlueSash}, 1}};
const std::vector<Recolouring> kLiMeiBlue = {{"LB_pantsfinal", &kLiMeiPinkToGrey, nullptr},
                                             {"LB_chestsash", &kLiMeiPinkToGrey, nullptr}};
const std::vector<Rebuild> kLiMeiRedRebuild = {
    {"LM_vest", "LR_vest", &kLiMeiVest, {&kRampLiMeiRedTop, &kRampWhite}, 2},
    {"LM_pantsfinal", "LR_pantsfinal", &kLiMeiPants, {&kRampLiMeiRedPants}, 1},
    {"LM_chestsash", "LR_chestsash", &kLiMeiSash, {&kRampLiMeiRedSash}, 1}};
const std::vector<Recolouring> kLiMeiRed = {{"LR_pantsfinal", &kLiMeiPinkToGrey, nullptr},
                                            {"LR_chestsash", &kLiMeiPinkToGrey, nullptr}};

// Cyrax's Amber Orange / Black (TRIANGLE) and Yellow / Black (SQUARE), the concept's, on his first costume: his
// helmet's dome, chest, collar, the plate on his back, the forearm guards round his wrists, the pelvis' sides, the knee
// pads' panels and the boots' shells (shins and feet) amber orange (yellow); the face plate (his mask), the shoulder
// pads' middles, the segmented stomach and the knee pads' centre strips jet black; his arms, hands, thighs, neck and
// cables (black rubber), the silver (shoulder pads' rims, the boots' top rims, toe bands and soles, the bolts, the
// buckle), the beads, the lights and the red of the belt and boots as they are; his damaged heads (#11 to #13) like
// his head. (The concept had his arms and hands coloured and the guards black: the user turned that round)
const std::vector<Rebuild> kCyraxAmber = {
    {"cyrax_chest", "cyamb_chest", &kCyraxChest, {&kRampCyraxAmber, &kRampJet}, 2},
    {"cyrax_armor", "cyamb_armor", &kCyraxArmor, {&kRampCyraxAmber, &kRampCyraxAmber, &kRampJet}, 3},
    {.texture = "cyrax_silver", .rename = "cyamb_silver", .map = &kCyraxSilver,
     .ramps = {&kRampCyraxAmber, &kRampJet, &kRampCyraxAmber}, .ramp_count = 3, .blur_class = 2, .blur = 1},
    {.texture = "cyrax_head", .rename = "cyamb_head", .map = &kCyraxHead,
     .ramps = {&kRampCyraxAmber, &kRampJet, &kRampCyraxAmber}, .ramp_count = 3, .blur_class = 2, .blur = 2},
    {.texture = "#11", .rename = nullptr, .map = &kCyraxHead, .ramps = {&kRampCyraxAmber, &kRampJet, &kRampCyraxAmber},
     .ramp_count = 3, .blur_class = 2, .blur = 2},
    {.texture = "#12", .rename = nullptr, .map = &kCyraxHead, .ramps = {&kRampCyraxAmber, &kRampJet, &kRampCyraxAmber},
     .ramp_count = 3, .blur_class = 2, .blur = 2},
    {.texture = "#13", .rename = nullptr, .map = &kCyraxHead, .ramps = {&kRampCyraxAmber, &kRampJet, &kRampCyraxAmber},
     .ramp_count = 3, .blur_class = 2, .blur = 2}};
const std::vector<Rebuild> kCyraxYellow = {
    {"cyrax_chest", "cyylw_chest", &kCyraxChest, {&kRampCyraxYellow, &kRampJet}, 2},
    {"cyrax_armor", "cyylw_armor", &kCyraxArmor, {&kRampCyraxYellow, &kRampCyraxYellow, &kRampJet}, 3},
    {.texture = "cyrax_silver", .rename = "cyylw_silver", .map = &kCyraxSilver,
     .ramps = {&kRampCyraxYellow, &kRampJet, &kRampCyraxYellow}, .ramp_count = 3, .blur_class = 2, .blur = 1},
    {.texture = "cyrax_head", .rename = "cyylw_head", .map = &kCyraxHead,
     .ramps = {&kRampCyraxYellow, &kRampJet, &kRampCyraxYellow}, .ramp_count = 3, .blur_class = 2, .blur = 2},
    {.texture = "#11", .rename = nullptr, .map = &kCyraxHead,
     .ramps = {&kRampCyraxYellow, &kRampJet, &kRampCyraxYellow}, .ramp_count = 3, .blur_class = 2, .blur = 2},
    {.texture = "#12", .rename = nullptr, .map = &kCyraxHead,
     .ramps = {&kRampCyraxYellow, &kRampJet, &kRampCyraxYellow}, .ramp_count = 3, .blur_class = 2, .blur = 2},
    {.texture = "#13", .rename = nullptr, .map = &kCyraxHead,
     .ramps = {&kRampCyraxYellow, &kRampJet, &kRampCyraxYellow}, .ramp_count = 3, .blur_class = 2, .blur = 2}};

// Kitana's White / Black (TRIANGLE), the concept's, on her first costume: her bodice's panels, shorts, boots (knee caps
// to heels; their gold trim and rivets kept), mask (its cyan ornament gone, its lower edge black: with the black strap
// of the model's own along its top edge, its black edging), earrings' drops and hair ties white; her stockings, bracers
// and choker (their studs kept) jet black; the black centre panel, lacing, arm bands, belt and gloves as they are. The
// concept's sash tails: her model has none (the long tails at her back are her ponytail)
const std::vector<Rebuild> kKitanaWhite = {
    {"blueStuff", "kwueStuff", &kKitanaBodice, {&kRampWhite}, 1},
    {"blackStuff", "kwackStuff", &kKitanaShorts, {&kRampWhite}, 1},
    {"boots", "kwots", &kKitanaBoots, {&kRampWhite}, 1},
    {.texture = "blueMask", .rename = "kwueMask", .map = &kKitanaMaskEdged, .ramps = {&kRampWhite, &kRampJet},
     .ramp_count = 2, .fill = 1u << 2, .fill_from = 0},
    {"hi-metal", "kw-metal", &kKitanaEarrings, {&kRampWhite}, 1},
    {"hi-hair", "kw-hair", &kKitanaHairTies, {&kRampWhite}, 1},
    {"hi-leather", "kw-leather", &kKitanaLeather, {&kRampJet}, 1}};
// Kitana's Deep Blue / Black (SQUARE), the concept's, on her first costume: her bodice's panels, shorts, boots (their
// gold trim and rivets kept), mask (its cyan ornament gone), earrings' drops and hair ties deep blue; her stockings jet
// black; the black centre panel, lacing, arm bands, belt, gloves and the grey bracers and choker as they are (no sash
// tails: see White)
const std::vector<Rebuild> kKitanaDeepBlue = {
    {"blueStuff", "kdueStuff", &kKitanaBodice, {&kRampKitanaDeepBlue}, 1},
    {"blackStuff", "kdackStuff", &kKitanaShorts, {&kRampKitanaDeepBlue}, 1},
    {"boots", "kdots", &kKitanaBoots, {&kRampKitanaDeepBlue}, 1},
    {.texture = "blueMask", .rename = "kdueMask", .map = &kKitanaMask, .ramps = {&kRampKitanaDeepBlue, &kRampJet},
     .ramp_count = 2, .fill = 1u << 2, .fill_from = 0},
    {"hi-metal", "kd-metal", &kKitanaEarrings, {&kRampKitanaDeepBlue}, 1},
    {"hi-hair", "kd-hair", &kKitanaHairTies, {&kRampKitanaDeepBlue}, 1}};

// Sub-Zero's Deep Blue (SQUARE) and Sky Blue (TRIANGLE, every blue sky blue), the concept's, on his second costume's
// own colours (the blue vest): his hood, gi, trousers and boots black (the vest's blue cloth, the gi's flaps over his
// hips, the panel hanging in front, the wraps of his lower legs); deep blue: the sash from his right shoulder across
// his chest and down his back (the game's black band), the shoulder design at its top (a deep blue band with black
// ornaments, black beside it), the belt, the arm bands (their top and bottom rows black), the knee pads and the bands
// at the tops of his boots, a plate down the front of each shin with two straps round it (mid calf, ankle), the soles,
// the edges of the hanging panel, the mask's sides (its chevroned centre black, its rim as it is). His medallion, the
// kanji plaques, his icy arms and his face as they are
const std::vector<Rebuild> kSubZeroDeepBlueRebuild = {
    {.texture = "altSZ_vest", .rename = "dpbSZ_vest", .map = &kSubZeroVest,
     .ramps = {&kRampJet, &kRampSubZeroDeepBlue, &kRampSubZeroDeepBlueDesign, &kRampSubZeroDeepBlue}, .ramp_count = 4,
     .fill = 1u << 4, .fill_from = 3},
    {"altSZ_cloth", "dpbSZ_cloth", &kSubZeroCloth, {&kRampJet, &kRampSubZeroDeepBlue}, 2},
    {"altSZ_legs", "dpbSZ_legs", &kSubZeroLegs, {&kRampJet, &kRampJet, &kRampSubZeroDeepBlue, &kRampSubZeroDeepBlue},
     4},
    {"altSZ_stuff", "dpbSZ_stuff", &kSubZeroStuff, {&kRampSubZeroDeepBlue, &kRampJet, &kRampSubZeroDeepBlue}, 3},
    {"altSZ_torso", "dpbSZ_torso", &kSubZeroTorso, {&kRampJet, &kRampSubZeroDeepBlue, &kRampJet}, 3}};
const std::vector<Rebuild> kSubZeroSkyBlueRebuild = {
    {.texture = "altSZ_vest", .rename = "skySZ_vest", .map = &kSubZeroVest,
     .ramps = {&kRampJet, &kRampSubZeroSkyBlue, &kRampSubZeroSkyBlueDesign, &kRampSubZeroSkyBlue}, .ramp_count = 4,
     .fill = 1u << 4, .fill_from = 3},
    {"altSZ_cloth", "skySZ_cloth", &kSubZeroCloth, {&kRampJet, &kRampSubZeroSkyBlue}, 2},
    {"altSZ_legs", "skySZ_legs", &kSubZeroLegs, {&kRampJet, &kRampJet, &kRampSubZeroSkyBlue, &kRampSubZeroSkyBlue}, 4},
    {"altSZ_stuff", "skySZ_stuff", &kSubZeroStuff, {&kRampSubZeroSkyBlue, &kRampJet, &kRampSubZeroSkyBlue}, 3},
    {"altSZ_torso", "skySZ_torso", &kSubZeroTorso, {&kRampJet, &kRampSubZeroSkyBlue, &kRampJet}, 3}};

// Quan Chi's Purple / Black (SQUARE), the concept's, on his second costume's own colours (the teal): his shirt and its
// collar, his sleeves and trousers deep purple; his shoulder armour, the strap across his chest, the waist straps, hip
// panels, bracers, knee guards, boots and their straps jet black (the red marks on the armour's lapels gone). His
// medallion and its green gem, the gold of his cuffs and waist straps, the spikes, buckles and studs, his head and
// hands as they are
const std::vector<Rebuild> kQuanChiPurpleRebuild = {
    {"QTORSO", "pcORSO", &kQuanChiCloth, {&kRampQuanChiPurple}, 1},
    {"QARMS", "pcRMS", &kQuanChiCloth, {&kRampQuanChiPurple}, 1},
    {"QPANTS", "pcANTS", &kQuanChiPants, {&kRampQuanChiPurple}, 1},
    {"QLEATHER", "pcEATHER", &kQuanChiLeather, {&kRampJet, &kRampJet}, 2},
    {"QLEGS", "pcEGS", &kQuanChiLegs, {&kRampJet, &kRampJet}, 2},
    {.texture = "QSTUFF", .rename = "pcTUFF", .map = &kQuanChiStuff, .ramps = {&kRampJet, &kRampJet}, .ramp_count = 2,
     .fill = 1u << 3, .fill_from = 0}};
// Quan Chi's Blue / Black (TRIANGLE), on the same costume: the concept's colours the other way round, as the user
// asked: his shirt and collar, sleeves and trousers a deep midnight sapphire blue; his shoulder armour, the strap
// across his chest, the waist straps, hip panels, bracers, knee guards, boots and their straps jet black (the red marks
// on the armour gone). His metal (medallion and green gem, gold cuffs and studs, spikes, buckles), head and hands as
// they are
const std::vector<Rebuild> kQuanChiBlueRebuild = {
    {"QTORSO", "bcORSO", &kQuanChiCloth, {&kRampQuanChiBlue}, 1},
    {"QARMS", "bcRMS", &kQuanChiCloth, {&kRampQuanChiBlue}, 1},
    {"QPANTS", "bcANTS", &kQuanChiPants, {&kRampQuanChiBlue}, 1},
    {"QLEATHER", "bcEATHER", &kQuanChiLeather, {&kRampJet, &kRampJet}, 2},
    {"QLEGS", "bcEGS", &kQuanChiLegs, {&kRampJet, &kRampJet}, 2},
    {.texture = "QSTUFF", .rename = "bcTUFF", .map = &kQuanChiStuff, .ramps = {&kRampJet, &kRampJet}, .ramp_count = 2,
     .fill = 1u << 3, .fill_from = 0}};

// Kano's Red / Black (SQUARE), the concept's, on his second costume's other colours (the black vest with red edging,
// black trousers with a red stripe, as the concept has them): bald and clean-shaven (his hair, the crown of his head
// and his stubble filled from the skin around them and smoothed; his damaged faces' too, their blood kept), the metal
// bands round his boots (under the knee, at the ankle) red. His metal eye plate and red eye, the harness and its red
// gem, the bracers, the belt and its pouches as they are
const std::vector<Rebuild> kKanoRedRebuild = {
    {.texture = "alt_kano_face", .rename = "krd_kano_face", .map = &kKanoFace, .ramps = {&kRampKanoSkin},
     .ramp_count = 1, .fill = 1u << 1 | 1u << 2, .fill_from = 0, .blur_class = 0, .blur = 10},
    {.texture = "#13", .rename = nullptr, .map = &kKanoFace13, .ramps = {&kRampKanoSkin}, .ramp_count = 1,
     .fill = 1u << 1 | 1u << 2, .fill_from = 0, .blur_class = 0, .blur = 10},
    {.texture = "#14", .rename = nullptr, .map = &kKanoFace14, .ramps = {&kRampKanoSkin}, .ramp_count = 1,
     .fill = 1u << 1 | 1u << 2, .fill_from = 0, .blur_class = 0, .blur = 10},
    {.texture = "#15", .rename = nullptr, .map = &kKanoFace15, .ramps = {&kRampKanoSkin}, .ramp_count = 1,
     .fill = 1u << 1 | 1u << 2, .fill_from = 0, .blur_class = 0, .blur = 10},
    {"ap_alt_kano_metal", "kr_alt_kano_metal", &kKanoBootBands, {&kRampGloveRed}, 1}};
// Kano's Blue / Black (TRIANGLE), the concept's: his Red / Black with every red of his outfit cobalt blue (the vest's
// edging, the stripes of his trousers, the gem on his harness, the bands round his boots); bald and clean-shaven; his
// eye stays red
const std::vector<Rebuild> kKanoBlueRebuild = {
    {.texture = "alt_kano_face", .rename = "kbl_kano_face", .map = &kKanoFace, .ramps = {&kRampKanoSkin},
     .ramp_count = 1, .fill = 1u << 1 | 1u << 2, .fill_from = 0, .blur_class = 0, .blur = 10},
    {.texture = "#13", .rename = nullptr, .map = &kKanoFace13, .ramps = {&kRampKanoSkin}, .ramp_count = 1,
     .fill = 1u << 1 | 1u << 2, .fill_from = 0, .blur_class = 0, .blur = 10},
    {.texture = "#14", .rename = nullptr, .map = &kKanoFace14, .ramps = {&kRampKanoSkin}, .ramp_count = 1,
     .fill = 1u << 1 | 1u << 2, .fill_from = 0, .blur_class = 0, .blur = 10},
    {.texture = "#15", .rename = nullptr, .map = &kKanoFace15, .ramps = {&kRampKanoSkin}, .ramp_count = 1,
     .fill = 1u << 1 | 1u << 2, .fill_from = 0, .blur_class = 0, .blur = 10},
    {"ap_alt_kano_metal", "kb_alt_kano_metal", &kKanoBootBands, {&kRampKanoCobalt}, 1}};
const std::vector<Recolouring> kKanoBlueRecolour = {
    {"ap_alt_kano_shirt", &kKanoRedToCobalt, "kb_alt_kano_shirt"},
    {"ap_alt_kano_pants", &kKanoRedToCobalt, "kb_alt_kano_pants"},
    {"alt_kano_bandolier", &kKanoRedToCobalt, "kbl_kano_bandolier"}};

std::vector<Fighter> g_fighters = {
    // SQUARE his first costume in a deeper blue; TRIANGLE red, made from it (his own colours, A, and other colours,
    // LT and A, the game's teal and purple)
    {kRaiden, "RAIDEN", false, "rayden.ssf", {}, "x_rayden.ssf",
     {{false, false, Shown::Square, "RAIDEN_DEEP_BLUE.SEC", {}, kRaidenDeepBlue},
      {false, true, Shown::Square, "RAIDEN_DEEP_BLUE_IN_COLOURS.SEC", {}, kRaidenDeepBlue},
      {false, false, Shown::Triangle, "RAIDEN_RED.SEC", {}, kRaidenRed},
      {false, true, Shown::Triangle, "RAIDEN_RED_IN_COLOURS.SEC", {}, kRaidenRed}}},
    // SQUARE his first costume black with its own gold (his mask, trims and studs as they are, his gear as the game's);
    // TRIANGLE black and orange
    {kScorpion, "SCORPION", false, "scorpion.ssf", {}, "x_scorpion.ssf",
     {{false, false, Shown::Square, "SCORPION_BLACK_GOLD.SEC", kScorpionBlackGold, {}},
      {false, true, Shown::Square, "SCORPION_BLACK_GOLD_IN_COLOURS.SEC", kScorpionBlackGold, {}},
      {false, false, Shown::Triangle, "SCORPION_BLACK_ORANGE.SEC", kScorpionBlackOrange, kScorpionGearToOrange},
      {false, true, Shown::Triangle, "SCORPION_BLACK_ORANGE_IN_COLOURS.SEC", kScorpionBlackOrange,
       kScorpionGearToOrange}}},
    // START and LT with START the game's own (its yellow gi with black or teal trousers); LT with SQUARE START's with
    // the gi black, its outline and studs yellow (on L1 with START in 2.0.24)
    {kScorpion, "SCORPION", true, "alt_scorpion.ssf", {}, "x_scorpion2.ssf",
     {{false, false, Shown::LtSquare, "SCORPION_BLACK_GI.SEC", kScorpionBlackGi, {}},
      {false, true, Shown::LtSquare, "SCORPION_BLACK_GI_IN_COLOURS.SEC", kScorpionBlackGi, {}}}},
    // on his second costume after 2.0.17 (the owner's rounds of 2026-12-08 to 2026-12-14): START and LT with START the
    // game's own, as in 2.0.17 (its green vest and crimson trousers, its navy vest and purple trousers); SQUARE Crimson
    // / Black as in 2.0.17 (the owner's pick of the concept's three, made from its other colours); TRIANGLE Rust /
    // Burgundy / Charcoal, the owner's concept, made from START's own colours as the game has them (its trousers and
    // boots in his colours in Deception: the very dark brown of his trousers there, the mid brown of the cloth wrapped
    // round his lower legs and the red brown of its straps; the outline, inner designs and medallion of the band round
    // his hips in the jug's gold, and the whole sash in the boots' brown). The second to pick a look the other player
    // has gets the other one, as any fighter's (until 2.0.29 two on TRIANGLE both wore it, each in his side's row, as
    // two on LT with SQUARE did when it was there, in 2.0.18 to 2.0.20). He has no look with LT: LT with SQUARE or
    // TRIANGLE gives the plain button's
    // Until 2.0.20 TRIANGLE was Hot Pink / Black, deleted on 2026-12-14 (the owner: "just get rid of the pink skin and
    // put his rust skin in there isntead for triangle ... just take out the pink one"), until 2.0.17 Navy / Desert,
    // made from the other colours (black pants and Scorpion's yellow pants until 2.0.8, Navy / Desert's trousers ivory
    // until 2.0.10, named Navy / Ivory here): kBoRaiChoNavyIvory and Jade / Charcoal, kBoRaiChoJadeCharcoal, made but
    // not shown. 2.0.14 and 2.0.15 had Black / Hot Pink on SQUARE and another Hot Pink / Black on TRIANGLE, made from
    // the other colours. In no release: Orange Red / Denim Blue (SQUARE, START, then LT with START) and a Black / Hot
    // Pink on LT with TRIANGLE, of the rounds before 2.0.18
    {kBoRaiCho, "BO' RAI CHO", true, "alt_drunkenfighter.ssf", {}, "x_drunkenfighter2.ssf",
     {{true, false, Shown::Square, "BO_RAI_CHO_CRIMSON_BLACK.SEC", kBoRaiChoCrimsonBlack, {}},
      {true, true, Shown::Square, "BO_RAI_CHO_CRIMSON_BLACK_IN_COLOURS.SEC", kBoRaiChoCrimsonBlack, {}},
      {false, false, Shown::Triangle, "BO_RAI_CHO_RUST_BURGUNDY.SEC", kBoRaiChoRustBurgundy, {}},
      {false, true, Shown::Triangle, "BO_RAI_CHO_RUST_BURGUNDY_IN_COLOURS.SEC", kBoRaiChoRustBurgundy, {}}}},
    // on his first costume's other colours (the grey-blue camouflage): SQUARE Crimson / Charcoal, TRIANGLE Desert /
    // Bronze (the owner's picks of the concept's three; Navy / Steel, kJaxNavySteel, made but not shown). Until 2.0.8
    // his looks were on his second costume's other colours: SQUARE a yellow jacket with gold gloves, TRIANGLE his red
    // jacket with dark red gloves
    {kJax, "JAX", false, "jax.ssf", {}, "x_jax1.ssf",
     {{true, false, Shown::Square, "JAX_CRIMSON_CHARCOAL.SEC", kJaxCrimsonCharcoal, {}},
      {true, true, Shown::Square, "JAX_CRIMSON_CHARCOAL_IN_COLOURS.SEC", kJaxCrimsonCharcoal, {}},
      {true, false, Shown::Triangle, "JAX_DESERT_BRONZE.SEC", kJaxDesertBronze, {}},
      {true, true, Shown::Triangle, "JAX_DESERT_BRONZE_IN_COLOURS.SEC", kJaxDesertBronze, {}}}},
    // the concept's Bronze and Crimson, on his second costume: SQUARE Bronze (charcoal wraps, his green mask, bronze
    // metal, a red banner), made from its other colours; TRIANGLE Crimson, made from the costume itself, each with its
    // own copy of his shared section (the mask). His skin (Dface, Dtorso) is never touched
    {kDrahmin, "DRAHMIN", true, "alt_drahmin.ssf", {}, "x_drahmin2.ssf",
     {{true, false, Shown::Square, "DRAHMIN_BRONZE.SEC", {}, kDrahminBronze, "DRAHMIN_BRONZE_MASK.SEC",
       kDrahminBronzeMask},
      {true, true, Shown::Square, "DRAHMIN_BRONZE_IN_COLOURS.SEC", {}, kDrahminBronze, "DRAHMIN_BRONZE_MASK_2.SEC",
       kDrahminBronzeMask},
      {false, false, Shown::Triangle, "DRAHMIN_CRIMSON.SEC", kDrahminCrimsonRebuild, kDrahminCrimson,
       "DRAHMIN_CRIMSON_MASK.SEC", kDrahminCrimsonMask},
      {false, true, Shown::Triangle, "DRAHMIN_CRIMSON_IN_COLOURS.SEC", kDrahminCrimsonRebuild, kDrahminCrimson,
       "DRAHMIN_CRIMSON_MASK_2.SEC", kDrahminCrimsonMask}}},
    // SQUARE black and gold, TRIANGLE white and gold, on his first costume
    {kShangTsung, "SHANG TSUNG", false, "shangtsung.ssf", {}, "x_shangtsung.ssf",
     {{false, false, Shown::Square, "SHANG_TSUNG_BLACK_GOLD.SEC", kShangBlackGoldRebuild, kShangBlackGold},
      {false, true, Shown::Square, "SHANG_TSUNG_BLACK_GOLD_IN_COLOURS.SEC", kShangBlackGoldRebuild, kShangBlackGold},
      {false, false, Shown::Triangle, "SHANG_TSUNG_WHITE_GOLD.SEC", kShangWhiteGoldRebuild, {}},
      {false, true, Shown::Triangle, "SHANG_TSUNG_WHITE_GOLD_IN_COLOURS.SEC", kShangWhiteGoldRebuild, {}}}},
    // on his second costume, picked with the plain buttons (the first costume's with LT held, WithLook): SQUARE Gold Vest, TRIANGLE Yellow Pants (made from its other colours,
    // the game's navy)
    {kShangTsung, "SHANG TSUNG", true, "alt_shangtsung.ssf", {}, "x_alt_shangtsung.ssf",
     {{true, false, Shown::Square, "SHANG_TSUNG_GOLD_VEST.SEC", kShangGoldVest, {}},
      {true, true, Shown::Square, "SHANG_TSUNG_GOLD_VEST_IN_COLOURS.SEC", kShangGoldVest, {}},
      {true, false, Shown::Triangle, "SHANG_TSUNG_YELLOW_PANTS.SEC", kShangYellowPants, {}},
      {true, true, Shown::Triangle, "SHANG_TSUNG_YELLOW_PANTS_IN_COLOURS.SEC", kShangYellowPants, {}}}},
    // on his second costume's other colours (the white tuxedo): SQUARE White, TRIANGLE Red/Black (Red/Gold until the
    // user's word after 2.0.3)
    {kJohnnyCage, "JOHNNY CAGE", true, "alt_cage.ssf", {}, "x_cage2.ssf",
     {{true, false, Shown::Square, "JOHNNY_CAGE_WHITE.SEC", kCageWhite, {}},
      {true, true, Shown::Square, "JOHNNY_CAGE_WHITE_IN_COLOURS.SEC", kCageWhite, {}},
      {true, false, Shown::Triangle, "JOHNNY_CAGE_RED_BLACK.SEC", kCageRedBlack, {}},
      {true, true, Shown::Triangle, "JOHNNY_CAGE_RED_BLACK_IN_COLOURS.SEC", kCageRedBlack, {}}}},
    // her first costume's own colours (A) Forest (first: a picked look wins); on her first costume: SQUARE Blue (made
    // from its other colours), TRIANGLE Black
    {kSonya, "SONYA", false, "sonya.ssf", {}, "x_sonya.ssf",
     {{false, false, Shown::Always, "SONYA_FOREST.SEC", kSonyaForestRebuild, kSonyaForest},
      {true, false, Shown::Square, "SONYA_BLUE.SEC", kSonyaBlueRebuild, kSonyaBlue},
      {true, true, Shown::Square, "SONYA_BLUE_IN_COLOURS.SEC", kSonyaBlueRebuild, kSonyaBlue},
      {false, false, Shown::Triangle, "SONYA_BLACK.SEC", kSonyaBlackRebuild, kSonyaBlack},
      {false, true, Shown::Triangle, "SONYA_BLACK_IN_COLOURS.SEC", kSonyaBlackRebuild, kSonyaBlack}}},
    // on her first costume: SQUARE All Black (Jet Black), TRIANGLE Sky Blue (Sub-Zero's, Deep Blue until 2.0.6), LT with
    // SQUARE its own colours with a black gi, leg belt, mask and embroidery (two on it both wear it)
    {kFrost, "FROST", false, "subzerette.ssf", {}, "x_subzerette.ssf",
     {{false, false, Shown::Square, "FROST_JET_BLACK.SEC", kFrostJetBlack, {}},
      {false, true, Shown::Square, "FROST_JET_BLACK_IN_COLOURS.SEC", kFrostJetBlack, {}},
      {false, false, Shown::Triangle, "FROST_SKY_BLUE.SEC", kFrostSkyBlue, {}},
      {false, true, Shown::Triangle, "FROST_SKY_BLUE_IN_COLOURS.SEC", kFrostSkyBlue, {}},
      {false, false, Shown::LtSquare, "FROST_BLACK_GI.SEC", kFrostBlackGi, {}},
      {false, true, Shown::LtSquare, "FROST_BLACK_GI_IN_COLOURS.SEC", kFrostBlackGi, {}}}},
    // dark green and black: SQUARE on his first costume (its gold), TRIANGLE on its other colours (grey metal)
    {kReptile, "REPTILE", false, "reptile.ssf", {}, "x_reptile.ssf",
     {{false, false, Shown::Square, "REPTILE_DARK_GREEN_GOLD.SEC", kReptileGoldRebuild, kReptileGold},
      {false, true, Shown::Square, "REPTILE_DARK_GREEN_GOLD_IN_COLOURS.SEC", kReptileGoldRebuild, kReptileGold},
      {true, false, Shown::Triangle, "REPTILE_DARK_GREEN.SEC", kReptileDarkGreenRebuild, kReptileDarkGreen},
      {true, true, Shown::Triangle, "REPTILE_DARK_GREEN_IN_COLOURS.SEC", kReptileDarkGreenRebuild, kReptileDarkGreen}}},
    // SQUARE black and red, TRIANGLE dark purple and crimson, on her first costume
    {kNitara, "NITARA", false, "vamp_f.ssf", {}, "x_vamp_f.ssf",
     {{false, false, Shown::Square, "NITARA_BLACK_RED.SEC", kNitaraBlackRedRebuild, kNitaraBlackRed},
      {false, true, Shown::Square, "NITARA_BLACK_RED_IN_COLOURS.SEC", kNitaraBlackRedRebuild, kNitaraBlackRed},
      {false, false, Shown::Triangle, "NITARA_PURPLE.SEC", kNitaraPurpleRebuild, kNitaraPurple},
      {false, true, Shown::Triangle, "NITARA_PURPLE_IN_COLOURS.SEC", kNitaraPurpleRebuild, kNitaraPurple}}},
    // on his second costume (its own colours, START): SQUARE Blue, TRIANGLE Dark Yellow, each with its own copy of his
    // shared section (his hat's band)
    {kKungLao, "KUNG LAO", true, "kunglao.ssf", {}, "x_kunglao.ssf",
     {{false, false, Shown::Square, "KUNG_LAO_BLUE.SEC", kKungLaoBlue, {}, "KUNG_LAO_BLUE_HAT.SEC", kKungLaoBlueHat},
      {false, true, Shown::Square, "KUNG_LAO_BLUE_IN_COLOURS.SEC", kKungLaoBlue, {}, "KUNG_LAO_BLUE_HAT_2.SEC",
       kKungLaoBlueHat},
      {false, false, Shown::Triangle, "KUNG_LAO_DARK_YELLOW.SEC", kKungLaoDarkYellow, {},
       "KUNG_LAO_DARK_YELLOW_HAT.SEC", kKungLaoDarkYellowHat},
      {false, true, Shown::Triangle, "KUNG_LAO_DARK_YELLOW_IN_COLOURS.SEC", kKungLaoDarkYellow, {},
       "KUNG_LAO_DARK_YELLOW_HAT_2.SEC", kKungLaoDarkYellowHat}}},
    // the one fighter with each look on a costume of its own (an entry for each, Find): SQUARE Red / Black on his
    // first costume, made from its other colours (LT and A, the game's maroon); TRIANGLE Black / Red on his second,
    // made from its own colours (START, the game's light grey)
    {kHsuHao, "HSU HAO", false, "khan.ssf", {}, "x_khan.ssf",
     {{true, false, Shown::Square, "HSU_HAO_RED.SEC", kHsuHaoRedBlack, {}},
      {true, true, Shown::Square, "HSU_HAO_RED_IN_COLOURS.SEC", kHsuHaoRedBlack, {}}}},
    {kHsuHao, "HSU HAO", true, "alt_khan.ssf", {}, "x_khan2.ssf",
     {{false, false, Shown::Triangle, "HSU_HAO_BLACK.SEC", kHsuHaoBlackRed, {}},
      {false, true, Shown::Triangle, "HSU_HAO_BLACK_IN_COLOURS.SEC", kHsuHaoBlackRed, {}}}},
    // on his first costume, one template in two colours: SQUARE Red, TRIANGLE Deep Blue (the user swapped them after
    // 2.0.3; shorts, the backs of his pants and his left shoulder pad in the colour, the fronts of his pants and his
    // knee pads jet black)
    {kKenshi, "KENSHI", false, "blind.ssf", {}, "x_blind.ssf",
     {{false, false, Shown::Square, "KENSHI_RED.SEC", kKenshiRed, {}},
      {false, true, Shown::Square, "KENSHI_RED_IN_COLOURS.SEC", kKenshiRed, {}},
      {false, false, Shown::Triangle, "KENSHI_DEEP_BLUE.SEC", kKenshiDeepBlue, {}},
      {false, true, Shown::Triangle, "KENSHI_DEEP_BLUE_IN_COLOURS.SEC", kKenshiDeepBlue, {}}}},
    // on his first costume: SQUARE Deep Purple / Black, TRIANGLE Deep Red / Black (the red look's lining black); both
    // with black grips on his Hookswords (2026-12-09), each look with its own copy of his shared section
    {kMavado, "MAVADO", false, "mavado.ssf", {}, "x_mavado.ssf",
     {{false, false, Shown::Square, "MAVADO_PURPLE.SEC", kMavadoPurple, {}, "MAVADO_PURPLE_HOOKSWORDS.SEC",
       kMavadoBlackGrips},
      {false, true, Shown::Square, "MAVADO_PURPLE_IN_COLOURS.SEC", kMavadoPurple, {},
       "MAVADO_PURPLE_HOOKSWORDS_2.SEC", kMavadoBlackGrips},
      {false, false, Shown::Triangle, "MAVADO_RED.SEC", kMavadoRed, kMavadoRedLining, "MAVADO_RED_HOOKSWORDS.SEC",
       kMavadoBlackGrips},
      {false, true, Shown::Triangle, "MAVADO_RED_IN_COLOURS.SEC", kMavadoRed, kMavadoRedLining,
       "MAVADO_RED_HOOKSWORDS_2.SEC", kMavadoBlackGrips}}},
    // on her first costume: SQUARE Deep Blue / White, TRIANGLE Deep Red / White
    {kLiMei, "LI MEI", false, "limei.ssf", {}, "x_limei.ssf",
     {{false, false, Shown::Square, "LI_MEI_BLUE.SEC", kLiMeiBlueRebuild, kLiMeiBlue},
      {false, true, Shown::Square, "LI_MEI_BLUE_IN_COLOURS.SEC", kLiMeiBlueRebuild, kLiMeiBlue},
      {false, false, Shown::Triangle, "LI_MEI_RED.SEC", kLiMeiRedRebuild, kLiMeiRed},
      {false, true, Shown::Triangle, "LI_MEI_RED_IN_COLOURS.SEC", kLiMeiRedRebuild, kLiMeiRed}}},
    // on his first costume: SQUARE Yellow / Black, TRIANGLE Amber Orange / Black (the user swapped them after 2.0.3)
    {kCyrax, "CYRAX", false, "cyrax.ssf", {}, "x_cyrax.ssf",
     {{false, false, Shown::Square, "CYRAX_YELLOW.SEC", kCyraxYellow, {}},
      {false, true, Shown::Square, "CYRAX_YELLOW_IN_COLOURS.SEC", kCyraxYellow, {}},
      {false, false, Shown::Triangle, "CYRAX_AMBER.SEC", kCyraxAmber, {}},
      {false, true, Shown::Triangle, "CYRAX_AMBER_IN_COLOURS.SEC", kCyraxAmber, {}}}},
    // on her first costume (alt_kitana.ssf: her table's first row): SQUARE Deep Blue / Black, TRIANGLE White / Black
    // (the user swapped them after 2.0.3)
    {kKitana, "KITANA", false, "alt_kitana.ssf", {}, "x_kitana.ssf",
     {{false, false, Shown::Square, "KITANA_DEEP_BLUE.SEC", kKitanaDeepBlue, {}},
      {false, true, Shown::Square, "KITANA_DEEP_BLUE_IN_COLOURS.SEC", kKitanaDeepBlue, {}},
      {false, false, Shown::Triangle, "KITANA_WHITE.SEC", kKitanaWhite, {}},
      {false, true, Shown::Triangle, "KITANA_WHITE_IN_COLOURS.SEC", kKitanaWhite, {}}}},
    // the concept's Deep Blue (SQUARE) and Sky Blue (TRIANGLE), on his second costume's own colours (START): a black gi
    // with a blue sash, belt, arm bands, knee pads, straps and soles
    {kSubZero, "SUB-ZERO", true, "alt_subzero.ssf", {}, "x_subzero2.ssf",
     {{false, false, Shown::Square, "SUB_ZERO_DEEP_BLUE.SEC", kSubZeroDeepBlueRebuild, {}},
      {false, true, Shown::Square, "SUB_ZERO_DEEP_BLUE_IN_COLOURS.SEC", kSubZeroDeepBlueRebuild, {}},
      {false, false, Shown::Triangle, "SUB_ZERO_SKY_BLUE.SEC", kSubZeroSkyBlueRebuild, {}},
      {false, true, Shown::Triangle, "SUB_ZERO_SKY_BLUE_IN_COLOURS.SEC", kSubZeroSkyBlueRebuild, {}}}},
    // the concept's Purple / Black (SQUARE) and Blue / Black (TRIANGLE), on his second costume's own colours (START,
    // the teal)
    {kQuanChi, "QUAN CHI", true, "alt_quanchi.ssf", {}, "x_quanchi2.ssf",
     {{false, false, Shown::Square, "QUAN_CHI_PURPLE.SEC", kQuanChiPurpleRebuild, {}},
      {false, true, Shown::Square, "QUAN_CHI_PURPLE_IN_COLOURS.SEC", kQuanChiPurpleRebuild, {}},
      {false, false, Shown::Triangle, "QUAN_CHI_BLUE.SEC", kQuanChiBlueRebuild, {}},
      {false, true, Shown::Triangle, "QUAN_CHI_BLUE_IN_COLOURS.SEC", kQuanChiBlueRebuild, {}}}},
    // the concept's Red / Black (SQUARE) and Blue / Black (TRIANGLE), on his second costume's other colours (LT and
    // START: its black vest with red edging): bald and clean-shaven, the bands of his boots red or cobalt
    {kKano, "KANO", true, "alt_kano.ssf", {}, "x_kano2.ssf",
     {{true, false, Shown::Square, "KANO_RED.SEC", kKanoRedRebuild, {}},
      {true, true, Shown::Square, "KANO_RED_IN_COLOURS.SEC", kKanoRedRebuild, {}},
      {true, false, Shown::Triangle, "KANO_BLUE.SEC", kKanoBlueRebuild, kKanoBlueRecolour},
      {true, true, Shown::Triangle, "KANO_BLUE_IN_COLOURS.SEC", kKanoBlueRebuild, kKanoBlueRecolour}}},
};

struct Served {
    std::string suffix;  // "\ARTXBOX\RAYDEN.SSF"
    std::string host;
};
std::vector<Served> g_served;  // set before g_ready, never after
std::atomic<bool> g_ready{false};

std::string Upper(std::string s) {
    for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// MKDA_ART_DIR=<folder> (development: textures tried out in the game): an artxbox file there stands in for the game's
// or the one made here
const fs::path g_art_dir = [] {
    const char* s = std::getenv("MKDA_ART_DIR");
    return s && *s ? fs::path(s) : fs::path();
}();

bool OpenHook(const std::string& xbox, std::string& host) {
    if (!g_ready.load(std::memory_order_acquire)) return false;
    if (const size_t at = xbox.rfind("\\ARTXBOX\\"); !g_art_dir.empty() && at != std::string::npos) {
        std::error_code ec;
        const fs::path file = g_art_dir / xbox.substr(at + 9);
        if (fs::is_regular_file(file, ec)) {
            host = file.string();
            return true;
        }
    }
    for (const Served& s : g_served)
        if (xbox.size() >= s.suffix.size() &&
            xbox.compare(xbox.size() - s.suffix.size(), s.suffix.size(), s.suffix) == 0) {
            host = s.host;
            return true;
        }
    return false;
}

// the file in ExeDir()\costumes, written only when it differs (two games on one PC make the same bytes)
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

// the costume's two entries, their list (rayden.ssf's: 0x238C20; [0] the file's own entry {name, list, type}, two
// words, then {entry, offset, size} up to {0, 0, 0}) and their sections' places in the file
bool ReadRows(Fighter& f) {
    f.row = kTable + f.character * kStride;
    for (int c = 0; c < 2; c++) f.entry[c] = kernel::R32(f.RowAt(c != 0));
    f.list = f.entry[0] ? kernel::R32(f.entry[0] + 4) : 0;
    if (!f.list || !f.entry[1] || kernel::R32(f.entry[1] + 4) != f.list) return false;
    if (f.HasShared()) f.shared_entry = kernel::R32(f.row + kShared);
    for (int i = 0; i < 64; i++) {
        const uint32_t at = f.list + 12 + 12 * i, entry = kernel::R32(at);
        if (!entry) return f.size[0] && f.size[1] && (!f.HasShared() || f.shared_size);
        for (int c = 0; c < 2; c++)
            if (entry == f.entry[c]) f.off[c] = kernel::R32(at + 4), f.size[c] = kernel::R32(at + 8);
        if (f.shared_entry && entry == f.shared_entry) f.shared_off = kernel::R32(at + 4), f.shared_size = kernel::R32(at + 8);
    }
    return false;
}

size_t Align(size_t n) { return (n + 0x7FF) & ~size_t(0x7FF); }

// the looks' file: the game's file with each look at its end, a copy of the section it starts from under the section
// id of the row that shows it; the game's own sections stay where they are, for the list's other entries
std::string MakeLooks(const Fighter& f, const Bytes& game, Bytes& out, std::vector<uint32_t>& offsets,
                      std::vector<uint32_t>& sizes, std::vector<uint32_t>& shared_offsets,
                      std::vector<uint32_t>& shared_sizes) {
    out = game;
    uint32_t ids[2];
    for (int c = 0; c < 2; c++) {
        ids[c] = kernel::R32(f.RowAt(c != 0) + 4) >> 16;
        if (U32(game, f.off[c] + 12) != ids[c]) return "its section ids are not the table's";
    }
    const uint32_t n = U32(out, 16), looks = uint32_t(f.looks.size());
    uint32_t shared = 0;
    for (const Look& l : f.looks) shared += l.shared.empty() ? 0 : 1;
    if (U32(out, 0) != 0x53454320u || 0x18 + 12 * (n + looks + shared) > U32(out, 0x18 + 4))
        return "no room in the file's list";
    for (uint32_t k = 0; k < looks; k++) {
        const Look& l = f.looks[k];
        const size_t from = f.off[l.from_colours];
        Bytes sec(game.begin() + from, game.begin() + from + f.size[l.from_colours]);
        if (std::string why = Change(sec, 0, sec.size(), l.rebuild, l.recolour); !why.empty()) return why;
        Put32(sec, 12, ids[l.to_colours]);
        const size_t at = Align(out.size());
        out.resize(at + Align(sec.size()), 0);
        std::memcpy(out.data() + at, sec.data(), sec.size());
        offsets.push_back(uint32_t(at));
        sizes.push_back(uint32_t(sec.size()));
        // the file's own list of its pieces names it too
        Put32(out, 0x18 + 12 * (n + k), 6);
        Put32(out, 0x1C + 12 * (n + k), uint32_t(at));
        Put32(out, 0x20 + 12 * (n + k), uint32_t(sec.size()));
    }
    uint32_t added = looks;
    for (uint32_t k = 0; k < looks; k++) {
        const Look& l = f.looks[k];
        shared_offsets.push_back(0);
        shared_sizes.push_back(0);
        if (l.shared.empty()) continue;
        Bytes sec(game.begin() + f.shared_off, game.begin() + f.shared_off + f.shared_size);
        if (std::string why = Recolour(sec, 0, sec.size(), l.shared); !why.empty()) return "shared section: " + why;
        const size_t at = Align(out.size());
        out.resize(at + Align(sec.size()), 0);
        std::memcpy(out.data() + at, sec.data(), sec.size());
        shared_offsets.back() = uint32_t(at);
        shared_sizes.back() = uint32_t(sec.size());
        Put32(out, 0x18 + 12 * (n + added), 6);
        Put32(out, 0x1C + 12 * (n + added), uint32_t(at));
        Put32(out, 0x20 + 12 * (n + added), uint32_t(sec.size()));
        added++;
    }
    Put32(out, 16, n + added);
    Put32(out, 20, uint32_t(out.size()));
    return {};
}

// the looks' entries and file list in guest memory: a copy of the costume's list naming the looks' file, its own
// entries as they are and the looks' after them
bool MakeEntries(Fighter& f, uint32_t& mem, uint32_t end, const std::vector<uint32_t>& offsets,
                 const std::vector<uint32_t>& sizes, const std::vector<uint32_t>& shared_offsets,
                 const std::vector<uint32_t>& shared_sizes) {
    auto take = [&](uint32_t n) {
        const uint32_t at = mem;
        mem += (n + 3) & ~3u;
        return mem <= end ? at : 0u;
    };
    auto text = [&](const std::string& s) {
        const uint32_t at = take(uint32_t(s.size() + 1));
        if (at) std::memcpy(kernel::HostPtr(at), s.c_str(), s.size() + 1);
        return at;
    };
    uint32_t count = 0;
    while (count < 64 && kernel::R32(f.list + 12 + 12 * count)) count++;
    const uint32_t looks = uint32_t(f.looks.size());
    uint32_t shared = 0;
    for (const Look& l : f.looks) shared += l.shared.empty() ? 0 : 1;
    const uint32_t list = take(12 + 12 * (count + looks + shared) + 12), own = take(12), file_name = text(f.looks_file);
    if (!list || !own || !file_name) return false;
    kernel::W32(own, file_name);
    kernel::W32(own + 4, list);
    kernel::W32(own + 8, kernel::R32(kernel::R32(f.list) + 8));
    kernel::W32(list, own);
    kernel::W32(list + 4, kernel::R32(f.list + 4));
    kernel::W32(list + 8, kernel::R32(f.list + 8));
    uint32_t i = 0;
    for (; i < count; i++)
        for (int k = 0; k < 3; k++) kernel::W32(list + 12 + 12 * i + 4 * k, kernel::R32(f.list + 12 + 12 * i + 4 * k));
    f.look_entry.clear();
    for (uint32_t k = 0; k < looks; k++, i++) {
        const Look& l = f.looks[k];
        const uint32_t entry = take(12), name = text(l.entry_name);
        if (!entry || !name) return false;
        kernel::W32(entry, name);
        kernel::W32(entry + 4, list);
        kernel::W32(entry + 8, kernel::R32(f.entry[l.to_colours] + 8));
        f.look_entry.push_back(entry);
        kernel::W32(list + 12 + 12 * i, entry);
        kernel::W32(list + 16 + 12 * i, offsets[k]);
        kernel::W32(list + 20 + 12 * i, sizes[k]);
    }
    f.look_shared_entry.assign(looks, 0);
    for (uint32_t k = 0; k < looks; k++) {
        const Look& l = f.looks[k];
        if (l.shared.empty()) continue;
        const uint32_t entry = take(12), name = text(l.shared_name);
        if (!entry || !name) return false;
        kernel::W32(entry, name);
        kernel::W32(entry + 4, list);
        kernel::W32(entry + 8, kernel::R32(f.shared_entry + 8));
        f.look_shared_entry[k] = entry;
        kernel::W32(list + 12 + 12 * i, entry);
        kernel::W32(list + 16 + 12 * i, shared_offsets[k]);
        kernel::W32(list + 20 + 12 * i, shared_sizes[k]);
        i++;
    }
    for (int k = 0; k < 3; k++) kernel::W32(list + 12 + 12 * i + 4 * k, 0);
    return true;
}


// at the first frame after boot, the same moment on both games of a match (guest memory lands where it would on the
// other game): the files, then the entries
void Make(uint64_t) {
    static bool done = false;
    if (done) return;
    done = true;
    const fs::path dir = app::ExeDir() / "costumes";
    // the looks' entries and lists (MakeEntries): about 450 bytes an entry of g_fighters (9768 bytes for its 22 when
    // Kenshi, Mavado and the others came; 0x2000 before them)
    constexpr uint32_t kBytes = 0x4000;
    uint32_t mem = mem::AllocContiguous(kBytes, 0, 0xFFFFFFFF, 16);
    const uint32_t first = mem;
    if (!mem) {
        LOGE("costumes: no guest memory, the game's costumes only");
        return;
    }
    const uint32_t end = mem + kBytes;
    for (uint32_t i = 0; i < kBytes; i += 4) kernel::W32(mem + i, 0);
    for (Fighter& f : g_fighters) {
        Bytes game, changed, looks;
        std::vector<uint32_t> offsets, sizes, shared_offsets, shared_sizes;
        fs::path changed_path, looks_path;
        auto make = [&]() -> std::string {
            if (!ReadRows(f)) return "the game's table is not as expected";
            if (!kernel::ReadGameFile(std::string("\\Device\\CdRom0\\artxbox\\") + f.file, game)) return "no file";
            if (!f.in_place.empty()) {
                changed = game;
                for (const InPlace& c : f.in_place)
                    if (std::string why = Change(changed, f.off[c.colours], f.size[c.colours], c.rebuild, c.recolour);
                        !why.empty())
                        return why;
                if (!Keep(dir, f.file, changed, changed_path)) return "cannot write " + (dir / f.file).string();
            }
            if (f.looks.empty()) return {};
            if (std::string why = MakeLooks(f, game, looks, offsets, sizes, shared_offsets, shared_sizes); !why.empty())
                return why;
            if (!Keep(dir, f.looks_file, looks, looks_path)) return "cannot write " + (dir / f.looks_file).string();
            if (!MakeEntries(f, mem, end, offsets, sizes, shared_offsets, shared_sizes)) return "no room for the entries";
            return {};
        };
        if (const std::string why = make(); !why.empty()) {
            LOGE("costumes: %s keeps the game's costumes (%s: %s)", f.name, f.file, why.c_str());
            continue;
        }
        if (!f.in_place.empty()) g_served.push_back({"\\ARTXBOX\\" + Upper(f.file), changed_path.string()});
        if (!f.looks.empty()) g_served.push_back({"\\ARTXBOX\\" + Upper(f.looks_file), looks_path.string()});
        f.ready = true;
        LOGR("costumes: %s's %s costume made from %s (%zu looks)", f.name, f.second ? "second" : "first", f.file,
             f.looks.size());
    }
    LOGR("costumes: the looks' entries take %u of %u bytes", mem - first, kBytes);
    // a file of the folder this game does not give the game any more goes: up to 1.0.18 rayden.ssf, alt_jax.ssf and
    // pselart.ssf were the game's own changed in place
    std::error_code ec;
    for (const fs::directory_entry& e : fs::directory_iterator(dir, ec)) {
        const std::string name = Upper(e.path().filename().string());
        if (!e.is_regular_file(ec) || name.size() < 4 || name.compare(name.size() - 4, 4, ".SSF") != 0) continue;
        const std::string suffix = "\\ARTXBOX\\" + name;
        if (std::none_of(g_served.begin(), g_served.end(), [&](const Served& s) { return s.suffix == suffix; }) &&
            fs::remove(e.path(), ec))
            LOGR("costumes: %s removed (not used any more)", name.c_str());
    }
    mk3d::AddOpenHook(OpenHook);
    g_ready.store(true, std::memory_order_release);
}

// a fighter's looks are made on one costume, each on a costume of its own (Hsu Hao), or two on each costume (Shang
// Tsung; an entry of g_fighters per costume): the fighter's entry made on costume `second` (bit 0 of a costume word),
// or the one with a look shown on `bit` (kThird: Triangle, kFourth: Square, with kLtLook an LT look: Frost's, Bo' Rai
// Cho's until 2.0.20), with that look on both costumes the second's when `lt` (LT held with the press), else
// the first's; null when it has none. Shang Tsung the other way round (2.0.2, the owner: his Gold Vest and Yellow Pants
// are THE Square and Triangle looks): plain SQUARE/TRIANGLE gives his second costume's, LT held his first costume's
// (black and gold, white and gold)
const Fighter* Find(uint32_t character, bool second) {
    if (!g_ready.load(std::memory_order_acquire)) return nullptr;
    for (const Fighter& f : g_fighters)
        if (f.character == character && f.second == second && f.ready) return &f;
    return nullptr;
}
const Fighter* WithLook(uint32_t character, uint32_t bit, bool lt = false) {
    if (!g_ready.load(std::memory_order_acquire)) return nullptr;
    const bool second = lt != (character == kShangTsung);
    const Fighter* other = nullptr;
    for (const Fighter& f : g_fighters) {
        if (f.character != character || !f.ready || !f.Has(bit)) continue;
        if (f.second == second) return &f;
        if (!other) other = &f;
    }
    return other;
}

// before each lookup of the table (character, colours, costume, as sub_00103150 has them): a row with a look holds its
// entry (a mirror look, a Triangle or a Square look only while a player of that fighter in that row has kMirrorLook,
// kThird or kFourth), every
// other row the game's own; the looked-up fighter's shared entry is its look's copy when the row it lands on has one
void Apply(uint32_t character, uint32_t colours, uint32_t costume) {
    if (!g_ready.load(std::memory_order_acquire)) return;
    for (const Fighter& f : g_fighters) {
        if (!f.ready || f.looks.empty()) continue;
        uint32_t want[2] = {f.entry[0], f.entry[1]};
        for (size_t k = 0; k < f.looks.size(); k++) {
            const Look& l = f.looks[k];
            bool shown = l.shown == Shown::Always;
            for (uint32_t p = 0; p < 2 && !shown; p++) {
                const uint32_t va = kernel::R32(kCostume[p]);
                if (!va || kernel::R32(kCharacter[p]) != f.character) continue;
                const uint32_t w = kernel::R32(va);
                shown = Wears(w, l.shown) && bool(w & 1) == f.second && bool(w & 2) == l.to_colours;
            }
            if (shown) want[l.to_colours] = f.look_entry[k];
        }
        for (int c = 0; c < 2; c++) {
            const uint32_t at = f.RowAt(c != 0);
            if (kernel::R32(at) == want[c]) continue;
            kernel::W32(at, want[c]);
            const char* what = "the game's";
            for (size_t k = 0; k < f.looks.size(); k++)
                if (want[c] == f.look_entry[k]) what = f.looks[k].entry_name;
            LOGR("costumes: %s's %s costume, %s: %s", f.name, f.second ? "second" : "first",
                 c ? "other colours" : "own colours", what);
        }
        if (!f.HasShared() || character != f.character) continue;
        uint32_t shared = f.shared_entry;
        if ((costume != 0) == f.second)
            for (size_t k = 0; k < f.looks.size(); k++)
                if (want[colours != 0] == f.look_entry[k] && f.look_shared_entry[k]) shared = f.look_shared_entry[k];
        if (kernel::R32(f.row + kShared) != shared) {
            kernel::W32(f.row + kShared, shared);
            LOGR("costumes: %s's shared section: %s", f.name, shared == f.shared_entry ? "the game's" : "the look's own");
        }
    }
}


const bool g_registered = (OnFrameStart(Make), true);

// A player's look (a Triangle or a Square look) has the row of their side from the pick on: P1 the costume's own, P2 its
// other colours (each look is under both rows' section ids, the same either way), and never moves. A look that took
// another row after its player's game had shown it on the select screen parted the two games of a match at once (the
// fighter's render-path body point +0xA28, from the fight's first frame: linked tests, 2026-11-25), whereas a plain
// costume moving to the other row is the game's own mirror rule and keeps them alike.
uint32_t LookRow(uint32_t player) { return player == 1 ? 2u : 0u; }

// both players of one fighter in the costume a look is made on, one in a look and the other plain: the plain one takes
// the row the look leaves (whatever it asked for); two looks have their sides' rows already. True when a word changed
bool Share(uint32_t word[2]) {
    if ((word[0] & 1) != (word[1] & 1)) return false;
    for (int k = 0; k < 2; k++) {
        const int o = 1 - k;
        if (!(word[k] & kLooks) || (word[o] & kLooks)) continue;
        const uint32_t row = (word[k] & 2u) ^ 2u;
        if ((word[o] & 2u) == row) return false;
        word[o] = (word[o] & ~2u) | row;
        return true;
    }
    return false;
}

// SQUARE (the pad's X) picks a fighter's Square look, TRIANGLE (the pad's Y) its Triangle look; held with LT, a
// fighter's LT looks (LtSquare: Frost's; LtTriangle: none now), else a fighter with looks on both costumes gives its
// other costume's (Shang Tsung: his first's, WithLook) and any other its plain ones (LT alone picks nothing; with A or
// START it asks for the other colours, colours.cpp, which a look does not take). The game picks with A and START only:
// a player choosing (state 2) on such a fighter who presses one of them gets, that frame, the press that picks the
// costume the look is made on (A for the first costume, START for the second), right after the pad update and before
// the select screen reads the buttons, and the pick that follows (Picked) takes the look. Neither does anything else on
// the select screen, online too (WHITE, L1, opens the handicap there: L1Picks). Practice picks both fighters with P1's
// controller.
// Online only this PC's player picks a look by a press: the other player's comes with their pick from their game (the
// costume word, autopilot.cpp ExchangePicks), and in a spectator's game both players' do. All that presses there is the
// autopilot, which joins player 2 with X, SQUARE here, for 50 ms of every 100. Their cursor starts on QUAN CHI, who has
// a Square look: without PicksElsewhere a join once the screen is up picks him at once, on player 1's PC (and a
// spectator's) alone, and the games part at the fight's start. On a PC that draws every frame on time the join comes
// while the screen still loads and picks nobody; a few frames lost after VERSUS was taken are enough to bring it later
uint64_t g_square_until[2] = {}, g_triangle_until[2] = {}, g_lt_until[2] = {}, g_l1_until[2] = {};
bool g_l1_waits[2] = {};
uint32_t OtherLook(uint32_t player, const Fighter& f);

// L1 (WHITE) with START picks a fighter's L1 look (none now: Scorpion's black gi in 2.0.24), on the costume START
// picks. Outside practice WHITE opens the select screen's HANDICAP as it is pressed, and nobody picks while that is
// up (costume 3 of 1.0.17 and 1.0.18, L1 held with the pick, never picked online for that). So over a fighter with
// such a look the press waits: START while L1 is held picks the look, and L1 let go of with nothing picked gives the
// game its press then. Over anybody else, and with the handicap up (the press closes it), it is the game's at once
void L1Picks(uint32_t p, uint32_t block, bool practice) {
    const uint32_t current = kernel::R32(block + kPlayerCurrent), pressed = kernel::R32(block + kPlayerPressed);
    if (!g_l1_waits[p] && !(current & kButtonL1)) return;
    const uint32_t va = kernel::R32(kCostume[p]), slot = kernel::R32(kSelectCursor[p]);
    const bool choosing = va && !(kernel::R32(va) & kHandicapOpen) && slot < kGridSlots;
    const bool has = choosing && WithLook(kernel::R32(kGrid + slot * kGridStride), kL1Look);
    if (!(current & kButtonL1)) {
        g_l1_waits[p] = false;
        if (!has) return;
        kernel::W32(block + kPlayerCurrent, current | kButtonL1);
        kernel::W32(block + kPlayerPressed, pressed | kButtonL1);
        return;
    }
    if (!has) return;
    if (pressed & kButtonL1) {
        g_l1_waits[p] = true;
        kernel::W32(block + kPlayerPressed, pressed & ~kButtonL1);
    }
    if (!(pressed & kButtonStart)) return;
    g_l1_waits[p] = false;
    g_l1_until[p] = Frame() + 1;
    if (practice) g_l1_until[1 - p] = g_l1_until[p];  // as below: P1's controller picks the opponent too
}

void LookPicks(uint64_t) {
    if (!g_ready.load(std::memory_order_acquire)) return;
    const bool practice = kernel::R32(kGameMode) == kModePractice;
    for (uint32_t p = 0; p < 2; p++) {
        if (kernel::R32(kPlayerState[p]) != 2) {
            g_l1_waits[p] = false;
            continue;
        }
        const uint32_t block = kPlayerBlock + (practice ? 0 : p) * kPlayerStride;
        if (!autopilot::PicksElsewhere(int(p))) L1Picks(p, block, practice);
        const uint32_t pressed = kernel::R32(block + kPlayerPressed);
        if (!(pressed & (kButtonSquare | kButtonTriangle))) continue;
        if (autopilot::PicksElsewhere(int(p))) continue;
        const uint32_t slot = kernel::R32(kSelectCursor[p]);
        if (slot >= kGridSlots) continue;
        const uint32_t character = kernel::R32(kGrid + slot * kGridStride);
        const bool lt = (kernel::R32(block + kPlayerCurrent) & kButtonLT) != 0;
        const Fighter* f = nullptr;
        uint32_t bit = 0;
        for (const uint32_t b : {kFourth, kThird}) {
            if (!(pressed & (b == kFourth ? kButtonSquare : kButtonTriangle))) continue;
            if (lt && (f = WithLook(character, b | kLtLook))) bit = b | kLtLook;
            else if ((f = WithLook(character, b, lt))) bit = b;
            if (f) break;
        }
        if (!f) continue;
        // a fighter with each look on a costume of its own: the other player wears the pressed one already, so this
        // player gets the other, and its costume (one costume's two looks turn in Picked)
        if (const Fighter* o = WithLook(character, bit ^ kLooks);
            o && o != f && !(f->Has(bit) && f->Has(bit ^ kLooks)) && OtherLook(p, *f) == bit) {
            f = o;
            bit ^= kLooks;
            LOGR("costumes: P%u asked for %s's %s look, the other player's: its %s look", p + 1, f->name,
                 LookName(bit ^ kLooks), LookName(bit));
        }
        uint64_t* until = (bit & kFourth) ? &g_square_until[p] : &g_triangle_until[p];
        const uint32_t pick = f->second ? kButtonStart : kButtonA;
        kernel::W32(block + kPlayerCurrent, kernel::R32(block + kPlayerCurrent) | pick);
        kernel::W32(block + kPlayerPressed, kernel::R32(block + kPlayerPressed) | pick);
        *until = Frame() + 1;
        g_lt_until[p] = (bit & kLtLook) ? *until : 0;
        // practice: P1's controller picks the opponent too, a pick the game may take as P2's
        if (practice) {
            uint64_t* both = until == &g_square_until[p] ? g_square_until : g_triangle_until;
            both[1 - p] = *until;
            g_lt_until[1 - p] = g_lt_until[p];
        }
    }
}
const bool g_looks_registered = (OnPadsRead(LookPicks), true);

// the other player has picked (practice's dummy pick comes before its caller sets the states, events.h
// kPracticePicker: there the other side's fighter being in is its pick)
bool HasPicked(uint32_t other) {
    return kernel::R32(kPlayerState[other]) == 3 ||
           (kernel::R32(kGameMode) == kModePractice && kernel::R32(kCharacter[other]) != kNoCharacter);
}

// the look (kThird or kFourth, with kLtLook or not; 0 none) the other player picked fighter f in: online their pick as
// it came from their game (before this game's stand-in pick takes it), else their pick in this game
uint32_t OtherLook(uint32_t player, const Fighter& f) {
    const uint32_t other = 1 - player;
    int character = -1, arena = -1;
    uint32_t costume = 0;
    if (autopilot::AgreedPick(int(other), character, costume, arena))
        return uint32_t(character) == f.character && bool(costume & 1) == f.second ? costume & kLookBits : 0;
    const uint32_t ova = kernel::R32(kCostume[other]);
    if (!ova || !HasPicked(other) || kernel::R32(kCharacter[other]) != f.character) return 0;
    const uint32_t ow = kernel::R32(ova);
    return bool(ow & 1) == f.second ? ow & kLookBits : 0;
}

}  // namespace

void Picked(uint32_t player) {
    if (player > 1) return;
    const uint32_t va = kernel::R32(kCostume[player]);
    if (!va) return;
    uint32_t w = kernel::R32(va) & ~kLookBits;
    const Fighter* f = Find(kernel::R32(kCharacter[player]), (w & 1) != 0);
    const bool square = g_square_until[player] && Frame() <= g_square_until[player];
    const bool triangle = g_triangle_until[player] && Frame() <= g_triangle_until[player];
    const uint32_t lt = g_lt_until[player] && Frame() <= g_lt_until[player] ? kLtLook : 0;
    const bool l1 = g_l1_until[player] && Frame() <= g_l1_until[player];
    g_square_until[player] = g_triangle_until[player] = g_lt_until[player] = g_l1_until[player] = 0;
    // a look of the costume the button picked (LookPicks), in its side's row (LookRow; not the other colours, should
    // LT be held too): SQUARE its Square look, TRIANGLE its Triangle look, with LT held its LT ones when it has them,
    // START with L1 held its L1 look; any other pick the game's own costume
    const bool on_looks = f != nullptr;
    uint32_t look = 0;
    if (on_looks && square && f->Has(kFourth | lt)) look = kFourth | lt;
    else if (on_looks && triangle && f->Has(kThird | lt)) look = kThird | lt;
    else if (on_looks && l1 && f->Has(kL1Look)) look = kL1Look;
    // the other player picked this fighter in that look already: the second to pick wears its other look (a fighter
    // with two, but for a look both may wear: Fighter::Other). Online the word this game sends has it; both picks made
    // before either reached the other game are settled at the select screen's end (Settle)
    const bool second = look && f->Other(look) && OtherLook(player, *f) == look;
    const uint32_t asked = look;
    if (second) look = f->Other(look);
    if (look) {
        w = (w & ~(kAltPick | 2u)) | LookRow(player) | look;
        LOGR("costumes: P%u picked %s with %s: its %s look%s (costume word %X)", player + 1, f->name, Button(asked),
             LookName(look), second ? ", the other player wearing the one picked" : "", w);
    } else if (on_looks) {
        LOGR("costumes: P%u picked %s's %s costume, the game's (costume word %X)", player + 1, f->name,
             f->second ? "second" : "first", w);
    }
    kernel::W32(va, w);
    // the other player already picked this fighter: the plain one in the row the look leaves, before this pick's model
    // loads (a task on the next frames)
    const uint32_t other = 1 - player, ova = kernel::R32(kCostume[other]);
    if (!f || !ova || !HasPicked(other) || kernel::R32(kCharacter[other]) != kernel::R32(kCharacter[player])) return;
    uint32_t word[2];
    word[player] = w;
    word[other] = kernel::R32(ova);
    if (!Share(word)) return;
    kernel::W32(va, word[player]);
    kernel::W32(ova, word[other]);
    LOGR("costumes: %s's look and the plain costume beside it: P1 %s, P2 %s", f->name,
         word[0] & 2 ? "other colours" : "own colours", word[1] & 2 ? "other colours" : "own colours");
}

int Settle(uint32_t word[2]) {
    for (int k = 0; k < 2; k++) {
        const Fighter* f = Find(kernel::R32(kCharacter[k]), (word[k] & 1) != 0);
        // only a look the fighter has in that costume (Square or Triangle, LT or not)
        if (!f || !f->Has(word[k] & kLookBits)) word[k] &= ~kLookBits;
        // a look in its side's row: Picked put it there (a word from anywhere else as well)
        if (word[k] & kLooks) word[k] = (word[k] & ~2u) | LookRow(uint32_t(k));
    }
    const uint32_t character = kernel::R32(kCharacter[0]);
    // both in one fighter's same look (both picked before either pick reached the other's game; Picked turns the
    // second's otherwise): P2 wears its other look (Fighter::Other), in its row, the same in both games; a look with no
    // other stays on both. A fighter with each look on a costume of its own (Hsu Hao; LookPicks gives the second to
    // pick the other): P2 its other costume's look, from 2.0.29 (until then both wore the same look, each in its row)
    const Fighter* f = Find(character, (word[0] & 1) != 0);
    if (f && character == kernel::R32(kCharacter[1]) && (word[0] & kLooks) &&
        (word[0] & kLookBits) == (word[1] & kLookBits) && (word[0] & 1) == (word[1] & 1)) {
        const uint32_t bits = (word[0] & kLookBits) ^ kLooks;
        const Fighter* o = Find(character, (word[0] & 1) == 0);
        if (f->Other(word[0] & kLookBits)) {
            word[1] ^= kLooks;
            LOGR("costumes: both players in %s's %s look: P2 its %s look", f->name, LookName(word[0]),
                 LookName(word[1]));
        } else if (o && o->Has(bits)) {
            word[1] = (word[1] & ~(kLookBits | 1u)) | bits | (o->second ? 1u : 0u);
            LOGR("costumes: both players in %s's %s look: P2 its %s look, on its %s costume", f->name,
                 LookName(word[0]), LookName(word[1]), o->second ? "second" : "first");
        }
    }
    const uint32_t a = word[0] & kLooks, b = word[1] & kLooks;
    if (character == kernel::R32(kCharacter[1]) && Share(word))
        LOGR("costumes: %s's look and the plain costume beside it: P1 %s, P2 %s",
             Find(character, (word[0] & 1) != 0)->name, word[0] & 2 ? "other colours" : "own colours",
             word[1] & 2 ? "other colours" : "own colours");
    // the side the mirror rule may turn: never a look (two looks, or a look and a plain costume, are rows apart by now)
    return b && !a ? 0 : 1;
}

void SelectEnds(uint32_t word[2]) {
    word[0] &= ~kMirrorLook;
    word[1] &= ~kMirrorLook;
    const uint32_t character = kernel::R32(kCharacter[0]);
    const Fighter* f = character == kernel::R32(kCharacter[1]) ? Find(character, (word[0] & 1) != 0) : nullptr;
    if (!f) return;
    for (const Look& l : f->looks) {
        if (l.shown != Shown::Mirror) continue;
        for (int k = 0; k < 2; k++)
            if (bool(word[k] & 1) != f->second || !(word[k] & kAltPick)) return;
        // both asked for the costume's other colours: the one the mirror rule put back in its own gets the look
        for (int k = 0; k < 2; k++)
            if (bool(word[k] & 2) == l.to_colours) {
                word[k] |= kMirrorLook;
                LOGR("costumes: both players asked for %s's other colours: P%d %s", f->name, k + 1, l.entry_name);
                return;
            }
    }
}

}  // namespace mkda::costumes

// the costume table's lookup (character, colours, costume): the rows of the looks first (costumes.h)
X86_FUNC(sub_00103150) {
    mkda::costumes::Apply(kernel::R32(ctx.esp + 4), kernel::R32(ctx.esp + 8), kernel::R32(ctx.esp + 12));
    __imp__sub_00103150(ctx, base);
}
