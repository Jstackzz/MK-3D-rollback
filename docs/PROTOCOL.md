# MK3D Online protocol (v1)

This is the specification that `server/` (Python, asyncio) and `launcher/`
(Qt 6) implement, and that the game-side netplay in `recomp/<game>/src/game`
implements for its half of section 3. It is versioned by one integer,
`PROTO = 1`; any incompatible change bumps it.

Three links are involved:

```
 launcher A  -- TLS/TCP, NDJSON -->  server  <-- TLS/TCP, NDJSON --  launcher B
     |  ^          (section 1)        ^  |           (section 1)          |  ^
     |  +--- UDP hello / hello_ack ---+  +---- UDP hello / hello_ack -----+  |
     |                               (section 2)                             |
     +--------------- UDP punch + ping, then the game's own traffic ---------+
     |                                                                       |
  game A  <-- env + cmd.txt / status.txt -->  launcher A   (section 3)    game B
```

Games and modes (ids are used on every link):

| game id | title | online modes | offline |
|---|---|---|---|
| `mkda` | Mortal Kombat: Deadly Alliance | `kombat` | `practice` |
| `mkd` | Mortal Kombat: Deception | `kombat`, `chess`, `puzzle` | `practice` |
| `mka` | Mortal Kombat: Armageddon | `kombat`, `motor` | `practice` |

Display names and rosters live in `launcher/data/<game>.json`.

---

## 1. Client <-> server

### 1.1 Transport

- One TCP connection per launcher, TLS 1.2 or newer (the server prefers 1.3).
  Default port **7777**.
- The server uses a **self-signed certificate** (`python -m server.makecert`).
  The launcher does not use a CA: it pins the **SHA-256 fingerprint of the
  DER-encoded certificate** (64 hex digits; colons, spaces and case are
  ignored) and accepts the handshake only if the presented certificate
  matches. Host-name and chain errors are ignored when, and only when, the
  fingerprint matches. With no fingerprint configured the launcher shows the
  presented one and asks the user whether to trust it (stored afterwards:
  trust on first use).
- Framing: **newline-delimited JSON**. Every message is one JSON object encoded
  as UTF-8 on a single line terminated by `\n` (a preceding `\r` is
  tolerated). Maximum line length 16 384 bytes; the server closes connections
  that exceed it.
- Every object has a `"type"` string. Unknown fields are ignored by both sides
  (forward compatibility). Unknown types get `error{code:"unknown_type"}`.
- A request may carry `"id"` (any JSON scalar). The direct reply to that
  request, or the `error` it caused, echoes the same `"id"`. Unsolicited
  server messages carry no `id`.
- Keepalive: the client sends `ping` every 30 s; the server drops a connection
  that has sent nothing for 120 s.
- A development-only plain-TCP mode exists (`python -m server --plain`,
  launcher address `tcp://host:port`); never use it on the internet.

### 1.2 Errors

```json
{"type":"error","code":"bad_login","message":"Wrong name or password.","re":"login","id":7}
```

`re` names the request type that failed. Codes used in v1:

| code | meaning |
|---|---|
| `bad_json`, `too_long`, `unknown_type`, `bad_request` | malformed input (field missing or out of range) |
| `proto_mismatch`, `client_outdated` | reply to `hello`; the server then closes |
| `need_hello` | anything but `hello` before `welcome` |
| `not_logged_in` | the request needs an account |
| `bad_name`, `bad_password`, `name_taken` | `register` validation |
| `bad_login`, `bad_token`, `rate_limited` | `login` / `auth` |
| `logged_in_elsewhere` | the account logged in on another connection; this one is closed |
| `bad_game`, `bad_mode`, `bad_region` | unknown game, mode or region |
| `busy` | already queued, in a lobby or in a match |
| `no_such_match`, `no_such_lobby`, `lobby_full`, `bad_lobby_password`, `not_host`, `not_ready`, `not_in_lobby` | match / lobby requests |
| `update_needed` | a King of the Hill lobby asked of a launcher whose `hello` did not say it has them (1.10.2) |
| `rating_closed`, `rating_waiting`, `not_rater`, `already_rated` | `lobby_rate` (1.10.2) |
| `removed` | `lobby_join` or `lobby_invite_answer`: the host removed this player from that lobby (1.10.6) |
| `slow_down` | chat sent faster than the limit |
| `not_admin` | `admin_notice` from a normal account |
| `no_such_account` | `profile` for an unknown name |
| `idle`, `internal` | connection idle for 120 s (then closed); unexpected server error |

### 1.3 Session start and version check

```json
C: {"type":"hello","proto":1,"client":"mk3d-launcher","version":"0.1.0","os":"windows","features":["koth","players"]}
S: {"type":"welcome","proto":1,"server":"mk3d-server","version":"0.1.0","udp_port":7778,
    "motd":"Welcome!","online":12,"min_client":"0.1.0",
    "games":{"mkda":["kombat"],"mkd":["kombat","chess","puzzle"],"mka":["kombat","motor"]},
    "regions":["na","sa","eu","me","af","as","oc"],"direct_above_ms":100,
    "ranks":[{"title":"Beginner","from":null},{"title":"Learner","from":575},
             {"title":"Fighter","from":675}, ...,{"title":"MK God","from":2335}],
    "ranks_by_game":{"mkda":[{"title":"Beginner","from":null}, ...,{"title":"MK God Prime","from":2435}],
                     "mkd":[{"title":"Beginner","from":null}, ...,{"title":"MK God","from":2335}],
                     "mka":[...]},
    "rank_wins":[{"title":"Beginner","wins_to":3},{"title":"Fighter","wins_to":10}],
    "features":["koth","players"]}
```

- `features` (King of the Hill): what each side has beyond the protocol's
  start. A launcher lists what it can do in `hello` (one without it has none);
  the server lists what it has in `welcome`. `koth`: King of the Hill lobbies
  and their Respect Points (1.10.2). The launcher shows its King of the Hill
  box and the Leaderboard's Respect only when the server lists it. `players`:
  PLAYERS ONLINE, who is on and what they are doing, and each game's chat
  room (1.14). `tournament`: tournaments of 2 to 16 players (1.15); a
  launcher without it can neither create nor join one, and shows its
  TOURNAMENT entry only with a server that lists it. `duel`: private matches
  (1.10.4), the same way: a launcher without it neither sees nor joins one.
  `lobby_back` (2.0.26): the launcher says when its game is back in the lobby
  after a match (`lobby_back`, 1.10.2); the server waits for it before a
  King of the Hill rating opens, and counts a launcher without it as back a
  while after the match. `lobby_options`: the host changes a lobby's mode,
  rounds and King of the Hill between its matches (1.10.5); only in a lobby
  whose every member's launcher has it, and a launcher lets the host
  change them only with a server that lists it. `lobby_kick`: the host
  removes a member from the lobby (1.10.6), whatever that member's launcher;
  the host's launcher offers it only with a server that lists it.

- `proto` must equal the server's `PROTO`, else `error{code:"proto_mismatch"}`.
- `ranks` (0.1.21): the ranked titles by Elo, lowest first, each held from its
  `from` up to the next one's (the first, `null`, below the second's):
  Beginner below 575 (a new player starts at 475), Learner 575, Fighter 675,
  Expert 775, Warrior 875, Gladiator 975, Master 1075, Commander 1175,
  Grandmaster 1275, Warlord 1375, Chosen One 1475, Demi God 1575, God 1675,
  Elder God 1795, Titan 1915, Eldest God 2035, MK King 2135, MK Emperor 2235,
  MK God 2335: 100 Elo a rank, 120 from God to Eldest God (server/elo.py
  `RANKS`; these 16, each with its badge, replaced 0.1.21's 12 titles, and the
  three MK ranks came on top on 2026-12-02, named Mortal Kombat King, Emperor
  and God until 2026-12-03). In Deadly Alliance only, MK God Prime 2435 above
  them (2026-12-03, server/elo.py `ONLY_IN`): `ranks` is the ladder every game
  has, `ranks_by_game` (2026-12-03) each game's own (the games of the
  launcher's product), and every `title` the server sends is worked out on its
  game's ladder (a Deception record at 2475 Elo shows MK God, with no next
  title). Every ranked rating the server sends comes with its `title`
  (1.5, 1.7, 1.8, 1.9.1, 1.11), and so does every player in a lobby or a match,
  ranked or not (1.8 `match_go`, 1.10, 1.10.1); the launcher shows the ladder
  (its game's, from `ranks_by_game` where the server sends it) in tooltips, the next title on the Ranked page and each title's badge
  (launcher/data/ranks, by the title in lower case with dashes for spaces:
  `chosen-one.png`); the games show it beside the timer, above each player's
  health bar (2.1 `p1_rank`). A launcher or game without a title's picture
  shows no badge for it (1.0.22 and older with the Mortal Kombat ranks: the
  launcher shows the title by name).
- `rank_wins` (2026-12-02): the titles a ranked record's set wins hold it
  down to while they are few, lowest first: up to `wins_to` wins it shows at
  most that title, its Elo's title from `ranks` when that is lower (Beginner
  up to 3, so Beginner whatever the Elo; Fighter up to 10, so Learner or
  Beginner under 675 Elo: until 2026-12-04 Fighter whatever the Elo); above
  the last one, its Elo's title alone (server/elo.py `WINS_TITLES`,
  `title`). Every `title`
  the server sends follows it: profiles and leaderboards, `queued`, the
  opponent's in `match_found`, `match_go`'s `p1_title`/`p2_title`, lobbies and
  a set's `title_before`/`title_after` (the winner's after counts the set just
  won). Only the title shown: Elo, its changes and matchmaking go by the
  rating alone. Launchers before it ignore `rank_wins` and show the titles as
  sent.
- `direct_above_ms` (0.1.18): a match relayed only because a player hides their
  address tries a direct connection when its ping through the relay is over
  this (1.7 `relay`; 0: never), for the launcher's Settings to say.
- `version` is compared component-wise with `min_client` (server option
  `--min-client`, or the update file's release when that is newer: every
  release is required, 2026-12-03); older clients get
  `error{code:"client_outdated"}`, whose `message` ends with where to
  download the release (launchers before 0.1.7 show only the message). Both
  errors close the connection.
- **Updates** (0.1.7). The server's update file (`--update-file`, by default
  `update.json` beside the database; read again when it changes, a bad one is
  logged and ignored) names the latest release:

  ```json
  {"version":"0.1.8",
   "url":"https://github.com/Jstackzz/MK-3D-rollback/releases/download/v0.1.8/MK3D-Online-0.1.8-windows.zip",
   "sha256":"<the zip's, 64 lowercase hex>","size":96000000,"notes":"What is new, a few lines.",
   "page":"https://github.com/Jstackzz/MK-3D-rollback/releases/tag/v0.1.8"}
  ```

  Every release is required (2026-12-03): a client older than it is turned
  away at `hello` with the `client_outdated` error, which carries it as
  `update` (and `min_client`, its version). Once the file names a new
  release, each connected client older than it gets the same error and is
  disconnected within `update_check_interval` (10 s), or, while it has a
  match (from `match_found` on) or a series between its matches, once that
  is over. The server no longer sends `welcome.update` or an
  `{"type":"update", ...the same fields}` push to MK3D launchers (a launcher
  offers those as an update it may put off). `url` is `https://` (or `http://` to
  127.0.0.1 / localhost, for tests); the launcher checks the zip's size and
  SHA-256 against these before it installs anything (docs/LAUNCHER.md,
  Updates). `tools/deploy-server.ps1 -Release <zip>` writes the file.
- Regions: `na` North America, `sa` South America, `eu` Europe, `me` Middle
  East, `af` Africa, `as` Asia, `oc` Oceania.

### 1.4 Accounts

Names: 3-16 characters `[A-Za-z0-9_-]`, unique case-insensitively. Passwords:
6-128 characters. The server stores `scrypt$n$r$p$<salt hex>$<hash hex>`,
computed with `hashlib.scrypt(password, salt=<16 random bytes>, n=16384, r=8,
p=1, dklen=32)` and compared in constant time. Ten failed `login`/`auth`
attempts from one IP within 5 minutes give `rate_limited` until the window
has passed.

```json
C: {"type":"register","name":"Raijin","password":"..."}
C: {"type":"login","name":"Raijin","password":"..."}
C: {"type":"auth","token":"<64 hex>"}            (resume with a remembered token)
C: {"type":"logout"}                             (revokes the token server-side)
S: {"type":"account","name":"Raijin","token":"<64 hex>","token_expires":1767225600,
    "udp_token":"<32 hex>","admin":false,"profile":{"...":"as in 1.5"}}
S: {"type":"logged_out"}
```

- `register` logs the new account in (same `account` reply).
- `token` is a persistent login token (stored only as its SHA-256 on the
  server). The launcher keeps it when "remember me" is checked. It lasts 30
  days from its last use: every `auth` with it starts its 30 days again (the
  reply's `token_expires`), so it runs out only on a player who has not
  played for 30 days. Accounts themselves are never deleted.
- `udp_token` is a **per-connection session token** for the UDP rendezvous
  (section 2). It is not a login credential (it cannot be used with `auth`),
  so seeing it on the wire does not expose the account.
- Logging in on a second connection closes the first one with
  `error{code:"logged_in_elsewhere"}`.

### 1.5 Profile

```json
C: {"type":"profile"}                    (own profile; or {"type":"profile","name":"Raijin"})
S: {"type":"profile","name":"Raijin","created":1761300000,
    "stats":{"mkd":{"kombat":{"ranked":{"elo":832,"title":"Expert","wins":14,"losses":2,
                                       "next":{"title":"Warrior","elo":875}},
                              "casual":{"wins":10,"losses":7}}}}}
```

Stats exist per game per mode: ranked Elo (start 475, moved per set) with its
title (1.3 `ranks` and `rank_wins`, 0.1.21) and ranked wins/losses, which count
sets (1.9.1; since 1.0.1, matches before), and casual wins/losses, which count
matches. A mode never played ranked comes with its start (Elo 475, a Beginner,
0-0). `next` (2026-12-02): the next title up and what reaches it,
`{"title","elo"}` (that Elo), `{"title","wins"}` (that many set wins) or both;
`null` at the top. Under its wins' step title it is the Elo's next title (with
that Elo); held down by the step, the title the next step gives at its first
win count (past the last step, the Elo's own), or, when that is no higher, the
first title above the step's the Elo has yet to reach (with the Elo and the
wins): a new player's is Learner at 575 Elo and 4 wins (Fighter at 4 wins
until 2026-12-04). A mode where King of the Hill spectators rated the
player's wins has `"respect":{"points":26,"ratings":4}` too (1.10.2).

### 1.6 Online count and notices

```json
C: {"type":"online"}
S: {"type":"online","count":12,"connected":14,"queued":3,"playing":4,
    "queues":{"mkd/kombat/casual":2,"mkd/kombat/ranked":1},
    "games":{"mkd":{"playing":9,"searching":3,"matches":4,"lobbies":3},
             "mka":{"playing":0,"searching":0,"matches":0,"lobbies":0},"mkda":{...}},
    "searchers":[{"name":"Kitana","game":"mkd","queue":"mkd/kombat/casual"},...]}
S: {"type":"notice","text":"Server restarts in 10 minutes.","level":"warn"}
C: {"type":"admin_notice","text":"...","level":"info"}      (admins only, server --admins)
```

`count` = logged-in accounts, `connected` = open connections, `playing` =
players in matches past the accept step. `queues` counts the searches in each
queue (`<game>/<mode>/<casual|ranked>`, `/no-traps` after a Kasual search
without death traps, which meets the searches with them all the same). `games` (0.1.13) counts each game's players: `searching`,
in its `matches` (from `match_found` on, and between two matches of a series),
in its `lobbies` (spectators too), and `playing`, any of those, each player
once; the matchmaking pages show them. `searchers` (0.1.14) names who searches,
with the game and the queue, the longest waiting first (40 at most); the
matchmaking pages list them game by game. The server pushes `online` to every
connection when the numbers change, at most once per 2 s. `notice` is pushed
to everyone; `welcome.motd` carries the message of the day. `level` is
`info` or `warn`.

### 1.7 Matchmaking queue

```json
C: {"type":"queue_join","game":"mkd","mode":"kombat","ranked":false,"region":"eu",
    "max_ping":150,"strict":false,"character":"Scorpion","delay":2,"server_rtt":24,"relay":false,
    "link":"ethernet"}
S: {"type":"queued","game":"mkd","mode":"kombat","ranked":false,"region":"eu",
    "max_ping":150,"strict":false,"since":1761300000.5,"in_queue":3,"elo":1500,"title":"Fighter",
    "ping_widen":{"after":30.0,"every":15.0,"step":25,"cap":250}}
C: {"type":"queue_leave"}
S: {"type":"queue_left","reason":"left"}
```

