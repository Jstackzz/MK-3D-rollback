"""Pairing rules (pure functions) plus queue integration over the wire."""

from __future__ import annotations

import asyncio

import pytest

from server import elo
from server.client import ServerError
from server.matchmaking import MatchmakingConfig, PingCache, QueueEntry, elo_window, find_pairs, max_ping_now

from .conftest import queue_msg

CFG = MatchmakingConfig()


def entry(account_id: int, since: float = 0.0, *, game: str = "mkd", mode: str = "kombat", ranked: bool = False,
          region: str = "eu", elo: int = 1500, max_ping: int = 0, strict: bool = False,
          ip: str | None = None, death_traps: bool = True) -> QueueEntry:
    return QueueEntry(account_id=account_id, name=f"p{account_id}", game=game, mode=mode, ranked=ranked,
                      region=region, max_ping=max_ping, strict=strict, character="Scorpion", delay=2, since=since,
                      elo=elo, public_ip=ip or f"10.0.0.{account_id}", death_traps=death_traps)


def set_rating(server, name, rating, wins, game="mkd", mode="kombat"):
    account = server.db.account_by_name(name)["id"]
    server.db.conn.execute(
        "INSERT OR REPLACE INTO stats (account_id, game, mode, kind, elo, wins, losses, updated) "
        "VALUES (?, ?, ?, 'ranked', ?, ?, 0, 0)", (account, game, mode, rating, wins))


def ids(pairs):
    return [tuple(sorted((a.account_id, b.account_id))) for a, b in pairs]


def test_casual_first_come_first_served():
    entries = [entry(3, since=2), entry(1, since=0), entry(2, since=1)]
    assert ids(find_pairs(entries, 5, CFG, PingCache())) == [(1, 2)]
    four = entries + [entry(4, since=3)]
    assert ids(find_pairs(four, 5, CFG, PingCache())) == [(1, 2), (3, 4)]


def test_queues_do_not_mix():
    entries = [entry(1), entry(2, mode="chess"), entry(3, ranked=True), entry(4, game="mka")]
    assert find_pairs(entries, 100, CFG, PingCache()) == []


def test_casual_death_traps_choices_meet_at_once():
    # first come, first served whatever the death traps (2026-11-14; the match has them only when both asked)
    entries = [entry(1, since=0, death_traps=False), entry(2, since=1), entry(3, since=2, death_traps=False),
               entry(4, since=3)]
    assert ids(find_pairs(entries, 1, CFG, PingCache())) == [(1, 2), (3, 4)]
    assert [e.queue_name for e in entries[:2]] == ["mkd/kombat/casual/no-traps", "mkd/kombat/casual"]
    assert entries[0].key == entries[1].key
    # ranked never has them, whatever the search asked for
    ranked = [entry(5, ranked=True), entry(6, ranked=True, death_traps=False)]
    assert ids(find_pairs(ranked, 1, CFG, PingCache())) == [(5, 6)]
    assert [e.traps for e in ranked] == [False, False]


def test_region_widens_strict_or_not():
    a, b = entry(1, since=0, region="eu"), entry(2, since=0, region="na")
    assert find_pairs([a, b], 5, CFG, PingCache()) == []
    assert ids(find_pairs([a, b], CFG.region_widen_after + 1, CFG, PingCache())) == [(1, 2)]
    a.strict = True  # STRICT RANKED QUEUE is only about the Elo since 2026-12-04: no region of its own
    assert find_pairs([a, b], 5, CFG, PingCache()) == []
    assert ids(find_pairs([a, b], CFG.region_widen_after + 1, CFG, PingCache())) == [(1, 2)]


def test_ranked_elo_window_widens_over_time():
    a, b = entry(1, since=0, ranked=True, elo=1500), entry(2, since=0, ranked=True, elo=1700)
    far = entry(3, since=0, ranked=True, elo=4000)  # a third search: only two would meet at once
    assert elo_window(a, 0, CFG) == 100
    assert elo_window(a, 25, CFG) == 200
    assert elo_window(a, 10_000, CFG) == CFG.elo_max
    assert find_pairs([a, b, far], 5, CFG, PingCache()) == []
    assert ids(find_pairs([a, b, far], 20, CFG, PingCache())) == [(1, 2)]
    b.strict = True  # strict widens the same way at first
    assert elo_window(b, 0, CFG) == 100 and elo_window(b, 25, CFG) == 200
    assert ids(find_pairs([a, b, far], 20, CFG, PingCache())) == [(1, 2)]


