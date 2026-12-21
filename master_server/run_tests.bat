@echo off
setlocal
cd /d "%~dp0"

if not exist ".venv\Scripts\python.exe" (
    echo Virtual environment not found in .venv.
    echo Creating it and installing requirements...
    python -m venv .venv || goto :error
    ".venv\Scripts\python.exe" -m pip install -r requirements.txt || goto :error
)

echo Running Master Server tests...
".venv\Scripts\python.exe" -m pytest -v
set "EXIT_CODE=%ERRORLEVEL%"

echo.
pause
exit /b %EXIT_CODE%

:error
echo.
echo Setup failed. Make sure Python is installed and on your PATH.
pause
exit /b 1
