"""python -m server --host 0.0.0.0 --port 7777 --udp-port 7778 --db server.sqlite"""

from __future__ import annotations

import argparse
import asyncio
import logging
import os
import sqlite3
import sys
import time

from . import __version__
from .app import Server, ServerConfig
from .db import Database
from .matchmaking import MatchmakingConfig

RESET_RANKS_FLAG = "reset-ranks"  # a file of this name beside the database: the next start resets everyone's rank
RESTORE_RECORDS_FLAG = "restore-ranked-records"  # likewise: the next start puts back the Elo and records a reset cleared
RECOUNT_RECORDS_FLAG = "recount-ranked-records"  # likewise: the next start recounts the ranked records as sets


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(prog="python -m server", description="MK3D Online lobby and matchmaking server.")
    ap.add_argument("--host", default="0.0.0.0", help="address to listen on (default 0.0.0.0)")
    ap.add_argument("--port", type=int, default=7777, help="TLS/TCP port (default 7777)")
    ap.add_argument("--udp-port", type=int, default=7778, help="UDP rendezvous port (default 7778)")
    ap.add_argument("--db", default="server.sqlite", help="SQLite database file (default server.sqlite)")
    ap.add_argument("--cert", default=None, help="certificate PEM (default: server-cert.pem next to the database)")
    ap.add_argument("--key", default=None, help="private key PEM (default: server-key.pem next to the database)")
    ap.add_argument("--plain", action="store_true", help="development only: plain TCP without TLS")
    ap.add_argument("--motd", default="", help="message of the day sent in welcome")
    ap.add_argument("--admins", default="", help="comma-separated account names allowed to send notices")
    ap.add_argument("--min-client", default="0.1.0", help="oldest launcher version accepted (default 0.1.0); a newer release in the update file raises it")
    ap.add_argument("--update-file", default=None,
                    help="the release launchers are offered to update to (default: update.json next to the database)")
    ap.add_argument("--allow-same-ip", action="store_true",
                    help="let ranked pair two players from the same public IP (LAN events, development)")
    ap.add_argument("--accept-timeout", type=float, default=20.0, help="seconds to accept a found match")
    ap.add_argument("--apart-after-decline", type=float, default=90.0,
                    help="seconds two players are not matched again after one declined the other (default 90)")
    ap.add_argument("--no-relay", action="store_true",
                    help="cancel a match whose players cannot reach each other instead of relaying it")
    ap.add_argument("--upnp", action="store_true",
                    help="open the TCP and UDP ports on this network's router (UPnP): a server on a home PC")
    ap.add_argument("--relay-only", action="store_true",
                    help="relay every match through this server: no player ever learns another's IP address, but "
                         "players far from the server get much more ping (by default only the matches of players "
                         "who ask to hide their address are relayed)")
    ap.add_argument("--direct-above-ms", type=int, default=100,
                    help="a match relayed only because a player hides their address, whose ping through the relay "
                         "is over this, tries a direct connection and plays it if faster (0: never)")
    ap.add_argument("--relay-test-delay-ms", type=int, default=0, help=argparse.SUPPRESS)  # development: a far relay
    ap.add_argument("--log-level", default="INFO", choices=["DEBUG", "INFO", "WARNING", "ERROR"])
    ap.add_argument("--log-file", default=None, help="also append the log to this file")
    ap.add_argument("--version", action="version", version=f"mk3d-server {__version__}")
    return ap


def config_from_args(args: argparse.Namespace) -> ServerConfig:
    base = os.path.dirname(os.path.abspath(args.db))
    return ServerConfig(
        host=args.host,
        port=args.port,
        udp_port=args.udp_port,
        db_path=args.db,
        certfile=args.cert or os.path.join(base, "server-cert.pem"),
        keyfile=args.key or os.path.join(base, "server-key.pem"),
        plain=args.plain,
        motd=args.motd,
        admins=tuple(a.strip() for a in args.admins.split(",") if a.strip()),
        min_client=args.min_client,
        update_file=args.update_file or os.path.join(base, "update.json"),
        reports_dir=os.path.join(base, "reports"),
        accept_timeout=args.accept_timeout, apart_after_decline=args.apart_after_decline,
        relay=not args.no_relay,
        upnp=args.upnp,
        relay_only=args.relay_only,
        direct_above_ms=max(0, args.direct_above_ms),
        relay_test_delay_ms=max(0, args.relay_test_delay_ms),
        mm=MatchmakingConfig(allow_same_ip=args.allow_same_ip),
    )


