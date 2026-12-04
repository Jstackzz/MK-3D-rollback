"""PLAYERS ONLINE (docs/PROTOCOL.md 1.14): each game's list of who is on and what they are doing, and its chat room."""

from __future__ import annotations

import asyncio
import json

import pytest

from server import protocol as P
from server.client import ServerError

from .conftest import queue_msg


def statuses(msg: dict) -> dict[str, str]:
    return {p["name"]: p["status"] for p in msg["players"]}


async def open_room(conn, game: str = "mkd") -> dict:
    return await conn.request({"type": "players_open", "game": game})


async def test_feature_is_announced(connect):
    conn = await connect()
    assert "players" in conn.welcome["features"]


async def test_statuses_in_a_games_list(server, connect):
    watcher = await connect("Raiden")
    idle = await connect("Kenshi")
    kasual = await connect("Mavado")
    ranked = await connect("HsuHao")
    host = await connect("Drahmin")
    other_game = await connect("Nitara")
    never_said = await connect("Kabal")  # a launcher that never sent presence: in every game's list

    idle.send({"type": "presence", "game": "mkd"})
    other_game.send({"type": "presence", "game": "mka"})
    await kasual.request(queue_msg("mkd"))
    await ranked.request(queue_msg("mkd", ranked=True))
    await host.request({"type": "lobby_create", "name": "Friday sets", "game": "mkd", "mode": "kombat",
                        "password": "", "rounds": 3, "region": "eu", "character": "Scorpion"})
    await idle.request({"type": "ping"})  # its presence has arrived

    got = await open_room(watcher, "mkd")
    assert statuses(got) == {"Raiden": "launcher", "Kenshi": "launcher", "Mavado": "searching_kasual",
                             "HsuHao": "searching_ranked", "Drahmin": "lobby", "Kabal": "launcher"}
    assert [p["name"] for p in got["players"]] == sorted((p["name"] for p in got["players"]), key=str.lower)
    assert got["count"] == 6
    assert got["elsewhere"] == {"mkda": 0, "mka": 1}
    assert all(p["title"] for p in got["players"])  # each one's rank badge
    assert got["chat"] == [] and got["chat_max"] == P.CHAT_MAX
    # names, statuses and ranks only: nobody's address
    text = json.dumps(got)
    assert "127.0.0.1" not in text and "ip" not in {k for p in got["players"] for k in p}

    # a game opened on Kenshi's PC: "in game"; the open screen gets the list again by itself
    idle.send({"type": "presence", "playing": "mkd"})
    pushed = await watcher.expect("players", pred=lambda m: statuses(m).get("Kenshi") == "game")
    assert pushed["game"] == "mkd"
    # the search ends: back in the launcher
    await kasual.request({"type": "queue_leave"})
    await watcher.expect("players", pred=lambda m: statuses(m).get("Mavado") == "launcher")
    # a player who leaves is off the list
    await ranked.close()
    await watcher.expect("players", pred=lambda m: "HsuHao" not in statuses(m))

    mka = await open_room(watcher, "mka")  # another game's screen: that game's players
    assert statuses(mka) == {"Raiden": "launcher", "Nitara": "launcher", "Kabal": "launcher"}
    assert mka["elsewhere"] == {"mkda": 0, "mkd": 3}  # Kenshi, Drahmin, and Mavado, who searched in it last
    assert set(statuses(await open_room(idle, "mkd"))) == {"Kenshi", "Mavado", "Drahmin", "Kabal"}


async def test_match_statuses(server, connect):
    watcher = await connect("Raiden")
    a = await connect("Kenshi")
    b = await connect("Mavado")
    await open_room(watcher, "mkd")
    await a.request(queue_msg("mkd"))
    await b.request(queue_msg("mkd"))
    await a.expect("match_found")
    await watcher.expect("players", pred=lambda m: statuses(m).get("Kenshi") == "kasual_match"
                         and statuses(m).get("Mavado") == "kasual_match")

    c = await connect("HsuHao")
    d = await connect("Drahmin")
    await c.request(queue_msg("mkd", ranked=True))
    await d.request(queue_msg("mkd", ranked=True))
    await c.expect("match_found")
    await watcher.expect("players", pred=lambda m: statuses(m).get("HsuHao") == "ranked_match"
                         and statuses(m).get("Drahmin") == "ranked_match")


