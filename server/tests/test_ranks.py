"""Ranked titles by Elo (0.1.21; the 16 badges' ladder since 2026-11-07, the three MK ranks above Eldest God
since 2026-12-02, MK God Prime above them since 2026-12-03, Deadly Alliance's only): the ladder, the titles a record
shows by its wins first (2026-12-02), and the title the server sends with every rating, ranked or not (lobby members, a
match's players)."""

from __future__ import annotations

import asyncio

from server import elo
from server import protocol as P
from server.__main__ import (RECOUNT_RECORDS_FLAG, RESET_RANKS_FLAG, RESTORE_RECORDS_FLAG, recount_ranked_records_if_asked,
                             reset_ranks_if_asked, restore_ranked_records_if_asked)
from server.db import Database

from .conftest import hello_and_accept, queue_msg
from .test_lobby import create_msg
from .test_series import play

# the ladder every game has (Deception's and Armageddon's), and Deadly Alliance's with MK God Prime on top
LADDER = [
    ("Beginner", None), ("Learner", 575), ("Fighter", 675), ("Expert", 775), ("Warrior", 875), ("Gladiator", 975),
    ("Master", 1075), ("Commander", 1175), ("Grandmaster", 1275), ("Warlord", 1375), ("Chosen One", 1475),
    ("Demi God", 1575), ("God", 1675), ("Elder God", 1795), ("Titan", 1915), ("Eldest God", 2035),
    ("MK King", 2135), ("MK Emperor", 2235), ("MK God", 2335),
]
DA_LADDER = LADDER + [("MK God Prime", 2435)]


def test_titles_by_elo():
    assert [(r["title"], r["from"]) for r in elo.ladder("mkda")] == DA_LADDER
    assert [(r["title"], r["from"]) for r in elo.ladder()] == LADDER
    assert elo.title(elo.INITIAL) == "Beginner"  # where a new player starts
    for ladder, game in ((DA_LADDER, "mkda"), (LADDER, "mkd"), (LADDER, "mka"), (LADDER, None)):
        for (name, floor), (_, upper) in zip(ladder, ladder[1:] + [(None, None)]):
            if floor is not None:
                assert elo.title(floor, game=game) == name
            if upper is not None:
                assert elo.title(upper - 1, game=game) == name
    assert elo.title(-40) == "Beginner" and elo.title(30000, game="mkda") == "MK God Prime"
    # the MK ranks and MK God Prime: 100 Elo apart from Eldest God on
    assert [elo.title(r, game="mkda") for r in (2134, 2135, 2234, 2235, 2334, 2335, 2434, 2435)] == [
        "Eldest God", "MK King", "MK King", "MK Emperor", "MK Emperor",
        "MK God", "MK God", "MK God Prime"]


def test_mk_god_prime_is_deadly_alliances_only():
    # the owner, 2026-12-03: "make sure that the new rank mk god prime is a mk da exclusive"
    assert elo.ONLY_IN == {"MK God Prime": ("mkda",)}
    for game in ("mkd", "mka", None):
        assert elo.ladder(game) == elo.ladder() and "MK God Prime" not in [r["title"] for r in elo.ladder(game)]
        assert elo.title(2435, 11, game=game) == elo.title(30000, game=game) == "MK God"
        assert elo.next_rank(2335, 40, game=game) is None and elo.next_rank(2405, game=game) is None
        assert elo.next_rank(2405, 7, game=game) == {"title": "MK God", "wins": 11}
    assert elo.title(2435, 11, game="mkda") == "MK God Prime"
    assert elo.record(2475, 40, 3, game="mkda") == {"elo": 2475, "title": "MK God Prime", "wins": 40, "losses": 3,
                                                   "next": None}
    assert elo.record(2475, 40, 3, game="mkd") == {"elo": 2475, "title": "MK God", "wins": 40,
                                                  "losses": 3, "next": None}


