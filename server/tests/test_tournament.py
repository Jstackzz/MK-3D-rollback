"""Tournaments (docs/PROTOCOL.md 1.15): 8 or 16 players, single or double elimination, the server's own bracket.
Created, listed, joined (by code, the quick way, with a password); started when full or early by the creator (byes);
bracket matches started by both players' ready, several at the same time; forfeits, leaving, dropped connections,
matches that do not count, watching, the results."""

from __future__ import annotations

import asyncio
import base64

import pytest

from server.client import ServerError

from .conftest import run_to_go
from .test_spectate import own_inputs

NAMES = ["Raiden", "Kitana", "Jax", "Sonya", "Kano", "Mileena", "Baraka", "Reptile", "Kenshi", "Frost", "Nitara",
         "Drahmin", "Mavado", "Hsu_Hao", "Li_Mei", "Bo_Rai_Cho"]


def create_msg(**kw):
    return {"type": "tournament_create", "game": "mkd", "size": 8, **kw}


async def tournament(server, connect, count, *, start=True, **kw):
    """A tournament created by the first name with `count` players in it; started (by being full, or early by its
    creator) unless `start` is False. Returns its code and the connections by name."""
    server.cfg.tournament_countdown = 0.05
    conns = {n: await connect(n) for n in NAMES[:count]}
    host, *rest = conns
    code = (await conns[host].request(create_msg(**kw)))["tournament"]["id"]
    for n in rest:
        await conns[n].request({"type": "tournament_join", "tournament": code, "password": kw.get("password", "")})
    t = server.tournaments[code]
    if start and t.state == "open":
        await conns[host].request({"type": "tournament_start"})
    return code, conns


def node(server, code, node_id):
    t = server.tournaments[code]
    n = t.bracket.nodes[node_id]
    return [t.member(who).name if isinstance(who, int) else None for who in n.slots], n


async def fight(server, udp_peers, conns, code, node_id, winner=0, *, rounds=(2, 0)):
    """Both players of a bracket match ready; it runs and its `winner` (0: the first player, 1: the second) wins it.
    Returns the two names, the winner first."""
    players, _ = node(server, code, node_id)
    for n in players:
        await conns[n].request({"type": "tournament_ready", "ready": True})
    gos = await run_to_go(server, [(conns[n], await udp_peers()) for n in players])
    assert gos[0]["lobby"] == code and gos[0]["feed"] is True and gos[0]["death_traps"] is False
    assert (gos[0]["p1_name"], gos[0]["p2_name"]) == tuple(players)
    score = rounds if winner == 0 else rounds[::-1]
    for n, go in zip(players, gos):
        await conns[n].request({"type": "result", "match": go["match"], "winner": winner + 1,
                                "p1_rounds": score[0], "p2_rounds": score[1]})
    for n, go in zip(players, gos):
        result = await conns[n].expect("match_result", match=go["match"])
        assert result["status"] == "agreed" and result["hold"] is False  # back to the tournament's room
    return players[winner], players[1 - winner]


def at(msg, node_id, key="state"):
    """A tournament message's bracket match, one of its fields (None before the bracket is drawn)."""
    return next((m[key] for m in msg["tournament"]["matches"] if m["id"] == node_id), None)


def notes(server, code):
    return [c["text"] for c in server.tournaments[code].chat if c["from"] == ""]


