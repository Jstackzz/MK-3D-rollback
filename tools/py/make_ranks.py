"""Makes the rank badges from the rank art (art/ranks/NN-<rank>.webp, pictures with a transparent background, the lowest
rank first): launcher/data/ranks/<rank>.png for the launcher (lobbies, the Ranked page, the leaderboard) and
recomp/common/data/ranks/<rank>.png for the games' fights (beside the timer, standing on each player's health bar;
built into the games' executables, recomp/common/data/ranks.cmake). <rank> is the ranked title as the server names it,
in lower case with dashes ("Chosen One": chosen-one).

Each badge is cut to what shows of it and fitted into a box of one shape for every rank, then made smaller until it
shows as much as the airiest badge does: a solid plaque (Learner) as large as it fits looks far bigger than one
mostly wings and flames (Demi God), so every badge ends up covering the same area of screen. The launcher's are centred
in their box, so the ranks line up in its lists. The games' keep the box's height with the badge at its foot and no
room at its sides, so a game can stand each one on its bar right against the timer.

Eldest God's badge (BIG) is drawn 1.3 times the others' size in Deadly Alliance (its fights, where its foot goes
further behind the bars, and the launcher's Deadly Alliance pages); Deception and Armageddon show the regular one. So it
gets a second picture, <rank>-big.png, made that much larger, so it stays sharp, and 1.2 times wider than its art
(WIDE), which the game and the launcher draw as the picture's own shape.

The three Mortal Kombat ranks above it (WIDER, 2026-12-02) are not evened out: each of their pictures, the regular and
the -big one, is as tall as Eldest God's and 1.5 times as wide (the user: "50 percent larger than eldest god ... larger
in width and not height where it could bleed into the health bars ... stretch it out"). Their art is stretched to that
shape, and the launcher's box widens to hold them. (For a while they were Eldest God's size; once their art's words
were resized, the user asked for this wide shape again: "make the size of the badges two times bigger like before but
with the fixed text size".) Then, with their words resized again (MORTAL KOMBAT 10% larger, the rank word 10%
smaller), the owner: "make the size of them fifteen percent smaller": SMALLER, in both width and height. The launcher's
pictures keep their box's height with the badge 0.85 of it in the middle, so the launcher draws them 15% smaller as it
is; the games' are 0.85 of the size and ranks.cpp kSpecial draws them that much smaller. That large wide badge is
Deadly Alliance's only (the owner: "the mortal kombat sizes should be bigger only in DA"), which draws the -big
pictures: their regular pictures, the ones Deception and Armageddon and the launcher's other pages show, are Eldest
God's regular picture's size and shape, like every other rank's.

MK God Prime (2026-12-03, the owner: "make this a new rank, the threshold 2435"; their art came on black, which was
taken off) sits above them and is made like them, but it is Deadly Alliance's only (DA_ONLY; the owner: "make sure
that the new rank mk god prime is a mk da exclusive", server/elo.py ONLY_IN): the games get only its -big picture,
which Deadly Alliance draws. The launcher gets both: its top bar names the player's rank in Deadly Alliance too with
the regular picture (OWN): the art is 3 to 1, and stretched to Eldest God's shape (1.66 to 1) it would be 44%
narrower, so it keeps its own shape with as much area as Eldest God's regular picture has, in the middle of the box
like every other rank's.

The three ranks below MK God Prime are MK King, MK Emperor and MK God since 2026-12-03 (they were Mortal Kombat King,
Emperor and God; the owner: "make these MK [ranks], then your Mortal Kombat [ranks]", with new art). Their new art is
3 to 1 like MK God Prime's, so they are made like it (OWN): their -big pictures keep the wide shape above (the art's own
now), and their regular pictures, the ones Deception and Armageddon and the launcher's other pages show, keep the art's
shape with as much area as Eldest God's regular picture has (ranks.cpp draws them so).

The ranks below Eldest God were longer by bracket in every game in 2.0.8 (the owner: "the first four base scale
rank size then the next four 20 percent bigger ... the next four ... 40 percent ... the next three until god is 45
percent ... make sure just to make it longer but not bigger height"); since 2.0.9 that is Deadly Alliance's only (the
owner: "make it so that the rank badges are only big for mk da"). The pictures here are the regular width (2.0.7's):
Deadly Alliance's fights and online menus (recomp/common/src/mk3d/ranks.cpp kLongerBy) and the launcher's Deadly
Alliance pages draw Warrior to Commander 1.2 times as wide, Grandmaster to Demi God 1.4 times, God, Elder God and
Titan 1.45 times, as tall (LONGER). The games stretch the regular picture as they draw it, which shows as 2.0.8's
did; the launcher's Deadly Alliance pages show launcher/data/ranks/<rank>-long.png (launcher/src/Style.cpp
rankLonger), 2.0.8's own pictures: the art stretched sideways after the evening out, then centred in a box widened to
hold it (stretching the small badge the launcher draws would blur it).
2.0.9 also squared these badges off; the owner asked for their own shapes back (2026-12-05: "take out the sqared off
look and make tem like how they were before").

    python tools/py/make_ranks.py [art dir]
"""
import math
import re
import sys
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
BOX = 2.4  # width : height of the box every badge fits in (the badges run 1.6 : 1 to 2.9 : 1)
LAUNCHER = ROOT / "launcher" / "data" / "ranks", 160      # 80 px on the Ranked page at 200 % display scaling
GAMES = ROOT / "recomp" / "common" / "data" / "ranks", 240  # some 45 of the frame's 480 lines, sharp at 4K
MK = ("mk-king", "mk-emperor", "mk-god", "mk-god-prime")  # the ranks above Eldest God
OWN = MK  # of those, the ones whose regular picture keeps its art's shape (with THAN's area)
DA_ONLY = ("mk-god-prime",)  # Deadly Alliance's only ranks: the games get only their -big picture (DA draws that one)
# a -big picture this many times the others' size (the launcher's rankScale, Deadly Alliance's: ranks.cpp kSpecial)
BIG = {"eldest-god": 1.3, **{rank: 1.3 for rank in MK}}
WIDE = {"eldest-god": 1.2}  # and this many times wider than the art, to show the rank off a little more
THAN = "eldest-god"  # the WIDER ranks' pictures are as tall as this one's,
WIDER = {rank: 1.5 for rank in MK}  # and this many times as wide,
SMALLER = {rank: 0.85 for rank in MK}  # then this much of that size (the owner: "fifteen percent smaller")
# the ranks below Eldest God by bracket in Deadly Alliance: this many times as wide as their evened-out size, as tall
# (2.0.8, in every game then). The launcher's -long pictures; the games' factors are ranks.cpp kLongerBy's
LONGER = {**{r: 1.2 for r in ("warrior", "gladiator", "master", "commander")},
          **{r: 1.4 for r in ("grandmaster", "warlord", "chosen-one", "demi-god")},
          **{r: 1.45 for r in ("god", "elder-god", "titan")}}


