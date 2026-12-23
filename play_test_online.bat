@echo off
rem Play test with sign-in (Stage 16): a local Master Server, a game server behind it and a client on the
rem sign-in screen. What it does and keeps: scripts\play_test_online.ps1; the steps: docs\stages\STAGE_16_PLAYTEST.md.
rem   play_test_online.bat            build Dev and start all three
rem   play_test_online.bat old        the same world on key files: make an old character to claim
rem   play_test_online.bat client 2   one more client with an account of its own (3, 4, ... too)
setlocal
cd /d "%~dp0"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=all"
set "NUMBER=%~2"
if "%NUMBER%"=="" set "NUMBER=1"
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\play_test_online.ps1 -Mode %MODE% -Number %NUMBER%
if errorlevel 1 pause
endlocal
