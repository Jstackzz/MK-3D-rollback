"""A tournament end to end on one PC (docs/PROTOCOL.md 1.15): two launchers, each with the player's real game, and
two scripted players (python -m server.tourbots) against a server that already runs. A's game creates the tournament
from its own TOURNAMENT menu, B's joins it with QUICK TOURNAMENT, the scripted players join by the code and leave
when it starts (they forfeit), so every match played is between the two real games. Both games are driven through
their debug monitors (<GAME>_MONITOR): the menus, the picks and the attacks.

    python tools/py/tournament_e2e.py --game mkd --port 8777 --fingerprint <fp> --work <folder> \
        [--launcher build/launcher/MK3DLauncher.exe] [--double] [--seconds 600]

Start the server first (tools\\host-server.ps1 -Data <folder> -Port 8777 -NoUpnp). On a PC someone uses, run it on a
hidden desktop. Everything it started is closed at its end. Exit code 0 when both games saw the tournament's results.
"""
import argparse
import json
import os
import socket
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ap = argparse.ArgumentParser()
ap.add_argument("--game", default="mkd")
ap.add_argument("--port", type=int, default=8777)
ap.add_argument("--fingerprint", required=True)
ap.add_argument("--work", required=True)
ap.add_argument("--launcher", default=str(ROOT / "build" / "launcher" / "MK3DLauncher.exe"))
ap.add_argument("--exe", default="")
ap.add_argument("--double", action="store_true")
ap.add_argument("--seconds", type=int, default=600)
args = ap.parse_args()
game, X = args.game, args.game.upper()
exe = args.exe or str(ROOT / "recomp" / game / "out" / "build" / "release" / f"{X}.exe")
work = Path(args.work)
t0 = time.time()


def say(*a):
    print("%6.1fs" % (time.time() - t0), *a, flush=True)


class Side:
    def __init__(self, name, n):
        self.name, self.dir, self.monitor_port = name, work / name, 47340 + n
        self.dir.mkdir(parents=True, exist_ok=True)
        (self.dir / "mk3d-launcher.ini").write_text(
            f"[server]\naddress=127.0.0.1:{args.port}\nfingerprint={args.fingerprint}\nauto_connect=true\n\n"
            f"[games]\n{game}\\exe={exe.replace(chr(92), '/')}\n\n"
            f"[online]\nregion=eu\nmax_ping=0\ndelay=2\ngame_port={args.port + 10 + n}\npick_in_game=true\n"
            "practice_while_waiting=false\nhide_ip=false\nmatch_sound=false\n\n[account]\nremember=false\n\n"
            "[display]\nmode=windowed\nresolution=960x720\nvolume_master=0\n\n"
            "[dev]\nudp_loopback=true\nudp_blocked=false\nbackground=true\n", encoding="ascii")
        env = dict(os.environ, MK3D_DEV_PASSWORD="e2e-password-123", QT_QPA_PLATFORM="offscreen",
                   MK3D_ONLINE_OPEN="1", SDL_ASSERT="always_ignore", MK3D_VOLUME_MASTER="0",
                   SDL_JOYSTICK_HIDAPI="0", SDL_XINPUT_ENABLED="0", SDL_JOYSTICK_WGI="0",
                   SDL_JOYSTICK_GAMEINPUT="0", SDL_JOYSTICK_RAWINPUT="0", SDL_JOYSTICK_DIRECTINPUT="0")
        env.update({f"{X}_MONITOR": str(self.monitor_port), f"{X}_PADS": "2", f"{X}_EVENT_LOG": "1"})
        self.user = f"e2e{name.upper()}{time.strftime('%H%M%S')}"
        self.p = subprocess.Popen([args.launcher, "--config", str(self.dir / "mk3d-launcher.ini"), "--user", self.user,
                                   "--register", "--play", game, "--game", game, "--mode", "kombat",
                                   "--character", "-"], env=env, creationflags=0x4000)
        self.sock, self.buf, self.last = None, b"", ""
        self.picking, self.since, self.picks = "", 0.0, 0

    def session(self):
        dirs = sorted((self.dir / "sessions").glob("*"), key=lambda d: d.stat().st_mtime) if (self.dir / "sessions").exists() else []
        return dirs[-1] if dirs else None

    def status(self):
        try:
            line = (self.session() / "status.txt").read_text().splitlines()[0]
        except (OSError, IndexError, TypeError):
            line = ""
        if line and line != self.last:
            self.last = line
            say(f"{self.name}: {line}")
        return line

    def ui(self):
        try:
            return json.loads((self.session() / "ui.json").read_text(encoding="utf-8"))
        except (OSError, ValueError, TypeError):
            return {}

    def side(self):
        """The port this player's presses go to in a match: the side they play (the game's log says it)."""
        try:
            log = (self.session() / "game.log").read_text(errors="replace")
            return int(log.rsplit("netplay: UDP", 1)[1].split("side", 1)[1].split(",")[0])
        except (OSError, TypeError, IndexError, ValueError):
            return 0

    def tour(self):
        t = self.ui().get("tournament")
        return t if isinstance(t, dict) else {}

    def pad(self, what, frames=8, wait=0.6, ports=(0,)):
        try:
            if self.sock is None:
                self.sock = socket.create_connection(("127.0.0.1", self.monitor_port), timeout=5)
            for port in ports:
                self.sock.sendall(f"pad {port} {what} {frames}\n".encode())
                while b"\n" not in self.buf:
                    self.buf += self.sock.recv(1 << 16)
                self.buf = self.buf.split(b"\n", 1)[1]
        except OSError as e:
            self.sock = None
            say(f"{self.name}: monitor: {e}")
        time.sleep(wait)


