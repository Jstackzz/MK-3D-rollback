"""The release every launcher must update to: the update file, the outdated reply, turning connected launchers away."""

from __future__ import annotations

import asyncio
import json
import os
from types import SimpleNamespace

import pytest
import pytest_asyncio

from server import protocol as P
from server.app import Server, ServerConfig
from server.client import Connection, ServerError
from server.matchmaking import MatchmakingConfig

from .conftest import PASSWORD, queue_msg

RELEASE = {
    "version": "0.1.8",
    "url": "https://github.com/Jstackzz/MK-3D-rollback/releases/download/v0.1.8/MK3D-Online-0.1.8-windows.zip",
    "sha256": "ab" * 32, "size": 96_000_000, "notes": "What is new.",
    "page": "https://github.com/Jstackzz/MK-3D-rollback/releases/tag/v0.1.8",
}


@pytest_asyncio.fixture
async def server(tmp_path, tls_files):
    cert, key, _ = tls_files
    cfg = ServerConfig(
        host="127.0.0.1", port=0, udp_port=0, db_path=str(tmp_path / "test.sqlite"), certfile=cert, keyfile=key,
        tick_seconds=0.05, update_check_interval=0.1, min_client="0.1.7", update_file=str(tmp_path / "update.json"),
        mm=MatchmakingConfig(allow_same_ip=True),
    )
    srv = Server(cfg)
    await srv.start()
    try:
        yield srv
    finally:
        await srv.stop()


def write_update(server: Server, content: str, stamp: int) -> None:
    """The update file, with its own modification time (two writes in one clock tick would look unchanged)."""
    path = server.cfg.update_file
    assert path
    with open(path, "w", encoding="utf-8") as f:
        f.write(content)
    os.utime(path, ns=(stamp * 1_000_000_000, stamp * 1_000_000_000))


async def launcher(server: Server, version: str) -> tuple[Connection, dict]:
    conn = Connection("127.0.0.1", server.tcp_port, fingerprint=server.fingerprint)
    welcome = await conn.connect(version=version)
    return conn, welcome


def test_parse_update_checks_every_field():
    assert P.parse_update(RELEASE) == RELEASE
    assert P.parse_update({k: v for k, v in RELEASE.items() if k not in ("notes", "page")})["page"] == P.RELEASES_PAGE
    local = P.parse_update({**RELEASE, "url": "http://127.0.0.1:8000/MK3D-Online-0.1.8-windows.zip"})
    assert local["url"].startswith("http://127.0.0.1")
    for bad in ({"version": "0.1.8-beta"}, {"url": "http://example.com/a.zip"}, {"url": "file:///C:/a.zip"},
                {"sha256": "AB" * 32}, {"sha256": "ab" * 31}, {"size": 0}, {"size": True}, {"notes": "x" * 2001},
                {"page": "javascript:alert(1)"}):
        with pytest.raises(ValueError):
            P.parse_update({**RELEASE, **bad})
    with pytest.raises(ValueError):
        P.parse_update([RELEASE])


async def test_every_release_is_required(server):
    """The owner, 2026-12-03: "make it so that every update is required, there are no optional updates". A release in
    the update file turns away an older launcher's hello, with the release to install (no restart with a new
    --min-client); no welcome offers one."""
    conn, welcome = await launcher(server, "0.1.7")
    assert "update" not in welcome and welcome["min_client"] == "0.1.7"  # no update file yet
    await conn.close()

    write_update(server, json.dumps(RELEASE), 1_800_000_000)
    older = Connection("127.0.0.1", server.tcp_port, fingerprint=server.fingerprint)
    with pytest.raises(ServerError) as exc:
        await older.connect(version="0.1.7")
    assert exc.value.code == "client_outdated" and exc.value.msg["min_client"] == "0.1.8"
    assert exc.value.msg["message"] == f"Update the launcher to 0.1.8 or newer: {RELEASE['page']}"
    assert exc.value.msg["update"] == RELEASE
    await older.close()
    current, welcome = await launcher(server, "0.1.8")
    assert "update" not in welcome and welcome["min_client"] == "0.1.8"
    await current.close()

    write_update(server, '{"version": "0.1.9"', 1_800_000_100)  # broken: ignored, --min-client alone
    conn, welcome = await launcher(server, "0.1.7")
    assert "update" not in welcome and welcome["min_client"] == "0.1.7"
    await conn.close()


