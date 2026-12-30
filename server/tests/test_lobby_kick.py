"""The host removes a member from the lobby (docs/PROTOCOL.md 1.10.6, `lobby_kick`): it goes as that member's own leave
does, they are told, and they stay out of that lobby until its host invites them."""

from __future__ import annotations

import asyncio

import pytest

from server import protocol as P
from server.client import ServerError

from .conftest import run_to_go
from .test_duel import first
from .test_invites import in_game
from .test_koth import fight, koth_lobby, lineup, notes
from .test_lobby_options import create_msg, room

OLD_FEATURES = tuple(f for f in P.FEATURES if f != "lobby_kick")  # a 2.0.44 launcher
TOLD = "The host removed you from the lobby."


async def kick(conn, name):
    return await conn.request({"type": "lobby_kick", "name": name})


async def refused(conn, code, **msg):
    with pytest.raises(ServerError) as err:
        await conn.request(msg)
    assert err.value.code == code
    return err.value.msg["message"]


def members(server, code):
    return [m.session.name for m in server.lobbies[code].members]


async def play_begun(server, c, udp_peers, names):
    """Those two ready up and their match runs: each one's match_go."""
    for n in names:
        await c[n].request({"type": "lobby_ready", "ready": True})
    return dict(zip(names, await run_to_go(server, [(c[n], await udp_peers()) for n in names])))


async def test_the_other_player_between_matches(server, connect):
    code, c = await room(server, connect, ["Raiden", "Kenshi", "Sindel"], watch=("Sindel",))
    assert "lobby_kick" in c["Raiden"].welcome["features"]
    await c["Raiden"].request({"type": "lobby_ready", "ready": True})
    done = await kick(c["Raiden"], "kenshi")  # a name whatever its capitals, as an invite's
    assert (done["type"], done["lobby"], done["name"]) == ("lobby_kicked", code, "Kenshi")
    left = await c["Kenshi"].expect("lobby_left")
    assert (left["lobby"], left["reason"], left["message"]) == (code, "removed", TOLD)
    state = await c["Sindel"].expect("lobby", pred=lambda m: len(m["lobby"]["members"]) == 2)
    assert not any(m["ready"] for m in state["lobby"]["members"])  # as after a leave
    for n in ("Raiden", "Sindel"):
        assert notes(c[n]) == ["Kenshi was removed by the host."]
    await c["Kenshi"].request({"type": "ping"})
    assert notes(c["Kenshi"]) == [] and not c["Kenshi"].take_all("error")  # its launcher has lobby_left's words
    assert members(server, code) == ["Raiden", "Sindel"]


async def test_one_who_watches(server, connect):
    code, c = await room(server, connect, ["Raiden", "Kenshi", "Sindel"], watch=("Sindel",))
    for n in ("Raiden", "Kenshi"):
        await c[n].request({"type": "lobby_ready", "ready": True})
        server.cfg.lobby_countdown = 30.0
    await kick(c["Raiden"], "Sindel")
    assert (await c["Sindel"].expect("lobby_left"))["reason"] == "removed"
    assert members(server, code) == ["Raiden", "Kenshi"]
    assert all(m.ready for m in server.lobbies[code].members)  # a watcher's leave holds nobody up


async def test_only_the_host_and_only_another_member(server, connect):
    code, c = await room(server, connect, ["Raiden", "Kenshi", "Sindel"], watch=("Sindel",))
    outside = await connect("Kano")
    assert "host" in await refused(c["Kenshi"], "not_host", type="lobby_kick", name="Sindel")
    await refused(c["Sindel"], "not_host", type="lobby_kick", name="Raiden")
    await refused(outside, "not_in_lobby", type="lobby_kick", name="Kenshi")
    await refused(c["Raiden"], "bad_request", type="lobby_kick", name="Raiden")  # not themself
    assert "Kano is not in the lobby" in await refused(c["Raiden"], "no_such_player", type="lobby_kick", name="Kano")
    await refused(c["Raiden"], "no_such_player", type="lobby_kick", name="")
    for name in (None, 3, ["Kenshi"], "x" * 65):
        await refused(c["Raiden"], "bad_request", type="lobby_kick", name=name)
    await refused(c["Raiden"], "bad_request", type="lobby_kick")
    signed_out = await connect()
    await refused(signed_out, "not_logged_in", type="lobby_kick", name="Kenshi")
    assert members(server, code) == ["Raiden", "Kenshi", "Sindel"] and not server.lobbies[code].removed
    # the host gone, the next one may, and the one before is a member like any other
    await c["Raiden"].request({"type": "lobby_leave"})
    await c["Raiden"].request({"type": "lobby_join", "lobby": code})
    await refused(c["Raiden"], "not_host", type="lobby_kick", name="Kenshi")
    await kick(c["Kenshi"], "Raiden")
    assert members(server, code) == ["Kenshi", "Sindel"]


