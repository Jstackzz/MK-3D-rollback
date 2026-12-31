"""Tournaments (docs/PROTOCOL.md 1.15): the server's side, mixed into app.Server.

A tournament is the server's own: its bracket (tournament.Bracket) lives here, so it goes on whoever leaves, its
creator too. Players join while it is `open`; it holds up to sixteen and starts when its creator starts it with at
least two (the empty places are byes), or by itself once it is full, and is `running` until its bracket is decided, then `done` for a while (the results)
before it closes.

A bracket match that has its two players waits for both to say they are ready (a player's game may still be playing
the last match's end), counts down and starts as a lobby match does: the players' launchers get match_found (no accept
asked) and both games report its result. One who is not ready in time forfeits it. Matches whose players are free run
at the same time. A player whose connection drops keeps their place for a while (tournament_rejoin_grace) and is out
of the tournament after it; everyone in the tournament who is not playing may watch a match being played.
"""

from __future__ import annotations

import asyncio
import collections
import logging
import secrets
import time
from dataclasses import dataclass, field
from typing import TYPE_CHECKING, Any

from . import protocol as P
from .tournament import BYE, MAX_PLAYERS, MIN_PLAYERS, Bracket, Node

if TYPE_CHECKING:
    from .app import Match, MatchPlayer, Session

log = logging.getLogger("mk3d.server")

TOURNAMENT_MODE = "kombat"  # tournaments are fights: no side modes, no Online Practice


@dataclass(eq=False)
class TourMember:
    account_id: int
    name: str
    session: Session | None
    ready: bool = False
    gone_at: float | None = None  # their connection dropped then (back within the grace, or out)
    out: bool = False             # left the running tournament (or was away too long): still in its lists
    delay: int = 2
    relay: bool = False
    relay_always: bool = False
    link: str = ""
    server_rtt: int | None = None


@dataclass(eq=False)
class Tournament:
    id: str
    name: str
    game: str
    size: int
    double: bool
    rounds: int
    password: str
    host: int  # account: who may start it early and shuffle the draw (the next member when they leave)
    created: float
    members: list[TourMember] = field(default_factory=list)  # while open: in draw order (the first is seed 1)
    state: str = "open"  # open, running, done
    bracket: Bracket | None = None
    chat: collections.deque = field(default_factory=lambda: collections.deque(maxlen=50))
    matches: dict[str, Any] = field(default_factory=dict)      # node -> its Match while that is pending or played
    ready_by: dict[str, float] = field(default_factory=dict)   # node -> both players ready by then, or forfeit
    starts_at: dict[str, float] = field(default_factory=dict)  # node -> both ready: its match starts then
    tries: dict[str, int] = field(default_factory=dict)        # node -> matches of it that came to nothing
    announced: set[Any] = field(default_factory=set)           # nodes whose pairing or result the chat has told
    closes_at: float | None = None  # done: the room stays until then
    mode: str = TOURNAMENT_MODE

    def member(self, account_id: int | None) -> TourMember | None:
        for m in self.members:
            if m.account_id == account_id:
                return m
        return None

    def present(self) -> list[TourMember]:
        return [m for m in self.members if m.session is not None]

    def summary(self) -> dict[str, Any]:
        host = self.member(self.host)
        return {"id": self.id, "name": self.name, "host": host.name if host else "", "game": self.game,
                "size": self.size, "players": len(self.members), "double": self.double, "rounds": self.rounds,
                "locked": bool(self.password), "state": self.state}


