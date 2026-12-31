"""Tournament brackets (docs/PROTOCOL.md 1.15): single and double elimination for 2 to 16 players, with byes.

Nothing here talks to anyone: `Bracket` is the draw and what became of it, driven by the server (tournaments.py).
Players are whatever the caller hands in (the server: account ids). A bracket is a set of nodes, one per match; a
node's two slots fill from the draw or from the nodes before it, and it is `ready` once two players who can still play
stand in it. A slot can hold a bye: the other player walks over. A player who withdrew counts as a bye wherever they
come up next, so a bracket always runs to its end whoever leaves.

Double elimination: the winners bracket's losers drop into the losers bracket, whose winner meets the winners
bracket's in the grand final; when the losers bracket's player wins it, both have lost once and a second grand final
(the reset, node GF2) decides.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any

MAX_PLAYERS = 16  # the most a tournament holds
MIN_PLAYERS = 2   # and the fewest it starts with
MIN_BRACKET = 4   # the smallest draw: two or three players are drawn into it with byes (a double elimination's
                  # losers bracket needs a first round of two matches)


class _Bye:
    def __repr__(self) -> str:
        return "BYE"


BYE: Any = _Bye()


def bracket_size(players: int) -> int:
    """The smallest bracket (4, 8, 16) that holds them: one started early is not drawn with rounds of byes."""
    size = MIN_BRACKET
    while size < players:
        size *= 2
    return size


def seed_order(size: int) -> list[int]:
    """The seeds down a bracket's first round (1 meets the last, 2 is in the other half): byes, the seeds nobody
    holds, fall to the first seeds and never meet each other while more than half the places are taken."""
    order = [1]
    while len(order) < size:
        n = len(order) * 2
        order = [x for seed in order for x in (seed, n + 1 - seed)]
    return order


@dataclass(eq=False)
class Node:
    """One match of the bracket."""
    id: str        # W<round>.<n>, L<round>.<n> (both from 1), GF, GF2
    bracket: str   # "W" winners (a single elimination's only one), "L" losers, "F" the grand final
    round: int
    index: int
    rank: float    # the higher, the later a player who goes out here went out (placements)
    slots: list[Any] = field(default_factory=lambda: [None, None])  # None: not known yet; BYE; a player
    win_to: tuple[str, int] | None = None   # where its winner goes: (node, slot)
    lose_to: tuple[str, int] | None = None  # and its loser (double elimination's winners bracket)
    # waiting (a slot not known yet), ready (two players, not started), playing, done, skipped (GF2 without a reset)
    state: str = "waiting"
    winner: Any = None   # once done: a player, or BYE when nobody was left to win it
    score: tuple[int, int] | None = None  # the rounds its two slots won, when it was played
    how: str = ""        # played, bye (a walkover), forfeit
    out: list[Any] = field(default_factory=list)  # the players whose tournament ended here


class Bracket:
    def __init__(self, players: list[Any], double: bool = False) -> None:
        if not MIN_PLAYERS <= len(players) <= MAX_PLAYERS:
            raise ValueError(f"a bracket is for {MIN_PLAYERS} to {MAX_PLAYERS} players")
        if len(set(players)) != len(players):
            raise ValueError("a player is in the draw twice")
        self.players = list(players)  # in draw order: the first is seed 1
        self.double = double
        self.size = bracket_size(len(players))
        self.rounds = self.size.bit_length() - 1  # the winners bracket's
        self.withdrawn: set[Any] = set()
        self.nodes: dict[str, Node] = {}
        self.order: list[str] = []  # every node, as built: by bracket and round
        self._build()
        seeds = seed_order(self.size)
        for i in range(self.size // 2):
            node = self.nodes[f"W1.{i + 1}"]
            node.slots = [self._seed(seeds[2 * i]), self._seed(seeds[2 * i + 1])]
        for i in range(self.size // 2):
            self._settle(self.nodes[f"W1.{i + 1}"])

    # --- building -----------------------------------------------------------------------------------

    def _seed(self, seed: int) -> Any:
        return self.players[seed - 1] if seed <= len(self.players) else BYE

    def _add(self, bracket: str, rnd: int, index: int, rank: float, node_id: str | None = None) -> Node:
        node = Node(node_id or f"{bracket}{rnd}.{index + 1}", bracket, rnd, index, rank)
        self.nodes[node.id] = node
        self.order.append(node.id)
        return node

    def _build(self) -> None:
        k = self.rounds
        winners: list[list[Node]] = []
        for r in range(1, k + 1):
            # single elimination: out in round r; double: a winners bracket node sends its loser on (rank set below)
            row = [self._add("W", r, i, float(r)) for i in range(self.size >> r)]
            if winners:
                for i, node in enumerate(winners[-1]):
                    node.win_to = (row[i // 2].id, i % 2)
            winners.append(row)
        if not self.double:
            return
        # the losers bracket: round 1 pairs the first round's losers; then for each later winners round its losers
        # drop in against the survivors (in turned order every other time, so two who met do not meet again at once),
        # and between two drops the survivors halve
        lr = 1
        prev = [self._add("L", lr, i, float(lr)) for i in range(self.size // 4)]
        for i, node in enumerate(winners[0]):
            node.lose_to = (prev[i // 2].id, i % 2)
        for r in range(2, k + 1):
            lr += 1
            drops = winners[r - 1][::-1] if r % 2 == 0 else winners[r - 1]
            row = [self._add("L", lr, i, float(lr)) for i in range(len(prev))]
            for i, node in enumerate(row):
                prev[i].win_to = (node.id, 0)
                drops[i].lose_to = (node.id, 1)
            prev = row
            if r < k:
                lr += 1
                row = [self._add("L", lr, i, float(lr)) for i in range(len(prev) // 2)]
                for i, node in enumerate(prev):
                    node.win_to = (row[i // 2].id, i % 2)
                prev = row
        self.losers_rounds = lr
        final = self._add("F", 1, 0, lr + 1.0, "GF")
        self._add("F", 2, 0, lr + 1.0, "GF2")
        winners[-1][0].win_to = (final.id, 0)
        prev[0].win_to = (final.id, 1)
        for row in winners:  # nobody goes out in the winners bracket but two who both left: just below their drop
            for node in row:
                assert node.lose_to is not None
                node.rank = self.nodes[node.lose_to[0]].rank - 0.5

    # --- running ------------------------------------------------------------------------------------

    def _alive(self, who: Any) -> bool:
        return who is not None and who is not BYE and who not in self.withdrawn

    def _settle(self, node: Node) -> None:
        """Both slots known: ready for two players; with one or none left to play, decided at once."""
        if node.state != "waiting" or node.slots[0] is None or node.slots[1] is None:
            return
        live = [i for i, who in enumerate(node.slots) if self._alive(who)]
        if len(live) == 2:
            node.state = "ready"
            return
        how = "bye" if any(who is BYE for who in node.slots) and len(live) == 1 else "forfeit"
        if not live and all(who is BYE for who in node.slots):
            how = "bye"
        self._finish(node, live[0] if live else None, how, None)

    def _finish(self, node: Node, win_slot: int | None, how: str, score: tuple[int, int] | None) -> None:
        node.state = "done"
        node.winner = node.slots[win_slot] if win_slot is not None else BYE
        node.how = how
        node.score = score
        losers = [who for i, who in enumerate(node.slots) if i != win_slot and who is not BYE]
        down: Any = BYE
        if node.lose_to is not None and len(losers) == 1:
            down = losers[0]  # one who left drops too, and is out there
        else:
            node.out = losers
        if node.id == "GF":
            reset = self.nodes["GF2"]
            if win_slot == 1 and self._alive(node.slots[0]):
                node.out = []  # the winners bracket's player has lost once now: they play again
                reset.slots = list(node.slots)
                self._settle(reset)
            else:
                reset.state = "skipped"
        if node.win_to is not None:
            self._fill(node.win_to, node.winner)
        if node.lose_to is not None:
            self._fill(node.lose_to, down)

    def _fill(self, to: tuple[str, int], who: Any) -> None:
        node = self.nodes[to[0]]
        node.slots[to[1]] = who
        self._settle(node)

    def _open(self, node_id: str) -> Node:
        node = self.nodes[node_id]
        if node.state not in ("ready", "playing"):
            raise ValueError(f"{node_id} is {node.state}")
        return node

    def start(self, node_id: str) -> None:
        node = self.nodes[node_id]
        if node.state != "ready":
            raise ValueError(f"{node_id} is {node.state}")
        node.state = "playing"

    def stop(self, node_id: str) -> None:
        """A match that came to nothing (it never connected, the games parted): to be played again."""
        node = self.nodes[node_id]
        if node.state == "playing":
            node.state = "waiting"
            self._settle(node)  # ready again, or the other player's when one of them left meanwhile

    def report(self, node_id: str, winner: Any, score: tuple[int, int] | None = None) -> None:
        """Its match was played: `winner` won it; `score`, the rounds its first and second player won."""
        node = self._open(node_id)
        if winner not in node.slots:
            raise ValueError(f"{winner!r} is not in {node_id}")
        self._finish(node, node.slots.index(winner), "played", score)

    def forfeit(self, node_id: str, player: Any) -> None:
        """`player` did not play it (not there in time, left during it): the other one wins it."""
        node = self._open(node_id)
        if player not in node.slots:
            raise ValueError(f"{player!r} is not in {node_id}")
        other = 1 - node.slots.index(player)
        self._finish(node, other if self._alive(node.slots[other]) else None, "forfeit", None)

    def void(self, node_id: str) -> None:
        """Neither player played it: both are out of the tournament, and whoever would have met its winner walks over."""
        node = self._open(node_id)
        self.withdrawn.update(node.slots)
        self._finish(node, None, "forfeit", None)

    def withdraw(self, player: Any) -> list[str]:
        """`player` left the tournament for good: a match of theirs not started goes to the other player now, and
        wherever they come up later the other walks over. A match they are playing is left to end (the server gives
        it to the other player). Returns the nodes decided by it."""
        if player in self.withdrawn or player not in self.players:
            return []
        self.withdrawn.add(player)
        decided = []
        for node_id in self.order:
            node = self.nodes[node_id]
            if node.state == "ready" and player in node.slots:
                other = 1 - node.slots.index(player)
                self._finish(node, other if self._alive(node.slots[other]) else None, "forfeit", None)
                decided.append(node_id)
        return decided

    # --- reading ------------------------------------------------------------------------------------

    @property
    def last(self) -> Node:
        """The node that decides the tournament."""
        if not self.double:
            return self.nodes[f"W{self.rounds}.1"]
        reset = self.nodes["GF2"]
        return self.nodes["GF"] if reset.state in ("waiting", "skipped") else reset

    @property
    def done(self) -> bool:
        if self.double and self.nodes["GF"].state != "done":
            return False
        return self.last.state == "done"

    @property
    def champion(self) -> Any:
        """The winner once done; None before, or when nobody was left to win it."""
        if not self.done or self.last.winner is BYE:
            return None
        return self.last.winner

    def ready(self) -> list[Node]:
        return [self.nodes[i] for i in self.order if self.nodes[i].state == "ready"]

    def node_of(self, player: Any) -> Node | None:
        """The match `player` plays or waits to play next (the node they stand in, not decided yet)."""
        for node_id in self.order:
            node = self.nodes[node_id]
            if node.state in ("waiting", "ready", "playing") and player in node.slots:
                return node
        return None

    def is_out(self, player: Any) -> bool:
        return player in self.withdrawn or any(player in n.out for n in self.nodes.values())

    def placements(self) -> list[tuple[int, Any]]:
        """(place, player) for everyone whose tournament is over, the best first: the champion 1, the final's loser
        2, then by the round they went out in; players out in the same round share a place (two 3rds in a single
        elimination, two 5ths in a double)."""
        ranks: dict[Any, float] = {}
        for node in self.nodes.values():
            for who in node.out:
                ranks[who] = node.rank
        champion = self.champion
        if champion is not None:
            ranks[champion] = float("inf")
        seed = {who: i for i, who in enumerate(self.players)}
        out = []
        # a bracket that ended with no winner (its last match never played: both players out) has no 1st place
        nobody = 1 if self.done and champion is None else 0
        for who, rank in ranks.items():
            place = 1 + nobody + sum(1 for other in ranks.values() if other > rank)
            out.append((place, who))
        out.sort(key=lambda entry: (entry[0], seed[entry[1]]))
        return out

    def round_name(self, node: Node) -> str:
        """What a node's round is called."""
        if node.id == "GF":
            return "Grand Final"
        if node.id == "GF2":
            return "Grand Final Reset"
        if node.bracket == "L":
            return "Losers Final" if node.round == self.losers_rounds else f"Losers Round {node.round}"
        left = self.rounds - node.round  # rounds after this one
        name = ("Final", "Semifinals", "Quarterfinals")[left] if left < 3 else f"Round of {self.size >> (node.round - 1)}"
        if self.double:
            return "Winners Final" if left == 0 else f"Winners {name}"
        return name