def badge(path: Path) -> Image.Image:
    art = Image.open(path).convert("RGBA")
    alpha = art.getchannel("A")
    top = max(i for i, n in enumerate(alpha.histogram()) if n)
    if top < 255:  # an encoder that stops short of opaque: solid parts solid, soft edges in proportion
        alpha = alpha.point(lambda v: min(255, round(v * 255 / top)))
        art.putalpha(alpha)
    return art.crop(alpha.point(lambda v: 255 if v > 8 else 0).getbbox())


def resized(art: Image.Image, scale: float) -> Image.Image:
    w, h = max(1, round(art.width * scale)), max(1, round(art.height * scale))
    # resampled with the colour times the alpha, so transparent pixels' colour does not bleed into the edges
    return art.convert("RGBa").resize((w, h), Image.LANCZOS).convert("RGBA")


def stretched(art: Image.Image, w: int, h: int) -> Image.Image:
    """resized to w x h whatever its own shape, resampled as resized() does"""
    return art.convert("RGBa").resize((w, h), Image.LANCZOS).convert("RGBA")


def fit(art: Image.Image, height: int) -> float:
    """the scale that makes the badge as large as fits in the box height x BOX * height"""
    return min(height * BOX / art.width, height / art.height)


def coverage(art: Image.Image) -> float:
    """how much of it shows: its pixels weighted by their alpha"""
    return sum(i * n for i, n in enumerate(art.getchannel("A").histogram())) / 255


