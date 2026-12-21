@echo off
setlocal
cd /d "%~dp0"

if not exist ".venv\Scripts\python.exe" (
    echo Virtual environment not found in .venv.
    echo Creating it and installing requirements...
    python -m venv .venv || goto :error
    ".venv\Scripts\python.exe" -m pip install -r requirements.txt || goto :error
)

if not exist ".env" (
    if exist ".env.example" (
        echo No .env found. Copying .env.example to .env...
        copy /Y ".env.example" ".env" >nul
    )
)

echo.
echo Starting BlockQuest Master Server at http://127.0.0.1:8080
echo Interactive API docs: http://127.0.0.1:8080/docs
echo Press Ctrl+C to stop.
echo.

:loop
".venv\Scripts\python.exe" -m uvicorn main:app --host 127.0.0.1 --port 8080 --reload
set "EXIT_CODE=%ERRORLEVEL%"

echo.
echo Server stopped (exit code %EXIT_CODE%). Restarting in 5 seconds...
echo Close this window or press Ctrl+C to quit.
timeout /t 5 /nobreak >nul
goto :loop

:error
echo.
echo Setup failed. Make sure Python is installed and on your PATH.
pause
exit /b 1
