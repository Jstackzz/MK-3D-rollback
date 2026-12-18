"""The Respect window of a King of the Hill lobby opens only once everyone in it is back in the lobby (docs/PROTOCOL.md
1.10.2, `lobby_back`): their games still play the match's end when the result comes in, and a window that opened then
was gone before they were back. The two who played, the line and whoever watches only are waited for, up to
`respect_wait` seconds after the match; someone who leaves or drops is not waited for; a launcher that cannot say
(2.0.25 and before) counts as back a while after the match, or once its player readies. The conftest server opens the
window at once (`respect_wait` 0): these tests give the server's real wait back."""

from __future__ import annotations

import asyncio
import time

import pytest

from server import protocol as P
from server.client import ServerError

from .test_koth import create_msg, fight, koth_lobby

LEGACY = tuple(f for f in P.FEATURES if f != "lobby_back")  # a 2.0.25 launcher: it never says it is back


async def until(cond, timeout=3.0):
    end = time.monotonic() + timeout
    while not cond():
        assert time.monotonic() < end, "gave up waiting"
        await asyncio.sleep(0.02)


def back(conn, match):
    """The launcher says its game is back in the lobby (no reply)."""
    conn.send({"type": "lobby_back", "match": match})


def waiting_in(m):
    w = m["lobby"].get("rating_wait")
    return None if w is None else w["waiting"]


async def wait_lobby(server, connect, names, legacy=()):
    """A King of the Hill lobby (the first name hosts, the rest join in order), with the server's own wait; the names
    in `legacy` have a launcher from before `lobby_back`."""
    server.cfg.respect_wait = 60.0
    server.cfg.lobby_countdown = 0.05
    conns = {n: await connect(n, features=LEGACY if n in legacy else P.FEATURES) for n in names}
    host, *rest = names
    code = (await conns[host].request(create_msg()))["lobby"]["id"]
    for n in rest:
        await conns[n].request({"type": "lobby_join", "lobby": code, "character": "Kenshi"})
    return code, conns


async def test_the_window_opens_once_everyone_is_back(server, connect, udp_peers):
    server.cfg.respect_window = 30.0
    code, c = await wait_lobby(server, connect, ["Goro", "Kintaro", "Sheeva", "Motaro"])
    lobby = server.lobbies[code]
    t0 = time.time()
    await fight(server, udp_peers, c, ["Goro", "Kintaro"], "Kintaro")
    r = lobby.rating
    assert r is not None and r.closes is None  # the games still play the end: nothing to rate yet
    assert set(r.waiting.values()) == {"Goro", "Kintaro", "Sheeva", "Motaro"}  # the players and the line too
    state = (await c["Sheeva"].expect("lobby", pred=lambda m: waiting_in(m) is not None))["lobby"]
    assert state["rating"] is None  # a launcher that does not know `rating_wait` sees no window yet
    wait = state["rating_wait"]
    assert (wait["match"], wait["winner"], wait["loser"]) == (r.match, "Kintaro", "Goro")
    assert wait["waiting"] == ["Goro", "Kintaro", "Motaro", "Sheeva"]
    assert 0 < wait["seconds"] <= server.cfg.respect_wait

    # someone who comes in meanwhile is in the lobby already: not waited for, and not a rater of a match they missed
    late = await connect("Reptile")
    await late.request({"type": "lobby_join", "lobby": code, "character": "Kenshi", "spectate": True})
    assert "Reptile" not in r.waiting.values() and "Reptile" not in r.raters.values()

    # the rating is not open: it cannot be given yet
    with pytest.raises(ServerError) as exc:
        await c["Sheeva"].request({"type": "lobby_rate", "match": r.match, "score": 8})
    assert exc.value.code == "rating_waiting"

    for n in ("Goro", "Kintaro", "Sheeva"):
        back(c[n], r.match)
    state = (await c["Motaro"].expect("lobby", pred=lambda m: waiting_in(m) == ["Motaro"]))["lobby"]
    assert state["rating"] is None and r.closes is None  # one game is not back yet
    back(c["Motaro"], r.match)  # everyone is back: the window opens now
    state = (await c["Sheeva"].expect("lobby", pred=lambda m: m["lobby"]["rating"] is not None))["lobby"]
    assert state["rating_wait"] is None
    assert 0 < state["rating"]["seconds"] <= server.cfg.respect_window
    assert state["rating"]["raters"] == ["Motaro", "Sheeva"] and state["rating"]["rated"] == []
    assert r.closes is not None and r.closes >= t0 + server.cfg.respect_window  # it ran from the moment they were back
    rated = await c["Sheeva"].request({"type": "lobby_rate", "match": r.match, "score": 7})
    assert (rated["type"], rated["score"], rated["winner"]) == ("lobby_rated", 7, "Kintaro")
    await c["Motaro"].request({"type": "lobby_rate", "match": r.match, "score": 10})
    await c["Goro"].expect("lobby", pred=lambda m: m["lobby"]["rating"] is None and m["lobby"]["rating_wait"] is None)
    assert server.db.respect(server.db.account_by_name("Kintaro")["id"], "mkd", "kombat") == {"points": 17,
                                                                                                "ratings": 2}


