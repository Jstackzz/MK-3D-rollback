"""A lobby host's invites (docs/PROTOCOL.md 1.10.3, 2.0.18): the server's side, mixed into app.Server.

The host of a lobby asks who can be invited (`lobby_invitable`): the players signed in to the same app whose game is
open and is the lobby's game, and who are doing nothing else online: in no lobby or tournament, no match or set, no
search (PLAYERS ONLINE's status `game`), with a launcher that knows invites (hello's feature "invite"). An invite
(`lobby_invite`) goes to that player's launcher (`lobby_invited`), whose game shows it with ACCEPT and DECLINE; the
answer (`lobby_invite_answer`) joins the lobby as its code does, without its password, or tells the host it was
declined. A player the host removed (`lobby_kick`) can join again once invited. An invite is over when it is answered,
when it runs out (`invite_seconds`), when the player is no longer free (a search, a lobby, a match, their game closed)
and when its lobby is gone or has another host: the player's launcher gets `lobby_invite_gone` then, and the host
`lobby_invite_result`.

One invite is open to a player at a time (from any lobby), a lobby has at most `invites_open` unanswered, and a host
whose invite was declined or ran out does not invite that player again for `invite_again_after`.
"""

from __future__ import annotations

import logging
import math
import time
from dataclasses import dataclass
from typing import TYPE_CHECKING, Any

from . import protocol as P

if TYPE_CHECKING:
    from .app import Lobby, Session

log = logging.getLogger("mk3d.server")

# why a player cannot be invited, by their PLAYERS ONLINE status (app.Server._player_status)
_BUSY = {
    "lobby": "{} is in a lobby.",
    "ranked_match": "{} is in a match.",
    "kasual_match": "{} is in a match.",
    "searching_ranked": "{} is searching for a match.",
    "searching_kasual": "{} is searching for a match.",
    "launcher": "{}'s game is not open.",
}


@dataclass(eq=False)
class Invite:
    id: str
    lobby: Lobby
    host: Session
    to: Session
    to_account: int
    to_name: str
    expires: float