async def test_create_list_join_and_who_may(server, connect):
    host = await connect("Raiden")
    made = (await host.request(create_msg(size=8, double=True, rounds=5, name="Friday")))["tournament"]
    code = made["id"]
    assert (made["name"], made["host"], made["size"], made["double"], made["rounds"], made["state"]) == (
        "Friday", "Raiden", 8, True, 5, "open")
    assert [m["name"] for m in made["members"]] == ["Raiden"] and made["matches"] == [] and made["locked"] is False
    private = await connect("Kitana")
    locked = (await private.request(create_msg(password="1234")))["tournament"]["id"]
    with pytest.raises(ServerError) as exc:
        await host.request(create_msg())  # one at a time
    assert exc.value.code == "busy"
    for bad in ({"size": 1}, {"size": 17}, {"rounds": 2}, {"game": "nope"}):
        other = await connect()
        await other.register(f"bad{list(bad)[0]}{list(bad.values())[0]}", "test-password-1")
        with pytest.raises(ServerError):
            await other.request(create_msg(**bad))

    guest = await connect("Jax")
    listed = (await guest.request({"type": "tournament_list", "game": "mkd"}))["tournaments"]
    assert {(t["id"], t["host"], t["players"], t["size"], t["locked"], t["state"]) for t in listed} == {
        (code, "Raiden", 1, 8, False, "open"), (locked, "Kitana", 1, 8, True, "open")}
    assert (await guest.request({"type": "tournament_list", "game": "mka"}))["tournaments"] == []
    with pytest.raises(ServerError) as exc:
        await guest.request({"type": "tournament_join", "tournament": locked, "password": "nope"})
    assert exc.value.code == "bad_password"
    with pytest.raises(ServerError) as exc:
        await guest.request({"type": "tournament_join", "tournament": "ZZZZZ"})
    assert exc.value.code == "no_such_tournament"
    # the quick way: the open public one
    joined = (await guest.request({"type": "tournament_quick", "game": "mkd"}))["tournament"]
    assert joined["id"] == code and sorted(m["name"] for m in joined["members"]) == ["Jax", "Raiden"]
    with pytest.raises(ServerError) as exc:
        await (await connect("Sonya")).request({"type": "tournament_quick", "game": "mka"})
    assert exc.value.code == "no_tournament"
    # in a tournament: no search, no lobby
    for msg in ({"type": "queue_join", "game": "mkd", "mode": "kombat", "ranked": False, "region": "eu"},
                {"type": "lobby_create", "name": "x", "game": "mkd", "mode": "kombat", "region": "eu"}):
        with pytest.raises(ServerError) as exc:
            await guest.request(msg)
        assert exc.value.code == "busy"
    # a launcher from before tournaments sees them in no menu, and cannot join
    old = await connect("Kano", features=("koth", "players"))
    with pytest.raises(ServerError) as exc:
        await old.request({"type": "tournament_join", "tournament": code})
    assert exc.value.code == "update_needed"
    # only the creator starts it or shuffles
    with pytest.raises(ServerError) as exc:
        await guest.request({"type": "tournament_start"})
    assert exc.value.code == "not_host"
    shuffled = (await host.request({"type": "tournament_shuffle"}))["tournament"]
    assert sorted(m["name"] for m in shuffled["members"]) == ["Jax", "Raiden"]
    # chat, with the tournament's own lines
    await guest.request({"type": "tournament_chat", "text": "  good   luck  "})
    line = await host.expect("tournament_chat", pred=lambda m: m["from"] == "Jax")
    assert line["text"] == "good luck" and line["tournament"] == code
    assert "Jax joined (2 of 8)." in notes(server, code)
    # leaving an open one: out of the draw; the creator's place goes to the next; empty, it closes
    await host.request({"type": "tournament_leave"})
    state = (await guest.expect("tournament", pred=lambda m: len(m["tournament"]["members"]) == 1))["tournament"]
    assert state["host"] == "Jax"
    await guest.request({"type": "tournament_leave"})
    assert code not in server.tournaments and list(server.tour_of.values()) == [server.tournaments[locked]]


async def test_eight_players_single_elimination_to_the_end(server, connect, udp_peers):
    code, conns = await tournament(server, connect, 8)  # full: it started by itself
    t = server.tournaments[code]
    assert t.state == "running" and t.bracket.size == 8
    state = (await conns["Raiden"].expect("tournament", pred=lambda m: m["tournament"]["state"] == "running"))["tournament"]
    first = [m for m in state["matches"] if m["round"] == 1]
    assert [m["id"] for m in first] == ["W1.1", "W1.2", "W1.3", "W1.4"]
    assert all(m["state"] == "ready" and m["round_name"] == "Quarterfinals" and m["ready_in"] > 80 for m in first)
    assert sorted(n for m in first for n in (m["a"], m["b"])) == sorted(NAMES[:8])
    assert all(mem["match"] for mem in state["members"])
    # the four quarterfinals at the same time
    won = await asyncio.gather(*[fight(server, udp_peers, conns, code, f"W1.{i}", winner=i % 2) for i in range(1, 5)])
    assert node(server, code, "W2.1")[0] == [won[0][0], won[1][0]]
    # a player with no match to play cannot ready, an eliminated one neither
    with pytest.raises(ServerError) as exc:
        await conns[won[0][1]].request({"type": "tournament_ready", "ready": True})
    assert exc.value.code == "no_match"
    semi = await asyncio.gather(*[fight(server, udp_peers, conns, code, f"W2.{i}", rounds=(2, 1)) for i in (1, 2)])
    champion, second = await fight(server, udp_peers, conns, code, "W3.1")
    assert t.state == "done"
    done = (await conns[champion].expect("tournament", pred=lambda m: m["tournament"]["state"] == "done"))["tournament"]
    assert [(r["place"], r["name"]) for r in done["results"][:2]] == [(1, champion), (2, second)]
    assert [r["place"] for r in done["results"]] == [1, 2, 3, 3, 5, 5, 5, 5]
    assert {r["name"] for r in done["results"] if r["place"] == 3} == {semi[0][1], semi[1][1]}
    final = next(m for m in done["matches"] if m["id"] == "W3.1")
    assert (final["winner"], final["score"], final["state"], final["how"]) == (champion, [2, 0], "done", "played")
    told = notes(server, code)
    assert "The tournament starts: 8 players, single elimination." in told
    assert f"Final: {champion} VS {second}." in told and f"{champion} beat {second} 2-0 (Final)." in told
    assert told[-1] == f"{champion} wins the tournament!"
    # like Kasual: the matches are in the casual record, and nobody's Elo moved
    profile = await conns[champion].request({"type": "profile", "name": champion})
    stats = profile["stats"]["mkd"]["kombat"]
    assert stats["casual"]["wins"] == 3 and stats["ranked"]["wins"] == 0 and stats["ranked"]["losses"] == 0
    # the room stays for the results, then closes
    server.cfg.tournament_linger = 0.0
    t.closes_at = 0.0
    left = await conns[second].expect("tournament_left")
    assert left["reason"] == "closed" and code not in server.tournaments and not server.tour_of


