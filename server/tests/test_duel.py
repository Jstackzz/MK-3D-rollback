"""Private matches (docs/PROTOCOL.md 1.10.4): a room for two, private (its code or an invite) or on the list, whose first
match is readied up for as a lobby's and whose next ones are a Kasual series': the score, REMATCH, CHARACTER SELECT and
MAIN MENU."""

from __future__ import annotations

import asyncio

import pytest

from server.client import ServerError

from .conftest import run_to_go
from .test_invites import in_game
from .test_series import next_match, play

OLD_FEATURES = ("koth", "players", "tournament", "invite")  # a 2.0.22 launcher: no private matches


def duel_msg(game: str = "mkda", **kw) -> dict:
    return {"type": "lobby_create", "name": "Raiden's match", "game": game, "mode": "kombat", "password": "",
            "rounds": 3, "region": "eu", "character": "", "duel": True, "private": True, **kw}


async def room(server, connect, udp_peers, **kw):
    """Raiden's private match with Kenshi in it: both connections (with their UDP) and the room."""
    host, guest = await connect("Raiden"), await connect("Kenshi")
    lobby = (await host.request(duel_msg(**kw)))["lobby"]
    await guest.request({"type": "lobby_join", "lobby": lobby["id"], "character": ""})
    return (host, await udp_peers()), (guest, await udp_peers()), server.lobbies[lobby["id"]]


async def start(server, a, b):
    """Both ready up, the match goes: its match_go by side, and the players by side (the host is player 1)."""
    for conn, _ in (a, b):
        await conn.request({"type": "lobby_ready", "ready": True})
    gos = await run_to_go(server, [a, b])
    return {go["side"]: go for go in gos}, {gos[0]["side"]: a, gos[1]["side"]: b}


async def first(server, connect, udp_peers, winner=1, **kw):
    a, b, lobby = await room(server, connect, udp_peers, **kw)
    gos, sides = await start(server, a, b)
    s1, s2 = await play(sides[1][0], sides[2][0], gos[1]["match"], winner, (("SCORPION", "KENSHI"),) * 2)
    return sides, lobby, s1, s2


async def test_the_room(server, connect):
    host, guest, third = await connect("Raiden"), await connect("Kenshi"), await connect("Mavado")
    assert "duel" in host.welcome["features"]
    lobby = (await host.request(duel_msg(rounds=5, password="1234")))["lobby"]
    assert lobby["duel"] and lobby["private"] and lobby["rounds"] == 5 and lobby["max_spectators"] == 0
    assert not lobby["locked"] and not lobby["koth"]
    # private: not on the list, joined by its code; one on one, nobody watches
    assert (await guest.request({"type": "lobby_list", "game": "mkda"}))["lobbies"] == []
    with pytest.raises(ServerError) as err:
        await guest.request({"type": "lobby_join", "lobby": lobby["id"], "spectate": True})
    assert err.value.code == "bad_request"
    await guest.request({"type": "lobby_join", "lobby": lobby["id"]})
    for spectate in (False, True):
        with pytest.raises(ServerError) as err:
            await third.request({"type": "lobby_join", "lobby": lobby["id"], "spectate": spectate})
        assert err.value.code == "lobby_full"
    with pytest.raises(ServerError) as err:
        await guest.request({"type": "lobby_role", "role": "spectator"})
    assert err.value.code == "bad_request"
    # the host goes: the room is the other's, under their name, and has a place again
    await host.request({"type": "lobby_leave"})
    state = (await guest.expect("lobby", pred=lambda m: m["lobby"]["host"] == "Kenshi"))["lobby"]
    assert state["name"] == "Kenshi's match" and state["state"] == "open"
    await third.request({"type": "lobby_join", "lobby": lobby["id"]})


async def test_a_public_one_is_listed_for_launchers_that_know_it(server, connect):
    host, guest = await connect("Raiden"), await connect("Kenshi")
    old = await connect("Mavado", features=OLD_FEATURES)
    lobby = (await host.request(duel_msg(private=False)))["lobby"]
    assert lobby["private"] is False
    listed = (await guest.request({"type": "lobby_list", "game": "mkda"}))["lobbies"]
    assert [(lb["id"], lb["duel"], lb["rounds"], lb["state"]) for lb in listed] == [(lobby["id"], True, 3, "open")]
    assert (await old.request({"type": "lobby_list", "game": "mkda"}))["lobbies"] == []
    for msg in ({"type": "lobby_join", "lobby": lobby["id"]}, duel_msg()):
        with pytest.raises(ServerError) as err:
            await old.request(msg)
        assert err.value.code == "update_needed"
    await guest.request({"type": "lobby_join", "lobby": lobby["id"]})