def test_titles_by_wins_first():
    # up to 3 wins: Beginner, whatever the Elo; 4 to 10: the Elo's, up to Fighter (Fighter whatever the Elo until
    # 2026-12-04); from 11: the Elo's
    assert [elo.title(2405, w) for w in (0, 3, 4, 10, 11)] == [
        "Beginner", "Beginner", "Fighter", "Fighter", "MK God"]
    assert [elo.title(420, w) for w in (3, 4, 10, 11)] == ["Beginner", "Beginner", "Beginner", "Beginner"]
    # the owner, 2026-12-04, of a record with 4 wins at 580 Elo that showed Fighter: "make this guy a learner rank
    # since his elo reflects that"
    assert [elo.title(580, w) for w in (3, 4, 10, 11)] == ["Beginner", "Learner", "Learner", "Learner"]
    assert [elo.title(e, 7, game="mkda") for e in (574, 575, 674, 675, 775, 2475)] == [
        "Beginner", "Learner", "Learner", "Fighter", "Fighter", "Fighter"]
    assert elo.title(600, 11) == "Learner" and elo.title(1915, 50) == "Titan"
    assert elo.title(2405) == "MK God"  # the rating's alone, without the wins
    assert elo.title(2475, 11, game="mkda") == "MK God Prime" and elo.title(2475, 10, game="mkda") == "Fighter"
    assert elo.wins_rule() == [{"title": "Beginner", "wins_to": 3}, {"title": "Fighter", "wins_to": 10}]


def test_the_next_rank_up():
    # by Elo once the wins no longer decide, and none at the top
    assert elo.next_rank(475) == {"title": "Learner", "elo": 575}
    assert elo.next_rank(2035, 40) == {"title": "MK King", "elo": 2135}
    assert elo.next_rank(2335, 40, game="mkda") == {"title": "MK God Prime", "elo": 2435} == elo.next_rank(2405,
                                                                                                         game="mkda")
    assert elo.next_rank(2435, 40, game="mkda") is None and elo.next_rank(2475, game="mkda") is None
    # held down by the wins: what the next step gives at its first win count (4 wins: the Elo's up to Fighter; 11: the
    # Elo's), or, when that is no higher, the first title above the step's, at its Elo and that win count
    assert elo.next_rank(2405, 2) == {"title": "Fighter", "wins": 4}
    assert elo.next_rank(600, 2) == {"title": "Learner", "wins": 4}
    assert elo.next_rank(475, 0) == {"title": "Learner", "elo": 575, "wins": 4}
    assert elo.next_rank(2405, 7) == {"title": "MK God", "wins": 11}
    assert elo.next_rank(675, 7) == {"title": "Expert", "elo": 775, "wins": 11}
    # under the step's title: the Elo's next one, at its Elo
    assert elo.next_rank(600, 7) == {"title": "Fighter", "elo": 675}
    assert elo.next_rank(530, 10) == {"title": "Learner", "elo": 575}
    assert elo.record(1840, 20, 2) == {"elo": 1840, "title": "Elder God", "wins": 20, "losses": 2,
                                       "next": {"title": "Titan", "elo": 1915}}


def set_rating(server, name, rating, game="mkd", mode="kombat", wins=20, losses=2):
    """a ranked record (20 wins by default: its Elo decides its title)"""
    account = server.db.account_by_name(name)["id"]
    server.db.conn.execute(
        "INSERT OR REPLACE INTO stats (account_id, game, mode, kind, elo, wins, losses, updated) "
        "VALUES (?, ?, ?, 'ranked', ?, ?, ?, 0)", (account, game, mode, rating, wins, losses))


