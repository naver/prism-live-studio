@echo off

setlocal enabledelayedexpansion

set "SCRIPT_DIR=%~dp0"
for %%I in ("%SCRIPT_DIR%..\..") do set "SRC_DIR=%%~fI"

set "OBS_DIR=%SRC_DIR%\obs-studio"
set "PATCH_DIR=%SRC_DIR%\prism-live-studio\patches"
set "PATCH_BASENAME=obs-studio-changes"

if not exist "%OBS_DIR%" (
    echo obs-studio directory not found: "%OBS_DIR%"
    exit /b 1
)

git -C "%OBS_DIR%" rev-parse --is-inside-work-tree >nul 2>nul
if errorlevel 1 (
    echo obs-studio is not a git work tree: "%OBS_DIR%"
    exit /b 1
)

if not exist "%PATCH_DIR%" (
    mkdir "%PATCH_DIR%"
    if errorlevel 1 (
        echo failed to create patch directory: "%PATCH_DIR%"
        exit /b 1
    )
)

git -C "%OBS_DIR%" diff --quiet HEAD -- .
if not errorlevel 1 (
    echo no tracked changes found in "%OBS_DIR%"
    exit /b 0
)

set "PATCH_FILE="
for /l %%N in (1,1,9999) do (
    set "PATCH_PREFIX=0000%%N"
    set "PATCH_PREFIX=!PATCH_PREFIX:~-4!"
    dir /b /a-d "%PATCH_DIR%\!PATCH_PREFIX!-*.patch" >nul 2>nul
    if errorlevel 1 (
        set "PATCH_FILE=%PATCH_DIR%\!PATCH_PREFIX!-%PATCH_BASENAME%.patch"
        goto :found_patch_name
    )
)

echo failed to find an unused patch name in "%PATCH_DIR%"
exit /b 1

:found_patch_name
git -C "%OBS_DIR%" diff --binary HEAD --output="%PATCH_FILE%" -- .
if errorlevel 1 (
    echo failed to create patch: "%PATCH_FILE%"
    if exist "%PATCH_FILE%" del "%PATCH_FILE%"
    exit /b 1
)

git -C "%OBS_DIR%" apply --reverse --check "%PATCH_FILE%" >nul 2>nul
if errorlevel 1 (
    echo created patch, but reverse check failed: "%PATCH_FILE%"
    exit /b 1
)

echo created patch: "%PATCH_FILE%"
exit /b 0
