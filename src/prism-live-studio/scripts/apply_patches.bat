@echo off

setlocal enabledelayedexpansion

set "SCRIPT_DIR=%~dp0"
for %%I in ("%SCRIPT_DIR%..\..") do set "SRC_DIR=%%~fI"

set "OBS_DIR=%SRC_DIR%\obs-studio"
set "PATCH_DIR=%SRC_DIR%\prism-live-studio\patches"

if not exist "%OBS_DIR%" (
    echo obs-studio directory not found: "%OBS_DIR%"
    exit /b 1
)

if not exist "%PATCH_DIR%" (
    echo patch directory not found: "%PATCH_DIR%"
    exit /b 1
)

dir /b /a-d "%PATCH_DIR%\*.patch" >nul 2>nul
if errorlevel 1 (
    echo no patch files found in "%PATCH_DIR%"
    exit /b 0
)

pushd "%OBS_DIR%" || exit /b 1

for /f "delims=" %%F in ('dir /b /a-d /on "%PATCH_DIR%\*.patch"') do (
    echo applying %%F
    git apply --check "%PATCH_DIR%\%%F" >nul 2>nul
    if not errorlevel 1 (
        git apply "%PATCH_DIR%\%%F"
        if errorlevel 1 (
            echo failed to apply %%F
            popd
            exit /b 1
        )
    ) else (
        git apply --reverse --check -C0 "%PATCH_DIR%\%%F" >nul 2>nul
        if not errorlevel 1 (
            echo already applied %%F
        ) else (
            echo failed to apply %%F
            echo --- Error details ---
            git apply --check "%PATCH_DIR%\%%F"
            echo ---------------------
            popd
            exit /b 1
        )
    )
)

popd

echo all patches applied.
exit /b 0