def reset_ranks_if_asked(db_path: str) -> None:
    """A release that starts the ranks over leaves RESET_RANKS_FLAG beside the database, and the next start does it: the
    database is copied first, the file goes before anything is cleared so it can never clear twice, and the server
    starts whatever happens."""
    log = logging.getLogger("mk3d.server")
    flag = os.path.join(os.path.dirname(os.path.abspath(db_path)), RESET_RANKS_FLAG)
    if not os.path.exists(flag):
        return
    try:
        db = Database(db_path)
        try:
            copy = f"{db_path}.before-rank-reset-{time.strftime('%Y%m%d-%H%M%S')}"
            db.backup(copy)
            os.remove(flag)
            cleared = db.reset_ranked()
        finally:
            db.close()
    except (OSError, sqlite3.Error):
        log.exception("ranks NOT reset")
        return
    log.info("ranks reset: %d ranked records cleared, the database as it was is in %s", cleared, copy)


def restore_ranked_records_if_asked(db_path: str) -> None:
    """RESTORE_RECORDS_FLAG beside the database (empty, or naming a copy beside it; empty is the newest copy a rank reset
    left): the next start puts that copy's ranked Elo back and adds its wins and losses to what was played since, in
    every game. The database is copied first, the file goes before anything changes so it can never add twice, and the
    server starts whatever happens."""
    log = logging.getLogger("mk3d.server")
    base = os.path.dirname(os.path.abspath(db_path))
    flag = os.path.join(base, RESTORE_RECORDS_FLAG)
    if not os.path.exists(flag):
        return
    try:
        with open(flag, encoding="utf-8") as f:
            named = f.read().strip()
        prefix = os.path.basename(db_path) + ".before-rank-reset-"
        copies = sorted(n for n in os.listdir(base) if n.startswith(prefix) and not n.endswith(("-wal", "-shm")))
        name = os.path.basename(named) if named else (copies[-1] if copies else "")
        source = os.path.join(base, name)
        if not name or not os.path.isfile(source):
            log.error("ranked records NOT restored: no copy to take them from (%r)", name)
            return
        db = Database(db_path)
        try:
            copy = f"{db_path}.before-records-restore-{time.strftime('%Y%m%d-%H%M%S')}"
            db.backup(copy)
            os.remove(flag)
            added, back = db.restore_ranked_records(source)
        finally:
            db.close()
    except (OSError, sqlite3.Error):
        log.exception("ranked records NOT restored")
        return
    log.info("ranked Elo and records restored from %s: %d combined with what was played since, %d brought back; the "
             "database as it was is in %s", name, added, back, copy)


def recount_ranked_records_if_asked(db_path: str) -> None:
    """RECOUNT_RECORDS_FLAG beside the database: the next start recounts every ranked record's wins and losses as the
    sets won and lost in the set log (ranked records counted matches before 1.0.1), Elo untouched. The database is
    copied first, the file goes before anything changes, and the server starts whatever happens."""
    log = logging.getLogger("mk3d.server")
    flag = os.path.join(os.path.dirname(os.path.abspath(db_path)), RECOUNT_RECORDS_FLAG)
    if not os.path.exists(flag):
        return
    try:
        db = Database(db_path)
        try:
            copy = f"{db_path}.before-records-recount-{time.strftime('%Y%m%d-%H%M%S')}"
            db.backup(copy)
            os.remove(flag)
            changed = db.recount_ranked_records()
        finally:
            db.close()
    except (OSError, sqlite3.Error):
        log.exception("ranked records NOT recounted")
        return
    log.info("ranked records recounted as sets won and lost: %d changed; the database as it was is in %s", changed, copy)


async def serve(cfg: ServerConfig) -> None:
    server = Server(cfg)
    await server.start()
    try:
        await asyncio.Event().wait()
    finally:
        await server.stop()


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    handlers: list[logging.Handler] = [logging.StreamHandler(sys.stderr)]
    if args.log_file:
        handlers.append(logging.FileHandler(args.log_file, encoding="utf-8"))
    logging.basicConfig(level=getattr(logging, args.log_level), handlers=handlers,
                        format="%(asctime)s %(levelname)-7s %(message)s")
    cfg = config_from_args(args)
    if not cfg.plain and not (os.path.exists(cfg.certfile or "") and os.path.exists(cfg.keyfile or "")):
        print(f"No certificate at {cfg.certfile}.\nCreate one with:  python -m server.makecert --out-dir "
              f"{os.path.dirname(cfg.certfile or '.') or '.'}\n(or pass --cert/--key, or --plain for local tests)",
              file=sys.stderr)
        return 2
    reset_ranks_if_asked(cfg.db_path)
    restore_ranked_records_if_asked(cfg.db_path)
    recount_ranked_records_if_asked(cfg.db_path)
    try:
        asyncio.run(serve(cfg))
    except KeyboardInterrupt:
        logging.getLogger("mk3d.server").info("stopped")
    except OSError as exc:
        print(f"cannot start: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
