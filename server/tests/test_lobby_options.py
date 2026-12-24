"""LOBBY OPTIONS (docs/PROTOCOL.md 1.10.5): the host changes a lobby's mode, rounds, King of the Hill and death traps
between its matches (`lobby_settings`), under lobby_create's rules; everyone sees them at once and readies again."""

from __future__ import annotations

import asyncio

import pytest

from server import protocol as P
from server.client import ServerError

from .conftest import run_to_go
from .test_duel import duel_msg, first
from .test_koth import create_msg as hill_msg
from .test_koth import fight, lineup, notes, respect_in

OLD_FEATURES = tuple(f for f in P.FEATURES if f != "lobby_options")  # a 2.0.35 launcher


def create_msg(**kw):
    return hill_msg(**{"koth": False, "name": "Room", **kw})


async def room(server, connect, names, watch=(), **kw):
    """A lobby hosted by the first name; the others join it to play, those in `watch` to watch."""
    server.cfg.lobby_countdown = 0.05
    c = {n: await connect(n) for n in names}
    host, *rest = names
    code = (await c[host].request(create_msg(**kw)))["lobby"]["id"]
    for n in rest:
        await c[n].request({"type": "lobby_join", "lobby": code, "character": "Kenshi", "spectate": n in watch})
    return code, c


async def settings(conn, **kw):
    return (await conn.request({"type": "lobby_settings", **kw}))["lobby"]


async def refused(conn, code, **kw):
    with pytest.raises(ServerError) as err:
        await conn.request({"type": "lobby_settings", **kw})
    assert err.value.code == code
    return str(err.value)


async def test_rounds_change_and_the_next_match_has_them(server, connect, udp_peers):
    code, c = await room(server, connect, ["Raiden", "Kenshi", "Sindel"], watch=("Sindel",))
    assert "lobby_options" in c["Raiden"].welcome["features"]
    await c["Kenshi"].request({"type": "lobby_ready", "ready": True})
    lobby = await settings(c["Raiden"], rounds=5)
    assert lobby["rounds"] == 5 and not any(m["ready"] for m in lobby["members"])
    # the other player and the spectator are told at once, and the chat says what changed
    for n in ("Kenshi", "Sindel"):
        await c[n].expect("lobby", pred=lambda m: m["lobby"]["rounds"] == 5)
    assert notes(c["Sindel"]) == ["The host changed the lobby: best of 5."]
    listed = (await c["Sindel"].request({"type": "lobby_list", "game": "mkd"}))["lobbies"][0]
    assert listed["rounds"] == 5
    for n in ("Raiden", "Kenshi"):
        await c[n].request({"type": "lobby_ready", "ready": True})
    gos = await run_to_go(server, [(c[n], await udp_peers()) for n in ("Raiden", "Kenshi")])
    assert [g["rounds"] for g in gos] == [5, 5]
    assert (await c["Sindel"].expect("spectate"))["rounds"] == 5
    await refused(c["Raiden"], "busy", rounds=1)  # not while the match runs
    assert server.lobbies[code].rounds == 5


async def test_a_change_calls_the_countdown_off_and_the_same_values_do_not(server, connect):
    code, c = await room(server, connect, ["Raiden", "Kenshi"])
    server.cfg.lobby_countdown = 30.0
    for n in ("Raiden", "Kenshi"):
        state = (await c[n].request({"type": "lobby_ready", "ready": True}))["lobby"]
    assert state["starts_in"] is not None
    same = await settings(c["Raiden"], mode="kombat", rounds=3, koth=False, death_traps=True)
    assert same["starts_in"] is not None and all(m["ready"] for m in same["members"])
    changed = await settings(c["Raiden"], rounds=1)
    assert changed["starts_in"] is None and not any(m["ready"] for m in changed["members"])
    assert server.lobbies[code].match is None