async def test_the_next_match_waits_for_a_slow_game(server, connect, udp_peers):
    """One game still plays the end: the window does not open, and the next match does not start while it is
    pending, though both players have readied; it opens when that game is back and the match follows its close."""
    server.cfg.respect_window = 0.4
    code, c = await wait_lobby(server, connect, ["Goro", "Kintaro", "Sheeva", "Motaro"])
    lobby = server.lobbies[code]
    await fight(server, udp_peers, c, ["Goro", "Kintaro"], "Kintaro")
    r = lobby.rating
    for n in ("Goro", "Kintaro", "Sheeva"):
        back(c[n], r.match)
    for n in ("Kintaro", "Sheeva"):  # the two to play ready up (their games are back)
        await c[n].request({"type": "lobby_ready", "ready": True})
    await asyncio.sleep(server.cfg.respect_window + server.cfg.lobby_countdown + 0.3)  # more than the window would take
    assert r.closes is None and lobby.rating is r and lobby.match is None and lobby.starts_at is None
    assert [m.session.name for m in lobby.members if m.session.account_id in r.waiting] == ["Motaro"]
    back(c["Motaro"], r.match)
    await until(lambda: r.closes is not None)  # it opened...
    await until(lambda: lobby.rating is None)  # ...ran its window (nobody rated)...
    await until(lambda: lobby.match is not None)  # ...and the next match counted down and started


async def test_a_member_who_leaves_or_drops_is_not_waited_for(server, connect, udp_peers):
    server.cfg.respect_window = 30.0
    code, c = await wait_lobby(server, connect, ["Goro", "Kintaro", "Sheeva", "Motaro", "Reptile"])
    lobby = server.lobbies[code]
    await fight(server, udp_peers, c, ["Goro", "Kintaro"], "Kintaro")
    r = lobby.rating
    for n in ("Goro", "Kintaro", "Sheeva"):
        back(c[n], r.match)
    await c["Motaro"].request({"type": "lobby_leave"})  # leaves: not waited for
    await c["Sheeva"].expect("lobby", pred=lambda m: waiting_in(m) == ["Reptile"])
    assert r.closes is None  # Reptile's game is not back
    await c["Reptile"].close()  # drops
    state = (await c["Sheeva"].expect("lobby", pred=lambda m: m["lobby"]["rating"] is not None))["lobby"]
    assert state["rating_wait"] is None and state["rating"]["rated"] == []
    assert state["rating"]["raters"] == ["Motaro", "Reptile", "Sheeva"]  # the match's spectators, whoever is still in
    await c["Sheeva"].request({"type": "lobby_rate", "match": r.match, "score": 9})
    await c["Goro"].expect("lobby", pred=lambda m: m["lobby"]["rating"] is None)  # the only one left to rate has
    assert server.db.respect(server.db.account_by_name("Kintaro")["id"], "mkd", "kombat") == {"points": 9,
                                                                                                "ratings": 1}