def until(what, cond, secs):
    t1 = time.time()
    while time.time() - t1 < secs:
        for s in sides:
            s.status()
        if cond():
            say(what, "after %.0f s" % (time.time() - t1))
            return True
        time.sleep(0.25)
    say("TIMEOUT:", what)
    return False


def first_action(s):
    acts = s.tour().get("actions") or [{}]
    return acts[0].get("key", "")


sides, bots, ok = [], None, False
try:
    a = Side("a", 0)
    sides.append(a)
    time.sleep(3)
    b = Side("b", 1)
    sides.append(b)
    signed = lambda s: s.status().startswith("ready") and (s.ui().get("account") or {}).get("state") == "signed_in" \
        and isinstance(s.ui().get("tournaments"), dict)
    if not until("both games at their online menu, signed in, TOURNAMENT offered", lambda: signed(a) and signed(b), 240):
        raise SystemExit(1)
    time.sleep(2)
    # A: TOURNAMENT > CREATE TOURNAMENT > (FORMAT) > ROUNDS best of 1 > CREATE
    for step in ["DOWN", "DOWN", "DOWN", "A", "DOWN", "A", "DOWN"] + (["RIGHT"] if args.double else []) + \
                ["DOWN", "LEFT", "DOWN", "DOWN", "A"]:
        a.pad(step)
    if not until("A's tournament is there", lambda: bool(a.tour().get("code")), 20):
        raise SystemExit(1)
    code = a.tour()["code"]
    say("tournament", code, "|", a.tour().get("kind"))
    # B: TOURNAMENT > QUICK TOURNAMENT
    for step in ["DOWN", "DOWN", "DOWN", "A"]:
        b.pad(step)
    until("B sees the list", lambda: bool((b.ui().get("tournaments") or {}).get("list")), 15)
    b.pad("A")
    if not until("B is in it", lambda: b.tour().get("code") == code, 20):
        raise SystemExit(1)
    bots = subprocess.Popen([sys.executable, "-m", "server.tourbots", "--port", str(args.port), "--fingerprint",
                             args.fingerprint, "--join", code, "--players", "2", "--leave-at-start", "--game", game],
                            cwd=str(ROOT), creationflags=0x4000)
    players = lambda s: sum(len(p.get("rows", [])) for p in s.tour().get("pages", []) if p.get("title", "").startswith("PLAYERS"))
    if not until("four players in A's room", lambda: players(a) >= 4, 30):
        raise SystemExit(1)
    say("A's room:", a.tour().get("text"), "| actions", [x.get("key") for x in a.tour().get("actions", [])])
    if first_action(a) != "start":
        raise SystemExit("A has no START TOURNAMENT")
    a.pad("A")
    if not until("the tournament runs", lambda: a.tour().get("state") == "running" and b.tour().get("state") == "running", 20):
        raise SystemExit(1)
    # the matches: READY when the room offers it, then the pick and the fight (A, X and Y in turns) until the game is
    # back in the room
    presses, n, said = ["A", "X", "Y", "X", "A", "Y"], 0, {}
    while time.time() - t0 < args.seconds:
        states = []
        for s in sides:
            st, t = s.status(), s.tour()
            states.append(t.get("state"))
            if t.get("text") and said.get(s.name) != t["text"]:
                said[s.name] = t["text"]
                say(f"{s.name} room: {t['text']}")
            if st.startswith("ready"):
                if t.get("state") == "running" and first_action(s) == "ready":
                    say(f"{s.name}: READY")
                    s.pad("A", wait=1.5)
            elif st.startswith("starting"):
                # the select screen: one A picks, a few seconds in (again much later if that one was too early);
                # nothing more is pressed while the game waits for the other player's pick
                if st != s.picking:
                    s.picking, s.since, s.picks = st, time.time(), 0
                wait = time.time() - s.since
                if (s.picks == 0 and wait > 4) or (s.picks == 1 and wait > 40):
                    s.picks += 1
                    s.pad("A", wait=0.05, ports=(s.side(),))
            elif st.startswith("in_match"):
                # in a match the monitor's pads are the game's two ports: this player's is the side they play (a
                # press on the other one is not the other player's and puts the two games out of step)
                s.pad(presses[n % len(presses)], frames=6, wait=0.05, ports=(s.side(),))
        n += 1
        if states == ["done", "done"]:
            ok = True
            break
        time.sleep(0.3)
    for s in sides:
        t = s.tour()
        say(f"{s.name} ({s.user}) final: {t.get('state')} | {t.get('text')}")
        for page in t.get("pages", []):
            say("   ", page.get("title"), [" / ".join(r.get("cells", [])) for r in page.get("rows", [])])
        say("    chat:", t.get("chat"))
    time.sleep(3)
finally:
    for s in sides:
        try:
            log = s.session() / "game.log"
            for line in log.read_text(errors="replace").splitlines():
                if any(k in line for k in ("DESYNC", "crash", "link: start", "leaving the match", "online: the menu")):
                    print(f"[{s.name}] {line}", flush=True)
        except (OSError, TypeError):
            pass
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(s.p.pid)], capture_output=True)
    if bots is not None and bots.poll() is None:
        bots.kill()
say("tournament e2e OK" if ok else "tournament e2e FAILED")
sys.exit(0 if ok else 1)