@pytest.mark.parametrize("double", [False, True])
async def test_two_players(server, connect, udp_peers, double):
    # no size asked for: it holds sixteen, and its creator starts it with whoever is there, two at the least
    server.cfg.tournament_countdown = 0.05
    host = await connect("Raiden")
    made = (await host.request({"type": "tournament_create", "game": "mkd", "double": double}))["tournament"]
    assert (made["size"], made["min_players"]) == (16, 2)
    code = made["id"]
    with pytest.raises(ServerError) as exc:
        await host.request({"type": "tournament_start"})  # alone
    assert exc.value.code == "not_enough"
    guest = await connect("Kitana")
    await guest.request({"type": "tournament_join", "tournament": code})
    conns = {"Raiden": host, "Kitana": guest}
    state = (await host.request({"type": "tournament_start"}))["tournament"]
    t = server.tournaments[code]
    assert state["state"] == "running" and t.bracket.size == 4
    # the walkovers past the two byes are in no list; the one match to play is the two players'
    assert [n.id for n in t.bracket.ready()] == ["W2.1"]
    champion, second = await fight(server, udp_peers, conns, code, "W2.1")
    assert {champion, second} == {"Raiden", "Kitana"}
    if double:
        assert t.state == "running" and [n.id for n in t.bracket.ready()] == ["GF"]
        # the one who lost wins the grand final: each has lost once, and the reset decides
        assert await fight(server, udp_peers, conns, code, "GF", winner=1) == (second, champion)
        assert [n.id for n in t.bracket.ready()] == ["GF2"]
        champion, second = await fight(server, udp_peers, conns, code, "GF2")
    assert t.state == "done"
    done = (await guest.expect("tournament", pred=lambda m: m["tournament"]["state"] == "done"))["tournament"]
    assert [(r["place"], r["name"]) for r in done["results"]] == [(1, champion), (2, second)]
    assert not any("bye" in line.lower() or "forfeit" in line for line in notes(server, code))


async def test_three_players(server, connect, udp_peers):
    code, conns = await tournament(server, connect, 3, size=16)
    t = server.tournaments[code]
    # the first seed walks over; the other two play, and the winner meets the first seed in the final
    assert t.bracket.size == 4 and [n.id for n in t.bracket.ready()] == ["W1.2"]
    winner, third = await fight(server, udp_peers, conns, code, "W1.2")
    champion, second = await fight(server, udp_peers, conns, code, "W2.1", winner=1)
    assert champion == winner and t.state == "done"
    done = (await conns[third].expect("tournament", pred=lambda m: m["tournament"]["state"] == "done"))["tournament"]
    assert [(r["place"], r["name"]) for r in done["results"]] == [(1, champion), (2, second), (3, third)]


