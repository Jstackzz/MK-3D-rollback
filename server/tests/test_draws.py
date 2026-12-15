"""A Kombat match nobody won (docs/PROTOCOL.md 1.9, the outcome "draw": its deciding round drawn online, the rule in
recomp/common/src/mk3d/draws.h): status `draw`, which counts for nobody (no casual record, no ranked set, no Elo) and
is not one of the matches that did not count; both games stay on the select screen, both have a say on the
after-match menu and both pick; King of the Hill plays the same two again and nobody leaves the hill; a tournament
plays it again."""

from __future__ import annotations

import logging

import pytest

from server.client import ServerError

from .conftest import played, run_to_go
from .test_koth import create_msg as koth_create_msg
from .test_koth import fight as koth_fight
from .test_koth import koth_lobby, lineup
from .test_results import report, setup_match
from .test_series import first_match, next_match, play
from .test_tournament import at, fight as tour_fight, node, notes, tournament


def draw(conn, match, r1=2, r2=2, fighters=None):
    msg = {"type": "result", "match": match, "outcome": "draw", "p1_rounds": r1, "p2_rounds": r2}
    if fighters is not None:
        msg.update(p1_char=fighters[0], p2_char=fighters[1])
    return conn.request(msg)


async def test_a_draw_counts_for_nobody(server, connect, udp_peers, caplog):
    sides, gos = await first_match(server, connect, udp_peers, ["Kobra", "Havik"], ranked=False)
    (c1, _), (c2, _) = sides[1], sides[2]
    match, go1 = gos[1]["match"], gos[1]
    with caplog.at_level(logging.INFO, logger="mk3d.server"):
        assert (await draw(c1, match, fighters=("3", "4")))["type"] == "result_ack"
        await draw(c2, match, fighters=("3", "4"))
        r1, r2 = await c1.expect("match_result"), await c2.expect("match_result")
    assert r1["status"] == r2["status"] == "draw"
    assert r1["winner"] is None and (r1["p1_rounds"], r1["p2_rounds"]) == (2, 2)
    assert (r1["hold"], r2["hold"]) == (True, True)  # both games wait on the select screen
    assert any("DRAW" in rec.getMessage() and match in rec.getMessage() for rec in caplog.records)
    row = server.db.match_row(match)
    assert row["status"] == "draw" and row["winner"] is None and (row["p1_rounds"], row["p2_rounds"]) == (2, 2)
    for name in (go1["p1_name"], go1["p2_name"]):
        prof = await c1.request({"type": "profile", "name": name})
        assert played(prof["stats"]) == {}  # no casual win or loss
    # the rematch: both have a say, either may ask for character select, REMATCH is the same two fighters
    s1, s2 = await c1.expect("series", state="between"), await c2.expect("series", state="between")
    assert (s1["you"], s1["them"]) == (0, 0)
    assert (s1["can_choose"], s2["can_choose"], s1["can_select"], s2["can_select"]) == (True, True, True, True)
    assert s1["same_fighters"] is True
    gos = await next_match(server, sides, s1["series"], choices=("rematch", "rematch"))
    assert (gos[1]["p1"], gos[1]["p2"]) == ("3", "4")