async def test_no_way_back_into_that_lobby_but_into_another(server, connect):
    code, c = await room(server, connect, ["Raiden", "Kenshi", "Sindel"], watch=("Sindel",))
    await kick(c["Raiden"], "Kenshi")
    why = await refused(c["Kenshi"], "removed", type="lobby_join", lobby=code)
    assert why == "The host removed you from this lobby."
    await refused(c["Kenshi"], "removed", type="lobby_join", lobby=code, spectate=True)
    # signed out and in again (a new connection), it is the same account
    await c["Kenshi"].close()
    again = await connect("Kenshi", register=False)
    await refused(again, "removed", type="lobby_join", lobby=code)
    # nor with another host of that lobby
    await c["Raiden"].request({"type": "lobby_leave"})
    await refused(again, "removed", type="lobby_join", lobby=code)
    # another lobby takes them, that host's next one too
    other = (await c["Raiden"].request(create_msg()))["lobby"]["id"]
    assert (await again.request({"type": "lobby_join", "lobby": other}))["lobby"]["id"] == other


async def test_the_hosts_invite_lets_them_back(server, connect):
    code, c = await room(server, connect, ["Raiden", "Kenshi"])
    for conn in c.values():
        await in_game(conn)
    await kick(c["Raiden"], "Kenshi")
    await refused(c["Kenshi"], "removed", type="lobby_join", lobby=code)
    await c["Raiden"].request({"type": "lobby_invite", "name": "Kenshi"})
    invite = await c["Kenshi"].expect("lobby_invited")
    back = await c["Kenshi"].request({"type": "lobby_invite_answer", "invite": invite["invite"], "accept": True})
    assert back["lobby"]["id"] == code and members(server, code) == ["Raiden", "Kenshi"]
    # and out again: that is once more until the next invite
    await kick(c["Raiden"], "Kenshi")
    await refused(c["Kenshi"], "removed", type="lobby_join", lobby=code)


async def test_an_invite_from_before_does_not_let_them_back(server, connect):
    server.cfg.tick_seconds = 3600.0  # (the tick would end the invite: they are in a lobby)
    await asyncio.sleep(0.1)
    code, c = await room(server, connect, ["Raiden"])
    kenshi = await connect("Kenshi")
    await in_game(c["Raiden"])
    await in_game(kenshi)
    await c["Raiden"].request({"type": "lobby_invite", "name": "Kenshi"})
    invite = await kenshi.expect("lobby_invited")
    await kenshi.request({"type": "lobby_join", "lobby": code})  # by its code meanwhile
    await kick(c["Raiden"], "Kenshi")
    await refused(kenshi, "removed", type="lobby_invite_answer", invite=invite["invite"], accept=True)
    assert members(server, code) == ["Raiden"]


async def test_during_their_match_it_ends_as_with_a_leave(server, connect, udp_peers):
    ends = {}
    for way in ("leave", "kick"):
        names = [f"{n}{way}" for n in ("Raiden", "Kenshi", "Sindel")]
        host, guest, watcher = names
        code, c = await room(server, connect, names, watch=(watcher,))
        gos = await play_begun(server, c, udp_peers, [host, guest])
        if way == "kick":
            await kick(c[host], guest)
            assert (await c[guest].expect("lobby_left"))["message"] == TOLD
        else:
            await c[guest].request({"type": "lobby_leave"})
        assert server.lobbies[code].match is not None  # it runs on for the server until a launcher reports it over
        await c[guest].request({"type": "result", "match": gos[guest]["match"], "outcome": "left"})
        result = await c[host].expect("match_result")
        lobby = server.lobbies[code]
        ends[way] = (result["status"], result.get("winner"), lobby.state, lobby.match, len(lobby.members))
        # the host is not held up: whoever watched takes the place, and the next match runs
        await c[watcher].request({"type": "lobby_role", "role": "player"})
        await play_begun(server, c, udp_peers, [host, watcher])
    assert ends["kick"] == ends["leave"]