@pytest.mark.parametrize("kw", [{"mode": "sparring"}, {"koth": True}, {"game": "mkd", "mode": "chess"}])
async def test_it_is_kombat_only(connect, kw):
    host = await connect("Raiden")
    with pytest.raises(ServerError) as err:
        await host.request(duel_msg(**kw))
    assert err.value.code == "bad_mode"


async def test_invites(server, connect):
    host, friend, other = await connect("Raiden"), await connect("Kenshi"), await connect("Mavado")
    old = await connect("Drahmin", features=OLD_FEATURES)
    for conn in (host, friend, other, old):
        await in_game(conn, "mkda")
    await host.request(duel_msg())
    players = (await host.request({"type": "lobby_invitable"}))["players"]
    assert [p["name"] for p in players] == ["Kenshi", "Mavado"]  # not the launcher from before private matches
    for name in ("Kenshi", "Mavado"):
        await host.request({"type": "lobby_invite", "name": name})
    got, late = await friend.expect("lobby_invited"), await other.expect("lobby_invited")
    assert got["duel"] is True and got["koth"] is False
    state = await friend.request({"type": "lobby_invite_answer", "invite": got["invite"], "accept": True})
    assert [m["spectator"] for m in state["lobby"]["members"]] == [False, False]
    # two players: the other invite is over, and no more go out
    server._tick_invites(0.0)
    assert (await other.expect("lobby_invite_gone"))["invite"] == late["invite"]
    with pytest.raises(ServerError) as err:
        await host.request({"type": "lobby_invite", "name": "Mavado"})
    assert err.value.code == "lobby_full"


async def test_the_score_goes_on_as_in_kasual(server, connect, udp_peers):
    sides, lobby, s1, s2 = await first(server, connect, udp_peers, rounds=5)
    (c1, _), (c2, _) = sides[1], sides[2]
    # the after-match menu's: between two matches, the score, both with a say, in the room all along
    assert s1["state"] == "between" and not s1["ranked"] and s1["lobby"] == lobby.id
    assert (s1["you"], s1["them"], s2["you"], s2["them"]) == (1, 0, 0, 1)
    assert s1["can_select"] and s2["can_select"] and s1["can_choose"] and s2["can_choose"]
    assert lobby.state == "in_match" and lobby.match is None
    with pytest.raises(ServerError) as err:  # the room's READY is not how it goes on
        await c1.request({"type": "lobby_ready", "ready": True})
    assert err.value.code == "busy"

    gos = await next_match(server, sides, s1["series"])  # REMATCH from both: the same fighters, straight in
    assert (gos[1]["p1"], gos[1]["p2"]) == ("SCORPION", "KENSHI")
    assert gos[1]["rounds"] == 5 and gos[1]["lobby"] == lobby.id and gos[1]["feed"] is False
    assert lobby.match is not None and lobby.match.series is lobby.series
    s1, s2 = await play(c1, c2, gos[1]["match"], 2)
    assert (s1["you"], s1["them"], s1["played"]) == (1, 1, 2)

    gos = await next_match(server, sides, s1["series"], (None, "select"))  # CHARACTER SELECT from one: both pick
    assert (gos[1]["p1"], gos[1]["p2"]) == ("-", "-")
    s1, _ = await play(c1, c2, gos[1]["match"], 2)
    assert (s1["you"], s1["them"], s1["played"]) == (1, 2, 3)


async def test_a_first_match_holds_both_games_for_the_menu(server, connect, udp_peers):
    a, b, _ = await room(server, connect, udp_peers)
    gos, sides = await start(server, a, b)
    for side in (1, 2):
        await sides[side][0].request({"type": "result", "match": gos[side]["match"], "winner": 1, "p1_rounds": 2,
                                      "p2_rounds": 1})
    for side in (1, 2):
        assert (await sides[side][0].expect("match_result"))["hold"] is True


async def test_main_menu_leaves_the_room_and_the_other_stays_in_it(server, connect, udp_peers):
    sides, lobby, s1, _ = await first(server, connect, udp_peers)
    (c1, _), (c2, u2) = sides[1], sides[2]
    for c in (c1, c2):
        c.take_all("lobby")
    await c1.request({"type": "series_ready", "series": s1["series"], "ready": False})
    over = await c2.expect("series", state="over")
    assert over["outcome"] == "left" and over["left"] == "Raiden"
    assert (await c1.expect("lobby_left"))["lobby"] == lobby.id
    state = (await c2.expect("lobby", pred=lambda m: len(m["lobby"]["members"]) == 1))["lobby"]
    assert state["host"] == "Kenshi" and state["state"] == "open"
    assert state["chat"][-1]["text"] == "Raiden left. The score: Raiden 1, Kenshi 0."
    assert not c2.take_all("lobby_left") and lobby.series is None and server.series_of == {}
    # someone else comes in: a new score, and the one who left is free for anything
    third, u3 = await connect("Mavado"), await udp_peers()
    await third.request({"type": "lobby_join", "lobby": lobby.id})
    gos, sides = await start(server, (c2, u2), (third, u3))
    s1, _ = await play(sides[1][0], sides[2][0], gos[1]["match"], 1)
    assert (s1["you"], s1["them"], s1["opponent"]) == (1, 0, "Mavado")
    await c1.request(duel_msg())


