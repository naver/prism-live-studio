@echo off

setlocal

set "SCRIPT_DIR=%~dp0"
for %%I in ("%SCRIPT_DIR%..\..") do set "SRC_DIR=%%~fI"

set "THEMES_SRC=%SRC_DIR%\prism-live-studio\themes"
set "THEMES_DEST=%SRC_DIR%\obs-studio\frontend\data\themes"

if not exist "%THEMES_SRC%" (
    echo theme source directory not found: "%THEMES_SRC%"
    exit /b 1
)

if not exist "%THEMES_DEST%" (
    mkdir "%THEMES_DEST%"
    if errorlevel 1 (
        echo failed to create theme destination directory: "%THEMES_DEST%"
        exit /b 1
    )
)

robocopy "%THEMES_SRC%" "%THEMES_DEST%" /E /IS /IT /R:3 /W:1
set "ROBOCOPY_EXIT=%ERRORLEVEL%"

if %ROBOCOPY_EXIT% GEQ 8 (
    echo failed to copy themes. robocopy exit code: %ROBOCOPY_EXIT%
    exit /b %ROBOCOPY_EXIT%
)

echo themes copied to "%THEMES_DEST%"
exit /b 0