def test_the_only_two_ranked_searches_meet_at_once():
    # nobody else to wait for (2026-12-15, the owner's rule): whatever the Elo, the regions and the time waited
    a, b = entry(1, since=0, ranked=True, elo=475), entry(2, since=0, ranked=True, elo=3000, region="na")
    assert ids(find_pairs([a, b], 0, CFG, PingCache())) == [(1, 2)]
    # others searching something else (another game, Kasual) are not in that queue
    others = [entry(3, since=0, ranked=True, game="mka"), entry(4, since=0, elo=1500, region="as")]
    assert ids(find_pairs([a, b, *others], 0, CFG, PingCache())) == [(1, 2)]
    # a third in it: the window and the regions decide again, and the closest rated meet
    near = entry(5, since=0, ranked=True, elo=500)
    assert ids(find_pairs([a, b, near], 0, CFG, PingCache())) == [(1, 5)]
    near.elo = 1500
    assert find_pairs([a, b, near], 0, CFG, PingCache()) == []
    # what a player set holds: STRICT RANKED QUEUE, at once up to its 600 but never further, and the max ping
    b.strict = True
    assert find_pairs([a, b], 10_000, CFG, PingCache()) == []
    b.elo = 1075
    assert ids(find_pairs([a, b], 0, CFG, PingCache())) == [(1, 2)]
    b.strict, b.elo, b.max_ping = False, 3000, 100
    cache = PingCache(ttl=600)
    cache.put(1, 2, 180, now=0)
    assert find_pairs([a, b], 1, CFG, cache) == []
    cache.put(1, 2, 90, now=0)
    assert ids(find_pairs([a, b], 1, CFG, cache)) == [(1, 2)]
    # and what a match cannot have: no way between them, one address for both, a match one of them just declined
    assert find_pairs([a, b], 1, CFG, PingCache(), apart={(1, 2)}) == []
    cache.put_unreachable(1, 2, now=0)
    assert find_pairs([a, b], 1, CFG, cache) == []
    b.public_ip = a.public_ip
    assert find_pairs([a, b], 1, CFG, PingCache()) == []
    # Kasual's two keep their regions' wait: only ranked has the rule
    c, d = entry(6, since=0, region="eu"), entry(7, since=0, region="na")
    assert find_pairs([c, d], 0, CFG, PingCache()) == []


def test_strict_ranked_queue_never_meets_more_than_600_away():
    # STRICT RANKED QUEUE (2026-12-04): the window widens as usual but stops at 600, however long the search waits
    assert CFG.elo_strict_max == 600
    strict = entry(1, since=0, ranked=True, elo=1000, strict=True)
    assert elo_window(strict, 10_000, CFG) == 600
    for elo, meets in ((1600, True), (1601, False), (400, True), (399, False)):
        other = entry(2, since=0, ranked=True, elo=elo)
        assert bool(find_pairs([strict, other], 10_000, CFG, PingCache())) is meets, elo
        # only one of the two has it on: the tighter window decides, so the strict player's cap holds either way
        strict.strict, other.strict = False, True
        assert bool(find_pairs([strict, other], 10_000, CFG, PingCache())) is meets, elo
        strict.strict = True
    # without it the same two meet once the window has widened that far
    a, b = entry(1, since=0, ranked=True, elo=1000), entry(2, since=0, ranked=True, elo=1900)
    assert ids(find_pairs([a, b], 10_000, CFG, PingCache())) == [(1, 2)]
    # a strict search still takes the closest rated it may meet, and a far one waits for someone else
    far = entry(3, since=0, ranked=True, elo=1900)
    near = entry(4, since=1, ranked=True, elo=1550)
    s = entry(5, since=2, ranked=True, elo=1000, strict=True)
    assert ids(find_pairs([far, near, s], 10_000, CFG, PingCache())) == [(3, 4)]
    assert find_pairs([far, s], 10_000, CFG, PingCache()) == []