class InviteMixin:
    """app.Server's lobby invites. Uses the server's sessions and lobbies."""

    invites: dict[str, Invite]
    invite_quiet: dict[tuple[int, int], float]  # (host, player) accounts: not invited again until then

    def _invite_setup(self) -> None:
        self.invites = {}
        self.invite_quiet = {}
        self._handlers.update({  # type: ignore[attr-defined]
            "lobby_invitable": self.on_lobby_invitable,
            "lobby_invite": self.on_lobby_invite,
            "lobby_invite_answer": self.on_lobby_invite_answer,
        })

    # --- who may be invited ------------------------------------------------------------------------

    def _invitable(self, lobby: Lobby, sess: Session) -> bool:
        if sess.closed or sess.account_id is None or sess.name is None or sess.product != lobby.host.product:
            return False
        if "invite" not in sess.features or self.by_account.get(sess.account_id) is not sess:  # type: ignore[attr-defined]
            return False
        if lobby.duel and "duel" not in sess.features:
            return False
        return self._player_status(sess) == (lobby.game, "game")  # type: ignore[attr-defined]

    def _why_not(self, lobby: Lobby, sess: Session) -> str:
        if "invite" not in sess.features or (lobby.duel and "duel" not in sess.features):
            return f"{sess.name} needs the new Project 3DO to get invites."
        game, status = self._player_status(sess)  # type: ignore[attr-defined]
        if status in _BUSY:
            return _BUSY[status].format(sess.name)
        return f"{sess.name} is playing another game." if game and game != lobby.game else \
            f"{sess.name} cannot be invited now."

    def _host_lobby(self, s: Session) -> Lobby:
        lobby = self._need_lobby(s)  # type: ignore[attr-defined]
        if lobby.host is not s:
            raise P.ProtocolError("not_host", "Only the lobby's host can invite.")
        return lobby

    def _rank(self, sess: Session, game: str, now: float) -> str | None:
        return self._cached_title(sess.account_id, game, now) if sess.account_id is not None else None  # type: ignore[attr-defined]

    # --- the host ----------------------------------------------------------------------------------

    def on_lobby_invitable(self, s: Session, msg: dict[str, Any]) -> None:
        """The players the host can invite now (name, Kombat rank in the lobby's game, invited already), by name."""
        lobby = self._host_lobby(s)
        now = time.time()
        invited = {inv.to_account for inv in self.invites.values() if inv.lobby is lobby}
        players = [{"name": x.name, "title": self._rank(x, lobby.game, now), "invited": x.account_id in invited}
                   for x in list(self.by_account.values())  # type: ignore[attr-defined]
                   if x is not s and self._invitable(lobby, x)]
        players.sort(key=lambda e: (e["name"].lower(), e["name"]))
        self._reply(s, msg, {"type": "lobby_invitable", "lobby": lobby.id,  # type: ignore[attr-defined]
                             "players": players[: self.cfg.players_max]})  # type: ignore[attr-defined]

    def on_lobby_invite(self, s: Session, msg: dict[str, Any]) -> None:
        lobby = self._host_lobby(s)
        name = P.get_str(msg, "name", max_len=64).strip()
        target = next((x for x in list(self.by_account.values())  # type: ignore[attr-defined]
                       if x.name is not None and x.name.lower() == name.lower()), None)
        if target is None or target.account_id is None or target.product != s.product:
            raise P.ProtocolError("no_such_player", f"{name or 'That player'} is not online.")
        if target is s:
            raise P.ProtocolError("bad_request", "You are in your lobby already.")
        if lobby.duel and len(lobby.players()) >= 2:
            raise P.ProtocolError("lobby_full", "Your match has its two players.")
        if not self._invitable(lobby, target):
            raise P.ProtocolError("not_invitable", self._why_not(lobby, target))
        for inv in self.invites.values():
            if inv.to is target:
                raise P.ProtocolError("invite_open", f"You invited {target.name} already: wait for their answer."
                                      if inv.lobby is lobby else f"{target.name} has an invite open: try again soon.")
        if sum(1 for inv in self.invites.values() if inv.lobby is lobby) >= self.cfg.invites_open:  # type: ignore[attr-defined]
            raise P.ProtocolError("slow_down", "Wait for an answer to the invites you sent.")
        now = time.time()
        assert s.account_id is not None
        quiet = self.invite_quiet.get((s.account_id, target.account_id), 0.0)
        if quiet > now:
            raise P.ProtocolError("slow_down", f"You can invite {target.name} again in {math.ceil(quiet - now)} s.")
        inv = Invite(id=f"{self.rng.getrandbits(40):010x}", lobby=lobby, host=s, to=target,  # type: ignore[attr-defined]
                     to_account=target.account_id, to_name=target.name or name,
                     expires=now + self.cfg.invite_seconds)  # type: ignore[attr-defined]
        self.invites[inv.id] = inv
        lobby.removed.discard(target.account_id)  # removed from it before (lobby_kick): its host wants them back
        seconds = round(self.cfg.invite_seconds)  # type: ignore[attr-defined]
        target.send({"type": "lobby_invited", "invite": inv.id, "from": s.name,
                     "title": self._rank(s, lobby.game, now), "lobby": lobby.id, "name": lobby.name,
                     "game": lobby.game, "mode": lobby.mode, "koth": lobby.koth, "duel": lobby.duel,
                     "seconds": seconds})
        self._reply(s, msg, {"type": "lobby_invite_sent", "invite": inv.id,  # type: ignore[attr-defined]
                             "name": inv.to_name, "seconds": seconds})
        log.info("lobby %s: %s invited %s", lobby.id, s.name, inv.to_name)

    # --- the invited player ------------------------------------------------------------------------

    def on_lobby_invite_answer(self, s: Session, msg: dict[str, Any]) -> None:
        """ACCEPT (accept: true) joins the lobby, its reply the lobby's state as lobby_join's (`link` and
        `server_rtt` as there); DECLINE answers lobby_invite_closed."""
        inv = self.invites.get(P.get_str(msg, "invite", max_len=32))
        if inv is None or inv.to is not s:
            raise P.ProtocolError("no_such_invite", "That invite is over.")
        accept = P.get_bool(msg, "accept", default=False)
        lobby = inv.lobby
        if not accept:
            self._end_invite(inv, "declined", tell_player=False)
            self._reply(s, msg, {"type": "lobby_invite_closed", "invite": inv.id})  # type: ignore[attr-defined]
            return
        if self.lobbies.get(lobby.id) is not lobby or lobby.host is not inv.host:  # type: ignore[attr-defined]
            self._end_invite(inv, "lobby_gone", tell_player=False)
            raise P.ProtocolError("no_such_lobby", "That lobby is gone.")
        if not self._invitable(lobby, s):
            self._end_invite(inv, "busy", tell_player=False)
            raise P.ProtocolError("busy", "Leave the queue, lobby or match first.")
        try:
            self._join_lobby(s, lobby, msg, invited=True)  # type: ignore[attr-defined]
        except P.ProtocolError as exc:
            self._end_invite(inv, "full" if exc.code == "lobby_full" else "busy", tell_player=False)
            if exc.code == "lobby_full":
                raise P.ProtocolError("lobby_full", f"{lobby.host.name}'s lobby is full now.") from None
            raise
        self._end_invite(inv, "accepted", tell_player=False)

    # --- the end of an invite ----------------------------------------------------------------------

    def _end_invite(self, inv: Invite, result: str, tell_player: bool = True) -> None:
        """result: accepted, declined, expired, busy (the player is doing something else now), full, lobby_gone."""
        if self.invites.get(inv.id) is not inv:
            return
        del self.invites[inv.id]
        if result in ("declined", "expired") and inv.host.account_id is not None:
            self.invite_quiet[(inv.host.account_id, inv.to_account)] = \
                time.time() + self.cfg.invite_again_after  # type: ignore[attr-defined]
        if tell_player and not inv.to.closed:
            inv.to.send({"type": "lobby_invite_gone", "invite": inv.id, "reason": result})
        if not inv.host.closed and inv.host.lobby is inv.lobby and inv.lobby.host is inv.host:
            inv.host.send({"type": "lobby_invite_result", "invite": inv.id, "name": inv.to_name, "result": result})
        log.info("lobby %s: the invite of %s %s", inv.lobby.id, inv.to_name, result)

    def _tick_invites(self, now: float) -> None:
        for inv in list(self.invites.values()):
            lobby = inv.lobby
            if self.lobbies.get(lobby.id) is not lobby or lobby.host is not inv.host:  # type: ignore[attr-defined]
                self._end_invite(inv, "lobby_gone")
            elif lobby.duel and len(lobby.players()) >= 2:
                self._end_invite(inv, "full")  # a private match found its second player
            elif inv.expires <= now:
                self._end_invite(inv, "expired")
            elif not self._invitable(lobby, inv.to):
                self._end_invite(inv, "busy")
        for key in [k for k, until in self.invite_quiet.items() if until <= now]:
            del self.invite_quiet[key]