async def test_sixteen_start_it_by_themselves(server, connect, udp_peers):
    # no size asked for: the sixteenth player to join starts it
    code, conns = await tournament(server, connect, 15, start=False, size=16)
    t = server.tournaments[code]
    assert t.state == "open" and t.size == 16
    await (await connect("Sixteenth")).request({"type": "tournament_join", "tournament": code})
    assert t.state == "running" and t.bracket.size == 16
    with pytest.raises(ServerError) as exc:
        await (await connect("Late")).request({"type": "tournament_join", "tournament": code})
    assert exc.value.code == "tournament_started"


async def test_started_early_with_byes(server, connect, udp_peers):
    code, conns = await tournament(server, connect, 5, size=16)
    t = server.tournaments[code]
    assert t.bracket.size == 8  # five players: a bracket of eight with three byes, not sixteen
    byes = [n for n in t.bracket.nodes.values() if n.how == "bye"]
    # seeds 1 to 3 walk over; seeds 2 and 3 meet in a semifinal at once, beside the one quarterfinal
    assert len(byes) == 3 and [n.id for n in t.bracket.ready()] == ["W1.2", "W2.2"]
    with pytest.raises(ServerError) as exc:
        await (await connect("Late")).request({"type": "tournament_join", "tournament": code})
    assert exc.value.code == "tournament_started"
    while not t.bracket.done:
        await fight(server, udp_peers, conns, code, t.bracket.ready()[0].id)
    assert len(t.bracket.placements()) == 5
    assert not any("bye" in line.lower() or "forfeit" in line for line in notes(server, code))


async def test_not_ready_in_time_forfeits(server, connect, udp_peers):
    code, conns = await tournament(server, connect, 4)
    t = server.tournaments[code]
    (a, b), _ = node(server, code, "W1.1")
    await conns[a].request({"type": "tournament_ready", "ready": True})
    t.ready_by["W1.1"] = 0.0  # time is up: the one who was not ready forfeits
    await conns[a].expect("tournament", pred=lambda m: at(m, "W1.1") == "done")
    first = t.bracket.nodes["W1.1"]
    assert first.how == "forfeit" and t.member(first.winner).name == a
    assert f"{a} advanced: {b} forfeited (Semifinals)." in notes(server, code)
    # neither ready: both are out, and the final's other player has nobody to play
    t.ready_by["W1.2"] = 0.0
    await conns[a].expect("tournament", pred=lambda m: m["tournament"]["state"] == "done")
    assert t.bracket.champion == first.winner
    results = (await conns[b].expect("tournament", pred=lambda m: m["tournament"]["state"] == "done"))["tournament"]["results"]
    assert [(r["place"], r["name"]) for r in results][:1] == [(1, a)] and len(results) == 4


async def test_leaving_a_running_tournament(server, connect, udp_peers):
    code, conns = await tournament(server, connect, 8)
    t = server.tournaments[code]
    creator = "Raiden"
    account = next(m.account_id for m in t.members if m.name == creator)
    (a, b), _ = node(server, code, t.bracket.node_of(account).id)
    other = b if a == creator else a
    # the creator leaves: nothing happens to the tournament but their own match, which goes to the other player
    left = await conns[creator].request({"type": "tournament_leave"})
    assert left["type"] == "tournament_left"
    state = (await conns[other].expect("tournament", pred=lambda m: any(
        mem["name"] == creator and mem["out"] for mem in m["tournament"]["members"])))["tournament"]
    assert state["state"] == "running" and state["host"] == creator
    assert f"{creator} left the tournament." in notes(server, code)
    assert any(f"{other} advanced: {creator} forfeited" in line for line in notes(server, code))
    # free again at once: a lobby of their own
    await conns[creator].request({"type": "lobby_create", "name": "x", "game": "mkd", "mode": "kombat", "region": "eu"})
    while not t.bracket.done:
        await fight(server, udp_peers, conns, code, t.bracket.ready()[0].id)
    assert len(t.bracket.placements()) == 8 and t.state == "done"
    # everyone gone: the room closes without waiting
    for n in NAMES[1:8]:
        await conns[n].request({"type": "tournament_leave"})
    assert code not in server.tournaments and not server.tour_of


