"""Tournament brackets (server/tournament.py): draws of 2 to 16 players with byes, single and double elimination,
the grand final's reset, forfeits, players leaving, and the placements."""

from __future__ import annotations

import random

import pytest

from server.tournament import BYE, Bracket, bracket_size, seed_order


def play(b: Bracket, pick=None, rng: random.Random | None = None) -> list[tuple[str, str, str]]:
    """Play a bracket to its end; `pick(node)` names each match's winner (default: its first player). Returns the
    matches played, in order: (node, winner, loser)."""
    played = []
    while not b.done:
        ready = b.ready()
        assert ready, "a bracket that is not done has a match to play"
        node = rng.choice(ready) if rng else ready[0]
        b.start(node.id)
        winner = pick(node) if pick else node.slots[0]
        loser = node.slots[1] if winner == node.slots[0] else node.slots[0]
        b.report(node.id, winner, (2, 0) if winner == node.slots[0] else (0, 2))
        played.append((node.id, winner, loser))
    return played


def names(n: int) -> list[str]:
    return [f"p{i}" for i in range(1, n + 1)]


def test_sizes_and_seeds():
    assert [bracket_size(n) for n in (2, 3, 4, 5, 8, 9, 16)] == [4, 4, 4, 8, 8, 16, 16]
    assert seed_order(4) == [1, 4, 2, 3]
    assert seed_order(8) == [1, 8, 4, 5, 2, 7, 3, 6]
    with pytest.raises(ValueError):
        Bracket(names(1))
    with pytest.raises(ValueError):
        Bracket(names(17))
    with pytest.raises(ValueError):
        Bracket(["a", "a", "b", "c"])