async def test_nobody_left_to_rate_closes_it_without_waiting(server, connect, udp_peers):
    server.cfg.respect_window = 30.0
    code, c = await wait_lobby(server, connect, ["Goro", "Kintaro", "Sheeva"])
    lobby = server.lobbies[code]
    await fight(server, udp_peers, c, ["Goro", "Kintaro"], "Kintaro")
    assert lobby.rating is not None and lobby.rating.closes is None  # Sheeva is the only spectator, still waited for
    await c["Sheeva"].request({"type": "lobby_leave"})
    assert lobby.rating is None  # nobody to rate: the next match does not wait for the others' games
    state = (await c["Kintaro"].expect("lobby", pred=lambda m: len(m["lobby"]["members"]) == 2))["lobby"]
    assert state["rating"] is None and state["rating_wait"] is None


async def test_the_wait_has_a_cap(server, connect, udp_peers):
    """A game that never says it is back (stuck, or a bug) holds the window up for `respect_wait` seconds, no more."""
    server.cfg.respect_window = 30.0
    code, c = await wait_lobby(server, connect, ["Goro", "Kintaro", "Sheeva", "Motaro"])
    server.cfg.respect_wait = 0.6
    lobby = server.lobbies[code]
    await fight(server, udp_peers, c, ["Goro", "Kintaro"], "Kintaro")
    r = lobby.rating
    assert r.deadline - r.ended == pytest.approx(0.6)
    for n in ("Goro", "Kintaro", "Sheeva"):
        back(c[n], r.match)
    await c["Sheeva"].expect("lobby", pred=lambda m: waiting_in(m) == ["Motaro"])
    assert r.closes is None
    state = (await c["Sheeva"].expect("lobby", pred=lambda m: m["lobby"]["rating"] is not None, timeout=3))["lobby"]
    assert state["rating_wait"] is None and 0 < state["rating"]["seconds"] <= 30.0
    assert time.time() >= r.deadline - 0.05  # at the cap, by the server's own tick
    assert r.closes >= r.deadline
    # the slow game's late report changes nothing (no error), and the others rate meanwhile
    back(c["Motaro"], r.match)
    await c["Sheeva"].request({"type": "lobby_rate", "match": r.match, "score": 6})
    await c["Motaro"].request({"type": "lobby_rate", "match": r.match, "score": 3})
    await c["Goro"].expect("lobby", pred=lambda m: m["lobby"]["rating"] is None)
    assert not c["Motaro"].take_all("error")


async def test_a_report_for_another_match_means_nothing(server, connect, udp_peers):
    code, c = await wait_lobby(server, connect, ["Goro", "Kintaro", "Sheeva"])
    lobby = server.lobbies[code]
    await fight(server, udp_peers, c, ["Goro", "Kintaro"], "Kintaro")
    r = lobby.rating
    back(c["Sheeva"], "000000000000")  # another match's
    c["Sheeva"].send({"type": "lobby_back", "match": ""})
    await asyncio.sleep(0.2)
    assert "Sheeva" in r.waiting.values()
    back(c["Sheeva"], r.match)
    await until(lambda: "Sheeva" not in r.waiting.values())
    back(c["Sheeva"], r.match)  # twice: nothing more
    c["Goro"].send({"type": "lobby_back"})  # a report with no match is a bad request, like any other
    err = await c["Goro"].expect("error")
    assert err["code"] == "bad_request" and err["re"] == "lobby_back"


