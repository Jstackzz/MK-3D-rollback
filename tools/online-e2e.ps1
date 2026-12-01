<#
.SYNOPSIS
  End-to-end online test on one PC: the lobby server, two launchers (separate settings, game ports Port+10/+11)
  that sign in, queue for a casual match of the chosen game and mode and auto-accept, and the two real game instances
  they start. Both games get scripted input (<GAME>_INPUT) so the match ends. Prints every status line of both games,
  then the server's view of the two accounts. -Queue lobby -Watch adds a third launcher, C, that joins the lobby as a
  spectator (-WatchDelay seconds after B): its game plays the lobby's matches from the players' feeds, and the run
  compares its per-frame log with A's (tools\py\rbcmp.py).

.EXAMPLE
  powershell -File tools\online-e2e.ps1 -Seconds 240
  powershell -File tools\online-e2e.ps1 -Game mka -Seconds 300
#>
param(
    [int]$Seconds = 240,
    [string]$Game = 'mkd',       # mkd, mka, mkda
    [string]$Exe = '',           # default: recomp\<game>\out\build\debug\<GAME>.exe, or the -Launcher package's game
    [string]$Launcher = '',      # default: build\launcher\MK3DLauncher.exe; a player package's launcher uses its own games
    [string]$Queue = 'casual',   # casual, ranked, or lobby (A hosts a lobby, B joins it, the host starts)
    [string]$Mode = 'kombat',    # kombat, chess, puzzle (mkd), motor (mka), sparring (Online Practice: -Queue lobby)
    [string]$CharA = 'Scorpion',
    [string]$CharB = 'Kobra',
    [string]$NameA = '',         # A's and B's account names, which their games show over the fight (3 to 16 of
    [string]$NameB = '',         # A-Z a-z 0-9 _ -); default e2eA<time>, e2eB<time>
    [string]$InputA = '',        # <GAME>_INPUT of each game (default: the same scripted attacker for both)
    [string]$InputB = '',
    [string]$EnvA = '',          # more KEY=VALUE pairs for A's launcher and game only, ';' separated
    [string]$EnvB = '',          # the same for B's launcher and game only (e.g. MK3D_TEST_GAME_CHOICE=rematch:8)
                                 # (MKDA_TEST_COSTUME=1: A's player picks the alternate costume)
    [int]$Matches = 1,           # lobby: matches to play there one after the other (the games park and start again)
    [int]$Rematches = 0,         # casual: rematches both choose after the first match (a ranked set plays on by
                                 # itself until one player has won it)
    [string[]]$RematchChoice = @(),  # casual: what both choose each time, rematch (the same fighters) or select (both
                                 # pick again), e.g. select,rematch, the last one repeating; default rematch
    [switch]$Relay,              # the server relays every match (--relay-only): the relay path, on one PC
    [switch]$HideIpA,            # A hides its IP address (Settings): its matches go through the server's relay
    [switch]$NoUdpA,             # nothing of A's reaches the server's UDP port (as behind a firewall or a VPN that
                                 # blocks it): A's matches go through its server connection ([dev] udp_blocked)
    [switch]$StandbyA,           # A plays single player while it searches (--solo): the match freezes it, then A
                                 # leaves the series (--leave-series) and single player runs on
    [switch]$PracticeA,          # A practises while it searches (practice while you wait): the match freezes the
                                 # practice, A leaves the series after it and practice runs on
    [int]$DelayB = 0,            # seconds before B starts (and queues): time for A's practice to come up
    [int]$AcceptB = 3,           # seconds before B accepts a match found; -1: never (the match times out, A searches again)
    [int]$Pads = 2,              # controllers each game reports at least (<GAME>_PADS); 0: only what is plugged in, as a player's PC
    [switch]$Background,         # on a PC someone uses: the launchers offscreen, the games minimized, and nothing takes
                                 # the foreground ([dev] background)
    [switch]$PickInGame,         # both players pick on the game's own select screen (their scripts move the cursor
                                 # and press A first); otherwise the launchers pick CharA and CharB
    [switch]$MixedPicks,         # with -PickInGame: only A picks in the game, B's launcher picks CharB
    [string]$PickButtonA = 'A',  # with -PickInGame: the button A's player confirms the pick with (another one can
                                 # pick an alternate costume)
    [switch]$LeaveLobbyA,        # lobby: A leaves it once its matches are played (--leave-lobby); its game should close
    [int]$LeaveLobbyAInMatch = 0,  # lobby: A leaves it this many seconds into its first match
                                   # (--leave-lobby-in-match); its game should close at once
    [switch]$Watch,              # lobby: C watches it (a spectator)
    [int]$WatchDelay = 0,        # seconds after B before C starts (a spectator who comes in late)
    [string]$DeathTraps = '',    # on / off: the death traps the host's lobby (or both searches: a casual search
                                 # meets only the same choice) asks for
    [int]$QuitA = 0,             # seconds into A's first match before A's game is closed, as Alt+F4 would (the
                                 # match ends for both at once: a Kasual series without a rematch, a ranked set lost)
    [int]$CloseA = 0,            # as -QuitA, but A's game window is closed as a player closes it (a clean end: its log
                                 # says so); Kasual offers the rematch again after either, which -Rematches then plays
    [int]$QuitABeforeFight = 0,  # seconds after the server starts A's match (-QuitAMatch) before A's game is closed: still at
                                 # its select screen, the players' games never meet (a spectator must not wait for it)
    [int]$CrashA = 0,            # seconds into A's first match before A's game crashes (an access violation in it)
    [int]$QuitAMatch = 1,        # which of the lobby's matches -QuitABeforeFight ends (2: after one the spectator watched)
    [int]$ServerPortC = 0,       # the spectator C's launcher connects to the server through this port (a proxy that can
                                 # cut its connection: a dropped connection while watching); 0: the server's own
    [int]$Delay = 2,             # each launcher's input delay in frames (Settings > Online; players' default is 1)
    [string]$ServerExtra = '',    # more arguments for the server, space separated (e.g. --apart-after-decline 10)
    [switch]$Menus,              # the game's own online menu (docs/PROTOCOL.md 3.6): both launchers start the player's
                                 # game with --play, and the games search, accept, create or join the lobby and ready
                                 # through ask.txt (with -Exe launcher\tools\fake_game.py: MK3D_FAKE_ASKS, its menus
                                 # mode). Casual/ranked: both leave the series after the match; the run ends once both
                                 # games are back at their online menu ("ready")
    [switch]$MenusOnlyA,         # -Menus for A alone: B is a launcher's game the old way (--queue, its launcher's
                                 # fighter, scripted input), the mix of the two ways into a match
    [string]$MenusJoin = 'list', # -Menus -Queue lobby: B joins from the open lobbies' list, or by A's code ('code')
    [int]$Port = 7777            # the server's TCP port (UDP Port + 1), the games' Port + 10 and + 11; the work folder
                                 # is build\online-e2e (build\online-e2e-<Port> for another port), so runs side by side
                                 # need their own
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if ($PickInGame) { $CharA = '-'; if (-not $MixedPicks) { $CharB = '-' } }  # lobby members pick in the game too
$x = $Game.ToUpper()  # each game reads its own variables: MKD_*, MKA_*, MKDA_*
if (-not $Exe -and -not $Launcher) { $Exe = "recomp\$Game\out\build\debug\$x.exe" }
$work = Join-Path $root ($(if ($Port -eq 7777) { 'build\online-e2e' } else { "build\online-e2e-$Port" }))
Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path "$work\a", "$work\b", "$work\c", "$work\server" | Out-Null
Copy-Item (Join-Path $root 'build\server-dev\server-cert.pem'), (Join-Path $root 'build\server-dev\server-key.pem') "$work\server\"
$fp = (Get-Content (Join-Path $root 'build\launcher-dev\mk3d-launcher.ini') | Where-Object { $_ -like 'fingerprint=*' }) -replace '^fingerprint=', ''
# a package's launcher finds its games itself; any other gets the executable
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $root $Exe }
$gamesIni = if ($Exe) { "[games]`r`n$Game\exe=$($exePath -replace '\\', '/')" } else { '' }
foreach ($p in @(@('a', ($Port + 10)), @('b', ($Port + 11)), @('c', ($Port + 12)))) {
    $serverPort = if ($p[0] -eq 'c' -and $ServerPortC) { $ServerPortC } else { $Port }
    $ini = @"
[server]
address=127.0.0.1:$serverPort
fingerprint=$fp
auto_connect=true

$gamesIni

[online]
region=eu
max_ping=0
delay=$Delay
game_port=$($p[1])
pick_in_game=$(if ($PickInGame -and ($p[0] -eq 'a' -or -not $MixedPicks)) { 'true' } else { 'false' })
practice_while_waiting=$(if (($PracticeA -and $p[0] -eq 'a') -or ($Menus -and -not ($MenusOnlyA -and $p[0] -eq 'b'))) { 'true' } else { 'false' })
hide_ip=$(if ($HideIpA -and $p[0] -eq 'a') { 'true' } else { 'false' })
match_sound=false

[account]
remember=false

[display]
mode=windowed
resolution=960x720
volume_master=0

[dev]
udp_loopback=true
udp_blocked=$(if ($NoUdpA -and $p[0] -eq 'a') { 'true' } else { 'false' })
background=$(if ($Background) { 'true' } else { 'false' })
"@
    Set-Content -Path "$work\$($p[0])\mk3d-launcher.ini" -Value $ini -Encoding ascii
}
$py = (Get-Command python).Source
$serverArgs = @('-m', 'server', '--host', '127.0.0.1', '--port', "$Port", '--udp-port', "$($Port + 1)", '--db', "`"$work\server\e2e.sqlite`"")
if ($Queue -eq 'ranked') { $serverArgs += '--allow-same-ip' }  # ranked never pairs one public IP otherwise
if ($Relay) { $serverArgs += '--relay-only' }
if ($ServerExtra) { $serverArgs += ($ServerExtra -split ' ' | Where-Object { $_ }) }
$server = Start-Process -FilePath $py -ArgumentList $serverArgs `
    -WorkingDirectory $root -PassThru -WindowStyle Hidden -RedirectStandardOutput "$work\server\out.txt" -RedirectStandardError "$work\server\err.txt"
Start-Sleep -Seconds 2
$attacks = & $py -I -c "import itertools; seq=['RIGHT:0.4','X','X','Y','A','B','X','Y','X+Y','LEFT:0.3','B','A']; print(','.join(f'{25+i*0.33:.2f}:{s}' for i,s in enumerate(itertools.islice(itertools.cycle(seq),2500))))"
# picking in the game the script starts when the player gets the cursor: each moves theirs, then confirms
$pickA = if ($PickInGame) { "1.0:RIGHT,1.6:RIGHT,2.4:$PickButtonA," } else { '' }
$pickB = if ($PickInGame -and -not $MixedPicks) { '1.2:DOWN,2.0:LEFT,2.8:A,3.6:A,' } else { '' }
if (-not $InputA) { $InputA = $pickA + $attacks }
if (-not $InputB) { $InputB = $pickB + $attacks }
$vars = @('MK3D_DEV_PASSWORD', "${x}_INPUT", "${x}_PADS", "${x}_EVENT_LOG", "${x}_NET_LOG", 'SDL_ASSERT',
          'QT_QPA_PLATFORM')
$env:MK3D_DEV_PASSWORD = 'e2e-password-123'
Set-Item "env:${x}_INPUT" $InputA
Set-Item "env:${x}_PADS" "$Pads"
Set-Item "env:${x}_EVENT_LOG" '1'
Set-Item "env:${x}_NET_LOG" "$work\net-{side}-{match}.log"
$env:SDL_ASSERT = 'always_ignore'
$launcher = if ($Launcher) { (Resolve-Path $Launcher).Path } else { Join-Path $root 'build\launcher\MK3DLauncher.exe' }
if ($Background) {
    # the launchers' windows nowhere on the screen: Qt's offscreen platform, which windeployqt leaves out
    $plugin = Join-Path (Split-Path -Parent $launcher) 'platforms\qoffscreen.dll'
    $qtPlugin = Join-Path $root 'external\qt\6.12.0\msvc2022_64\plugins\platforms\qoffscreen.dll'
    if (-not (Test-Path $plugin) -and (Test-Path $qtPlugin)) { Copy-Item $qtPlugin $plugin }
    $env:QT_QPA_PLATFORM = 'offscreen'
}
$stamp = Get-Date -Format 'HHmmss'
$userA = if ($NameA) { $NameA } else { "e2eA$stamp" }
$userB = if ($NameB) { $NameB } else { "e2eB$stamp" }
if ($Queue -eq 'casual' -and $Rematches -gt 0) { $Matches = 1 + $Rematches }
$queueArgs = @('--queue', $Queue, '--rematches', "$Rematches")
if ($RematchChoice) { $queueArgs += @('--rematch-choice', ($RematchChoice -join ',')) }  # one argument, no spaces
# the lobby's code through a file: an Online Practice lobby is never listed, so B (and C) join by the code
$how = if ($Queue -eq 'lobby') { @('--lobby', 'host', '--lobby-name', "e2e$stamp", '--lobby-matches', "$Matches", '--lobby-code-file', "`"$work\lobby-code.txt`"") } else { $queueArgs }
if ($StandbyA) { $how += @('--solo', '--leave-series') }
if ($LeaveLobbyA -and $Queue -eq 'lobby') { $how += @('--leave-lobby') }
$howA = @()
if ($LeaveLobbyAInMatch -gt 0 -and $Queue -eq 'lobby') { $howA += @('--leave-lobby-in-match', "$LeaveLobbyAInMatch") }
if ($DeathTraps) { $how += @('--death-traps', $DeathTraps) }
if ($PracticeA) { $how += @('--leave-series') }
if ($Menus) {
    # the player's own game, driven through its online menu's asks (fake_game.py's menus mode); the after-match menu
    # answers MAIN MENU (the series ends, the games go back to their online menu)
    $menuMode = if ($Mode -eq 'sparring') { 'practice' } else { $Mode }
    $env:MK3D_FAKE_CODE_FILE = "$work\lobby-code.txt"
    $env:MK3D_FAKE_CHOICE = 'leave'
    $vars += @('MK3D_FAKE_ASKS', 'MK3D_FAKE_CODE_FILE', 'MK3D_FAKE_CHOICE')
    $env:MK3D_FAKE_ASKS = if ($Queue -eq 'lobby') { "signed_in:lobby_create mode=$menuMode;members=2:lobby_act what=ready" }
                          else { "signed_in:queue kind=$Queue mode=$Mode;queue=found+1:accept" }
    $how = @('--play', $Game)
    $howA = @()
}
$onlyA = @($EnvA -split ';' | Where-Object { $_ -like '*=*' })  # not -match: it would set $Matches, a parameter here
foreach ($pair in $onlyA) { $k, $v = $pair -split '=', 2; Set-Item "env:$k" $v }
$acceptArgs = if ($Menus) { @() } else { @('--auto-accept', '3') }
$la = Start-Process -FilePath $launcher -ArgumentList (@('--config', "`"$work\a\mk3d-launcher.ini`"", '--user', $userA, '--register') + $how + $howA + @('--game', $Game, '--mode', $Mode, '--character', $CharA) + $acceptArgs) -PassThru
foreach ($pair in $onlyA) { Remove-Item "env:$(($pair -split '=', 2)[0])" -ErrorAction SilentlyContinue }
Start-Sleep -Seconds ([Math]::Max(1, $DelayB))
Set-Item "env:${x}_INPUT" $InputB
$onlyB = @($EnvB -split ';' | Where-Object { $_ -like '*=*' })
foreach ($pair in $onlyB) { $k, $v = $pair -split '=', 2; Set-Item "env:$k" $v }
$how = if ($Queue -eq 'lobby') { @('--lobby', 'join', '--lobby-name', "e2e$stamp", '--lobby-matches', "$Matches", '--lobby-code-file', "`"$work\lobby-code.txt`"") } else { $queueArgs }
if ($DeathTraps -and $Queue -ne 'lobby') { $how += @('--death-traps', $DeathTraps) }
$acceptArgs = @('--auto-accept', "$AcceptB")
if ($Menus -and -not $MenusOnlyA) {
    $how = @('--play', $Game)
    $acceptArgs = @()
    $join = if ($MenusJoin -eq 'code' -or $Mode -eq 'sparring') { 'code={code}' } else { 'code={first}' }
    $listFirst = if ($join -eq 'code={first}') { 'signed_in+2:lobbies;listed' } else { 'code' }
    $env:MK3D_FAKE_ASKS = if ($Queue -eq 'lobby') { "${listFirst}:lobby_join $join;action=ready+1:lobby_act what=ready" }
                          elseif ($AcceptB -ge 0) { "signed_in:queue kind=$Queue mode=$Mode;queue=found+${AcceptB}:accept" }
                          else { "signed_in:queue kind=$Queue mode=$Mode" }
}
$lb = Start-Process -FilePath $launcher -ArgumentList (@('--config', "`"$work\b\mk3d-launcher.ini`"", '--user', $userB, '--register') + $how + @('--game', $Game, '--mode', $Mode, '--character', $CharB) + $acceptArgs) -PassThru
foreach ($pair in $onlyB) { Remove-Item "env:$(($pair -split '=', 2)[0])" -ErrorAction SilentlyContinue }
$lc = $null
if ($Watch) {
    Start-Sleep -Seconds ([Math]::Max(1, $WatchDelay))
    Remove-Item "env:${x}_INPUT" -ErrorAction SilentlyContinue  # a spectator's game takes no player's input
    $lc = Start-Process -FilePath $launcher -ArgumentList (@('--config', "`"$work\c\mk3d-launcher.ini`"", '--user', "e2eC$stamp", '--register', '--lobby', 'watch', '--lobby-name', "e2e$stamp", '--lobby-code-file', "`"$work\lobby-code.txt`"", '--game', $Game, '--mode', $Mode)) -PassThru
}
foreach ($k in $vars) { Remove-Item "env:$k" -ErrorAction SilentlyContinue }
"server pid $($server.Id), launchers $($la.Id) $($lb.Id)$(if ($lc) { " $($lc.Id)" }), accounts $userA / $userB$(if ($lc) { " / e2eC$stamp (watching)" })"
$t0 = Get-Date
$seen = @{}
$lastOf = @{}  # each player's game's last status
$back = if ($Queue -eq 'lobby') { 'ready*' } else { 'ready' }  # -Menus: where the games end up after the matches
$results = 0
$watched = 0
$inMatchA = $null
$quit = $false
$goAt = $null
while (((Get-Date) - $t0).TotalSeconds -lt $Seconds) {
    foreach ($s in Get-ChildItem -Path "$work\a\sessions", "$work\b\sessions", "$work\c\sessions" -Directory -ErrorAction SilentlyContinue) {
        $f = Join-Path $s.FullName 'status.txt'
        if (-not (Test-Path $f)) { continue }
        $line = (Get-Content $f -TotalCount 1 -ErrorAction SilentlyContinue)
        $key = "$($s.Parent.Parent.Name)/$($s.Name)"
        if ($line -and $seen[$key] -ne $line) {
            $seen[$key] = $line
            $lastOf[$s.Parent.Parent.Name] = $line
            "{0,6:N1}s {1}: {2}" -f ((Get-Date) - $t0).TotalSeconds, $key, $line
            if ($line -like 'result*' -and $key -like 'c/*') { $watched++ }
            elseif ($line -like 'result*') { $results++ }
            if ($line -like 'in_match*' -and $key -like 'a/*' -and -not $inMatchA) { $inMatchA = Get-Date }
        }
    }
    if ($QuitA -gt 0 -and $inMatchA -and -not $quit -and ((Get-Date) - $inMatchA).TotalSeconds -ge $QuitA) {
        $quit = $true
        $gameA = @(Get-CimInstance Win32_Process -ErrorAction SilentlyContinue | Where-Object { $_.ParentProcessId -eq $la.Id })
        foreach ($g in $gameA) { Stop-Process -Id $g.ProcessId -Force -ErrorAction SilentlyContinue }
        "{0,6:N1}s A's game closed (pid {1}), as Alt+F4 would" -f ((Get-Date) - $t0).TotalSeconds, (($gameA | ForEach-Object { $_.ProcessId }) -join ' ')
    }
    if ($CloseA -gt 0 -and $inMatchA -and -not $quit -and ((Get-Date) - $inMatchA).TotalSeconds -ge $CloseA) {
        $quit = $true
        $gameA = @(Get-CimInstance Win32_Process -ErrorAction SilentlyContinue | Where-Object { $_.ParentProcessId -eq $la.Id })
        foreach ($g in $gameA) { $p = Get-Process -Id $g.ProcessId -ErrorAction SilentlyContinue; if ($p) { [void]$p.CloseMainWindow() } }
        "{0,6:N1}s A's game window closed (pid {1})" -f ((Get-Date) - $t0).TotalSeconds, (($gameA | ForEach-Object { $_.ProcessId }) -join ' ')
    }
    if ($CrashA -gt 0 -and $inMatchA -and -not $quit -and ((Get-Date) - $inMatchA).TotalSeconds -ge $CrashA) {
        # a thread started at address 0 in A's game: an access violation its crash handler takes, as a real crash
        $quit = $true
        Add-Type -Namespace E2e -Name Crash -MemberDefinition @'
[DllImport("kernel32.dll")] public static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
[DllImport("kernel32.dll")] public static extern IntPtr CreateRemoteThread(IntPtr p, IntPtr a, UIntPtr s, IntPtr start, IntPtr arg, uint flags, IntPtr id);
'@ -ErrorAction SilentlyContinue
        $gameA = @(Get-CimInstance Win32_Process -ErrorAction SilentlyContinue | Where-Object { $_.ParentProcessId -eq $la.Id })
        foreach ($g in $gameA) {
            $h = [E2e.Crash]::OpenProcess(0x1F0FFF, $false, $g.ProcessId)
            [void][E2e.Crash]::CreateRemoteThread($h, [IntPtr]::Zero, [UIntPtr]::Zero, [IntPtr]::Zero, [IntPtr]::Zero, 0, [IntPtr]::Zero)
        }
        "{0,6:N1}s A's game made to crash (pid {1})" -f ((Get-Date) - $t0).TotalSeconds, (($gameA | ForEach-Object { $_.ProcessId }) -join ' ')
    }
    # the server's RESULT lines count the matches done (a game's result status can last less than a poll); a ranked
    # set is done when the server closes it
    $serverLog = @(Get-Content "$work\server\err.txt", "$work\server\out.txt" -ErrorAction SilentlyContinue)
    if ($QuitABeforeFight -gt 0 -and -not $goAt -and @($serverLog | Select-String -Pattern ' go: ').Count -ge $QuitAMatch) { $goAt = Get-Date }
    if ($QuitABeforeFight -gt 0 -and $goAt -and -not $quit -and ((Get-Date) - $goAt).TotalSeconds -ge $QuitABeforeFight) {
        $quit = $true
        $gameA = @(Get-CimInstance Win32_Process -ErrorAction SilentlyContinue | Where-Object { $_.ParentProcessId -eq $la.Id })
        foreach ($g in $gameA) { Stop-Process -Id $g.ProcessId -Force -ErrorAction SilentlyContinue }
        "{0,6:N1}s A's game closed before the fight (pid {1})" -f ((Get-Date) - $t0).TotalSeconds, (($gameA | ForEach-Object { $_.ProcessId }) -join ' ')
    }
    $done = @($serverLog | Select-String -Pattern 'RESULT match=').Count
    $finished = if ($Queue -eq 'ranked') { @($serverLog | Select-String -Pattern 'SET \S+ over').Count -ge 1 }
                else { $results -ge 2 * $Matches -or $done -ge $Matches }
    if ($QuitA -gt 0 -or $CrashA -gt 0 -or $CloseA -gt 0) {
        # and the Kasual rematches asked for after it, each with a result
        $finished = @($serverLog | Select-String -Pattern 'ABANDONED match=').Count -ge 1 -and $done -ge $Rematches
    }
    if ($QuitABeforeFight -gt 0) { $finished = $done -ge ($Matches - 1) -and $quit }  # the first one never plays
    # the player's own games: back at their online menu after the matches (the series left, the lobby's match parked)
    if ($Menus) { $finished = ($results -ge 2 * $Matches -or $done -ge $Matches) -and $lastOf['a'] -like $back -and $lastOf['b'] -like $back }
    # (a lobby's match ends with both games held on their select screen for its next one: "ready at=select")
    if ($Watch) { $finished = $finished -and $watched -ge $(if ($QuitABeforeFight -gt 0) { $Matches - 1 } else { $Matches }) }  # the spectator runs behind
    if ($finished) { Start-Sleep -Seconds 12; break }
    Start-Sleep -Milliseconds 250
}
$who = @('a', 'b') + $(if ($Watch) { @('c') } else { @() })
"--- launcher logs (last lines)"
foreach ($s in $who) { Get-Content "$work\$s\mk3d-launcher.log" -Tail 8 -ErrorAction SilentlyContinue | ForEach-Object { "[$s] $_" } }
"--- match starts (the fighters each game was given; empty: picked on the select screen)"
foreach ($s in $who) {
    Get-ChildItem -Path "$work\$s\sessions" -Directory -ErrorAction SilentlyContinue | ForEach-Object {
        # a game older than its session log has none (Select-String stops the script on a missing path)
        $log = Join-Path $_.FullName 'game.log'
        if (Test-Path $log) {
            Select-String -Path $log -Pattern 'link: start|link: arena|netplay: arena|costume|picked character|death traps|watching|DESYNC|leaving the match|differ|menu: ' | ForEach-Object { "[$s] $($_.Line)" }
        }
    }
}
"--- server log (matches and results)"
Get-Content "$work\server\err.txt", "$work\server\out.txt" -ErrorAction SilentlyContinue | Select-String -Pattern 'match|result|elo|report|set |series' | Select-Object -Last 16 | ForEach-Object { $_.Line }
# only what this run started: the two launchers and the games they started
$ls = @($la, $lb) + @($lc | Where-Object { $_ })
$games = @(Get-CimInstance Win32_Process -ErrorAction SilentlyContinue | Where-Object { $_.ParentProcessId -in @($ls | ForEach-Object { $_.Id }) } | ForEach-Object { $_.ProcessId })
if ($LeaveLobbyA -or $LeaveLobbyAInMatch -gt 0) {
    "--- A left the lobby"
    Get-Content "$work\a\mk3d-launcher.log" -ErrorAction SilentlyContinue | Select-String -Pattern 'leaving lobby|Left the lobby' | ForEach-Object { "[a] $($_.Line)" }
    $gamesA = @(Get-CimInstance Win32_Process -ErrorAction SilentlyContinue | Where-Object { $_.ParentProcessId -eq $la.Id })
    "A's games still running: $($gamesA.Count)$(if ($gamesA) { ' (' + (($gamesA | ForEach-Object { $_.Name }) -join ' ') + ')' })"
}
foreach ($p in $ls) { if (-not $p.HasExited) { $p.CloseMainWindow() | Out-Null } }
Start-Sleep -Seconds 4
foreach ($id in @($ls | ForEach-Object { $_.Id }) + $games) { Stop-Process -Id $id -Force -ErrorAction SilentlyContinue }
if (-not $server.HasExited) { Stop-Process -Id $server.Id -Force }
if ($Watch) {
    "--- the spectator's frames against A's (the last run of every frame, the games closed)"
    foreach ($w in Get-ChildItem -Path $work -Filter 'net-w-*.log' -ErrorAction SilentlyContinue) {
        $a = Join-Path $work ($w.Name -replace '^net-w-', 'net-0-')
        if (Test-Path $a) { & $py -I (Join-Path $root 'tools\py\rbcmp.py') $a $w.FullName | Select-Object -First 3 }
    }
}
"done"