class TournamentMixin:
    """app.Server's tournament handlers. Uses the server's sessions, matches and feeds."""

    tournaments: dict[str, Tournament]
    tour_of: dict[int, Tournament]  # by account: a player is in one tournament at a time, kept while they are away

    def _tour_setup(self) -> None:
        self.tournaments = {}
        self.tour_of = {}
        self._handlers.update({  # type: ignore[attr-defined]
            "tournament_create": self.on_tournament_create,
            "tournament_list": self.on_tournament_list,
            "tournament_join": self.on_tournament_join,
            "tournament_quick": self.on_tournament_quick,
            "tournament_leave": self.on_tournament_leave,
            "tournament_start": self.on_tournament_start,
            "tournament_shuffle": self.on_tournament_shuffle,
            "tournament_ready": self.on_tournament_ready,
            "tournament_chat": self.on_tournament_chat,
            "tournament_watch": self.on_tournament_watch,
        })

    # --- what a tournament looks like ---------------------------------------------------------------

    def _tour_state(self, t: Tournament) -> dict[str, Any]:
        now = time.time()
        b = t.bracket
        places = {who: place for place, who in b.placements()} if b is not None else {}
        names = {m.account_id: m.name for m in t.members}
        members = []
        for m in t.members:
            node = b.node_of(m.account_id) if b is not None and not m.out else None
            members.append({
                "name": m.name, "host": m.account_id == t.host, "here": m.session is not None, "out": m.out,
                "ready": m.ready, "ping": m.server_rtt, "link": m.link or None,
                "title": self._title_of(m.account_id, t.game, t.mode),  # type: ignore[attr-defined]
                # the place once the tournament is over (before that it could still change: others go out in the
                # same round); `eliminated`: out of the bracket, lost or left
                "place": places.get(m.account_id) if t.state == "done" else None,
                "eliminated": b is not None and b.is_out(m.account_id),
                "match": node.id if node is not None and node.state in ("ready", "playing") else None,
            })
        state: dict[str, Any] = {
            "id": t.id, "name": t.name, "host": names.get(t.host, ""), "game": t.game, "mode": t.mode,
            "size": t.size, "double": t.double, "rounds": t.rounds, "locked": bool(t.password), "state": t.state,
            "min_players": MIN_PLAYERS, "members": members, "chat": list(t.chat),
            "bracket_size": b.size if b is not None else None, "matches": [], "results": None,
            "closes_in": round(max(0.0, t.closes_at - now), 1) if t.closes_at is not None else None,
        }
        if b is None:
            return state

        def slot(who: Any) -> str | None:
            return None if who is None else "" if who is BYE else names.get(who, "?")

        for node_id in b.order:
            node = b.nodes[node_id]
            m = t.matches.get(node_id)
            ready = [bool((mem := t.member(who)) and mem.ready) if node.state == "ready" else False
                     for who in node.slots]
            state["matches"].append({
                "id": node.id, "bracket": node.bracket, "round": node.round, "round_name": b.round_name(node),
                "a": slot(node.slots[0]), "b": slot(node.slots[1]),
                "winner": slot(node.winner) if node.state == "done" else None,
                "score": list(node.score) if node.score else None, "state": node.state, "how": node.how or None,
                "match": m.id if m is not None and node.state == "playing" else None, "ready": ready,
                "ready_in": round(max(0.0, t.ready_by[node_id] - now), 1) if node_id in t.ready_by else None,
                "starts_in": round(max(0.0, t.starts_at[node_id] - now), 2) if node_id in t.starts_at else None,
            })
        if t.state == "done":
            state["results"] = [{"place": place, "name": names.get(who, "?")} for place, who in b.placements()]
        return state

    def _broadcast_tour(self, t: Tournament, reply_to: tuple[Session, dict[str, Any]] | None = None) -> None:
        self._mark_online()  # type: ignore[attr-defined]
        if t.id not in self.tournaments:
            return
        state = self._tour_state(t)
        for m in t.present():
            out = {"type": "tournament", "tournament": state}
            if reply_to is not None and m.session is reply_to[0] and "id" in reply_to[1]:
                out["id"] = reply_to[1]["id"]
            assert m.session is not None
            m.session.send(out)

    def _tour_note(self, t: Tournament, text: str) -> None:
        """A line from the tournament itself in its chat (no one's name): the pairings, who advanced, the winner."""
        entry = {"from": "", "text": text, "ts": round(time.time(), 3)}
        t.chat.append(entry)
        for m in t.present():
            assert m.session is not None
            m.session.send({"type": "tournament_chat", "tournament": t.id, **entry})

    # --- joining and leaving --------------------------------------------------------------------------

    def _tour_free(self, s: Session) -> None:
        if s.queue is not None or s.lobby is not None or s.match is not None or s.tournament is not None:
            raise P.ProtocolError("busy", "Leave the queue, lobby, match or tournament first.")
        if "tournament" not in s.features:
            raise P.ProtocolError("update_needed", "Update your launcher to play in tournaments.")

    def _tour_code(self) -> str:
        while True:
            code = "".join(self.rng.choice(P.LOBBY_ALPHABET) for _ in range(P.LOBBY_CODE_LEN))  # type: ignore[attr-defined]
            if code not in self.tournaments and code not in self.lobbies:  # type: ignore[attr-defined]
                return code

    def _need_tour(self, s: Session) -> tuple[Tournament, TourMember]:
        t = s.tournament
        member = t.member(s.account_id) if t is not None else None
        if t is None or member is None:
            raise P.ProtocolError("not_in_tournament", "You are not in a tournament.")
        return t, member

    def _tour_add(self, t: Tournament, s: Session, msg: dict[str, Any]) -> TourMember:
        assert s.account_id is not None and s.name is not None
        self._quit_series(s)  # type: ignore[attr-defined]
        member = TourMember(s.account_id, s.name, s)
        self._tour_connection(member, msg)
        # a place in the draw by chance, so the order players joined in says nothing about who meets whom
        t.members.insert(self.rng.randrange(len(t.members) + 1), member)  # type: ignore[attr-defined]
        self.tour_of[s.account_id] = t
        s.tournament = t
        return member

    def _tour_connection(self, member: TourMember, msg: dict[str, Any]) -> None:
        if "link" in msg:
            member.link = self._link(msg)  # type: ignore[attr-defined]
        rtt = msg.get("server_rtt")
        if isinstance(rtt, int) and not isinstance(rtt, bool) and 0 <= rtt <= 5000:
            member.server_rtt = rtt

    def on_tournament_create(self, s: Session, msg: dict[str, Any]) -> None:
        self._tour_free(s)
        game = msg.get("game")
        if game not in P.GAMES or game not in P.PRODUCTS.get(s.product, ()) or TOURNAMENT_MODE not in P.GAMES[game]:
            raise P.ProtocolError("bad_game", f"Unknown game {game!r}.")
        # the most it holds: sixteen unless asked for fewer (launchers before 2.0.46 ask for 8 or 16)
        size = P.get_int(msg, "size", lo=1, hi=64, default=MAX_PLAYERS)
        if not MIN_PLAYERS <= size <= MAX_PLAYERS:
            raise P.ProtocolError("bad_request", f"A tournament is for {MIN_PLAYERS} to {MAX_PLAYERS} players.")
        rounds = P.get_int(msg, "rounds", lo=1, hi=9, default=self.cfg.default_rounds)  # type: ignore[attr-defined]
        if rounds not in P.ROUNDS_ALLOWED:
            raise P.ProtocolError("bad_request", "rounds must be 1, 3 or 5.")
        default_name = f"{s.name}'s tournament"
        name = P.get_str(msg, "name", default=default_name, max_len=128).strip()[: P.LOBBY_NAME_MAX] or default_name
        assert s.account_id is not None
        t = Tournament(id=self._tour_code(), name=name, game=game, size=size,
                       double=P.get_bool(msg, "double", default=False), rounds=rounds,
                       password=P.get_str(msg, "password", default="", max_len=64), host=s.account_id,
                       created=time.time())
        self.tournaments[t.id] = t
        self._tour_add(t, s, msg)
        log.info("tournament %s created by %s: %s, up to %d players, %s elimination, best of %d%s", t.id, s.name, game,
                 size, "double" if t.double else "single", rounds, ", private" if t.password else "")
        self._broadcast_tour(t, reply_to=(s, msg))

    def on_tournament_list(self, s: Session, msg: dict[str, Any]) -> None:
        game = msg.get("game")
        mine = P.PRODUCTS.get(s.product, ())
        found = [t.summary() for t in self.tournaments.values()
                 if t.state != "done" and t.game in mine and (game is None or t.game == game)]
        found.sort(key=lambda entry: (entry["state"] != "open", -entry["players"]))
        self._reply(s, msg, {"type": "tournaments", "tournaments": found})  # type: ignore[attr-defined]

    def _tour_join(self, t: Tournament, s: Session, msg: dict[str, Any]) -> None:
        self._tour_add(t, s, msg)
        log.info("tournament %s: %s joined (%d of %d)", t.id, s.name, len(t.members), t.size)
        self._tour_note(t, f"{s.name} joined ({len(t.members)} of {t.size}).")
        if len(t.members) >= t.size:
            self._tour_begin(t, reply_to=(s, msg))
        else:
            self._broadcast_tour(t, reply_to=(s, msg))

    def on_tournament_join(self, s: Session, msg: dict[str, Any]) -> None:
        self._tour_free(s)
        t = self.tournaments.get(P.get_str(msg, "tournament", max_len=16).strip().upper())
        if t is None or t.game not in P.PRODUCTS.get(s.product, ()):
            raise P.ProtocolError("no_such_tournament", "No tournament with that code.")
        if t.state != "open":
            raise P.ProtocolError("tournament_started", "That tournament has started.")
        if len(t.members) >= t.size:
            raise P.ProtocolError("tournament_full", "That tournament is full.")
        if t.password and P.get_str(msg, "password", default="", max_len=64) != t.password:
            raise P.ProtocolError("bad_password", "Wrong password.")
        self._tour_join(t, s, msg)

    def on_tournament_quick(self, s: Session, msg: dict[str, Any]) -> None:
        """Into the open public tournament of a game that is nearest to full."""
        self._tour_free(s)
        game = msg.get("game")
        if game not in P.PRODUCTS.get(s.product, ()):
            raise P.ProtocolError("bad_game", f"Unknown game {game!r}.")
        found = [t for t in self.tournaments.values()
                 if t.game == game and t.state == "open" and not t.password and len(t.members) < t.size]
        if not found:
            raise P.ProtocolError("no_tournament", "No open tournament right now: create one.")
        self._tour_join(max(found, key=lambda t: (len(t.members) / t.size, -t.created)), s, msg)

    def on_tournament_leave(self, s: Session, msg: dict[str, Any]) -> None:
        t, _ = self._need_tour(s)
        self._tour_leave(t, s.account_id, "left")
        self._reply(s, msg, {"type": "tournament_left", "tournament": t.id, "reason": "left"})  # type: ignore[attr-defined]

    def _tour_leave(self, t: Tournament, account_id: int | None, why: str) -> None:
        """A member goes for good: out of an open tournament's draw; in a running one their matches go to the other
        player from here on (they stay in its lists)."""
        member = t.member(account_id)
        if member is None or account_id is None:
            return
        sess = member.session
        if sess is not None:
            self._tour_unwatch(sess, t)
            sess.tournament = None
        member.session = None
        member.ready = False
        if self.tour_of.get(account_id) is t:
            del self.tour_of[account_id]
        if t.id not in self.tournaments:
            return
        if t.state == "open":
            t.members.remove(member)
            log.info("tournament %s: %s %s (%d of %d)", t.id, member.name, why, len(t.members), t.size)
            if not t.members:
                self._tour_close(t, "empty")
                return
            if t.host == account_id:
                t.host = t.members[0].account_id
            self._tour_note(t, f"{member.name} left.")
        elif t.state == "running" and not member.out:
            assert t.bracket is not None
            member.out = True
            log.info("tournament %s: %s %s: out of it", t.id, member.name, why)
            if not t.bracket.is_out(account_id):
                self._tour_note(t, f"{member.name} left the tournament.")
            for node_id in t.bracket.withdraw(account_id):
                self._tour_node_closed(t, node_id)
            self._tour_advance(t)
        if t.state != "open" and not t.present():
            self._tour_close(t, "everyone left")
            return
        self._broadcast_tour(t)

    def _tour_close(self, t: Tournament, why: str) -> None:
        if self.tournaments.pop(t.id, None) is None:
            return
        log.info("tournament %s closed (%s)", t.id, why)
        for m in t.members:
            if self.tour_of.get(m.account_id) is t:
                del self.tour_of[m.account_id]
            if m.session is not None:
                self._tour_unwatch(m.session, t)
                m.session.tournament = None
                m.session.send({"type": "tournament_left", "tournament": t.id, "reason": "closed"})
                m.session = None
        self._mark_online()  # type: ignore[attr-defined]

    def _tour_dropped(self, s: Session, keep: bool) -> None:
        """A member's session goes (app._detach_account). `keep`: the connection dropped, so their place waits."""
        t = s.tournament
        member = t.member(s.account_id) if t is not None else None
        if t is None or member is None:
            s.tournament = None
            return
        if not keep or t.state == "done":
            self._tour_leave(t, s.account_id, "signed out" if not keep else "gone")
            return
        self._tour_unwatch(s, t)
        s.tournament = None
        member.session = None
        member.ready = False
        member.gone_at = time.time()
        self._tour_recount(t)
        self._broadcast_tour(t)

    def _tour_rejoin(self, s: Session) -> None:
        """Back after a dropped connection (app._login): the same place."""
        t = self.tour_of.get(s.account_id) if s.account_id is not None else None
        member = t.member(s.account_id) if t is not None else None
        if t is None or member is None or t.id not in self.tournaments or member.out:
            return
        member.session = s
        member.gone_at = None
        s.tournament = t
        log.info("tournament %s: %s back after a dropped connection", t.id, s.name)
        self._broadcast_tour(t)

    # --- the draw and the start -------------------------------------------------------------------------

    def _need_host(self, s: Session) -> Tournament:
        t, _ = self._need_tour(s)
        if t.host != s.account_id:
            raise P.ProtocolError("not_host", "Only the tournament's creator can do that.")
        if t.state != "open":
            raise P.ProtocolError("tournament_started", "The tournament has started.")
        return t

    def on_tournament_shuffle(self, s: Session, msg: dict[str, Any]) -> None:
        t = self._need_host(s)
        self.rng.shuffle(t.members)  # type: ignore[attr-defined]
        self._tour_note(t, "The draw was shuffled.")
        self._broadcast_tour(t, reply_to=(s, msg))

    def on_tournament_start(self, s: Session, msg: dict[str, Any]) -> None:
        t = self._need_host(s)
        if len(t.members) < MIN_PLAYERS:
            raise P.ProtocolError("not_enough", f"A tournament starts with at least {MIN_PLAYERS} players.")
        self._tour_begin(t, reply_to=(s, msg))

    def _tour_begin(self, t: Tournament, reply_to: tuple[Session, dict[str, Any]] | None = None) -> None:
        t.state = "running"
        t.bracket = Bracket([m.account_id for m in t.members], t.double)
        log.info("TOURNAMENT %s starts: %s, %d players, %s elimination: %s", t.id, t.game, len(t.members),
                 "double" if t.double else "single", ", ".join(m.name for m in t.members))
        self._tour_note(t, f"The tournament starts: {len(t.members)} players, "
                           f"{'double' if t.double else 'single'} elimination.")
        self._tour_advance(t)
        self._broadcast_tour(t, reply_to=reply_to)

    # --- the bracket moves on ---------------------------------------------------------------------------

    def _tour_node_closed(self, t: Tournament, node_id: str) -> None:
        t.ready_by.pop(node_id, None)
        t.starts_at.pop(node_id, None)
        t.matches.pop(node_id, None)

    def _tour_advance(self, t: Tournament) -> None:
        """After anything that moved the bracket: the chat tells each new result and pairing, a new pairing's two
        players get their time to ready, and a bracket decided ends the tournament."""
        b = t.bracket
        if b is None or t.state != "running":
            return
        now = time.time()
        names = {m.account_id: m.name for m in t.members}
        for node_id in b.order:
            node = b.nodes[node_id]
            if node.state == "done" and node_id not in t.announced:
                t.announced.add(node_id)
                self._tour_node_closed(t, node_id)
                real = [who for who in node.slots if who is not BYE]
                if node.winner is BYE or len(real) < 2:
                    continue  # a walkover past a bye: nothing happened
                winner = names.get(node.winner, "?")
                loser = names.get(next(who for who in real if who != node.winner), "?")
                if node.how == "played":
                    score = sorted(node.score or (0, 0), reverse=True)
                    self._tour_note(t, f"{winner} beat {loser} {score[0]}-{score[1]} ({b.round_name(node)}).")
                else:
                    self._tour_note(t, f"{winner} advanced: {loser} forfeited ({b.round_name(node)}).")
            elif node.state == "ready" and node_id not in t.ready_by and node_id not in t.matches:
                t.ready_by[node_id] = now + self.cfg.tournament_ready_timeout  # type: ignore[attr-defined]
                for who in node.slots:
                    member = t.member(who)
                    if member is not None:
                        member.ready = False
                if (node_id, t.tries.get(node_id, 0)) not in t.announced:
                    t.announced.add((node_id, t.tries.get(node_id, 0)))
                    self._tour_note(t, f"{b.round_name(node)}: {names.get(node.slots[0], '?')} VS "
                                       f"{names.get(node.slots[1], '?')}.")
        if b.done:
            t.state = "done"
            t.closes_at = now + self.cfg.tournament_linger  # type: ignore[attr-defined]
            places = b.placements()
            champion = names.get(b.champion) if b.champion is not None else None
            self._tour_note(t, f"{champion} wins the tournament!" if champion else "The tournament is over: no winner.")
            log.info("TOURNAMENT %s over: %s", t.id,
                     ", ".join(f"{place}. {names.get(who, '?')}" for place, who in places))

    def _tour_recount(self, t: Tournament) -> None:
        """A ready given or taken back: a pairing with both ready counts down to its match; one that lost a ready
        calls its countdown off."""
        b = t.bracket
        if b is None or t.state != "running":
            return
        now = time.time()
        for node in b.ready():
            members = [t.member(who) for who in node.slots]
            both = all(m is not None and m.ready and m.session is not None for m in members)
            if both and node.id not in t.starts_at and node.id not in t.matches:
                t.starts_at[node.id] = now + self.cfg.tournament_countdown  # type: ignore[attr-defined]
                try:
                    asyncio.get_running_loop().call_later(self.cfg.tournament_countdown,  # type: ignore[attr-defined]
                                                          self._tour_countdown_due, t, node.id)
                except RuntimeError:  # no loop (a unit test calling in directly): the tick starts it
                    pass
            elif not both:
                t.starts_at.pop(node.id, None)

    def _tour_countdown_due(self, t: Tournament, node_id: str) -> None:
        at = t.starts_at.get(node_id)
        if at is None or at > time.time() + 0.01 or t.id not in self.tournaments or t.bracket is None:
            return
        del t.starts_at[node_id]
        node = t.bracket.nodes[node_id]
        members = [t.member(who) for who in node.slots]
        if node.state != "ready" or not all(m is not None and m.ready and m.session is not None and
                                            m.session.match is None for m in members):
            self._tour_recount(t)
            self._broadcast_tour(t)
            return
        self._tour_start_match(t, node, members)  # type: ignore[arg-type]

    def on_tournament_ready(self, s: Session, msg: dict[str, Any]) -> None:
        t, member = self._need_tour(s)
        ready = P.get_bool(msg, "ready")
        node = t.bracket.node_of(s.account_id) if t.bracket is not None and t.state == "running" else None
        if node is None or node.state != "ready":
            if ready:
                raise P.ProtocolError("no_match", "You have no match to play right now.")
            return
        if ready and s.match is not None:
            raise P.ProtocolError("busy", "Your last match is not over yet.")
        member.ready = ready
        if "delay" in msg:
            member.delay = P.get_int(msg, "delay", lo=0, hi=P.DELAY_MAX)
        if "relay" in msg:
            member.relay = P.get_bool(msg, "relay")
            member.relay_always = member.relay and P.get_bool(msg, "hide_always", default=False)
        self._tour_connection(member, msg)
        self._tour_recount(t)
        self._broadcast_tour(t, reply_to=(s, msg))

    def _tour_start_match(self, t: Tournament, node: Node, members: list[TourMember]) -> None:
        from .app import Match, MatchPlayer

        assert t.bracket is not None
        now = time.time()
        players = [
            MatchPlayer(side=i + 1, account_id=mem.account_id, name=mem.name, session=mem.session, character="",
                        delay=mem.delay, max_ping=0, region="", elo=None, accepted=True, relay=mem.relay,
                        relay_always=mem.relay_always)
            for i, mem in enumerate(members)
        ]
        m = Match(id=secrets.token_hex(6), game=t.game, mode=t.mode, ranked=False, players=players, created=now,
                  from_queue=False, rounds=t.rounds, state="accepted",
                  deadline=now + self.cfg.udp_timeout, death_traps=False)  # type: ignore[attr-defined]
        m.tournament = t
        m.node = node.id
        t.bracket.start(node.id)
        t.matches[node.id] = m
        t.ready_by.pop(node.id, None)
        self._register_match(m)  # type: ignore[attr-defined]
        for p in players:
            assert p.session is not None
            self._tour_unwatch(p.session, t)
            p.session.send({
                "type": "match_found", "match": m.id, "game": m.game, "mode": m.mode, "ranked": False,
                "side": p.side, "accept_timeout": 0, "accept_required": False,
                # launchers run it as a lobby's match: no accept, no rematch menu, back to the room after it
                "lobby": t.id, "tournament": t.id, "round": t.bracket.round_name(node), "death_traps": False,
                "opponent": self._opponent(m, m.other(p)),  # type: ignore[attr-defined]
            })
        log.info("tournament %s: %s, match %s: %s vs %s", t.id, node.id, m.id, players[0].name, players[1].name)
        self._broadcast_tour(t)

    def _tour_again(self, t: Tournament, node_id: str, blamed: list[int], what: str, tries: bool = True) -> None:
        """A bracket match that came to nothing (never connected, the games parted): its players ready again and it
        is played again, a few times; then whoever it failed on forfeits, or both when that is nobody or both. A match
        nobody won (a draw, `tries` False) is played again as often as it takes."""
        b = t.bracket
        assert b is not None
        node = b.nodes[node_id]
        b.stop(node_id)
        self._tour_node_closed(t, node_id)
        names = " and ".join(mem.name for who in node.slots if (mem := t.member(who)) is not None)
        if tries:
            t.tries[node_id] = t.tries.get(node_id, 0) + 1
        if t.tries.get(node_id, 0) > self.cfg.tournament_retries:  # type: ignore[attr-defined]
            if len(blamed) == 1:
                b.forfeit(node_id, blamed[0])
            else:
                b.void(node_id)
                self._tour_note(t, f"{names}: their match could not be played. Both are out.")
                for who in node.slots:
                    member = t.member(who)
                    if member is not None:
                        member.out = True
        else:
            self._tour_note(t, f"{names}: {what}. Ready again to play it.")
        self._tour_advance(t)
        self._broadcast_tour(t)

    def _tour_match_cancelled(self, m: Match, reason: str, blame: set[int] | frozenset[int]) -> None:
        """A tournament match that never started (app._cancel_match)."""
        t: Tournament = m.tournament
        if t.id not in self.tournaments or t.matches.get(m.node) is not m:
            return
        blamed = [p.account_id for p in m.players if p.side in blame]
        log.info("tournament %s: %s match %s cancelled (%s)", t.id, m.node, m.id, reason)
        self._tour_again(t, m.node, blamed, "the match could not start")

    def _tour_match_over(self, m: Match, status: str, winner: int | None, fault: MatchPlayer | None) -> None:
        """A tournament match is done (app._finalize): its winner goes on; one who left it forfeits; one that did not
        count (the games parted, they do not agree) is played again, and so is one nobody won (a draw)."""
        t: Tournament = m.tournament
        if t.id not in self.tournaments or t.matches.get(m.node) is not m or t.bracket is None:
            return
        p1, p2 = m.players
        if status == "agreed" and winner in (1, 2):
            result = m.players[winner - 1].result or {}
            t.bracket.report(m.node, m.players[winner - 1].account_id,
                             (int(result.get("p1_rounds", 0)), int(result.get("p2_rounds", 0))))
        elif fault is not None:
            t.bracket.forfeit(m.node, fault.account_id)
        elif status == "draw":
            self._tour_again(t, m.node, [], "a draw, nobody won the match", tries=False)
            return
        else:
            self._tour_again(t, m.node, [], "the match did not count")
            return
        for p in (p1, p2):
            member = t.member(p.account_id)
            if member is not None:
                member.ready = False
        self._tour_advance(t)
        self._broadcast_tour(t)

    def _tick_tournaments(self, now: float) -> None:
        for t in list(self.tournaments.values()):
            if t.state == "done":
                if t.closes_at is not None and t.closes_at <= now:
                    self._tour_close(t, "over")
                continue
            # away too long: out of the draw, or out of the running tournament
            for member in [m for m in t.members if m.session is None and not m.out and m.gone_at is not None and
                           m.gone_at + self.cfg.tournament_rejoin_grace <= now]:  # type: ignore[attr-defined]
                self._tour_leave(t, member.account_id, "did not come back")
            b = t.bracket
            if t.id not in self.tournaments or b is None or t.state != "running":
                continue
            for node_id in [n for n, at in t.starts_at.items() if at <= now]:
                self._tour_countdown_due(t, node_id)  # a countdown its timer missed
            moved = False
            for node_id in [n for n, by in t.ready_by.items() if by <= now and n not in t.starts_at]:
                node = b.nodes[node_id]
                if node.state != "ready":
                    t.ready_by.pop(node_id, None)
                    continue
                late = [who for who in node.slots if not ((mem := t.member(who)) and mem.ready)]
                log.info("tournament %s: %s not ready in time: %s", t.id, node_id,
                         ", ".join(mem.name for who in late if (mem := t.member(who))))
                if len(late) == 1:
                    b.forfeit(node_id, late[0])
                else:
                    b.void(node_id)
                    for who in node.slots:
                        member = t.member(who)
                        if member is not None:
                            member.out = True
                moved = True
            if moved:
                self._tour_advance(t)
                self._broadcast_tour(t)

    # --- chat and watching ------------------------------------------------------------------------------

    def on_tournament_chat(self, s: Session, msg: dict[str, Any]) -> None:
        t, _ = self._need_tour(s)
        text = " ".join(P.get_str(msg, "text", max_len=1000).split())
        if not text:
            raise P.ProtocolError("bad_request", "Empty message.")
        text = text[: P.CHAT_MAX]
        now = time.time()
        if now - s.last_chat < self.cfg.chat_interval:  # type: ignore[attr-defined]
            raise P.ProtocolError("slow_down", "You are sending messages too fast.")
        s.last_chat = now
        entry = {"from": s.name, "text": text, "ts": round(now, 3)}
        t.chat.append(entry)
        for m in t.present():
            out = {"type": "tournament_chat", "tournament": t.id, **entry}
            if m.session is s and "id" in msg:
                out["id"] = msg["id"]
            assert m.session is not None
            m.session.send(out)

    def _tour_unwatch(self, s: Session, t: Tournament) -> None:
        for feed in self.feeds.values():  # type: ignore[attr-defined]
            if feed.tournament is t:
                feed.watchers.discard(s)

    def on_tournament_watch(self, s: Session, msg: dict[str, Any]) -> None:
        """Watch one of the tournament's matches being played (`match`: its bracket id, as W1.2), or stop watching
        (`match` ""). The match plays in the watcher's game from both players' feeds, as a lobby's does."""
        t, _ = self._need_tour(s)
        node_id = P.get_str(msg, "match", default="", max_len=16)
        self._tour_unwatch(s, t)
        if not node_id:
            self._reply(s, msg, {"type": "tournament_watching", "tournament": t.id, "match": None})  # type: ignore[attr-defined]
            return
        mine = t.bracket.node_of(s.account_id) if t.bracket is not None else None
        if s.match is not None or (mine is not None and mine.state in ("ready", "playing")):
            raise P.ProtocolError("busy", "You have a match of your own to play.")
        m = t.matches.get(node_id)
        feed = self.feeds.get(m.id) if m is not None else None  # type: ignore[attr-defined]
        if m is None or feed is None or feed.end is not None:
            raise P.ProtocolError("no_match", "That match is not being played.")
        self._reply(s, msg, {"type": "tournament_watching", "tournament": t.id, "match": node_id})  # type: ignore[attr-defined]
        self._watch(s, feed)  # type: ignore[attr-defined]
