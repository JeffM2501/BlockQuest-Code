@echo off
rem Play test: builds Dev (incremental), starts a local server in its own window, then a client.
rem A workbench, forge, runeforge, campfire and alchemy table appear a few metres ahead of you (north).
rem Stage 4: a combat arena (training dummies, brutes) is a little east of spawn; Dev commands are
rem on (F3 Debug window: levels, class reset, spawn creatures).
rem Stage 5: a portal to the Sunken Crypt stands a few metres north-west of spawn (walk into it;
rem a second client that steps in within 10 s joins you). Camps and ruins have creatures.
rem Stage 6A: progress is saved in cache\server\world_<seed> (stop the server and start it again:
rem you keep everything). Two merchants stand a few metres south-west of spawn. Enter opens chat.
rem Stage 6B: the screens are the new game UI (assets\ui; edit theme.json while playing to restyle).
rem Stage 9: a campfire and an alchemy table join the stations; a Banker stands with the merchants.
rem   New characters get potions, bandages, food and ingredients (docs\stages\STAGE_9_PLAYTEST.md).
rem Stage 10: a Temple Priest (bind point) stands past the Banker. M: world map, Shift+P: skills,
rem   F3 Dev panel: Skills 1/10/50. Towns have Caravan Masters (docs\stages\STAGE_10_PLAYTEST.md).
rem Stage 11: F3 Dev panel: Rep Hostile..Exalted; World panel: Time of day + Set on server (shifts).
rem   Towns: guards, bounty boards and the Artificer in the adventurers' guild, the biome chains'
rem   quest-givers at the green, yellow and blue stalls (docs\stages\STAGE_11_PLAYTEST.md).
rem Stage 12: a mailbox stands with the stations; O: Social window, G: company window. F3 Dev panel:
rem   +1000 gold. Charter a company at a town's Guildmaster; lease a hall from its Hall Clerk
rem   (docs\stages\STAGE_12_PLAYTEST.md).
rem Stage 13: a Broker stands past the Temple Priest (the market: list, search, buy). Towns have a
rem   pawn shop, an alchemist, a wholesaler, a Broker, a Bazaar with stalls and a Consigner. Dev
rem   commands: /market tick, /economy (docs\stages\STAGE_13_PLAYTEST.md).
rem Stage 14: four classes (the Rogue is new), paths at 10, specialisations at 20, cap 30. P: Talents
rem   tab; F3 Dev panel: Level 30, Reset class. "gear" adds a dagger, bow, staff and set seals for the
rem   Artificer; the Guildmaster resets talents (docs\stages\STAGE_14_PLAYTEST.md).
rem Stage 15: a waiting room for every dungeon stands north-west of spawn, 8 m apart going west
rem   (--dungeon-portal all); the world map names each dungeon's portals with its level.
rem   A Stablemaster stands past the Broker (--dev-stables). F3 Dev panel: a world boss's spawn
rem   button raises it 15 m ahead as the real thing; a rare's spawns it. "gear" adds a fishing rod
rem   (docs\stages\STAGE_15_PLAYTEST.md).
rem   play_test.bat          players join with the starter kit (materials, stations, runes)
rem   play_test.bat gear     also join fully equipped (and the Stage 14 weapons and seals)
rem   play_test.bat fresh    empty inventory, gather everything yourself
rem Close the client, then close the server window (or press Ctrl+C in it).
setlocal
cd /d "%~dp0"

set "KIT=--starter-kit"
if /i "%~1"=="gear"  set "KIT=--starter-kit --demo-gear"
if /i "%~1"=="fresh" set "KIT="

set "BIN=%~dp0..\cache\build\bin\Dev-x64"

rem A server or client still running from an earlier play test locks its .exe, and the link fails.
powershell -NoProfile -Command "$b=[IO.Path]::GetFullPath('%BIN%'); $p=Get-Process Server,Client -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith($b,'OrdinalIgnoreCase') }; if ($p) { $p | ForEach-Object { Write-Host ('Still running: {0} (PID {1})' -f $_.Path,$_.Id) }; exit 1 }; exit 0"
if errorlevel 1 (
    echo Close the server window ^(or end those processes in Task Manager^), then run this again.
    pause
    exit /b 1
)

echo Building Dev (Server, Client)...
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build.ps1 -Config Dev -Target Server,Client
if errorlevel 1 (
    echo Build failed.
    pause
    exit /b 1
)

echo Starting server...
start "BlockQuest Server" "%BIN%\Server\Server.exe" --bind 127.0.0.1 --start-place origin --spawn-stations --combat-arena --dev-commands --dungeon-portal all --debug-paths --dev-vendors --dev-broker --dev-stables --no-aggro %KIT%

rem Give the server a moment to load content and open the port.
timeout /t 3 /nobreak >nul

echo Starting client...
start "BlockQuest Client" /d "%~dp0" "%BIN%\Client\Client.exe" --connect 127.0.0.1:27015 --name Tester

endlocal