def main() -> int:
    art_dir = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "art" / "ranks"
    files = sorted(art_dir.glob("[0-9][0-9]-*.webp"))
    if not files:
        print(__doc__)
        return 2
    arts = {re.sub(r"^\d+-", "", f.stem): badge(f) for f in files}
    # each badge as large as fits in the box, then shrunk to show what the airiest one shows (area goes with the
    # square of the size); the WIDER ranks take their size from THAN's instead
    shown = {name: coverage(resized(art, fit(art, GAMES[1]))) for name, art in arts.items() if name not in WIDER}
    least = min(shown.values())
    even = {name: math.sqrt(least / shown[name]) for name in shown}

    def sized(name: str, height: int, wide: float, big: bool = False) -> Image.Image:
        """the badge as a picture `height` pixels tall shows it, `wide` times wider than its art (big: the -big one)"""
        if name in WIDER and not big:  # the regular picture: THAN's size and shape
            like = sized(THAN, height, wide)
            if name in OWN:  # or its own shape with as much area
                return resized(arts[name], math.sqrt(like.width * like.height / (arts[name].width * arts[name].height)))
            return stretched(arts[name], like.width, like.height)
        if name in WIDER:
            like = sized(THAN, height, wide)
            k = SMALLER.get(name, 1)
            return stretched(arts[name], round(like.width * WIDER[name] * k), round(like.height * k))
        small = resized(arts[name], fit(arts[name], height) * even[name])
        if wide != 1:  # wider than its art (the evening out above used the art as it is)
            small = stretched(small, round(small.width * wide), small.height)
        return small

    for out, _ in (LAUNCHER, GAMES):
        out.mkdir(parents=True, exist_ok=True)
    for name, art in arts.items():
        for (out, base), boxed in ((LAUNCHER, True), (GAMES, False)):
            # the regular picture, and a larger one for a BIG rank (a WIDER rank's -big one goes by THAN's of it, and
            # its WIDE; its regular one is THAN's regular one's size), and the launcher's -long one for a LONGER rank
            for file, scale in ((name, 1), (f"{name}-big", BIG.get(name)),
                                (f"{name}-long", 1 if boxed and name in LONGER else None)):
                if scale is None or (not boxed and scale == 1 and name in DA_ONLY):
                    continue
                long = file.endswith("-long")
                height = round(base * scale)
                big = scale != 1
                small = sized(name, height, WIDE.get(THAN if name in WIDER else name, 1) if big else LONGER[name] if long
                              else 1, big)
                w = max(round(height * BOX), small.width) if boxed else small.width
                if not boxed and name in WIDER and (big or name in OWN):  # the games' as tall as the badge, shorter
                    height = small.height  # than the box
                canvas = Image.new("RGBA", (w, height), (0, 0, 0, 0))
                y = (height - small.height) // 2 if boxed else height - small.height
                canvas.paste(small, ((w - small.width) // 2, y))
                canvas.save(out / f"{file}.png", optimize=True)
        how = (f"{THAN}'s {'area' if name in OWN else 'size'}; -big {WIDER[name]} times {THAN}'s width, "
               f"{SMALLER[name]} of that" if name in WIDER else f"{even[name]:.2f} of its fit")
        print(f"{name}: {art.width}x{art.height}, shown at {how}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