async def test_a_launcher_that_cannot_say_counts_as_back_a_while_after_the_match(server, connect, udp_peers):
    """2.0.25 and before never send `lobby_back`: such a member counts as back `respect_legacy_back` seconds after the
    result (their game plays the end up to 30 s), the rest are waited for as before."""
    server.cfg.respect_window = 30.0
    server.cfg.respect_legacy_back = 0.7
    code, c = await wait_lobby(server, connect, ["Goro", "Kintaro", "Sheeva", "Motaro"], legacy=("Motaro",))
    lobby = server.lobbies[code]
    await fight(server, udp_peers, c, ["Goro", "Kintaro"], "Kintaro")
    r = lobby.rating
    for n in ("Goro", "Kintaro", "Sheeva"):
        back(c[n], r.match)
    await c["Sheeva"].expect("lobby", pred=lambda m: waiting_in(m) == ["Motaro"])
    assert r.closes is None  # the legacy member's game may still play the end
    state = (await c["Sheeva"].expect("lobby", pred=lambda m: m["lobby"]["rating"] is not None, timeout=3))["lobby"]
    assert state["rating_wait"] is None
    assert r.closes - server.cfg.respect_window >= r.ended + 0.7 - 0.05  # not before the estimate was up
    assert r.closes - server.cfg.respect_window < r.deadline  # and long before the cap


async def test_a_legacy_player_who_readies_is_back(server, connect, udp_peers):
    """A game that still shows the match cannot ready: a ready player is back, whatever their launcher says."""
    server.cfg.respect_window = 30.0
    code, c = await wait_lobby(server, connect, ["Goro", "Kintaro", "Sheeva"], legacy=("Kintaro",))
    lobby = server.lobbies[code]
    await fight(server, udp_peers, c, ["Goro", "Kintaro"], "Kintaro")
    r = lobby.rating
    for n in ("Goro", "Sheeva"):
        back(c[n], r.match)
    await c["Sheeva"].expect("lobby", pred=lambda m: waiting_in(m) == ["Kintaro"])
    await c["Kintaro"].request({"type": "lobby_ready", "ready": True})
    state = (await c["Sheeva"].expect("lobby", pred=lambda m: m["lobby"]["rating"] is not None))["lobby"]
    assert state["rating_wait"] is None


async def test_no_spectators_no_wait(server, connect, udp_peers):
    """Two players alone: nobody rates, so nothing waits and the next match is as quick as before."""
    code, c = await wait_lobby(server, connect, ["Goro", "Kintaro"])
    await fight(server, udp_peers, c, ["Goro", "Kintaro"], "Kintaro")
    assert server.lobbies[code].rating is None
    state = (await c["Goro"].expect("lobby", pred=lambda m: m["lobby"]["king"] == "Kintaro"))["lobby"]
    assert state["rating"] is None and state["rating_wait"] is None


async def test_a_dropped_member_who_logs_in_again_is_waited_for_again(server, connect, udp_peers):
    """A member whose connection dropped counts again once it logs in within the grace (back in the lobby, its game
    may still show the match): its launcher says when it is back."""
    server.cfg.respect_window = 30.0
    code, c = await wait_lobby(server, connect, ["Goro", "Kintaro", "Sheeva", "Motaro", "Reptile"])
    lobby = server.lobbies[code]
    await fight(server, udp_peers, c, ["Goro", "Kintaro"], "Kintaro")
    r = lobby.rating
    for n in ("Goro", "Kintaro", "Sheeva"):
        back(c[n], r.match)
    token = c["Motaro"].account["token"]
    await c["Motaro"].close()
    await c["Sheeva"].expect("lobby", pred=lambda m: waiting_in(m) == ["Reptile"])  # Reptile's game is not back
    again = await connect()
    await again.request({"type": "auth", "token": token})
    await c["Sheeva"].expect("lobby", pred=lambda m: waiting_in(m) == ["Motaro", "Reptile"])
    back(c["Reptile"], r.match)
    await c["Sheeva"].expect("lobby", pred=lambda m: waiting_in(m) == ["Motaro"])
    assert r.closes is None
    back(again, r.match)
    state = (await c["Sheeva"].expect("lobby", pred=lambda m: m["lobby"]["rating"] is not None))["lobby"]
    assert state["rating_wait"] is None
