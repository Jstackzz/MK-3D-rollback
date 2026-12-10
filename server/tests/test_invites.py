"""A lobby host's invites (docs/PROTOCOL.md 1.10.3): who can be invited, the invite and its answer, and its end."""

from __future__ import annotations

import pytest

from server.client import ServerError

from .conftest import queue_msg

OLD_FEATURES = ("koth", "players", "tournament")  # a 2.0.17 launcher: no invites


def create_msg(game: str = "mkd", **kw) -> dict:
    return {"type": "lobby_create", "name": "Friday sets", "game": game, "mode": "kombat", "password": "",
            "rounds": 3, "region": "eu", "character": "", **kw}


async def in_game(conn, game: str = "mkd") -> None:
    """The launcher says its game is open (and shows it), and the server has taken it."""
    conn.send({"type": "presence", "game": game, "playing": game})
    await conn.request({"type": "ping"})


async def names(host) -> list[str]:
    got = await host.request({"type": "lobby_invitable"})
    return [p["name"] for p in got["players"]]


async def test_feature_is_announced(connect):
    conn = await connect()
    assert "invite" in conn.welcome["features"]


async def test_who_can_be_invited(server, connect):
    host = await connect("Raiden")
    await in_game(host)
    lobby = await host.request(create_msg())
    free = await connect("Kenshi")             # their game open, nothing else: invitable
    launcher = await connect("Mavado")         # their launcher only, no game open
    searching = await connect("HsuHao")        # searching for a match
    other_lobby = await connect("Drahmin")     # in another lobby
    other_game = await connect("Nitara")       # another game open
    old = await connect("Kabal", features=OLD_FEATURES)  # a launcher from before invites
    for conn in (free, searching, other_lobby, old):
        await in_game(conn)
    launcher.send({"type": "presence", "game": "mkd", "playing": ""})
    await in_game(other_game, "mka")
    await searching.request(queue_msg("mkd"))
    await other_lobby.request(create_msg())
    got = await host.request({"type": "lobby_invitable"})
    assert got["lobby"] == lobby["lobby"]["id"]
    assert got["players"] == [{"name": "Kenshi", "title": got["players"][0]["title"], "invited": False}]
    assert got["players"][0]["title"]  # their rank
    # each one who cannot be invited is refused with the reason
    for conn, why in ((launcher, "game is not open"), (searching, "searching"), (other_lobby, "in a lobby"),
                      (other_game, "another game"), (old, "new Project 3DO")):
        with pytest.raises(ServerError) as err:
            await host.request({"type": "lobby_invite", "name": conn.account["name"]})
        assert err.value.code == "not_invitable" and why in err.value.msg["message"]
    with pytest.raises(ServerError) as err:
        await host.request({"type": "lobby_invite", "name": "Nobody"})
    assert err.value.code == "no_such_player"
    # in a match: two players matched from the queue
    a = await connect("Shujinko")
    b = await connect("Bo_Rai_Cho")
    for conn in (a, b):
        await in_game(conn)
    assert set(await names(host)) == {"Kenshi", "Shujinko", "Bo_Rai_Cho"}
    await a.request(queue_msg("mkd"))
    await b.request(queue_msg("mkd"))
    await a.expect("match_found")
    assert await names(host) == ["Kenshi"]
    # the free player's launcher closes its game: no longer invitable
    free.send({"type": "presence", "playing": ""})
    assert await names(host) == []


async def test_only_the_host_invites(server, connect):
    host = await connect("Raiden")
    guest = await connect("Kenshi")
    free = await connect("Mavado")
    for conn in (host, guest, free):
        await in_game(conn)
    lobby = await host.request(create_msg())
    await guest.request({"type": "lobby_join", "lobby": lobby["lobby"]["id"], "spectate": False})
    for msg in ({"type": "lobby_invitable"}, {"type": "lobby_invite", "name": "Mavado"}):
        with pytest.raises(ServerError) as err:
            await guest.request(msg)
        assert err.value.code == "not_host"
    with pytest.raises(ServerError) as err:
        await free.request({"type": "lobby_invitable"})
    assert err.value.code == "not_in_lobby"


