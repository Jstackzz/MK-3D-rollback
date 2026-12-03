"""Elo rating arithmetic (zero-sum, integer ratings) and the ranked titles the ratings hold."""

from __future__ import annotations

from typing import Any

INITIAL = 475
K_FACTOR = 32

# The ranked titles by Elo, lowest to highest: each holds from its Elo up to the next one's, the lowest below 575.
# Each has its badge (art/ranks, the launcher and the games draw them by title). A new player starts at INITIAL, a
# Beginner, one step below Learner. The steps up (2026-11-10): 100 Elo a rank up to God, 120 a rank from God on; the
# three MK ranks above Eldest God (2026-12-02; named Mortal Kombat King, Emperor and God until 2026-12-03, the owner:
# "make these MK [ranks]") 100 apart again, and MK God Prime 100 above them (2026-12-03, the owner: "make this a new
# rank, the threshold 2435"), Deadly Alliance's only (ONLY_IN). A title is worked out from the Elo whenever it is sent,
# never stored: a new name needs no change to the database.
RANKS: tuple[tuple[int | None, str], ...] = (
    (None, "Beginner"),
    (575, "Learner"),
    (675, "Fighter"),
    (775, "Expert"),
    (875, "Warrior"),
    (975, "Gladiator"),
    (1075, "Master"),
    (1175, "Commander"),
    (1275, "Grandmaster"),
    (1375, "Warlord"),
    (1475, "Chosen One"),
    (1575, "Demi God"),
    (1675, "God"),
    (1795, "Elder God"),
    (1915, "Titan"),
    (2035, "Eldest God"),
    (2135, "MK King"),
    (2235, "MK Emperor"),
    (2335, "MK God"),
    (2435, "MK God Prime"),
)

# Titles by ranked wins first (2026-12-02, the user: "3 wins or less beginner, 4-10 wins fighter"): a ranked record
# with up to 3 wins shows Beginner and one with 4 to 10 shows Fighter, whatever its Elo; from 11 wins on its Elo's
# title. Only the title shown changes: Elo and matchmaking work on the rating as before. Each step: the most wins it
# holds, its title (one of RANKS).
WINS_TITLES: tuple[tuple[int, str], ...] = (
    (3, "Beginner"),
    (10, "Fighter"),
)

# The ranks only some games have, and those games (2026-12-03, the owner: "make sure that the new rank mk god prime is
# a mk da exclusive"). Every other game's ladder ends below them: a record there at their Elo keeps the title under
# them (MK God, from 2335 up, in Deception and Armageddon).
ONLY_IN: dict[str, tuple[str, ...]] = {
    "MK God Prime": ("mkda",),
}


def ranks_of(game: str | None = None) -> tuple[tuple[int | None, str], ...]:
    """A game's ladder: RANKS without the ranks only other games have (ONLY_IN). Without a game (None), the ladder
    every game has (none of those ranks)."""
    return tuple((floor, name) for floor, name in RANKS if name not in ONLY_IN or game in ONLY_IN[name])


def ladder_title(rating: int, *, game: str | None = None) -> str:
    """The title a rating holds on a game's Elo ladder alone (ranks_of)."""
    for floor, name in reversed(ranks_of(game)):
        if floor is None or rating >= floor:
            return name
    raise AssertionError("RANKS starts with a title for every rating")


def title(rating: int, wins: int | None = None, *, game: str | None = None) -> str:
    """The ranked title a record in a game shows: by its wins while they are few (WINS_TITLES), then by its rating on
    the game's ladder (ranks_of; without a game, the ladder every game has). Without the wins (None), the rating's
    alone."""
    if wins is not None:
        for most, name in WINS_TITLES:
            if wins <= most:
                return name
    return ladder_title(rating, game=game)