def test_side_modes_ranked_meet_whatever_the_elo():
    # Chess, Puzzle and Motor Kombat: few search them, so the Elo window keeps no one apart (2026-11-14)
    for game, mode in (("mkd", "chess"), ("mkd", "puzzle"), ("mka", "motor")):
        a = entry(1, since=0, game=game, mode=mode, ranked=True, elo=1500)
        b = entry(2, since=0, game=game, mode=mode, ranked=True, elo=475)
        assert ids(find_pairs([a, b], 0, CFG, PingCache())) == [(1, 2)], mode
        b.strict = True  # strict is about Kombat's Elo window: the side modes have none
        assert ids(find_pairs([a, b], 0, CFG, PingCache())) == [(1, 2)], mode
    # Kombat keeps the window (but for the only two searching)
    a, b = entry(1, since=0, ranked=True, elo=1500), entry(2, since=0, ranked=True, elo=475)
    assert find_pairs([a, b, entry(3, since=0, ranked=True, elo=3000)], 0, CFG, PingCache()) == []
    # several waiting: still the closest rated
    a = entry(1, since=0, mode="chess", ranked=True, elo=1500)
    far, near = (entry(2, since=1, mode="chess", ranked=True, elo=475),
                 entry(3, since=2, mode="chess", ranked=True, elo=1400))
    assert ids(find_pairs([a, far, near], 5, CFG, PingCache())) == [(1, 3)]


def test_ranked_prefers_closest_rating():
    entries = [entry(1, since=0, ranked=True, elo=1500), entry(2, since=1, ranked=True, elo=1590),
               entry(3, since=2, ranked=True, elo=1510)]
    assert ids(find_pairs(entries, 3, CFG, PingCache())) == [(1, 3)]


def test_ranked_refuses_same_ip_unless_allowed():
    a = entry(1, ranked=True, ip="203.0.113.5")
    b = entry(2, ranked=True, ip="203.0.113.5")
    assert find_pairs([a, b], 1, CFG, PingCache()) == []
    assert ids(find_pairs([a, b], 1, MatchmakingConfig(allow_same_ip=True), PingCache())) == [(1, 2)]
    casual = [entry(3, ip="203.0.113.5"), entry(4, ip="203.0.113.5")]
    assert ids(find_pairs(casual, 1, CFG, PingCache())) == [(3, 4)]


def test_measured_ping_cache_blocks_bad_pairs():
    cache = PingCache(ttl=60)
    a, b = entry(1, max_ping=100), entry(2, max_ping=0)
    cache.put(1, 2, 180, now=0)
    assert find_pairs([a, b], 1, CFG, cache) == []  # measured 180 ms > 100 ms limit
    cache.put(1, 2, 90, now=0)
    assert ids(find_pairs([a, b], 1, CFG, cache)) == [(1, 2)]
    cache.put_unreachable(1, 2, now=0)
    assert find_pairs([a, b], 1, CFG, cache) == []
    assert ids(find_pairs([a, b], 61, CFG, cache)) == [(1, 2)]  # entry expired
    c = entry(3)
    cache.put_unreachable(1, 2, now=100)
    assert ids(find_pairs([a, b, c], 101, CFG, cache)) == [(1, 3)]  # 1 skips 2 and takes 3



def test_relayed_matches_are_estimated_from_each_players_way_to_the_server():
    # through the relay a match's round trip is each player's to the server: a pair over a limit is not offered
    a, b = entry(1, max_ping=150), entry(2)
    a.server_rtt, b.server_rtt = 90, 80
    assert find_pairs([a, b], 1, CFG, PingCache(), relayed=True) == []
    assert ids(find_pairs([a, b], 1, CFG, PingCache())) == [(1, 2)]  # direct: only a measurement can say
    b.server_rtt = 40
    assert ids(find_pairs([a, b], 1, CFG, PingCache(), relayed=True)) == [(1, 2)]
    b.server_rtt = None  # not measured yet: offered, the match measures it
    assert ids(find_pairs([a, b], 1, CFG, PingCache(), relayed=True)) == [(1, 2)]
    b.server_rtt, b.relay = 80, True  # one of them hides their address: that match goes through the server too
    assert find_pairs([a, b], 1, CFG, PingCache()) == []