async def test_the_mode_changes_where_the_game_has_it(server, connect, udp_peers):
    code, c = await room(server, connect, ["Raiden", "Kenshi"])
    lobby = await settings(c["Raiden"], mode="chess", rounds=1)
    assert (lobby["mode"], lobby["rounds"]) == ("chess", 1)
    assert [m["character"] for m in lobby["members"]] == ["", ""]  # Kombat's fighters are not Chess Kombat's
    await c["Kenshi"].expect("lobby", pred=lambda m: m["lobby"]["mode"] == "chess")
    for n in ("Raiden", "Kenshi"):
        await c[n].request({"type": "lobby_ready", "ready": True})
    found = await c["Kenshi"].expect("match_found")
    assert found["mode"] == "chess"
    # a game without the mode, and Online Practice (a room of its own), either way
    code, d = await room(server, connect, ["Sonya"], game="mkda")
    await refused(d["Sonya"], "bad_mode", mode="chess")
    await refused(d["Sonya"], "bad_mode", mode="sparring")
    code, p = await room(server, connect, ["Jax"], mode="sparring")
    await refused(p["Jax"], "bad_mode", mode="kombat")
    await refused(p["Jax"], "bad_mode", koth=True)
    assert (await settings(p["Jax"], rounds=5, death_traps=True))["rounds"] == 1  # none to count, as when it is made


async def test_only_the_host_and_only_good_values(server, connect):
    code, c = await room(server, connect, ["Raiden", "Kenshi", "Sindel"], watch=("Sindel",))
    await refused(c["Kenshi"], "not_host", rounds=5)
    await refused(c["Sindel"], "not_host", koth=True)
    for rounds in (0, 2, 4, 7, 11, "3", True, None):
        await refused(c["Raiden"], "bad_request", rounds=rounds)
    for koth in (1, "on", None):
        await refused(c["Raiden"], "bad_request", koth=koth)
    for mode in ("motor", "nope", "", None, 3):
        await refused(c["Raiden"], "bad_mode", mode=mode)
    # one bad value: none of the message is done
    await refused(c["Raiden"], "bad_request", mode="chess", koth=True, rounds=2)
    lobby = server.lobbies[code]
    assert (lobby.mode, lobby.rounds, lobby.koth, lobby.death_traps) == ("kombat", 3, False, True)
    assert notes(c["Kenshi"]) == []
    alone = await connect("Kano")
    await refused(alone, "not_in_lobby", rounds=5)


async def test_a_private_match_keeps_its_own_rules(server, connect, udp_peers):
    host = await connect("Shinnok")
    await host.request(duel_msg())
    await refused(host, "bad_mode", koth=True)
    assert (await settings(host, mode="kombat", rounds=5))["rounds"] == 5
    await host.request({"type": "lobby_leave"})
    await host.request(duel_msg(game="mkd"))
    await refused(host, "bad_mode", mode="chess")
    # its rounds are fixed once its series is on, between two of its matches too
    sides, lobby, _, _ = await first(server, connect, udp_peers)
    assert lobby.match is None and lobby.series is not None
    await refused(sides[1][0], "busy", rounds=5)
    await refused(sides[1][0], "busy", death_traps=False)


async def test_king_of_the_hill_on_puts_everyone_watching_in_line(server, connect, udp_peers):
    names = ["Goro", "Kintaro", "Sheeva", "Motaro"]
    code, c = await room(server, connect, names, watch=("Sheeva", "Motaro"))
    lobby = await settings(c["Goro"], koth=True)
    assert lobby["koth"] is True and lobby["king"] is None and lobby["rating"] is None
    assert {m["name"]: (m["spectator"], m["line"]) for m in lobby["members"]} == {
        "Goro": (False, None), "Kintaro": (False, None), "Sheeva": (True, 1), "Motaro": (True, 2)}
    assert lobby["ready_by"] > 0  # someone waits: the two players have their time to ready, as in any such lobby
    assert notes(c["Motaro"]) == ["The host changed the lobby: King of the Hill on. Everyone watching is in line to "
                                  "play."]
    # one who only wants to watch leaves the line
    await c["Motaro"].request({"type": "lobby_role", "role": "spectator"})
    assert lineup(server, code) == (["Goro", "Kintaro"], ["Sheeva"], ["Motaro"])
    # and it goes on as one made so: the winner is king, the loser at the back of the line
    await fight(server, udp_peers, c, ["Goro", "Kintaro"], "Kintaro")
    assert lineup(server, code) == (["Kintaro", "Sheeva"], ["Goro"], ["Motaro"])


async def test_king_of_the_hill_on_fills_a_free_place(server, connect):
    code, c = await room(server, connect, ["Goro", "Sheeva", "Motaro"], watch=("Sheeva", "Motaro"))
    await settings(c["Goro"], koth=True)
    assert lineup(server, code) == (["Goro", "Sheeva"], ["Motaro"], [])