async def test_leaving_the_room_ends_the_score(server, connect, udp_peers):
    sides, lobby, s1, _ = await first(server, connect, udp_peers)
    (c1, _), (c2, _) = sides[1], sides[2]
    await c2.request({"type": "lobby_leave"})
    assert (await c1.expect("series", state="over"))["left"] == "Kenshi"
    assert lobby.series is None and [m.session.name for m in lobby.members] == ["Raiden"]


async def test_nobody_answers_the_rematch(server, connect, udp_peers):
    sides, lobby, s1, _ = await first(server, connect, udp_peers)
    (c1, _), (c2, _) = sides[1], sides[2]
    lobby.series.deadline = 0.0
    server._tick_series(1.0)
    assert (await c1.expect("series", state="over"))["outcome"] == "timeout"
    # both are in the room still, and ready up for another
    assert lobby.state == "full" and len(lobby.members) == 2
    await start(server, sides[1], sides[2])


async def test_a_game_closed_during_a_match(server, connect, udp_peers):
    sides, lobby, s1, _ = await first(server, connect, udp_peers)
    (c1, _), (c2, _) = sides[1], sides[2]
    gos = await next_match(server, sides, s1["series"])
    # their launcher reports it and leaves the room; the other's game loses them
    await c2.request({"type": "result", "match": gos[2]["match"], "outcome": "left"})
    await c2.request({"type": "lobby_leave"})
    assert (await c1.expect("series", state="over"))["left"] == "Kenshi"
    await c1.request({"type": "result", "match": gos[1]["match"], "outcome": "disconnected"})
    await c1.expect("match_result")
    await c1.request({"type": "ping"})
    assert lobby.match is None and lobby.series is None and lobby.state == "open"
    assert [m.session.name for m in lobby.members] == ["Raiden"]


async def test_a_game_closed_during_the_first_match(server, connect, udp_peers):
    a, b, lobby = await room(server, connect, udp_peers)
    gos, sides = await start(server, a, b)
    (c1, _), (c2, _) = sides[1], sides[2]
    await c2.request({"type": "result", "match": gos[2]["match"], "outcome": "left"})
    await c2.request({"type": "lobby_leave"})
    await c1.request({"type": "result", "match": gos[1]["match"], "outcome": "disconnected"})
    await c1.expect("match_result")
    await c1.request({"type": "ping"})
    assert lobby.match is None and lobby.series is None and lobby.state == "open"
    assert not c1.take_all("series")


async def test_a_dropped_connection_comes_back_to_the_score(server, connect, udp_peers):
    sides, lobby, s1, _ = await first(server, connect, udp_peers)
    (c1, u1), (c2, u2) = sides[1], sides[2]
    await c2.close()
    await c1.expect("series", pred=lambda m: m["state"] == "between" and m["seconds_left"] <= server.cfg.set_rejoin_grace)
    assert lobby.series is not None and len(lobby.members) == 1
    # their place is theirs meanwhile, in a public one too
    third = await connect("Mavado")
    with pytest.raises(ServerError) as err:
        await third.request({"type": "lobby_join", "lobby": lobby.id})
    assert err.value.code == "lobby_full"
    back = await connect("Kenshi", register=False)
    again = await back.expect("series")
    assert (again["series"], again["you"], again["them"]) == (s1["series"], 0, 1)
    assert len(lobby.members) == 2
    gos = await next_match(server, {1: (c1, u1), 2: (back, u2)}, s1["series"])
    assert gos[1]["lobby"] == lobby.id


async def test_a_next_match_that_never_started_is_offered_again(server, connect, udp_peers):
    sides, lobby, s1, _ = await first(server, connect, udp_peers)
    (c1, _), (c2, _) = sides[1], sides[2]
    for c in (c1, c2):
        await c.request({"type": "series_ready", "series": s1["series"], "ready": True})
    await asyncio.gather(c1.expect("match_found"), c2.expect("match_found"))
    for c in (c1, c2):
        c.take_all("series")
    server._cancel_match(lobby.match, "no_udp")
    again = await c1.expect("series", state="between")
    assert (again["you"], again["them"]) == (1, 0) and lobby.match is None and lobby.series is not None