async def test_accept_joins_without_the_password(server, connect):
    host = await connect("Raiden")
    friend = await connect("Kenshi")
    for conn in (host, friend):
        await in_game(conn)
    lobby = (await host.request(create_msg(password="1234")))["lobby"]
    sent = await host.request({"type": "lobby_invite", "name": "kenshi"})  # names in any case
    assert sent["name"] == "Kenshi" and sent["seconds"] == 45
    got = await friend.expect("lobby_invited")
    assert got["from"] == "Raiden" and got["title"] and got["lobby"] == lobby["id"]
    assert got["name"] == "Friday sets" and got["game"] == "mkd" and got["koth"] is False
    # still free while it is open: listed, marked invited
    assert (await host.request({"type": "lobby_invitable"}))["players"][0]["invited"] is True
    state = await friend.request({"type": "lobby_invite_answer", "invite": got["invite"], "accept": True,
                                  "link": "ethernet", "server_rtt": 20})
    assert state["type"] == "lobby" and state["lobby"]["id"] == lobby["id"]
    me = [m for m in state["lobby"]["members"] if m["name"] == "Kenshi"][0]
    assert me["spectator"] is False and me["link"] == "ethernet"  # the second place to play
    result = await host.expect("lobby_invite_result")
    assert result == {"type": "lobby_invite_result", "invite": got["invite"], "name": "Kenshi", "result": "accepted"}
    with pytest.raises(ServerError) as err:  # answered: over
        await friend.request({"type": "lobby_invite_answer", "invite": got["invite"], "accept": True})
    assert err.value.code == "no_such_invite"


async def test_accept_watches_a_full_lobby_and_king_of_the_hill_lines_up(server, connect):
    for koth, role in ((False, "watching"), (True, "in line")):
        host = await connect(f"Host{int(koth)}")
        p2 = await connect(f"Second{int(koth)}")
        friend = await connect(f"Friend{int(koth)}")
        for conn in (host, p2, friend):
            await in_game(conn)
        lobby = (await host.request(create_msg(koth=koth)))["lobby"]
        await p2.request({"type": "lobby_join", "lobby": lobby["id"], "spectate": False})
        await host.request({"type": "lobby_invite", "name": friend.account["name"]})
        got = await friend.expect("lobby_invited")
        assert got["koth"] is koth
        state = await friend.request({"type": "lobby_invite_answer", "invite": got["invite"], "accept": True})
        me = [m for m in state["lobby"]["members"] if m["name"] == friend.account["name"]][0]
        assert me["spectator"] is True, role
        if koth:
            assert me["line"] == 1


async def test_decline_and_not_again_at_once(server, connect):
    host = await connect("Raiden")
    friend = await connect("Kenshi")
    for conn in (host, friend):
        await in_game(conn)
    await host.request(create_msg())
    await host.request({"type": "lobby_invite", "name": "Kenshi"})
    got = await friend.expect("lobby_invited")
    closed = await friend.request({"type": "lobby_invite_answer", "invite": got["invite"], "accept": False})
    assert closed["type"] == "lobby_invite_closed"
    assert (await host.expect("lobby_invite_result"))["result"] == "declined"
    assert friend.take_all("lobby_invite_gone") == []  # their own answer: nothing more to close
    with pytest.raises(ServerError) as err:  # no spam: the same player not again for a while
        await host.request({"type": "lobby_invite", "name": "Kenshi"})
    assert err.value.code == "slow_down" and "again in" in err.value.msg["message"]
    server.cfg.invite_again_after = 0.0
    server.invite_quiet.clear()
    await host.request({"type": "lobby_invite", "name": "Kenshi"})
    assert (await friend.expect("lobby_invited"))["invite"] != got["invite"]


async def test_one_open_invite_per_player(server, connect):
    host = await connect("Raiden")
    other_host = await connect("Shujinko")
    friend = await connect("Kenshi")
    for conn in (host, other_host, friend):
        await in_game(conn)
    await host.request(create_msg())
    await other_host.request(create_msg())
    await host.request({"type": "lobby_invite", "name": "Kenshi"})
    with pytest.raises(ServerError) as err:  # twice from the same lobby
        await host.request({"type": "lobby_invite", "name": "Kenshi"})
    assert err.value.code == "invite_open" and "already" in err.value.msg["message"]
    with pytest.raises(ServerError) as err:  # from another lobby meanwhile
        await other_host.request({"type": "lobby_invite", "name": "Kenshi"})
    assert err.value.code == "invite_open"
    # a lobby's unanswered invites are counted
    server.cfg.invites_open = 2
    more = [await connect(n) for n in ("Mavado", "HsuHao")]
    for conn in more:
        await in_game(conn)
    await host.request({"type": "lobby_invite", "name": "Mavado"})
    with pytest.raises(ServerError) as err:
        await host.request({"type": "lobby_invite", "name": "HsuHao"})
    assert err.value.code == "slow_down"