async def test_while_their_match_is_set_up_it_is_called_off(server, connect):
    code, c = await room(server, connect, ["Raiden", "Kenshi"])
    for n in ("Raiden", "Kenshi"):
        await c[n].request({"type": "lobby_ready", "ready": True})
    for n in ("Raiden", "Kenshi"):
        await c[n].expect("match_found")
    await kick(c["Raiden"], "Kenshi")
    assert (await c["Raiden"].expect("match_cancelled"))["reason"] == "peer_left"
    lobby = server.lobbies[code]
    assert lobby.match is None and lobby.state == "open" and members(server, code) == ["Raiden"]


async def test_a_host_who_watches_removes_a_player_in_the_match(server, connect, udp_peers):
    code, c = await room(server, connect, ["Raiden", "Kenshi", "Sindel"], watch=("Sindel",))
    await c["Raiden"].request({"type": "lobby_role", "role": "spectator"})
    await c["Sindel"].request({"type": "lobby_role", "role": "player"})
    gos = await play_begun(server, c, udp_peers, ["Kenshi", "Sindel"])
    await kick(c["Raiden"], "Sindel")
    await c["Sindel"].request({"type": "result", "match": gos["Sindel"]["match"], "outcome": "left"})
    await c["Kenshi"].expect("match_result")
    assert server.lobbies[code].match is None and members(server, code) == ["Raiden", "Kenshi"]


async def test_king_of_the_hill_goes_on(server, connect, udp_peers):
    code, c = await koth_lobby(server, connect, ["Nitara", "Ashrah", "Havik", "Kira"])
    assert lineup(server, code) == (["Nitara", "Ashrah"], ["Havik", "Kira"], [])
    await fight(server, udp_peers, c, ["Nitara", "Ashrah"], "Ashrah")  # the host lost: back of the line
    assert lineup(server, code) == (["Ashrah", "Havik"], ["Kira", "Nitara"], [])
    # one in the line, then the king: the crown and the streak go, the first in line plays
    await kick(c["Nitara"], "Kira")
    assert lineup(server, code) == (["Ashrah", "Havik"], ["Nitara"], [])
    notes(c["Havik"])
    await kick(c["Nitara"], "Ashrah")
    lobby = server.lobbies[code]
    assert lobby.king is None and lobby.streak == 0
    assert (sorted(lineup(server, code)[0]), lineup(server, code)[1]) == (["Havik", "Nitara"], [])
    await c["Havik"].request({"type": "ping"})
    assert notes(c["Havik"]) == ["Ashrah was removed by the host.", "Next up: Nitara."]


async def test_the_rating_does_not_wait_for_one_removed(server, connect, udp_peers):
    code, c = await koth_lobby(server, connect, ["Nitara", "Ashrah", "Havik"])
    await fight(server, udp_peers, c, ["Nitara", "Ashrah"], "Nitara")
    assert list(server.lobbies[code].rating.raters.values()) == ["Havik"]
    await kick(c["Nitara"], "Havik")
    assert server.lobbies[code].rating is None  # its one rater is gone, as when they leave


async def test_a_private_match_between_two_matches(server, connect, udp_peers):
    sides, lobby, _, _ = await first(server, connect, udp_peers)
    (c1, _), (c2, _) = sides[1], sides[2]
    await kick(c1, "Kenshi")
    over = await c1.expect("series", state="over")
    assert (over["outcome"], over["left"]) == ("left", "Kenshi")
    assert (await c2.expect("lobby_left"))["reason"] == "removed"
    assert len(c2.take_all("lobby_left")) == 0  # told once
    assert lobby.series is None and lobby.state == "open" and members(server, lobby.id) == ["Raiden"]


async def test_a_launcher_from_before(server, connect):
    server.cfg.lobby_countdown = 30.0
    host = await connect("Raiden")
    code = (await host.request(create_msg()))["lobby"]["id"]
    old = await connect("Kenshi", features=OLD_FEATURES)
    await old.request({"type": "lobby_join", "lobby": code})
    await kick(host, "Kenshi")
    # it goes out by the lobby_left it knows, and shows the words of an error
    assert (await old.expect("lobby_left"))["lobby"] == code
    told = await old.expect("error")
    assert (told["code"], told["message"], told["re"]) == ("removed", TOLD, "lobby_leave")
    assert await refused(old, "removed", type="lobby_join", lobby=code) == "The host removed you from this lobby."
    # one who hosts goes on as before, an updated guest in it
    theirs = (await old.request(create_msg()))["lobby"]["id"]
    await host.request({"type": "lobby_leave"})
    assert len((await host.request({"type": "lobby_join", "lobby": theirs}))["lobby"]["members"]) == 2