async def test_every_ranked_rating_comes_with_its_title(server, connect, udp_peers):
    conns = [await connect(n) for n in ("Fujin", "Raijin", "Shinnok")]
    assert conns[0].welcome["ranks"] == elo.ladder()  # the ladder every game has, for the launcher to show
    # and each game's own (MK God Prime in Deadly Alliance's only)
    assert conns[0].welcome["ranks_by_game"] == {g: elo.ladder(g) for g in P.PRODUCTS[P.DEFAULT_PRODUCT]}
    assert [g for g, ladder in conns[0].welcome["ranks_by_game"].items()
            if "MK God Prime" in [r["title"] for r in ladder]] == ["mkda"]
    assert conns[0].welcome["rank_wins"] == elo.wins_rule()  # and the titles by wins before it
    for name, rating in (("Fujin", 1840), ("Raijin", 1780), ("Shinnok", 500)):
        set_rating(server, name, rating)

    prof = await conns[0].request({"type": "profile"})
    assert prof["stats"]["mkd"]["kombat"]["ranked"] == {"elo": 1840, "title": "Elder God", "wins": 20, "losses": 2,
                                                        "next": {"title": "Titan", "elo": 1915}}
    board = await conns[2].request({"type": "leaderboard", "game": "mkd", "mode": "kombat"})
    assert [(r["name"], r["elo"], r["title"]) for r in board["rows"]] == [
        ("Fujin", 1840, "Elder God"), ("Raijin", 1780, "God"), ("Shinnok", 500, "Beginner")]
    assert board["me"] == {"rank": 3, "elo": 500, "title": "Beginner", "wins": 20, "losses": 2, "respect": 0}

    players = conns[:2]
    udps = [await udp_peers(), await udp_peers()]
    queued = [await c.request(queue_msg(ranked=True)) for c in players]
    assert [(q["elo"], q["title"]) for q in queued] == [(1840, "Elder God"), (1780, "God")]
    # the opponent stays hidden until both accept, then comes with their rating and its title
    founds = [await c.expect("match_found") for c in players]
    assert all(f["opponent"] is None for f in founds)
    for c, udp, found in zip(players, udps, founds):
        await hello_and_accept(server, c, udp, found)
    peers = [await c.expect("match_peer") for c in players]
    assert (peers[0]["opponent"]["elo"], peers[0]["opponent"]["title"]) == (1780, "God")
    assert (peers[1]["opponent"]["elo"], peers[1]["opponent"]["title"]) == (1840, "Elder God")
    reports = await asyncio.gather(*[
        udp.punch(peer["peer"], match=peer["match"], key=peer["key"], side=peer["side"], timeout=5)
        for udp, peer in zip(udps, peers)])
    for c, peer, report in zip(players, peers, reports):
        c.send({"type": "ping_report", "match": peer["match"], **report})
    gos = [await c.expect("match_go") for c in players]

    # a set's state names the opponent's title; its end, each player's title before and after
    by_side = {go["side"]: c for c, go in zip(players, gos)}
    s1, s2 = await play(by_side[1], by_side[2], gos[0]["match"], 1)
    assert {s["opponent"]: s["opponent_title"] for s in (s1, s2)} == {"Raijin": "God", "Fujin": "Elder God"}
    left = await players[0].request({"type": "series_ready", "series": s1["series"], "ready": False})
    assert left["type"] == "series_left"
    over = await players[1].expect("series", state="over")
    assert over["winner"] == "Raijin"
    assert (over["elo"]["Fujin"]["title_before"], over["elo"]["Fujin"]["title_after"]) == ("Elder God", "Elder God")
    # up a rank, God to Elder God (a 120 Elo step), from beating an Elder God who left the set
    # (a set won gains twice the Elo change: 2 x 19)
    assert over["elo"]["Raijin"] == {"before": 1780, "after": 1818, "delta": 38, "title_before": "God",
                                     "title_after": "Elder God"}