async def test_an_invite_runs_out(server, connect):
    server.cfg.invite_seconds = 0.3
    host = await connect("Raiden")
    friend = await connect("Kenshi")
    for conn in (host, friend):
        await in_game(conn)
    await host.request(create_msg())
    sent = await host.request({"type": "lobby_invite", "name": "Kenshi"})
    got = await friend.expect("lobby_invited")
    assert (await friend.expect("lobby_invite_gone")) == {"type": "lobby_invite_gone", "invite": got["invite"],
                                                          "reason": "expired"}
    assert (await host.expect("lobby_invite_result"))["result"] == "expired"
    assert sent["invite"] == got["invite"]
    with pytest.raises(ServerError) as err:
        await friend.request({"type": "lobby_invite_answer", "invite": got["invite"], "accept": True})
    assert err.value.code == "no_such_invite"


@pytest.mark.parametrize("move", ["search", "lobby", "game_closed", "logout"])
async def test_withdrawn_when_the_player_is_busy(server, connect, move):
    host = await connect("Raiden")
    friend = await connect("Kenshi")
    for conn in (host, friend):
        await in_game(conn)
    await host.request(create_msg())
    await host.request({"type": "lobby_invite", "name": "Kenshi"})
    got = await friend.expect("lobby_invited")
    if move == "search":
        await friend.request(queue_msg("mkd"))
    elif move == "lobby":
        await friend.request(create_msg())
    elif move == "game_closed":
        friend.send({"type": "presence", "playing": ""})
    else:
        await friend.request({"type": "logout"})
    assert (await host.expect("lobby_invite_result"))["result"] == "busy"
    if move != "logout":
        assert (await friend.expect("lobby_invite_gone"))["reason"] == "busy"
    assert got["invite"] not in server.invites


async def test_gone_with_its_lobby_or_full_at_accept(server, connect):
    host = await connect("Raiden")
    friend = await connect("Kenshi")
    for conn in (host, friend):
        await in_game(conn)
    await host.request(create_msg())
    await host.request({"type": "lobby_invite", "name": "Kenshi"})
    got = await friend.expect("lobby_invited")
    await host.request({"type": "lobby_leave"})  # the lobby is gone with its last member
    assert (await friend.expect("lobby_invite_gone"))["reason"] == "lobby_gone"
    with pytest.raises(ServerError) as err:
        await friend.request({"type": "lobby_invite_answer", "invite": got["invite"], "accept": True})
    assert err.value.code == "no_such_invite"
    assert host.take_all("lobby_invite_result") == []  # the host left: nothing to tell them
    # an Online Practice lobby filled meanwhile: a clear refusal
    host2 = await connect("Shujinko")
    p2 = await connect("Mavado")
    for conn in (host2, p2):
        await in_game(conn)
    lobby = (await host2.request(create_msg(mode="sparring")))["lobby"]
    await host2.request({"type": "lobby_invite", "name": "Kenshi"})
    got = await friend.expect("lobby_invited")
    await p2.request({"type": "lobby_join", "lobby": lobby["id"], "spectate": False})
    with pytest.raises(ServerError) as err:
        await friend.request({"type": "lobby_invite_answer", "invite": got["invite"], "accept": True})
    assert err.value.code == "lobby_full" and "full" in err.value.msg["message"]
    assert (await host2.expect("lobby_invite_result"))["result"] == "full"


async def test_an_old_launcher_hosting_or_invited_is_left_alone(server, connect):
    old_host = await connect("Raiden", features=OLD_FEATURES)
    old = await connect("Kabal", features=OLD_FEATURES)
    for conn in (old_host, old):
        await in_game(conn)
    lobby = (await old_host.request(create_msg()))["lobby"]
    # a 2.0.17 launcher's lobby works as before, and nothing of invites reaches it
    await old.request({"type": "lobby_join", "lobby": lobby["id"], "spectate": False})
    assert old.take_all("lobby_invited") == [] and old_host.take_all("lobby_invite_result") == []