async def test_outdated_launcher_gets_the_link_and_the_release(server):
    old = Connection("127.0.0.1", server.tcp_port, fingerprint=server.fingerprint)
    with pytest.raises(ServerError) as exc:
        await old.connect(version="0.1.6")
    assert exc.value.code == "client_outdated" and P.RELEASES_PAGE in exc.value.msg["message"]
    assert "update" not in exc.value.msg
    await old.close()

    write_update(server, json.dumps(RELEASE), 1_800_000_000)
    old = Connection("127.0.0.1", server.tcp_port, fingerprint=server.fingerprint)
    with pytest.raises(ServerError) as exc:
        await old.connect(version="0.1.6")
    # what a launcher before 0.1.7 shows, and what one with the updater installs
    assert exc.value.msg["message"] == f"Update the launcher to 0.1.8 or newer: {RELEASE['page']}"
    assert exc.value.msg["update"] == RELEASE
    await old.close()


async def test_a_release_announced_turns_connected_older_launchers_away(server):
    older, _ = await launcher(server, "0.1.7")
    current, _ = await launcher(server, "0.1.8")
    write_update(server, json.dumps(RELEASE), 1_800_000_000)
    turned = await older.expect("error", timeout=3)
    assert turned["code"] == "client_outdated" and turned["min_client"] == "0.1.8" and turned["update"] == RELEASE
    assert turned["message"] == f"Update the launcher to 0.1.8 or newer: {RELEASE['page']}"
    await asyncio.sleep(0.3)  # more ticks: no offer it could put off (an `update`), nothing to the launcher that has it
    assert older.closed and not older.take_all("update")
    assert not current.closed and not current.take_all("update") and not current.take_all("error")
    for c in (older, current):
        await c.close()


async def player(server: Server, name: str, version: str) -> Connection:
    conn = Connection("127.0.0.1", server.tcp_port, fingerprint=server.fingerprint)
    await conn.connect(version=version)
    await conn.register(name, PASSWORD)
    return conn


async def test_a_launcher_in_a_match_is_turned_away_once_it_is_over(server):
    """A release announced during a match (from its finding on) waits for it: leaving would spoil it."""
    a, b = await player(server, "Kitana", "0.1.7"), await player(server, "Jade", "0.1.7")
    for c in (a, b):
        await c.request(queue_msg())
    found = await a.expect("match_found")
    await b.expect("match_found")
    write_update(server, json.dumps(RELEASE), 1_800_000_000)
    await asyncio.sleep(0.5)  # several update checks and ticks
    assert not a.closed and not b.closed and not a.take_all("error") and not b.take_all("error")
    a.send({"type": "match_decline", "match": found["match"]})  # over: both search on, nothing of their own under way
    for c in (a, b):
        turned = await c.expect("error", timeout=3)
        assert turned["code"] == "client_outdated" and turned["update"] == RELEASE
        await c.close()


async def test_a_set_between_its_matches_is_not_cut(server):
    """Leaving a series or a ranked set between two of its matches loses it: the turn-away waits for its end too."""
    s = SimpleNamespace(match=None, account_id=7)
    assert server._free_to_update(s)
    server.series_of[7] = SimpleNamespace(state="between")
    try:  # no await in here: no tick runs with this stand-in series
        assert not server._free_to_update(s)
        server.series_of[7].state = "playing"
        assert not server._free_to_update(s)
        server.series_of[7].state = "over"
        assert server._free_to_update(s)
    finally:
        del server.series_of[7]