async def test_few_wins_show_beginner_or_fighter_everywhere(server, connect, udp_peers):
    conns = [await connect(n) for n in ("Sektor", "Cyrax", "Smoke")]
    set_rating(server, "Sektor", 2405, wins=3)  # an MK God's Elo, 3 wins: a Beginner
    set_rating(server, "Cyrax", 2380, wins=10)  # an MK God's Elo too (near enough to meet), 10 wins: a Fighter
    set_rating(server, "Smoke", 2057, wins=11)  # 11 wins: its Elo's, Eldest God

    prof = await conns[0].request({"type": "profile"})
    assert prof["stats"]["mkd"]["kombat"]["ranked"] == {"elo": 2405, "title": "Beginner", "wins": 3, "losses": 2,
                                                        "next": {"title": "Fighter", "wins": 4}}
    board = await conns[2].request({"type": "leaderboard", "game": "mkd", "mode": "kombat"})
    assert [(r["name"], r["elo"], r["title"]) for r in board["rows"]] == [
        ("Sektor", 2405, "Beginner"), ("Cyrax", 2380, "Fighter"), ("Smoke", 2057, "Eldest God")]
    assert board["me"]["title"] == "Eldest God"
    created = await conns[1].request(create_msg())
    assert [(m["name"], m["title"]) for m in created["lobby"]["members"]] == [("Cyrax", "Fighter")]
    await conns[1].request({"type": "lobby_leave"})

    # a ranked search, the opponent and the match's start say the same; the set's end, the titles before and after it
    players = conns[:2]
    udps = [await udp_peers(), await udp_peers()]
    queued = [await c.request(queue_msg(ranked=True)) for c in players]
    assert [(q["elo"], q["title"]) for q in queued] == [(2405, "Beginner"), (2380, "Fighter")]
    founds = [await c.expect("match_found") for c in players]
    for c, udp, found in zip(players, udps, founds):
        await hello_and_accept(server, c, udp, found)
    peers = [await c.expect("match_peer") for c in players]
    assert [p["opponent"]["title"] for p in peers] == ["Fighter", "Beginner"]
    reports = await asyncio.gather(*[
        udp.punch(peer["peer"], match=peer["match"], key=peer["key"], side=peer["side"], timeout=5)
        for udp, peer in zip(udps, peers)])
    for c, peer, report in zip(players, peers, reports):
        c.send({"type": "ping_report", "match": peer["match"], **report})
    gos = [await c.expect("match_go") for c in players]
    assert {gos[0][f"p{gos[0]['side']}_title"], gos[0][f"p{3 - gos[0]['side']}_title"]} == {"Beginner", "Fighter"}
    assert gos[0][f"p{gos[0]['side']}_title"] == "Beginner"  # Sektor's own side

    by_side = {go["side"]: c for c, go in zip(players, gos)}
    s1, s2 = await play(by_side[1], by_side[2], gos[0]["match"], 1)
    assert {s["opponent"]: s["opponent_title"] for s in (s1, s2)} == {"Cyrax": "Fighter", "Sektor": "Beginner"}
    left = await players[1].request({"type": "series_ready", "series": s1["series"], "ready": False})
    assert left["type"] == "series_left"
    over = await players[0].expect("series", state="over")
    assert over["winner"] == "Sektor"
    # the 4th win: Fighter; the loser's 10 wins stay Fighter
    assert (over["elo"]["Sektor"]["title_before"], over["elo"]["Sektor"]["title_after"]) == ("Beginner", "Fighter")
    assert (over["elo"]["Cyrax"]["title_before"], over["elo"]["Cyrax"]["title_after"]) == ("Fighter", "Fighter")
    prof = await conns[0].request({"type": "profile"})
    assert prof["stats"]["mkd"]["kombat"]["ranked"]["title"] == "Fighter"
    # the set won took Sektor's 2405 to 2435 (2 x 15): MK God's Elo, shown from the 11th win (in
    # Deadly Alliance MK God Prime's, which Deception's ladder does not have)
    assert prof["stats"]["mkd"]["kombat"]["ranked"]["elo"] == 2435
    assert prof["stats"]["mkd"]["kombat"]["ranked"]["next"] == {"title": "MK God", "wins": 11}


async def test_mk_god_prime_shows_in_deadly_alliance_only(server, connect):
    # one player at 2475 Elo with 40 wins in every game: MK God Prime in Deadly Alliance, MK God elsewhere
    conns = [await connect(n) for n in ("Blaze", "Mokap")]
    for game in ("mkda", "mkd", "mka"):
        set_rating(server, "Blaze", 2475, game=game, wins=40)
        set_rating(server, "Mokap", 2140, game=game, wins=40)
    prof = await conns[0].request({"type": "profile"})
    assert prof["stats"]["mkda"]["kombat"]["ranked"] == {"elo": 2475, "title": "MK God Prime", "wins": 40,
                                                         "losses": 2, "next": None}
    for game in ("mkd", "mka"):
        assert prof["stats"][game]["kombat"]["ranked"] == {"elo": 2475, "title": "MK God", "wins": 40,
                                                           "losses": 2, "next": None}
    top = {"mkda": "MK God Prime", "mkd": "MK God", "mka": "MK God"}
    for game, title in top.items():
        board = await conns[0].request({"type": "leaderboard", "game": game, "mode": "kombat"})
        assert [(r["name"], r["title"]) for r in board["rows"]] == [("Blaze", title), ("Mokap", "MK King")]
        assert board["me"]["title"] == title
        # a ranked search and a lobby in that game say the same
        queued = await conns[0].request(queue_msg(game=game, ranked=True))
        assert (queued["elo"], queued["title"]) == (2475, title)
        await conns[0].request({"type": "queue_leave"})
        created = await conns[0].request(create_msg(game=game))
        assert [(m["name"], m["title"]) for m in created["lobby"]["members"]] == [("Blaze", title)]
        await conns[0].request({"type": "lobby_leave"})