def test_a_long_search_raises_its_max_ping():
    a = entry(1, max_ping=60)
    assert [max_ping_now(a, t, CFG) for t in (0, 29.9, 30, 44.9, 45, 60, 600)] == [60, 60, 85, 85, 110, 135, 250]
    assert max_ping_now(entry(2, max_ping=60, strict=True), 600, CFG) == 250  # strict too (only the Elo since 12-04)
    assert max_ping_now(entry(3, max_ping=0), 600, CFG) == 0  # any stays any
    assert max_ping_now(entry(4, max_ping=300), 600, CFG) == 300  # never below the player's own
    # a pair measured at 100 ms meets once the 60 ms search has waited long enough for 110
    cache = PingCache(ttl=600)
    b = entry(5)
    cache.put(1, 5, 100, now=0)
    assert find_pairs([a, b], 44, CFG, cache) == []
    assert ids(find_pairs([a, b], 45, CFG, cache)) == [(1, 5)]

# --- over the wire --------------------------------------------------------------------------------


async def test_casual_queue_pairs_two_players(server, connect):
    a = await connect("Liu")
    b = await connect("Kung")
    queued = await a.request(queue_msg(character="LiuKang"))
    assert queued["type"] == "queued" and queued["in_queue"] == 1
    await b.request(queue_msg(character="KungLao"))
    fa, fb = await a.expect("match_found"), await b.expect("match_found")
    assert fa["match"] == fb["match"]
    assert {fa["side"], fb["side"]} == {1, 2}
    assert fa["accept_required"] and fa["accept_timeout"] == server.cfg.accept_timeout
    assert fa["opponent"]["name"] == "Kung" and fa["opponent"]["character"] == "KungLao"
    assert fb["opponent"]["name"] == "Liu"
    assert server.queue == {}


async def test_casual_death_traps_meet_without_them(server, connect):
    a = await connect("Tanya")
    b = await connect("Kenshi")
    await a.request({**queue_msg(mode="chess"), "death_traps": False})
    queued = await b.request({**queue_msg(mode="chess"), "death_traps": True})
    assert queued["in_queue"] == 2  # the other choice's search counts: they meet
    fa, fb = await a.expect("match_found"), await b.expect("match_found")
    assert fa["match"] == fb["match"] and fa["death_traps"] is False and fb["death_traps"] is False


async def test_ranked_hides_opponent_and_keeps_queues_apart(server, connect):
    a = await connect("Sonya")
    b = await connect("Jax")
    c = await connect("Kano")
    await a.request(queue_msg(ranked=True))
    await c.request(queue_msg(ranked=False))  # casual: must not pair with the ranked players
    await b.request(queue_msg(ranked=True))
    fa, fb = await a.expect("match_found"), await b.expect("match_found")
    assert fa["match"] == fb["match"] and fa["ranked"] and fa["opponent"] is None
    assert list(server.queue) == [server.db.account_by_name("Kano")["id"]]
    # their rank badge shows at once (the name only once both accepted): a new player holds the starting title
    assert fa["opponent_title"] == fb["opponent_title"] == elo.title(elo.INITIAL, 0, game="mkd")


async def test_casual_match_found_tells_the_opponents_rank(server, connect):
    a, b = await connect("Ermac"), await connect("Rain")
    set_rating(server, "Rain", 1300, 40)
    await a.request(queue_msg())
    await b.request(queue_msg())
    fa, fb = await a.expect("match_found"), await b.expect("match_found")
    assert fa["opponent"]["name"] == "Rain" and fa["opponent_title"] == elo.title(1300, 40, game="mkd")
    assert fb["opponent_title"] == elo.title(elo.INITIAL, 0, game="mkd")


async def test_strict_ranked_queue_over_the_wire(server, connect):
    a, b = await connect("Reiko"), await connect("Havik")
    set_rating(server, "Havik", 1100, 50)  # 625 above the new player
    server.cfg.mm.elo_base = server.cfg.mm.elo_max  # no waiting: the window is as wide as it gets at once
    await a.request({**queue_msg(ranked=True), "strict": True})
    await b.request(queue_msg(ranked=True))
    await asyncio.sleep(0.3)
    assert not server.matches and len(server.queue) == 2  # over 600 apart: the strict search keeps them apart
    await a.request({"type": "queue_leave"})
    await a.request(queue_msg(ranked=True))  # the same two without it meet
    fa = await a.expect("match_found")
    assert fa["ranked"] and fa["opponent"] is None


async def test_the_only_two_ranked_searches_over_the_wire(server, connect):
    a, b = await connect("Shinnok"), await connect("Quan")
    set_rating(server, "Quan", 2400, 90)
    await a.request(queue_msg(ranked=True))
    await b.request({**queue_msg(ranked=True), "region": "as"})
    fa, fb = await a.expect("match_found"), await b.expect("match_found")  # at once, no waiting
    assert fa["ranked"] and fa["match"] == fb["match"] and server.queue == {}


