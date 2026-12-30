"""The MK3D Online server: TLS/TCP NDJSON sessions, queues, matches, lobbies and the UDP rendezvous.

Everything runs on one asyncio event loop; SQLite is used synchronously from that loop (the
queries are tiny), password hashing runs in the default thread pool.
"""

from __future__ import annotations

import asyncio
import base64
import collections
import functools
import hmac
import itertools
import json
import logging
import os
import random
import re
import secrets
import ssl
import time
import unicodedata
import zlib
from collections.abc import Callable
from contextlib import suppress
from dataclasses import dataclass, field
from typing import Any

from . import auth, elo
from . import protocol as P
from . import upnp
from .db import Database, NameTaken
from .invites import InviteMixin
from .tournaments import TournamentMixin
from .matchmaking import UNREACHABLE, MatchmakingConfig, PingCache, QueueEntry, find_pairs, max_ping_now, pair_key

log = logging.getLogger("mk3d.server")

PENDING_STATES = ("found", "accepted", "punching")
REQUEUE_ALL_REASONS = ("declined", "accept_timeout")  # App._requeues: back in the search, the one at fault too
NEEDS_LOGIN = {
    "logout", "queue_join", "queue_leave", "match_accept", "match_decline", "ping_report", "match_state",
    "result", "lobby_create", "lobby_list", "lobby_join", "lobby_leave", "lobby_chat", "lobby_character",
    "lobby_ready", "lobby_start", "admin_notice", "series_ready", "lobby_role", "feed", "lobby_settings",
    "crash_report", "udp_tunnel", "tunnel", "desync_report", "report_file", "report_done", "lobby_rate",
    "players_open", "players_close", "players_chat",
    "tournament_create", "tournament_list", "tournament_join", "tournament_quick", "tournament_leave",
    "tournament_start", "tournament_shuffle", "tournament_ready", "tournament_chat", "tournament_watch",
    "lobby_invitable", "lobby_invite", "lobby_invite_answer", "lobby_back", "lobby_kick",
}
CRASH_REPORTS_PER_SESSION = 20  # a game crashing over and over says so this many times, then no more
DESYNC_REPORTS_PER_SESSION = 10  # matches out of step a session reports, then no more
DESYNC_LINES = 40  # a desync report's lines from the game's log, 200 characters each at most
# a game that ended before its match started: its log's last lines (20), after where a game that never got to its hold
# point stood (up to 40, launcher 1.0.16), 200 characters each at most
LEFT_LINES = 60
CRASH_TEXT = re.compile(r"[\x20-\x7E]*")  # printable ASCII only: it goes into the log as is
# F3 reports (what a player saw drawn wrong: the game's capture, its log), docs/PROTOCOL.md 1.13.2
REPORTS_PER_SESSION = 3
REPORT_MAX_BYTES = 12 << 20      # a report's files together, as written
REPORT_MAX_FILES = 160
REPORT_PART_CHARS = 16000        # base64 a report_file message carries at most
REPORTS_DIR_MAX_BYTES = 4 << 30  # every report kept: past this, new ones are turned down
REPORT_ID = re.compile(r"[0-9a-f]{16}")
REPORT_FILE = re.compile(r"[A-Za-z0-9_-]{1,40}\.(jpg|png|txt|log)")
FEED_MAGIC = b"MKDR"
FEED_TYPES = (5, 6, 7, 8, 9)  # the spectator feed's packet types (recomp/common/src/mk3d/netplay.cpp)
# a match without a result: the games parted (desync), lost each other (disconnected), the game failed (error), or
# the reporting player's game closed while the match ran (left: they ended it); and a Kombat match played to its end
# that nobody won (draw: its deciding round drawn, docs/PROTOCOL.md 1.9)
RESULT_OUTCOMES = ("desync", "disconnected", "error", "left", "sparring",  # sparring: an Online Practice match ended
                   "draw")
BROKEN_OUTCOMES = ("disconnected", "error", "left")  # the two games are no longer together: no next match


@dataclass
class ServerConfig:
    host: str = "0.0.0.0"
    port: int = 7777
    udp_port: int = 7778
    db_path: str = "server.sqlite"
    certfile: str | None = "server-cert.pem"
    keyfile: str | None = "server-key.pem"
    plain: bool = False
    motd: str = ""
    admins: tuple[str, ...] = ()
    min_client: str = "0.1.0"
    # the release every launcher must update to (JSON, protocol.parse_update), read again when it changes: an older
    # launcher is turned away with it, at its hello or once its match or set is over (Server._push_update)
    update_file: str | None = None
    reports_dir: str | None = None  # where F3 reports are kept (None: this server takes none)
    update_check_interval: float = 10.0
    accept_timeout: float = 20.0
    lobby_countdown: float = 3.0  # both players of a lobby ready: its match starts this long after, by itself
    udp_timeout: float = 10.0
    punch_timeout: float = 10.0
    ping_report_timeout: float = 15.0
    result_timeout: float = 120.0
    abandon_wait: float = 20.0  # after a player's game lost the other, how long the other's report may take
    max_match_seconds: float = 3600.0
    idle_timeout: float = 120.0
    tick_seconds: float = 0.5
    online_push_interval: float = 2.0
    token_days: float = 30.0
    login_fail_limit: int = 10
    login_fail_window: float = 300.0
    chat_interval: float = 0.5
    # PLAYERS ONLINE (docs/PROTOCOL.md 1.14): a game's chat room keeps its last lines for whoever opens it, and a
    # player sends at most `players_chat_burst` lines in any `players_chat_window` seconds (and one per chat_interval)
    players_chat_keep: int = 50
    players_chat_burst: int = 5
    players_chat_window: float = 10.0
    players_max: int = 200  # the players one list shows at most
    # a lobby host's invites (docs/PROTOCOL.md 1.10.3): one is answered within invite_seconds or runs out; a player who
    # declined it or let it run out is not invited again by that host for invite_again_after; a lobby has at most
    # invites_open unanswered at a time
    invite_seconds: float = 45.0
    invite_again_after: float = 30.0
    invites_open: int = 4
    default_rounds: int = 3
    set_wins: int = 3             # a ranked set goes to the first to win this many matches (2 before 0.1.21)
    # casual: both choose a rematch within this, or the series ends; it starts with the result, and the launcher asks
    # once the game has played the match's end (the finisher, a fatality, the winner's pose: up to 30 s)
    rematch_timeout: float = 60.0
    # who may ask for CHARACTER SELECT on the after-match menu: "loser" (the last match's loser only) or "both"
    select_choice: str = "loser"
    # a queue match declined or not accepted in time: everyone goes back in the search (the one who declined too), but
    # those two are not matched with each other again for this long (App._keep_apart)
    apart_after_decline: float = 90.0
    set_next_timeout: float = 90.0  # ranked: both games ready for the set's next match within this, or the one
                                    # that is not loses the set (the last match's ending plays first)
    set_rejoin_grace: float = 20.0  # a player whose launcher drops between two matches has this long to be back
    lobby_rejoin_grace: float = 60.0  # a player whose connection drops gets their lobby place back if back this soon
    series_max_no_contest: int = 3  # matches in a row that do not count end the series (a set without Elo change)
    relay: bool = True           # two players who cannot reach each other play through this server's UDP port
    # every match through the relay (--relay-only): the players' games only ever talk to this server, so no player
    # learns another's address, at the cost of ping for players far from the server (two on the US west coast: ~20 ms
    # straight, ~140 ms through a server in Virginia). Otherwise only the matches of a player who asked to hide their
    # address ("relay" in queue_join / lobby_ready) go through it.
    relay_only: bool = False
    # a match relayed only because a player hides their address, whose ping through the relay is over this (ms),
    # tries a direct connection between the two (each learns the other's address then) and is played that way if
    # it is at least direct_gain_ms faster, else back through the relay. 0: never. A player who hides their address
    # always (hide_always) is never tried directly.
    direct_above_ms: int = 100
    direct_gain_ms: int = 20
    relay_test_delay_ms: int = 0  # development: the relay holds each packet this long (a relay far away)
    relay_rate: float = 400.0     # packets a second each player may send through the relay (a game sends ~120)
    relay_burst: float = 800.0
    # seconds a route outlives its match: the games report the result at the round that decides it and play the
    # match's end on through the relay after it (the finisher, a fatality, the winner's pose: up to 30 s, then 2 s
    # before they park, link.cpp RequestPark); 15 s cut a fatality off and both games stood still until then
    relay_linger: float = 60.0
    max_spectators: int = 8       # a lobby's spectators, besides its two players
    # King of the Hill lobbies (docs/PROTOCOL.md 1.10.2): a match's spectators rate its winner in a window of
    # `respect_window` seconds that opens once everyone in the lobby is back in it (their games still play the match's
    # end first, up to 30 s, behind the players), or `respect_wait` seconds after the result at the latest, whoever is
    # not back; the next match starts once the rating is done
    respect_window: float = 5.0
    respect_wait: float = 60.0
    # a launcher that cannot say when its game is back (2.0.25 and before, no "lobby_back" feature) counts as back
    # this long after the result, or at once when its player readies (a game that shows the match cannot)
    respect_legacy_back: float = 30.0
    # and with someone waiting in line, how long the two players have to ready once they are the two to play; one
    # who has not goes to the back of the line (a king loses the crown), so nobody away holds the line up
    koth_ready_timeout: float = 90.0
    # tournaments (docs/PROTOCOL.md 1.15): a bracket match's two players ready within this, or the one who is not
    # forfeits it (their game may still play the last match's end: up to 30 s); the countdown once both are; how long
    # a dropped connection keeps a place; matches of one pairing that may come to nothing before it is decided without
    # one; how long a finished tournament's room stays (the results)
    tournament_ready_timeout: float = 90.0
    tournament_countdown: float = 3.0
    tournament_rejoin_grace: float = 60.0
    tournament_retries: int = 2
    tournament_linger: float = 600.0
    feed_max_bytes: int = 8 << 20  # a lobby match's spectator feed, at most (a long chess game writes ~2 MB)
    feed_linger: float = 180.0    # seconds a feed outlives its match: its end still plays, spectators run behind
    upnp: bool = False            # open the TCP and UDP ports on the router of a home PC (UPnP)
    upnp_location: str | None = None  # development: a router description to use instead of discovering one
    upnp_renew: float = 1200.0
    scrypt_n: int = auth.SCRYPT_N
    mm: MatchmakingConfig = field(default_factory=MatchmakingConfig)


@dataclass
class Report:
    """An F3 report coming in (report_file messages, then report_done): its folder and what was written to it."""

    folder: str
    game: str
    bytes: int = 0
    files: set[str] = field(default_factory=set)
    parts: dict[str, int] = field(default_factory=dict)  # a file still coming in: the next part expected
    pending: dict[str, list[bytes]] = field(default_factory=dict)  # its parts so far
    done: bool = False


