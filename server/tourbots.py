"""A tournament of scripted players against a running server (docs/PROTOCOL.md 1.15), each behaving like a launcher
with a simulated game: the first one creates the tournament (or all of them join one by its code), they ready for
their bracket matches, play them (the result derived from the match's seed, so both sides agree) and stay to the end.

    python -m server.tourbots --fingerprint <fp> --players 8
    python -m server.tourbots --plain --players 13 --size 16 --double --drop 2 --leave 1
    python -m server.tourbots --fingerprint <fp> --join K7WQ2 --players 2 --leave-at-start

--drop N: that many players lose their connection when their first match is found (the others win by forfeit once
the server's time to come back is over); --leave N: that many leave the tournament as it starts; --leave-at-start:
all of them do (they only fill a real player's tournament, whose matches then are between the real players).
Ends when the tournament is over; exit code 0 when every player who stayed saw the same results."""

from __future__ import annotations

import argparse
import asyncio
import secrets
import sys
from typing import Any

from .client import Connection, ServerError, UdpPeer, play_one_match


async def bot(i: int, args: argparse.Namespace, code: asyncio.Future, seen: dict[str, Any]) -> None:
    name = f"{args.prefix}{i + 1}"
    conn = Connection(args.host, args.port, fingerprint=args.fingerprint, plain=args.plain)
    udp = await UdpPeer.open("127.0.0.1" if args.host.startswith("127.") else "0.0.0.0", 0)
    say = (lambda t: print(f"[{name}] {t}", flush=True)) if args.verbose else (lambda t: None)
    try:
        await conn.connect()
        await conn.register(name, secrets.token_urlsafe(12))
        await udp.hello((args.host, int(conn.welcome["udp_port"])), conn.account["udp_token"], timeout=3)
        if i == 0 and not args.join:
            made = await conn.request({"type": "tournament_create", "game": args.game, "size": args.size,
                                       "double": args.double, "rounds": args.rounds})
            code.set_result(made["tournament"]["id"])
            print(f"[{name}] created tournament {made['tournament']['id']}", flush=True)
        else:
            await asyncio.sleep(0.1 * i)
            await conn.request({"type": "tournament_join", "tournament": await code, "password": args.password})
        drops = i >= args.players - args.drop                    # the last ones drop, the ones before them leave
        leaves = args.leave_at_start or (not drops and i >= args.players - args.drop - args.leave and i > 0)
        asked: set[str] = set()
        while True:
            msg = await conn.expect(timeout=args.timeout, pred=lambda m: m.get("type") in (
                "tournament", "tournament_left", "match_found", "tournament_chat"))
            if msg["type"] == "tournament_chat":
                if i == 0 and not msg.get("from"):
                    print(f"  -- {msg.get('text')}", flush=True)
                continue
            if msg["type"] == "tournament_left":
                say(f"left: {msg.get('reason', '')}")
                return
            if msg["type"] == "match_found":
                if drops:
                    say("dropping the connection")
                    return
                final = await play_one_match(conn, udp, server_host=args.host, game_seconds=args.game_seconds,
                                             say=say, found=msg)
                say(f"match over: {final.get('type')} {final.get('status', final.get('reason', ''))}")
                continue
            t = msg["tournament"]
            if t["state"] == "open":
                if i == 0 and not args.join and len(t["members"]) >= args.players and len(t["members"]) < t["size"] \
                        and "start" not in asked:
                    asked.add("start")
                    conn.send({"type": "tournament_start"})
                continue
            if leaves and "leave" not in asked:
                asked.add("leave")
                conn.send({"type": "tournament_leave"})
                continue
            if t["state"] == "done":
                seen[name] = [(r["place"], r["name"]) for r in t["results"]]
                return
            for m in t["matches"]:
                if m["state"] == "ready" and name in (m["a"], m["b"]) and not m["ready"][(m["a"], m["b"]).index(name)]:
                    conn.send({"type": "tournament_ready", "ready": True})
    except (ServerError, TimeoutError, ConnectionError) as exc:
        print(f"[{name}] FAILED: {exc!r}", flush=True)
        seen[name] = None
    finally:
        udp.close()
        await conn.close()


async def run(args: argparse.Namespace) -> int:
    code: asyncio.Future = asyncio.get_running_loop().create_future()
    if args.join:
        code.set_result(args.join)
    seen: dict[str, Any] = {}
    await asyncio.gather(*[bot(i, args, code, seen) for i in range(args.players)])
    tables = [v for v in seen.values()]
    if not tables or any(v is None or v != tables[0] for v in tables):
        print("tournament FAILED" if tables else "no player stayed to the end", flush=True)
        return 0 if not tables and args.leave_at_start else 1
    print("results:", flush=True)
    for place, name in tables[0]:
        print(f"  {place:>2}  {name}", flush=True)
    print(f"tournament OK ({len(tables)} players saw these results)", flush=True)
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(prog="python -m server.tourbots", description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--fingerprint", default=None, help="pinned SHA-256 of the server certificate")
    ap.add_argument("--plain", action="store_true", help="server runs with --plain")
    ap.add_argument("--game", default="mkd")
    ap.add_argument("--players", type=int, default=8)
    ap.add_argument("--size", type=int, default=16, help="the most the tournament holds (2 to 16)")
    ap.add_argument("--double", action="store_true", help="double elimination")
    ap.add_argument("--rounds", type=int, default=3)
    ap.add_argument("--join", default="", help="join this tournament (its code) instead of creating one")
    ap.add_argument("--password", default="")
    ap.add_argument("--drop", type=int, default=0)
    ap.add_argument("--leave", type=int, default=0)
    ap.add_argument("--leave-at-start", action="store_true")
    ap.add_argument("--game-seconds", type=float, default=0.5)
    ap.add_argument("--timeout", type=float, default=300.0, help="seconds without any news before a player gives up")
    ap.add_argument("--prefix", default=f"bot{secrets.token_hex(2)}_")
    ap.add_argument("--verbose", action="store_true")
    return asyncio.run(run(ap.parse_args(argv)))


if __name__ == "__main__":
    sys.exit(main())