async def test_king_of_the_hill_off_leaves_nobody_waiting(server, connect, udp_peers):
    server.cfg.respect_window = 30.0
    names = ["Goro", "Kintaro", "Sheeva", "Motaro"]
    code, c = await room(server, connect, names, koth=True)
    await fight(server, udp_peers, c, ["Goro", "Kintaro"], "Kintaro")
    lobby = server.lobbies[code]
    assert lobby.rating is not None and lobby.king is not None and lobby.ready_by is not None
    state = await settings(c["Goro"], koth=False)  # the host, who waits in line now
    assert state["koth"] is False and "king" not in state and not any("line" in m for m in state["members"])
    assert (lobby.king, lobby.streak, lobby.line, lobby.rating, lobby.ready_by) == (None, 0, [], None, None)
    assert {m.session.name for m in lobby.players()} == {"Kintaro", "Sheeva"}
    with pytest.raises(ServerError) as err:
        await c["Motaro"].request({"type": "lobby_rate", "match": "x", "score": 5})
    assert err.value.code == "rating_closed"
    # a place left is anyone's again, and the match starts: no rating holds it up
    await c["Sheeva"].request({"type": "lobby_role", "role": "spectator"})
    assert len(lobby.players()) == 1  # nobody is called up by itself
    await c["Goro"].request({"type": "lobby_role", "role": "player"})
    for n in ("Kintaro", "Goro"):
        await c[n].request({"type": "lobby_ready", "ready": True})
    await c["Goro"].expect("match_found")


async def test_a_change_gives_a_king_of_the_hill_pair_its_time_to_ready_again(server, connect):
    names = ["Goro", "Kintaro", "Sheeva"]
    code, c = await room(server, connect, names, koth=True)
    lobby = server.lobbies[code]
    assert lobby.line and lobby.ready_by is not None
    await c["Kintaro"].request({"type": "lobby_ready", "ready": True})
    lobby.ready_by -= server.cfg.koth_ready_timeout - 1.0  # a second left of it
    state = await settings(c["Goro"], rounds=1)
    assert state["ready_by"] > server.cfg.koth_ready_timeout - 5
    assert not any(m["ready"] for m in state["members"])
    assert lineup(server, code)[1] == ["Sheeva"]


async def test_a_rating_open_goes_to_the_mode_that_was_played(server, connect, udp_peers):
    server.cfg.respect_window = 30.0
    code, c = await room(server, connect, ["Goro", "Kintaro", "Sheeva"], koth=True)
    await fight(server, udp_peers, c, ["Goro", "Kintaro"], "Kintaro")
    match = server.lobbies[code].rating.match
    state = await settings(c["Goro"], mode="puzzle")
    assert state["rating"]["match"] == match and state["king"] == "Kintaro"
    assert respect_in({"lobby": state}, "Kintaro") == 0
    await c["Sheeva"].request({"type": "lobby_rate", "match": match, "score": 9})
    kintaro = server.db.account_by_name("Kintaro")["id"]
    assert server.db.respect(kintaro, "mkd", "kombat")["points"] == 9
    assert server.db.respect(kintaro, "mkd", "puzzle")["points"] == 0


async def test_a_dropped_player_comes_back_to_the_changed_lobby(server, connect):
    code, c = await room(server, connect, ["Goro", "Kintaro", "Sheeva"], watch=("Sheeva",))
    await c["Kintaro"].close()
    await c["Goro"].expect("lobby", pred=lambda m: len(m["lobby"]["members"]) == 2)
    await settings(c["Goro"], koth=True, mode="chess")
    assert lineup(server, code) == (["Goro", "Sheeva"], [], [])
    back = await connect("Kintaro", register=False)
    lobby = (await back.expect("lobby"))["lobby"]
    assert lobby["koth"] and lineup(server, code) == (["Goro", "Sheeva"], ["Kintaro"], [])
    assert next(m for m in lobby["members"] if m["name"] == "Kintaro")["character"] == ""


async def test_never_under_a_launcher_that_does_not_know(server, connect):
    code, c = await room(server, connect, ["Raiden"])
    old = await connect("Kenshi", features=OLD_FEATURES)
    await old.request({"type": "lobby_join", "lobby": code, "character": "Kenshi"})
    for change in ({"rounds": 5}, {"mode": "chess"}, {"koth": True}):
        assert "Kenshi" in await refused(c["Raiden"], "update_needed", **change)
    assert (await settings(c["Raiden"], death_traps=False))["death_traps"] is False  # as it could before
    await old.request({"type": "lobby_leave"})
    await asyncio.sleep(0)
    assert (await settings(c["Raiden"], rounds=5))["rounds"] == 5