async def test_a_ranked_draw_moves_no_set_and_both_pick(server, connect, udp_peers):
    sides, gos = await first_match(server, connect, udp_peers, ["Shujinko", "Onaga"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    s1, s2 = await play(c1, c2, gos[1]["match"], 1, fighters=(("3.1", "4"), ("3.1", "4")))  # P1 wins one
    assert (s1["can_choose"], s2["can_choose"]) == (False, True) and s1["keeps"] is not None
    gos2 = await next_match(server, sides, s1["series"], choices=("rematch", "rematch"))
    for c in (c1, c2):
        await draw(c, gos2[1]["match"], 2, 2, fighters=("3.1", "4"))
    for c in (c1, c2):
        assert (await c.expect("match_result", match=gos2[1]["match"]))["status"] == "draw"
    s1, s2 = await c1.expect("series", state="between"), await c2.expect("series", state="between")
    # the set's score as it was; nobody lost it, so both choose, both may ask for the select screen, nobody keeps
    assert (s1["you"], s1["them"], s1["played"]) == (1, 0, 2)
    assert (s1["can_choose"], s2["can_choose"], s1["can_select"], s2["can_select"]) == (True, True, True, True)
    assert s1["keeps"] is None and s2["keeps"] is None
    series = server.series[s1["series"]]
    assert series.no_contests == 0 and series.winner_keeps is None and series.last_loser is None
    # CHARACTER SELECT: both pick (no winner keeps a fighter)
    gos3 = await next_match(server, sides, s1["series"], choices=("select", "rematch"))
    assert (gos3[1]["p1"], gos3[1]["p2"]) == ("-", "-")
    for name in ("Shujinko", "Onaga"):
        rating = server.db.rating(server.db.account_by_name(name)["id"], "mkd", "kombat")
        assert (rating["elo"], rating["wins"], rating["losses"]) == (475, 0, 0)  # nothing moved yet


async def test_draws_never_end_a_set_as_matches_that_did_not_count(server, connect, udp_peers):
    server.cfg.series_max_no_contest = 2
    sides, gos = await first_match(server, connect, udp_peers, ["Kai", "Sareena"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    match = gos[1]["match"]
    for n in range(3):
        for c in (c1, c2):
            await draw(c, match)
        s1 = await c1.expect("series", state="between")
        c2.take_all("series")
        assert s1["played"] == n + 1
        match = (await next_match(server, sides, s1["series"]))[1]["match"]
    # one that did not count, then another: those end the set (series_max_no_contest), the draws before did not
    for c in (c1, c2):
        await c.request({"type": "result", "match": match, "outcome": "desync", "frame": 40})
    s1 = await c1.expect("series", state="between")
    c2.take_all("series")
    match = (await next_match(server, sides, s1["series"]))[1]["match"]
    for c in (c1, c2):
        await c.request({"type": "result", "match": match, "outcome": "desync", "frame": 40})
    over = await c1.expect("series", state="over")
    assert over["outcome"] == "void"


async def test_a_draw_against_a_winner_or_other_rounds_is_disputed(server, connect, udp_peers):
    sides, match = await setup_match(server, connect, udp_peers, ["Darrius", "Dairou"], ranked=False)
    (c1, _), (c2, _) = sides[1], sides[2]
    await draw(c1, match, 2, 2)
    await report(c2, match, 1, 2, 1)
    assert (await c1.expect("match_result"))["status"] == "disputed"
    sides, match = await setup_match(server, connect, udp_peers, ["Kenshi", "Ashrah"], ranked=False)
    (c1, _), (c2, _) = sides[1], sides[2]
    await draw(c1, match, 2, 2)
    await draw(c2, match, 1, 1)
    assert (await c1.expect("match_result"))["status"] == "disputed"
    # against a desync it did not count
    sides, match = await setup_match(server, connect, udp_peers, ["Sindel", "Jade"], ranked=False)
    (c1, _), (c2, _) = sides[1], sides[2]
    await c1.request({"type": "result", "match": match, "outcome": "desync", "frame": 900})
    await draw(c2, match)
    assert (await c1.expect("match_result"))["status"] == "no_contest"


async def test_a_draw_report_names_its_rounds(server, connect, udp_peers):
    sides, match = await setup_match(server, connect, udp_peers, ["Kitana", "Mileena"], ranked=False)
    c1, _ = sides[1]
    with pytest.raises(ServerError) as exc:
        await c1.request({"type": "result", "match": match, "outcome": "draw"})
    assert exc.value.code == "bad_request"
    with pytest.raises(ServerError) as exc:
        await c1.request({"type": "result", "match": match, "outcome": "drawn", "p1_rounds": 1, "p2_rounds": 1})
    assert exc.value.code == "bad_request"


async def test_king_of_the_hill_draw_keeps_both_on(server, connect, udp_peers):
    code, c = await koth_lobby(server, connect, ["Sindel", "Jade", "Tanya"])
    await koth_fight(server, udp_peers, c, ["Sindel", "Jade"], "Jade")  # Jade is king, Tanya next
    lobby = server.lobbies[code]
    lobby.rating = None  # nobody needs to rate here
    players, line, _ = lineup(server, code)
    assert players == ["Jade", "Tanya"] and line == ["Sindel"]
    for n in players:
        await c[n].request({"type": "lobby_ready", "ready": True})
    gos = dict(zip(players, await run_to_go(server, [(c[n], await udp_peers()) for n in players])))
    for n in players:
        await draw(c[n], gos[n]["match"], 1, 1)
    for n in players:
        result = await c[n].expect("match_result", match=gos[n]["match"])
        assert result["status"] == "draw" and result["hold"] is True  # nobody leaves the hill: both stay on select
    # the same two again, the king as before, nobody to rate
    assert lineup(server, code)[:2] == (["Jade", "Tanya"], ["Sindel"])
    assert lobby.king.session.name == "Jade" and lobby.rating is None


async def test_a_tournament_draw_is_played_again(server, connect, udp_peers):
    server.cfg.tournament_retries = 0  # a match that did not count once would put both out
    code, conns = await tournament(server, connect, 4)
    t = server.tournaments[code]
    players, _ = node(server, code, "W1.1")
    for _ in range(2):  # as often as it takes: a draw is no try
        for n in players:
            await conns[n].request({"type": "tournament_ready", "ready": True})
        gos = await run_to_go(server, [(conns[n], await udp_peers()) for n in players])
        for n, go in zip(players, gos):
            await draw(conns[n], go["match"])
        for n, go in zip(players, gos):
            result = await conns[n].expect("match_result", match=go["match"])
            assert result["status"] == "draw" and result["hold"] is False  # back to the tournament's room
        await conns[players[0]].expect("tournament",
                                       pred=lambda m: at(m, "W1.1") == "ready" and at(m, "W1.1", "ready_in"))
        assert t.bracket.nodes["W1.1"].state == "ready" and t.tries.get("W1.1", 0) == 0
    a, b = players
    assert f"{a} and {b}: a draw, nobody won the match. Ready again to play it." in notes(server, code)
    winner, _ = await tour_fight(server, udp_peers, conns, code, "W1.1", 1)
    assert winner == b and t.member(t.bracket.nodes["W1.1"].winner).name == b