async def test_lobby_members_come_with_their_titles_in_its_game_and_mode(server, connect):
    host, guest = await connect("Kitana"), await connect("Jade")
    set_rating(server, "Kitana", 1700)  # a God at kombat
    set_rating(server, "Kitana", 500, mode="chess")  # a Beginner at chess kombat
    created = await host.request(create_msg())
    code = created["lobby"]["id"]
    assert [(m["name"], m["title"]) for m in created["lobby"]["members"]] == [("Kitana", "God")]
    # Jade never played ranked: the title everyone starts with
    joined = await guest.request({"type": "lobby_join", "lobby": code, "character": "Kenshi"})
    assert [(m["name"], m["title"]) for m in joined["lobby"]["members"]] == [("Kitana", "God"), ("Jade", "Beginner")]
    await guest.request({"type": "lobby_leave"})
    await host.request({"type": "lobby_leave"})
    # a side mode left ranked (1.0.15): its lobby shows the Kombat title, not the old chess record's
    chess = await host.request(create_msg(mode="chess"))
    assert [(m["name"], m["title"]) for m in chess["lobby"]["members"]] == [("Kitana", "God")]


async def test_a_new_player_starts_a_beginner_and_a_record_from_the_old_start_stays(server, connect):
    c = await connect("Goro")
    assert elo.INITIAL == 475
    start = {"elo": 475, "title": "Beginner", "wins": 0, "losses": 0, "next": {"title": "Learner", "elo": 575, "wins": 4}}
    prof = await c.request({"type": "profile"})
    # every game's Kombat (of this launcher's product: an MK3D profile has the three MK3D games, not the arcade
    # ones); Online Practice keeps no record, and the side modes left ranked (1.0.15)
    games = P.PRODUCTS[P.DEFAULT_PRODUCT]
    assert sorted(prof["stats"]) == sorted(games)
    assert all(prof["stats"][game]["kombat"]["ranked"] == start for game in games)
    assert all("ranked" not in prof["stats"].get(game, {}).get(mode, {}) for game in games
               for mode in P.GAMES[game] if mode not in P.RANKED_MODES)
    set_rating(server, "Goro", 1516)  # played ranked while everyone started at 1500
    set_rating(server, "Goro", 1300, mode="chess")  # an old chess record stays in the database, unshown
    prof = await c.request({"type": "profile"})
    assert prof["stats"]["mkd"]["kombat"]["ranked"] == {"elo": 1516, "title": "Chosen One", "wins": 20, "losses": 2,
                                                        "next": {"title": "Demi God", "elo": 1575}}
    assert prof["stats"]["mka"]["kombat"]["ranked"] == start  # each game has its own
    assert "ranked" not in prof["stats"]["mkd"].get("chess", {})


EVERY_RECORD = [("mka", "kombat", "ranked", 1640), ("mkd", "chess", "ranked", 1300), ("mkda", "kombat", "casual", 1500),
                ("mkda", "kombat", "ranked", 1700)]


def database_with_records(tmp_path):
    path = str(tmp_path / "server.sqlite")
    db = Database(path)
    account = db.create_account("Fujin", "x")
    for game, mode, kind, rating in EVERY_RECORD:
        db.conn.execute("INSERT INTO stats (account_id, game, mode, kind, elo, wins, losses, updated) "
                        "VALUES (?, ?, ?, ?, ?, 5, 4, 0)", (account, game, mode, kind, rating))
    db.close()
    return path, account


def records(path):
    db = Database(path)
    rows = [tuple(r) for r in db.conn.execute("SELECT game, mode, kind, elo FROM stats ORDER BY game, mode, kind")]
    db.close()
    return rows


def test_a_rank_reset_happens_once_when_asked_and_keeps_a_copy(tmp_path):
    path, account = database_with_records(tmp_path)
    flag = tmp_path / RESET_RANKS_FLAG

    def copies():
        return [c for c in tmp_path.glob("server.sqlite.before-rank-reset-*") if not c.name.endswith(("-wal", "-shm"))]

    reset_ranks_if_asked(path)  # not asked: nothing happens
    assert records(path) == EVERY_RECORD and not copies()

    flag.touch()
    reset_ranks_if_asked(path)
    assert records(path) == [("mkda", "kombat", "casual", 1500)]  # the Kasual record stays
    assert not flag.exists()
    assert [records(str(c)) for c in copies()] == [EVERY_RECORD]  # the database as it was
    db = Database(path)
    assert db.rating(account, "mkda", "kombat") == {"elo": elo.INITIAL, "wins": 0, "losses": 0}  # a new player's
    assert db.account_by_name("Fujin") is not None
    db.close()

    reset_ranks_if_asked(path)  # the next start does not do it again
    assert len(copies()) == 1


