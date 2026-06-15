@echo off
REM build-android-tv.bat
REM
REM Windows wrapper for build-android-tv.sh. Locates a POSIX shell (Git Bash
REM is the de-facto Windows POSIX runtime; WSL also works) and forwards every
REM arg through unchanged. Gradle itself runs natively on Windows via
REM gradlew.bat — the bash layer is only here for the staging/overlay/sed
REM portion of the script, which is the same logic across platforms.

setlocal enabledelayedexpansion

REM ----- locate bash --------------------------------------------------------

set "BASH_EXE="

REM 1. PATH (works if user installed Git for Windows with PATH integration,
REM    or has Cygwin / MSYS2 bin/ on PATH).
where bash >NUL 2>&1
if not errorlevel 1 (
    for /f "delims=" %%I in ('where bash') do (
        set "BASH_EXE=%%I"
        goto :found
    )
)

REM 2. Git for Windows default locations.
if exist "%ProgramFiles%\Git\bin\bash.exe" (
    set "BASH_EXE=%ProgramFiles%\Git\bin\bash.exe"
    goto :found
)
if exist "%ProgramFiles(x86)%\Git\bin\bash.exe" (
    set "BASH_EXE=%ProgramFiles(x86)%\Git\bin\bash.exe"
    goto :found
)
if exist "%LocalAppData%\Programs\Git\bin\bash.exe" (
    set "BASH_EXE=%LocalAppData%\Programs\Git\bin\bash.exe"
    goto :found
)

REM 3. WSL fallback (uses default distro).
where wsl >NUL 2>&1
if not errorlevel 1 (
    set "BASH_EXE=wsl"
    set "USE_WSL=1"
    goto :found
)

echo [android-tv] ERROR: bash not found. Install Git for Windows (https://git-scm.com/download/win) 1>&2
echo [android-tv] ERROR: or enable WSL2 (https://learn.microsoft.com/windows/wsl/install). 1>&2
exit /b 10

:found

REM ----- locate the .sh script ---------------------------------------------

set "SCRIPT_DIR=%~dp0"
set "SH_SCRIPT=%SCRIPT_DIR%build-android-tv.sh"

if not exist "%SH_SCRIPT%" (
    echo [android-tv] ERROR: missing %SH_SCRIPT% 1>&2
    exit /b 11
)

REM ----- dispatch -----------------------------------------------------------
REM
REM Git Bash accepts Windows-style absolute paths in args; it normalises them
REM to /c/... internally. WSL needs an extra translation step, but the same
REM bash invocation works either way when the script is passed as a path
REM argument.

if defined USE_WSL (
    REM `wsl bash <script> <args...>` runs inside the default distro. Path
    REM args get converted via wslpath inside the script if needed — here we
    REM assume the SDK paths the user set are already WSL-side, since Gradle
    REM running on Windows via the .bat won't help inside WSL anyway. (If
    REM users hit this fallback, they should install Git for Windows instead.)
    "%BASH_EXE%" bash "%SH_SCRIPT%" %*
) else (
    "%BASH_EXE%" "%SH_SCRIPT%" %*
)

exit /b %ERRORLEVEL%