async def test_a_dropped_connection_keeps_its_place_for_a_while(server, connect, udp_peers):
    code, conns = await tournament(server, connect, 4)
    t = server.tournaments[code]
    (a, b), _ = node(server, code, "W1.1")
    token = conns[a].account["token"]
    await conns[a].close()
    state = (await conns[b].expect("tournament", pred=lambda m: any(
        not mem["here"] for mem in m["tournament"]["members"])))["tournament"]
    assert state["state"] == "running" and not any(mem["out"] for mem in state["members"])
    back = await connect()
    back.account = await back.request({"type": "auth", "token": token})
    pushed = (await back.expect("tournament"))["tournament"]
    assert pushed["id"] == code and all(mem["here"] for mem in pushed["members"])
    conns[a] = back
    winner, _ = await fight(server, udp_peers, conns, code, "W1.1")
    assert winner == a
    # away longer than the grace: out, the match goes to the other player
    (c, d), _ = node(server, code, "W1.2")
    server.cfg.tournament_rejoin_grace = 0.0
    await conns[c].close()
    await conns[d].expect("tournament", pred=lambda m: any(mem["name"] == c and mem["out"]
                                                           for mem in m["tournament"]["members"]))
    assert t.member(t.bracket.nodes["W1.2"].winner).name == d
    # an open tournament: the place is given up after the grace
    server.cfg.tournament_rejoin_grace = 60.0
    solo = await connect("Solo")
    open_code = (await solo.request(create_msg()))["tournament"]["id"]
    guest = await connect("Guest")
    await guest.request({"type": "tournament_join", "tournament": open_code})
    await guest.close()
    await solo.expect("tournament", pred=lambda m: any(not mem["here"] for mem in m["tournament"]["members"]))
    assert len(server.tournaments[open_code].members) == 2
    server.cfg.tournament_rejoin_grace = 0.0
    await solo.expect("tournament", pred=lambda m: len(m["tournament"]["members"]) == 1)


async def test_double_elimination_with_a_grand_final_reset(server, connect, udp_peers):
    code, conns = await tournament(server, connect, 4, double=True)
    t = server.tournaments[code]
    (a, b), _ = node(server, code, "W1.1")
    (c, d), _ = node(server, code, "W1.2")
    await asyncio.gather(fight(server, udp_peers, conns, code, "W1.1"), fight(server, udp_peers, conns, code, "W1.2"))
    # the winners final and the first losers match at the same time
    await asyncio.gather(fight(server, udp_peers, conns, code, "W2.1"), fight(server, udp_peers, conns, code, "L1.1"))
    assert node(server, code, "L2.1")[0] == [b, c]
    await fight(server, udp_peers, conns, code, "L2.1", winner=1)  # c comes back
    assert node(server, code, "GF")[0] == [a, c]
    await fight(server, udp_peers, conns, code, "GF", winner=1)  # and wins the first grand final: a reset
    assert t.state == "running" and node(server, code, "GF2")[0] == [a, c]
    assert f"Grand Final Reset: {a} VS {c}." in notes(server, code)
    await fight(server, udp_peers, conns, code, "GF2", winner=1)
    state = (await conns[a].expect("tournament", pred=lambda m: m["tournament"]["state"] == "done"))["tournament"]
    assert [(r["place"], r["name"]) for r in state["results"]] == [(1, c), (2, a), (3, b), (4, d)]
    assert [m["id"] for m in state["matches"]] == ["W1.1", "W1.2", "W2.1", "L1.1", "L2.1", "GF", "GF2"]


async def test_a_match_left_or_out_of_step(server, connect, udp_peers):
    server.cfg.tournament_retries = 1
    code, conns = await tournament(server, connect, 4)
    t = server.tournaments[code]

    async def start(node_id):
        players, _ = node(server, code, node_id)
        for n in players:
            await conns[n].request({"type": "tournament_ready", "ready": True})
        return players, await run_to_go(server, [(conns[n], await udp_peers()) for n in players])

    # a player's game closes during the match: it is the other player's
    (a, b), gos = await start("W1.1")
    await conns[a].request({"type": "result", "match": gos[0]["match"], "outcome": "left"})
    await conns[b].expect("match_result", match=gos[1]["match"])
    first = t.bracket.nodes["W1.1"]
    assert first.how == "forfeit" and t.member(first.winner).name == b
    # the games part (a desync): it does not count and is played again; a second time, and both are out
    (c, d), gos = await start("W1.2")
    for n, go in zip((c, d), gos):
        await conns[n].request({"type": "result", "match": go["match"], "outcome": "desync", "frame": 100})
    await conns[c].expect("tournament", pred=lambda m: at(m, "W1.2") == "ready" and at(m, "W1.2", "ready_in"))
    assert t.bracket.nodes["W1.2"].state == "ready" and t.tries["W1.2"] == 1
    assert f"{c} and {d}: the match did not count. Ready again to play it." in notes(server, code)
    winner, _ = await fight(server, udp_peers, conns, code, "W1.2")
    assert winner == c
    (_, _), gos = await start("W2.1")
    for n, go in zip((b, c), gos):
        await conns[n].request({"type": "result", "match": go["match"], "outcome": "desync", "frame": 100})
    await conns[b].expect("tournament", pred=lambda m: at(m, "W2.1") == "ready" and not any(at(m, "W2.1", "ready")))
    (_, _), gos = await start("W2.1")
    for n, go in zip((b, c), gos):
        await conns[n].request({"type": "result", "match": go["match"], "outcome": "desync", "frame": 100})
    await conns[b].expect("tournament", pred=lambda m: m["tournament"]["state"] == "done")
    assert t.bracket.champion is None and len(t.bracket.placements()) == 4


