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

# Titles held back by ranked wins (2026-12-02, the user: "3 wins or less beginner, 4-10 wins fighter"): a ranked record
# with up to 3 wins shows Beginner, whatever its Elo, and one with 4 to 10 its Elo's title up to Fighter (2026-12-04,
# the owner, of a record with 4 wins at 580 Elo that showed Fighter: "make this guy a learner rank since his elo
# reflects that"; until then 4 to 10 wins showed Fighter whatever the Elo); from 11 wins on its Elo's title. Only the
# title shown changes: Elo and matchmaking work on the rating as before. Each step: the most wins it holds, the highest
# title it shows (one of RANKS).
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


def _wins_cap(wins: int | None) -> str | None:
    """The highest title a record with these ranked wins shows (WINS_TITLES); None: no cap (many wins, or no wins
    given)."""
    if wins is not None:
        for most, name in WINS_TITLES:
            if wins <= most:
                return name
    return None


def title(rating: int, wins: int | None = None, *, game: str | None = None) -> str:
    """The ranked title a record in a game shows: its rating's on the game's ladder (ranks_of; without a game, the
    ladder every game has), held down to its wins' step while they are few (WINS_TITLES). Without the wins (None), the
    rating's alone."""
    rated = ladder_title(rating, game=game)
    cap = _wins_cap(wins)
    if cap is None:
        return rated
    place = {name: i for i, (_, name) in enumerate(ranks_of(game))}
    return cap if place[cap] < place[rated] else rated


def next_rank(rating: int, wins: int | None = None, *, game: str | None = None) -> dict[str, Any] | None:
    """The next title up from a record in a game (on its ladder, ranks_of) and what reaches it: {"title", "elo"} (that
    rating), {"title", "wins"} (that many wins) or both; None at the top. Under its wins' step (WINS_TITLES), the
    rating's next title at its Elo; held down by the step, the title the next step (after the last one, the rating
    alone) gives at its first win count, or, when that is no higher, the first title above the step's at its Elo and
    that win count."""
    ranks = ranks_of(game)
    place = {name: i for i, (_, name) in enumerate(ranks)}
    rated = ladder_title(rating, game=game)
    if wins is not None:
        for i, (most, cap) in enumerate(WINS_TITLES):
            if wins > most:
                continue
            if place[rated] < place[cap]:
                floor, above = ranks[place[rated] + 1]
                return {"title": above, "elo": floor}
            then = title(rating, most + 1, game=game)
            if place[then] > place[cap]:
                return {"title": then, "wins": most + 1}
            floor, above = ranks[place[cap] + 1]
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
    """The titles held back by wins (WINS_TITLES): each with the most wins it holds (the highest title shown with
    them), lowest first."""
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