def next_rank(rating: int, wins: int | None = None, *, game: str | None = None) -> dict[str, Any] | None:
    """The next title up from a record in a game (on its ladder, ranks_of) and what reaches it: {"title", "elo"} (that
    rating), {"title", "wins"} (that many wins) or both; None at the top. While the wins decide the title
    (WINS_TITLES), the next one is the next step's at its first win count; at the last step's end the rating's title
    takes over, or, when that is no higher, the first title above the step's that the rating has yet to reach."""
    ranks = ranks_of(game)
    place = {name: i for i, (_, name) in enumerate(ranks)}
    if wins is not None:
        for i, (most, name) in enumerate(WINS_TITLES):
            if wins > most:
                continue
            if i + 1 < len(WINS_TITLES):
                return {"title": WINS_TITLES[i + 1][1], "wins": most + 1}
            then = ladder_title(rating, game=game)
            if place[then] > place[name]:
                return {"title": then, "wins": most + 1}
            floor, above = ranks[place[name] + 1]
            return {"title": above, "elo": floor, "wins": most + 1}
    for floor, name in ranks:
        if floor is not None and floor > rating:
            return {"title": name, "elo": floor}
    return None


def record(rating: int, wins: int, losses: int, *, game: str | None = None) -> dict[str, Any]:
    """A ranked record in a game as the server sends it (a profile's stats): its rating, the title it shows, its wins
    and losses and the next title up (next_rank; None at the top)."""
    return {"elo": rating, "title": title(rating, wins, game=game), "wins": wins, "losses": losses,
            "next": next_rank(rating, wins, game=game)}


def ladder(game: str | None = None) -> list[dict[str, Any]]:
    """A game's titles in order (ranks_of; without a game, the ladder every game has) with the Elo each starts at (None:
    the lowest, below the next one's)."""
    return [{"title": name, "from": floor} for floor, name in ranks_of(game)]


def wins_rule() -> list[dict[str, Any]]:
    """The titles shown by wins first (WINS_TITLES): each with the most wins it holds, lowest first."""
    return [{"title": name, "wins_to": most} for most, name in WINS_TITLES]


def expected(rating_a: float, rating_b: float) -> float:
    """Probability that A beats B."""
    return 1.0 / (1.0 + 10.0 ** ((rating_b - rating_a) / 400.0))


def delta(rating_a: int, rating_b: int, score_a: float, k: int = K_FACTOR) -> int:
    """Rating change of A (B changes by the negative), rounded half away from zero."""
    raw = k * (score_a - expected(rating_a, rating_b))
    return int(raw + 0.5) if raw >= 0 else -int(-raw + 0.5)


def update(rating_a: int, rating_b: int, score_a: float, k: int = K_FACTOR) -> tuple[int, int]:
    """New (A, B) ratings after a game where A scored `score_a` (1 win, 0 loss)."""
    d = delta(rating_a, rating_b, score_a, k)
    return rating_a + d, rating_b - d


# A ranked set's winner gains this many times the Elo change, the loser loses the change itself (since 2026-11-12, the
# user: "double the amount of elo gained for each set win"), so ratings climb faster than they fall.
SET_WIN_GAIN = 2


def set_win_floor(k: int = K_FACTOR) -> int:
    """The least a ranked set won gains: half of what a set won between even players gains (16 of 32). Far above the
    loser the plain change falls to nothing (+0 from some 720 Elo up), so a win there gained nothing while a loss there
    cost up to 32 (2026-11-24, the user: "if the rank difference is too high they just earn half elo that they
    would've won instead of zero")."""
    return SET_WIN_GAIN * delta(0, 0, 1.0, k) // 2


def set_result(winner: int, loser: int, k: int = K_FACTOR) -> tuple[int, int]:
    """New (winner, loser) ratings after a ranked set: the winner gains SET_WIN_GAIN times the plain change, and never
    less than set_win_floor; the loser loses the plain change."""
    d = delta(winner, loser, 1.0, k)
    return winner + max(SET_WIN_GAIN * d, set_win_floor(k)), loser - d