class Session:
    """One TCP connection."""

    _ids = itertools.count(1)

    def __init__(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        self.id = next(self._ids)
        self.reader = reader
        self.writer = writer
        peer = writer.get_extra_info("peername") or ("?", 0)
        self.ip: str = peer[0]
        self.hello = False
        self.client_version = ""
        self.product = P.DEFAULT_PRODUCT  # which app (P.PRODUCTS), from its hello
        self.features: set[str] = set()  # what its launcher can do beyond the protocol's start (hello, P.FEATURES)
        self.crash_reports = 0
        self.desync_reports = 0
        self.reports: dict[str, Report] = {}  # F3 reports coming in, and the ones saved (by id)
        self.account_id: int | None = None
        self.name: str | None = None
        self.admin = False
        self.token_hash: str | None = None
        self.udp_token: str | None = None
        self.udp_public: tuple[str, int] | None = None
        self.udp_lan = ""
        self.udp_seen = 0.0
        self.queue: QueueEntry | None = None
        self.lobby: Lobby | None = None
        self.match: Match | None = None
        self.tournament: Any = None  # the tournaments.Tournament it is in
        self.last_chat = 0.0
        # PLAYERS ONLINE (docs/PROTOCOL.md 1.14): the game its launcher shows (`presence`), the game open on that PC
        # ("" none), the game whose PLAYERS ONLINE screen is open (its list and chat come to it), its recent lines
        self.presence_game = ""
        self.playing_game = ""
        self.room: str | None = None
        self.room_chats: collections.deque[float] = collections.deque()
        self.closed = False

    def __repr__(self) -> str:
        return f"<Session {self.id} {self.name or '-'} {self.ip}>"

    def send(self, msg: dict[str, Any]) -> None:
        if self.closed:
            return
        try:
            self.writer.write(P.encode(msg))
            transport = self.writer.transport
            if transport is not None and transport.get_write_buffer_size() > 1 << 20:
                log.warning("%r is not reading; closing", self)
                self.close()
        except (ConnectionError, RuntimeError, OSError):
            self.close()

    def close(self) -> None:
        if not self.closed:
            self.closed = True
            with suppress(Exception):
                self.writer.close()


@dataclass(eq=False)
class MatchPlayer:
    side: int
    account_id: int
    name: str
    session: Session | None
    character: str
    delay: int
    max_ping: int
    region: str
    elo: int | None
    title: str | None = None  # the title their ranked record shows (elo.title), with elo
    entry: QueueEntry | None = None
    accepted: bool = False
    relay: bool = False  # asked to hide their address: the match goes through this server's relay
    relay_always: bool = False  # even when the relay's ping is high (never tried directly)
    tunnel: bool = False  # no UDP of theirs reaches this server: their packets go on their connection, then the relay
    link: str = ""  # "ethernet", "wifi", "other" ("" unknown): shown to the opponent with match_found
    server_rtt: int | None = None  # their round trip to this server, ms
    ping: dict[str, Any] | None = None
    result: dict[str, Any] | None = None
    game_state: str = ""  # what their own game last said of the match (match_state): "in_match" once it took the start


@dataclass(eq=False)
class Match:
    id: str
    game: str
    mode: str
    ranked: bool
    players: list[MatchPlayer]
    created: float
    from_queue: bool
    lobby: Lobby | None = None
    rounds: int = 3
    state: str = "found"
    deadline: float = 0.0
    key: str = ""
    seed: int = 0
    rtt_ms: int = 0
    started: float | None = None
    game_state: str = ""
    # the two ends the relay joins: endpoints, or a tunnelled player's account (their connection carries the packets)
    relay: tuple[tuple[str, int] | int, tuple[str, int] | int] | None = None
    relay_rtt: int | None = None  # the ping through the relay, measured before a direct try (direct_above_ms)
    direct_tried: bool = False
    series: Series | None = None
    death_traps: bool = True
    tournament: Any = None  # the tournaments.Tournament whose bracket match it is, and which (`node`)
    node: str = ""

    def player_for(self, account_id: int | None) -> MatchPlayer | None:
        for p in self.players:
            if p.account_id == account_id:
                return p
        return None

    def other(self, p: MatchPlayer) -> MatchPlayer:
        return self.players[1] if p is self.players[0] else self.players[0]


@dataclass(eq=False)
class SeriesPlayer:
    account_id: int
    name: str
    side: int
    character: str
    delay: int
    max_ping: int
    region: str
    elo: int | None
    title: str | None = None  # the title their ranked record shows (elo.title), with elo
    relay: bool = False
    relay_always: bool = False
    wins: int = 0
    ready: bool = False
    choice: str = ""  # casual, once ready: "rematch" (the same fighters) or "select" (both pick again)


@dataclass(eq=False)
class Series:
    """The matches two players play one after another from a queue match. Casual: another one whenever both want a
    rematch. Ranked: a set, won by the first to win `need` matches, each match's winner keeping their fighter for the
    next one; Elo moves once, at its end, and a player who leaves before then (declines the next match, lets its time
    run out, searches again) loses it."""
    id: str
    game: str
    mode: str
    ranked: bool
    need: int  # matches that win a ranked set; 0 casual
    players: list[SeriesPlayer]
    created: float
    state: str = "between"  # between matches (both must be ready for the next), playing, over
    deadline: float = 0.0
    match: Match | None = None
    played: int = 0
    no_contests: int = 0  # in a row
    last_picks: tuple[str, str] | None = None  # P1's and P2's fighters in the last agreed match (game character ids)
    # ranked: the last counted match's winner and the fighter they won with (a game character id), theirs again in the
    # next match while the loser picks again; None when the games did not agree on the fighters (both pick then)
    winner_keeps: tuple[SeriesPlayer, str] | None = None
    # the last match's loser, when it was agreed with a winner (None after one that did not count): the one who may
    # ask for character select (App._may_select)
    last_loser: SeriesPlayer | None = None
    death_traps: bool = True
    lobby: Lobby | None = None  # a private match's room (Lobby.duel): its series, casual, until a player leaves it

    def player_for(self, account_id: int | None) -> SeriesPlayer | None:
        for p in self.players:
            if p.account_id == account_id:
                return p
        return None

    def other(self, p: SeriesPlayer) -> SeriesPlayer:
        return self.players[1] if p is self.players[0] else self.players[0]


@dataclass(eq=False)
class LobbyMember:
    session: Session
    character: str = ""
    ready: bool = False
    delay: int = 2
    spectator: bool = False  # watches the lobby's matches instead of playing them
    relay: bool = False  # asked to hide their address (with their ready): their matches go through the relay
    relay_always: bool = False  # even when the relay's ping is high (with their ready)
    link: str = ""  # their PC's connection ("ethernet", "wifi", "other"; "" unknown), with their join or ready
    server_rtt: int | None = None  # their round trip to this server, ms, with their join or ready


@dataclass(eq=False)
class LobbySeat:
    """A lobby place kept for a player whose connection dropped: their next login within the grace takes it again."""
    lobby: Lobby
    character: str
    spectator: bool
    until: float
    in_line: bool = False  # King of the Hill: they played or waited to (back at the end of the line)


@dataclass(eq=False)
class Rating:
    """A King of the Hill match's rating (docs/PROTOCOL.md 1.10.2): its spectators rate how its winner played, each a
    whole number from 0 to 10, until `closes` or until every one of them still in the lobby has; each rating adds its
    number to the winner's Respect Points in the lobby's game and mode. The window opens (`closes` is set) once everyone
    who was in the lobby when the match ended is back in it (`waiting` empties, or only members who have left are
    left), or at `deadline` whoever is not: their games still play the match's end, which the rating must not cut
    short. Until then the next match waits for it, and the lobby's state carries `rating_wait` instead of `rating`."""
    match: str
    mode: str  # the match's: the host may change the lobby's while its win is rated (1.10.5)
    winner: int  # account
    winner_name: str
    loser_name: str
    raters: dict[int, str]  # account -> name: the lobby's spectators when the match ended
    ended: float  # when the match's result came in
    waiting: dict[int, str]  # account -> name: the lobby's members when the match ended whose game is not back yet
    deadline: float  # the window opens by then
    closes: float | None = None  # None: the window has not opened
    scores: dict[int, int] = field(default_factory=dict)  # account -> their rating
    pending: list[str] = field(default_factory=list)  # who it still waits for (names), as of the last _koth_update


@dataclass(eq=False)
class Lobby:
    id: str
    name: str
    game: str
    mode: str
    region: str
    rounds: int
    password: str
    host: Session
    members: list[LobbyMember]
    created: float
    chat: collections.deque = field(default_factory=lambda: collections.deque(maxlen=30))
    match: Match | None = None
    death_traps: bool = True
    max_spectators: int = 8
    feed: Feed | None = None  # the spectator feed of the lobby's last match
    starts_at: float | None = None  # both players ready: the match starts by itself then (the 3-2-1 countdown)
    countdown: int = 0  # the countdowns begun, so a called-off one's timer does nothing
    # King of the Hill (docs/PROTOCOL.md 1.10.2): the winner stays on as the king, side 1 in the next match; the loser
    # goes to the back of the line and the first in line plays the king next. Everyone not playing watches.
    koth: bool = False
    line: list[LobbyMember] = field(default_factory=list)  # spectators waiting for their turn to play, the next first
    king: LobbyMember | None = None
    streak: int = 0  # the king's wins in a row
    rating: Rating | None = None  # the last match's, while its spectators rate its winner
    ready_by: float | None = None  # with someone in line: the two players ready by then, or go to the back of it
    ready_pair: frozenset[int] | None = None  # the two players ready_by was set for (accounts)
    # a private match (docs/PROTOCOL.md 1.10.4): a room for two, nobody watching, whose matches after the first are a
    # casual series' (the score, and the after-match menu's REMATCH, CHARACTER SELECT, MAIN MENU)
    duel: bool = False
    private: bool = False  # a duel out of the list: by its code or an invite only
    series: Series | None = None  # the duel's series, from its first match's end until it is over
    # accounts its host removed (1.10.6): out for as long as the lobby lives, or until its host invites them again
    removed: set[int] = field(default_factory=set)

    @property
    def for_two(self) -> bool:
        """Its two players alone, nobody watching: Online Practice, a private match."""
        return self.duel or self.mode in P.LOBBY_ONLY_MODES

    @property
    def state(self) -> str:
        if self.match is not None or self.series is not None:  # (a private match's players choose between two matches)
            return "in_match"
        return "full" if len(self.players()) >= 2 else "open"

    def players(self) -> list[LobbyMember]:
        return [m for m in self.members if not m.spectator]

    def spectators(self) -> list[LobbyMember]:
        return [m for m in self.members if m.spectator]

    def member(self, s: Session) -> LobbyMember | None:
        for m in self.members:
            if m.session is s:
                return m
        return None

    def summary(self) -> dict[str, Any]:
        return {
            "id": self.id, "name": self.name, "host": self.host.name, "game": self.game, "mode": self.mode,
            "region": self.region, "players": len(self.players()), "max_players": 2,
            "spectators": len(self.spectators()), "max_spectators": self.max_spectators,
            "locked": bool(self.password), "state": self.state, "rounds": self.rounds, "death_traps": self.death_traps,
            "koth": self.koth, "in_line": len(self.line), "duel": self.duel,
        }

    def full_state(self, title_of: Callable[[Session], str | None] | None = None,
                   respect_of: Callable[[Session], int] | None = None) -> dict[str, Any]:
        """title_of: a member's ranked title in the lobby's game and mode (none without it); respect_of: their Respect
        Points there (King of the Hill lobbies)."""
        now = time.time()
        members = []
        for m in self.members:
            entry = {"name": m.session.name, "character": m.character, "ready": m.ready, "host": m.session is self.host,
                     "spectator": m.spectator, "link": m.link or None, "ping": m.server_rtt,
                     "title": title_of(m.session) if title_of else None}
            if self.koth:
                entry["line"] = self.line.index(m) + 1 if m in self.line else None
                entry["respect"] = respect_of(m.session) if respect_of else 0
            members.append(entry)
        state = {
            "id": self.id, "name": self.name, "host": self.host.name, "game": self.game, "mode": self.mode,
            "region": self.region, "rounds": self.rounds, "locked": bool(self.password), "state": self.state,
            "death_traps": self.death_traps, "max_spectators": self.max_spectators,
            "match": self.match.id if self.match is not None else None,
            "starts_in": round(max(0.0, self.starts_at - now), 2) if self.starts_at is not None else None,
            "koth": self.koth, "duel": self.duel, "private": self.private,
            "members": members,
            "chat": list(self.chat),
        }
        if self.koth:
            r = self.rating
            state["king"] = self.king.session.name if self.king is not None else None
            state["streak"] = self.streak if self.king is not None else 0
            state["rating"] = None if r is None or r.closes is None else {
                "match": r.match, "winner": r.winner_name, "loser": r.loser_name,
                "seconds": round(max(0.0, r.closes - now), 2), "raters": sorted(r.raters.values(), key=str.lower),
                "rated": sorted((r.raters[a] for a in r.scores), key=str.lower),
            }
            # a match is rated once everyone is back in the lobby: who the window waits for, and how long at most
            state["rating_wait"] = None if r is None or r.closes is not None else {
                "match": r.match, "winner": r.winner_name, "loser": r.loser_name, "waiting": list(r.pending),
                "seconds": round(max(0.0, r.deadline - now), 2),
            }
            state["ready_by"] = round(max(0.0, self.ready_by - now), 2) if self.ready_by is not None else None
        return state


@dataclass(eq=False)
class Feed:
    """What a lobby match's two games write for its spectators (docs/PROTOCOL.md 1.10.1), kept from the match's start
    until a while after it is done: the end still plays after the result, and spectators run behind the players."""
    match: str
    lobby: Lobby | None    # None: a tournament's match (`tournament`)
    info: dict[str, Any]   # the spectate message
    sides: dict[int, int]  # account id -> the side byte its game's packets carry (0 P1, 1 P2)
    chunks: list[str] = field(default_factory=list)  # base64, each whole packets
    size: int = 0
    watchers: set[Session] = field(default_factory=set)
    end: dict[str, Any] | None = None  # the spectate_end message, once the match is done
    expires: float | None = None
    full: bool = False
    tournament: Any = None


@dataclass(eq=False)
class RelayRoute:
    """Where the relay sends what one player sends: to the other player's endpoint, or on their connection when they
    are tunnelled (`partner` is their account then), for one match."""

    partner: tuple[str, int] | int
    match: str
    tokens: float
    last: float
    expires: float | None = None
    packets: int = 0
    dropped: int = 0


def _is_hello(data: bytes) -> bool:
    if data[:1] != b"{":
        return False
    try:
        msg = json.loads(data.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError):
        return False
    return isinstance(msg, dict) and msg.get("type") == "hello"


class Rendezvous(asyncio.DatagramProtocol):
    """UDP endpoint: learns each client's public address from its hello and acknowledges it, and relays the
    packets of matches whose players cannot reach each other directly."""

    def __init__(self, server: Server) -> None:
        self.server = server
        self.transport: asyncio.DatagramTransport | None = None

    def connection_made(self, transport: asyncio.BaseTransport) -> None:
        self.transport = transport  # type: ignore[assignment]

    def datagram_received(self, data: bytes, addr: tuple[str, int]) -> None:
        if self.transport is None:
            return
        route = self.server.relay_routes.get((addr[0], addr[1]))
        if route is not None and not _is_hello(data):
            self.server.relay_packet(route, data, self.transport)
            return
        if len(data) > P.MAX_DATAGRAM:
            return
        try:
            msg = json.loads(data.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError):
            return
        if not isinstance(msg, dict) or msg.get("type") != "hello" or not isinstance(msg.get("token"), str):
            return
        session = self.server.by_udp_token.get(msg["token"])
        if session is None or session.closed:
            return  # unknown tokens are never answered: no reflection
        self.server.on_udp_hello(session, (addr[0], addr[1]), msg)
        reply: dict[str, Any] = {"type": "hello_ack", "public": P.format_endpoint(addr)}
        t = msg.get("t")
        if isinstance(t, (int, float)) and not isinstance(t, bool):
            reply["t"] = t
        out = P.encode_datagram(reply)
        if len(out) <= len(data):  # never answer with more bytes than were sent
            self.transport.sendto(out, addr)

    def error_received(self, exc: Exception) -> None:
        log.debug("udp: %s", exc)


class Server(TournamentMixin, InviteMixin):
    def __init__(self, cfg: ServerConfig | None = None) -> None:
        self.cfg = cfg or ServerConfig()
        self.db: Database | None = None
        self.rng = random.SystemRandom()
        self.sessions: set[Session] = set()
        self.by_account: dict[int, Session] = {}
        self.by_udp_token: dict[str, Session] = {}
        self.queue: dict[int, QueueEntry] = {}
        self.matches: dict[str, Match] = {}
        self.series: dict[str, Series] = {}
        self.series_of: dict[int, Series] = {}  # by account: a player is in one series at a time
        self.lobbies: dict[str, Lobby] = {}
        self.lobby_seats: dict[int, LobbySeat] = {}  # by account: kept while its launcher reconnects
        self.feeds: dict[str, Feed] = {}  # by match id
        self.relay_routes: dict[tuple[str, int], RelayRoute] = {}
        self.tunnel_routes: dict[int, RelayRoute] = {}  # by account: what a tunnelled player sends
        self.ping_cache = PingCache()
        self.apart: dict[tuple[int, int], float] = {}  # account pairs not matched again until then (_keep_apart)
        self.login_failures: dict[str, collections.deque[float]] = {}
        self.tcp_port = self.cfg.port
        self.udp_port = self.cfg.udp_port
        self.fingerprint: str | None = None
        self.public_address = ""  # the router's, when UPnP opened the ports
        self._upnp_gateway: upnp.Gateway | None = None
        self._upnp_task: asyncio.Task | None = None
        self._tcp: asyncio.base_events.Server | None = None
        self._udp: asyncio.DatagramTransport | None = None
        self._ticker_task: asyncio.Task | None = None
        self._online_dirty = True
        self._online_last = 0.0
        self._online_payload_last: dict[str, Any] | None = None
        self._update: dict[str, Any] | None = None  # the update file's release (_latest_release)
        self._update_stamp: tuple[int, int] | None = None
        self._update_checked = 0.0
        self._update_pushed: str | None = None  # the release last announced in the log
        self._dummy_hash: str | None = None
        # PLAYERS ONLINE: each game's chat room's last lines, the list each room was last sent, ranks looked up lately
        self.room_chat: dict[str, collections.deque[dict[str, Any]]] = {}
        self._players_last: dict[str, dict[str, Any]] = {}
        self._players_pushed = 0.0
        self._title_cache: dict[tuple[int, str], tuple[str | None, float]] = {}
        self._handlers: dict[str, Callable[[Session, dict[str, Any]], Any]] = {
            "hello": self.on_hello,
            "register": self.on_register,
            "login": self.on_login,
            "auth": self.on_auth,
            "logout": self.on_logout,
            "profile": self.on_profile,
            "online": self.on_online,
            "ping": self.on_ping,
            "admin_notice": self.on_admin_notice,
            "queue_join": self.on_queue_join,
            "queue_leave": self.on_queue_leave,
            "match_accept": self.on_match_accept,
            "match_decline": self.on_match_decline,
            "ping_report": self.on_ping_report,
            "match_state": self.on_match_state,
            "result": self.on_result,
            "lobby_create": self.on_lobby_create,
            "lobby_list": self.on_lobby_list,
            "lobby_join": self.on_lobby_join,
            "lobby_leave": self.on_lobby_leave,
            "lobby_chat": self.on_lobby_chat,
            "lobby_character": self.on_lobby_character,
            "lobby_ready": self.on_lobby_ready,
            "lobby_start": self.on_lobby_start,
            "lobby_role": self.on_lobby_role,
            "lobby_settings": self.on_lobby_settings,
            "lobby_kick": self.on_lobby_kick,
            "lobby_rate": self.on_lobby_rate,
            "lobby_back": self.on_lobby_back,
            "feed": self.on_feed,
            "series_ready": self.on_series_ready,
            "leaderboard": self.on_leaderboard,
            "crash_report": self.on_crash_report,
            "desync_report": self.on_desync_report,
            "report_file": self.on_report_file,
            "report_done": self.on_report_done,
            "udp_tunnel": self.on_udp_tunnel,
            "tunnel": self.on_tunnel,
            "presence": self.on_presence,
            "players_open": self.on_players_open,
            "players_close": self.on_players_close,
            "players_chat": self.on_players_chat,
        }
        self._tour_setup()
        self._invite_setup()

    # --- lifecycle --------------------------------------------------------------------------------

    def _ssl_context(self) -> ssl.SSLContext:
        from .makecert import fingerprint_of_pem

        if not self.cfg.certfile or not self.cfg.keyfile:
            raise FileNotFoundError("TLS needs --cert and --key (create them with: python -m server.makecert)")
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.minimum_version = ssl.TLSVersion.TLSv1_2
        ctx.load_cert_chain(self.cfg.certfile, self.cfg.keyfile)
        self.fingerprint = fingerprint_of_pem(self.cfg.certfile)
        return ctx

    async def start(self) -> None:
        ssl_ctx = None if self.cfg.plain else self._ssl_context()
        self.db = Database(self.cfg.db_path)
        loop = asyncio.get_running_loop()
        self._tcp = await asyncio.start_server(
            self._handle, self.cfg.host, self.cfg.port, ssl=ssl_ctx, limit=P.MAX_LINE + 2
        )
        self.tcp_port = self._tcp.sockets[0].getsockname()[1]
        transport, _ = await loop.create_datagram_endpoint(
            lambda: Rendezvous(self), local_addr=(self.cfg.host, self.cfg.udp_port)
        )
        self._udp = transport  # type: ignore[assignment]
        self.udp_port = transport.get_extra_info("sockname")[1]
        self._update_pushed = (self._latest_release() or {}).get("version")  # nobody connected yet to turn away
        self._ticker_task = asyncio.create_task(self._ticker(), name="mk3d-ticker")
        scheme = "tcp" if self.cfg.plain else "tls"
        log.info("MK3D server %s listening on %s://%s:%d, UDP rendezvous on %d, database %s",
                 P.SERVER_VERSION, scheme, self.cfg.host, self.tcp_port, self.udp_port, self.cfg.db_path)
        log.info("every match through the relay: players never see each other's address" if self.cfg.relay_only
                 else "players connect straight unless one asks to hide their address (then through the relay)")
        if self.fingerprint:
            log.info("certificate SHA-256 fingerprint %s", self.fingerprint)
        if self.cfg.upnp:
            self._upnp_task = asyncio.create_task(self._keep_ports_open(), name="mk3d-upnp")

    async def _keep_ports_open(self) -> None:
        """The server's ports on the router, renewed before their lease runs out."""
        loop = asyncio.get_running_loop()
        ports = [(self.tcp_port, "TCP"), (self.udp_port, "UDP")]
        while True:
            try:
                gateway, address = await loop.run_in_executor(None, upnp.open_ports, ports, self.cfg.upnp_location)
                self._upnp_gateway = gateway
                if address != self.public_address:
                    log.info("router (UPnP): TCP %d and UDP %d open; players connect to %s:%d", self.tcp_port,
                             self.udp_port, address or "this network's public address", self.tcp_port)
                self.public_address = address
            except (upnp.UpnpError, OSError) as exc:
                log.warning("router (UPnP): %s; forward TCP %d and UDP %d to this PC on the router by hand", exc,
                            self.tcp_port, self.udp_port)
            await asyncio.sleep(self.cfg.upnp_renew)

    async def _close_ports(self) -> None:
        gateway, self._upnp_gateway = self._upnp_gateway, None
        if gateway is None:
            return
        loop = asyncio.get_running_loop()

        def close() -> None:
            for port, protocol in ((self.tcp_port, "TCP"), (self.udp_port, "UDP")):
                with suppress(upnp.UpnpError, OSError):
                    upnp.delete_mapping(gateway, port, protocol)

        with suppress(Exception):
            await asyncio.wait_for(loop.run_in_executor(None, close), timeout=5)
        log.info("router (UPnP): ports closed")

    async def stop(self) -> None:
        if self._ticker_task is not None:
            self._ticker_task.cancel()
            with suppress(asyncio.CancelledError):
                await self._ticker_task
        if self._upnp_task is not None:
            self._upnp_task.cancel()
            with suppress(asyncio.CancelledError):
                await self._upnp_task
            await self._close_ports()
        if self._tcp is not None:
            self._tcp.close()
        for s in list(self.sessions):
            self._drop(s)  # leave queues, lobbies and matches while the database is still open
            s.close()
        if self._tcp is not None:
            with suppress(Exception):
                await asyncio.wait_for(self._tcp.wait_closed(), timeout=2)
        if self._udp is not None:
            self._udp.close()
        if self.db is not None:
            self.db.close()
            self.db = None

    async def _ticker(self) -> None:
        last_prune = time.time()
        while True:
            await asyncio.sleep(self.cfg.tick_seconds)
            now = time.time()
            try:
                self._tick(now)
                if now - last_prune > 60:
                    self._prune(now)
                    last_prune = now
            except Exception:  # never let one bad state kill the loop
                log.exception("tick failed")

    def _tick(self, now: float) -> None:
        for m in list(self.matches.values()):
            if m.state == "playing" and self._abandoned(m):
                self._finalize(m, now)
                continue
            if now < m.deadline:
                continue
            if m.state == "found":
                self._cancel_match(m, "accept_timeout", blame={p.side for p in m.players if not p.accepted})
            elif m.state == "accepted":
                self._cancel_match(m, "no_udp", blame={p.side for p in m.players if not self._fresh_udp(m, p)})
            elif m.state == "punching":
                self._cancel_match(m, "ping_timeout", blame={p.side for p in m.players if p.ping is None})
            elif m.state == "playing":
                self._finalize(m, now)
        self._tick_series(now)
        for ep in [ep for ep, r in self.relay_routes.items() if r.expires is not None and r.expires < now]:
            del self.relay_routes[ep]
        for account in [a for a, r in self.tunnel_routes.items() if r.expires is not None and r.expires < now]:
            del self.tunnel_routes[account]
        for feed in [f for f in self.feeds.values() if f.expires is not None and f.expires < now]:
            del self.feeds[feed.match]
            if feed.lobby is not None and feed.lobby.feed is feed:
                feed.lobby.feed = None
        for lobby in [lb for lb in self.lobbies.values() if lb.starts_at is not None and lb.starts_at <= now]:
            self._lobby_countdown_due(lobby)  # a countdown its timer missed
        for lobby in [lb for lb in self.lobbies.values() if lb.koth]:
            if self._rating_due(lobby, now):
                self._broadcast_lobby(lobby)  # the rating opens or closes with time (_koth_update)
            if lobby.ready_by is not None and lobby.ready_by <= now and self.lobbies.get(lobby.id) is lobby:
                self._koth_ready_due(lobby)
        self._tick_tournaments(now)
        self._tick_invites(now)
        self._run_matchmaking(now)
        self._push_online(now)
        self._push_players(now)
        self._push_update(now)

    def _prune(self, now: float) -> None:
        window = self.cfg.login_fail_window
        for ip in [ip for ip, q in self.login_failures.items() if not q or q[-1] < now - window]:
            del self.login_failures[ip]
        for account_id in [a for a, seat in self.lobby_seats.items() if seat.until < now]:
            del self.lobby_seats[account_id]
        self.ping_cache.prune(now)
        for key in [k for k, (_, at) in self._title_cache.items() if at < now - 600]:
            del self._title_cache[key]

    # --- connection handling ----------------------------------------------------------------------

    async def _handle(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        s = Session(reader, writer)
        self.sessions.add(s)
        self._mark_online()
        log.debug("connect %r", s)
        try:
            while not s.closed:
                try:
                    line = await asyncio.wait_for(reader.readline(), timeout=self.cfg.idle_timeout)
                except TimeoutError:
                    s.send({"type": "error", "code": "idle", "message": "No traffic for too long."})
                    break
                except ValueError:  # line longer than the stream limit
                    s.send({"type": "error", "code": "too_long", "message": "Message too long."})
                    break
                except (ConnectionError, ssl.SSLError, OSError):
                    break
                if not line:
                    break
                if len(line) > P.MAX_LINE + 2:
                    s.send({"type": "error", "code": "too_long", "message": "Message too long."})
                    break
                line = line.strip()
                if line:
                    await self._dispatch(s, line)
                with suppress(Exception):
                    await writer.drain()
        finally:
            self._drop(s)
            s.close()
            with suppress(Exception):
                await asyncio.wait_for(writer.wait_closed(), timeout=2)

    def _drop(self, s: Session) -> None:
        if s not in self.sessions:
            return
        self.sessions.discard(s)
        if s.account_id is not None:
            log.info("disconnect %s", s.name)
        self._detach_account(s, keep_seat=True)
        self._mark_online()

    async def _dispatch(self, s: Session, line: bytes) -> None:
        msg: dict[str, Any] | None = None
        try:
            msg = P.decode_line(line)
            mtype = msg["type"]
            handler = self._handlers.get(mtype)
            if handler is None:
                raise P.ProtocolError("unknown_type", f"Unknown message type {mtype!r}.")
            if not s.hello and mtype != "hello":
                raise P.ProtocolError("need_hello", "Send hello first.")
            if mtype in NEEDS_LOGIN and s.account_id is None:
                raise P.ProtocolError("not_logged_in", "Log in first.")
            result = handler(s, msg)
            if asyncio.iscoroutine(result):
                await result
        except P.ProtocolError as exc:
            s.send(self._error(exc.code, exc.message, msg))
        except Exception:
            log.exception("handler failed for %r: %r", s, msg)
            s.send(self._error("internal", "Server error.", msg))

    @staticmethod
    def _error(code: str, message: str, request: dict[str, Any] | None) -> dict[str, Any]:
        out: dict[str, Any] = {"type": "error", "code": code, "message": message}
        if request is not None:
            out["re"] = request.get("type")
            if "id" in request:
                out["id"] = request["id"]
        return out

    @staticmethod
    def _reply(s: Session, request: dict[str, Any], msg: dict[str, Any]) -> None:
        if "id" in request:
            msg["id"] = request["id"]
        s.send(msg)

    async def _blocking(self, fn: Callable[..., Any], *args: Any, **kwargs: Any) -> Any:
        loop = asyncio.get_running_loop()
        return await loop.run_in_executor(None, functools.partial(fn, *args, **kwargs))

    # --- hello, accounts --------------------------------------------------------------------------

    def on_hello(self, s: Session, msg: dict[str, Any]) -> None:
        if msg.get("proto") != P.PROTO:
            s.send({**self._error("proto_mismatch", f"This server speaks protocol {P.PROTO}.", msg),
                    "server_proto": P.PROTO})
            s.close()
            return
        version = str(msg.get("version", "0"))
        product = msg.get("product", P.DEFAULT_PRODUCT)
        if product not in P.PRODUCTS:
            s.send(self._error("bad_product", f"This server knows the apps {', '.join(P.PRODUCTS)}.", msg))
            s.close()
            return
        mk3d = product == P.DEFAULT_PRODUCT
        # MK3D's oldest launcher and its update file are MK3D's; another app has its own oldest version, no updates
        min_client = self._min_client(product)
        update = self._update_for(version) if mk3d else None
        if not P.version_at_least(version, min_client):
            # launchers before 0.1.7 show only the message: it says where the release is
            page = update["page"] if update else P.RELEASES_PAGE
            reply = {**self._error("client_outdated", f"Update the launcher to {min_client} or newer: {page}",
                                   msg), "min_client": min_client}
            if update and P.version_at_least(update["version"], min_client):
                reply["update"] = update  # a launcher with the updater installs it from here
            s.send(reply)
            s.close()
            return
        s.hello = True
        s.client_version = version
        s.product = product
        features = msg.get("features")
        if isinstance(features, list):
            s.features = {f for f in features if isinstance(f, str) and f in P.FEATURES}
        welcome = {
            "type": "welcome", "proto": P.PROTO, "server": P.SERVER_NAME, "version": P.SERVER_VERSION,
            "udp_port": self.udp_port, "motd": self.cfg.motd, "online": self._online_count(product),
            "min_client": min_client, "games": {g: list(P.GAMES[g]) for g in P.PRODUCTS[product]},
            "regions": list(P.REGIONS), "direct_above_ms": self.cfg.direct_above_ms,
            "ranks": elo.ladder(),  # the ranked titles by Elo (0.1.21): since 2026-12-03 the ones every game has
            # each game's own ladder (2026-12-03: MK God Prime is Deadly Alliance's only)
            "ranks_by_game": {g: elo.ladder(g) for g in P.PRODUCTS[product]},
            "rank_wins": elo.wins_rule(),  # the titles a record shows by its wins first (2026-12-02)
            "features": list(P.FEATURES),  # King of the Hill lobbies and their Respect Points, PLAYERS ONLINE
        }
        if update:
            welcome["update"] = update
        self._reply(s, msg, welcome)

    # --- the latest release -----------------------------------------------------------------------

    def _latest_release(self) -> dict[str, Any] | None:
        """The update file's release, read again once the file changes; None without one (or a bad one)."""
        path = self.cfg.update_file
        if not path:
            return None
        try:
            st = os.stat(path)
            stamp: tuple[int, int] | None = (st.st_mtime_ns, st.st_size)
        except OSError:
            stamp = None
        if stamp != self._update_stamp:
            self._update_stamp = stamp
            self._update = None
            if stamp is not None:
                try:
                    with open(path, encoding="utf-8") as f:
                        self._update = P.parse_update(json.load(f))
                    log.info("update file: launchers older than %s must take it", self._update["version"])
                except (OSError, ValueError) as exc:  # a JSON syntax error is a ValueError too
                    log.warning("update file %s ignored: %s", path, exc)
        return self._update

    def _update_for(self, version: str) -> dict[str, Any] | None:
        """The latest release when a launcher of this version is older."""
        latest = self._latest_release()
        if latest is None or P.version_at_least(version, latest["version"]):
            return None
        return latest

    def _min_client(self, product: str) -> str:
        """The oldest launcher let in. MK3D's: --min-client, or the update file's release when that is newer. Every
        release is one every player must take (the owner, 2026-12-03: "make it so that every update is required,
        there are no optional updates"): announcing it is enough, no restart with a new --min-client. Another app
        has its own oldest version and no updates."""
        if product != P.DEFAULT_PRODUCT:
            return P.PRODUCT_MIN_CLIENT.get(product, "0")
        latest = self._latest_release()
        if latest is not None and not P.version_at_least(self.cfg.min_client, latest["version"]):
            return latest["version"]
        return self.cfg.min_client

    def _free_to_update(self, s: Session) -> bool:
        """Nothing of this launcher's own under way that leaving would spoil: no match (from its finding on), and no
        series or ranked set between two of its matches (leaving one between matches loses a set). A search, a lobby
        seat or a lobby match watched it leaves (a lobby keeps its place a while: _detach_account)."""
        if s.match is not None:
            return False
        series = self.series_of.get(s.account_id) if s.account_id is not None else None
        return series is None or series.state == "over"

    def _push_update(self, now: float) -> None:
        """A release announced while launchers are connected: every release is required (_min_client). Each older
        MK3D launcher is turned away with it, as a hello of its version is (client_outdated, with the release to
        install), once nothing of its own is under way (_free_to_update): a match, a series or a ranked set plays on
        to its end first. No `update` goes out before that: a launcher shows one as an offer it may put off (LATER)."""
        if now - self._update_checked >= self.cfg.update_check_interval:
            self._update_checked = now
            latest = self._latest_release()
            version = latest["version"] if latest else None
            if version != self._update_pushed:
                self._update_pushed = version
                if latest is not None:
                    log.info("release %s announced: every older launcher is turned away once nothing of its own is "
                             "under way", version)
        latest = self._update
        if latest is None:
            return
        for s in list(self.sessions):
            if (s.hello and not s.closed and s.product == P.DEFAULT_PRODUCT
                    and not P.version_at_least(s.client_version, latest["version"]) and self._free_to_update(s)):
                log.info("%r turned away: launcher %s, %s required", s, s.client_version, latest["version"])
                s.send({**self._error("client_outdated",
                                      f"Update the launcher to {latest['version']} or newer: {latest['page']}", None),
                        "min_client": latest["version"], "update": latest})
                s.close()

    def _check_rate(self, ip: str) -> None:
        q = self.login_failures.get(ip)
        if not q:
            return
        cutoff = time.time() - self.cfg.login_fail_window
        while q and q[0] < cutoff:
            q.popleft()
        if len(q) >= self.cfg.login_fail_limit:
            raise P.ProtocolError("rate_limited", "Too many failed logins; wait a few minutes.")

    def _failed_login(self, ip: str) -> None:
        self.login_failures.setdefault(ip, collections.deque()).append(time.time())

    async def on_register(self, s: Session, msg: dict[str, Any]) -> None:
        name = P.get_str(msg, "name", max_len=64)
        password = P.get_str(msg, "password", max_len=512)
        if s.account_id is not None:
            raise P.ProtocolError("busy", "Already logged in; log out first.")
        if not P.NAME_RE.match(name):
            raise P.ProtocolError("bad_name", "Names are 3-16 letters, digits, '_' or '-'.")
        if not P.PASSWORD_MIN <= len(password) <= P.PASSWORD_MAX:
            raise P.ProtocolError("bad_password", f"Passwords are {P.PASSWORD_MIN}-{P.PASSWORD_MAX} characters.")
        assert self.db is not None
        if self.db.account_by_name(name) is not None:
            raise P.ProtocolError("name_taken", "That name is taken.")
        pw_hash = await self._blocking(auth.hash_password, password, n=self.cfg.scrypt_n)
        if s.closed or self.db is None:
            return
        try:
            account_id = self.db.create_account(name, pw_hash)
        except NameTaken:
            raise P.ProtocolError("name_taken", "That name is taken.") from None
        log.info("register %s from %s", name, s.ip)
        self._login(s, self.db.account(account_id), msg)

    async def on_login(self, s: Session, msg: dict[str, Any]) -> None:
        name = P.get_str(msg, "name", max_len=64)
        password = P.get_str(msg, "password", max_len=512)
        if s.account_id is not None:
            raise P.ProtocolError("busy", "Already logged in; log out first.")
        self._check_rate(s.ip)
        assert self.db is not None
        row = self.db.account_by_name(name) if P.NAME_RE.match(name) else None
        if row is not None:
            ok = await self._blocking(auth.verify_password, password, row["pw_hash"])
        else:
            if self._dummy_hash is None:  # spend the same time for unknown names
                self._dummy_hash = await self._blocking(auth.hash_password, secrets.token_hex(8), n=self.cfg.scrypt_n)
            await self._blocking(auth.verify_password, password, self._dummy_hash)
            ok = False
        if s.closed or self.db is None:
            return
        if not ok:
            self._failed_login(s.ip)
            raise P.ProtocolError("bad_login", "Wrong name or password.")
        self._login(s, row, msg)

    def on_auth(self, s: Session, msg: dict[str, Any]) -> None:
        token = P.get_str(msg, "token", max_len=256)
        if s.account_id is not None:
            raise P.ProtocolError("busy", "Already logged in; log out first.")
        self._check_rate(s.ip)
        assert self.db is not None
        found = self.db.account_for_token(auth.token_hash(token)) if P.TOKEN_RE.match(token) else None
        if found is None:
            self._failed_login(s.ip)
            raise P.ProtocolError("bad_token", "Saved login expired; log in again.")
        row, _ = found
        # A saved login lasts token_days from its last use, not from the password login that made it: a player who
        # keeps playing is never asked for the password again (a forgotten one cannot be reset, and a player locked out
        # of an account makes a new one, which looks like the old one was deleted).
        expires = time.time() + self.cfg.token_days * 86400
        self.db.renew_token(auth.token_hash(token), expires)
        self._login(s, row, msg, token=token, expires=expires)

    def _login(self, s: Session, row: Any, msg: dict[str, Any], *, token: str | None = None,
               expires: float | None = None) -> None:
        assert self.db is not None
        account_id = int(row["id"])
        old = self.by_account.get(account_id)
        if old is not None and old is not s:
            old.send({"type": "error", "code": "logged_in_elsewhere",
                      "message": "This account logged in from another place."})
            self._detach_account(old, keep_seat=True)  # a launcher back before the server saw it go: its place
            old.close()
        now = time.time()
        if token is None:
            token = auth.new_token()
            expires = now + self.cfg.token_days * 86400
            self.db.add_token(account_id, auth.token_hash(token), expires, now)
        self.db.touch_login(account_id, now)
        s.account_id = account_id
        s.name = row["name"]
        s.admin = row["name"].lower() in {a.lower() for a in self.cfg.admins}
        s.token_hash = auth.token_hash(token)
        s.udp_token = secrets.token_hex(16)
        self.by_udp_token[s.udp_token] = s
        self.by_account[account_id] = s
        self._reply(s, msg, {
            "type": "account", "name": s.name, "token": token, "token_expires": int(expires or 0),
            "udp_token": s.udp_token, "admin": s.admin, "profile": self._profile(row, s.product),
        })
        series = self.series_of.get(account_id)
        sp = series.player_for(account_id) if series is not None else None
        if series is not None and sp is not None:  # back in the middle of one
            s.send(self._series_msg(series, sp, now))
        self._mark_online()
        log.info("login %s from %s (launcher %s)", s.name, s.ip, s.client_version)
        self._rejoin_lobby(s, now)
        self._tour_rejoin(s)

    def _rejoin_lobby(self, s: Session, now: float) -> None:
        """Back within lobby_rejoin_grace of a dropped connection: the lobby takes the player in again (a player's
        place if one is free, else a spectator's), so a moment off the network does not cost them the lobby."""
        seat = self.lobby_seats.pop(s.account_id, None) if s.account_id is not None else None
        if seat is None or seat.until < now or s.lobby is not None or s.queue is not None or s.match is not None:
            return
        lobby = seat.lobby
        if self.lobbies.get(lobby.id) is not lobby:
            return
        if lobby.duel and lobby.series is not None and lobby.series.player_for(s.account_id) is None:
            return  # a private match goes on between two others
        # King of the Hill: one who played or waited to is back in line, at its end (their place went on meanwhile),
        # or plays at once when a place is free and nobody waits
        in_line = lobby.koth and seat.in_line and "koth" in s.features
        if lobby.koth:
            free = lobby.match is None and len(lobby.players()) < 2 and not lobby.line
            spectator = not (in_line and free)  # a launcher without King of the Hill only ever watches one
        else:
            spectator = seat.spectator or len(lobby.players()) >= 2
        if spectator and len(lobby.spectators()) >= lobby.max_spectators:
            return
        member = LobbyMember(s, seat.character, spectator=spectator)
        lobby.members.append(member)
        if in_line and spectator:
            lobby.line.append(member)
        s.lobby = lobby
        log.info("lobby %s: %s back after a dropped connection%s", lobby.id, s.name,
                 " in line" if in_line and spectator else " to watch" if spectator else "")
        self._broadcast_lobby(lobby)
        if spectator and lobby.feed is not None and lobby.feed.end is None:
            self._watch(s, lobby.feed)

    def _detach_account(self, s: Session, keep_seat: bool = False) -> None:
        """Take a session out of queue, lobby and pending match, and forget its login. `keep_seat`: the connection
        dropped (not a logout or a leave), so the lobby place is kept a while for the same account."""
        if s.queue is not None:
            log.info("unqueue %s %s after %d s (signed out or gone)", s.name, s.queue.queue_name,
                     int(time.time() - s.queue.since))
            self.queue.pop(s.queue.account_id, None)
            s.queue = None
        if s.lobby is not None:
            member = s.lobby.member(s)
            if keep_seat and s.account_id is not None and member is not None:
                self.lobby_seats[s.account_id] = LobbySeat(
                    s.lobby, member.character, member.spectator, time.time() + self.cfg.lobby_rejoin_grace,
                    # (a plain lobby's whoever it is: the host may turn King of the Hill on meanwhile, 1.10.5)
                    in_line=not s.lobby.koth or member in s.lobby.line or not member.spectator)
                self._leave_lobby(s, dropped=True)
            else:
                self._leave_lobby(s)
        if s.tournament is not None:
            self._tour_dropped(s, keep_seat)
        m = s.match
        if m is not None:
            s.match = None
            p = m.player_for(s.account_id)
            if p is not None:
                if m.state in PENDING_STATES:
                    self._cancel_match(m, "peer_left", blame={p.side})
                else:
                    p.session = None  # a playing match stays open for the other report
        if s.account_id is not None and self.by_account.get(s.account_id) is s:
            del self.by_account[s.account_id]
            # between two matches of a series the launcher has a moment to come back (a ranked set is lost otherwise)
            series = self.series_of.get(s.account_id)
            sp = series.player_for(s.account_id) if series is not None else None
            if series is not None and sp is not None and series.state == "between":
                sp.ready = False
                series.deadline = min(series.deadline, time.time() + self.cfg.set_rejoin_grace)
                self._send_series(series)
        if s.udp_token is not None:
            self.by_udp_token.pop(s.udp_token, None)
            s.udp_token = None
        s.account_id = None
        s.name = None
        s.admin = False
        s.token_hash = None
        s.room = None  # PLAYERS ONLINE is for signed-in players: the screen opens again after the next login
        self._mark_online()

    def on_logout(self, s: Session, msg: dict[str, Any]) -> None:
        assert self.db is not None
        if s.token_hash:
            self.db.delete_token(s.token_hash)
        log.info("logout %s", s.name)
        self._detach_account(s)
        self._reply(s, msg, {"type": "logged_out"})

    def _profile(self, row: Any, product: str = P.DEFAULT_PRODUCT) -> dict[str, Any]:
        """An account's records in the games of one app (the asking session's product)."""
        assert self.db is not None
        games = P.PRODUCTS.get(product, ())
        stats = {g: v for g, v in self.db.stats(int(row["id"])).items() if g in games}
        # a mode never played ranked comes with the rating it starts from: the launcher's own default is the old start's
        for game in games:
            start = elo.record(elo.INITIAL, 0, 0, game=game)
            for mode in P.GAMES[game]:
                if mode in P.RANKED_MODES:  # Online Practice keeps no records, the side modes no ranked one (1.0.15)
                    stats.setdefault(game, {}).setdefault(mode, {}).setdefault("ranked", dict(start))
        for modes in stats.values():  # a side mode's ranked record from before 1.0.15 stays in the database, unshown
            for mode, kinds in modes.items():
                if mode not in P.RANKED_MODES:
                    kinds.pop("ranked", None)
        # King of the Hill: the Respect Points spectators gave them in each game and mode they have any
        for (game, mode), respect in self.db.respect_all(int(row["id"])).items():
            if game in games:
                stats.setdefault(game, {}).setdefault(mode, {})["respect"] = respect
        return {"name": row["name"], "created": int(row["created"]), "stats": stats}

    def on_profile(self, s: Session, msg: dict[str, Any]) -> None:
        assert self.db is not None
        name = msg.get("name")
        if name:
            if not isinstance(name, str) or not P.NAME_RE.match(name):
                raise P.ProtocolError("no_such_account", "No such player.")
            row = self.db.account_by_name(name)
            if row is None:
                raise P.ProtocolError("no_such_account", "No such player.")
        else:
            if s.account_id is None:
                raise P.ProtocolError("not_logged_in", "Log in first.")
            row = self.db.account(s.account_id)
        self._reply(s, msg, {"type": "profile", **self._profile(row, s.product)})

    # --- online count, notices, keepalive ---------------------------------------------------------

    def _online_count(self, product: str) -> int:
        """Signed-in players of one app."""
        return sum(1 for sess in self.by_account.values() if getattr(sess, "product", P.DEFAULT_PRODUCT) == product)

    def _online_payload(self, product: str = P.DEFAULT_PRODUCT) -> dict[str, Any]:
        """The online counts one app's launchers see: its own players, searches, matches and games."""
        games = P.PRODUCTS.get(product, ())
        entries = [e for e in self.queue.values() if e.game in games]
        queues = collections.Counter(e.queue_name for e in entries)
        playing = sum(len(m.players) for m in self.matches.values() if m.state != "found" and m.game in games)
        connected = sum(1 for sess in self.sessions if sess.product == product)
        return {"type": "online", "count": self._online_count(product), "connected": connected,
                "queued": len(entries), "playing": playing, "queues": dict(sorted(queues.items())),
                "games": self._game_counts(games), "searchers": self._searchers(games)}

    def _searchers(self, games: tuple[str, ...], limit: int = 40) -> list[dict[str, str]]:
        """Who searches, for which game and queue, the longest waiting first (the matchmaking pages list them)."""
        entries = sorted((e for e in self.queue.values() if e.game in games), key=lambda e: (e.since, e.name))[:limit]
        return [{"name": e.name, "game": e.game, "queue": e.queue_name} for e in entries]

    def _game_counts(self, games: tuple[str, ...]) -> dict[str, dict[str, int]]:
        """Each game's players: searching, in its matches (a series between two matches too), in its lobbies
        (spectators too), and `playing`, any of those, each player once."""
        who: dict[str, dict[str, set[int]]] = {
            g: {"searching": set(), "matches": set(), "lobbies": set()} for g in games}

        def add(game: str, kind: str, accounts: Any) -> None:
            if game in who:
                who[game][kind].update(a for a in accounts if a is not None)

        for e in self.queue.values():
            add(e.game, "searching", (e.account_id,))
        for m in self.matches.values():
            if m.state not in ("cancelled", "done"):
                add(m.game, "matches", (p.account_id for p in m.players))
        for series in self.series.values():
            if series.state != "over":
                add(series.game, "matches", (p.account_id for p in series.players))
        for lobby in self.lobbies.values():
            add(lobby.game, "lobbies", (mem.session.account_id for mem in lobby.members))
        for t in self.tournaments.values():
            add(t.game, "lobbies", (mem.account_id for mem in t.present()))
        return {g: {"playing": len(set().union(*kinds.values())), **{k: len(v) for k, v in kinds.items()}}
                for g, kinds in who.items()}

    def _mark_online(self) -> None:
        self._online_dirty = True

    def _push_online(self, now: float) -> None:
        if not self._online_dirty or now - self._online_last < self.cfg.online_push_interval:
            return
        self._online_dirty = False
        last = self._online_payload_last if isinstance(self._online_payload_last, dict) else {}
        pushed = False
        for product in P.PRODUCTS:  # each app's launchers get their own counts, when they changed
            payload = self._online_payload(product)
            if payload == last.get(product):
                continue
            last[product] = payload
            pushed = True
            for s in list(self.sessions):
                if s.hello and s.product == product:
                    s.send(dict(payload))
        self._online_payload_last = last
        if pushed:
            self._online_last = now

    def on_online(self, s: Session, msg: dict[str, Any]) -> None:
        self._reply(s, msg, self._online_payload(s.product))

    def on_ping(self, s: Session, msg: dict[str, Any]) -> None:
        self._reply(s, msg, {"type": "pong", "t": time.time()})

    def on_admin_notice(self, s: Session, msg: dict[str, Any]) -> None:
        if not s.admin:
            raise P.ProtocolError("not_admin", "Only server admins can send notices.")
        text = P.get_str(msg, "text", max_len=500).strip()
        level = msg.get("level", "info")
        if not text or level not in ("info", "warn"):
            raise P.ProtocolError("bad_request", "Notice needs text and level info|warn.")
        self.broadcast_notice(text, level)
        log.info("notice from %s: %s", s.name, text)

    def broadcast_notice(self, text: str, level: str = "info") -> None:
        for other in list(self.sessions):
            if other.hello:
                other.send({"type": "notice", "text": text, "level": level})

    def _game_mode(self, s: Session, msg: dict[str, Any]) -> tuple[str, str]:
        """The request's game and mode, which must be one of the games of the session's app (P.PRODUCTS)."""
        game, mode = P.get_game_mode(msg)
        if game not in P.PRODUCTS.get(s.product, ()):
            raise P.ProtocolError("bad_game", f"Unknown game {game!r}.")
        return game, mode

    # --- queue ------------------------------------------------------------------------------------

    def on_queue_join(self, s: Session, msg: dict[str, Any]) -> None:
        assert self.db is not None and s.account_id is not None and s.name is not None
        game, mode = self._game_mode(s, msg)
        if mode in P.LOBBY_ONLY_MODES:
            raise P.ProtocolError("bad_mode", "Online Practice is played in a lobby: share its code with a friend.")
        ranked = P.get_bool(msg, "ranked", default=False)
        if ranked and mode not in P.RANKED_MODES:
            raise P.ProtocolError("bad_mode", "Ranked is Kombat only: play Chess, Puzzle and Motor Kombat in Kasual or "
                                              "a lobby.")
        region = P.get_region(msg)
        max_ping = P.get_int(msg, "max_ping", lo=0, hi=2000, default=0)
        strict = P.get_bool(msg, "strict", default=False)
        character = P.get_character(msg)
        if mode in P.PICK_IN_GAME_MODES:
            character = ""  # Puzzle Kombat: picked on the game's select screen, whatever the launcher sent
        delay = P.get_int(msg, "delay", lo=0, hi=P.DELAY_MAX, default=2)
        death_traps = P.get_bool(msg, "death_traps", default=True)
        relay = P.get_bool(msg, "relay", default=False)
        relay_always = relay and P.get_bool(msg, "hide_always", default=False)
        link = self._link(msg)
        server_rtt = msg.get("server_rtt")
        if isinstance(server_rtt, bool) or not isinstance(server_rtt, int) or not 0 <= server_rtt <= 5000:
            server_rtt = None
        if s.lobby is not None or s.match is not None or s.tournament is not None:
            raise P.ProtocolError("busy", "Leave the lobby or finish the match first.")
        self._quit_series(s)
        now = time.time()
        record = self.db.rating(s.account_id, game, mode)
        rating, title = record["elo"], elo.title(record["elo"], record["wins"], game=game)
        entry = QueueEntry(
            account_id=s.account_id, name=s.name, game=game, mode=mode, ranked=ranked, region=region,
            max_ping=max_ping, strict=strict, character=character, delay=delay, since=now, elo=rating, title=title,
            public_ip=s.ip, server_rtt=server_rtt, death_traps=death_traps, relay=relay, link=link,
            relay_always=relay_always,
        )
        self.queue[s.account_id] = entry
        s.queue = entry
        waiting = sum(1 for e in self.queue.values() if e.key == entry.key)
        queued = {
            "type": "queued", "game": game, "mode": mode, "ranked": ranked, "region": region,
            "max_ping": max_ping, "strict": strict, "since": now, "in_queue": waiting, "elo": rating,
            "title": title,
        }
        if max_ping > 0:
            queued["ping_widen"] = self.cfg.mm.widen_rule()  # how the server raises it while nobody is found
        self._reply(s, msg, queued)
        log.info("queue %s %s (elo %d %s, %s, ping<=%s%s)", s.name, entry.queue_name, rating, title, region,
                 max_ping or "any", ", strict" if strict else "")
        self._mark_online()
        self._run_matchmaking(now)

    def on_queue_leave(self, s: Session, msg: dict[str, Any]) -> None:
        if s.queue is not None:
            log.info("unqueue %s %s after %d s", s.name, s.queue.queue_name, int(time.time() - s.queue.since))
            self.queue.pop(s.queue.account_id, None)
            s.queue = None
            self._mark_online()
        self._reply(s, msg, {"type": "queue_left", "reason": "left"})

    def _run_matchmaking(self, now: float) -> None:
        if len(self.queue) < 2:
            return
        for k in [k for k, until in self.apart.items() if until <= now]:
            del self.apart[k]
        for a, b in find_pairs(list(self.queue.values()), now, self.cfg.mm, self.ping_cache,
                               relayed=self.cfg.relay_only, apart=self.apart):
            self._create_queue_match(a, b, now)

    def _create_queue_match(self, a: QueueEntry, b: QueueEntry, now: float) -> None:
        sa, sb = self.by_account.get(a.account_id), self.by_account.get(b.account_id)
        for e, sess in ((a, sa), (b, sb)):
            self.queue.pop(e.account_id, None)
            if sess is not None:
                sess.queue = None
        if sa is None or sb is None:  # stale entry; put the live one back
            for e, sess in ((a, sa), (b, sb)):
                if sess is not None:
                    self.queue[e.account_id] = e
                    sess.queue = e
            return
        pair = [(a, sa), (b, sb)]
        self.rng.shuffle(pair)
        players = [
            MatchPlayer(side=i + 1, account_id=e.account_id, name=e.name, session=sess, character=e.character,
                        delay=e.delay, max_ping=max_ping_now(e, now, self.cfg.mm), region=e.region,
                        elo=e.elo if e.ranked else None, title=e.title if e.ranked else None, entry=e,
                        relay=e.relay, link=e.link,
                        relay_always=e.relay_always,
                        server_rtt=e.server_rtt)
            for i, (e, sess) in enumerate(pair)
        ]
        # the arenas' death traps: never in ranked; in casual only when both searches asked for them (a search without
        # them meets one with them, QueueEntry.key: their match has none)
        traps = a.traps and b.traps
        m = Match(id=secrets.token_hex(6), game=a.game, mode=a.mode, ranked=a.ranked, players=players, created=now,
                  from_queue=True, rounds=self.cfg.default_rounds, state="found",
                  deadline=now + self.cfg.accept_timeout, death_traps=traps)
        self._register_match(m)
        for p in players:
            assert p.session is not None
            o = m.other(p)
            p.session.send({
                "type": "match_found", "match": m.id, "game": m.game, "mode": m.mode, "ranked": m.ranked,
                "side": p.side, "accept_timeout": self.cfg.accept_timeout, "accept_required": True, "lobby": None,
                "death_traps": m.death_traps, "opponent": None if m.ranked else self._opponent(m, o),
                # the other player's rank badge at once, ranked too (2026-12-04, the owner's popup: OPPONENT FOUND with
                # their badge; a ranked name still waits for match_peer, once both accepted, so nobody can dodge)
                "opponent_title": self._title_of(o.account_id, m.game, m.mode),
                "connection": self._connection(m, p),
            })
        log.info("match %s found: %s vs %s (%s/%s %s)", m.id, players[0].name, players[1].name, m.game, m.mode,
                 "ranked" if m.ranked else "casual")

    def _register_match(self, m: Match) -> None:
        assert self.db is not None
        self.matches[m.id] = m
        for p in m.players:
            if p.session is not None:
                p.session.match = m
        self.db.create_match(m.id, m.game, m.mode, m.ranked, m.lobby.id if m.lobby else None,
                             m.players[0].account_id, m.players[1].account_id, m.created)
        self._mark_online()

    @staticmethod
    def _link(msg: dict[str, Any]) -> str:
        link = msg.get("link")
        return link if link in ("ethernet", "wifi", "other") else ""

    def _connection(self, m: Match, p: MatchPlayer) -> dict[str, Any]:
        """The other player's connection, as this one sees it with match_found (ranked too, without who it is): their
        PC's link, their round trip to this server, and the round trip between the two when known: measured by an
        earlier match of theirs, or both ways to this server when the match goes through its relay."""
        o = m.other(p)
        estimate = self.ping_cache.get(p.account_id, o.account_id, time.time())
        if estimate == UNREACHABLE:
            estimate = None
        measured = estimate is not None
        relayed = self.cfg.relay_only or p.relay or o.relay
        if estimate is None and relayed and p.server_rtt is not None and o.server_rtt is not None:
            estimate = p.server_rtt + o.server_rtt
        return {"link": o.link or None, "ping": o.server_rtt, "estimate": estimate, "measured": measured}

    @staticmethod
    def _opponent(m: Match, o: MatchPlayer) -> dict[str, Any]:
        rating = o.elo if m.ranked else None
        return {"name": o.name, "elo": rating, "title": o.title if rating is not None else None,
                "region": o.region, "character": o.character}

    def _title_of(self, account_id: int | None, game: str, mode: str) -> str | None:
        """The ranked title a player's rating in a game and mode holds, ranked or not: the launchers show its badge by
        their name and the games beside the timer. Someone new to it holds the starting one. Online Practice keeps no
        record: its players show their Kombat rank (P.TITLE_MODE)."""
        if self.db is None or account_id is None:
            return None
        record = self.db.rating(account_id, game, P.TITLE_MODE.get(mode, mode))
        return elo.title(record["elo"], record["wins"], game=game)

    # --- match flow -------------------------------------------------------------------------------

    def _my_match(self, s: Session, msg: dict[str, Any]) -> tuple[Match, MatchPlayer]:
        m = s.match
        if m is None or msg.get("match") != m.id:
            raise P.ProtocolError("no_such_match", "No such match.")
        p = m.player_for(s.account_id)
        if p is None:
            raise P.ProtocolError("no_such_match", "No such match.")
        return m, p

    def on_match_accept(self, s: Session, msg: dict[str, Any]) -> None:
        m, p = self._my_match(s, msg)
        if m.state != "found":
            return
        p.accepted = True
        if all(pl.accepted for pl in m.players):
            now = time.time()
            m.state = "accepted"
            m.deadline = now + self.cfg.udp_timeout
            self._maybe_send_peers(m, now)

    def on_match_decline(self, s: Session, msg: dict[str, Any]) -> None:
        m, p = self._my_match(s, msg)
        if m.state in PENDING_STATES:
            self._cancel_match(m, "declined", blame={p.side})

    def _fresh_udp(self, m: Match, p: MatchPlayer) -> bool:
        sess = p.session
        if sess is None:
            return False
        return p.tunnel or (sess.udp_public is not None and sess.udp_seen >= m.created)

    def on_udp_hello(self, s: Session, addr: tuple[str, int], msg: dict[str, Any]) -> None:
        now = time.time()
        s.udp_public = addr
        s.udp_lan = P.format_endpoint(P.parse_endpoint(msg.get("lan")))
        s.udp_seen = now
        rtt = msg.get("rtt")  # the launcher's last round trip to this port: a search's estimate of a relayed match
        if s.queue is not None and isinstance(rtt, int) and not isinstance(rtt, bool) and 0 <= rtt <= 5000:
            s.queue.server_rtt = rtt
        m = s.match
        if m is not None and m.state == "accepted":
            self._maybe_send_peers(m, now)

    def on_udp_tunnel(self, s: Session, msg: dict[str, Any]) -> None:
        """A launcher whose UDP hellos got no answer (a firewall's, a VPN's or a network's doing): its match's packets
        come and go on this connection instead (`tunnel`), through the relay. Only before match_peer: the way a
        match goes is settled there."""
        m, p = self._my_match(s, msg)
        if m.state not in ("found", "accepted") or p.tunnel:
            return
        p.tunnel = True
        log.info("match %s: no UDP from %s, tunnelled on its connection", m.id, p.name)
        if m.state == "accepted":
            self._maybe_send_peers(m, time.time())

    def on_tunnel(self, s: Session, msg: dict[str, Any]) -> None:
        """One packet of a tunnelled player's, on to the other player as the relay passes a datagram on. Dropped
        without a word once its match's route is gone (the last packets of a match's end still come)."""
        route = self.tunnel_routes.get(s.account_id) if s.account_id is not None else None
        data = msg.get("data")
        if route is None or not isinstance(data, str) or len(data) > 2 * P.MAX_RELAY_DATAGRAM:
            return
        try:
            packet = base64.b64decode(data, validate=True)
        except ValueError:
            return
        self.relay_packet(route, packet, self._udp)

    def _maybe_send_peers(self, m: Match, now: float) -> None:
        if m.state != "accepted" or not all(self._fresh_udp(m, p) for p in m.players):
            return
        m.state = "punching"
        m.key = secrets.token_hex(16)
        m.deadline = now + self.cfg.ping_report_timeout
        a, b = m.players
        assert a.session is not None and b.session is not None
        if self.cfg.relay_only or any(p.relay or p.tunnel for p in m.players):
            # a player who hides their address: neither learns the other's; a tunnelled one has none to punch
            self._start_relay(m, now)
            return
        self._send_direct_peers(m)
        log.info("match %s punching: %s %s / %s %s", m.id, a.name, P.format_endpoint(a.session.udp_public),
                 b.name, P.format_endpoint(b.session.udp_public))

    def _send_direct_peers(self, m: Match, extra: Callable[[MatchPlayer], dict[str, Any]] | None = None) -> None:
        """match_peer to both players: the other's endpoint to punch and ping straight (plus `extra(player)`)."""
        a, b = m.players
        assert a.session is not None and b.session is not None
        assert a.session.udp_public is not None and b.session.udp_public is not None
        same_nat = a.session.udp_public[0] == b.session.udp_public[0]
        for p in m.players:
            o = m.other(p)
            assert p.session is not None and o.session is not None
            p.session.send({
                "type": "match_peer", "match": m.id, "side": p.side, "key": m.key,
                "punch_timeout": self.cfg.punch_timeout, "same_nat": same_nat,
                # the home network's address only to a player behind the same router: nobody else can use it
                "peer": {"public": P.format_endpoint(o.session.udp_public),
                         "lan": o.session.udp_lan if same_nat else ""},
                "opponent": self._opponent(m, o),
                **(extra(p) if extra else {}),
            })

    def on_ping_report(self, s: Session, msg: dict[str, Any]) -> None:
        m, p = self._my_match(s, msg)
        if m.state != "punching":
            return
        ok = P.get_bool(msg, "ok")
        rtt = P.get_int(msg, "rtt_ms", lo=0, hi=60_000, default=0)
        remote = P.format_endpoint(P.parse_endpoint(msg.get("remote")))
        via = msg.get("via") if msg.get("via") in ("lan", "public", "relay", "tunnel") else ""
        p.ping = {"ok": ok and bool(remote), "rtt_ms": rtt, "remote": remote, "via": via}
        if all(pl.ping is not None for pl in m.players):
            self._decide(m, time.time())

    def _decide(self, m: Match, now: float) -> None:
        a, b = m.players
        assert a.ping is not None and b.ping is not None
        ok = a.ping["ok"] and b.ping["ok"]
        if m.direct_tried and m.relay is None:
            # the direct try after a relay too slow: played if it got through and is faster enough, else back
            rtt = max(a.ping["rtt_ms"], b.ping["rtt_ms"])
            assert m.relay_rtt is not None
            if not ok or rtt + self.cfg.direct_gain_ms > m.relay_rtt:
                log.info("match %s: %s directly, back through the relay (%d ms)", m.id,
                         f"{rtt} ms" if ok else "no way", m.relay_rtt)
                self._start_relay(m, now)
                return
        elif ok and m.relay is not None and self._tries_direct(m, max(a.ping["rtt_ms"], b.ping["rtt_ms"])):
            self._try_direct(m, max(a.ping["rtt_ms"], b.ping["rtt_ms"]), now)
            return
        if not ok:
            if self.cfg.relay and m.relay is None and all(self._fresh_udp(m, p) for p in m.players):
                self._start_relay(m, now)
                return
            self.ping_cache.put_unreachable(a.account_id, b.account_id, now)
            self._cancel_match(m, "punch_failed")
            return
        rtt = max(a.ping["rtt_ms"], b.ping["rtt_ms"])
        self.ping_cache.put(a.account_id, b.account_id, rtt, now)
        limits = [p.max_ping for p in m.players if p.max_ping > 0]
        if limits and rtt > min(limits):
            self._cancel_match(m, "ping_too_high")
            return
        self._go(m, rtt, now)

    def _tries_direct(self, m: Match, rtt: int) -> bool:
        """A match relayed only because a player hides their address, too slow that way (direct_above_ms): worth a
        direct try, unless a player hides theirs always, or one has no UDP of their own (tunnelled)."""
        return (0 < self.cfg.direct_above_ms < rtt and not m.direct_tried and not self.cfg.relay_only
                and any(p.relay for p in m.players) and not any(p.relay_always or p.tunnel for p in m.players)
                and all(p.session is not None and p.session.udp_public is not None for p in m.players))

    def _try_direct(self, m: Match, rtt: int, now: float) -> None:
        """The ping through the relay is too high for a match relayed because a player hides their address: the two
        try each other straight (each learns the other's address, as in any direct match) and play that way if it is
        faster enough (_decide); else back through the relay, whose routes linger meanwhile."""
        m.relay_rtt = rtt
        m.direct_tried = True
        self._end_relay(m)
        m.relay = None
        m.state = "punching"
        m.deadline = now + self.cfg.ping_report_timeout
        for p in m.players:
            p.ping = None
        self._send_direct_peers(m, lambda p: {"direct_why": "relay_ping", "relay_rtt": rtt, "relay_mine": p.relay})
        a, b = m.players
        assert a.session is not None and b.session is not None
        assert a.session.udp_public is not None and b.session.udp_public is not None
        log.info("match %s: %d ms through the relay, over %d: trying directly: %s %s / %s %s", m.id, rtt,
                 self.cfg.direct_above_ms, a.name, P.format_endpoint(a.session.udp_public), b.name,
                 P.format_endpoint(b.session.udp_public))

    @staticmethod
    def _relay_end(p: MatchPlayer) -> tuple[str, int] | int:
        """Where the relay reaches a player: the endpoint their hellos came from, or (tunnelled) their account, whose
        connection carries their packets."""
        if p.tunnel:
            return p.account_id
        assert p.session is not None and p.session.udp_public is not None
        return p.session.udp_public

    @staticmethod
    def _relay_text(end: tuple[str, int] | int) -> str:
        return "tunnel" if isinstance(end, int) else P.format_endpoint(end)

    def _start_relay(self, m: Match, now: float) -> None:
        """The two cannot reach each other (or relay_only, or one hides their address, or one is tunnelled): this
        server carries their packets from now on, between the endpoints their hellos came from (a tunnelled
        player's connection instead). Their launchers punch and ping through it as they would each other, and the
        games send to it."""
        a, b = m.players
        assert a.session is not None and b.session is not None
        ea, eb = self._relay_end(a), self._relay_end(b)
        m.relay = (ea, eb)
        m.state = "punching"
        m.deadline = now + self.cfg.ping_report_timeout
        for p in m.players:
            p.ping = None
        for src, dst in ((ea, eb), (eb, ea)):
            route = RelayRoute(dst, m.id, tokens=self.cfg.relay_burst, last=time.monotonic())
            if isinstance(src, int):
                self.tunnel_routes[src] = route
            else:
                self.relay_routes[src] = route
        # why, for the players' launchers to say (a hidden address costs ping: two players far from this server meet
        # through it): "hidden" (a player hides their address; you: this one), "tunnel", "unreachable" (the punch
        # failed), "relay_only" (this server's choice)
        why = ("relay_only" if self.cfg.relay_only else "hidden" if any(p.relay for p in m.players)
               else "tunnel" if any(p.tunnel for p in m.players) else "unreachable")
        for p in m.players:
            o = m.other(p)
            assert p.session is not None
            p.session.send({
                "type": "match_peer", "match": m.id, "side": p.side, "key": m.key,
                "punch_timeout": self.cfg.punch_timeout, "same_nat": False, "relay": True, "tunnel": p.tunnel,
                "peer": {"public": "", "lan": ""}, "opponent": self._opponent(m, o),
                "relay_why": why, "relay_mine": why == "hidden" and p.relay,
                "back": m.direct_tried,  # a direct try after a slow relay did not get through or was no faster
            })
        log.info("match %s relayed through this server (%s%s): %s %s / %s %s", m.id, why,
                 "".join(f", {p.name} hides" for p in m.players if p.relay), a.name, self._relay_text(ea),
                 b.name, self._relay_text(eb))

    def relay_packet(self, route: RelayRoute, data: bytes, transport: asyncio.DatagramTransport | None) -> None:
        """Passes one packet on, byte for byte: never more than came in (to a tunnelled player it goes on their own
        connection, in a `tunnel` message), only between a match's two players, and no faster than relay_rate."""
        if len(data) > P.MAX_RELAY_DATAGRAM:
            route.dropped += 1
            return
        now = time.monotonic()
        route.tokens = min(self.cfg.relay_burst, route.tokens + (now - route.last) * self.cfg.relay_rate)
        route.last = now
        if route.tokens < 1.0:
            route.dropped += 1
            return
        route.tokens -= 1.0
        route.packets += 1
        if isinstance(route.partner, int):
            sess = self.by_account.get(route.partner)
            if sess is not None:
                sess.send({"type": "tunnel", "data": base64.b64encode(data).decode("ascii")})
        elif transport is not None and self.cfg.relay_test_delay_ms:
            asyncio.get_running_loop().call_later(self.cfg.relay_test_delay_ms / 1000, transport.sendto, data,
                                                  route.partner)
        elif transport is not None:
            transport.sendto(data, route.partner)

    def _end_relay(self, m: Match) -> None:
        if m.relay is None:
            return
        expires = time.time() + self.cfg.relay_linger
        counts = []
        for end in m.relay:
            route = self.tunnel_routes.get(end) if isinstance(end, int) else self.relay_routes.get(end)
            if route is not None and route.match == m.id:
                route.expires = expires
                counts.append(f"{self._relay_text(end)} sent {route.packets} ({route.dropped} dropped)")
        log.info("match %s relay: %s", m.id, ", ".join(counts))

    def _go(self, m: Match, rtt: int, now: float) -> None:
        assert self.db is not None
        m.state = "playing"
        m.started = now
        m.rtt_ms = rtt
        m.seed = self.rng.getrandbits(32)
        m.deadline = now + self.cfg.max_match_seconds
        delay = max(p.delay for p in m.players)
        if m.ranked:
            delay = max(1, delay)
        p1, p2 = m.players
        titles = [self._title_of(p.account_id, m.game, m.mode) for p in (p1, p2)]
        # spectators can come to it (a private match has none)
        feed = m.tournament is not None or (m.lobby is not None and not m.lobby.duel)
        for p in m.players:
            assert p.session is not None and p.ping is not None
            p.session.send({
                "type": "match_go", "match": m.id, "game": m.game, "mode": m.mode, "ranked": m.ranked,
                "side": p.side, "remote": p.ping["remote"], "rtt_ms": rtt, "delay": delay, "seed": m.seed,
                "rounds": m.rounds, "p1": p1.character or "-", "p2": p2.character or "-",
                "p1_name": p1.name, "p2_name": p2.name, "p1_title": titles[0], "p2_title": titles[1],
                # a tournament's match runs as a lobby's does in the launchers: its room's id here
                "lobby": m.lobby.id if m.lobby else m.tournament.id if m.tournament is not None else None,
                "death_traps": m.death_traps, "feed": feed,
            })
        if feed:
            self._start_feed(m)
        self.db.update_match(m.id, status="playing", started=now, seed=m.seed, rtt_ms=rtt)
        tunnelled = " and ".join(p.name for p in m.players if p.tunnel)
        log.info("match %s go: %s vs %s, rtt %d ms, delay %d%s%s", m.id, p1.name, p2.name, rtt, delay,
                 ", through the relay" if m.relay is not None else "",
                 f" ({tunnelled} tunnelled)" if tunnelled else "")
        self._mark_online()

    def _cancel_match(self, m: Match, reason: str, blame: set[int] | frozenset[int] = frozenset()) -> None:
        if m.state in ("cancelled", "done"):
            return
        assert self.db is not None
        m.state = "cancelled"
        self.matches.pop(m.id, None)
        self._end_relay(m)
        now = time.time()
        for p in m.players:
            sess = p.session
            if sess is None:
                continue
            if sess.match is m:
                sess.match = None
            if sess.closed or sess.account_id != p.account_id:
                continue
            requeued = False
            mk3d = sess.product == P.DEFAULT_PRODUCT
            if (m.from_queue and self._requeues(reason, p.side in blame, mk3d) and p.entry is not None
                    and sess.lobby is None):
                self.queue[p.account_id] = p.entry  # original join time is kept
                sess.queue = p.entry
                requeued = True
            sess.send({"type": "match_cancelled", "match": m.id, "reason": reason, "requeued": requeued})
            if m.from_queue and not self._requeues(reason, p.side in blame, mk3d):
                sess.send({"type": "queue_left", "reason": "removed"})
        if m.from_queue and reason in REQUEUE_ALL_REASONS:
            self._keep_apart(m, now)
        self.db.update_match(m.id, status="cancelled", cancel_reason=reason, ended=now)
        log.info("match %s cancelled: %s", m.id, reason)
        if m.lobby is not None:
            self._lobby_match_over(m.lobby, m)
            if m.series is not None:  # a private match's: offered again
                self._series_match_cancelled(m, blame, now)
        elif m.tournament is not None:
            self._tour_match_cancelled(m, reason, blame)
        elif m.series is not None:
            self._series_match_cancelled(m, blame, now)
        self._mark_online()

    def on_match_state(self, s: Session, msg: dict[str, Any]) -> None:
        m = s.match
        if m is None or msg.get("match") != m.id:
            return
        state = msg.get("state")
        if isinstance(state, str) and len(state) <= 32:
            m.game_state = state
            p = m.player_for(s.account_id)
            if p is not None:
                p.game_state = state

    # --- results ----------------------------------------------------------------------------------

    def on_result(self, s: Session, msg: dict[str, Any]) -> None:
        assert self.db is not None
        match_id = P.get_str(msg, "match", max_len=64)
        m = self.matches.get(match_id)
        if m is None or m.player_for(s.account_id) is None:
            row = self.db.match_row(match_id)
            if row is not None and s.account_id in (row["p1"], row["p2"]) and row["status"] not in PENDING_STATES:
                self._reply(s, msg, {"type": "result_ack", "match": match_id})  # late duplicate
                return
            raise P.ProtocolError("no_such_match", "No such match.")
        if m.state != "playing":
            raise P.ProtocolError("bad_request", "That match has not started.")
        p = m.player_for(s.account_id)
        assert p is not None
        outcome = msg.get("outcome")
        if outcome is not None:
            if outcome not in RESULT_OUTCOMES or (outcome == "sparring" and m.mode not in P.LOBBY_ONLY_MODES):
                raise P.ProtocolError("bad_request", "outcome must be desync, disconnected, error, left or draw.")
            frame = msg.get("frame")
            report: dict[str, Any] = {"outcome": outcome,
                                      "frame": frame if isinstance(frame, int) and not isinstance(frame, bool) else None}
            if outcome == "draw":
                # nobody won the match: its deciding round was drawn too, both games played it to its end (the
                # rounds each won, as a result's; the fighters for a rematch with the same two)
                report = {"outcome": outcome,
                          "p1_rounds": P.get_int(msg, "p1_rounds", lo=0, hi=99),
                          "p2_rounds": P.get_int(msg, "p2_rounds", lo=0, hi=99)}
                with suppress(P.ProtocolError):  # optional, never a reason to refuse a result
                    fighters = (P.get_character(msg, "p1_char"), P.get_character(msg, "p2_char"))
                    if all(fighters):
                        report["fighters"] = fighters
            if outcome == "left":
                # how the reporter's game ended (its launcher reads it from the game's log): a game that left by itself
                # (asked to leave, crashed) apart from one its player closed; optional, never a reason to refuse
                why, code = msg.get("exit"), msg.get("exit_code")
                if isinstance(why, str) and len(why) <= 40 and CRASH_TEXT.fullmatch(why):
                    report["exit"] = why
                if isinstance(code, int) and not isinstance(code, bool) and -2**31 <= code < 2**32:
                    report["exit_code"] = code
                # one that ended before its match started also sends its log's last lines (launcher 0.1.22): why it
                # did goes into this log; dropped, never refused, when they are not plain text lines
                lines = msg.get("lines")
                if (isinstance(lines, list) and 0 < len(lines) <= LEFT_LINES and
                        all(isinstance(line, str) and len(line) <= 200 and CRASH_TEXT.fullmatch(line) for line in lines)):
                    log.info("LEFT_REPORT %s (launcher %s) match %s: its game ended before the match started, %d lines",
                             s.name, s.client_version or "?", m.id, len(lines))
                    for line in lines:
                        log.info("LEFT_REPORT %s | %s", s.name, line)
        else:
            report = {
                "winner": P.get_int(msg, "winner", lo=1, hi=2),
                "p1_rounds": P.get_int(msg, "p1_rounds", lo=0, hi=99),
                "p2_rounds": P.get_int(msg, "p2_rounds", lo=0, hi=99),
            }
            with suppress(P.ProtocolError):  # optional, never a reason to refuse a result
                fighters = (P.get_character(msg, "p1_char"), P.get_character(msg, "p2_char"))
                if all(fighters):  # what a casual rematch with the same fighters starts with
                    report["fighters"] = fighters
        now = time.time()
        p.result = report
        self.db.add_report(m.id, p.account_id, p.side, report, now)
        if s.match is m:
            s.match = None  # free to queue again while the other report is outstanding
        self._reply(s, msg, {"type": "result_ack", "match": m.id})
        if all(pl.result is not None for pl in m.players) or report.get("outcome") == "left" or self._abandoned(m):
            self._finalize(m, now)  # a player who closed their game ended the match for both, at once
        elif report.get("outcome") in BROKEN_OUTCOMES:
            m.deadline = min(m.deadline, now + self.cfg.abandon_wait)
        else:
            m.deadline = min(m.deadline, now + self.cfg.result_timeout)

    def _abandoned(self, m: Match) -> bool:
        """One game lost the other while that player is gone from the server too: no report will come from them."""
        lost = any(p.result is not None and p.result.get("outcome") in BROKEN_OUTCOMES for p in m.players)
        missing = [p for p in m.players if p.result is None]
        return lost and len(missing) == 1 and self.by_account.get(missing[0].account_id) is None

    def _fault(self, m: Match) -> MatchPlayer | None:
        """Who ended a match that has no result: the one player whose game closed while it ran (left), or the one who
        sent no report and is gone from the server while the other's game lost them. None when it was no one's doing
        (the games parted or lost each other on the way, both left at once)."""
        left = [p for p in m.players if p.result is not None and p.result.get("outcome") == "left"]
        if len(left) == 1:
            return left[0]
        if not left and self._abandoned(m):
            return next(p for p in m.players if p.result is None)
        return None

    def _finalize(self, m: Match, now: float) -> None:
        assert self.db is not None
        m.state = "done"
        self.matches.pop(m.id, None)
        self._end_relay(m)
        p1, p2 = m.players
        r1, r2 = p1.result, p2.result
        winner = p1_rounds = p2_rounds = None
        fields: dict[str, Any] = {"ended": now}
        fault = None
        if r1 is None or r2 is None:
            status = "unconfirmed"
        elif r1.get("outcome") == "sparring" and r2.get("outcome") == "sparring":
            status = "practice"  # an Online Practice match a player ended by going back to the select screen
        elif r1.get("outcome") == "draw" or r2.get("outcome") == "draw":
            # nobody won it (its deciding round drawn): both games say so with the same rounds, or it is disputed;
            # against a lost connection or a desync it did not count
            other = r2 if r1.get("outcome") == "draw" else r1
            if other.get("outcome") not in (None, "draw"):
                status = "no_contest"
            elif ((r1.get("outcome"), r1["p1_rounds"], r1["p2_rounds"]) ==
                  (r2.get("outcome"), r2["p1_rounds"], r2["p2_rounds"])):
                status = "draw"
                p1_rounds, p2_rounds = r1["p1_rounds"], r1["p2_rounds"]
            else:
                status = "disputed"
        elif "outcome" in r1 or "outcome" in r2:
            status = "no_contest"
        elif (r1["winner"], r1["p1_rounds"], r1["p2_rounds"]) == (r2["winner"], r2["p1_rounds"], r2["p2_rounds"]):
            status = "agreed"
            winner, p1_rounds, p2_rounds = r1["winner"], r1["p1_rounds"], r1["p2_rounds"]
        else:
            status = "disputed"
        if status in ("unconfirmed", "no_contest"):
            fault = self._fault(m)
            if fault is not None:
                status = "abandoned"  # one player ended it: their series is over, a ranked set lost
        # the two games are no longer together (one closed, they lost each other): no next match in a series
        broken = status == "abandoned" or any(r is None or r.get("outcome") in BROKEN_OUTCOMES for r in (r1, r2))
        if status == "agreed":
            w, lose = (p1, p2) if winner == 1 else (p2, p1)
            # a ranked match counts in its set: the ranked record (sets won and lost) and Elo move when the set ends
            # (_end_series); a casual record counts matches
            if not m.ranked:
                self.db.record_casual(w.account_id, lose.account_id, m.game, m.mode, now)
            fields.update(winner=winner, p1_rounds=p1_rounds, p2_rounds=p2_rounds)
            log.info("RESULT match=%s %s beat %s %s-%s (%s)", m.id, w.name, lose.name, p1_rounds, p2_rounds,
                     "ranked" if m.ranked else "casual")
        elif status == "draw":
            # a match nobody won counts for nobody: no record, no Elo, no set; the two go on to their rematch or
            # character select as after any match (series, lobby, tournament below)
            fields.update(p1_rounds=p1_rounds, p2_rounds=p2_rounds)
            log.info("DRAW match=%s %s and %s %s-%s (%s): nobody won it", m.id, p1.name, p2.name, p1_rounds, p2_rounds,
                     "ranked" if m.ranked else "casual")
        elif status == "disputed":
            log.warning("DISPUTE match=%s %s reported %s, %s reported %s; no rating change",
                        m.id, p1.name, r1, p2.name, r2)
        elif status == "practice":
            log.info("PRACTICE match=%s %s and %s", m.id, p1.name, p2.name)
        elif fault is not None:
            log.info("ABANDONED match=%s by %s (%s=%s %s=%s)", m.id, fault.name, p1.name, r1, p2.name, r2)
        else:
            log.info("%s match=%s %s=%s %s=%s; no rating change", status.upper(), m.id, p1.name, r1, p2.name, r2)
        fields["status"] = status
        self.db.update_match(m.id, **fields)
        out: dict[str, Any] = {"type": "match_result", "match": m.id, "status": status, "winner": winner,
                               "p1_rounds": p1_rounds, "p2_rounds": p2_rounds, "ranked": m.ranked,
                               "left": fault.name if fault else None, "left_side": fault.side if fault else None}
        hold = self._holds_select(m, status, winner)
        for p in m.players:
            sess = self.by_account.get(p.account_id)
            if sess is not None:
                if sess.match is m:
                    sess.match = None
                # `hold`: this player's game waits on its character select screen for their next match, not at its
                # main menu (spectators get the result without it)
                sess.send({**out, "hold": p.account_id in hold})
        self._end_feed(m, out, now)
        fighters = None
        if status in ("agreed", "draw") and r1.get("fighters") == r2.get("fighters"):
            fighters = r1.get("fighters")
        if m.lobby is not None and m.lobby.duel:
            # a private match: the room's next matches are a casual series', with its score and after-match menu
            self._duel_match_over(m, status, winner, now, fighters, fault=fault, broken=broken)
        elif m.lobby is not None:
            # King of the Hill: the winner stays on, the loser goes to the back of the line; one whose game closed
            # during it (or who vanished) lost it, and nobody rates a match won that way
            if status == "agreed":
                w, lose = (p1, p2) if winner == 1 else (p2, p1)
                self._lobby_match_over(m.lobby, m, w, lose, rate=True)
            elif fault is not None:
                self._lobby_match_over(m.lobby, m, m.other(fault), fault)
            else:
                self._lobby_match_over(m.lobby, m)
        elif m.tournament is not None:
            self._tour_match_over(m, status, winner, fault)
        elif m.from_queue or m.series is not None:
            self._series_after_match(m, status, winner, now, fighters, fault=fault, broken=broken)
        self._mark_online()

    # --- after a match: character select again, and who chooses how ----------------------------------

    def _holds_select(self, m: Match, status: str, winner: int | None) -> set[int]:
        """The players (account ids) whose game stays on its character select screen once a match's end has played,
        for a next match that starts from there: an agreed Kombat match's two players, when they are likely to play
        again at once. A queue match or a series' match: both (a series that ends there sends them to the menu after
        all, as leaving does). A lobby's: both, but in King of the Hill with someone waiting in line the loser, who
        watches the next match. A draw (nobody won it): both, in King of the Hill too, where nobody leaves the hill."""
        draw = status == "draw"
        if not (draw or (status == "agreed" and winner in (1, 2))) or m.mode not in P.HOLD_SELECT_MODES:
            return set()
        if m.lobby is not None:
            if m.lobby.koth and m.lobby.line and not draw:
                return {m.players[winner - 1].account_id}
            return {p.account_id for p in m.players}
        if m.from_queue or m.series is not None:
            return {p.account_id for p in m.players}
        return set()

    @staticmethod
    def _requeues(reason: str, blamed: bool, mk3d: bool = True) -> bool:
        """THE RULE of who goes back in the search when a found queue match falls through: whoever was not at fault,
        and, when it was declined or not accepted in time, the one who declined or did not accept too (the owner's
        "keep searching until you tell it to stop": only the launcher's cancel, queue_leave, ends a search). A player
        whose connection failed it (no UDP, no ping) is taken out. Only MK3D Online's launchers (2.0.0 on) search on
        after their own decline; another app's launcher (MK Arcade Online) shows its player out of the search then, so
        its decliner is taken out as before."""
        return not blamed or (mk3d and reason in REQUEUE_ALL_REASONS)

    def _keep_apart(self, m: Match, now: float) -> None:
        """A match one of them declined (or let run out) is not offered to the same two again at once: they are kept
        apart for `apart_after_decline` seconds while both search on."""
        a, b = (p.account_id for p in m.players)
        self.apart[pair_key(a, b)] = now + self.cfg.apart_after_decline

    def _may_choose(self, series: Series, p: SeriesPlayer) -> bool:
        """THE RULE of who has a say on the after-match menu between two matches of a series: in a ranked set the last
        match's LOSER alone (REMATCH or CHARACTER SELECT; the winner's menu shows both greyed out while the loser
        chooses, and the winner's game only says it is there, as a REMATCH); in Kasual both. After a match nobody lost
        (it did not count) both. MAIN MENU (leaving) is always everyone's."""
        if series.ranked and series.last_loser is not None:
            return p is series.last_loser
        return True

    def _may_select(self, series: Series, p: SeriesPlayer) -> bool:
        """THE RULE of who may ask for CHARACTER SELECT between two matches of a series, and the one place it is
        written: in Kasual EITHER player, the winner too (the owner, 2026-12-01: "make sure the character select
        button is available for the player who wins, and if they pick character select it just goes to character
        select; this doesn't happen for ranked"); in a ranked set the last match's LOSER only (the after-match menu
        shows it greyed out to the winner, who has no say there at all: _may_choose). After a match nobody lost (it
        did not count) either may. Never where the players always pick in the game anyway. (`select_choice` in the
        server's settings, "loser" or "both", only counted for Kasual and is no longer read.)"""
        if series.mode in P.PICK_IN_GAME_MODES or not self._may_choose(series, p):
            return False
        if not series.ranked or series.last_loser is None:
            return True
        return p is series.last_loser

    def _select_picks(self, series: Series) -> tuple[str, str]:
        """THE RULE of who picks on the select screen when a series' next match goes there (the other half of
        _may_select): in a ranked set the last match's winner keeps the fighter they won with and only the loser
        picks; in Kasual both pick."""
        if series.ranked and series.winner_keeps is not None:
            keeper, fighter = series.winner_keeps
            return (fighter, "") if keeper.side == 1 else ("", fighter)
        return "", ""

    # --- series: casual rematches, ranked sets ---------------------------------------------------

    def _series_msg(self, series: Series, p: SeriesPlayer, now: float) -> dict[str, Any]:
        o = series.other(p)
        keeper = series.winner_keeps[0] if series.winner_keeps and series.mode in P.SELECT_SCREEN_MODES else None
        return {
            "type": "series", "series": series.id, "game": series.game, "mode": series.mode, "ranked": series.ranked,
            "state": series.state, "need": series.need, "played": series.played, "opponent": o.name,
            "you": p.wins, "them": o.wins, "you_ready": p.ready, "them_ready": o.ready,
            "you_choice": p.choice, "them_choice": o.choice, "same_fighters": series.last_picks is not None,
            "seconds_left": max(0, round(series.deadline - now)) if series.state == "between" else None,
            # a set's next match: the one who keeps their fighter (the last match's winner), None when both pick
            "keeps": keeper.name if keeper else None,
            # this player may ask for character select (_may_select: the last match's loser); the after-match
            # menu shows it greyed out otherwise
            "can_select": series.state == "between" and self._may_select(series, p),
            # this player has a say at all (_may_choose: in a ranked set the last match's loser alone); without it the
            # menu greys REMATCH and CHARACTER SELECT and its game only says it is there
            "can_choose": series.state == "between" and self._may_choose(series, p),
            # the other player has a say (false: a ranked winner, whose ready is only "there": the menu says they wait)
            "them_can_choose": series.state == "between" and self._may_choose(series, o),
            "opponent_elo": o.elo, "opponent_title": o.title if o.elo is not None else None,
            "lobby": series.lobby.id if series.lobby is not None else None,  # a private match's room
        }

    def _send_series(self, series: Series, extra: dict[str, Any] | None = None) -> None:
        now = time.time()
        for p in series.players:
            sess = self.by_account.get(p.account_id)
            if sess is not None:
                sess.send({**self._series_msg(series, p, now), **(extra or {})})

    def _new_series(self, m: Match, now: float) -> Series:
        for p in m.players:
            old = self.series_of.get(p.account_id)
            if old is not None:
                self._end_series(old, "void", now=now)
        series = Series(
            id=secrets.token_hex(6), game=m.game, mode=m.mode, ranked=m.ranked,
            need=self.cfg.set_wins if m.ranked else 0, created=now, death_traps=m.death_traps,
            players=[SeriesPlayer(account_id=p.account_id, name=p.name, side=p.side, character=p.character,
                                  delay=p.delay, max_ping=p.max_ping, region=p.region, elo=p.elo, title=p.title,
                                  relay=p.relay, relay_always=p.relay_always)
                     for p in m.players],
            lobby=m.lobby,
        )
        self.series[series.id] = series
        if series.lobby is not None:
            series.lobby.series = series
        for p in series.players:
            self.series_of[p.account_id] = series
        log.info("%s %s: %s vs %s (%s/%s)", "set" if series.ranked else "series", series.id, series.players[0].name,
                 series.players[1].name, series.game, series.mode)
        return series

    def _series_after_match(self, m: Match, status: str, winner: int | None, now: float,
                            fighters: tuple[str, str] | None = None, *, fault: MatchPlayer | None = None,
                            broken: bool = False) -> None:
        first = m.series is None  # the set or series starts with this match
        series = m.series if m.series is not None else self._new_series(m, now)
        if series.state == "over":  # a player left it while the other's report was outstanding
            return
        series.match = None
        series.played += 1
        # Puzzle Kombat: no "same fighters" to repeat, both pick again on the select screen (1.0.15)
        series.last_picks = None if series.mode in P.PICK_IN_GAME_MODES else fighters
        if fault is not None and series.ranked:
            sp = series.player_for(fault.account_id)
            if sp is not None and fault.game_state != "in_match" and not any(p.wins for p in series.players):
                # a match their own game never took the start of (it failed to come up, stood black while loading or
                # closed then) before anything of the set counted (its first match, or one after matches that did not
                # count, as a desync): that changes nothing, as declining the match would. Once a match counted,
                # leaving loses the set, whatever state the game was in.
                log.info("set %s: %s's game never started %s: void", series.id, fault.name,
                         "its first match" if first else f"match {series.played} with nothing counted yet")
                self._end_series(series, "void", now=now)
                return
            # a player whose game closed mid-match (or who vanished) left the set: whatever the score, that loses it,
            # so quitting a match never saves a player from its loss
            if sp is not None:
                self._end_series(series, "forfeit", left=sp, now=now)
                return
        if broken and series.ranked:  # the two games lost each other: no next match, nothing counts
            self._end_series(series, "void", now=now)
            return
        # Kasual rematches without end: a match a game closed during, or whose games lost each other, counts for
        # nobody and the rematch is offered again; the series ends when a player leaves it or lets the offer run out
        if status == "agreed" and winner in (1, 2):
            sp = series.player_for(m.players[winner - 1].account_id)
            if sp is not None:
                sp.wins += 1
            series.no_contests = 0
            if series.ranked:  # the winner keeps the fighter they won with; a match that did not count changes nothing
                series.winner_keeps = (sp, fighters[winner - 1]) if sp is not None and fighters else None
            series.last_loser = series.other(sp) if sp is not None else None
        elif status == "draw":
            # nobody won it: played to its end, so not one that did not count (no_contests), and nobody lost it, so
            # both have a say on the after-match menu and both pick on the select screen (no winner keeps a fighter)
            series.no_contests = 0
            series.winner_keeps = None
            series.last_loser = None
        else:
            series.no_contests += 1
            series.last_loser = None
        champion = next((p for p in series.players if series.need and p.wins >= series.need), None)
        # a player who searched again or went to a lobby while the other report was outstanding has left it
        gone = next((p for p in series.players if self._moved_on(p.account_id, series.lobby)), None)
        if champion is not None:
            self._end_series(series, "won", winner=champion, now=now)
        elif gone is not None:
            self._leave_series(series, gone, now)
        elif series.ranked and series.no_contests >= self.cfg.series_max_no_contest:
            self._end_series(series, "void", now=now)
        else:
            self._series_between(series, now)

    def _moved_on(self, account_id: int, room: Lobby | None = None) -> bool:
        """room: the private match's, which its players are in all along (out of it, they left)."""
        sess = self.by_account.get(account_id)
        return sess is not None and (sess.queue is not None or sess.lobby is not room or sess.match is not None)

    def _duel_match_over(self, m: Match, status: str, winner: int | None, now: float,
                         fighters: tuple[str, str] | None, *, fault: MatchPlayer | None, broken: bool) -> None:
        """A private match's match is done: the after-match menu for both, the score kept, as in Kasual. With a player
        out of the room by then (their game closed during it, LEAVE) there is none: whoever is left is in the room."""
        lobby = m.lobby
        assert lobby is not None
        if lobby.match is m:
            lobby.match = None
        for member in lobby.members:
            member.ready = False
        # (a game closed in the first match: its launcher leaves the room in a moment, there is no score to go on with)
        here = fault is None and all(sess is None or sess.lobby is lobby
                                     for sess in (self.by_account.get(p.account_id) for p in m.players))
        if self.lobbies.get(lobby.id) is lobby and (m.series is not None or here):
            self._series_after_match(m, status, winner, now, fighters, fault=fault, broken=broken)
        if self.lobbies.get(lobby.id) is lobby:
            self._broadcast_lobby(lobby)

    def _series_between(self, series: Series, now: float) -> None:
        series.state = "between"
        for p in series.players:
            p.ready = False
            p.choice = ""
        series.deadline = now + (self.cfg.set_next_timeout if series.ranked else self.cfg.rematch_timeout)
        self._send_series(series)

    def _series_match_cancelled(self, m: Match, blame: set[int] | frozenset[int], now: float) -> None:
        series = m.series
        if series is None or series.state == "over" or series.match is not m:
            return
        series.match = None
        series.last_loser = None  # the match never started: nobody lost it
        gone = [series.player_for(p.account_id) for p in m.players if p.side in blame]
        if series.ranked and len(gone) == 1 and gone[0] is not None:
            self._leave_series(series, gone[0], now)  # the one who did not show up for it
            return
        # Kasual: offered again (a player who is gone lets the offer run out)
        series.no_contests += 1
        if series.ranked and series.no_contests >= self.cfg.series_max_no_contest:
            self._end_series(series, "void", now=now)
        else:
            self._series_between(series, now)

    def _series_picks(self, series: Series) -> tuple[str, str]:
        """P1's and P2's characters in a series' next match ("" picks on the select screen). Both players chose on
        the after-match menu: REMATCH from both is the same two fighters again, straight into the fight (the last
        match's, with their costumes, picked for both players; the select screen when the games did not agree on
        them); CHARACTER SELECT from a player who may ask for it (_may_select) sends the match to the select screen,
        where _select_picks says who picks (Kombat) or both pick again (other modes). Puzzle Kombat: both always pick
        in the game. A ranked set in a mode without a select screen: the queued ones."""
        p1, p2 = sorted(series.players, key=lambda p: p.side)
        if series.mode in P.PICK_IN_GAME_MODES:
            return "", ""  # Puzzle Kombat: both pick on the game's select screen every match, nobody's picked for them
        select = any(p.choice == "select" for p in series.players)
        if series.mode in P.SELECT_SCREEN_MODES:
            if not select and series.last_picks is not None:
                return series.last_picks
            return self._select_picks(series)
        if series.ranked:
            return p1.character, p2.character
        if not select:
            return series.last_picks or (p1.character, p2.character)
        return "", ""

    def _next_series_match(self, series: Series, now: float) -> None:
        sessions = [self.by_account.get(p.account_id) for p in series.players]
        if any(sess is None or sess.match is not None for sess in sessions):
            return  # one of them is not here: the deadline decides
        picks = self._series_picks(series)
        players = sorted(
            (MatchPlayer(side=p.side, account_id=p.account_id, name=p.name, session=sess,
                         character=picks[p.side - 1], delay=p.delay, max_ping=p.max_ping, region=p.region,
                         elo=p.elo if series.ranked else None, title=p.title if series.ranked else None,
                         accepted=True, relay=p.relay,
                         relay_always=p.relay_always)
             for p, sess in zip(series.players, sessions)),
            key=lambda mp: mp.side,
        )
        m = Match(id=secrets.token_hex(6), game=series.game, mode=series.mode, ranked=series.ranked, players=players,
                  created=now, from_queue=False, series=series, lobby=series.lobby,
                  rounds=series.lobby.rounds if series.lobby is not None else self.cfg.default_rounds, state="accepted",
                  deadline=now + self.cfg.udp_timeout, death_traps=series.death_traps)
        series.state = "playing"
        series.match = m
        if series.lobby is not None:
            series.lobby.match = m
        self._register_match(m)
        for p in players:
            assert p.session is not None
            p.session.send({
                "type": "match_found", "match": m.id, "game": m.game, "mode": m.mode, "ranked": m.ranked,
                "side": p.side, "accept_timeout": 0, "accept_required": False,
                "lobby": series.lobby.id if series.lobby is not None else None, "series": series.id,
                "death_traps": m.death_traps, "opponent": self._opponent(m, m.other(p)),
            })
        log.info("%s %s: match %s (%d played)", "set" if series.ranked else "series", series.id, m.id, series.played)
        self._send_series(series)
        if series.lobby is not None:
            self._broadcast_lobby(series.lobby)

    def _leave_series(self, series: Series, p: SeriesPlayer, now: float) -> None:
        """A player leaves: a ranked set with a match counted is lost, whatever its score (one match won and gone
        gains nothing); one where nothing counted yet (the first match desynced) ends without a rating change; a
        casual series just ends."""
        if not series.ranked:
            self._end_series(series, "left", left=p, now=now)
        elif any(pl.wins for pl in series.players):
            self._end_series(series, "forfeit", left=p, now=now)
        else:
            self._end_series(series, "void", left=p, now=now)

    def _end_series(self, series: Series, outcome: str, *, winner: SeriesPlayer | None = None,
                    left: SeriesPlayer | None = None, now: float | None = None) -> None:
        """won (a set's winner reached its wins), forfeit (ranked: `left` left the set and loses it, or closed their
        game during a match of it), left (casual: `left` left the series), timeout (casual: no rematch in time;
        ranked: neither game came back), void (a set's matches kept not counting, it was left before any of its
        matches counted, or its two games lost each other). A casual series goes on through matches that did not
        count, as long as both want another. A private match's: who left it leaves its room too, the other player (both,
        when the offer ran out) is back in it and can ready up or invite someone again."""
        if series.state == "over":
            return
        assert self.db is not None
        now = now or time.time()
        series.state = "over"
        self.series.pop(series.id, None)
        self._mark_online()
        for p in series.players:
            if self.series_of.get(p.account_id) is series:
                del self.series_of[p.account_id]
        if outcome == "forfeit" and left is not None:
            winner = series.other(left)
        extra: dict[str, Any] = {"outcome": outcome, "winner": winner.name if winner else None,
                                 "left": left.name if left else None}
        changes = None
        titles: dict[int, tuple[str, str]] = {}
        if series.ranked:
            if winner is not None:
                loser = series.other(winner)
                changes = self.db.record_ranked_set(winner.account_id, loser.account_id, series.game, series.mode, now)
                # each record's title before and after the set: by its Elo and its wins (the winner's one more)
                for p in series.players:
                    won = self.db.rating(p.account_id, series.game, series.mode)["wins"]
                    titles[p.account_id] = (elo.title(changes[p.account_id][0], won - (p is winner), game=series.game),
                                            elo.title(changes[p.account_id][1], won, game=series.game))
                extra["elo"] = {p.name: {"before": changes[p.account_id][0], "after": changes[p.account_id][1],
                                         "delta": changes[p.account_id][1] - changes[p.account_id][0],
                                         "title_before": titles[p.account_id][0],
                                         "title_after": titles[p.account_id][1]}
                                for p in series.players}
            p1, p2 = sorted(series.players, key=lambda p: p.side)
            self.db.log_set(series.id, series.game, series.mode, p1.account_id, p2.account_id, series.created, now,
                            outcome, winner.account_id if winner else None, p1.wins, p2.wins, changes)
            ratings = "".join(f", {p.name} {changes[p.account_id][0]} -> {changes[p.account_id][1]} "
                              f"{titles[p.account_id][1]}" for p in (p1, p2)) if changes else ""
            log.info("SET %s over: %s, %s %d-%d %s%s%s", series.id, outcome, p1.name, p1.wins, p2.wins, p2.name,
                     f", {winner.name} wins it" if winner else ", no rating change", ratings)
        else:
            log.info("series %s over: %s after %d matches%s", series.id, outcome, series.played,
                     f" ({left.name} left)" if left else "")
        m = series.match
        series.match = None
        lobby = series.lobby
        if lobby is not None and lobby.series is series:
            lobby.series = None
        if m is not None and m.state in PENDING_STATES:
            self._cancel_match(m, "series_over", blame={m.player_for(left.account_id).side} if left else set())
        self._send_series(series, extra)
        if lobby is None or self.lobbies.get(lobby.id) is not lobby:
            return
        if left is not None and lobby.members:
            a, b = series.players
            self._lobby_note(lobby, f"{left.name} left. The score: {a.name} {a.wins}, {b.name} {b.wins}.")
        sess = self.by_account.get(left.account_id) if left is not None else None
        if sess is not None and sess.lobby is lobby:
            self._leave_lobby(sess)  # (sends the room to the other player)
            sess.send({"type": "lobby_left", "lobby": lobby.id})
        elif lobby.members:
            self._broadcast_lobby(lobby)

    def _quit_series(self, s: Session) -> None:
        """Searching again or going to a lobby leaves the series the player is in (losing a ranked set)."""
        series = self.series_of.get(s.account_id) if s.account_id is not None else None
        p = series.player_for(s.account_id) if series is not None else None
        if series is not None and p is not None:
            self._leave_series(series, p, time.time())

    def on_series_ready(self, s: Session, msg: dict[str, Any]) -> None:
        series = self.series_of.get(s.account_id) if s.account_id is not None else None
        if series is None or msg.get("series") != series.id:
            raise P.ProtocolError("no_such_series", "That series is over.")
        p = series.player_for(s.account_id)
        assert p is not None
        now = time.time()
        if not P.get_bool(msg, "ready"):
            self._reply(s, msg, {"type": "series_left", "series": series.id})
            self._leave_series(series, p, now)
            return
        choice = msg.get("choice", "rematch")
        if choice not in ("rematch", "select"):
            raise P.ProtocolError("bad_request", "choice must be rematch or select.")
        if not self._may_choose(series, p):
            choice = "rematch"  # a ranked set's winner: there for the next match, the loser says how it goes
        elif choice == "select" and not self._may_select(series, p):
            choice = "rematch"  # not theirs to ask for (the menu shows it greyed out): they play again, that is all
        if series.state == "between":
            if s.match is not None or s.lobby is not series.lobby or s.queue is not None:
                raise P.ProtocolError("busy", "Leave the queue, lobby or match first.")
            p.ready = True
            p.choice = choice
            log.info("%s %s: %s chose %s%s", "set" if series.ranked else "series", series.id, p.name, choice,
                     "" if self._may_choose(series, p) else " (no say: the loser chooses)")
        self._reply(s, msg, {"type": "series_ack", "series": series.id})
        if series.state != "between":
            return
        if all(pl.ready for pl in series.players):
            self._next_series_match(series, now)
        else:
            self._send_series(series)

    def _tick_series(self, now: float) -> None:
        for series in list(self.series.values()):
            if series.state != "between" or now < series.deadline:
                continue
            waiting = [p for p in series.players if not p.ready]
            if series.ranked and len(waiting) == 1:
                self._leave_series(series, waiting[0], now)  # the other was there for the next match
            else:
                self._end_series(series, "timeout", now=now)

    # --- lobbies ----------------------------------------------------------------------------------

    def _new_lobby_code(self) -> str:
        while True:
            code = "".join(self.rng.choice(P.LOBBY_ALPHABET) for _ in range(P.LOBBY_CODE_LEN))
            if code not in self.lobbies:
                return code

    def _broadcast_lobby(self, lobby: Lobby, reply_to: tuple[Session, dict[str, Any]] | None = None) -> None:
        self._mark_online()  # the players per game count its members
        self._koth_update(lobby)
        self._lobby_countdown(lobby)
        state = lobby.full_state(lambda s: self._title_of(s.account_id, lobby.game, lobby.mode),
                                 lambda s: self._respect_of(s.account_id, lobby.game, lobby.mode))
        for member in lobby.members:
            out = {"type": "lobby", "lobby": state}
            if reply_to is not None and member.session is reply_to[0] and "id" in reply_to[1]:
                out["id"] = reply_to[1]["id"]
            member.session.send(out)

    def _lobby_countdown(self, lobby: Lobby) -> None:
        """Both players ready and no match: it starts by itself once a 3-2-1 countdown has run, which anything that
        clears a ready (a player un-readying, a new fighter, a role or settings change) or takes a player away calls
        off. Run before every lobby state goes out, so the state carries it. King of the Hill: not while the last
        match's spectators rate its winner."""
        players = lobby.players()
        both = (lobby.match is None and lobby.rating is None and lobby.series is None and len(players) == 2 and
                all(m.ready for m in players))
        if both and lobby.starts_at is None:
            lobby.starts_at = time.time() + self.cfg.lobby_countdown
            lobby.countdown += 1
            log.info("lobby %s: both ready, the match starts in %g s", lobby.id, self.cfg.lobby_countdown)
            try:
                asyncio.get_running_loop().call_later(self.cfg.lobby_countdown, self._lobby_countdown_due, lobby,
                                                      lobby.countdown)
            except RuntimeError:  # no loop (a unit test calling in directly): the tick starts it
                pass
        elif not both and lobby.starts_at is not None:
            lobby.starts_at = None
            if lobby.match is None:
                log.info("lobby %s: countdown called off", lobby.id)

    def _lobby_countdown_due(self, lobby: Lobby, countdown: int | None = None) -> None:
        if lobby.starts_at is None or (countdown is not None and countdown != lobby.countdown):
            return
        if self.lobbies.get(lobby.id) is not lobby:
            lobby.starts_at = None
            return
        players = lobby.players()
        if lobby.match is None and len(players) == 2 and all(m.ready for m in players):
            self._start_lobby_match(lobby, None)
        else:
            self._broadcast_lobby(lobby)

    def _lobby_match_over(self, lobby: Lobby, m: Match, winner: MatchPlayer | None = None,
                          loser: MatchPlayer | None = None, rate: bool = False) -> None:
        """A lobby match is done or called off: both players ready again for the next one. King of the Hill: with a
        `winner` (and `loser`) the line moves on, and `rate` opens the winner's rating to the match's spectators."""
        if lobby.match is not m:
            return
        lobby.match = None
        # Online Practice goes on: back to the select screen, the next match counts down by itself (a player who wants
        # out un-readies or leaves)
        keep = lobby.mode in P.LOBBY_ONLY_MODES
        for member in lobby.members:
            if not keep or member.spectator:
                member.ready = False
        if lobby.id not in self.lobbies:
            return
        if lobby.koth:
            self._koth_after_match(lobby, m, winner, loser, rate)
        self._broadcast_lobby(lobby)

    # --- King of the Hill (docs/PROTOCOL.md 1.10.2) -----------------------------------------------

    def _respect_of(self, account_id: int | None, game: str, mode: str) -> int:
        if self.db is None or account_id is None:
            return 0
        return self.db.respect(account_id, game, mode)["points"]

    def _lobby_note(self, lobby: Lobby, text: str) -> None:
        """A line from the lobby itself in its chat (no one's name): who is king, who is next. Nothing about Respect
        Points goes in the chat (2.0.12, the owner: "make it so that respect points don't go in the chat")."""
        entry = {"from": "", "text": text, "ts": round(time.time(), 3)}
        lobby.chat.append(entry)
        for member in lobby.members:
            member.session.send({"type": "lobby_chat", "lobby": lobby.id, **entry})

    def _koth_fill(self, lobby: Lobby) -> list[LobbyMember]:
        """Free places to play go to the first in line, while no match is set up or runs; returns who got one."""
        moved: list[LobbyMember] = []
        if not lobby.koth or lobby.match is not None:
            return moved
        while len(lobby.players()) < 2 and lobby.line:
            nxt = lobby.line.pop(0)
            if nxt not in lobby.members:
                continue
            # their game may still play the end of the match they watched: the feed of it goes on to them, and their
            # launcher readies once the game is free again
            nxt.spectator = False
            nxt.ready = False
            moved.append(nxt)
        return moved

    def _koth_after_match(self, lobby: Lobby, m: Match, winner: MatchPlayer | None, loser: MatchPlayer | None,
                          rate: bool) -> None:
        """The winner is (or stays) the king, side 1 in the next match; the loser goes to the back of the line and the
        first in line plays the king next (with nobody waiting the two play again). The spectators of the match rate
        the winner meanwhile; the next match waits for it."""
        def member_for(p: MatchPlayer) -> LobbyMember | None:
            return next((mem for mem in lobby.members if mem.session.account_id == p.account_id), None)

        if winner is None or loser is None:  # nobody won it: the same two again (a place left free is filled)
            for mem in self._koth_fill(lobby):
                self._lobby_note(lobby, f"Next up: {mem.session.name}.")
            return
        now = time.time()
        wm, lm = member_for(winner), member_for(loser)
        if rate:
            raters = {mem.session.account_id: mem.session.name or "?" for mem in lobby.spectators()
                      if mem.session.account_id is not None
                      and mem.session.account_id not in (winner.account_id, loser.account_id)}
            if raters:
                # everyone in the lobby must be back in it (their games still play the match's end) before the
                # window opens; the lobby's members are the two who played, the line and whoever watches only
                waiting = {mem.session.account_id: mem.session.name or "?" for mem in lobby.members
                           if mem.session.account_id is not None}
                lobby.rating = Rating(match=m.id, mode=m.mode, winner=winner.account_id,
                                      winner_name=winner.name, loser_name=loser.name, raters=raters, ended=now,
                                      waiting=waiting, deadline=now + self.cfg.respect_wait)
        old = lobby.king
        was_king = old is not None and old.session.account_id == winner.account_id
        dethroned = old is not None and old.session.account_id == loser.account_id
        lobby.streak = (lobby.streak + 1 if was_king else 1) if wm is not None else 0
        lobby.king = wm
        if lm is not None and lobby.line:
            lm.spectator = True
            lm.ready = False
            lobby.line.append(lm)
        moved = self._koth_fill(lobby)
        if wm is None:
            text = f"{winner.name} won and left the lobby: the next match crowns a new king."
        elif was_king:
            text = f"{winner.name} stays king: {lobby.streak} wins in a row."
        elif dethroned:
            text = f"{winner.name} beat the king {loser.name}: {winner.name} is the new king."
        else:
            text = f"{winner.name} is the king."
        if moved:
            text += f" Next up: {', '.join(mem.session.name or '?' for mem in moved)}."
        self._lobby_note(lobby, text)  # the rating is in the lobby's state (`rating`), not in its chat
        log.info("lobby %s: %s is king (%d in a row)%s%s", lobby.id, winner.name, lobby.streak,
                 f", next up {', '.join(mem.session.name or '?' for mem in moved)}" if moved else "",
                 f", {len(lobby.rating.raters)} spectators rate the win once everyone is back"
                 if lobby.rating is not None else "")

    def _koth_update(self, lobby: Lobby) -> None:
        """Before every King of the Hill lobby state goes out: a rating that is done (every spectator still in the
        lobby who may rate has, or its time is up) closes, and while someone waits in line the two players get a time
        to ready by (_koth_ready_due)."""
        if not lobby.koth:
            return
        now = time.time()
        r = lobby.rating
        if r is not None:
            present = {mem.session.account_id for mem in lobby.members}
            may_rate = any(a in present and a not in r.scores for a in r.raters)
            if not may_rate or (r.closes is not None and now >= r.closes):
                self._close_rating(lobby)  # nobody left to rate, or the window's time is up
            elif r.closes is None:
                pending = self._back_pending(lobby, r, now)
                r.pending = sorted((mem.session.name or "?" for mem in pending), key=str.lower)
                if not pending or now >= r.deadline:
                    r.closes = now + self.cfg.respect_window
                    r.pending = []
                    log.info("lobby %s: match %s's rating opens %.1f s after it, %s", lobby.id, r.match, now - r.ended,
                             f"{', '.join(mem.session.name or '?' for mem in pending)} not back" if pending
                             else "everyone is back")
        players = lobby.players()
        if lobby.match is None and len(players) == 2 and lobby.line:
            pair = frozenset(mem.session.account_id or 0 for mem in players)
            if lobby.ready_by is None or lobby.ready_pair != pair:
                lobby.ready_by = now + self.cfg.koth_ready_timeout
                lobby.ready_pair = pair
        else:
            lobby.ready_by = None
            lobby.ready_pair = None

    def _close_rating(self, lobby: Lobby) -> None:
        """The rating is over (each rating went to the winner's Respect Points as it came in). The lobby's chat is not
        told (2.0.12): the members' `respect` in the lobby's state shows the new points."""
        r, lobby.rating = lobby.rating, None
        if r is None:
            return
        log.info("lobby %s: match %s rated, %s gets %d Respect Points from %d of %d spectators", lobby.id, r.match,
                 r.winner_name, sum(r.scores.values()), len(r.scores), len(r.raters))

    def _back_pending(self, lobby: Lobby, r: Rating, now: float) -> list[LobbyMember]:
        """Who the rating's window still waits for: the members the lobby had when the match ended and has now, whose
        game is not back in it yet. A launcher that tells (`lobby_back`) is waited for until it does; one that cannot
        counts as back `respect_legacy_back` seconds after the match (or once its player readies). Someone who has left
        the lobby, or whose connection dropped, is not waited for."""
        out = []
        for mem in lobby.members:
            if mem.session.account_id not in r.waiting:
                continue
            if "lobby_back" not in mem.session.features and now >= r.ended + self.cfg.respect_legacy_back:
                continue
            out.append(mem)
        return out

    def _rating_due(self, lobby: Lobby, now: float) -> bool:
        """The rating changes by time alone: its window's time is up, or it is time to open it (the cap, or the last
        launcher that cannot tell counts as back now)."""
        r = lobby.rating
        if r is None:
            return False
        if r.closes is not None:
            return r.closes <= now
        return now >= r.deadline or not self._back_pending(lobby, r, now)

    def _koth_ready_due(self, lobby: Lobby) -> None:
        """Someone waits in line and the time to ready is up: a player who has not readied goes to the back of the
        line (a king loses the crown), and the first in line plays instead."""
        lobby.ready_by = None
        players = lobby.players()
        if lobby.match is not None or len(players) < 2 or not lobby.line:
            return
        late = [mem for mem in players if not mem.ready]
        for mem in late:
            mem.spectator = True
            if lobby.king is mem:
                lobby.king = None
                lobby.streak = 0
            lobby.line.append(mem)
        moved = self._koth_fill(lobby)
        if late:
            names = " and ".join(mem.session.name or "?" for mem in late)
            text = f"{names} did not ready in time: to the back of the line."
            if moved:
                text += f" Next up: {', '.join(mem.session.name or '?' for mem in moved)}."
            self._lobby_note(lobby, text)
            log.info("lobby %s: %s did not ready in time, back of the line", lobby.id, names)
        self._broadcast_lobby(lobby)

    def on_lobby_rate(self, s: Session, msg: dict[str, Any]) -> None:
        """A spectator of a King of the Hill match rates how its winner played, a whole number from 0 to 10 (0 gives none): their
        Respect Points go up by it at once."""
        lobby = self._need_lobby(s)
        match = P.get_str(msg, "match", max_len=64)
        score = P.get_int(msg, "score", lo=P.RATING_MIN, hi=P.RATING_MAX)
        r = lobby.rating
        now = time.time()
        if r is None or r.match != match or (r.closes is not None and now >= r.closes):
            raise P.ProtocolError("rating_closed", "That match can no longer be rated.")
        if r.closes is None:
            raise P.ProtocolError("rating_waiting", "That match is rated once everyone is back in the lobby.")
        if s.account_id not in r.raters:
            raise P.ProtocolError("not_rater", "Only the match's spectators rate its winner.")
        if s.account_id in r.scores:
            raise P.ProtocolError("already_rated", "You rated that match already.")
        assert self.db is not None and s.account_id is not None
        r.scores[s.account_id] = score
        self.db.add_rating(match, s.account_id, r.winner, lobby.game, r.mode, score, now)
        log.info("lobby %s: %s rates %s %d for match %s", lobby.id, s.name, r.winner_name, score, match)
        self._reply(s, msg, {"type": "lobby_rated", "match": match, "score": score, "winner": r.winner_name})
        self._broadcast_lobby(lobby)  # closes the rating once every spectator has

    def on_lobby_back(self, s: Session, msg: dict[str, Any]) -> None:
        """The launcher's game is back in the lobby after a match (not showing it or watching it any more): the
        rating's window opens once everyone is. A report for another match, or one with no rating waiting, is
        stale and means nothing."""
        lobby = self._need_lobby(s)
        match = P.get_str(msg, "match", max_len=64)
        self._member_back(lobby, s, match)

    def _member_back(self, lobby: Lobby, s: Session, match: str | None = None) -> None:
        r = lobby.rating
        if r is None or r.closes is not None or (match is not None and r.match != match):
            return
        if s.account_id is None or r.waiting.pop(s.account_id, None) is None:
            return
        log.info("lobby %s: %s is back, %.1f s after match %s", lobby.id, s.name, time.time() - r.ended, r.match)
        self._broadcast_lobby(lobby)  # opens the window once everyone is

    # --- spectators: a lobby match's feed ----------------------------------------------------------

    def _start_feed(self, m: Match) -> None:
        """A lobby match goes: its spectators get what it is (their game sets the same match up) and, from now on,
        what both players' games write for them."""
        lobby = m.lobby
        room = lobby.id if lobby is not None else m.tournament.id
        p1, p2 = m.players
        info = {
            "type": "spectate", "match": m.id, "lobby": room, "game": m.game, "mode": m.mode, "seed": m.seed,
            "rounds": m.rounds, "death_traps": m.death_traps, "p1": p1.character or "-", "p2": p2.character or "-",
            "p1_name": p1.name, "p2_name": p2.name, "p1_title": self._title_of(p1.account_id, m.game, m.mode),
            "p2_title": self._title_of(p2.account_id, m.game, m.mode),
        }
        feed = Feed(match=m.id, lobby=lobby, info=info, sides={p1.account_id: 0, p2.account_id: 1},
                    tournament=m.tournament)
        self.feeds[m.id] = feed
        if lobby is None:  # a tournament's: whoever asks to watch it (tournament_watch)
            return
        lobby.feed = feed
        for member in lobby.spectators():
            self._watch(member.session, feed)

    def _watch(self, s: Session, feed: Feed) -> None:
        """A spectator starts watching a feed: what it is, then everything written so far (paced by the spectator's
        connection), then the rest as it comes."""
        if s in feed.watchers:
            return
        feed.watchers.add(s)
        s.send(dict(feed.info))
        if feed.chunks:
            asyncio.get_running_loop().create_task(self._send_backlog(s, feed, len(feed.chunks)))
        elif feed.end is not None:
            s.send(dict(feed.end))

    async def _send_backlog(self, s: Session, feed: Feed, upto: int) -> None:
        batch: list[bytes] = []
        size = 0

        def flush() -> None:
            nonlocal batch, size
            if batch:
                s.send({"type": "spectate_feed", "match": feed.match,
                        "data": base64.b64encode(b"".join(batch)).decode("ascii")})
            batch, size = [], 0

        for data in feed.chunks[:upto]:
            if s.closed or s not in feed.watchers:
                return
            raw = base64.b64decode(data)
            if size + len(raw) > 9 * 1024:
                flush()
                transport = s.writer.transport
                while transport is not None and transport.get_write_buffer_size() > 256 * 1024 and not s.closed:
                    await asyncio.sleep(0.05)
            batch.append(raw)
            size += len(raw)
        flush()
        if feed.end is not None and s in feed.watchers:
            s.send(dict(feed.end))

    def _unwatch(self, s: Session, lobby: Lobby) -> None:
        for feed in self.feeds.values():
            if feed.lobby is lobby:
                feed.watchers.discard(s)

    def _end_feed(self, m: Match, result: dict[str, Any], now: float) -> None:
        feed = self.feeds.get(m.id)
        if feed is None or feed.end is not None:
            return
        feed.end = {"type": "spectate_end", "match": m.id, "status": result.get("status"),
                    "winner": result.get("winner"), "p1_rounds": result.get("p1_rounds"),
                    "p2_rounds": result.get("p2_rounds")}
        feed.expires = now + self.cfg.feed_linger
        for s in list(feed.watchers):
            s.send(dict(feed.end))
        log.info("match %s feed: %d bytes, %d spectators", m.id, feed.size, len(feed.watchers))

    def on_feed(self, s: Session, msg: dict[str, Any]) -> None:
        """A player's launcher passes on what its game wrote for the spectators: whole packets of the game's feed,
        its own side's only (docs/PROTOCOL.md 1.10.1). Late ones for a feed gone are dropped without a word."""
        feed = self.feeds.get(P.get_str(msg, "match", max_len=64))
        if feed is None or s.account_id not in feed.sides:
            return
        data = P.get_str(msg, "data", max_len=P.MAX_LINE)
        try:
            raw = base64.b64decode(data, validate=True)
        except (ValueError, TypeError) as exc:
            raise P.ProtocolError("bad_request", "Feed data must be base64.") from exc
        side = feed.sides[s.account_id]
        at = 0
        while at < len(raw):
            n = int.from_bytes(raw[at:at + 2], "little") if at + 2 <= len(raw) else -1
            pkt = raw[at + 2:at + 2 + n] if n >= 0 else b""
            if n < 8 or len(pkt) != n or pkt[:4] != FEED_MAGIC or pkt[4] not in FEED_TYPES or pkt[5] != side:
                raise P.ProtocolError("bad_request", "Feed data must be whole packets of this player's game.")
            at += 2 + n
        if not raw:
            return
        if feed.size + len(raw) > self.cfg.feed_max_bytes:
            if not feed.full:
                log.warning("match %s feed is full (%d bytes): spectators get no more", feed.match, feed.size)
                feed.full = True
            return
        feed.chunks.append(data)
        feed.size += len(raw)
        out = {"type": "spectate_feed", "match": feed.match, "data": data}
        for w in list(feed.watchers):
            w.send(out)

    def _member_connection(self, member: LobbyMember, msg: dict[str, Any]) -> None:
        if "link" in msg:
            member.link = self._link(msg)
        rtt = msg.get("server_rtt")
        if isinstance(rtt, int) and not isinstance(rtt, bool) and 0 <= rtt <= 5000:
            member.server_rtt = rtt

    def _need_lobby(self, s: Session) -> Lobby:
        if s.lobby is None:
            raise P.ProtocolError("not_in_lobby", "You are not in a lobby.")
        return s.lobby

    def _lobby_rules(self, s: Session, msg: dict[str, Any], mode: str, duel: bool, *, rounds: int, koth: bool,
                     death_traps: bool) -> tuple[int, bool, bool]:
        """The rounds, King of the Hill and death traps `msg` asks for (else the ones given) in a lobby of that mode,
        checked: what lobby_create takes, and lobby_settings after it."""
        rounds = P.get_int(msg, "rounds", lo=1, hi=9, default=rounds)
        if rounds not in P.ROUNDS_ALLOWED:
            raise P.ProtocolError("bad_request", "rounds must be 1, 3 or 5.")
        koth = P.get_bool(msg, "koth", default=koth)
        death_traps = P.get_bool(msg, "death_traps", default=death_traps) and mode not in P.LOBBY_ONLY_MODES
        if mode in P.LOBBY_ONLY_MODES:
            rounds = 1  # Online Practice: nobody is knocked out, no rounds to count; back to select whenever they like
        if duel and (mode not in P.DUEL_MODES or koth):
            raise P.ProtocolError("bad_mode", "A private match is Kombat, one on one.")
        if koth and mode in P.LOBBY_ONLY_MODES:  # two players, nobody watching: no line, no one to rate
            raise P.ProtocolError("bad_mode", "Online Practice is for two players: it has no King of the Hill.")
        if koth and "koth" not in s.features:
            raise P.ProtocolError("update_needed", "Update your launcher to host a King of the Hill lobby.")
        return rounds, koth, death_traps

    def on_lobby_create(self, s: Session, msg: dict[str, Any]) -> None:
        if s.queue is not None or s.lobby is not None or s.match is not None or s.tournament is not None:
            raise P.ProtocolError("busy", "Leave the queue, lobby or match first.")
        game, mode = self._game_mode(s, msg)
        self._quit_series(s)
        default_name = f"{s.name}'s lobby"
        name = P.get_str(msg, "name", default=default_name, max_len=128).strip()[: P.LOBBY_NAME_MAX] or default_name
        password = P.get_str(msg, "password", default="", max_len=64)
        region = P.get_region(msg)
        character = P.get_character(msg)
        if mode in P.PICK_IN_GAME_MODES:
            character = ""  # both players pick on the game's select screen (Online Practice, Puzzle Kombat)
        duel = P.get_bool(msg, "duel", default=False)
        private = duel and P.get_bool(msg, "private", default=False)
        if duel:
            if "duel" not in s.features:
                raise P.ProtocolError("update_needed", "Update your launcher to make a private match.")
            password = ""  # by its code or an invite, or open to anyone on the list
        rounds, koth, death_traps = self._lobby_rules(s, msg, mode, duel, rounds=self.cfg.default_rounds, koth=False,
                                                      death_traps=True)
        host = LobbyMember(s, character)
        self._member_connection(host, msg)
        # Online Practice and a private match are for their two players alone: nobody watches them
        spectators = 0 if duel or mode in P.LOBBY_ONLY_MODES else self.cfg.max_spectators
        lobby = Lobby(id=self._new_lobby_code(), name=name, game=game, mode=mode, region=region, rounds=rounds,
                      password=password, host=s, members=[host], created=time.time(),
                      death_traps=death_traps, max_spectators=spectators, koth=koth, duel=duel, private=private)
        self.lobbies[lobby.id] = lobby
        s.lobby = lobby
        log.info("lobby %s created by %s (%s/%s%s%s%s)", lobby.id, s.name, game, mode,
                 ", King of the Hill" if koth else "", ", one on one" if duel else "",
                 ", private" if private else ", locked" if password else "")
        self._broadcast_lobby(lobby, reply_to=(s, msg))

    def on_lobby_list(self, s: Session, msg: dict[str, Any]) -> None:
        game = msg.get("game")
        games = P.PRODUCTS.get(s.product, ())
        if game is not None and game not in games:
            raise P.ProtocolError("bad_game", f"Unknown game {game!r}.")
        # an Online Practice lobby and a private match made private are found by their code only (or an invite); a
        # launcher from before private matches sees none of them; another app's lobbies are not listed
        items = [lb.summary() for lb in sorted(self.lobbies.values(), key=lambda lb: lb.created)
                 if (lb.game == game if game is not None else lb.game in games)
                 and lb.mode not in P.LOBBY_ONLY_MODES
                 and not (lb.duel and (lb.private or "duel" not in s.features))]
        self._reply(s, msg, {"type": "lobbies", "lobbies": items})

    def on_lobby_join(self, s: Session, msg: dict[str, Any]) -> None:
        if s.queue is not None or s.lobby is not None or s.match is not None or s.tournament is not None:
            raise P.ProtocolError("busy", "Leave the queue, lobby or match first.")
        code = P.get_str(msg, "lobby", max_len=16).strip().upper()
        lobby = self.lobbies.get(code)
        if lobby is None or lobby.game not in P.PRODUCTS.get(s.product, ()):  # another app's lobby: not for it
            raise P.ProtocolError("no_such_lobby", "No lobby with that code.")
        self._join_lobby(s, lobby, msg)

    def _join_lobby(self, s: Session, lobby: Lobby, msg: dict[str, Any], invited: bool = False) -> None:
        """s joins the lobby, as lobby_join asks (its reply the lobby's state). invited: the host's invite accepted
        (invites.py): no password asked, and a plain lobby whose two places are taken is watched."""
        if s.account_id in lobby.removed:
            raise P.ProtocolError("removed", "The host removed you from this lobby.")
        spectate = P.get_bool(msg, "spectate", default=False)
        if invited and not lobby.koth and not lobby.for_two:
            spectate = lobby.match is not None or len(lobby.players()) >= 2
        if lobby.mode in P.LOBBY_ONLY_MODES and (spectate or len(lobby.players()) >= 2):
            raise P.ProtocolError("lobby_full", "Online Practice is for two players, and this one has both.")
        if lobby.duel:
            if "duel" not in s.features:
                raise P.ProtocolError("update_needed", "This is a private match: update your launcher to play in it.")
            if len(lobby.players()) >= 2 or lobby.match is not None or lobby.series is not None:
                raise P.ProtocolError("lobby_full", "That match has its two players.")
            if spectate:
                raise P.ProtocolError("bad_request", "Nobody watches a private match: join it to play.")
        if lobby.koth and not spectate and "koth" not in s.features:
            raise P.ProtocolError("update_needed", "This is a King of the Hill lobby: update your launcher to play in "
                                                   "it, or join it to watch.")
        # King of the Hill: one who comes to play while both places are taken (or a match runs) waits in line,
        # watching meanwhile
        in_line = lobby.koth and not spectate and (lobby.match is not None or len(lobby.players()) >= 2
                                                   or bool(lobby.line))
        if (spectate or in_line) and len(lobby.spectators()) >= lobby.max_spectators:
            raise P.ProtocolError("lobby_full", "That lobby has no room for more spectators."
                                  if spectate else "That lobby is full.")
        if not spectate and not lobby.koth and (lobby.match is not None or len(lobby.players()) >= 2):
            raise P.ProtocolError("lobby_full", "Both places to play are taken: join it to watch instead.")
        password = P.get_str(msg, "password", default="", max_len=64)
        if lobby.password and not invited and not hmac.compare_digest(lobby.password.encode(), password.encode()):
            raise P.ProtocolError("bad_lobby_password", "Wrong lobby password.")
        self._quit_series(s)
        # Online Practice, Puzzle Kombat: picked in the game
        character = "" if lobby.mode in P.PICK_IN_GAME_MODES else P.get_character(msg)
        member = LobbyMember(s, character, spectator=spectate or in_line)
        self._member_connection(member, msg)
        lobby.members.append(member)
        if in_line:
            lobby.line.append(member)
        s.lobby = lobby
        log.info("lobby %s: %s joined%s", lobby.id, s.name,
                 f", number {len(lobby.line)} in line" if in_line else " to watch" if spectate else "")
        self._broadcast_lobby(lobby, reply_to=(s, msg))
        if member.spectator and lobby.feed is not None and lobby.feed.end is None:
            self._watch(s, lobby.feed)  # a match under way: from its start

    def _leave_lobby(self, s: Session, dropped: bool = False, removed: bool = False) -> None:
        """dropped: the connection went, the place is kept a while (LobbySeat), and so is a private match's series.
        removed: the host's lobby_kick, which goes as the player's own leave does; the lobby's chat says so."""
        lobby = s.lobby
        if lobby is None:
            return
        s.lobby = None
        self._mark_online()
        member = lobby.member(s)
        if member is not None:
            lobby.members.remove(member)
            if member in lobby.line:
                lobby.line.remove(member)
            if lobby.king is member:
                lobby.king = None
                lobby.streak = 0
        self._unwatch(s, lobby)
        if not lobby.members:
            self.lobbies.pop(lobby.id, None)
            if lobby.series is not None and dropped:  # both connections went: no room to come back to
                self._end_series(lobby.series, "timeout")
        elif lobby.host is s:
            lobby.host = (lobby.players() or lobby.members)[0].session
            for what in ("lobby", "match"):  # named after the host who left: after the one who has it now
                if lobby.name == f"{s.name}'s {what}":
                    lobby.name = f"{lobby.host.name}'s {what}"
        if member is None or not member.spectator:
            for other in lobby.members:
                other.ready = False
        log.info("lobby %s: %s %s", lobby.id, s.name, "removed by the host" if removed else "left")
        if removed:
            self._lobby_note(lobby, f"{s.name} was removed by the host.")
        if lobby.series is not None and not dropped:  # a private match's: out of its room, out of its series
            sp = lobby.series.player_for(s.account_id)
            if sp is not None:
                self._leave_series(lobby.series, sp, time.time())
        m = lobby.match
        p = m.player_for(s.account_id) if m is not None else None
        if m is not None and p is not None and m.state in PENDING_STATES:
            self._cancel_match(m, "peer_left", blame={p.side})  # broadcasts the lobby
        elif lobby.members:
            for mem in self._koth_fill(lobby):  # King of the Hill: a place left free goes to the first in line
                self._lobby_note(lobby, f"{'' if removed else f'{s.name} left. '}Next up: {mem.session.name}.")
            self._broadcast_lobby(lobby)

    def on_lobby_leave(self, s: Session, msg: dict[str, Any]) -> None:
        lobby = self._need_lobby(s)
        self._leave_lobby(s)
        self._reply(s, msg, {"type": "lobby_left", "lobby": lobby.id})

    def on_lobby_kick(self, s: Session, msg: dict[str, Any]) -> None:
        """The host removes a member, a player or one who watches, at any time (docs/PROTOCOL.md 1.10.6): they leave
        as with lobby_leave, are told why, and do not come back to this lobby unless its host invites them."""
        lobby = self._need_lobby(s)
        if lobby.host is not s:
            raise P.ProtocolError("not_host", "Only the host can remove a player.")
        name = P.get_str(msg, "name", max_len=64).strip()
        target = next((mem.session for mem in lobby.members if (mem.session.name or "").lower() == name.lower()), None)
        if target is s:
            raise P.ProtocolError("bad_request", "You host this lobby: leave it instead.")
        if target is None or target.account_id is None:
            raise P.ProtocolError("no_such_player", f"{name or 'That player'} is not in the lobby.")
        lobby.removed.add(target.account_id)
        self._leave_lobby(target, removed=True)
        text = "The host removed you from the lobby."
        target.send({"type": "lobby_left", "lobby": lobby.id, "reason": "removed", "message": text})
        if "lobby_kick" not in target.features:  # a launcher from before takes the lobby_left, and shows an error's words
            target.send({"type": "error", "code": "removed", "message": text, "re": "lobby_leave"})
        self._reply(s, msg, {"type": "lobby_kicked", "lobby": lobby.id, "name": target.name})

    def on_crash_report(self, s: Session, msg: dict[str, Any]) -> None:
        """A launcher's game crashed: which game, the exception and where (a module and an offset, the game log's
        crash line) and what was going on. Logged with the player, nothing kept: what to count crashes by."""
        game = P.get_str(msg, "game", max_len=8)
        if game not in P.GAMES:
            raise P.ProtocolError("bad_request", "Unknown game.")
        fields = [P.get_str(msg, k, max_len=n, default="") for k, n in (("code", 16), ("where", 160), ("during", 40))]
        if not all(CRASH_TEXT.fullmatch(f) for f in fields):
            raise P.ProtocolError("bad_request", "Crash reports are plain text.")
        s.crash_reports += 1
        if s.crash_reports > CRASH_REPORTS_PER_SESSION:
            return
        code, where, during = fields
        log.info("CRASH %s %s (launcher %s) during %s: %s %s", s.name, game, s.client_version or "?",
                 during or "?", code or "?", where or "?")
        self._reply(s, msg, {"type": "crash_ack"})

    def on_desync_report(self, s: Session, msg: dict[str, Any]) -> None:
        """A launcher's match went out of step: its game log's lines for that match (the setup both games agreed on,
        the picks, the check that failed), this PC's processor and the game's files. Logged with the player, nothing
        kept: both players' reports side by side say what differed (docs/PROTOCOL.md 1.13.1)."""
        game = P.get_str(msg, "game", max_len=8)
        if game not in P.GAMES:
            raise P.ProtocolError("bad_request", "Unknown game.")
        match = P.get_str(msg, "match", max_len=16, default="")
        frame, lines = msg.get("frame", 0), msg.get("lines")
        if (not isinstance(frame, int) or isinstance(frame, bool) or not 0 <= frame < 2**32
                or not isinstance(lines, list) or len(lines) > DESYNC_LINES or not CRASH_TEXT.fullmatch(match)
                or not all(isinstance(line, str) and len(line) <= 200 and CRASH_TEXT.fullmatch(line) for line in lines)):
            raise P.ProtocolError("bad_request", "Desync reports are a frame and plain text lines.")
        s.desync_reports += 1
        if s.desync_reports > DESYNC_REPORTS_PER_SESSION:
            return
        log.info("DESYNC_REPORT %s %s (launcher %s) match %s at frame %d: %d lines", s.name, game,
                 s.client_version or "?", match or "?", frame, len(lines))
        for line in lines:
            log.info("DESYNC_REPORT %s | %s", s.name, line)
        self._reply(s, msg, {"type": "desync_ack"})

    def _reports_bytes(self) -> int:
        total = 0
        for root, _dirs, files in os.walk(self.cfg.reports_dir or ""):
            for f in files:
                with suppress(OSError):
                    total += os.path.getsize(os.path.join(root, f))
        return total

    def on_report_file(self, s: Session, msg: dict[str, Any]) -> None:
        """A part of a file of an F3 report, what a player saw drawn wrong: the game's capture of that frame and of
        the next ones (pictures, the frame's draws), the end of its log (docs/PROTOCOL.md 1.13.2). A file's parts come
        in order, base64; once its last one is in it is written (inflated first when `zlib`, as Qt's qCompress makes
        it) into the report's folder, <reports_dir>/<day>/<time>-<player>-<game>-<report>. Limits: REPORTS_PER_SESSION
        reports, REPORT_MAX_BYTES and REPORT_MAX_FILES each, REPORTS_DIR_MAX_BYTES on disk."""
        if not self.cfg.reports_dir:
            raise P.ProtocolError("unavailable", "This server keeps no reports.")
        rid = P.get_str(msg, "report", max_len=16)
        game = P.get_str(msg, "game", max_len=8)
        name = P.get_str(msg, "name", max_len=44)
        data = P.get_str(msg, "data", max_len=REPORT_PART_CHARS, default="")
        part, parts = msg.get("part"), msg.get("parts")
        if (not REPORT_ID.fullmatch(rid) or game not in P.GAMES or not REPORT_FILE.fullmatch(name)
                or not isinstance(part, int) or isinstance(part, bool) or not isinstance(parts, int)
                or isinstance(parts, bool) or not 0 <= part < parts <= 4096):
            raise P.ProtocolError("bad_request", "Bad report part.")
        r = s.reports.get(rid)
        if r is None:
            if len(s.reports) >= REPORTS_PER_SESSION:
                raise P.ProtocolError("too_many", "No more reports from this connection.")
            if self._reports_bytes() > REPORTS_DIR_MAX_BYTES:
                raise P.ProtocolError("unavailable", "The server takes no more reports for now.")
            day, clock = time.strftime("%Y-%m-%d"), time.strftime("%H%M%S")
            r = Report(folder=os.path.join(self.cfg.reports_dir, day, f"{clock}-{s.name}-{game}-{rid}"), game=game)
            s.reports[rid] = r
        if r.done or name in r.files or r.parts.get(name, 0) != part:
            raise P.ProtocolError("bad_request", "A report's parts come once each, in order.")
        try:
            chunk = base64.b64decode(data, validate=True)
        except ValueError as e:
            raise P.ProtocolError("bad_request", "Report parts are base64.") from e
        if r.bytes + sum(map(len, r.pending.get(name, []))) + len(chunk) > REPORT_MAX_BYTES:
            raise P.ProtocolError("too_large", "The report is too large.")
        r.pending.setdefault(name, []).append(chunk)
        r.parts[name] = part + 1
        if part + 1 < parts:
            return
        content = b"".join(r.pending.pop(name))
        del r.parts[name]
        if msg.get("zlib") is True:
            inflate = zlib.decompressobj()
            try:
                content = inflate.decompress(content[4:], REPORT_MAX_BYTES - r.bytes + 1)
            except zlib.error as e:
                raise P.ProtocolError("bad_request", "A compressed report file did not inflate.") from e
            if inflate.unconsumed_tail:
                raise P.ProtocolError("too_large", "The report is too large.")
        if r.bytes + len(content) > REPORT_MAX_BYTES or len(r.files) >= REPORT_MAX_FILES:
            raise P.ProtocolError("too_large", "The report is too large.")
        os.makedirs(r.folder, exist_ok=True)
        with open(os.path.join(r.folder, name), "wb") as f:
            f.write(content)
        r.bytes += len(content)
        r.files.add(name)

    def on_report_done(self, s: Session, msg: dict[str, Any]) -> None:
        """The report's files are all in: logged with the player, where they are kept."""
        rid = P.get_str(msg, "report", max_len=16)
        r = s.reports.get(rid)
        if r is None or r.done or r.parts or not r.files:
            raise P.ProtocolError("bad_request", "No such report coming in.")
        r.done = True
        log.info("REPORT %s %s (launcher %s): %d files, %d KB, in %s", s.name, r.game, s.client_version or "?",
                 len(r.files), r.bytes // 1024, r.folder)
        self._reply(s, msg, {"type": "report_saved", "report": rid, "files": len(r.files)})

    def on_lobby_chat(self, s: Session, msg: dict[str, Any]) -> None:
        lobby = self._need_lobby(s)
        text = " ".join(P.get_str(msg, "text", max_len=1000).split())
        if not text:
            raise P.ProtocolError("bad_request", "Empty message.")
        text = text[: P.CHAT_MAX]
        now = time.time()
        if now - s.last_chat < self.cfg.chat_interval:
            raise P.ProtocolError("slow_down", "You are sending messages too fast.")
        s.last_chat = now
        entry = {"from": s.name, "text": text, "ts": round(now, 3)}
        lobby.chat.append(entry)
        for member in lobby.members:
            out = {"type": "lobby_chat", "lobby": lobby.id, **entry}
            if member.session is s and "id" in msg:
                out["id"] = msg["id"]
            member.session.send(out)

    def on_lobby_character(self, s: Session, msg: dict[str, Any]) -> None:
        lobby = self._need_lobby(s)
        # a spectator may pick meanwhile (King of the Hill: for their turn in line)
        if lobby.match is not None and lobby.match.player_for(s.account_id) is not None:
            raise P.ProtocolError("busy", "A match is running.")
        member = lobby.member(s)
        assert member is not None
        if lobby.mode in P.PICK_IN_GAME_MODES:  # Online Practice, Puzzle Kombat: both pick on the game's select screen
            self._broadcast_lobby(lobby, reply_to=(s, msg))
            return
        member.character = P.get_character(msg)
        member.ready = False
        self._broadcast_lobby(lobby, reply_to=(s, msg))

    def on_lobby_ready(self, s: Session, msg: dict[str, Any]) -> None:
        lobby = self._need_lobby(s)
        if lobby.match is not None:
            raise P.ProtocolError("busy", "A match is running.")
        if lobby.series is not None:
            raise P.ProtocolError("busy", "Choose on the after-match screen in the game.")
        member = lobby.member(s)
        assert member is not None
        if member.spectator:
            raise P.ProtocolError("not_player", "Spectators do not ready up: take a place to play first.")
        member.ready = P.get_bool(msg, "ready")
        member.delay = P.get_int(msg, "delay", lo=0, hi=P.DELAY_MAX, default=member.delay)
        member.relay = P.get_bool(msg, "relay", default=False)
        member.relay_always = member.relay and P.get_bool(msg, "hide_always", default=False)
        self._member_connection(member, msg)
        if member.ready and lobby.rating is not None and lobby.rating.closes is None and s.account_id is not None:
            # a game that still shows the match cannot ready: this one is back (a launcher from before `lobby_back`
            # tells nothing else)
            lobby.rating.waiting.pop(s.account_id, None)
        self._broadcast_lobby(lobby, reply_to=(s, msg))

    def on_lobby_role(self, s: Session, msg: dict[str, Any]) -> None:
        """Play or watch: a spectator takes a free place to play, a player steps aside to watch (not while their
        match is being set up or runs)."""
        lobby = self._need_lobby(s)
        member = lobby.member(s)
        assert member is not None
        role = msg.get("role")
        if role not in ("player", "spectator"):
            raise P.ProtocolError("bad_request", "role must be player or spectator.")
        if lobby.koth:
            self._koth_role(lobby, member, role, s, msg)
            return
        if (role == "spectator") == member.spectator:
            self._broadcast_lobby(lobby, reply_to=(s, msg))
            return
        if role == "spectator" and lobby.mode in P.LOBBY_ONLY_MODES:
            raise P.ProtocolError("bad_request", "Online Practice has no spectators.")
        if role == "spectator" and lobby.duel:
            raise P.ProtocolError("bad_request", "Nobody watches a private match.")
        if role == "player":
            if lobby.match is not None:
                raise P.ProtocolError("busy", "A match is running: take a place once it is over.")
            if len(lobby.players()) >= 2:
                raise P.ProtocolError("lobby_full", "Both places to play are taken.")
            member.spectator = False
            self._unwatch(s, lobby)
        else:
            if lobby.match is not None and lobby.match.player_for(s.account_id) is not None:
                raise P.ProtocolError("busy", "Your match is running.")
            if len(lobby.spectators()) >= lobby.max_spectators:
                raise P.ProtocolError("lobby_full", "That lobby has no room for more spectators.")
            member.spectator = True
            for other in lobby.members:
                other.ready = False
        member.ready = False
        log.info("lobby %s: %s %s", lobby.id, s.name, "plays" if role == "player" else "watches")
        self._broadcast_lobby(lobby, reply_to=(s, msg))
        if member.spectator and lobby.feed is not None and lobby.feed.end is None:
            self._watch(s, lobby.feed)

    def _koth_role(self, lobby: Lobby, member: LobbyMember, role: str, s: Session, msg: dict[str, Any]) -> None:
        """King of the Hill: "player" gets in line (playing at once when a place is free and nobody waits),
        "spectator" watches only: out of the line, or a player steps aside (not while their match is set up or
        runs) and the first in line takes their place."""
        if role == "player":
            if "koth" not in s.features:
                raise P.ProtocolError("update_needed", "Update your launcher to play in a King of the Hill lobby.")
            if member.spectator and member not in lobby.line:
                if lobby.match is None and len(lobby.players()) < 2 and not lobby.line:
                    member.spectator = False
                    member.ready = False
                    log.info("lobby %s: %s plays", lobby.id, s.name)
                else:
                    lobby.line.append(member)
                    log.info("lobby %s: %s gets in line, number %d", lobby.id, s.name, len(lobby.line))
        else:
            if member in lobby.line:
                lobby.line.remove(member)
                log.info("lobby %s: %s leaves the line to watch", lobby.id, s.name)
            elif not member.spectator:
                if lobby.match is not None and lobby.match.player_for(s.account_id) is not None:
                    raise P.ProtocolError("busy", "Your match is running.")
                if len(lobby.spectators()) >= lobby.max_spectators:
                    raise P.ProtocolError("lobby_full", "That lobby has no room for more spectators.")
                member.spectator = True
                if lobby.king is member:
                    lobby.king = None
                    lobby.streak = 0
                for other in lobby.members:
                    other.ready = False
                log.info("lobby %s: %s steps aside to watch", lobby.id, s.name)
                for mem in self._koth_fill(lobby):
                    self._lobby_note(lobby, f"{s.name} steps aside. Next up: {mem.session.name}.")
        self._broadcast_lobby(lobby, reply_to=(s, msg))
        if member.spectator and lobby.feed is not None and lobby.feed.end is None:
            self._watch(s, lobby.feed)

    def on_lobby_settings(self, s: Session, msg: dict[str, Any]) -> None:
        """The host changes the lobby's mode, rounds, King of the Hill or death traps between matches, under
        lobby_create's rules; everyone readies again for the next one. All of what is asked for, or none of it."""
        lobby = self._need_lobby(s)
        if lobby.host is not s:
            raise P.ProtocolError("not_host", "Only the host can change the lobby.")
        if lobby.match is not None or lobby.series is not None:  # (a private match's players choose between two)
            raise P.ProtocolError("busy", "A match is running.")
        mode = lobby.mode
        if "mode" in msg:
            _, mode = self._game_mode(s, {"game": lobby.game, "mode": msg["mode"]})
            if mode != lobby.mode and (mode in P.LOBBY_ONLY_MODES or lobby.mode in P.LOBBY_ONLY_MODES):
                raise P.ProtocolError("bad_mode", "Online Practice is a room of its own: make one for it.")
        rounds, koth, death_traps = self._lobby_rules(s, msg, mode, lobby.duel, rounds=lobby.rounds, koth=lobby.koth,
                                                      death_traps=lobby.death_traps)
        if (mode, rounds, koth) != (lobby.mode, lobby.rounds, lobby.koth):
            # a launcher from before 1.10.5 takes these as fixed for the lobby's life: never changed under one
            old = [mem.session.name or "?" for mem in lobby.members
                   if "lobby_options" not in mem.session.features or (koth and "koth" not in mem.session.features)]
            if old:
                raise P.ProtocolError("update_needed", f"{', '.join(old)} must update their launcher first.")
        said = []
        if mode != lobby.mode:
            lobby.mode = mode
            said.append(P.MODE_NAMES.get(mode, mode))
            for member in lobby.members:
                member.character = ""  # the other mode's roster: picked in the game, or again in the launcher
            for seat in self.lobby_seats.values():
                if seat.lobby is lobby:
                    seat.character = ""
        if rounds != lobby.rounds:
            lobby.rounds = rounds
            said.append(f"best of {rounds}")
        switched = koth != lobby.koth
        if switched:
            self._koth_switch(lobby, koth)
            said.append(f"King of the Hill {'on' if koth else 'off'}")
        if death_traps != lobby.death_traps:
            lobby.death_traps = death_traps
            said.append(f"death traps {'on' if death_traps else 'off'}")
        if said:
            for member in lobby.members:
                member.ready = False
            # King of the Hill: the two players' time to ready starts again with the change (their Readys are gone)
            lobby.ready_by = lobby.ready_pair = None
            log.info("lobby %s: %s changes it: %s", lobby.id, s.name, ", ".join(said))
            text = f"The host changed the lobby: {', '.join(said)}."
            if switched and lobby.line:
                text += " Everyone watching is in line to play."
            self._lobby_note(lobby, text)
        self._broadcast_lobby(lobby, reply_to=(s, msg))

    def _koth_switch(self, lobby: Lobby, on: bool) -> None:
        """King of the Hill turned on or off in a live lobby, between matches (docs/PROTOCOL.md 1.10.5). The two
        players keep their places either way. On: no king yet, and everyone watching is in line, in the order they came
        (a place left free goes to the first of them). Off: no king, line or time to ready by; those who waited watch,
        and take a free place as in any lobby. A rating still waiting or open closes, or nothing ever would: the next
        match waits for it."""
        if lobby.rating is not None:
            self._close_rating(lobby)
        lobby.koth = on
        lobby.king = None
        lobby.streak = 0
        lobby.ready_by = lobby.ready_pair = None
        lobby.line = lobby.spectators() if on else []
        self._koth_fill(lobby)

    def on_lobby_start(self, s: Session, msg: dict[str, Any]) -> None:
        """The host starts the match at once, without waiting for the countdown (launchers from 0.1.11 never ask:
        both players ready starts it)."""
        lobby = self._need_lobby(s)
        if lobby.host is not s:
            raise P.ProtocolError("not_host", "Only the host can start.")
        if lobby.match is not None:
            raise P.ProtocolError("busy", "A match is already running.")
        if len(lobby.players()) < 2 or not all(m.ready for m in lobby.players()):
            raise P.ProtocolError("not_ready", "Both players must be ready.")
        self._start_lobby_match(lobby, s.name, reply_to=(s, msg))

    def _start_lobby_match(self, lobby: Lobby, by: str | None,
                           reply_to: tuple[Session, dict[str, Any]] | None = None) -> None:
        now = time.time()
        lobby.starts_at = None
        if lobby.rating is not None:  # a host's lobby_start does not wait for it
            self._close_rating(lobby)
        lobby.ready_by = lobby.ready_pair = None
        # King of the Hill: the king is player 1; else a host who plays
        ordered = sorted(lobby.players(), key=lambda mem: (mem is not lobby.king, mem.session is not lobby.host))
        players = [
            MatchPlayer(side=i + 1, account_id=mem.session.account_id or 0, name=mem.session.name or "?",
                        session=mem.session, character=mem.character, delay=mem.delay, max_ping=0,
                        region=lobby.region, elo=None, accepted=True, relay=mem.relay,
                        relay_always=mem.relay_always)
            for i, mem in enumerate(ordered)
        ]
        m = Match(id=secrets.token_hex(6), game=lobby.game, mode=lobby.mode, ranked=False, players=players,
                  created=now, from_queue=False, lobby=lobby, rounds=lobby.rounds, state="accepted",
                  deadline=now + self.cfg.udp_timeout, death_traps=lobby.death_traps)
        lobby.match = m
        self._register_match(m)
        for p in players:
            assert p.session is not None
            p.session.send({
                "type": "match_found", "match": m.id, "game": m.game, "mode": m.mode, "ranked": False,
                "side": p.side, "accept_timeout": 0, "accept_required": False, "lobby": lobby.id,
                "death_traps": m.death_traps, "opponent": self._opponent(m, m.other(p)),
            })
        log.info("lobby %s: match %s started %s", lobby.id, m.id, f"by {by}" if by else "(both ready)")
        self._broadcast_lobby(lobby, reply_to=reply_to)

    # --- leaderboard ------------------------------------------------------------------------------

    # --- PLAYERS ONLINE (docs/PROTOCOL.md 1.14) -------------------------------------------------------

    # what a signed-in player is doing, as a list shows it: the first that holds, in this order
    PLAYER_STATUSES = ("lobby", "ranked_match", "kasual_match", "searching_ranked", "searching_kasual", "game",
                       "launcher")

    def _player_status(self, s: Session) -> tuple[str, str]:
        """(game, status) of a signed-in session: its lobby, its match or set, its search, the game open on its PC, or
        its launcher on the game it shows ("" when its launcher never said: every game's list has it then). A game
        played in is the one its launcher shows from then on, until it says another."""
        game, status = self._activity(s)
        if status:
            s.presence_game = game
            return game, status
        if s.playing_game:
            return s.playing_game, "game"
        return s.presence_game, "launcher"

    def _activity(self, s: Session) -> tuple[str, str]:
        if s.lobby is not None:
            return s.lobby.game, "lobby"
        if s.tournament is not None:
            return s.tournament.game, "lobby"  # as lists show it: in a room of that game
        m = s.match
        if m is not None and m.state not in ("cancelled", "done"):
            return m.game, "ranked_match" if m.ranked else "kasual_match"
        if s.queue is not None:
            return s.queue.game, "searching_ranked" if s.queue.ranked else "searching_kasual"
        series = self.series_of.get(s.account_id) if s.account_id is not None else None
        if series is not None and series.state != "over":
            return series.game, "ranked_match" if series.ranked else "kasual_match"
        return "", ""

    def _cached_title(self, account_id: int, game: str, now: float) -> str | None:
        """The player's Kombat rank in the game, looked up at most once a minute (the list is sent every few seconds)."""
        key = (account_id, game)
        hit = self._title_cache.get(key)
        if hit is not None and hit[1] > now - 60:
            return hit[0]
        title = self._title_of(account_id, game, "kombat")
        self._title_cache[key] = (title, now)
        return title

    def _players_payload(self, game: str, product: str, now: float) -> dict[str, Any]:
        """A game's PLAYERS ONLINE list: its signed-in players (name, status, rank), by name, and how many are in each
        of the app's other games. Names and statuses only: never an address."""
        games = P.PRODUCTS.get(product, ())
        here: list[dict[str, Any]] = []
        elsewhere = dict.fromkeys((g for g in games if g != game), 0)
        for sess in self.by_account.values():
            if sess.product != product or sess.name is None or sess.account_id is None:
                continue
            where, status = self._player_status(sess)
            if where in elsewhere:
                elsewhere[where] += 1
            if where == game or where == "":
                here.append({"name": sess.name, "status": status,
                             "title": self._cached_title(sess.account_id, game, now)})
        here.sort(key=lambda e: (e["name"].lower(), e["name"]))
        return {"type": "players", "game": game, "count": len(here), "players": here[: self.cfg.players_max],
                "elsewhere": elsewhere}

    def _push_players(self, now: float) -> None:
        """Each open PLAYERS ONLINE screen gets its game's list again when it changed, every online_push_interval."""
        if now - self._players_pushed < self.cfg.online_push_interval:
            return
        self._players_pushed = now
        watchers: dict[tuple[str, str], list[Session]] = {}
        for sess in self.sessions:
            if sess.room is not None and sess.account_id is not None:
                watchers.setdefault((sess.product, sess.room), []).append(sess)
        for key in [k for k in self._players_last if k.partition("/")[2] not in {r for _, r in watchers}]:
            del self._players_last[key]
        for (product, game), sessions in watchers.items():
            payload = self._players_payload(game, product, now)
            key = f"{product}/{game}"
            if self._players_last.get(key) == payload:
                continue
            self._players_last[key] = payload
            for sess in sessions:
                sess.send(dict(payload))

    def _room_game(self, s: Session, msg: dict[str, Any], key: str = "game") -> str:
        game = msg.get(key, "")
        if not isinstance(game, str) or (game and game not in P.PRODUCTS.get(s.product, ())):
            raise P.ProtocolError("bad_game", f"Unknown game {game!r}.")
        return game

    def on_presence(self, s: Session, msg: dict[str, Any]) -> None:
        """What the launcher shows and what game is open on its PC: `game` the game it shows, `playing` the one open
        ("" none). Either may be left out (kept as it was)."""
        if "game" in msg:
            s.presence_game = self._room_game(s, msg, "game")
        if "playing" in msg:
            s.playing_game = self._room_game(s, msg, "playing")
        if "id" in msg:
            self._reply(s, msg, {"type": "presence_ok"})

    def on_players_open(self, s: Session, msg: dict[str, Any]) -> None:
        """A game's PLAYERS ONLINE screen opened: its list and its chat's last lines now, then the list whenever it
        changes and each new line, until players_close (or another game's players_open)."""
        game = self._room_game(s, msg)
        if not game:
            raise P.ProtocolError("bad_game", "Which game's players?")
        s.room = game
        s.presence_game = game
        now = time.time()
        reply = self._players_payload(game, s.product, now)
        reply["chat"] = list(self.room_chat.get(f"{s.product}/{game}", ()))
        reply["chat_max"] = P.CHAT_MAX
        self._reply(s, msg, reply)
        self._players_pushed = 0.0  # the others' lists show the player here at the next tick

    def on_players_close(self, s: Session, msg: dict[str, Any]) -> None:
        s.room = None
        if "id" in msg:
            self._reply(s, msg, {"type": "players_closed"})

    @staticmethod
    def _chat_text(raw: str) -> str:
        """A chat line as everyone gets it: whatever the player typed, on one line (no control or direction-changing
        characters, runs of spaces made one), at most P.CHAT_MAX characters. Nothing else is changed or filtered."""
        kept = []
        for ch in raw:
            cat = unicodedata.category(ch)
            if cat == "Cc" or cat in ("Zl", "Zp"):
                kept.append(" ")
            elif cat == "Cf" and ch not in "\u200c\u200d":  # bidi overrides and the like; joiners stay (emoji)
                continue
            elif cat in ("Cs", "Co", "Cn"):
                continue
            else:
                kept.append(ch)
        return " ".join("".join(kept).split())[: P.CHAT_MAX]

    def on_players_chat(self, s: Session, msg: dict[str, Any]) -> None:
        game = s.room
        if game is None:
            raise P.ProtocolError("not_in_room", "Open a game's PLAYERS ONLINE first.")
        text = self._chat_text(P.get_str(msg, "text", max_len=2000))
        if not text:
            raise P.ProtocolError("bad_request", "Empty message.")
        now = time.time()
        recent = s.room_chats
        while recent and recent[0] < now - self.cfg.players_chat_window:
            recent.popleft()
        if now - s.last_chat < self.cfg.chat_interval or len(recent) >= self.cfg.players_chat_burst:
            raise P.ProtocolError("slow_down", "You are sending messages too fast.")
        s.last_chat = now
        recent.append(now)
        entry = {"from": s.name, "text": text, "ts": round(now, 3)}
        key = f"{s.product}/{game}"
        if key not in self.room_chat:
            self.room_chat[key] = collections.deque(maxlen=self.cfg.players_chat_keep)
        self.room_chat[key].append(entry)
        for other in list(self.sessions):
            if other.room == game and other.product == s.product and other.account_id is not None:
                out = {"type": "players_chat", "game": game, **entry}
                if other is s and "id" in msg:
                    out["id"] = msg["id"]
                other.send(out)

    def on_leaderboard(self, s: Session, msg: dict[str, Any]) -> None:
        assert self.db is not None
        game, mode = self._game_mode(s, msg)
        limit = P.get_int(msg, "limit", lo=1, hi=200, default=100)
        offset = P.get_int(msg, "offset", lo=0, hi=1_000_000, default=0)
        by = msg.get("by", "elo")
        if by not in ("elo", "respect"):
            raise P.ProtocolError("bad_request", "by must be elo or respect.")
        if by == "elo" and mode not in P.RANKED_MODES:
            raise P.ProtocolError("bad_mode", "Ranked is Kombat only: Chess, Puzzle and Motor Kombat have no ranked "
                                              "leaderboard.")
        # by Elo: the ranked players; by Respect Points: everyone King of the Hill spectators rated (both with each
        # player's Respect Points)
        board, rank_of = ((self.db.respect_board, self.db.respect_rank_of) if by == "respect"
                          else (self.db.leaderboard, self.db.rank_of))
        rows, total = board(game, mode, limit, offset)
        out: dict[str, Any] = {"type": "leaderboard", "game": game, "mode": mode, "by": by, "total": total,
                               "rows": rows}
        if s.account_id is not None:
            me = rank_of(s.account_id, game, mode)
            if me is not None:
                out["me"] = me
        self._reply(s, msg, out)