def full_records(path):
    db = Database(path)
    rows = [tuple(r) for r in db.conn.execute("SELECT game, mode, kind, elo, wins, losses FROM stats ORDER BY game, mode, kind")]
    db.close()
    return rows


def test_restoring_brings_back_elo_and_records_in_every_game(tmp_path):
    path, account = database_with_records(tmp_path)
    (tmp_path / RESET_RANKS_FLAG).touch()
    reset_ranks_if_asked(path)
    db = Database(path)
    for game, mode, rating, wins, losses in (("mkda", "kombat", 491, 2, 1),  # played since the reset
                                             ("mkd", "kombat", 507, 3, 0)):  # a record that did not exist before it
        db.conn.execute("INSERT INTO stats (account_id, game, mode, kind, elo, wins, losses, updated) "
                        "VALUES (?, ?, ?, 'ranked', ?, ?, ?, 0)", (account, game, mode, rating, wins, losses))
    db.close()

    flag = tmp_path / RESTORE_RECORDS_FLAG
    restore_ranked_records_if_asked(path)  # not asked: nothing happens
    assert ("mkda", "kombat", "ranked", 491, 2, 1) in full_records(path)

    flag.touch()
    restore_ranked_records_if_asked(path)
    assert not flag.exists()
    expected = [("mka", "kombat", "ranked", 1640, 5, 4),  # nothing played since: as it was
                ("mkd", "chess", "ranked", 1300, 5, 4),
                ("mkd", "kombat", "ranked", 507, 3, 0),  # not in the copy: stays
                ("mkda", "kombat", "casual", 1500, 5, 4),
                ("mkda", "kombat", "ranked", 1700, 7, 5)]  # played since: the Elo it had, the records add up
    assert full_records(path) == expected

    restore_ranked_records_if_asked(path)  # the next start does not add them again
    assert full_records(path) == expected
    assert [c for c in tmp_path.glob("server.sqlite.before-records-restore-*") if not c.name.endswith(("-wal", "-shm"))]


def test_a_recount_makes_the_ranked_records_sets_won_and_lost_once(tmp_path):
    path, account = database_with_records(tmp_path)  # every record 5-4: matches
    db = Database(path)
    other = db.create_account("Raijin", "x")
    for set_id, game, mode, p1, p2, winner in (("s1", "mkda", "kombat", account, other, account),
                                               ("s2", "mkda", "kombat", other, account, other),
                                               ("s3", "mkda", "kombat", other, account, account),
                                               ("s4", "mkda", "kombat", account, other, None),  # void: neither
                                               ("s5", "mkd", "chess", account, other, account)):
        db.log_set(set_id, game, mode, p1, p2, 0, 1, "won" if winner else "void", winner, 0, 0, None)
    db.close()

    flag = tmp_path / RECOUNT_RECORDS_FLAG
    recount_ranked_records_if_asked(path)  # not asked: nothing happens
    assert ("mkda", "kombat", "ranked", 1700, 5, 4) in full_records(path)

    flag.touch()
    recount_ranked_records_if_asked(path)
    assert not flag.exists()
    expected = [("mka", "kombat", "ranked", 1640, 0, 0),  # no set in the log
                ("mkd", "chess", "ranked", 1300, 1, 0),
                ("mkda", "kombat", "casual", 1500, 5, 4),  # Kasual counts matches
                ("mkda", "kombat", "ranked", 1700, 2, 1)]  # the Elo stays
    assert full_records(path) == expected
    assert [c for c in tmp_path.glob("server.sqlite.before-records-recount-*") if not c.name.endswith(("-wal", "-shm"))]


def test_a_rank_reset_that_cannot_copy_the_database_clears_nothing(tmp_path, monkeypatch):
    path, _ = database_with_records(tmp_path)
    flag = tmp_path / RESET_RANKS_FLAG
    flag.touch()

    def no_room(self, copy):
        raise OSError("no space left on the device")

    monkeypatch.setattr(Database, "backup", no_room)
    reset_ranks_if_asked(path)  # the server still starts
    assert records(path) == EVERY_RECORD and flag.exists()
