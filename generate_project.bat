@echo off
rem Generates the Visual Studio solution with premake into ..\cache\build.
rem   generate_project.bat            picks vs2026 or vs2022 from the newest installed Visual Studio
rem   generate_project.bat vs2022     forces a specific premake action
rem Set BQ_CACHE_DIR to put cache\ somewhere other than the workspace folder.
rem Set BQ_NO_PAUSE=1 to skip the "press any key" prompt (CI / scripted use).
rem Open the result: ..\cache\build\BlockQuest.slnx (vs2026) or BlockQuest.sln (vs2022)
setlocal
set "SELF=%~f0"
cd /d "%~dp0"

set "PREMAKE=%~dp0tools\premake\windows\premake5.exe"
if not exist "%PREMAKE%" (
    echo premake5.exe not found at "%PREMAKE%".
    goto :fail
)

rem Cache folder (same default as the PowerShell scripts).
if defined BQ_CACHE_DIR (
    set "CACHE=%BQ_CACHE_DIR%"
) else (
    set "CACHE=%~dp0..\cache"
)
if not exist "%CACHE%" mkdir "%CACHE%"
for %%I in ("%CACHE%") do set "CACHE=%%~fI"

rem Premake action: from the argument, else from the newest Visual Studio install.
set "ACTION=%~1"
if not defined ACTION call :detect_vs

echo Generating %ACTION% solution into "%CACHE%\build"...
"%PREMAKE%" --file=premake5.lua "--cache-dir=%CACHE%" %ACTION%
if errorlevel 1 (
    echo premake failed.
    goto :fail
)

echo.
set "SLN=%CACHE%\build\BlockQuest.sln"
if /i "%ACTION%"=="vs2026" set "SLN=%CACHE%\build\BlockQuest.slnx"
echo Done. Open "%SLN%" in Visual Studio.
call :maybe_pause
endlocal
exit /b 0

:detect_vs
set "ACTION=vs2026"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo vswhere.exe not found - is Visual Studio 2026 or 2022 with the C++ workload installed?
    echo Defaulting to %ACTION%.
    exit /b 0
)
set "VSVER="
for /f "usebackq delims=" %%V in (`"%VSWHERE%" -latest -prerelease -products * -property catalog_productLineVersion`) do set "VSVER=%%V"
if "%VSVER%"=="2022" set "ACTION=vs2022"
exit /b 0

:fail
call :maybe_pause
endlocal
exit /b 1

rem Keep the window open when launched by double-click from Explorer.
:maybe_pause
if defined BQ_NO_PAUSE exit /b 0
echo %cmdcmdline% | find /i "%SELF%" >nul && pause
exit /b 0