async def test_chat_room(server, connect):
    server.cfg.chat_interval = 0.0
    a = await connect("Raiden")
    b = await connect("Kenshi")
    elsewhere = await connect("Nitara")
    await open_room(a, "mkd")
    await open_room(b, "mkd")
    await open_room(elsewhere, "mka")

    # anything goes: the words as typed (no filter), only on one line and without control characters
    sent = await a.request({"type": "players_chat", "text": "  damn,\tanyone up for\nsets?\x07 ‮gg  "})
    assert (sent["type"], sent["from"], sent["text"], sent["game"]) == ("players_chat", "Raiden",
                                                                         "damn, anyone up for sets? gg", "mkd")
    line = await b.expect("players_chat")
    assert (line["from"], line["text"]) == ("Raiden", "damn, anyone up for sets? gg")
    await asyncio.sleep(0.2)
    assert elsewhere.take_all("players_chat") == []  # another game's room hears nothing

    long = await b.request({"type": "players_chat", "text": "x" * 500})
    assert len(long["text"]) == P.CHAT_MAX

    # the room's last lines come with the screen
    late = await connect("Mavado")
    got = await open_room(late, "mkd")
    assert [(c["from"], c["text"]) for c in got["chat"]] == [("Raiden", "damn, anyone up for sets? gg"),
                                                            ("Kenshi", "x" * P.CHAT_MAX)]
    assert (await open_room(late, "mka"))["chat"] == []

    with pytest.raises(ServerError) as exc:
        await a.request({"type": "players_chat", "text": " \n\x07 "})
    assert exc.value.code == "bad_request"


async def test_chat_rate_limit(server, connect):
    server.cfg.chat_interval = 0.0
    a = await connect("Raiden")
    await open_room(a)
    for i in range(server.cfg.players_chat_burst):
        await a.request({"type": "players_chat", "text": f"line {i}"})
    with pytest.raises(ServerError) as exc:
        await a.request({"type": "players_chat", "text": "one too many"})
    assert exc.value.code == "slow_down"
    server.cfg.players_chat_window = 0.3
    await asyncio.sleep(0.35)
    await a.request({"type": "players_chat", "text": "after the wait"})

    server.cfg.chat_interval = 5.0  # and one line per chat_interval
    with pytest.raises(ServerError) as exc:
        await a.request({"type": "players_chat", "text": "again"})
    assert exc.value.code == "slow_down"


async def test_room_rules(server, connect):
    anon = await connect()
    with pytest.raises(ServerError) as exc:
        await anon.request({"type": "players_open", "game": "mkd"})
    assert exc.value.code == "not_logged_in"

    a = await connect("Raiden")
    with pytest.raises(ServerError) as exc:
        await a.request({"type": "players_chat", "text": "hello"})
    assert exc.value.code == "not_in_room"
    for bad in ({"game": "mk2"}, {"game": ""}, {"game": 7}):  # another app's game, none, not a name
        with pytest.raises(ServerError) as exc:
            await a.request({"type": "players_open", **bad})
        assert exc.value.code == "bad_game"
    with pytest.raises(ServerError) as exc:
        await a.request({"type": "presence", "game": "nope"})
    assert exc.value.code == "bad_game"

    await open_room(a)
    await a.request({"type": "players_close"})
    with pytest.raises(ServerError) as exc:
        await a.request({"type": "players_chat", "text": "hello"})
    assert exc.value.code == "not_in_room"

    # signing out closes the screen: no list, no lines until it is opened again
    b = await connect("Kenshi")
    await open_room(a)
    await open_room(b)
    await b.request({"type": "logout"})
    a.send({"type": "players_chat", "text": "still there?"})
    await a.expect("players_chat")
    await asyncio.sleep(0.2)
    assert b.take_all("players_chat") == []
