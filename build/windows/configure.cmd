@echo off
setlocal

set "src=%~dp0..\..\src"
if not exist "%src%\obs-studio\CMakePresets.json" (
    echo Initialize the OBS Studio submodule before configuring. 1>&2
    exit /b 1
)

call "%src%\prism-live-studio\scripts\apply_patches.bat"
if errorlevel 1 exit /b 1
call "%src%\prism-live-studio\scripts\copy_themes.bat"
if errorlevel 1 exit /b 1

pushd "%src%\obs-studio" || exit /b 1
cmake --preset windows-x64 -DCMAKE_COMPILE_WARNING_AS_ERROR=OFF -DQT_NO_PRIVATE_MODULE_WARNING=ON
set "result=%ERRORLEVEL%"
popd
exit /b %result%