@pytest.mark.parametrize("n", range(2, 17))
def test_single_elimination_every_count(n):
    b = Bracket(names(n))
    # byes go to the first seeds, and no first-round match is two byes
    byes = b.size - n
    first = [b.nodes[f"W1.{i + 1}"] for i in range(b.size // 2)]
    assert sum(1 for node in first if node.how == "bye") == byes
    assert all(node.winner is not BYE for node in first if node.state == "done")
    assert {node.winner for node in first if node.how == "bye"} == set(names(n)[:byes])
    played = play(b, rng=random.Random(n))
    assert len(played) == n - 1  # everyone but the champion loses once
    places = b.placements()
    assert sorted(who for _, who in places) == sorted(names(n))
    assert places[0] == (1, b.champion) and places[1][0] == 2
    assert [p for p, _ in places] == sorted(p for p, _ in places)
    final = b.nodes[f"W{b.rounds}.1"]
    assert places[1][1] == next(who for who in final.slots if who != b.champion)


def test_single_elimination_of_eight_places():
    b = Bracket(names(8))
    play(b)  # the first player of every match wins: seed 1 takes it
    assert b.champion == "p1"
    assert [p for p, _ in b.placements()] == [1, 2, 3, 3, 5, 5, 5, 5]
    assert b.round_name(b.nodes["W1.1"]) == "Quarterfinals"
    assert b.round_name(b.nodes["W2.1"]) == "Semifinals"
    assert b.round_name(b.nodes["W3.1"]) == "Final"
    assert Bracket(names(16)).round_name(Bracket(names(16)).nodes["W1.1"]) == "Round of 16"


def test_matches_run_side_by_side():
    b = Bracket(names(8))
    ready = b.ready()
    assert [n.id for n in ready] == ["W1.1", "W1.2", "W1.3", "W1.4"]
    for node in ready:
        b.start(node.id)  # all four at the same time
    assert b.ready() == []
    b.report("W1.3", b.nodes["W1.3"].slots[1], (1, 2))
    b.report("W1.4", b.nodes["W1.4"].slots[0], (2, 1))
    # the second semifinal is ready while the first quarterfinals still run
    assert [n.id for n in b.ready()] == ["W2.2"]
    assert b.nodes["W1.3"].score == (1, 2)
    with pytest.raises(ValueError):
        b.report("W1.3", "p1")  # decided already
    with pytest.raises(ValueError):
        b.report("W1.1", "p2")  # not in that match


@pytest.mark.parametrize("n", range(2, 17))
def test_double_elimination_every_count(n):
    for seed in range(6):
        rng = random.Random(100 * n + seed)
        b = Bracket(names(n), double=True)
        played = play(b, pick=lambda node: rng.choice(node.slots), rng=rng)
        losses: dict[str, int] = {}
        for _, _, loser in played:
            losses[loser] = losses.get(loser, 0) + 1
        champion = b.champion
        # everyone but the champion lost exactly twice; the champion at most once
        assert all(losses.get(who, 0) == 2 for who in names(n) if who != champion), (n, seed, losses)
        assert losses.get(champion, 0) <= 1
        reset = b.nodes["GF2"].state == "done"
        assert len(played) == 2 * n - 2 + (1 if reset else 0)
        assert reset == (losses.get(champion, 0) == 1)
        places = b.placements()
        assert sorted(who for _, who in places) == sorted(names(n))
        assert places[0] == (1, champion) and places[1][0] == 2 and (n == 2 or places[2][0] == 3)
        # nobody meets the same player in the losers bracket right after dropping against them (not checked for the
        # smallest brackets, which have no room for it)


def test_two_players():
    # two are drawn into a bracket of four: both walk over the first round and meet in its final
    b = Bracket(names(2))
    assert b.size == 4 and [n.id for n in b.ready()] == ["W2.1"] and b.round_name(b.nodes["W2.1"]) == "Final"
    assert play(b) == [("W2.1", "p1", "p2")] and b.placements() == [(1, "p1"), (2, "p2")]
    # double elimination: the winners final, then the grand final between the same two (and its reset when the
    # one who lost first wins it)
    b = Bracket(names(2), double=True)
    assert [n.id for n in b.ready()] == ["W2.1"]
    assert [m[0] for m in play(b)] == ["W2.1", "GF"] and b.nodes["GF2"].state == "skipped"
    b = Bracket(names(2), double=True)
    turn = iter(["p1", "p2", "p2"])
    assert [m[0] for m in play(b, pick=lambda node: next(turn))] == ["W2.1", "GF", "GF2"]
    assert b.placements() == [(1, "p2"), (2, "p1")]


def test_double_elimination_of_eight_layout_and_places():
    b = Bracket(names(8), double=True)
    assert [i for i in b.order if i.startswith("L")] == ["L1.1", "L1.2", "L2.1", "L2.2", "L3.1", "L4.1"]
    assert b.nodes["W1.1"].lose_to == ("L1.1", 0) and b.nodes["W1.4"].lose_to == ("L1.2", 1)
    assert b.nodes["W3.1"].lose_to == ("L4.1", 1)
    play(b)  # the first player always wins: the winners bracket's player takes the grand final, no reset
    assert b.champion == "p1" and b.nodes["GF2"].state == "skipped"
    assert [p for p, _ in b.placements()] == [1, 2, 3, 4, 5, 5, 7, 7]
    assert b.round_name(b.nodes["L4.1"]) == "Losers Final"
    assert b.round_name(b.nodes["W3.1"]) == "Winners Final"
    assert b.round_name(b.nodes["GF2"]) == "Grand Final Reset"


def test_grand_final_reset():
    b = Bracket(names(4), double=True)
    # p1 wins the winners bracket; p2 comes back through the losers bracket and wins the first grand final
    wins = {"W1.1": "p1", "W1.2": "p2", "W2.1": "p1", "L1.1": "p4", "L2.1": "p2", "GF": "p2", "GF2": "p1"}
    played = play(b, pick=lambda node: wins[node.id])
    assert [node for node, _, _ in played][-2:] == ["GF", "GF2"]
    assert b.champion == "p1"
    assert b.placements() == [(1, "p1"), (2, "p2"), (3, "p4"), (4, "p3")]
    # and when the losers bracket's player wins both
    b = Bracket(names(4), double=True)
    wins["GF2"] = "p2"
    play(b, pick=lambda node: wins[node.id])
    assert b.champion == "p2" and b.placements()[:2] == [(1, "p2"), (2, "p1")]


def test_forfeit_and_withdraw():
    b = Bracket(names(8))
    b.forfeit("W1.1", "p1")  # not there in time: p8 goes on
    node = b.nodes["W1.1"]
    assert node.state == "done" and node.winner == "p8" and node.how == "forfeit" and node.out == ["p1"]
    # p4 leaves for good while their first match waits: p5 walks over
    assert b.withdraw("p4") == ["W1.2"]
    assert b.nodes["W1.2"].winner == "p5" and b.is_out("p4")
    # p8 leaves while waiting for the semifinal, which is not ready yet... it is: p5 is there
    assert b.nodes["W2.1"].state == "ready"
    b.start("W2.1")
    assert b.withdraw("p8") == []  # a match being played is left to end
    b.forfeit("W2.1", "p8")
    assert b.nodes["W2.1"].winner == "p5"
    # one who left earlier is a bye wherever they come up
    b.withdraw("p2")
    assert b.nodes["W1.3"].winner == "p7" and b.nodes["W1.3"].how == "forfeit"
    play(b)
    assert b.champion is not None
    assert sorted(who for _, who in b.placements()) == sorted(names(8))


def test_void_match_and_everyone_gone():
    b = Bracket(names(8))
    b.void("W1.1")  # neither player showed: both are out, and the semifinal's other player walks over
    assert b.nodes["W1.1"].winner is BYE and sorted(b.nodes["W1.1"].out) == ["p1", "p8"]
    b.report("W1.2", "p4")
    assert b.nodes["W2.1"].state == "done" and b.nodes["W2.1"].winner == "p4" and b.nodes["W2.1"].how == "bye"
    for who in names(8):
        b.withdraw(who)
    assert b.done  # the last one still in when the others had left took it
    assert sorted(who for _, who in b.placements()) == sorted(names(8))


def test_final_never_played_has_no_winner():
    b = Bracket(names(4))
    b.report("W1.1", "p1")
    b.report("W1.2", "p2")
    b.void("W2.1")  # the final came to nothing three times: both out
    assert b.done and b.champion is None
    assert b.placements() == [(2, "p1"), (2, "p2"), (4, "p3"), (4, "p4")]


def test_double_elimination_with_leavers():
    b = Bracket(names(6), double=True)
    assert b.size == 8
    # p3 loses once and leaves: their losers bracket match goes to the other player
    b.report("W1.2", "p4")           # p4 beat p5
    b.report("W1.4", "p6")           # p6 beat p3
    b.withdraw("p3")
    played = play(b, rng=random.Random(5))
    assert all("p3" not in (w, l) for _, w, l in played)
    places = dict((who, place) for place, who in b.placements())
    assert len(places) == 6 and places[b.champion] == 1
    # a stopped match is played again
    b = Bracket(names(4), double=True)
    b.start("W1.1")
    b.stop("W1.1")
    assert b.nodes["W1.1"].state == "ready"
    assert b.node_of("p1").id == "W1.1" and b.node_of("p2").id == "W1.2"


def test_double_void_in_winners_bracket():
    b = Bracket(names(8), double=True)
    b.void("W1.1")
    assert sorted(b.nodes["W1.1"].out) == ["p1", "p8"]
    play(b, rng=random.Random(2))
    places = b.placements()
    assert sorted(who for _, who in places) == sorted(names(8))
    assert {who for place, who in places if place == max(p for p, _ in places)} == {"p1", "p8"}