- Ranked is `kombat` only (1.0.15, the server's `RANKED_MODES`): a ranked
  `queue_join` in `chess`, `puzzle` or `motor` gets `bad_mode`; Kasual takes
  them. In `puzzle` (and the lobby-only `sparring`; `PICK_IN_GAME_MODES`)
  `character` is ignored: both players pick on the game's select screen.
- `max_ping` is the highest acceptable round trip in ms; `0` means any. A
  search that finds nobody raises it (0.1.8; a `strict` one too since
  2026-12-04): after `after` seconds by `step` ms, again every `every`
  seconds, up to `cap` ms (never below the player's own). `queued.ping_widen`
  gives the rule (absent for `0`) so the launcher can show the raised limit;
  a match keeps the limit it was made with, its rematches too.
- `link` (optional, 0.1.8): the network this PC reaches the server through,
  `ethernet`, `wifi` or `other` (anything else is dropped); shown to the
  opponent with `match_found.connection`.
- `delay` is the player's preferred input delay in frames (0-4).
- `death_traps` (optional, default `true`) is whether the player wants the
  arenas' death traps (Deception, Armageddon). It keeps no one apart (1.0.8;
  before, a casual search met only the searches that chose the same): a
  casual match has death traps only when both searches asked for them.
  `in_queue` counts both choices' searches; the `online` counts name a search
  without them `<game>/<mode>/casual/no-traps`. A ranked match never has them.
- `server_rtt` (optional) is the client's last measured UDP round trip to the
  server in ms (section 2.2); the UDP hellos sent while queued update it. It
  orders otherwise equal ranked candidates, and for a match that would go
  through the relay (below) the sum of both players' figures is its expected
  ping: a pair above either player's `max_ping` is not offered a match.
- `relay` (optional, default `false`, 0.1.8): the player hides their IP
  address (the launcher's Settings, "Hide my IP address from opponents"). Any
  match with such a player goes through the server's relay (2.4) from the
  start, so neither player is ever sent the other's address; it costs ping for
  players far from the server. A ranked set or a casual series keeps the
  choice its first match was made with. Since 0.1.18 a match relayed only for
  that, whose ping through the relay is over the server's `direct_above_ms`
  (`welcome`, 100 by default, 0: never), tries a direct connection (section
  2.4, step 5 of 1.8): the two then learn each other's address.
- `hide_always` (optional, default `false`, 0.1.18; with `relay` alone): the
  player hides their address however high the relay's ping: a match with them
  is never tried directly (the launcher's "Even when the ping through the
  server is high").
- `character` is a roster id from the launcher data (e.g. `SubZero`); it may
  be empty or `-` for modes where the team is picked in the game (`chess`).
- One queue entry per account; joining again replaces the entry. A player in
  a lobby or a match gets `busy`. `queue_left.reason` is `left` or
  `removed` (its connection failed a found match: no UDP, no ping).
- **Casual pairing (first come, first served).** The queue is scanned in join
  order; each waiting player is paired with the earliest-joined compatible
  player. Compatible = same game and mode, both casual, different accounts,
  same region (or different regions once both have waited 20 s), and no
  cached ping for this pair above either player's
  `max_ping` (ping cache below; for a relayed pair with no measurement, the
  sum of their `server_rtt`).
- **Ranked pairing (Elo window).** The same rules plus an Elo window: a pair
  is allowed when `|elo_a - elo_b| <= min(window_a, window_b)`, with
  `window = 100 + 50 * floor(waited / 10 s)`, capped at 1100. `strict` (the
  STRICT RANKED QUEUE option, 2026-12-04) caps that player's window at 600
  instead (`MatchmakingConfig.elo_strict_max`): as a pair takes the tighter
  of its two windows, a strict player never meets anyone more than 600 Elo
  above or below, whichever of the two has it on, and the other player meets
  someone else. It is only about the Elo: before, it pinned the window at
  100, the region to the player's own and the max ping. In the side modes
  (`chess`, `puzzle`, `motor`, which few search) there is no window (1.0.8):
  any two ranked searches meet at once. So do the only two players searching
  a game's ranked queue (2026-12-15): with nobody else to wait for, neither
  the window nor the regions keep them apart. `strict` still caps the
  distance at 600 and each player's `max_ping` still holds, as does the 90 s
  two players are kept apart after one declined. Among the allowed
  partners of the longest-waiting player the server takes the smallest Elo
  difference, then the lowest estimated ping (sum of both players' UDP round
  trips to the server, a rough proxy), then the earliest join time. Ranked
  never pairs two connections from the same public IP (server option
  `--allow-same-ip` lifts this for LAN events and development).
- **Ping cache (measured ping).** Every `ping_report` stores the measured
  round trip for that pair of accounts for 10 minutes; a pair whose punch
  failed is stored as unreachable. The matchmaker skips cached pairs that are
  unreachable or above either player's `max_ping`. When a match is cancelled
  for a ping or punch reason, both players go back to the queue with their
  original join time.
- The matchmaker runs on every `queue_join` and once per second.

### 1.8 Match setup (queue and lobby matches)

```
 found --accept x2--> accepted --fresh UDP hello x2--> punching --ping_report x2--> playing --result x2--> done
   | decline / 15 s      | 10 s                           | fail / too slow / 15 s       | 120 s after the 1st report
   +------------------> cancelled <-----------------------+                              +--> unconfirmed
```

1. **Found.**
   ```json
   S: {"type":"match_found","match":"5f2c9a01d4e3","game":"mkd","mode":"kombat","ranked":false,
       "side":1,"accept_timeout":20,"accept_required":true,"lobby":null,"death_traps":true,
       "opponent":{"name":"Fujin","elo":null,"title":null,"region":"eu","character":"Raiden"},
       "opponent_title":"Fighter",
       "connection":{"link":"wifi","ping":42,"estimate":null,"measured":false}}
   ```
   In ranked, `opponent` is `null` until both have accepted (no dodging by
   name). `opponent_title` (2026-12-04, ranked too) is the other player's
   rank title, as `match_go`'s `p1_title`/`p2_title` (their Kombat rank in the
   side modes): the games' OPPONENT FOUND popup shows its badge at once.
   `connection` (0.1.8, ranked too) is the other player's: `link` from
   their search (`null` unknown), `ping` their round trip to the server
   (`server_rtt`), `estimate` the round trip between the two when the server
   knows it (`measured:true`: from their match within the ping cache's 10
   minutes; else, for a match through the relay, both ways to the server). Lobby matches have `accept_required:false` and `accept_timeout:0`
   (the players already readied up) and continue at step 3.
2. **Accept window: 15 s.**
   ```json
   C: {"type":"match_accept","match":"5f2c9a01d4e3"}
   C: {"type":"match_decline","match":"5f2c9a01d4e3"}
   ```
   A decline or a missing accept cancels the match. Both players go back in
   the queue with their original join time (`requeued:true`), the one who
   declined or did not answer too (2.0.0, `server/app.py` `_requeues`: only
   `queue_leave` ends a search), and those two are not matched with each
   other again for `apart_after_decline` (90 s). A player whose connection
   failed a match (`no_udp`, `ping_timeout`, ...) leaves the queue
   (`queue_left{reason:"removed"}`). The launcher that declined goes on
   searching; its Cancel sends the decline and then `queue_leave`.
3. **UDP endpoints.** On `match_found` the launcher binds its game UDP port
   and sends UDP `hello` packets (section 2) until `hello_ack` arrives. The
   server needs a hello from each side received after `match_found`; when
   both have accepted and both endpoints are known it sends:
   ```json
   S: {"type":"match_peer","match":"5f2c9a01d4e3","side":1,"key":"<32 hex>","punch_timeout":10,
       "same_nat":true,
       "peer":{"public":"203.0.113.7:7001","lan":"192.168.1.20:7001"},
       "opponent":{"name":"Fujin","elo":1488,"title":"Fighter","region":"eu","character":"Raiden"}}
   ```
   In ranked the opponent's `elo` (as they searched) and its `title` come with
   it (0.1.21; `null` in casual).
   No IP address is revealed before both players have accepted, and `lan`
   only to a player behind the same public address (`same_nat`; empty
   otherwise). A match with a player who hides their address (`relay` in
   `queue_join` or `lobby_ready`), or every match on a server run with
   `--relay-only`, skips this step: both get the relay's `match_peer` (step 5)
   at once and never learn each other's address. So does a match with a player
   whose hellos got no answer and who asked for the tunnel instead
   (`udp_tunnel`, section 2.4.1): that stands for their endpoint. If an
   endpoint is still missing 10 s after acceptance the match is cancelled
   (`no_udp`).
4. **Punch and measure** (section 2.3), then:
   ```json
   C: {"type":"ping_report","match":"5f2c9a01d4e3","ok":true,"rtt_ms":38,
       "remote":"203.0.113.7:7001","via":"public"}
   C: {"type":"ping_report","match":"5f2c9a01d4e3","ok":false,"rtt_ms":0}
   ```
5. **Go, relay or cancel.** When both reports are in:
   - (0.1.18) both `ok` through the relay for a match relayed only because a
     player hides their address (none with `hide_always`, nobody tunnelled),
     with the worse `rtt_ms` over `direct_above_ms`: the two try each other
     directly once: both get a direct `match_peer` (the other's endpoints, as
     in step 3) with `"direct_why":"relay_ping"`, `relay_rtt` (the ping through
     the relay) and `relay_mine` (true for a player who hides their address:
     theirs shows now), punch and report again. Faster than the relay by
     `direct_gain_ms` (20) or more: `match_go` direct. Otherwise, or with either
     `ok:false`: back through the relay, a relay `match_peer` again with
     `"back":true`, punch and report again (no second direct try);
   - either `ok:false`, the first time: the match moves to the server's relay
     (section 2.4): both get a second `match_peer` with `"relay":true` and
     empty `peer` endpoints, punch and ping through the server's UDP port, and
     report again (`via:"relay"`, `remote` = the server's UDP endpoint);
   - either `ok:false` again, or with the relay off (`--no-relay`):
     `match_cancelled{reason:"punch_failed"}`;
   - the worse `rtt_ms` above the smaller non-zero `max_ping` of the two:
     `match_cancelled{reason:"ping_too_high"}`;
   - otherwise both get `match_go`:
   ```json
   S: {"type":"match_go","match":"5f2c9a01d4e3","game":"mkd","mode":"kombat","ranked":false,
       "side":1,"remote":"203.0.113.7:7001","rtt_ms":38,"delay":2,"seed":2718281828,"rounds":3,
       "p1":"Scorpion","p2":"Raiden","p1_name":"Raijin","p2_name":"Fujin","p1_title":"Expert",
       "p2_title":"Fighter","lobby":null,"death_traps":true,"feed":false}
   ```
   `p1_title`, `p2_title`: each player's ranked title in the match's game and
   mode, in a casual or lobby match too (someone who never played it ranked:
   the starting one; 1.3 `ranks`), for the badges the games draw beside the
   timer (2.1 `p1_rank`). `delay` = the larger of both
   preferences, at least 1 in ranked. `seed` is
   a fresh 32-bit value. `death_traps`: the match's (1.7; a lobby's, 1.10).
   `feed`: a lobby match, whose spectators watch it from what both games write
   (1.10.1). Sides are random for queue matches; in a lobby the
   host is side 1. `remote` echoes the endpoint this side reported. A missing
   report 15 s after `match_peer` cancels with `ping_timeout`.
6. **Cancellation** at any step before `playing`:
   ```json
   S: {"type":"match_cancelled","match":"5f2c9a01d4e3","reason":"declined","requeued":true}
   ```
   Reasons: `declined`, `accept_timeout`, `no_udp`, `punch_failed`,
   `ping_too_high`, `ping_timeout`, `peer_left`. `requeued` tells this
   player whether they are back in the queue.
7. **Playing.** The launcher writes the `start` line (section 3) and may tell
   the server what the game does:
   `{"type":"match_state","match":"...","state":"in_match"}` (informational).

### 1.9 Result reporting

Both launchers report what their game wrote to `status.txt`:

```json
C: {"type":"result","match":"5f2c9a01d4e3","winner":1,"p1_rounds":2,"p2_rounds":1,"p1_char":"12.1","p2_char":"7.0"}
C: {"type":"result","match":"5f2c9a01d4e3","outcome":"desync","frame":1234}
C: {"type":"result","match":"5f2c9a01d4e3","outcome":"disconnected"}
C: {"type":"result","match":"5f2c9a01d4e3","outcome":"left","exit":"window closed","exit_code":0}
C: {"type":"result","match":"5f2c9a01d4e3","outcome":"sparring"}
C: {"type":"result","match":"5f2c9a01d4e3","outcome":"draw","p1_rounds":1,"p2_rounds":1,"p1_char":"12.1","p2_char":"7.0"}
S: {"type":"result_ack","match":"5f2c9a01d4e3"}
S: {"type":"match_result","match":"5f2c9a01d4e3","status":"agreed","winner":1,
    "p1_rounds":2,"p2_rounds":1,"ranked":true,"left":null,"left_side":null}
```

- **Agree** (same `winner`, `p1_rounds`, `p2_rounds`): status `agreed`; a
  casual match counts as a win and a loss (casual wins/losses), a ranked one
  counts in its set, whose end moves the ranked wins/losses (sets, since
  1.0.1) and Elo, not each match (1.9.1).
- `p1_char`/`p2_char` (optional, from the game's `result` line: its own
  character ids, absent in modes without fighters) are the match's fighters,
  from 0.1.21 with the costume they fought in after a dot (`12.1`: character
  12, the game's costume word 1). When both reports name the same ones, a
  ranked set's next match gives its winner that fighter and a casual rematch
  can start with them (1.9.1); they never decide the result, and a value the
  server does not take is ignored.
- **Disagree**: status `disputed`; nothing changes, both reports stay in the
  database and the server logs a `DISPUTE` line.
- **Desync or disconnect** reports: status `no_contest`; nothing changes;
  logged.
- **Draw**: a Kombat match online played to its end that nobody won. A drawn
  round (a double KO, or the time out with both fighters on the same health,
  untouched too) counts as a round won by both players; when both were one
  round from winning nobody gets it and one more round decides the match, and
  when that round is drawn too nobody wins the match (docs/PLAYING.md). The
  game's line says `draw=1` (`winner=0`, 3.4); the launcher reports the outcome
  `draw` with the rounds each player won and, optionally, the fighters
  (`p1_char`/`p2_char`, as in a result). Both reports `draw` with the same
  rounds: status `draw`, whose `match_result` has `p1_rounds`/`p2_rounds` and
  no `winner`. It counts for nobody: no casual or ranked record, no Elo, no
  set won, no King of the Hill crown and no Respect Points rating, no
  tournament winner; and it is not a match that did not count (1.9.1). Both
  players' games wait on the select screen as after an agreed match (`hold`,
  for both, in King of the Hill too), both choose on the after-match menu and
  both pick again. The server logs a `DRAW` line. Different rounds, or a
  result with a winner against it: `disputed`; a desync or a lost connection
  against it: `no_contest`.
- **Online Practice** (1.0.7, mode `sparring`): the game reports
  `sparring_over` once a player went back to the select screen (BACK), the
  launcher the outcome `sparring` (refused, `bad_request`, for any other
  mode's match); both such reports give status `practice`, which counts
  nothing anywhere.
- **Only one report** within 120 s of the first (20 s when it says the games
  lost each other: `disconnected` or `error`): status `unconfirmed`; nothing
  changes; logged.
- **Left**: a launcher reports `left` when its own game closed while the
  match ran (Alt+F4, a crash, its window closed, the game leaving by itself).
  The match ends for both at once: status `abandoned`, `left` / `left_side`
  naming that player. A player who sent no report and is gone from the server
  while the other's game lost them (`disconnected`) left it too. Optional (0.1.14),
  how the game ended, which the server logs with the match: `exit`, the
  launcher's word for it from the game's log (`crash`, `asked to leave N`,
  `shut down`, `relaunched`, `window closed`, `ended from outside`; up to 40
  characters), and `exit_code`, the process's exit code; a value it does not
  take is dropped. A game that ended before its match started also sends
  `lines`: its log's last 20 lines, after those where a game that never got to
  its hold point said where it stood (up to 40 more, launcher 1.0.16; 60 at
  most, 200 characters each), which the server logs (`LEFT_REPORT`). A ranked
  set is lost by the one who left, whatever its score (1.9.1), except before
  anything of it counted when their own game never took the match's start
  (`match_state` `in_match` never came from it): its first match, or one after
  matches that did not count (server after 1.0.15; before, its first match
  only); such a set ends void. A Kasual series offers the rematch again, the
  match counting for nobody. Two games that lost each other with neither at fault
  (`no_contest` with `disconnected` or `error`, `unconfirmed`) end a ranked
  set with no result; a Kasual series goes on the same way. A desync does not
  end a series.
- Lobby matches count as casual. After any final status the lobby returns to
  `open` and both players' `ready` flags are cleared.

### 1.9.1 Series: casual rematches, ranked sets

After a queue match (once its `match_result` went out) the two players are in
a series. Casual: another match whenever both want one, with the same fighters
or after both pick again, without end (0.1.14: matches that did not count
included); it ends only when a player leaves it or lets the time run out. Ranked: a set, won by the first to win 3 matches
(`need`; 2 before 0.1.21), each match's winner keeping their fighter for the next one; Elo moves once, when it ends,
and so do the two ranked records: a set won and a set lost, whatever its score (1.0.1; each match before). A
player is in one series at a time; searching again or creating/joining a lobby leaves it.

```json
S: {"type":"series","series":"8d01c3e2a9f4","game":"mkd","mode":"kombat","ranked":true,
    "state":"between","need":3,"played":1,"opponent":"Fujin","you":1,"them":0,
    "you_ready":false,"them_ready":false,"you_choice":"","them_choice":"",
    "same_fighters":true,"seconds_left":90,"keeps":"Raijin","opponent_elo":1500,
    "opponent_title":"Fighter"}
C: {"type":"series_ready","series":"8d01c3e2a9f4","ready":true,"choice":"rematch"}
S: {"type":"series_ack","series":"8d01c3e2a9f4"}
C: {"type":"series_ready","series":"8d01c3e2a9f4","ready":false}
S: {"type":"series_left","series":"8d01c3e2a9f4"}
S: {"type":"series","series":"8d01c3e2a9f4", ...,"state":"over","outcome":"won","winner":"Raijin",
    "left":null,"elo":{"Raijin":{"before":1500,"after":1516,"delta":16,"title_before":"Fighter",
                                 "title_after":"Fighter"},
                       "Fujin":{"before":1500,"after":1484,"delta":-16,"title_before":"Fighter",
                                "title_after":"Fighter"}}}
```

- **The after-match menu (2.0.0).** Between two matches both players choose
  on a menu in the game's own picture (3.3 `ask`): REMATCH, CHARACTER SELECT
  or MAIN MENU. REMATCH and CHARACTER SELECT are `series_ready` true with
  `choice` `rematch` or `select`; MAIN MENU is `series_ready` false (the
  player leaves the series; a ranked set with a match counted is lost). The
  next match starts once both are ready. `rematch` from both: the same two
  fighters again, `match_go` `p1`/`p2` name them as they just fought (with
  their costumes) and no select screen shows; when the games did not agree
  on the fighters the match goes to the select screen. `select` sends the
  match to the select screen: in `kombat` both pick in Kasual and in a
  ranked set the winner keeps their fighter (`_select_picks`); in the other
  modes both pick again. Who may ask for `select` is one rule, `server/app.py`
  `_may_select`: in Kasual either player, the winner too (from 2.0.0: the
  owner's rule; one `select` sends both to the select screen whatever the
  other took); in a ranked set the last match's loser only; either player
  after a match nobody lost. The series message tells each player theirs as `can_select`
  (the menu greys the item out otherwise), and a `select` from a player who
  may not ask counts as `rematch`. `you_choice` / `them_choice` show each
  player what the other took. A ranked player who does not answer in 15 s
  takes `rematch`; in Kasual the rematch time runs out and the series ends
  (`timeout`). No `choice` in `series_ready` is `rematch`. In Kasual a
  `select` from the loser wins over the winner's `rematch`, whichever came
  first.
- Who has a say at all is `_may_choose` (2.0.0): in a ranked set after a
  match someone lost, the loser alone; `can_choose` false tells the winner,
  whose menu greys REMATCH and CHARACTER SELECT (MAIN MENU still leaves and
  forfeits) and whose launcher sends `series_ready` (counted as `rematch`,
  "there") once its game is back at its hold point. Kasual: both.
- After a series is over (any outcome, MAIN MENU included) the launcher
  starts the same search again (its setting "Search again", on by default)
  until the player cancels it. With the player's own game and practice while
  searching On (2.0.9), its `queue_join` waits until that game's status says
  its practice fight is up (`ready at=practice fight=1`) or that the player
  stays on the searching panel (`ready panel=1`), 60 s at most: nobody is
  matched with a player still on their way back to practice.
- `match_result` carries `hold` (true or false, per player): this player's
  game waits on its character select screen for its next match (3.3 `hold`)
  rather than at its main menu. True for both players of an agreed `kombat`
  queue, series or lobby match; in King of the Hill with someone in line only
  for the winner (the loser watches next). After a draw (1.9): true for both,
  in King of the Hill too.
- `state`: `between` (the server waits for both players' `series_ready`),
  `playing` (a match of it runs), `over`. `you`/`them` count each player's
  agreed match wins in the series; `seconds_left` is the time left between
  matches: 60 s for a casual rematch, 90 s for a set's next match (the last
  match's ending plays first). The server sends the state to both players at
  every change, and to a player who logs in again in the middle of one.
- A launcher sends `series_ready` true once its game is back at its hold
  point: for a ranked set by itself, for a casual rematch when the player
  chose one. When both are ready the server starts the next match like a lobby
  match: `match_found` with `accept_required` false, `"series"` and the same
  sides, then the usual setup (1.8).
- In `kombat` (the server's `SELECT_SCREEN_MODES`, 0.1.18) every match of a
  series after the first goes back to the game's select screen (`match_go`
  `p1`/`p2` `-`), whatever `choice` says (the launcher has one button,
  REMATCH): in casual both players pick again there. In a ranked set (0.1.21)
  only the last counted match's loser does: its winner keeps the fighter both
  reports named for them (1.9 `p1_char`/`p2_char`, with its costume), which
  `match_go` gives their side (`"p1":"12.1","p2":"-"`) and the autopilot picks
  in both games; `keeps` names that player (`null`: both pick, as after a win
  without fighters both reports agreed on). A match that did not count (a
  desync) is played again the same way. After a draw (1.9) both pick again
  (`keeps` null) and neither player's agreed match wins move. `opponent_elo`
  and `opponent_title`: the other player's rating as they searched, in ranked
  (`null` in casual).
- `choice` (casual, other modes; default `rematch`): `rematch` plays the last
  match's fighters again when both choose it (`match_go` `p1`/`p2` are the
  game's character ids from both results, the autopilot picks them); `select`
  from either player sends both to the select screen (`p1`/`p2` `-`). Without
  fighters both reports agreed on (`same_fighters` false: a desync, a mode
  without fighters, an older launcher) a rematch uses the characters both
  queued with. `you_choice`/`them_choice` show what each chose once ready. A
  ranked set of another mode kept the characters both queued with (before
  1.0.15, when the side modes were ranked). Puzzle Kombat (1.0.15) has no
  `rematch` of fighters: every match after the first goes back to the select
  screen (`p1`/`p2` `-`, `same_fighters` false) whatever `choice` says.
- Once a series is over, a launcher searches again by itself with the search
  it came from (`cfg::searchAgain`, on unless the player turned it off), unless
  the player left the series themselves, let a Kasual rematch offer run out
  without taking it, or neither came back to a ranked set.
- `over` carries `outcome`:
  - `won`: a set's `winner` reached `need` wins. Elo update with `K = 32`,
    `E_a = 1 / (1 + 10^((R_b - R_a) / 400))`, `d = round(K * (S_a - E_a))`
    (half away from zero) for the winner `a`: `R_a' = R_a + max(2d, 16)`,
    `R_b' = R_b - d` (integer ratings, not zero-sum: a set won gains twice the
    change since 1.0.4, and never less than 16, half of an even set's 32, since
    the server after 1.0.15; it gained 0 from some 720 Elo above the loser);
    `elo` lists both players' change, with the title of the rating before and
    after (`title_before`, `title_after`).
  - `forfeit`: `left` left the set after at least one of its matches counted:
    `series_ready` false, its time ran out while the other was ready, the next
    match was cancelled on their side, or they searched or went to a lobby. They
    lose the set (Elo as for `won`, the other player winning), whatever the
    score: one match won and gone gains nothing.
  - `void`: a set where nothing counted yet was left, its two games lost each
    other, or 3 matches in a row did not count (a draw is not one of them: it
    was played to its end); no rating change.
  - `left` (casual: a player declined or went) and `timeout` (casual: no
    rematch in time; ranked: neither came back).
- A launcher that drops between two matches has 20 s to log in again before
  its time runs out. Ranked sets are logged in the `sets` table (outcome,
  winner, score, both ratings before and after).

### 1.10 Lobbies

A lobby has a 5-character code from `ABCDEFGHJKLMNPQRSTUVWXYZ23456789`, at
most two players and eight spectators, an optional password, and is always
casual in v1.

```json
C: {"type":"lobby_create","name":"Friday sets","game":"mkd","mode":"kombat",
    "password":"","rounds":3,"region":"eu","character":"Scorpion","death_traps":true,"koth":false}
C: {"type":"lobby_list","game":"mkd"}                          (game optional)
S: {"type":"lobbies","lobbies":[{"id":"K7WQ2","name":"Friday sets","host":"Raijin",
    "game":"mkd","mode":"kombat","region":"eu","players":1,"max_players":2,
    "spectators":0,"max_spectators":8,"locked":false,"state":"open","rounds":3,
    "death_traps":true,"koth":false,"in_line":0}]}
C: {"type":"lobby_join","lobby":"K7WQ2","password":"","character":"Kenshi","spectate":false}
C: {"type":"lobby_role","role":"spectator"}                    (or "player")
C: {"type":"lobby_leave"}
C: {"type":"lobby_chat","text":"gg"}
C: {"type":"lobby_character","character":"Kenshi"}
C: {"type":"lobby_ready","ready":true,"delay":2,"relay":false,"hide_always":false,"link":"wifi","server_rtt":31}
                                           (delay optional, 0-4; relay, link, server_rtt 0.1.8)
C: {"type":"lobby_start"}                       (host only: at once; launchers from 0.1.11 never send it)
C: {"type":"lobby_settings","rounds":5,"death_traps":false}    (host only; death_traps 0.1.8, the rest 1.10.5)
C: {"type":"lobby_kick","name":"Fujin"}                        (host only, 1.10.6)
S: {"type":"lobby","lobby":{"id":"K7WQ2","name":"Friday sets","host":"Raijin","game":"mkd",
    "mode":"kombat","region":"eu","rounds":3,"locked":false,"state":"open","match":null,"starts_in":2.4,
    "death_traps":true,"max_spectators":8,"koth":false,
    "members":[{"name":"Raijin","character":"Scorpion","ready":true,"host":true,"spectator":false,
                "title":"Grandmaster"},
               {"name":"Fujin","character":"Kenshi","ready":true,"host":false,"spectator":false,
                "title":"Fighter"},
               {"name":"Kitana","character":"","ready":false,"host":false,"spectator":true,
                "title":"Expert"}],
    "chat":[{"from":"Fujin","text":"gg","ts":1761300042.1}]}}
S: {"type":"lobby_chat","lobby":"K7WQ2","from":"Fujin","text":"gg","ts":1761300042.1}
S: {"type":"lobby_left","lobby":"K7WQ2"}
```

- `lobby_create`, `lobby_join` and `lobby_ready` may carry `link` and
  `server_rtt` (as in `queue_join`); the lobby state's members show them as
  `link` and `ping` (`null` unknown).
- Each member's `title`: their ranked title in the lobby's game and mode
  (someone who never played it ranked: the starting one; 1.3 `ranks`), whose
  badge the launcher shows by their name. Online Practice keeps no record of
  its own: its members (and its matches' `p1_title` / `p2_title`) show their
  title in the game's `kombat` (1.0.14; before, everyone showed the start), and
  so do the side modes, out of ranked since 1.0.15. A Puzzle Kombat lobby keeps
  no `character` for its members (`lobby_character` changes nothing): both pick
  in the game.
- A member whose connection drops (or is replaced by a new login of the same
  account) keeps their place for 60 s: when that account logs in again within
  it, the server puts it back in the lobby (a player's place if one is free,
  else a spectator's) and pushes the `lobby` state as after a join. Leaving
  with `lobby_leave` or `logout` gives the place up at once.
- The full `lobby` state is pushed to every member after any change; `chat`
  holds the last 30 messages. Chat text: 1-200 characters, at most one
  message per 0.5 s per player (`slow_down`).
- `lobby_create` and `lobby_join` reply with `lobby`; errors: `busy`,
  `no_such_lobby`, `lobby_full`, `bad_lobby_password`. `rounds` is 1, 3 or 5.
- Two players both ready start the lobby's match by themselves (0.1.11): the
  server counts down 3 s (`starts_in`, the seconds left, in every `lobby` state
  meanwhile; `null` otherwise), and anything that clears a `ready` (a player
  un-readying, a new character, a role or settings change) or takes a player
  away calls it off. Then the match flow of 1.8 starts at step 3 with the host
  as side 1 (when the host plays); the lobby `state` becomes `in_match` with
  `match` set. `lobby_start` (host only, `not_host`; two players both ready,
  `not_ready`) starts it at once, its reply that `lobby` state. Changing character clears
  your `ready` flag. `death_traps` (the host's, default `true`) is every
  lobby match's; `lobby_settings` changes it between matches (host only,
  `not_host`; not while a match is set up or runs, `busy`), which clears
  every member's `ready`. It changes `rounds`, `mode` and `koth` too (1.10.5).
- Spectators: `lobby_join` with `spectate:true` joins to watch (also while a
  match runs, and when both places to play are taken: a plain join then gets
  `lobby_full`). The game's own plain join (LOBBIES, JOIN BY CODE) that gets
  `lobby_full` is sent again by the launcher with `spectate:true`, the refusal
  not shown, as the game's list can be older than the lobby's last place
  taken (2.0.12; not King of the Hill, where that join waits in line).
  `lobby_role` moves a member between the two: to `player`
  needs a free place and no match running (`lobby_full`, `busy`), to
  `spectator` is refused to a player whose match is set up or runs (`busy`).
  Spectators neither ready (`not_player`) nor play. `lobby_character` is
  refused to a player whose match is set up or runs (`busy`); a spectator may
  change theirs meanwhile (King of the Hill: for their turn).
- If the host leaves, a player (else another member) becomes host, and a
  lobby named "<old host>'s lobby" (the launcher's default) is renamed
  "<new host>'s lobby" (0.1.11); an empty lobby is deleted. A member who disconnects leaves the lobby (and a player
  cancels a match that has not reached `playing`; a spectator does not).
- States: `open`, `full` (both places to play taken), `in_match`. `locked` =
  has a password.
- Lobby-only modes (1.0.7: Online Practice, `sparring`, every game): played in
  a lobby a friend joins by its code alone. `queue_join` refuses them
  (`bad_mode`), `lobby_list` leaves them out, and the lobby is for its two
  players: no spectators (`max_spectators` 0; a third `lobby_join`, watching
  or not, gets `lobby_full`, and `lobby_role` to `spectator` `bad_request`).
  Both players pick on the game's own select screen (their `character` is
  always empty), there are no death traps, and the players stay ready after
  each match, so the next one counts down by itself: a player who presses
  BACK in the game, or picks PLAYER SELECT (or MAIN MENU, QUIT GAME) in its
  pause menu, goes back to the select screen with the other. START pauses
  both games in the same frame there (1.0.14: the games let START into what
  they exchange in this mode only), and the pause menu, MOVES LIST included,
  runs alike on both from both players' input (Deception and Armageddon take
  only the pausing player's presses there, Deadly Alliance either's). It has no
  King of the Hill (`koth` with it: `bad_mode`).
- `koth`: a King of the Hill lobby (1.10.2), chosen with `lobby_create`, and
  turned on or off by the host between matches (1.10.5); the list's `in_line` counts the spectators who
  wait in line to play (also counted in `spectators`).

### 1.10.1 Spectators

Each player's game writes what a spectator's game needs to play the match
itself to its launcher (section 3.3, `feed`); the launchers pass it on to the
server, which keeps it for the match and passes it to the lobby's spectators,
whose launchers hand it to their games. Nothing of it goes between the two
players.

```json
C: {"type":"feed","match":"5f2c9a01d4e3","data":"<base64>"}       (a player's launcher, every 0.1 s)
S: {"type":"spectate","match":"5f2c9a01d4e3","lobby":"K7WQ2","game":"mkd","mode":"kombat",
    "seed":2718281828,"rounds":3,"death_traps":true,"p1":"Scorpion","p2":"-",
    "p1_name":"Raijin","p2_name":"Fujin","p1_title":"Expert","p2_title":"Fighter"}
S: {"type":"spectate_feed","match":"5f2c9a01d4e3","data":"<base64>"}
S: {"type":"spectate_end","match":"5f2c9a01d4e3","status":"agreed","winner":1,
    "p1_rounds":2,"p2_rounds":0}
```

- `data` is whole packets of the game's spectator feed, each after its
  little-endian `u16` length, at most ~9 KB a message. The packets are the
  netplay's (header `MKDR`, type, side, barrier number): `5` the player's pick
  on the select screen, `6` the game's READY words at the meeting point and
  its seed, `7` the player's own inputs (`u32 first, u8 n, n x (u32 buttons,
  u32 sticks)`), `8` the game's state checks, `9` the frame it left the match
  at. A player's launcher may send only its own side's packets
  (`bad_request` otherwise); feed for a match that is gone is dropped
  silently. A match's feed holds at most 8 MB.
- `spectate` goes to every spectator when a lobby match reaches `match_go`,
  and to a spectator who comes in while one runs, followed by everything the
  feed holds so far (batched, paced by the spectator's connection);
  `spectate_feed` then passes on each `feed` message as it comes.
- `spectate_end` goes out with the match's result (1.9). The feed is still
  passed on for 180 s after it: the match's end plays after the result, and
  spectators run behind the players.
- A spectator's game starts like a player's (`start` with `watch=1`, section
  3.3), takes both picks from the feed, meets both games' READY words where a
  player's game meets the other's, and plays every frame from both players'
  inputs, never predicting: a frame waits for both inputs, and once they ran
  out for 20 more. A game far behind (a spectator who came in late, 180
  frames or more) runs every frame unseen and unheard, as fast as its PC
  runs them, until it is within 30 frames: the match comes on where the
  players are (0.1.18; before, three frames of four unseen, a fast-forward).
  Its own checks are compared with the players'.

### 1.10.2 King of the Hill

A lobby created with `"koth":true`: two players fight, the winner stays on as
the king and plays the next match as side 1, the loser goes to the back of the
line and the first in line plays the king; when the king loses, the player who
beat them is the new king. Everyone else in the lobby watches, as a spectator
(1.10.1). After each match its spectators rate how the winner played, a whole
number from 0 to 10 each (0 since 2.0.10; a 0 is a rating that adds nothing),
and every rating adds that many Respect Points to the
winner's, in the lobby's game and mode. The matches are casual as every lobby
match (the Kasual record moves, Elo does not).

```json
S: {"type":"lobby","lobby":{"id":"K7WQ2", ..., "koth":true,"king":"Fujin","streak":2,
    "rating":{"match":"5f2c9a01d4e3","winner":"Fujin","loser":"Raijin","seconds":3.5,
              "raters":["Kitana","Sindel"],"rated":["Kitana"]},
    "rating_wait":null,
    "ready_by":82.0,
    "members":[{"name":"Raijin","spectator":true,"line":2,"respect":40, ...},
               {"name":"Fujin","spectator":false,"line":null,"respect":112, ...},
               {"name":"Kitana","spectator":false,"line":null,"respect":0, ...},
               {"name":"Sindel","spectator":true,"line":1,"respect":7, ...}], ...}}
C: {"type":"lobby_rate","match":"5f2c9a01d4e3","score":8}
S: {"type":"lobby_rated","match":"5f2c9a01d4e3","score":8,"winner":"Fujin"}
```

- The line: a `lobby_join` to play (`spectate:false`) while both places are
  taken or a match runs joins as a spectator at the end of the line; with a
  place free and nobody waiting it plays at once, as in any lobby. Each
  member's `line` is their place in it (1: next), `null` for the two players and
  for spectators who watch only (`lobby_join` with `spectate:true`).
  `lobby_role` `player` gets a spectator in line (playing at once when a place
  is free and nobody waits), `spectator` takes them out of it to watch only, or
  steps a player aside (not while their match is set up or runs, `busy`): the
  first in line takes the free place. A player who leaves (or whose connection
  drops) gives their place to the first in line at once, a king their crown;
  one back within the 60 s of 1.10 is put at the end of the line.
- After a match with a winner (1.9 `agreed`): `king` is the winner (`streak`
  their wins in a row), side 1 in the next match (with no king, the host when
  they play, as in any lobby). With someone in line the loser becomes a
  spectator at its end and the first in line plays; with nobody waiting the
  two play again. A match one player's game left (`abandoned`) is lost by that
  player and rated by nobody; one nobody won (a desync, a lost connection, a
  dispute, a draw) has the same two play again. The lobby says what happened in its
  chat, in lines with an empty `from`: who is king, who is next. Nothing about
  Respect Points goes in the chat (2.0.12; before, the king's line asked the
  spectators to rate, and a line gave the rating's sum when it closed).
- `rating`: open, for a match with a winner that had spectators, once everyone
  in the lobby is back in it (below), for 5 s (`seconds` left) or until every
  spectator of it still in the lobby has rated; `raters` are the lobby's
  spectators when the match ended, `rated` those who have. `lobby_rate`
  (`score` a whole number 0-10, else
  `bad_request`; 1-10 before 2.0.10, and a 2.0.9 launcher still sends 1-10)
  counts once: `not_rater` (the two players, or someone who did
  not watch it), `already_rated`, `rating_closed` (another match, or its time
  is up), `rating_waiting` (not open yet). Each rating is kept (table `ratings`) and added to the winner's
  Respect Points (table `respect`, points and how many ratings) as it comes,
  and the members' `respect` show it. The launcher adds no chat line of its
  own for `lobby_rated` or a refused rating either (2.0.12). The next match's 3-2-1
  countdown does not start while a rating is waiting or open (a host's
  `lobby_start` closes it).
- Everyone back first (2.0.26): the games still play a match's end when its
  result comes in (up to 30 s, the spectators' further behind), so the window
  does not run from the result. It opens once everyone who was in the lobby
  when the match ended, the two who played, the line and whoever watches only,
  is back in it, and until then the lobby's state has `rating` `null` and
  `rating_wait`: `{"match","winner","loser","waiting":[names still not
  back],"seconds":s}`, `s` the time left to the cap. The cap: 60 s after the
  match's result, when the window opens whoever is not back (a game that is
  stuck cannot hold the lobby up). Someone who leaves the lobby or whose
  connection drops is not waited for (one who logs in again within the grace
  is, as a member again); one who joins meanwhile is not (they are in the
  lobby already, and rate nothing they did not watch). When none of the
  spectators of the match is left in the lobby the rating ends at once. A
  match nobody watched has no rating and nothing to wait for.
- `lobby_back` (2.0.26; feature `lobby_back`, 1.3): `{"type":"lobby_back",
  "match":"5f2c9a01d4e3"}`, no reply. A launcher sends it for the match
  `rating_wait` names, once its game is back in the lobby (it shows no match
  and watches none, the launcher is idle again: the same moment its Ready
  comes on), at once when it is that already; a stale one (another match, no
  rating waiting, the window open, not one of those waited for) is ignored,
  and a lobby the sender has left answers `not_in_lobby`. A player's
  `lobby_ready` counts as back as well (a game that still shows the match
  cannot ready). A launcher without the feature (2.0.25 and before) cannot
  say: it counts as back 30 s after the match's result (`respect_legacy_back`),
  or when its player readies; a lobby of them gets the window 30 s after the
  result instead of at it, and sees no `rating` before then. Its launcher shows
  nothing of `rating_wait` (it ignores the field); the next match waits
  as before.
- `ready_by`: with someone in line and no match, the seconds the two players
  have left to ready (90 from when they became the two); one who has not by
  then goes to the back of the line (a king loses the crown) and the first in
  line plays instead. `null` when nobody waits.
- A launcher without `koth` in its `hello` (1.3) may only watch such a lobby:
  creating one, joining it to play and `lobby_role` `player` get
  `update_needed`.

### 1.10.3 Invites (2.0.18)

```json
C: {"type":"lobby_invitable","id":4}
S: {"type":"lobby_invitable","id":4,"lobby":"Q7K2M",
    "players":[{"name":"Kenshi","title":"Expert","invited":false}]}
C: {"type":"lobby_invite","name":"Kenshi","id":5}
S: {"type":"lobby_invite_sent","id":5,"invite":"3f9a01c2d4","name":"Kenshi","seconds":45}
S: {"type":"lobby_invited","invite":"3f9a01c2d4","from":"Raiden","title":"Master","lobby":"Q7K2M",
    "name":"Raiden's lobby","game":"mkd","mode":"kombat","koth":false,"seconds":45}       (to Kenshi)
C: {"type":"lobby_invite_answer","invite":"3f9a01c2d4","accept":true,"character":"","link":"ethernet",
    "server_rtt":38,"id":2}                                                              (Kenshi)
S: {"type":"lobby","id":2,"lobby":{...}}                                                 (as lobby_join's)
S: {"type":"lobby_invite_result","invite":"3f9a01c2d4","name":"Kenshi","result":"accepted"}  (to the host)
S: {"type":"lobby_invite_gone","invite":"3f9a01c2d4","reason":"expired"}               (to the invited)
```

A lobby's host invites a player who is free in the lobby's game. All four need
a login; the server announces `invite` in `welcome.features` and invites only
launchers whose `hello` has it (a 2.0.17 launcher is never listed, never sent
`lobby_invited`).

- `lobby_invitable` (the host only, else `not_host`; outside a lobby
  `not_in_lobby`): the players who can be invited now, by name, each with
  their Kombat rank in the lobby's game (`title`, as PLAYERS ONLINE has it)
  and whether this lobby's invite to them is open (`invited`). A player can be
  invited when signed in to the same app with a launcher that has `invite`,
  their PLAYERS ONLINE status (1.14) is `game` and its game is the lobby's:
  their game is open (`presence` `playing`; the launcher alone does not
  count), and they are in no lobby or tournament, no match or set between two
  matches, no search.
- `lobby_invite` `name` (any case): `lobby_invited` goes to that player and
  `lobby_invite_sent` answers the host. Refused: `not_host`,
  `no_such_player` (not signed in), `not_invitable` (its message says why:
  in a lobby, in a match, searching, their game not open, another game, an
  older launcher), `invite_open` (an invite to them is open already, from
  this lobby or another: one at a time), `slow_down` (the lobby has
  `invites_open` (4) unanswered, or this host's last invite to them was
  declined or ran out less than `invite_again_after` (30 s) ago).
- An invite is open for `seconds` (`invite_seconds`, 45). It is over when
  answered, when it runs out, when the player is no longer free (a search, a
  lobby, a match, their game closed, signed out), and when the lobby is gone
  or has another host: the player's launcher gets `lobby_invite_gone`
  (`reason` `expired`, `busy`, `lobby_gone`) unless they answered it
  themselves, and the host `lobby_invite_result` (`result` `accepted`,
  `declined`, `expired`, `busy`, `full`) while they are still its host.
- `lobby_invite_answer` `invite`, `accept`: false answers
  `lobby_invite_closed`; true joins the lobby as `lobby_join` does (its
  `character`, `link`, `server_rtt`; the reply is the lobby's state) without
  its password: a place to play when one is free, in King of the Hill the line
  when both are taken, and a plain lobby whose two places are taken is watched.
  Refused: `no_such_invite` (over), `no_such_lobby` (gone), `busy` (no longer
  free), `lobby_full` (no room even to watch, an Online Practice lobby with its
  two: "<host>'s lobby is full now.").

### 1.10.4 Private matches (2.0.23)

```json
C: {"type":"lobby_create","name":"Raiden's match","game":"mkda","mode":"kombat","rounds":3,
    "duel":true,"private":true,"death_traps":true}
S: {"type":"lobby","lobby":{"id":"Q7K2M", ...,"duel":true,"private":true,"max_spectators":0}}
```

A lobby made with `duel` is a private match's room: its two players alone, one
on one, and its matches are a casual series' (1.9.1), so the score goes on
from match to match and the after-match menu is Kasual's. Both sides need the
feature `duel` (1.3). Everything of 1.10 holds but for:

- `lobby_create`: `duel` (default false) with `mode` `kombat` (any other, or
  `koth`: `bad_mode`); `private` true keeps it off the list, where only its
  code or an invite (1.10.3) finds it. No `password` (one sent is dropped) and
  no spectators (`max_spectators` 0). A launcher without the feature gets
  `update_needed`, as it does when it joins one by its code; `lobby_list`
  leaves every one of them out for it.
- A third player gets `lobby_full`, watching or not; `lobby_role` to
  `spectator` is refused. Once it has its two players no invite goes out, and
  an open one ends as `full`. `lobby_invited` carries `duel`.
- The first match starts as a lobby's: both `lobby_ready`, the countdown.
  After it the server starts a series of the two (`series` messages with
  `lobby` set to the room's code, `ranked` false): REMATCH, CHARACTER SELECT
  and MAIN MENU, its 60 s, its score and its `match_found` are a Kasual
  series' (`match_found` carries `lobby` and `series`). The lobby's `state` is
  `in_match` from the first match until the series is over, also between two
  matches.
- MAIN MENU (`series_ready` false), `lobby_leave` or `logout` ends the series
  (`outcome` `left`) and takes that player out of the room (`lobby_left`); the
  other stays in it, its host from then on, with the score as a line of the
  chat ("Fujin left. The score: Raiden 2, Fujin 1."), and can invite someone
  else. When the time runs out (`timeout`) both are in the room again, not
  ready, and the next match starts a new score. A connection that drops keeps
  its place and its series for the 60 s of 1.10.
- A first match that does not come to an end because a player's game closed
  starts no series.

### 1.10.5 Lobby options (feature `lobby_options`)

```json
C: {"type":"lobby_settings","mode":"chess","rounds":5,"koth":true,"death_traps":false,"id":7}
S: {"type":"lobby_chat","lobby":"K7WQ2","from":"","ts":1761300042.1,
    "text":"The host changed the lobby: Chess Kombat, best of 5, King of the Hill on, death traps off. Everyone watching is in line to play."}
S: {"type":"lobby","id":7,"lobby":{"id":"K7WQ2","mode":"chess","rounds":5,"koth":true, ...}}
```

The host changes the lobby without making a new one.

- Every field may be left out (it stays as it is). Each is checked as
  `lobby_create` checks it: `rounds` 1, 3 or 5 (`bad_request`), a `mode` the
  lobby's game has (`bad_mode`), `koth` and `death_traps` true or false
  (`bad_request`). One that is refused refuses the message: nothing of it is
  done.
- The host only (`not_host`), and only between matches: `busy` while a match is
  set up or runs, and from a private match's first match until its series is
  over (its `state` is `in_match` all that time).
- A change clears every member's `ready` (which calls a countdown off), says
  what changed in the lobby's chat (a line with an empty `from`), and sends the
  new `lobby` state to every member, spectators too. The values the lobby has
  already change nothing: the state goes out, everyone stays ready.
- `mode`: every member's `character` is empty after it (another roster). Online
  Practice is a room of its own: a lobby does not become one, nor one a lobby
  (`bad_mode`), and its rounds stay 1, without death traps.
- A private match (1.10.4) keeps its own rules: `koth` true, or a `mode` other
  than `kombat`, gets `bad_mode`. Its `rounds` change until its first match, and
  again once its series is over.
- `koth` turned on: the two players keep their places, there is no king yet,
  and everyone watching is in line, in the order they came to the lobby; a
  place that is free goes to the first of them. One who only wants to watch
  leaves the line (`lobby_role` `spectator`). With someone in line the two
  players have their `ready_by` as ever.
- `koth` turned off: the two players keep their places; king, streak, line and
  `ready_by` are gone, those who waited watch, and take a free place with
  `lobby_role` `player` as in any lobby.
- Either way a rating that waits or is open (`rating_wait`, `rating`) closes;
  the points given stay. After a `mode` change it stays open, and its points
  count in the mode the match was played in.
- `mode`, `rounds` or `koth` with a member whose launcher lacks the feature:
  `update_needed`, the message naming them (such a launcher takes them as fixed
  for the lobby's life). `death_traps` alone changes with any launcher, as
  before. A launcher without the feature may join a lobby at any time.

### 1.10.6 Removing a player (feature `lobby_kick`)

```json
C: {"type":"lobby_kick","name":"Fujin","id":8}
S: {"type":"lobby_kicked","id":8,"lobby":"K7WQ2","name":"Fujin"}              (to the host)
S: {"type":"lobby_left","lobby":"K7WQ2","reason":"removed",
    "message":"The host removed you from the lobby."}                         (to the one removed)
S: {"type":"lobby_chat","lobby":"K7WQ2","from":"","ts":1761300042.1,
    "text":"Fujin was removed by the host."}                                  (to everyone left)
```

The host takes a member out of the lobby: a player, one in King of the Hill's
line, or one who watches.

- The host only (`not_host`). `name` is a member's (capitals do not matter;
  `no_such_player` when nobody in the lobby has it), and not the host's own
  (`bad_request`).
- At any time, a match under way too: it goes as that member's `lobby_leave`
  would at that moment. A match being set up is called off (`match_cancelled`
  `peer_left`), one that runs ends as their launcher reports it left (1.9), a
  private match's series ends with `left` naming them, King of the Hill's crown,
  streak and line go on without them. Everyone left gets the new `lobby` state.
- They cannot come back: `lobby_join` to that lobby, to play or to watch, gets
  `removed` ("The host removed you from this lobby.") for as long as the lobby
  exists, whoever hosts it. The server keeps it by account, in memory. An invite
  its host sends them afterwards (`lobby_invite`, 1.10.3) lifts it; one from
  before the removal does not. Other lobbies are open to them.
- `lobby_left` has `reason` and `message` only then, never after a player's own
  `lobby_leave`. A launcher without the feature takes the `lobby_left` as ever
  and gets the same words in an `error` after it (`code` `removed`, `re`
  `lobby_leave`), which it shows.

### 1.11 Leaderboard

```json
C: {"type":"leaderboard","game":"mkd","mode":"kombat","limit":100,"offset":0,"by":"elo"}
S: {"type":"leaderboard","game":"mkd","mode":"kombat","by":"elo","total":57,
    "rows":[{"rank":1,"name":"Raijin","elo":1712,"title":"Master","wins":40,"losses":12,"respect":40}],
    "me":{"rank":9,"elo":1580,"title":"Warrior","wins":8,"losses":3,"respect":0}}
C: {"type":"leaderboard","game":"mkd","mode":"kombat","by":"respect"}
S: {"type":"leaderboard","game":"mkd","mode":"kombat","by":"respect","total":12,
    "rows":[{"rank":1,"name":"Fujin","respect":112,"ratings":14,"elo":1600,"title":"Demi God",
             "wins":9,"losses":4}],
    "me":{"rank":5,"name":"Sindel","respect":7,"ratings":1,"elo":475,"title":"Beginner","wins":0,"losses":0}}
```

`by` (default `elo`; else `bad_request`): `elo` lists the accounts with at
least one ranked game in that game and mode (`kombat` only since 1.0.15: a side
mode's gets `bad_mode`, and profiles no longer carry a side mode's `ranked`
record, which stays in the database), ordered by Elo, then wins, then
name, each with the title of their Elo (1.3 `ranks`); `respect` lists every
account with Respect Points there (1.10.2), the most first, then the fewer
`ratings` that gave them, then name, each with their ranked record (or the
start of one: Elo 475, 0-0). Every row and `me` carry the player's `respect`
there. `limit` at most 200. `me` is present when the asking account is on that
board.

### 1.12 Keepalive and disconnects

```json
C: {"type":"ping"}      S: {"type":"pong","t":1761300050.0}
```

Closing the connection leaves queues and lobbies, cancels matches that have
not reached `playing` (`peer_left` for the other side, who is requeued when
the match came from the queue), and keeps `playing` matches open for the
other side's result report.

### 1.13 Crash reports (0.1.12)

```json
C: {"type":"crash_report","game":"mka","code":"C0000005",
    "where":"MKA.exe+1A2B3C on a game thread","during":"Playing"}
S: {"type":"crash_ack"}
```

A launcher whose game crashed says so: the game, the exit code (hex), where
(the game log's crash line after its code: a module and an offset, and the
thread; from 0.1.14 an abort, code `C0000409`, also lists in brackets the calls
that led to it: `MKD.exe+1459A4 (MKD.exe+147ABC MKD.dll+5F21C) on a game
thread`) and what was going on (the match phase, `single player`, `practice`,
`preparing`, `local test`). The server logs it with the player's name
(`CRASH <name> <game> (launcher <version>) during <what>: <code> <where>`) and
keeps nothing; plain printable text only (`bad_request`), at most 20 a session
(more are dropped without a word).

### 1.13.1 Desync reports (0.1.15)

```json
C: {"type":"desync_report","game":"mkd","match":"7658cd7bfcd7","frame":30,
    "lines":["[    0.004] CPU: AMD Ryzen 7 9800X3D 8-Core Processor (16 threads)", "...",
             "[   28.425] netplay: arena 4, costumes 1 and 0",
             "[   29.000] error: netplay: DESYNC at frame 30 (ours 1234ABCD/00000001, theirs 5678EF00/00000001)",
             "Game files: 587 files, 4050117929 bytes, names and sizes 3017906901d6341d"]}
S: {"type":"desync_ack"}
```

A launcher whose match went out of step (its game's `desync` status, after the
`result` with outcome `desync`) sends what its game logged of it: from the log's
start, Windows, the processor and the game's executable (`default.xbe` and its
SHA-1); from the match's start (the link's `start` line), the picks, the setup
both games agreed on (or the lines saying it differs) and the failed check (the
per-second stats left out; 36 lines at most); last, the game's extracted files:
how many, how large, and a hash of their names and sizes (a modded or reduced
copy of the disc differs there). IP addresses and user folders are taken out.
The server logs each line with the player's name (`DESYNC_REPORT <name> |
<line>`, after a line naming the game, launcher version, match and frame), so
both players' reports of a match stand side by side, and keeps nothing: at most
40 lines of 200 printable characters (else `bad_request`), 10 reports a session.
From 0.1.24 the failed check's lines are followed by the blocks it covered as
short hashes (`netplay: frame 3300 block 1 at 002E9704, pieces 0-29: ...`: each
block's 64-byte pieces, 16 bits a piece, pointers left out as the check leaves
them): the pieces that differ between the two players' reports are where the
games parted.

From 1.0.2 a game checks every 30th frame once both players' real inputs before
it are in (before, only a frame that happened to run on real inputs alone was
checked, so at a high ping two games that had parted could play on for seconds),
and after a failed check the two games swap their records of it over the
netplay connection (DETAIL packets, `recomp/common/src/mk3d/netplay.cpp`): each
frame's state hash since the check before, then the piece hashes of the first
frame whose state differs. Each game then logs `netplay: desync detail: ...`
lines: the first frame the two states differ at, both players' inputs of the
four frames before it, what each fighter did then (DA: character, move script
and command, state; Deception and Armageddon: character, state, attack phase,
the routine its task runs), this PC's MXCSR (the emulated SSE math follows the
host's) and display, and `netplay: differs at <frame>, block <n> +<offset>:
<16 words>` for every piece the other game's hashes disagree with (12 at most),
so the server's log holds both players' words side by side. The desync status
waits for that, 2 s at most; with an older game on the other side the piece
hashes come as before. The report keeps every line from the failed check's on
(28 at most) and fills the rest of its 36 with the match's first lines; the
game files' line adds `contents <hash>`, every file's bytes hashed once in the
background (`game-files-<game>.txt` beside the launcher keeps each file's hash,
size and time), or `contents not hashed yet`.

From 1.0.12 a check is compared only once neither game is loading (each CHECK
carries its game's loading flag): while a game still loads, what it creates as
its files arrive differs for a moment between two games in step (Deadly
Alliance's load-time objects of each fighter, the health bars still filling),
and matches had ended as a desync at frame 0. The random numbers were already
compared that way; a real parting shows at the first check after the load.

### 1.13.2 F3 reports (0.1.18)

```json
C: {"type":"report_file","report":"0123456789abcdef","game":"mkd","name":"final.jpg",
    "part":0,"parts":3,"data":"<base64>"}
C: {"type":"report_file","report":"0123456789abcdef","game":"mkd","name":"frame.txt",
    "part":0,"parts":1,"data":"<base64>","zlib":true}
C: {"type":"report_done","report":"0123456789abcdef"}
S: {"type":"report_saved","report":"0123456789abcdef","files":25}
```

A player who sees something drawn wrong presses F3 in the game: the runtime
saves what it drew (the frame's draws `frame.txt`, its picture `final.bmp`,
the next 20 frames' pictures `next_00.bmp` .. `next_19.bmp` and the textures it
used `tex_*.bmp`) under the session's `captures` folder, and the game shows a
line saying so. The launcher (`ReportSender`) finds the new capture in a running
game's session once its last picture is saved (or 15 s on), and sends it: the
pictures as JPEG, the textures as PNG (smallest first, 4 MB at most), the draws,
the end of the game's log (256 KB, IP addresses and user folders taken out)
and `info.txt` (launcher version, game, session, display settings) compressed
(`zlib`: as Qt's qCompress makes it, a big-endian length then zlib). Each file
goes in parts of at most 16,000 base64 characters, in order, two parts every
0.1 s so the match's own messages pass; `report_done` ends it. The server
writes each file once its last part is in, into
`<reports_dir>/<day>/<time>-<player>-<game>-<report>` (`reports` beside the
database), and logs `REPORT <name> <game> (launcher <version>): <n> files,
<KB> KB, in <folder>`. Limits: 3 reports a connection, 12 MB and 160 files a
report, names `[A-Za-z0-9_-]{1,40}` with `.jpg`, `.png`, `.txt` or `.log`, 4 GB
of reports on disk (`too_many`, `too_large`, `unavailable`, `bad_request`).

### 1.14 PLAYERS ONLINE

```json
C: {"type":"presence","game":"mkda","playing":""}
C: {"type":"players_open","game":"mkda"}
S: {"type":"players","game":"mkda","count":3,
    "players":[{"name":"Kenshi","status":"launcher","title":"Beginner"},
               {"name":"MKTomBrady","status":"searching_ranked","title":"Expert"},
               {"name":"Mavado","status":"kasual_match","title":"Fighter"}],
    "elsewhere":{"mkd":2,"mka":0},
    "chat":[{"from":"Kenshi","text":"anyone up for sets?","ts":1764822000.5}],"chat_max":200}
C: {"type":"players_chat","text":"search kasual, I'll find you"}
S: {"type":"players_chat","game":"mkda","from":"Mavado","text":"search kasual, I'll find you","ts":1764822010.1}
C: {"type":"players_close"}
```

Each game has a PLAYERS ONLINE screen in the launcher: its signed-in players
with what each is doing, and the game's chat room. All but `presence` need a
login.

- `presence` (no reply unless it carries an `id`: `presence_ok`): the game the
  launcher shows (`game`, its home's chosen game) and the game open on this PC
  (`playing`, "" none). Either may be left out. The launcher sends it after
  each login and whenever either changes.
- A player's **status**, the first that holds: `lobby` (in a lobby, a
  spectator too), `ranked_match` / `kasual_match` (from `match_found` on, and
  between two matches of a series), `searching_ranked` / `searching_kasual`,
  `game` (their game is open), `launcher`. A game's list has the players whose
  lobby, match, set or search is in it, else whose open game is it, else whose
  launcher shows it (a game played in becomes the one shown until the launcher
  says another); a launcher that never sent `presence` is in every game's
  list. Sorted by name, 200 at most; `count` is how many, `elsewhere` how many
  are in each of the app's other games. `title` is the player's Kombat rank in
  the game. Names, statuses and ranks only: never an address.
- `players_open` puts the connection in the game's room (one room at a time:
  another game's `players_open` moves it) and answers with the list and the
  room's last 50 lines (`chat`). From then on the server pushes `players`
  (without `chat`) whenever the list changes, at most every 2 s, and every
  line said in the room, until `players_close`, a logout or the connection's
  end.
- `players_chat` says a line to everyone in the sender's room (the sender
  gets it back, with the request's `id`). The text is as typed, not filtered:
  only made one line (control and direction-changing characters out, runs of
  spaces one space) and cut to `CHAT_MAX` (200) characters. At most one line
  every 0.5 s and 5 in any 10 s, else `slow_down`; nothing left after the
  clean-up is `bad_request`, no room `not_in_room`, an unknown game
  `bad_game`. Lines are kept in memory only (the last 50 a room), never in the
  database or the log.

### 1.15 Tournaments

A tournament is the server's own: its bracket lives in the server
(`server/tournament.py`, `server/tournaments.py`), so it goes on whoever
leaves, its creator too. Both sides need the `tournament` feature (1.3).
Tournaments are Kombat only, one game each, kept in memory like lobbies (a
server restart ends them: install a server only when none runs). Their matches
change no Elo and no ranked record; like every lobby match they count in the
Kasual record. There are no rewards.

```
C: {"type":"tournament_create","game":"mkd","size":8,"double":false,"rounds":3,"password":"","name":"..."}
C: {"type":"tournament_list","game":"mkd"}
S: {"type":"tournaments","tournaments":[{"id":"K7WQ2","name":"Fujin's tournament","host":"Fujin","game":"mkd",
     "size":8,"players":5,"double":false,"rounds":3,"locked":false,"state":"open"}]}
C: {"type":"tournament_join","tournament":"K7WQ2","password":""}
C: {"type":"tournament_quick","game":"mkd"}
C: {"type":"tournament_start"}            C: {"type":"tournament_shuffle"}
C: {"type":"tournament_ready","ready":true,"delay":2,"relay":false,"hide_always":false,"link":"ethernet","server_rtt":31}
C: {"type":"tournament_chat","text":"gl"}
C: {"type":"tournament_watch","match":"W1.2"}      ("" stops)
C: {"type":"tournament_leave"}
S: {"type":"tournament","tournament":{...}}        (to every member, at every change)
S: {"type":"tournament_chat","tournament":"K7WQ2","from":"Fujin","text":"gl","ts":1761300042.1}
S: {"type":"tournament_watching","tournament":"K7WQ2","match":"W1.2"}
S: {"type":"tournament_left","tournament":"K7WQ2","reason":"left"}     (or "closed")
```

- **Creating.** `size`, the most it holds, 2 to 16 (default 16; launchers
  since 2.0.46 always ask for 16, older ones for 8 or 16); `double` false
  (single elimination) or true
  (double); `rounds` 1, 3 or 5 (default 3); a `password` makes it private
  (listed as `locked`). Its `id` is a 5-letter code from the lobbies'
  alphabet. `tournament_quick` joins the open public tournament of the game
  that is nearest to full (`no_tournament` when there is none). One who is in
  a queue, a lobby, a match or a tournament gets `busy`; a launcher without
  the feature `update_needed`. Other errors: `no_such_tournament`,
  `tournament_full`, `tournament_started`, `bad_password`, `not_host`,
  `not_enough`, `not_in_tournament`, `no_match`.
- **The draw.** A player who joins lands on a place in the draw by chance;
  the creator may `tournament_shuffle` it while the tournament is `open`. It
  starts when the creator sends `tournament_start` with at least 2 players
  (`min_players`; 4 before 2.0.46), or by itself when it is full. The
  bracket is the smallest of 4, 8 and 16 that holds the players (two or
  three are drawn into a bracket of 4); the empty places are
  byes, which go to the first places of the draw. When the creator leaves an
  open tournament, the next member may start and shuffle it.
- **The bracket.** `matches` lists every bracket match in order: `id`
  (`W<round>.<n>` winners bracket, `L<round>.<n>` losers bracket, `GF` the
  grand final, `GF2` its reset), `bracket`, `round`, `round_name`
  ("Quarterfinals", "Losers Round 2", "Grand Final"), `a` and `b` (a name,
  `""` a bye, `null` not known yet), `state` (`waiting`, `ready`, `playing`,
  `done`, `skipped`), `winner`, `score` (rounds won by `a` and `b`), `how`
  (`played`, `bye`, `forfeit`), `match` (the server's match id while it is
  played), `ready` (the two players' ready), `ready_in` and `starts_in`
  (seconds). Double elimination: a winners bracket loser drops into the losers
  bracket; the losers bracket's winner meets the winners bracket's in `GF`,
  and when they win it both have lost once and `GF2` decides (`skipped`
  otherwise).
- **A bracket match.** Once it has its two players (`ready`), each sends
  `tournament_ready` within `ready_in` seconds (90: a game may still be
  playing the last match's end). With both ready it counts down (`starts_in`,
  3 s) and starts as a lobby match does (1.8): `match_found` with
  `accept_required` false, `"lobby"` and `"tournament"` the tournament's id
  and `"round"` its round's name, then `match_peer`, `match_go` (with `feed`
  true, death traps off) and both games' `result` (1.9). Its `match_result`
  never holds the select screen (`hold` false): the games go back to their
  menu, where the room is. Matches whose players are free run at the same
  time.
- **How a match ends.** Agreed: the winner goes on. One player's game closed
  during it (`abandoned`): the other goes on by forfeit. Not ready in time:
  the one who was not forfeits; neither ready: both are out and whoever would
  have met the winner walks over. A match that did not count (the games
  parted, they do not agree, it never connected) is played again, at most
  twice more (`tournament_retries`); after that the player it failed on
  forfeits, or both are out when that is nobody or both. A draw (1.9, nobody
  won the match) is played again as often as it takes, with no try used.
- **Leaving and dropped connections.** `tournament_leave` takes a player out
  for good: out of an open tournament's draw; in a running one their match
  goes to the other player and they are a bye wherever they come up later
  (they stay in its lists, `out` true). A player whose connection drops keeps
  their place for 60 s (`here` false) and gets the tournament again at their
  next login; after that they are out as if they had left. Nobody leaving ends
  a tournament for the others; one whose every member has gone closes.
- **Watching.** A member with no match of their own to play may
  `tournament_watch` a match being played, by its bracket id: they get
  `spectate` (with `"lobby"` the tournament's id), `spectate_feed` and
  `spectate_end` as a lobby's spectator does (1.10.1). `""` stops.
- **The chat.** `tournament_chat` as `lobby_chat` (200 characters, one line
  every 0.5 s). Lines with an empty `from` are the tournament's own:
  "Kenshi joined (3 of 8).", "Quarterfinals: Raiden VS Kitana.", "Raiden beat
  Kitana 2-1 (Quarterfinals).", "Raiden advanced: Kitana forfeited
  (Semifinals).", "Raiden wins the tournament!". The state carries the last 50.
- **The end.** With the bracket decided the tournament is `done`: `results`
  lists `{place, name}`, the best first; players who went out in the same
  round share a place (two 3rds and four 5ths in a single elimination; 3rd,
  4th, two 5ths and two 7ths in a double). Each member carries its `place`
  from then on (while it runs, `eliminated` says who is out). The room stays 10 minutes (`closes_in`), then everyone gets
  `tournament_left` with `closed`.
- `members`: `name`, `host` (the creator, or who has their rights now),
  `here`, `out`, `ready`, `ping`, `link`, `title`, `place`, `eliminated`, `match` (the
  bracket match they are to play or play).

---

## 2. NAT traversal: UDP rendezvous

### 2.1 Server endpoint

The server listens on one UDP port (default **7778**) next to its TCP port.
Datagrams are single JSON objects, UTF-8, at most 512 bytes. The server never
answers a datagram that does not carry a valid token, so it cannot be used
as a reflector, and it never answers with more bytes than it received
(clients always include `lan` and `t`, which keeps the hello larger than the
answer).

### 2.2 Punch hello

Sent by the launcher **from the game UDP port** (the port the game binds
later, default 7001), so the NAT mapping the server observes is the one the
game will use:

```json
L->S: {"type":"hello","token":"<udp_token>","match":"5f2c9a01d4e3","lan":"192.168.1.20:7001","t":123456,"rtt":24}
S->L: {"type":"hello_ack","public":"203.0.113.7:7001","t":123456}
```

- `token` is `account.udp_token` of this connection; `match` is optional
  (empty while queued). `lan` is the launcher's LAN address (the local address
  of its TCP connection) with the game port. `t` is echoed so the client can
  measure its round trip to the server; the client sends it in later
  `queue_join` messages as `server_rtt`, and as `rtt` (optional, 0.1.8) in
  its next hellos, which update a waiting search's `server_rtt` (1.7).
- The server records the packet's source address as the client's **public
  endpoint** and the `lan` field as its **LAN endpoint**.
- Clients send a hello when they join a queue, every 15 s while queued (keeps
  the NAT mapping and the round-trip figure fresh), and every 250 ms after
  `match_found` until `hello_ack` arrives (giving up after 4 s: then the
  match goes through the tunnel, 2.4.1).
- The launcher binds the game port on all interfaces, so a player across the
  internet reaches it even when the server runs on the same PC; one-PC tests
  set `[dev] udp_loopback=true` to stay on 127.0.0.1.
- A peer endpoint at a loopback address, or a private one while this launcher
  reaches the server at a public address, belongs to a player on the server's
  own network: the launcher punches it at the server's address with the
  peer's port instead.
- `match_peer` (1.8 step 3) carries the other side's `public` and `lan`
  endpoints. `same_nat:true` means both public IPs are equal; then the LAN
  endpoint is the one expected to work (many routers do not hairpin). Only
  then is `lan` sent at all.

### 2.3 Peer punch and ping

Both launchers, still on the game port, send to **both** candidate endpoints
of the peer every 100 ms until one answers, for at most `punch_timeout`
seconds:

```json
{"type":"punch","match":"5f2c9a01d4e3","key":"<32 hex>","side":1}
{"type":"punch_ack","match":"5f2c9a01d4e3","key":"<32 hex>","side":2}
```

- Packets whose `match` or `key` do not match the current `match_peer` are
  ignored. A `punch` is always answered with `punch_ack` to its source
  address. The first candidate that answers with `punch_ack` is the working
  endpoint (`via` = `lan` or `public`). A `punch` from an address that is not
  a candidate (the peer's router chose another public port) becomes a
  candidate too.
- Then 5 pings, 100 ms apart, to the working endpoint:
  `{"type":"ping","match":"...","key":"...","seq":n,"t":<ms>}`, answered with
  `{"type":"pong",...}` carrying the same `seq` and `t`. `rtt_ms` = median of
  the answered pings; at least 3 must come back.
- The launcher keeps answering the peer's punches and pings until it gets
  `match_go` or `match_cancelled`.
- The result goes to the server as `ping_report` (1.8 step 4); `ok` is
  `false` when no candidate answered or fewer than 3 pings came back.
- After `match_go` the launcher closes its socket and writes the `start` line
  at once; the game binds the same port and should start sending within a
  second, so the NAT mappings opened by the punch stay alive.

### 2.4 Relay

When the direct punch fails, when a player hides their address (`relay`,
1.7), or when the server runs with `--relay-only`, the server's UDP port
carries the match. The server joins the two endpoints their
hellos came from; from then on every datagram from one of them that is not a
`hello` goes to the other one byte for byte: the launchers' `punch` / `ping`
JSON while measuring, then the games' packets. Each launcher punches the
server's UDP endpoint (the one its hellos go to, the only candidate,
`via:"relay"`), and after `match_go` its game sends to it from the same port,
so the router keeps the mapping the hellos opened.

- Only the two endpoints of a match in `punching` or `playing` are joined; a
  packet is never answered with more bytes than it had; each endpoint may send
  `relay_rate` packets a second (400, bursts of 800); a datagram over 1472
  bytes is dropped.
- The route ends 60 s after the match is done or cancelled: the games report
  the result at the round that decides the match and play its end (the
  finisher, a fatality, the winner's pose) through the relay after it, for up
  to 30 s before their launchers park them. It used to end after 15 s, which
  cut a fatality off: both games stood still until that park.
- The server logs each relayed match and the packets that went each way.
- `match_peer` with `relay` says why (0.1.18): `relay_why` is `hidden` (a
  player hides their address; `relay_mine` true for that player), `tunnel`,
  `unreachable` (the punch failed) or `relay_only`. The launchers tell their
  players when a hidden address is why: two players far from the server (in
  Virginia) get far more ping through it than directly (two in the UK about
  180 ms instead of about 25). Since 0.1.17 almost every relayed match was
  relayed for that reason (705 of 736), not for a failed punch (29).
- A match relayed only for a hidden address whose ping through the relay is
  over `direct_above_ms` (0.1.18, `--direct-above-ms`, 100 by default) tries a
  direct connection once (1.8, step 5); the relay's routes linger meanwhile,
  and a way back (`"back":true` in the relay's `match_peer`) makes them again.

### 2.4.1 Tunnel (0.1.12)

A PC whose UDP never reaches the server (a firewall, a VPN or a network that
blocks it: its hellos get no `hello_ack`) plays through the relay over its TCP
connection instead:

```json
C: {"type":"udp_tunnel","match":"5f2c9a01d4e3"}
S: {"type":"match_peer","match":"5f2c9a01d4e3","side":1,"key":"<32 hex>","punch_timeout":10,
    "same_nat":false,"relay":true,"tunnel":true,"peer":{"public":"","lan":""},"opponent":{...}}
C: {"type":"tunnel","data":"<base64 of one datagram>"}
S: {"type":"tunnel","data":"<base64 of one datagram>"}
```

- The launcher asks when the match's hellos got no answer within 4 s, or at
  once while its last hello went unanswered (a search's, a match's); a hello
  answered again ends that. Only before `match_peer`: later the server keeps
  the way it chose. The match then goes through the relay (2.4) with this
  player's end on the connection: their `match_peer` says `"tunnel":true`
  (the other player's `false`, a plain relayed match for them).
- The launcher opens a UDP port on 127.0.0.1 that stands in for the relay
  (`launcher/src/TunnelBridge.cpp`): every datagram the game port sends to it
  goes to the server as `tunnel`, and every `tunnel` from the server goes to
  the game port from it. The launcher punches and pings it as the relay's
  endpoint (`via:"tunnel"`, `remote` = that port), so `match_go` gives the
  game that port as its peer, and the game, at a loopback peer, binds
  127.0.0.1.
- The server treats a `tunnel` as a datagram from that player's end of the
  relay: the same route, rate and size limits; what goes to a tunnelled player
  goes as `tunnel` on their connection (by account: a connection that drops
  and comes back gets the rest). `tunnel` is never answered: one without a
  route (the match is over) or with bad data is dropped.
- TCP carries every packet in order, so a lost segment holds the ones after it
  until it is sent again: a tunnelled match has the odd hitch where UDP would
  just lose a packet, and rollback hides most of it. The launcher's connection
  sends at once (`TCP_NODELAY`).

### 2.5 Port mapping

The launcher opens the game UDP port on the router (UPnP Internet Gateway
Device: SSDP discovery, the device description, `AddPortMapping` with a 1 h
lease, renewed every 20 min, permanent on routers that refuse leases) unless
Settings turns it off (`online/upnp`). A router whose own address is private
or carrier-grade NAT (100.64/10) cannot be opened from outside; the launcher
says so and leaves the match to punching and the relay. The server does the
same for its TCP and UDP ports with `--upnp` (a server on a home PC).

### 2.6 Out of scope

- NAT-PMP / PCP port mapping (UPnP only).
- IPv6: the server and launcher use IPv4 only.

---

## 3. Launcher <-> game process

The launcher owns the game process. There is no socket between them, only
environment variables and two small text files in a per-session folder.

### 3.1 Environment

| variable | value |
|---|---|
| `MK3D_NET` | `1`: launcher-controlled; boot to the hold point and follow `cmd.txt`. From 1.0.13 Deception and Armageddon also lay out 16:9 whatever the screen's shape (the runtime's `widescreen_always`, patch 0051; a narrower screen shows the picture between bars above and below): both games of a match must lay out alike |
| `MK3D_GAME` | `mkda`, `mkd` or `mka` |
| `MK3D_SESSION_DIR` | absolute path of the per-session folder |
| `MK3D_CMD` | `<session>\cmd.txt` |
| `MK3D_STATUS` | `<session>\status.txt` |
| `MK3D_INSTANCE` | `1` normally; `1` and `2` for the two instances of a local test |
| `MK3D_LOG` | `<session>\game.log`: the game writes its log there (each game's `GameInfo::init`, `mk3d::link::ApplyLauncherDisplay`) instead of its `logs` folder |
| `MK3D_DISPLAY` | `windowed`, `borderless` or `fullscreen` |
| `MK3D_RESOLUTION` | `desktop` (the monitor's own) or e.g. `1920x1080`; a window at `desktop`, or one too large for the screen, is as large as fits on it with its frame (the same shape) |
| `MK3D_VSYNC` | `0` or `1` |
| `MK3D_ADAPTIVE_SYNC` | `0` or `1`: with v-sync, a G-SYNC or FreeSync monitor: the swap chain allows tearing, which such a monitor needs to follow the game (and which a driver set to force v-sync off uses too); `0`: nothing makes a frame tear while v-sync is on (runtime patch 0028) |
| `MK3D_DISPLAY_FILE` | the launcher's `display.txt` (beside its settings file): the display settings again, as `key=value` lines (`mode`, `resolution`, `vsync`, `adaptive_sync`, `stretch_4x3`, `brightness`; `frame_data` too until 2.0.1, which a game still takes), replaced whole (3.2) at every change; see below |
| `XBE_CONTROLS` | the launcher's `controls.toml`: what keys and controller buttons press (runtime patch 0016) |
| `MK3D_TRAINING` | `1`, a plain game (no `MK3D_NET`) for practice while a search waits: the autopilot goes to practice's character select and hands it to the player (port 0 picks both fighters; only player 1 takes part) |
| `<GAME>_NET_LOG` | with `MK3D_NET=1`, unless already set: `<session>\net-{match}.log`, every online match's frames (both players' inputs, the state checks; `{match}` becomes the match id) |

The display variables (Settings, *Display*) override what the game's
`settings.toml` says (`mk3d::link::ApplyLauncherDisplay`, the games'
`GameInfo::init`); a game started by hand keeps its `settings.toml` alone. A
game started with `MK3D_DISPLAY_FILE` reads that file again whenever it changes
(every 0.5 s it looks), so a game that stays up between matches follows the
Settings page: v-sync, *G-SYNC or FreeSync*, brightness, the picture's stretch
(`stretch_4x3`, all three games: over the whole window, else each game's own
shape between bars) and frame data at once (a v-sync choice that changes whether frames may tear makes
a new swap chain), the window's mode and size the next time the game's window
is the foreground window, so a change made in the launcher never pulls the game
over it or switches the display's mode behind it.

With `MK3D_NET=1` a game reports a controller on port 2 whether one is plugged
in or not (each game's `pads.cpp`): the autopilot picks player 2 there, and
online the other player's inputs play it. Without it the game stops after the
picks with "controller disconnected" on port 2.

The working directory is the folder of the game executable. The launcher
creates one session folder per game process
(`<launcher dir>\sessions\<game>-<yyyyMMdd-hhmmss>-<instance>`, the newest 30
kept) and puts game processes into a job object that kills them when the
launcher exits.

### 3.2 File rules (both files)

- ASCII, `\n` terminated (`\r\n` tolerated), no BOM. `cmd.txt` is one line.
  `status.txt` may carry further `key=value` lines after the first one
  (informational, for example `ping=38` or `rollback=2`); the launcher
  interprets only the first line.
- **Atomic replacement**: write `<file>.tmp` in the same folder, close it, then
  `MoveFileExW(tmp, file, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`.
  If the replace fails because a reader holds the file open, retry every 5 ms
  for up to 1 s. Readers open with
  `FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE`.
- Line grammar: a verb (or state) followed by space-separated `key=value`
  tokens. Values contain no spaces (`[A-Za-z0-9_.:-]`); unknown keys are
  ignored; keys may come in any order.

### 3.3 `cmd.txt` (launcher -> game)

The game polls for `cmd.txt` at least every 100 ms. It **claims** a command by
renaming `cmd.txt` to `cmd.txt.taken` (replacing an older one), then reads and
executes it. Claim-by-rename means a command written while the game reads
can never be lost. The launcher writes a new command only after the previous
one was taken, or after 2 s; a newer untaken command replaces the older one
(latest wins).

| command | meaning |
|---|---|
| `start game=mkd mode=kombat side=1 local_port=7001 remote=1.2.3.4:7002 delay=2 seed=123456 p1=Scorpion p2=SubZero rounds=3 ranked=1 traps=1 match=<id>` | start an online match from the hold point |
| `start game=mkd mode=kombat watch=1 feed=127.0.0.1:50210 seed=123456 p1=Scorpion p2=- rounds=3 traps=1 match=<id>` | watch a lobby match (a spectator, 1.10.1) |
| `start game=mkd mode=practice side=1 p1=Scorpion p2=SubZero` | start offline practice (no network keys) |
| `park` | leave the current match or practice and return to the hold point; after a result while the match's end (finisher, fatality, winner's pose) still plays in sync, once both games have left the match together (30 s at most); the players' controllers keep working until then, so the winner can finish |
| `rematch [seed=N] [match=<id>]` | play again against the same peer with the same settings (new seed and id when given) |
| `quit` | exit the process cleanly |

`start` keys: `game`; `mode` (`kombat`, `chess`, `puzzle`, `motor`,
`practice`); `side` (local player, 1 or 2); `local_port` (UDP port to bind);
`remote` (peer `ip:port`); `delay` (input delay in frames: the launcher's,
the larger of both players' settings raised for the match's ping when the
player lets it, `cfg::autoDelay`: the frames of the one-way trip but one, 6 at
most, 4 at 180 ms; from 0.1.18 each game's READY carries its delay after its
words, `u8`, and both play the larger of the two); `seed` (32 bit,
identical on both sides); `p1`/`p2` (roster ids, identical on both sides,
`-` when the mode picks in the game: Chess Kombat's teams by the game; in
`kombat` the player of that side picks on the game's own select screen with
their own controller, and the other game takes the pick over netplay, see
below; a game character id with a costume after a dot, `12.1`, is a fighter
the autopilot picks in both games and gives that costume once picked, whatever
a mirror pick made in another order on each PC turned it to: a ranked set's
winner keeping theirs, 0.1.21); `rounds` (best of N); `ranked` (0 or
1); `traps` (the arenas' death traps, 1 or 0; Deception and Armageddon set
their options' DEATH TRAPS from it, and the round time and blood level to
their defaults, whatever each PC's options and profile say); `match` (id,
echoed in status lines). Optional: `p1_name`, `p2_name` (account names; the
games show them just above the health bars), `p1_rank`, `p2_rank` (each
player's ranked title in lower case, dashes for spaces, `chosen-one`, from
`match_go`'s or `spectate`'s `p1_title` and `p2_title`; `-` none: the games draw
that title's badge, `ranks/<rank>.png`, beside the timer above that player's
health bar),
`stage` (absent = the game derives it from the seed), `feed` (`127.0.0.1:port`,
a TCP port of the launcher's: the game writes its spectator feed there, 1.10.1;
a lobby match's), `watch=1` (a spectator: no `side`, `local_port` or `remote`;
the game reads both players' feed from `feed`). Both sides get the same line
except for `side`, `local_port`, `remote` and `feed`.

**Picks on the game's select screen** (`kombat` with `p1` and/or `p2` = `-`,
the launcher's "pick my fighter in the game", sent to the server as an empty
`character`). The autopilot takes both games to the select screen as usual.
There the player of a `-` side steers their own cursor with their own
controller (port 0 and the keyboard, routed to port 2 when they are P2; B and
BACK are held back, as they would leave the select screen and the match, and in
Armageddon X too, which opens a panel only B closes and that takes A); the
game passes their pick (the character, then whatever else both games must have
alike: the costume flags in Deception and Armageddon) to the other game in its
netplay HELLO packets, which carry the words of this game's pick once there is
one (`u8 n, n x u32` after the header, for the match set up next: the barrier
number in the header). The other game's autopilot makes that pick for that
side. A side with a roster id is picked by the autopilot on both PCs, so the
two ways mix. From 0.1.18 the pick's words are the character under the cursor
(Armageddon's record lagged it: a quick confirm sent the fighter before), the
costume (0 or 1) and the arena the player chose on the select screen
(0xFFFFFFFF none); before the pick, the player's cursor goes the same way as
one word, `0xC5000000 | slot`, which the other game's (and a spectator's)
autopilot steers that side's cursor after. Nobody's time runs out: the select
screens' own idle timeouts are held off online and when watching (Armageddon
0x5B7E64, Deadly Alliance's idle task restart sub_0010D250 skipped; Deception
has none), and no timer picks for a player (0.1.17 picked the cursor's
fighter after 75 s, 40 s in Armageddon, and moved a waiting side's cursor
every 8 s). The arena: both chose, the match seed's bit 7 picks P2's (else
P1's); one chose, that one; neither, the match's own; both games and
spectators put it where the fight takes it (Armageddon's arena panel, BLACK;
Deadly Alliance's, BLACK then START; Deception's chooser opens only in an
Xbox Live match). At the select screen's end both games give the records the
agreed picks. A rematch picks again. Every fighter, alternate
costume and arena is open in an online match, as whenever the games run (their
built-in unlock masks, which nothing saves, so no profile's saved unlocks
change; both games open the same ids), and the
costume a player picks reaches the other game with the pick; both games compare
the arena and the costumes when the fight starts (the READY barrier).

`hold` (2.0.0): as `park`, the match's end plays first; then the game stays
on the character select screen its fight returns to (nothing pressed, the
player's controller kept out, the screen's own time limit held off) and says
`ready at=select`. A `start` of an online `kombat` fight is taken there and
starts from that screen: no main menu, no VERSUS. With both fighters named
(a rematch) the screen stays behind a black curtain while the
autopilot picks. Any other `start` gets `error not at the hold point` and the
game goes to its main menu (`ready`), where the launcher sends it again; the
launcher itself sends `park` first for a match to watch. A game without it
(`link.h` `SelectHold`: Armageddon has it so far), a watched match, another
mode, a match that ended without a result, or a select screen that is not up
within 20 s: `hold` is a `park`. `<PREFIX>_NET_TEST_NO_HOLD=1` makes every
hold a park (tests).

`ask id=<series>/<played> select=0|1 secs=<n> opponent=<name> ranked=0|1 me=<name> wins=<mine>-<theirs> need=<n> [private=1] [choose=0] [waits=1] [them=rematch|select] [default=rematch] [test=<choice>]`
(2.0.0): the after-match menu, drawn in the game's picture over the darkened
game from the moment the match's end has played (`mk3d/rematch.cpp` on the
shared menu piece `mk3d/menu.h`): REMATCH, CHARACTER SELECT (greyed out with
`select=0`; REMATCH too with `choose=0`, a ranked winner, who sees "<opponent>
IS CHOOSING" and only reaches MAIN MENU with UP/DOWN first; `waits=1` tells the
loser the other has no say, "<opponent> WAITS FOR YOUR CHOICE", series message
`them_can_choose`) and MAIN MENU,
under a scoreboard (both names, `wins`, and "RANKED SET - FIRST TO <need>" or
"KASUAL SERIES", "PRIVATE MATCH" with `private=1`), steered with the player's controller (d-pad or
stick, A) or the keyboard (arrows, Enter). A press counts once the menu was
up a moment with every button let go. The answer comes back in the status:
`ready [at=select] choice=rematch|select|leave` (leave: MAIN MENU). Under the
items: what the other player took (`them`, sent again with the same `id`
when it is known) and `secs` counting down; with `default` that item is
taken when the time runs out, counted from when the menu is first seen
(ranked), else the server's time ends the wait. `ask` without an id, `park`
and `start` take the menu away. It replaces the launcher's rematch prompt
whenever the match's game runs.

### 3.4 `status.txt` (game -> launcher)

The launcher polls `status.txt` every 100 ms and acts on every change of the
first line.

| first line | meaning |
|---|---|
| `booting` | process started, loading |
| `ready` | parked at the hold point, able to take `start` |
| `starting match=<id>` | took a `start`: off the hold point, setting the match up (picks, loading), until `in_match` (0.1.11) |
| `in_match match=<id>` | a match (or practice: `match=practice`) is running |
| `result winner=1 p1_rounds=2 p2_rounds=1 p1_char=12.1 p2_char=7.0 match=<id>` | the match ended normally (`winner` is 1 or 2; `p1_char`/`p2_char`, the fighters as the game's character ids with the costume each fought in after a dot (0.1.21: Deception's costume flags, Armageddon's alternate 0 or 1, Deadly Alliance's costume word; none when the game did not see the fight set up online), which `start` takes as `p1`/`p2`, only in modes with fighters); the game stays on its result screen until `park`, `rematch` or `quit` |
| `result winner=0 draw=1 p1_rounds=1 p2_rounds=1 p1_char=12.1 p2_char=7.0 match=<id>` | a Kombat match online that nobody won: its deciding round was drawn too (1.9 Draw; `p1_rounds`/`p2_rounds` the rounds each won, the fighters as above); the launcher reports the outcome `draw`, and the game stays on its result screen as after any result |
| `sparring_over match=<id>` | Online Practice (1.0.7): the match in sync is over, a player pressed BACK (the launcher reports the outcome `sparring`) |
| `desync frame=N match=<id>` | the two simulations diverged at frame N; the match is aborted |
| `disconnected match=<id>` | the peer stopped answering |
| `error <text>` | something failed (`error no connection`, `error bad command`); free text to the end of the line |

`match=<id>` (echoed from `start`) is recommended on the match states so that
identical results of two consecutive matches are still different lines.

Typical sequences: `booting` -> `ready` -> (`start`) -> `starting` -> `in_match` ->
`result ...` -> (`park`) -> `ready`; practice: `ready` -> (`start
mode=practice`) -> `in_match match=practice` -> (`park`, or the player leaves
practice in the game) -> `ready`.

A start can get lost on its way (its file held by an antivirus or a cloud folder
a moment, a start that came as the game was still getting back to its hold point
and whose `error not at the hold point` the launcher never read). Since 1.0.16
the launcher writes a command it could not write again, sends a match's `start`
again while the game still says `ready` 4 s after it (5 times at most), and on
`error not at the hold point` sends it again once the game is `ready`; the game
reads a command file it claimed but could not open yet on its next look, and
ignores a `start` for the match it already took. A game still not at its hold
point 30 s after it started logs the frames it ran and every thread's stack
(`link: not at the hold point`), and while it boots draws "Loading the game for
your match" over its black window.

The launcher reports `result`, `desync` and `disconnected` to the server
(1.9), shows every state in its footer and log, sends `park` once the server
has answered with `match_result` (or after 10 s), and treats an exit of the
process as `error exited`.

### 3.5 Local test

For development the launcher starts two instances on one PC. Once both
report `ready`, instance 1 gets `side=1 local_port=7001 remote=127.0.0.1:7002`
and instance 2 gets `side=2 local_port=7002 remote=127.0.0.1:7001`, both with
the same `seed`, `p1`, `p2`, `rounds`, `delay` and `match=local-<time>`. No
server is involved.

### 3.6 The game's own online menu

The player can do everything online inside the game, from the ONLINE entry of
its main menu; the launcher stays in the background as the online side (the
server connection, matchmaking, lobbies, accounts) and the game is what the
player sees. The game side is `recomp/common/src/mk3d/uilink.{h,cpp}` (the
files) and `online.{h,cpp}` (the menu); the launcher side is
`launcher/src/MenuBridge` on top of `MatchController`. Modelled on SCV
Online's (its PROTOCOL.md 3.8).

**One game for everything.** `MatchController::startPlayerGame(gameId,
&error)` (what PLAY ONLINE calls; `--play <game>` for tests) starts ONE game
process with `MK3D_NET=1` and `MK3D_MENUS=1` and everything a match's game gets
(3.1).
Single player, the game's own practice and online matches all happen in that
process: no second match process, no freezing, and the launcher never starts a
practice or single-player process of its own beside it (practice while
searching is the game's own, below). The launcher never parks it from
elsewhere and never closes it; when the player closes it, the search, the
series or set and the lobby are left. Side modes (Chess, Puzzle, Motor
Kombat) need a freshly started game (3.3's rule): the launcher quits the
player's game and starts it again with `MK3D_ONLINE_OPEN=1`, which opens its
online menu by itself at its main menu and says `ready`; then the `start`
goes out. A queue match is answered in the old game first: the game starts
again once the match is accepted (a series' or lobby's match: once found). A game started again that way and the same mode's next match
against the same opponent need no new start.

**status.txt, additions.**

| first line | meaning |
|---|---|
| `away` | the game runs, the player is somewhere else in it (its main menu, arcade, practice ...); never started into, never parked. The first status after `booting` |
| `ready` | ONLY while the online menu is up (the game at its main menu behind it); a `start` is taken only then. A `start` sent while `away` is answered with `away` again (not taken). After `park` the game goes to its main menu, the online menu comes back by itself and the status is `ready` |
| `ready at=practice` | the player picked Ranked or Kasual and the game went into its own practice mode while the search runs (when ONLINE SETTINGS' `practice_wait` is On). Exactly like `ready`: a `start` may be sent, the game answers `starting match=<id>` at once, leaves practice behind a curtain and begins the match. Not the select hold (`ready at=select`), not `away`, never parked for being there; leaving practice's fight by hand once it was up (`fight=1`; its pause menu's QUIT GAME or MAIN MENU) brings `ready` again, with the ONLINE menu's first screen, and (2.0.18) the game asks `cancel` while the search runs, as CANCEL SEARCH does, so the player is out of the queue; leaving from its select screen (B there) or before the fight was up brings `ready panel=1`, the search still on. `fight=1` (2.0.9): practice's fight is up, its load done (not on its select screen) |
| `ready panel=1` | (2.0.9) the player left that practice for the searching panel (LAUNCHER OPTIONS' ONLINE MENU; B on practice's select screen, or out of practice before its fight was up; before 2.0.18 any leaving by hand) and it stays up until the search ends |

Everything else is as in 3.4 (`starting`, `in_match`, `result`, `ready
at=select [choice=..]`, `desync` ...). When the game goes from `ready` to
`away` (the player closed the online menu) the launcher cancels a running
search, calls off a match found, accepted or connecting (a queue match: the
search with it), reports a match whose `start` the game never took as left,
and takes back a Ready in a lobby; `message` says so. A match found or a
series' next match that comes while the game is `away` is called off the same
way, and a series' ready waits until the game is back at its menu.

**A lobby invite (2.0.18, 1.10.3).** The host's lobby room has INVITE (the
`invite` action): its screen asks `invite_list` and shows `invite.list` in a
grid (PLAYER, RANK, INVITE: "Invited" for an open one), A `invite_send` the one
under the cursor, B back to the room (`invite_list stop=1`); none listed: "Nobody
can be invited now" and who could be. `invite.got` is shown by the game wherever
the player is (`online.cpp` `Invited`, `invite.inc`): a pop-up (LOBBY INVITE,
the name, the rank, HAS INVITED YOU TO THEIR LOBBY, KING OF THE HILL for one;
for a private match's, `got.duel`: MATCH INVITE, HAS INVITED YOU TO A PRIVATE MATCH,
ACCEPT, DECLINE, the seconds left) takes the controllers until answered
(`invite_answer`; B declines). It is drawn in the game's own lettering (as
OPPONENT FOUND) in the online menu in place of its screen and on the game's
other screens over a veil (`g_invite_over`); over practice or any fight
(`framedata::FightOnScreen`, each game's `fighting`) or a pause menu it is drawn
over all of it as LAUNCHER OPTIONS is, since the game's pause menu would cover
the game's lettering. A fight that runs is paused by the game's own pause
(START pressed for the player, `g_invite_pause`) while it is up, so neither the
CPU, a second player nor practice's dummy hits anyone; after DECLINE, or when
the invite is over, it is resumed as a paused match found is
(`g_invite_resume`). It comes with GET OVER HERE! as a match found does
(`match_sound` On; off, the confirm sound), and no control counts for it until
that is over (`kFoundQuiet`). Nothing while a match has the game (`link::PlayerFree`).
ACCEPT in a fight (`link::LeaveForLobby`): out of a pause, the fight left once
it is up a moment (the park), and the online menu opens at the main menu;
practice kept after a search is left as LAUNCHER OPTIONS leaves it. ACCEPT on
another screen: the online menu opens as soon as the game is at its main menu
(`link::WantOnlineMenu`); a line says `YOU ARE IN <HOST>'S LOBBY   GO TO THE
MAIN MENU FOR IT` until then.

**ui.json (launcher -> game).** In the session folder, UTF-8, replaced whole
(written to a temporary file, then moved over it) within 50 ms of any change
and at least once a second with a new `t`; the game calls the launcher silent
after 5 s without a new `t`. Every field is always there, lists may be empty.
Text is drawn in the game's menu font: printable ASCII only (the launcher
writes `?` for anything else), the game upper-cases it; a row is about 24
characters, a sentence about 60.

```
{ "v": 1, "t": <ms since epoch>, "game": "mkd",
  "account": { "state": "signed_out" | "connecting" | "signed_in" | "offline",
               "name": "", "rank": "Master", "badge": "master", "elo": 0, "ranked": true,
               "ranked_wins": 0, "ranked_losses": 0, "casual_wins": 0, "casual_losses": 0, "error": "" },
  "server":  { "online": 0, "in_matches": 0, "notice": "" },
  "modes":   [ { "id": "kombat", "name": "Kombat", "ranked": true }, ... ],
  "mode":    "kombat",
  "settings": [ { "key": "practice_wait", "name": "Practice while searching", "value": "On", "values": ["On","Off"] }, ... ],
  "lobby_options": [ { "key": "mode", "name": "Mode", "value": "kombat", "values": ["kombat", "chess", "puzzle"] }, ... ],
  "duel_options": [ { "key": "rounds", ... }, { "key": "private", ... } ],
  "queue":   { "state": "idle" | "searching" | "found" | "accepted" | "connecting" | "starting",
               "kind": "" | "ranked" | "casual", "mode": "", "secs": 0, "accept_left": 0,
               "opponent": "", "opponent_rank": "", "opponent_badge": "", "ping": 0, "text": "" },
  "series":  { "kind": "" | "ranked" | "casual", "opponent": "", "mine": 0, "theirs": 0, "to": 0,
               "state": "" | "playing" | "choosing" | "waiting" | "over", "text": "" },
  "lobbies": { "at": 0, "list": [ { "code": "", "name": "", "host": "", "players": 0, "max": 2, "mode": "",
               "koth": false, "locked": false, "region": "", "text": "",
               "mode_name": "Kombat", "in_line": 0, "playing": false, "duel": false, "rounds": 3 } ] },
  "lobby":   null | { "code": "", "name": "", "host": "", "mode": "", "koth": false, "duel": false,
               "state": "waiting" | "starting" | "match", "text": "", "locked": false, "password": "",
               "settings": "Kombat   Best of 3   Death traps on",
               "options": [ { "key": "rounds", "name": "Rounds", "value": "Best of 3", "values": [...] }, ... ],
               "members": [ { "name": "", "me": false, "ready": false, "host": false, "status": "King, 3 wins",
                              "ping": 48, "rp": 643, "text": "King, 3 wins, 643 RP" } ],
               "chat": [ "name: text", "-- a line from the lobby" ],
               "actions": [ { "key": "ready", "name": "Ready" }, { "key": "leave", "name": "Leave lobby" } ] },
  "message": { "id": 0, "kind": "info" | "error", "text": "" },
  "update":  { "version": "", "text": "" },
  "launcher_pad": false,
  "lobby_popups": false,
  "invite": { "list": { "at": 0, "players": [ { "name": "", "rank": "Expert", "badge": "expert", "invited": false } ] },
              "got": null | { "id": "", "from": "", "rank": "", "badge": "", "lobby": "", "koth": false, "left": 45 } } }
```

- `account`: the records of the chosen `mode` in this game, each apart: in a
  ranked mode (`ranked` true) the ranked Elo, its title (`rank`, the ladder's
  when never played), the title's badge key (`badge`, as `p1_rank` in 3.3) and
  Ranked's sets won and lost (`ranked_wins`, `ranked_losses`); in every mode
  Kasual's matches won and lost (`casual_wins`, `casual_losses`). A mode that
  is not ranked has no rank or Elo, and the menu shows Kasual's record alone.
- `server`: the server's online counts (1.6): `count`, and the game's
  `matches` (else `playing`); `notice`, the last notice or message of the day
  for two minutes.
- `modes`: what this game can search: its online modes but Online Practice
  (Kombat everywhere, Chess and Puzzle Kombat in mkd, Motor Kombat in mka);
  `ranked` only for Kombat (the server's rule, 1.7). `mode` is the player's
  choice, kept per game (`ui/<game>/online_mode`).
- `settings`, the rows of ONLINE SETTINGS, in this order (LEFT/RIGHT sends
  `set key=<key> value=<one of values>`; the launcher saves it under its own
  setting and echoes the new `value`):

| key | name | values | saved as |
|---|---|---|---|
| `practice_wait` | Practice while searching | On, Off | `online/practice_while_waiting` (only tells the game whether to practise) |
| `death_traps` | Death traps (Kasual) | On, Off | `online/death_traps` (games with death traps: mkd, mka) |
| `region` | Region | North America, South America, Europe, Middle East, Africa, Asia, Oceania | `online/region` |
| `max_ping` | Max ping | 60 ms, 100 ms, 150 ms, 200 ms, Any | `online/max_ping` (Any: 0) |
| `strict` | Strict ranked queue | On, Off | `online/strict` (only opponents at most 600 Elo above or below, 2026-12-04) |
| `search_again` | Search again | On, Off | `online/search_again` |
| `delay` | Input delay | 0 frames, 1 frame, 2 frames, 3 frames, 4 frames | `online/delay` |
| `auto_delay` | Auto delay for ping | On, Off | `online/auto_delay` |
| `match_sound` | Match found sound | On, Off | `online/match_sound` (the launcher's chime on a match found; with the game open, the game plays Scorpion's GET OVER HERE! instead, 2026-12-04) |

- `tournaments`, `tournament_options` and `tournament` (1.15), only with a
  server that has tournaments (the game's ONLINE menu shows TOURNAMENT when
  `tournaments` is there). `tournaments`: `{at, list: [{code, name, host,
  players, size, format, locked, open, status}]}`. `tournament_options`: the
  rows of CREATE TOURNAMENT (`size`, `format`, `rounds`, `private`), as
  `lobby_options`. `tournament`: `null`, or the room the player is in:
  `{code, name, kind, state, text, password, pages, page, chat, actions}`.
  The launcher makes its `pages`, one at a time in the room's left panel
  (`{title, cols: [{head, align}], rows: [{cells, colors, lit}]}`, at most 7
  rows each: the results once it is over, each round of the bracket, the
  players), with each cell's colour by name (`gold`, `lit`, `plain`, `soft`,
  `dim`, `red`) and `lit` for the player's own row; `page` is the one to
  show (the player's own match, else the round being played) until the
  player turns to another. `text` is the room's note, `actions` its rows as
  `lobby.actions`, `chat` its last 30 lines.
- `duel_options` (2.0.23, 1.10.4): the rows of CREATE PRIVATE MATCH, `rounds`
  (Best of 1, 3, 5) and `private` (On, Off); there only with a server that has
  private matches (the ONLINE menu shows PRIVATE MATCH when it is). The game
  sends them with `lobby_create duel=1`. PRIVATE MATCH lists the `lobbies` with
  `duel`, LOBBIES the others; a room with `duel` is titled PRIVATE MATCH with
  its code beside it, and the game takes its matches' ends as Kasual's (held
  on the select screen under the after-match menu).
- `lobby_options`, the rows of CREATE LOBBY (the game keeps the player's
  choices and sends them all with `lobby_create`): `mode` (the searchable
  modes' ids; not there for a game with one, Deadly Alliance, since 2.0.23;
  since 2.0.9 not `practice`: the game's own ONLINE PRACTICE
  screen sends `lobby_create mode=practice` with nothing else, and a game
  drops `practice` from this row should a launcher still offer it), `koth` King of the Hill (Off, On;
  when the server has it), `death_traps` (On, Off; games with death traps),
  `rounds` (Best of 1, Best of 3, Best of 5), `private` (Off, On: the launcher
  makes up a 4-digit password, shown to the host as `lobby.password`). The
  lobby's name is "<player>'s lobby". Online Practice ignores King of the
  Hill, rounds and death traps, as the launcher's Create lobby window does.
  `lobbies.list[].mode` and `lobby.mode` say `practice` for Online Practice
  (the server's `sparring`).
- `lobby.actions`: what the player may do in the lobby now, in this order;
  `enabled: false` greys a row (a match is on). `respect` (Give respect,
  `value` "5", `values` "1".."10": a King of the Hill spectator rating the
  last winner while the server's rating is open to them), `ready` (Ready) or
  `unready` (Not ready) for a player, then `watch` (Watch, a player stepping
  aside) or `play` (Play, a spectator taking a free place) in a plain lobby;
  in King of the Hill `watch` for a player, `line` (Get in line) or
  `leave_line` (Leave line) for a spectator; none of these in Online Practice;
  `options` (Lobby options, the host's, with a server that has the feature
  `lobby_options`; not in Online Practice): the game's page of
  `lobby.options`; with an older server `death_traps` instead (Death traps,
  On/Off, for the host in a mode with them); `kick` (Remove player, the host's,
  with a server that has the feature `lobby_kick`, a match on or not; greyed
  while nobody else is in the lobby): the game's page of the other
  `lobby.members`, which asks once more and then sends `lobby_kick`; and always
  `leave` (Leave lobby) last.
- `lobby.options` (1.10.5): the rows of LOBBY OPTIONS, there for the host only:
  `lobby_options`' rows with the lobby's own values, without `private`; a
  private match's `rounds` alone. The game sends the ones changed together
  (`lobby_set`), and leaves the page when a match begins. `lobby.settings`: how
  the lobby is set, in one line for everyone in it, which the game writes under
  the chat (King of the Hill, the mode in a game with several, the rounds, the
  death traps in a mode with them; empty in Online Practice).
- `lobby.members[]`, the lobby's grid (2.0.6): `status` the role and state,
  "Ready", "Not ready", "King, 3 wins" ("King, ready", "King"), "Next", "In
  line 2", "Watching"; `host`; `ping` to the server in ms (-1: not known); `rp`
  their Respect Points in King of the Hill only. `text` is all of it in one
  line ("Host", then the status, then ", 12 RP"), for a game from before the
  grids. `lobby.chat`: the last 30 lines of at most 240 characters (12 of 80
  in 2.0.6, 8 before), which the game shows in a plain font from 2.0.7.
- `lobbies.list[]`, the lobbies' grid (2.0.6): `mode_name` the mode as the
  grid writes it ("Practice" for Online Practice), `in_line` King of the
  Hill's line, `playing` a match on. `lobby.text`, `queue.text`, `series.text`
  and `lobbies.list[].text` ("Kombat 1/2 KING 2 IN LINE PLAYING LOCKED") are
  ready to show.
- `message`: shown once per `id` for 6 s. `update`: a release the server
  names (every one is required).
- `launcher_pad` (2.0.12): the launcher's own lobby is in front of the game and
  the controller steers it there. F1 in the game's lobby (`lobby_front`)
  brings the launcher's Lobby screen up in front of the game, and after every
  match of that lobby from then on, until F1 on it puts it away; the game reads the controllers in the
  background, so while this
  is true its menu takes none of their presses (A would ready up behind the
  launcher, B leave the lobby) and BACK opens no LAUNCHER OPTIONS. False again
  once the launcher steps aside (a match begins, the lobby is left, B, Esc or L
  there; minimized, or left open behind the game while `lobby_popups` is on,
  2.0.22) or the player goes back to the game themselves. A game that does not
  know it acts on both.
- `lobby_popups` (2.0.15): the launcher's Lobby screen comes up in front of
  the game after every match of this lobby: on since F1 in the game
  (`lobby_front`) brought it up, off once F1 on the Lobby screen put it away
  (2.0.18; in 2.0.15 to 2.0.17 `lobby_front` was a switch: on, off, on). The
  game's lobby hint line ends `F1  LAUNCHER LOBBY: ON` or `: OFF` by it.
  False outside a lobby, and again in each new one.
- `invite` (2.0.18, 1.10.3): `list` the players the lobby's host can invite
  (`at` 0 until the server answered the first `invite_list`), kept current
  every 3 s for a minute after the ask; `got` the invite this player has open,
  `left` its seconds, null once it is answered or over. The host's
  `lobby.actions` has `invite` (INVITE, before the host's settings and LEAVE
  LOBBY) with a server that has invites.

**ask.txt (game -> launcher).** One line, `ask n=<count> <verb> key=value
...`, values percent-encoded (bytes other than `[A-Za-z0-9_.-]` as `%XX`). The
launcher claims it by renaming it to `ask.txt.taken` (looking every 100 ms),
reads `status.txt` first (a status the game wrote before the ask is acted on
first), then does it. There is no reply: an ask refused sets `message` (kind
`error`).

| ask | what the launcher does |
|---|---|
| `queue kind=ranked\|casual mode=<id>` | a search as the queue pages start it (1.7): `character` empty (picked on the game's select screen), the saved region, max ping, strict (ranked), input delay (ranked at least 1) and death traps (Kasual) |
| `cancel` | stops searching (declines first when a match is found or accepted) |
| `accept` / `decline` | answers a match found (`decline` also calls off an accepted queue match until it starts; the search goes on) |
| `leave` | leaves the series or set (`series_ready` with `ready: false`; a ranked set counted already is lost) |
| `mode value=<id>` | keeps the chosen mode (`mode`, `account`) |
| `set key=<key> value=<value>` | one online setting (the table above) |
| `lobbies` | `lobby_list` for this game, again every 4 s for a minute |
| `lobby_create <key>=<value> ...` | `lobby_create` (1.10) with the `lobby_options` values; a search running is cancelled first |
| `lobby_join code=<code> [password=<text>] [watch=1]` | `lobby_join`; a listed lobby whose two places are taken is joined as a spectator, as the Lobby page's double click does |
| `lobby_act what=<key> [value=<v>]` | one of `lobby.actions`: `ready`/`unready` `lobby_ready`, `watch`/`leave_line` `lobby_role spectator`, `play`/`line` `lobby_role player`, `respect` `lobby_rate`, `death_traps` `lobby_settings`, `leave` `lobby_leave` (1.10, 1.10.1, 1.10.2) |
| `lobby_set <key>=<value> ...` | LOBBY OPTIONS' SAVE: `lobby_settings` (1.10.5) with the `lobby.options` values that differ from the lobby's now; nothing is sent when none does. Refused to anyone but the host and while a match is on |
| `lobby_kick name=<name>` | REMOVE PLAYER, a member picked and confirmed: `lobby_kick` (1.10.6). Refused to anyone but the host. The one removed goes back to where LEAVE LOBBY does, the server's words in `message` |
| `lobby_front` | F1 in the game's lobby room (2.0.12): the launcher's Lobby screen in front of the game (`launcher_pad`), at once or once a match watched in the game is over, every time (2.0.18; a switch in 2.0.15 to 2.0.17), and again after every match of that lobby (Online Practice's excepted, `lobby_popups` on) until it is left or F1 on the Lobby screen puts it away. Refused outside a lobby |
| `invite_list [stop=1]` | the host's INVITE screen (2.0.18): `lobby_invitable` now and every 3 s for a minute (`invite.list`); `stop=1` its screen left. `lobby_act what=invite` does the same |
| `invite_send name=<name>` | `lobby_invite`: "Invite sent to NAME." or the server's refusal in `message`; the answer later ("NAME declined your invite.", "did not answer", "is busy now: your invite is withdrawn", "could not join: your lobby is full", "accepted") in `message` too |
| `invite_answer id=<id> accept=1\|0` | the pop-up's ACCEPT or DECLINE: `lobby_invite_answer` (ACCEPT with the join's `link` and `server_rtt`); refused when that invite is over, or (ACCEPT) the player is in a lobby |
| `lobby_chat text=<text>` | `lobby_chat` with the line (spaces collapsed, at most 200 characters), typed in the game's lobby after SQUARE or T (2.0.7); the server sends it back to everyone in the lobby, the sender too, and it shows in `lobby.chat`. Neither the game's log nor the launcher's holds the text |
| `tournaments` | `tournament_list` for the game; the list is kept current for a minute after (1.15) |
| `tour_create [format=<Single\|Double ...>] [rounds=<n>] [private=On]` | `tournament_create`; a private one gets a 4-digit password the launcher makes up (`tournament.password`, for its creator) |
| `tour_join code=<code> [password=<p>]`, `tour_quick` | `tournament_join`, `tournament_quick` |
| `tour_act what=<key> [value=<v>]` | one of `tournament.actions`: `ready`/`unready` `tournament_ready`, `start`, `shuffle`, `watch` (value: the match as the row lists it, "A vs B") and `stop_watch` `tournament_watch`, `leave` `tournament_leave` |
| `tour_chat text=<text>` | `tournament_chat`, as `lobby_chat` |

**Flow.** Search: `queue` -> `queue.state` searching (the game practising
meanwhile, `ready at=practice`, when the setting is On) -> found
(`accept_left` counts down; the game plays Scorpion's GET OVER HERE! from its
own sounds when `match_sound` is On, and its OPPONENT FOUND popup shows the
`opponent_badge`, with the name in Kasual; `opponent_rank` is the title and
`opponent_badge` its badge key, as `account.badge`, from match_found's
`opponent_title`, 2026-12-04) -> `accept` -> accepted (the popup says
OPPONENT; a ranked name comes once both accepted) -> connecting -> starting
-> the launcher writes `start` (the game is `ready`, plain or at practice) ->
`starting` / `in_match` / `result` -> the after-match menu (3.3 `ask`, `hold`)
as before -> at the series' end `park` -> `ready`, and "search again" shows as
`queue.state` searching. Lobby: `lobby_create` / `lobby_join` -> `lobby`
appears -> `lobby_act what=ready` -> the lobby's match starts with `start`
as before (spectators: `watch=1`) -> `ready`, `lobby` still there: a game with
its own online menu takes a lobby match's `hold` as a `park` (the lobby's room,
with READY and LEAVE, is in that menu, which is up at the main menu and not
over the select screen).

The three games' entries (the games' `onlineui.cpp`): Deception's and
Armageddon's XBOX LIVE entry reads ONLINE; Deadly Alliance, which never had
one, gets a ninth main menu row after KONTENT, its label made of the game's
own label art as the game runs. `MK3D_ONLINE_OPEN=1` opens the menu by itself
once the main menu is up (a game started again for a side mode's match, tests);
`MK3D_TEST_PLAY_HOME=1` sends the launcher's `--play` through the home's own
PLAY ONLINE (`MainWindow::playGame`).
