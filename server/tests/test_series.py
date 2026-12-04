"""Series after a queue match: casual rematches while both want one (in kombat back to character select, both picking
again; in other modes with the same fighters or both picking again); ranked sets to three match wins, each match's
winner keeping their fighter while the loser picks again, Elo moving once per set, and a player who leaves a set with a
match counted loses it."""

from __future__ import annotations

import pytest

from server.client import ServerError

from .conftest import played, queue_msg, run_to_go


async def first_match(server, connect, udp_peers, names, *, ranked, character="Scorpion", game="mkd", mode="kombat"):
    conns = [await connect(n) for n in names]
    udps = [await udp_peers(), await udp_peers()]
    for conn in conns:
        await conn.request(queue_msg(game, mode, ranked=ranked, character=character))
    gos = await run_to_go(server, list(zip(conns, udps)))
    sides = {go["side"]: (conn, udp) for conn, udp, go in zip(conns, udps, gos)}
    return sides, {go["side"]: go for go in gos}


async def play(c1, c2, match, winner, fighters=(None, None)):
    """Both players report the same result (each with the fighters its game saw, by player); returns the series
    message each gets after it."""
    p1_rounds, p2_rounds = (2, 0) if winner == 1 else (0, 2)
    for c, seen in zip((c1, c2), fighters):
        report = {"type": "result", "match": match, "winner": winner, "p1_rounds": p1_rounds, "p2_rounds": p2_rounds}
        if seen is not None:
            report.update(p1_char=seen[0], p2_char=seen[1])
        await c.request(report)
    for c in (c1, c2):
        assert (await c.expect("match_result", match=match))["status"] == "agreed"
    return await c1.expect("series"), await c2.expect("series")


async def next_match(server, sides, series_id, choices=(None, None)):
    """Both choose the next match (a rematch unless a choice is given, by side); returns both match_go by side."""
    (c1, u1), (c2, u2) = sides[1], sides[2]
    for c, choice in zip((c1, c2), choices):
        msg = {"type": "series_ready", "series": series_id, "ready": True}
        if choice is not None:
            msg["choice"] = choice
        assert (await c.request(msg))["type"] == "series_ack"
    gos = await run_to_go(server, [(c1, u1), (c2, u2)])
    for c in (c1, c2):
        c.take_all("series")
    return {go["side"]: go for go in gos}


async def ranked_stats(conn, name):
    prof = await conn.request({"type": "profile", "name": name})
    return prof["stats"]["mkd"]["kombat"]["ranked"]