async def test_watching_a_match(server, connect, udp_peers):
    code, conns = await tournament(server, connect, 4)
    t = server.tournaments[code]
    winner, loser = await fight(server, udp_peers, conns, code, "W1.1")
    players, _ = node(server, code, "W1.2")
    with pytest.raises(ServerError) as exc:
        await conns[loser].request({"type": "tournament_watch", "match": "W1.2"})  # not being played yet
    assert exc.value.code == "no_match"
    with pytest.raises(ServerError) as exc:
        await conns[players[0]].request({"type": "tournament_watch", "match": "W1.2"})  # their own to play
    assert exc.value.code == "busy"
    for n in players:
        await conns[n].request({"type": "tournament_ready", "ready": True})
    gos = await run_to_go(server, [(conns[n], await udp_peers()) for n in players])
    state = (await conns[loser].expect("tournament", pred=lambda m: at(m, "W1.2", "match")))["tournament"]
    assert state["matches"][1]["state"] == "playing" and state["matches"][1]["match"] == gos[0]["match"]
    # the eliminated player and the one waiting for the final both watch it
    for n in (loser, winner):
        watching = await conns[n].request({"type": "tournament_watch", "match": "W1.2"})
        assert watching["match"] == "W1.2"
        spec = await conns[n].expect("spectate")
        assert (spec["match"], spec["lobby"], spec["p1_name"], spec["p2_name"]) == (gos[0]["match"], code, *players)
    data = base64.b64encode(own_inputs(0, 0, 4)).decode("ascii")
    conns[players[0]].send({"type": "feed", "match": gos[0]["match"], "data": data})
    assert (await conns[loser].expect("spectate_feed"))["data"] == data
    await conns[winner].expect("spectate_feed")
    await conns[winner].request({"type": "tournament_watch", "match": ""})  # stops
    conns[players[1]].send({"type": "feed", "match": gos[0]["match"],
                            "data": base64.b64encode(own_inputs(1, 0, 4)).decode("ascii")})
    await conns[loser].expect("spectate_feed")
    for n, go in zip(players, gos):
        await conns[n].request({"type": "result", "match": go["match"], "winner": 1, "p1_rounds": 2, "p2_rounds": 0})
    end = await conns[loser].expect("spectate_end")
    assert end["status"] == "agreed" and end["winner"] == 1
    await asyncio.sleep(0.1)
    assert not conns[winner].take_all("spectate_feed") and not conns[winner].take_all("spectate_end")
    assert t.bracket.nodes["W2.1"].state == "ready"


@pytest.mark.parametrize("double", [False, True])
async def test_sixteen_players(server, connect, udp_peers, double):
    code, conns = await tournament(server, connect, 16, size=16, double=double, rounds=1)
    t = server.tournaments[code]
    assert t.state == "running" and t.bracket.size == 16
    played = 0
    while not t.bracket.done:
        ready = [n.id for n in t.bracket.ready()]
        await asyncio.gather(*[fight(server, udp_peers, conns, code, n, winner=(played + i) % 2, rounds=(1, 0))
                               for i, n in enumerate(ready)])
        played += len(ready)
    assert played == (15 if not double else 30 + (t.bracket.nodes["GF2"].state == "done"))
    places = [p for p, _ in t.bracket.placements()]
    assert places == ([1, 2, 3, 3] + [5] * 4 + [9] * 8 if not double else
                      [1, 2, 3, 4, 5, 5, 7, 7, 9, 9, 9, 9, 13, 13, 13, 13])
    state = (await conns["Raiden"].expect("tournament", pred=lambda m: m["tournament"]["state"] == "done"))["tournament"]
    assert len(state["results"]) == 16 and len(state["matches"]) == (15 if not double else 31)