async def test_queue_validation_and_leave(server, connect):
    a = await connect("Mileena")
    for bad, code in ((queue_msg(game="mk9"), "bad_game"), (queue_msg(mode="motor"), "bad_mode"),
                      (queue_msg(region="mars"), "bad_region")):
        with pytest.raises(ServerError) as exc:
            await a.request(bad)
        assert exc.value.code == code
    await a.request(queue_msg(game="mka", mode="motor"))
    left = await a.request({"type": "queue_leave"})
    assert left["reason"] == "left" and server.queue == {}


async def test_decline_puts_both_back_in_the_search_kept_apart(server, connect, udp_peers):
    # the owner's rule (App._requeues): declining is not leaving the search; the two are kept apart a while
    server.cfg.apart_after_decline = 1.0
    a = await connect("Kitana")
    b = await connect("Jade")
    await a.request(queue_msg())
    await b.request(queue_msg())
    fa, fb = await a.expect("match_found"), await b.expect("match_found")
    a.send({"type": "match_decline", "match": fa["match"]})
    ca, cb = await a.expect("match_cancelled"), await b.expect("match_cancelled")
    assert ca["reason"] == cb["reason"] == "declined"
    assert ca["requeued"] is True and cb["requeued"] is True
    ids = {server.db.account_by_name(n)["id"] for n in ("Kitana", "Jade")}
    assert set(server.queue) == ids
    await asyncio.sleep(0.6)
    assert set(server.queue) == ids and not server.matches  # not offered to each other again at once
    # a third player is matched with the one who declined (the longest waiting) straight away
    c = await connect("Mileena")
    await c.request(queue_msg())
    fc = await c.expect("match_found")
    assert fc["opponent"]["name"] == "Kitana"
    c.send({"type": "match_decline", "match": fc["match"]})
    await c.expect("match_cancelled")
    # once the time apart is over, the first two meet again
    f2 = await b.expect("match_found", timeout=3)
    assert f2["opponent"]["name"] in ("Kitana", "Mileena")


async def test_accept_window_timeout(server, connect, udp_peers):
    server.cfg.accept_timeout = 0.3
    a = await connect("Baraka")
    b = await connect("Tanya")
    await a.request(queue_msg())
    await b.request(queue_msg())
    fa = await a.expect("match_found")
    await b.expect("match_found")
    a.send({"type": "match_accept", "match": fa["match"]})
    ca, cb = await a.expect("match_cancelled", timeout=3), await b.expect("match_cancelled", timeout=3)
    assert ca["reason"] == "accept_timeout"
    # the one who did not accept goes back in the search too (only a cancel ends it), kept apart from Baraka
    assert ca["requeued"] is True and cb["requeued"] is True
    assert len(server.queue) == 2 and len(server.apart) == 1


async def test_match_found_tells_each_player_the_others_connection(server, connect):
    a, b = await connect("Shujinko"), await connect("Onaga")
    queued = await a.request({**queue_msg(max_ping=80), "link": "wifi", "server_rtt": 30})
    assert queued["ping_widen"] == {"after": 30.0, "every": 15.0, "step": 25, "cap": 250}
    await b.request({**queue_msg(), "link": "ethernet", "server_rtt": 45, "relay": True})
    fa, fb = await a.expect("match_found"), await b.expect("match_found")
    # B hides its address, so the match goes through the server: its ping is both ways to it
    assert fa["connection"] == {"link": "ethernet", "ping": 45, "estimate": 75, "measured": False}
    assert fb["connection"] == {"link": "wifi", "ping": 30, "estimate": 75, "measured": False}


def test_only_mk3d_launchers_search_on_after_their_own_decline():
    """MK Arcade Online's launcher shows its player out of the search after a decline: the server takes them out."""
    from server.app import Server as App

    assert App._requeues("declined", blamed=True, mk3d=True)
    assert App._requeues("accept_timeout", blamed=True)
    assert not App._requeues("declined", blamed=True, mk3d=False)
    assert not App._requeues("accept_timeout", blamed=True, mk3d=False)
    assert App._requeues("declined", blamed=False, mk3d=False)  # the one who was declined searches on, in any app
    assert not App._requeues("no_udp", blamed=True, mk3d=True)