async def test_ranked_set_ends_at_three_wins_with_one_elo_change(server, connect, udp_peers):
    sides, gos = await first_match(server, connect, udp_peers, ["Shujinko", "Onaga"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    p1, p2 = gos[1]["p1_name"], gos[1]["p2_name"]
    s1, s2 = await play(c1, c2, gos[1]["match"], 1)
    assert s1["state"] == "between" and s1["ranked"] and s1["need"] == 3 and s1["opponent"] == p2
    assert (s1["you"], s1["them"], s2["you"], s2["them"]) == (1, 0, 0, 1)
    assert s1["opponent_elo"] == 475 and s1["opponent_title"] == "Beginner"
    # the match counts in the set; the record (sets won and lost, 1.0.1) and the rating wait for its end
    start = {"elo": 475, "title": "Beginner", "wins": 0, "losses": 0, "next": {"title": "Learner", "elo": 575, "wins": 4}}
    assert await ranked_stats(c1, p1) == start and await ranked_stats(c1, p2) == start

    gos2 = await next_match(server, sides, s1["series"])
    assert gos2[1]["match"] != gos[1]["match"] and gos2[1]["p1_name"] == p1  # same sides
    s1, _ = await play(c1, c2, gos2[1]["match"], 1)
    # two wins took a set before 0.1.21: now it goes on to the third
    assert s1["state"] == "between" and (s1["you"], s1["them"]) == (2, 0)
    assert await ranked_stats(c1, p1) == start
    gos3 = await next_match(server, sides, s1["series"])
    over1, over2 = await play(c1, c2, gos3[1]["match"], 1)
    assert over1["state"] == "over" and over1["outcome"] == "won" and over1["winner"] == p1
    assert (over1["you"], over1["them"]) == (3, 0)
    assert over1["elo"][p1] == {"before": 475, "after": 507, "delta": 32,
                                "title_before": "Beginner", "title_after": "Beginner"}
    assert over2["elo"][p2] == {"before": 475, "after": 459, "delta": -16,
                                "title_before": "Beginner", "title_after": "Beginner"}
    # one set: one win and one loss, whatever its score
    assert await ranked_stats(c1, p1) == {"elo": 507, "title": "Beginner", "wins": 1, "losses": 0, "next": {"title": "Learner", "elo": 575, "wins": 4}}
    assert await ranked_stats(c1, p2) == {"elo": 459, "title": "Beginner", "wins": 0, "losses": 1, "next": {"title": "Learner", "elo": 575, "wins": 4}}
    board = await c2.request({"type": "leaderboard", "game": "mkd", "mode": "kombat"})
    assert [(r["name"], r["wins"], r["losses"]) for r in board["rows"]] == [(p1, 1, 0), (p2, 0, 1)]
    row = server.db.set_row(over1["series"])
    assert row["outcome"] == "won" and (row["p1_wins"], row["p2_wins"]) == (3, 0)
    assert (row["p1_elo_after"], row["p2_elo_after"]) == (507, 459)
    assert not server.series and not server.series_of


async def test_a_set_won_far_above_the_loser_still_gains_half_an_even_win(server, connect, udp_peers):
    sides, gos = await first_match(server, connect, udp_peers, ["Taven", "Daegon"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    p1, p2 = gos[1]["p1_name"], gos[1]["p2_name"]
    s1, _ = await play(c1, c2, gos[1]["match"], 1)
    match = (await next_match(server, sides, s1["series"]))[1]["match"]
    s1, _ = await play(c1, c2, match, 1)
    # meanwhile far apart (the set's Elo is read when it ends): 800 Elo, where the plain change is 0
    for name, rating in ((p1, 1800), (p2, 1000)):
        server.db.conn.execute("INSERT OR REPLACE INTO stats (account_id, game, mode, kind, elo, wins, losses, updated) "
                               "VALUES (?, 'mkd', 'kombat', 'ranked', ?, 0, 0, 0)",
                               (server.db.account_by_name(name)["id"], rating))
    match = (await next_match(server, sides, s1["series"]))[1]["match"]
    over1, over2 = await play(c1, c2, match, 1)
    assert over1["outcome"] == "won" and over1["winner"] == p1
    # the winner gains half of an even set won (16 of 32), not 0; the loser loses what the plain change says
    assert over1["elo"][p1]["delta"] == 16 and over1["elo"][p1]["after"] == 1816
    assert over2["elo"][p2]["delta"] == 0 and over2["elo"][p2]["after"] == 1000


async def test_ranked_set_goes_to_a_fifth_match_at_two_all(server, connect, udp_peers, caplog):
    sides, gos = await first_match(server, connect, udp_peers, ["Kitana", "Mileena"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    p1, p2 = gos[1]["p1_name"], gos[1]["p2_name"]
    match = gos[1]["match"]
    for n, winner in enumerate((1, 2, 1, 2), start=1):
        s1, _ = await play(c1, c2, match, winner)
        assert s1["state"] == "between" and s1["played"] == n
        match = (await next_match(server, sides, s1["series"]))[1]["match"]
    assert (s1["you"], s1["them"]) == (2, 2)
    with caplog.at_level("INFO", logger="mk3d.server"):
        _, over2 = await play(c1, c2, match, 2)
    assert over2["state"] == "over" and over2["outcome"] == "won" and over2["winner"] == p2 and over2["played"] == 5
    assert (over2["you"], over2["them"]) == (3, 2)
    # the server's log says the set's score and both new ratings with their titles
    assert any(f"over: won, {p1} 2-3 {p2}, {p2} wins it, {p1} 475 -> 459 Beginner, {p2} 475 -> 507 Beginner"
               in r.getMessage() for r in caplog.records)
    # two matches won each way, but one set lost and one won
    assert await ranked_stats(c1, p1) == {"elo": 459, "title": "Beginner", "wins": 0, "losses": 1, "next": {"title": "Learner", "elo": 575, "wins": 4}}
    assert await ranked_stats(c1, p2) == {"elo": 507, "title": "Beginner", "wins": 1, "losses": 0, "next": {"title": "Learner", "elo": 575, "wins": 4}}


async def test_one_match_won_and_gone_loses_the_set(server, connect, udp_peers):
    sides, gos = await first_match(server, connect, udp_peers, ["Kenshi", "Mavado"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    p1, p2 = gos[1]["p1_name"], gos[1]["p2_name"]
    s1, _ = await play(c1, c2, gos[1]["match"], 1)  # P1 wins the first match...
    left = await c1.request({"type": "series_ready", "series": s1["series"], "ready": False})  # ...and leaves
    assert left["type"] == "series_left"
    over = await c2.expect("series", state="over")
    assert over["outcome"] == "forfeit" and over["left"] == p1 and over["winner"] == p2
    assert over["elo"][p1]["delta"] == -16 and over["elo"][p2]["delta"] == 32
    # the match P1 won does not count on its own: the set it left is a loss
    assert await ranked_stats(c2, p1) == {"elo": 459, "title": "Beginner", "wins": 0, "losses": 1, "next": {"title": "Learner", "elo": 575, "wins": 4}}
    assert await ranked_stats(c2, p2) == {"elo": 507, "title": "Beginner", "wins": 1, "losses": 0, "next": {"title": "Learner", "elo": 575, "wins": 4}}


async def test_searching_again_in_a_set_loses_it(server, connect, udp_peers):
    sides, gos = await first_match(server, connect, udp_peers, ["Tanya", "Hotaru"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    p1 = gos[1]["p1_name"]
    await play(c1, c2, gos[1]["match"], 1)
    assert (await c1.request(queue_msg(ranked=True)))["type"] == "queued"
    over = await c2.expect("series", state="over")
    assert over["outcome"] == "forfeit" and over["left"] == p1


async def test_a_set_waits_for_the_next_match_then_the_absent_one_loses(server, connect, udp_peers):
    server.cfg.set_next_timeout = 0.5
    sides, gos = await first_match(server, connect, udp_peers, ["Ashrah", "Havik"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    p1, p2 = gos[1]["p1_name"], gos[1]["p2_name"]
    s1, _ = await play(c1, c2, gos[1]["match"], 2)
    await c1.request({"type": "series_ready", "series": s1["series"], "ready": True})
    over = await c1.expect("series", state="over", timeout=3)
    assert over["outcome"] == "forfeit" and over["left"] == p2 and over["winner"] == p1


async def test_leaving_before_anything_counted_changes_no_rating(server, connect, udp_peers):
    sides, gos = await first_match(server, connect, udp_peers, ["Kabal", "Mileena"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    match = gos[1]["match"]
    await c1.request({"type": "result", "match": match, "outcome": "desync", "frame": 30})
    await c2.request({"type": "result", "match": match, "outcome": "desync", "frame": 30})
    s1 = await c1.expect("series")
    assert s1["state"] == "between" and (s1["you"], s1["them"]) == (0, 0)
    await c2.request({"type": "series_ready", "series": s1["series"], "ready": False})
    over = await c1.expect("series", state="over")
    assert over["outcome"] == "void" and over["winner"] is None and "elo" not in over
    assert server.db.rating(server.db.account_by_name("Kabal")["id"], "mkd", "kombat")["elo"] == 475


async def test_casual_rematch_while_both_want_one(server, connect, udp_peers):
    sides, gos = await first_match(server, connect, udp_peers, ["Kobra", "Kira"], ranked=False)
    (c1, _), (c2, _) = sides[1], sides[2]
    p1, p2 = gos[1]["p1_name"], gos[1]["p2_name"]
    s1, s2 = await play(c1, c2, gos[1]["match"], 2)
    assert s1["state"] == "between" and not s1["ranked"] and s1["need"] == 0
    assert (s1["you"], s1["them"], s2["you"], s2["them"]) == (0, 1, 1, 0)

    # the first to choose a rematch is shown waiting to the other
    await c2.request({"type": "series_ready", "series": s1["series"], "ready": True})
    waiting = await c1.expect("series", state="between", them_ready=True)
    assert waiting["you_ready"] is False
    await c1.request({"type": "series_ready", "series": s1["series"], "ready": True})
    gos2 = await run_to_go(server, [sides[1], sides[2]])
    gos2 = {go["side"]: go for go in gos2}
    assert gos2[1]["p1_name"] == p1 and gos2[2]["p2_name"] == p2
    for c in (c1, c2):
        c.take_all("series")

    s1, _ = await play(c1, c2, gos2[1]["match"], 1)
    assert s1["state"] == "between" and (s1["you"], s1["them"]) == (1, 1) and s1["played"] == 2
    await c2.request({"type": "series_ready", "series": s1["series"], "ready": False})
    over = await c1.expect("series", state="over")
    assert over["outcome"] == "left" and over["left"] == p2 and "elo" not in over
    prof = await c1.request({"type": "profile", "name": p1})
    assert played(prof["stats"]) == {"mkd": {"kombat": {"casual": {"wins": 1, "losses": 1}}}}


async def test_kasual_rematch_is_the_same_fighters_and_either_player_may_ask_for_character_select(
        server, connect, udp_peers):
    # the after-match menu in Kasual: REMATCH from both is the same two fighters and costumes again, picked for both
    # (no select screen); CHARACTER SELECT is either player's to ask for, the winner's too, and both pick again there
    sides, gos = await first_match(server, connect, udp_peers, ["Raiden", "Jade"], ranked=False)
    (c1, _), (c2, _) = sides[1], sides[2]
    assert (gos[1]["p1"], gos[1]["p2"]) == ("Scorpion", "Scorpion")
    s1, s2 = await play(c1, c2, gos[1]["match"], 1, fighters=(("12.1", "7"), ("12.1", "7")))
    assert s1["same_fighters"] is True and s1["you_choice"] == "" and s1["them_choice"] == ""
    assert (s1["can_select"], s2["can_select"]) == (True, True)  # P1 won: the winner may ask too
    gos2 = await next_match(server, sides, s1["series"], choices=("rematch", "rematch"))
    assert (gos2[1]["p1"], gos2[1]["p2"]) == ("12.1", "7") and (gos2[2]["p1"], gos2[2]["p2"]) == ("12.1", "7")
    # P1 wins again and asks for the select screen: the loser's REMATCH agrees to play again, and both pick
    s1, s2 = await play(c1, c2, gos2[1]["match"], 1, fighters=(("12.1", "7"), ("12.1", "7")))
    assert (s1["can_select"], s2["can_select"]) == (True, True)
    await c1.request({"type": "series_ready", "series": s1["series"], "ready": True, "choice": "select"})
    told = await c2.expect("series", state="between", them_ready=True)
    assert told["them_choice"] == "select"  # each sees what the other chose
    gos3 = await next_match(server, sides, s1["series"], choices=("select", "rematch"))
    assert (gos3[1]["p1"], gos3[1]["p2"]) == ("-", "-") and (gos3[2]["p1"], gos3[2]["p2"]) == ("-", "-")
    # a launcher that names no choice plays a rematch
    s1, _ = await play(c1, c2, gos3[1]["match"], 2, fighters=(("3", "4"), ("3", "4")))
    gos4 = await next_match(server, sides, s1["series"])
    assert (gos4[1]["p1"], gos4[1]["p2"]) == ("3", "4")


async def test_kasual_the_winners_character_select_wins_over_the_losers_rematch(server, connect, udp_peers):
    sides, gos = await first_match(server, connect, udp_peers, ["Nitara", "Reiko"], ranked=False)
    (c1, _), (c2, _) = sides[1], sides[2]
    s1, s2 = await play(c1, c2, gos[1]["match"], 1, fighters=(("3", "4"), ("3", "4")))
    assert (s1["can_select"], s2["can_select"]) == (True, True)
    gos2 = await next_match(server, sides, s1["series"], choices=("select", "rematch"))
    assert (gos2[1]["p1"], gos2[1]["p2"]) == ("-", "-")


async def test_after_a_match_that_did_not_count_either_may_ask_for_character_select(server, connect, udp_peers):
    # no fighters both games agree on: a rematch has nothing to repeat and goes to the select screen
    sides, gos = await first_match(server, connect, udp_peers, ["Kai", "Sareena"], ranked=False)
    (c1, _), (c2, _) = sides[1], sides[2]
    s1, _ = await play(c1, c2, gos[1]["match"], 1, fighters=(("3", "4"), ("3", "5")))
    assert s1["same_fighters"] is False
    gos2 = await next_match(server, sides, s1["series"], choices=("rematch", "rematch"))
    assert (gos2[1]["p1"], gos2[1]["p2"]) == ("-", "-")
    s1, _ = await play(c1, c2, gos2[1]["match"], 1, fighters=(("3", "4"), ("3", "4")))
    gos3 = await next_match(server, sides, s1["series"], choices=("rematch", "rematch"))
    assert (gos3[1]["p1"], gos3[1]["p2"]) == ("3", "4")
    # the games parted: nobody lost, either may ask for character select; a rematch goes there too
    for c in (c1, c2):
        await c.request({"type": "result", "match": gos3[1]["match"], "outcome": "desync", "frame": 40})
    s1 = await c1.expect("series", state="between")
    s2 = (c2.take_all("series"))[-1]
    assert (s1["can_select"], s2["can_select"]) == (True, True)
    gos4 = await next_match(server, sides, s1["series"], choices=("rematch", "rematch"))
    assert (gos4[1]["p1"], gos4[1]["p2"]) == ("-", "-")


async def test_ranked_rematch_or_character_select_where_the_winner_keeps_their_fighter(server, connect, udp_peers):
    sides, gos = await first_match(server, connect, udp_peers, ["Hotaru", "Dairou"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    p1 = gos[1]["p1_name"]
    s1, s2 = await play(c1, c2, gos[1]["match"], 1, fighters=(("3.1", "4"), ("3.1", "4")))
    assert (s1["can_select"], s2["can_select"]) == (False, True) and s1["keeps"] == p1
    # REMATCH from both: both fighters again, costumes too
    gos2 = await next_match(server, sides, s1["series"], choices=("rematch", "rematch"))
    assert (gos2[1]["p1"], gos2[1]["p2"]) == ("3.1", "4") and (gos2[2]["p1"], gos2[2]["p2"]) == ("3.1", "4")
    # the loser's character select: the winner keeps theirs, the loser picks
    s1, _ = await play(c1, c2, gos2[1]["match"], 1, fighters=(("3.1", "4"), ("3.1", "4")))
    gos3 = await next_match(server, sides, s1["series"], choices=("rematch", "select"))
    assert (gos3[1]["p1"], gos3[1]["p2"]) == ("3.1", "-")
    over, _ = await play(c1, c2, gos3[1]["match"], 1, fighters=(("3.1", "9"), ("3.1", "9")))
    assert over["state"] == "over" and over["winner"] == p1 and over["can_select"] is False


async def test_ranked_the_loser_alone_chooses_and_the_winner_has_no_say(server, connect, udp_peers):
    # the owner's rule (App._may_choose): after a ranked match only the loser chooses REMATCH or CHARACTER SELECT; the
    # winner's menu greys both, and their game's ready counts only as being there, whatever it names
    sides, gos = await first_match(server, connect, udp_peers, ["Kenshi", "Ashrah"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    s1, s2 = await play(c1, c2, gos[1]["match"], 2, fighters=(("5", "6"), ("5", "6")))  # P2 wins
    assert (s1["can_choose"], s2["can_choose"]) == (True, False)
    assert (s1["can_select"], s2["can_select"]) == (True, False)
    assert (s1["you"], s1["them"], s1["need"]) == (0, 1, server.cfg.set_wins)  # the scoreboard's numbers
    # the winner asks for the select screen: no say, it is only "there"; the loser's REMATCH decides
    await c2.request({"type": "series_ready", "series": s1["series"], "ready": True, "choice": "select"})
    told = await c1.expect("series", state="between", them_ready=True)
    assert told["them_choice"] == "rematch"
    gos2 = await next_match(server, sides, s1["series"], choices=("rematch", None))
    assert (gos2[1]["p1"], gos2[1]["p2"]) == ("5", "6")
    # the loser's CHARACTER SELECT, answered after the winner's ready: the winner keeps their fighter
    s1, s2 = await play(c1, c2, gos2[1]["match"], 2, fighters=(("5", "6"), ("5", "6")))
    assert (s1["can_choose"], s2["can_choose"]) == (True, False)
    await c2.request({"type": "series_ready", "series": s1["series"], "ready": True, "choice": "rematch"})
    c1.take_all("series")
    gos3 = await next_match(server, sides, s1["series"], choices=("select", None))
    assert (gos3[1]["p1"], gos3[1]["p2"]) == ("-", "6")


async def test_kasual_the_losers_character_select_wins_in_either_order(server, connect, udp_peers):
    sides, gos = await first_match(server, connect, udp_peers, ["Taven", "Daegon"], ranked=False)
    (c1, _), (c2, _) = sides[1], sides[2]
    s1, s2 = await play(c1, c2, gos[1]["match"], 1, fighters=(("3", "4"), ("3", "4")))  # P1 wins
    assert (s1["can_choose"], s2["can_choose"]) == (True, True)
    # the winner's REMATCH first, then the loser's CHARACTER SELECT: select
    await c1.request({"type": "series_ready", "series": s1["series"], "ready": True, "choice": "rematch"})
    c2.take_all("series")
    gos2 = await next_match(server, sides, s1["series"], choices=(None, "select"))
    assert (gos2[1]["p1"], gos2[1]["p2"]) == ("-", "-")
    # the loser's CHARACTER SELECT first, then the winner's REMATCH: select
    s1, _ = await play(c1, c2, gos2[1]["match"], 1, fighters=(("3", "4"), ("3", "4")))
    await c2.request({"type": "series_ready", "series": s1["series"], "ready": True, "choice": "select"})
    assert (await c1.expect("series", state="between", them_ready=True))["them_choice"] == "select"
    gos3 = await next_match(server, sides, s1["series"], choices=("rematch", None))
    assert (gos3[1]["p1"], gos3[1]["p2"]) == ("-", "-")


async def test_match_result_says_whose_game_waits_on_character_select(server, connect, udp_peers):
    # an agreed Kombat match: both players' games wait on the select screen for the next one
    sides, gos = await first_match(server, connect, udp_peers, ["Havik", "Kobra"], ranked=False)
    (c1, _), (c2, _) = sides[1], sides[2]
    for c in (c1, c2):
        await c.request({"type": "result", "match": gos[1]["match"], "winner": 1, "p1_rounds": 2, "p2_rounds": 0,
                         "p1_char": "3", "p2_char": "4"})
    assert [(await c.expect("match_result"))["hold"] for c in (c1, c2)] == [True, True]
    s1 = await c1.expect("series")
    c2.take_all("series")
    # one that did not count: back to the main menu, as before
    gos2 = await next_match(server, sides, s1["series"], choices=("rematch", "rematch"))
    for c in (c1, c2):
        await c.request({"type": "result", "match": gos2[1]["match"], "outcome": "desync", "frame": 40})
    assert [(await c.expect("match_result"))["hold"] for c in (c1, c2)] == [False, False]


async def test_other_modes_results_never_hold_the_select_screen(server, connect, udp_peers):
    sides, gos = await first_match(server, connect, udp_peers, ["LiMei", "Ashrah"], ranked=False, character="Jax",
                                   game="mka", mode="motor")
    (c1, _), (c2, _) = sides[1], sides[2]
    for c in (c1, c2):
        await c.request({"type": "result", "match": gos[1]["match"], "winner": 1, "p1_rounds": 1, "p2_rounds": 0})
    assert [(await c.expect("match_result"))["hold"] for c in (c1, c2)] == [False, False]


async def test_other_modes_rematch_keeps_the_fighters_and_select_picks_again(server, connect, udp_peers):
    # Motor Kombat: the karts picked in the launcher; the games report what was picked
    sides, gos = await first_match(server, connect, udp_peers, ["Raiden", "Jade"], ranked=False, character="Jax",
                                   game="mka", mode="motor")
    (c1, _), (c2, _) = sides[1], sides[2]
    assert (gos[1]["p1"], gos[1]["p2"]) == ("Jax", "Jax")
    s1, _ = await play(c1, c2, gos[1]["match"], 1, fighters=(("12", "7"), ("12", "7")))
    assert s1["same_fighters"] is True

    # a rematch: the same fighters, picked by the autopilot
    gos2 = await next_match(server, sides, s1["series"], choices=("rematch", "rematch"))
    assert (gos2[1]["p1"], gos2[1]["p2"]) == ("12", "7") and (gos2[2]["p1"], gos2[2]["p2"]) == ("12", "7")
    s1, _ = await play(c1, c2, gos2[1]["match"], 2, fighters=(("12", "7"), ("12", "7")))

    # the loser wants character select: the other sees it, and both pick again
    await c1.request({"type": "series_ready", "series": s1["series"], "ready": True, "choice": "select"})
    waiting = await c2.expect("series", state="between", them_ready=True)
    assert waiting["them_choice"] == "select" and waiting["you_choice"] == ""
    gos3 = await next_match(server, sides, s1["series"], choices=("select", "rematch"))
    assert (gos3[1]["p1"], gos3[1]["p2"]) == ("-", "-")


async def test_other_modes_rematch_without_agreed_fighters_uses_the_queued_ones(server, connect, udp_peers):
    sides, gos = await first_match(server, connect, udp_peers, ["Kai", "Sareena"], ranked=False, character="Jax",
                                   game="mka", mode="motor")
    (c1, _), (c2, _) = sides[1], sides[2]
    # the two games saw different fighters (or an old launcher sent none): nothing to repeat
    s1, _ = await play(c1, c2, gos[1]["match"], 1, fighters=(("3", "4"), ("3", "5")))
    assert s1["same_fighters"] is False
    gos2 = await next_match(server, sides, s1["series"], choices=("rematch", "rematch"))
    assert (gos2[1]["p1"], gos2[1]["p2"]) == ("Jax", "Jax")


async def test_ranked_winner_keeps_their_fighter_and_the_loser_picks_again(server, connect, udp_peers):
    # queued with fighters from the launcher (or "" to pick in the game): the first match plays what each queued with;
    # after it, the last match's winner keeps the fighter they won with (the autopilot picks it in both games) and only
    # the loser goes back to the select screen, whatever each chose
    sides, gos = await first_match(server, connect, udp_peers, ["Dairou", "Darrius"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    p1, p2 = gos[1]["p1_name"], gos[1]["p2_name"]
    assert (gos[1]["p1"], gos[1]["p2"]) == ("Scorpion", "Scorpion")
    s1, s2 = await play(c1, c2, gos[1]["match"], 1, fighters=(("3", "4"), ("3", "4")))
    assert s1["keeps"] == p1 and s2["keeps"] == p1  # both are told who keeps their fighter
    gos2 = await next_match(server, sides, s1["series"], choices=("rematch", "select"))
    assert (gos2[1]["p1"], gos2[1]["p2"]) == ("3", "-") and (gos2[2]["p1"], gos2[2]["p2"]) == ("3", "-")

    # P2 wins the next one with a fighter picked again: now P1 picks, P2 keeps theirs
    s1, _ = await play(c1, c2, gos2[1]["match"], 2, fighters=(("3", "9"), ("3", "9")))
    assert s1["keeps"] == p2 and (s1["you"], s1["them"]) == (1, 1)
    gos3 = await next_match(server, sides, s1["series"], choices=("select", None))
    assert (gos3[1]["p1"], gos3[1]["p2"]) == ("-", "9") and (gos3[2]["p1"], gos3[2]["p2"]) == ("-", "9")

    # a match that does not count (the games parted) is played again the same way
    for c in (c1, c2):
        await c.request({"type": "result", "match": gos3[1]["match"], "outcome": "desync", "frame": 40})
    s1 = await c1.expect("series", state="between")
    c2.take_all("series")
    assert s1["keeps"] == p2 and (s1["you"], s1["them"]) == (1, 1)
    gos4 = await next_match(server, sides, s1["series"])
    assert (gos4[1]["p1"], gos4[1]["p2"]) == ("-", "9")

    # the winner keeps what they won with, here the same fighter again
    s1, _ = await play(c1, c2, gos4[1]["match"], 2, fighters=(("12", "9"), ("12", "9")))
    assert s1["keeps"] == p2 and (s1["you"], s1["them"]) == (1, 2)
    gos5 = await next_match(server, sides, s1["series"], choices=("select", None))
    assert (gos5[1]["p1"], gos5[1]["p2"]) == ("-", "9")
    s1, _ = await play(c1, c2, gos5[1]["match"], 1, fighters=(("7", "9"), ("7", "9")))
    assert s1["keeps"] == p1 and (s1["you"], s1["them"]) == (2, 2)
    gos6 = await next_match(server, sides, s1["series"], choices=(None, "select"))
    assert (gos6[1]["p1"], gos6[1]["p2"]) == ("7", "-")
    over, _ = await play(c1, c2, gos6[1]["match"], 1, fighters=(("7", "2"), ("7", "2")))
    assert over["state"] == "over" and over["winner"] == p1 and (over["you"], over["them"]) == (3, 2)


async def test_ranked_winner_whose_fighter_is_not_known_picks_again(server, connect, udp_peers):
    sides, gos = await first_match(server, connect, udp_peers, ["Reiko", "Rain"], ranked=True, character="")
    (c1, _), (c2, _) = sides[1], sides[2]
    assert (gos[1]["p1"], gos[1]["p2"]) == ("-", "-")  # both pick in the game
    # the two games named different fighters (or none): nothing to keep, both pick again
    s1, _ = await play(c1, c2, gos[1]["match"], 2, fighters=(("3", "4"), ("3", "5")))
    assert s1["keeps"] is None
    gos2 = await next_match(server, sides, s1["series"])
    assert (gos2[1]["p1"], gos2[1]["p2"]) == ("-", "-")
    s1, _ = await play(c1, c2, gos2[1]["match"], 2, fighters=(("3", "4"), ("3", "4")))
    assert s1["keeps"] == gos[1]["p2_name"]
    gos3 = await next_match(server, sides, s1["series"], choices=("select", None))  # the loser picks again
    assert (gos3[1]["p1"], gos3[1]["p2"]) == ("-", "4")
    # a later win without agreed fighters lets the winner pick again too
    s1, _ = await play(c1, c2, gos3[1]["match"], 1)
    assert s1["keeps"] is None
    gos4 = await next_match(server, sides, s1["series"])
    assert (gos4[1]["p1"], gos4[1]["p2"]) == ("-", "-")


async def test_puzzle_kombat_never_picks_for_a_player(server, connect, udp_peers):
    """Puzzle Kombat (1.0.15): both pick on the game's select screen in every match, whatever a launcher sends, and a
    Kasual rematch goes back there too (it repeated the last match's fighters, picked by the autopilot)."""
    sides, gos = await first_match(server, connect, udp_peers, ["Dairou", "Darrius"], ranked=False, character="Jax",
                                   mode="puzzle")
    (c1, _), (c2, _) = sides[1], sides[2]
    assert (gos[1]["p1"], gos[1]["p2"]) == ("-", "-") == (gos[2]["p1"], gos[2]["p2"])
    s1, _ = await play(c1, c2, gos[1]["match"], 1, fighters=(("3", "4"), ("3", "4")))
    assert s1["same_fighters"] is False and s1["keeps"] is None
    gos2 = await next_match(server, sides, s1["series"], choices=("rematch", "rematch"))
    assert (gos2[1]["p1"], gos2[1]["p2"]) == ("-", "-")


async def test_ranked_is_kombat_only(server, connect):
    """Chess, Puzzle and Motor Kombat left ranked (1.0.15): a ranked search for them is refused, Kasual goes on."""
    c = await connect("Hotaru")
    for game, mode in (("mkd", "chess"), ("mkd", "puzzle"), ("mka", "motor")):
        with pytest.raises(ServerError) as exc:
            await c.request(queue_msg(game, mode, ranked=True))
        assert exc.value.code == "bad_mode", mode
        queued = await c.request(queue_msg(game, mode, ranked=False))
        assert queued["mode"] == mode and queued["ranked"] is False
        await c.request({"type": "queue_leave"})


async def test_bad_fighters_or_choice(server, connect, udp_peers):
    sides, gos = await first_match(server, connect, udp_peers, ["Nitara", "Noob"], ranked=False)
    (c1, _), (c2, _) = sides[1], sides[2]
    # a fighter id the server does not take never costs the result
    s1, _ = await play(c1, c2, gos[1]["match"], 1, fighters=(("bad id!", "4"), ("3", "4")))
    assert s1["same_fighters"] is False
    with pytest.raises(ServerError) as exc:
        await c1.request({"type": "series_ready", "series": s1["series"], "ready": True, "choice": "random"})
    assert exc.value.code == "bad_request"


async def test_casual_rematch_offer_runs_out(server, connect, udp_peers):
    server.cfg.rematch_timeout = 0.5
    sides, gos = await first_match(server, connect, udp_peers, ["BoRaiCho", "Shinnok"], ranked=False)
    (c1, _), (c2, _) = sides[1], sides[2]
    await play(c1, c2, gos[1]["match"], 1)
    over = await c1.expect("series", state="over", timeout=3)
    assert over["outcome"] == "timeout" and over["winner"] is None
    # free to search again
    assert (await c1.request(queue_msg()))["type"] == "queued"


async def test_closing_the_game_mid_match_offers_the_kasual_rematch_again(server, connect, udp_peers):
    sides, gos = await first_match(server, connect, udp_peers, ["BoRai", "Kotal"], ranked=False)
    (c1, _), (c2, _) = sides[1], sides[2]
    p1 = gos[1]["p1_name"]
    match = gos[1]["match"]
    # P1's game closes during the match: the match ends for both at once and counts for nobody; Kasual rematches
    # have no end, so the rematch is offered again
    await c1.request({"type": "result", "match": match, "outcome": "left"})
    for c in (c1, c2):
        res = await c.expect("match_result", match=match)
        assert res["status"] == "abandoned" and res["left"] == p1 and res["left_side"] == 1
        between = await c.expect("series", state="between")
        assert between["you"] == 0 and between["them"] == 0 and between["played"] == 1
    # the other game's late report changes nothing, and both can play on
    ack = await c2.request({"type": "result", "match": match, "outcome": "disconnected"})
    assert ack["type"] == "result_ack"
    gos = await next_match(server, sides, between["series"])
    assert gos[1]["match"] != match


async def test_a_game_that_left_says_how_it_ended(server, connect, udp_peers, caplog):
    """A launcher whose game ended mid-match says how (from the game's log): the server's log keeps it with the match,
    and names who left the series; junk in those fields is dropped, never refused."""
    sides, gos = await first_match(server, connect, udp_peers, ["Jarek", "Tanya"], ranked=False)
    (c1, _), (c2, _) = sides[1], sides[2]
    p1 = gos[1]["p1_name"]
    with caplog.at_level("INFO", logger="mk3d.server"):
        await c1.request({"type": "result", "match": gos[1]["match"], "outcome": "left",
                          "exit": "asked to leave 2", "exit_code": 0})
        between = await c2.expect("series", state="between")
        assert (await c1.request({"type": "series_ready", "series": between["series"], "ready": False}))["type"] \
            == "series_left"
        await c2.expect("series", state="over")
    abandoned = next(r.getMessage() for r in caplog.records if "ABANDONED" in r.getMessage())
    assert "'exit': 'asked to leave 2'" in abandoned and "'exit_code': 0" in abandoned
    assert any(f"over: left after 1 matches ({p1} left)" in r.getMessage() for r in caplog.records)

    sides, gos = await first_match(server, connect, udp_peers, ["Kenshi", "Hsu"], ranked=False)
    (c1, _), (c2, _) = sides[1], sides[2]
    caplog.clear()
    with caplog.at_level("INFO", logger="mk3d.server"):
        ack = await c1.request({"type": "result", "match": gos[1]["match"], "outcome": "left",
                                "exit": "x" * 41, "exit_code": "0"})
        assert ack["type"] == "result_ack"
        await c2.expect("series", state="between")
    abandoned = next(r.getMessage() for r in caplog.records if "ABANDONED" in r.getMessage())
    assert "'exit'" not in abandoned and "'exit_code'" not in abandoned


async def test_closing_the_game_mid_match_loses_a_ranked_set_even_at_nil(server, connect, udp_peers):
    sides, gos = await first_match(server, connect, udp_peers, ["Kai", "Sareena"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    p1, p2 = gos[1]["p1_name"], gos[1]["p2_name"]
    c2.send({"type": "match_state", "match": gos[1]["match"], "state": "in_match"})  # P2's game took the start
    await c2.request({"type": "result", "match": gos[1]["match"], "outcome": "left"})
    over = await c1.expect("series", state="over")
    assert over["outcome"] == "forfeit" and over["left"] == p2 and over["winner"] == p1
    assert over["elo"][p1]["delta"] == 32 and over["elo"][p2]["delta"] == -16


async def test_a_game_that_never_started_a_sets_first_match_changes_no_rating(server, connect, udp_peers, caplog):
    """A set's first match whose leaver's own game never took the start (it failed to come up or closed while
    loading; the other's game may have): nothing of the set was played, so the set is void, as a declined match."""
    sides, gos = await first_match(server, connect, udp_peers, ["Kitana", "Jade"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    p2 = gos[1]["p2_name"]
    c1.send({"type": "match_state", "match": gos[1]["match"], "state": "in_match"})  # only P1's game started
    with caplog.at_level("INFO", logger="mk3d.server"):
        await c2.request({"type": "result", "match": gos[1]["match"], "outcome": "left",
                          "exit": "window closed", "exit_code": 0})
        over = await c1.expect("series", state="over")
    assert over["outcome"] == "void" and over["winner"] is None and "elo" not in over
    assert (await c2.expect("series", state="over"))["outcome"] == "void"
    for name in ("Kitana", "Jade"):
        assert server.db.rating(server.db.account_by_name(name)["id"], "mkd", "kombat")["elo"] == 475
    assert any(f"{p2}'s game never started its first match: void" in r.getMessage() for r in caplog.records)


async def test_a_game_that_ended_before_its_match_sends_its_last_log_lines(server, connect, udp_peers, caplog):
    """Its launcher sends the game log's last lines with the left report: the server's log has them; junk lines are
    dropped, never refused."""
    sides, gos = await first_match(server, connect, udp_peers, ["Ashrah", "Havik"], ranked=True)
    (_, _), (c2, _) = sides[1], sides[2]
    with caplog.at_level("INFO", logger="mk3d.server"):
        ack = await c2.request({"type": "result", "match": gos[2]["match"], "outcome": "left", "exit": "window closed",
                                "exit_code": 0, "lines": ["[   21.5] link: status booting", "[   48.2] Exit (0)"]})
        assert ack["type"] == "result_ack"
    said = [r.getMessage() for r in caplog.records if "LEFT_REPORT" in r.getMessage()]
    assert "its game ended before the match started, 2 lines" in said[0] and said[2].endswith("| [   48.2] Exit (0)")

    sides, gos = await first_match(server, connect, udp_peers, ["Dairou", "Darrius"], ranked=True)
    (_, _), (c2, _) = sides[1], sides[2]
    caplog.clear()
    with caplog.at_level("INFO", logger="mk3d.server"):
        ack = await c2.request({"type": "result", "match": gos[2]["match"], "outcome": "left",
                                "lines": ["ok", "x" * 201]})
        assert ack["type"] == "result_ack"
    assert not any("LEFT_REPORT" in r.getMessage() for r in caplog.records)


async def test_leaving_a_later_match_of_a_set_before_its_start_still_loses_it(server, connect, udp_peers):
    """Only before anything of the set counted: once a match of it counted, a game closed before the next one starts
    loses the set, so closing it never saves a losing set."""
    sides, gos = await first_match(server, connect, udp_peers, ["Rain", "Tremor"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    p1, p2 = gos[1]["p1_name"], gos[1]["p2_name"]
    s1, _ = await play(c1, c2, gos[1]["match"], 1)  # P1 leads 1-0
    gos = await next_match(server, sides, s1["series"])
    await c2.request({"type": "result", "match": gos[2]["match"], "outcome": "left"})
    over = await c1.expect("series", state="over")
    assert over["outcome"] == "forfeit" and over["left"] == p2 and over["winner"] == p1


async def test_a_game_that_never_started_a_match_after_one_that_did_not_count_changes_no_rating(
        server, connect, udp_peers, caplog):
    """The set's first match desynced (it counts for nobody) and the next one's leaver's game never took its start: at
    0-0 nothing of the set counted yet, so it is void as at its first match (it was a forfeit, 2026-11-19: -13 Elo)."""
    sides, gos = await first_match(server, connect, udp_peers, ["Daegon", "Taven"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    p1, p2 = gos[1]["p1_name"], gos[1]["p2_name"]
    for c in (c1, c2):
        await c.request({"type": "result", "match": gos[1]["match"], "outcome": "desync", "frame": 900})
    s1 = await c1.expect("series")
    assert s1["state"] == "between" and (s1["you"], s1["them"]) == (0, 0)
    gos = await next_match(server, sides, s1["series"])
    c1.send({"type": "match_state", "match": gos[1]["match"], "state": "in_match"})  # only P1's game started
    with caplog.at_level("INFO", logger="mk3d.server"):
        await c2.request({"type": "result", "match": gos[2]["match"], "outcome": "left", "exit": "window closed",
                          "exit_code": 0})
        over = await c1.expect("series", state="over")
    assert over["outcome"] == "void" and over["winner"] is None and "elo" not in over
    for name in (p1, p2):
        assert server.db.rating(server.db.account_by_name(name)["id"], "mkd", "kombat")["elo"] == 475
    assert any(f"{p2}'s game never started match 2 with nothing counted yet: void" in r.getMessage()
               for r in caplog.records)
    # ... but a match their game did start, left at 0-0, still loses the set (quitting a match never saves it)
    sides, gos = await first_match(server, connect, udp_peers, ["Shujinko", "Onaga"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    for c in (c1, c2):
        await c.request({"type": "result", "match": gos[1]["match"], "outcome": "desync", "frame": 900})
    s1 = await c1.expect("series")
    gos = await next_match(server, sides, s1["series"])
    for c in (c1, c2):
        c.send({"type": "match_state", "match": gos[1]["match"], "state": "in_match"})
    await c2.request({"type": "result", "match": gos[2]["match"], "outcome": "left"})
    over = await c1.expect("series", state="over")
    assert over["outcome"] == "forfeit" and over["winner"] == gos[1]["p1_name"]


async def test_a_player_who_vanishes_mid_match_loses_the_set(server, connect, udp_peers):
    sides, gos = await first_match(server, connect, udp_peers, ["Frost", "Sektor"], ranked=True)
    (c1, _), (c2, _) = sides[1], sides[2]
    p1, p2 = gos[1]["p1_name"], gos[1]["p2_name"]
    s1, _ = await play(c1, c2, gos[1]["match"], 2)  # P2 leads 1-0
    gos = await next_match(server, sides, s1["series"])
    await c2.close()  # P2's launcher goes away during the next match
    await c1.request({"type": "result", "match": gos[1]["match"], "outcome": "disconnected"})
    over = await c1.expect("series", state="over", timeout=3)
    assert over["outcome"] == "forfeit" and over["left"] == p2 and over["winner"] == p1


async def test_kasual_rematches_go_on_through_matches_that_do_not_count(server, connect, udp_peers):
    """Games that lose each other end the match without a result; a Kasual series offers the rematch again however
    often that happens (a ranked set would end without a rating change after series_max_no_contest of them)."""
    sides, gos = await first_match(server, connect, udp_peers, ["Jax", "Sonya"], ranked=False)
    (c1, _), (c2, _) = sides[1], sides[2]
    for _ in range(server.cfg.series_max_no_contest + 1):
        for c in (c1, c2):
            await c.request({"type": "result", "match": gos[1]["match"], "outcome": "disconnected"})
        res = await c1.expect("match_result", match=gos[1]["match"])
        assert res["status"] == "no_contest" and res["left"] is None
        between = await c1.expect("series", state="between")
        c2.take_all("series")
        gos = await next_match(server, sides, between["series"])
    assert between["played"] == server.cfg.series_max_no_contest + 1
