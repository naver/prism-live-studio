@echo off

setlocal EnableExtensions DisableDelayedExpansion

set "ALIGN_TO_PROJECT_GITLINK=0"
if "%~1"=="" goto :use_project_defaults

set "OBS_STUDIO_DIR=%~1"
if "%~2"=="" goto :arguments_ready
set "PROJECT_ROOT=%~2"
set "ALIGN_TO_PROJECT_GITLINK=1"
goto :arguments_ready

:use_project_defaults
set "OBS_STUDIO_DIR=%~dp0..\..\obs-studio"
set "PROJECT_ROOT=%~dp0..\..\.."
set "ALIGN_TO_PROJECT_GITLINK=1"

:arguments_ready

for %%I in ("%OBS_STUDIO_DIR%") do set "OBS_STUDIO_DIR=%%~fI"
if not defined OBS_STUDIO_DIR (
	echo [OBS Reset] ERROR: The target path is empty. 1>&2
	exit /b 1
)

for %%I in ("%OBS_STUDIO_DIR%") do set "OBS_STUDIO_LEAF=%%~nxI"
if /I not "%OBS_STUDIO_LEAF%"=="obs-studio" (
	echo [OBS Reset] ERROR: Refusing to reset a directory not named obs-studio: "%OBS_STUDIO_DIR%". 1>&2
	exit /b 1
)

if not "%ALIGN_TO_PROJECT_GITLINK%"=="1" goto :project_baseline_resolved
call :resolve_project_baseline
if ERRORLEVEL 1 exit /b 1

:project_baseline_resolved

if exist "%OBS_STUDIO_DIR%\." goto :prepare_existing_target
if "%ALIGN_TO_PROJECT_GITLINK%"=="1" goto :checkout_recorded_submodules
echo [OBS Reset] ERROR: The target path does not exist: "%OBS_STUDIO_DIR%". 1>&2
exit /b 1

:prepare_existing_target
call :validate_obs_worktree
if ERRORLEVEL 1 exit /b 1

echo [OBS Reset] Removing tracked modifications and ordinary untracked files under "%OBS_STUDIO_DIR%".
echo [OBS Reset] Ignored files and directories will be preserved.
call :clean_obs_tree "prepare current"
if ERRORLEVEL 1 goto :reset_failed

:checkout_recorded_submodules
if "%ALIGN_TO_PROJECT_GITLINK%"=="1" goto :align_project_submodule
call :update_recursive_submodules
if ERRORLEVEL 1 goto :reset_failed
goto :finalize_obs_tree

:align_project_submodule
call :align_to_project_gitlink
if ERRORLEVEL 1 goto :reset_failed

:finalize_obs_tree
call :validate_obs_worktree
if ERRORLEVEL 1 exit /b 1
call :clean_obs_tree "finalize recorded"
if ERRORLEVEL 1 goto :reset_failed

echo [OBS Reset] Completed successfully.
exit /b 0

:reset_failed
echo [OBS Reset] ERROR: Failed to %RESET_STAGE% for "%OBS_STUDIO_DIR%". 1>&2
exit /b 1

:resolve_project_baseline
for %%I in ("%PROJECT_ROOT%") do set "PROJECT_ROOT=%%~fI"
if not exist "%PROJECT_ROOT%\." (
	echo [OBS Reset] ERROR: The project root does not exist: "%PROJECT_ROOT%". 1>&2
	exit /b 1
)

set "PROJECT_GIT_TOP_LEVEL="
for /f "usebackq delims=" %%I in (`git -C "%PROJECT_ROOT%" rev-parse --show-toplevel 2^>nul`) do set "PROJECT_GIT_TOP_LEVEL=%%~fI"
if not defined PROJECT_GIT_TOP_LEVEL (
	echo [OBS Reset] ERROR: Unable to resolve the project Git root: "%PROJECT_ROOT%". 1>&2
	exit /b 1
)
if /I not "%PROJECT_GIT_TOP_LEVEL%"=="%PROJECT_ROOT%" (
	echo [OBS Reset] ERROR: The project path is not its Git worktree root: "%PROJECT_ROOT%". 1>&2
	exit /b 1
)

for %%I in ("%PROJECT_ROOT%\src\obs-studio") do set "PROJECT_OBS_STUDIO_DIR=%%~fI"
if /I not "%PROJECT_OBS_STUDIO_DIR%"=="%OBS_STUDIO_DIR%" (
	echo [OBS Reset] ERROR: The target does not match the project's src\obs-studio submodule. 1>&2
	echo [OBS Reset] ERROR: Expected target: "%PROJECT_OBS_STUDIO_DIR%". 1>&2
	exit /b 1
)

set "EXPECTED_OBS_COMMIT="
for /f "usebackq delims=" %%I in (`git -C "%PROJECT_ROOT%" rev-parse "HEAD:src/obs-studio" 2^>nul`) do set "EXPECTED_OBS_COMMIT=%%I"
if not defined EXPECTED_OBS_COMMIT (
	echo [OBS Reset] ERROR: Unable to resolve HEAD:src/obs-studio from "%PROJECT_ROOT%". 1>&2
	exit /b 1
)
echo [OBS Reset] Main repository records OBS commit %EXPECTED_OBS_COMMIT%.
exit /b 0

:validate_obs_worktree
if not exist "%OBS_STUDIO_DIR%\." (
	echo [OBS Reset] ERROR: The target path does not exist: "%OBS_STUDIO_DIR%". 1>&2
	exit /b 1
)
git -C "%OBS_STUDIO_DIR%" rev-parse --show-toplevel >nul 2>&1
if ERRORLEVEL 1 (
	echo [OBS Reset] ERROR: The target is not a Git worktree: "%OBS_STUDIO_DIR%". 1>&2
	exit /b 1
)

set "GIT_TOP_LEVEL="
for /f "usebackq delims=" %%I in (`git -C "%OBS_STUDIO_DIR%" rev-parse --show-toplevel 2^>nul`) do set "GIT_TOP_LEVEL=%%~fI"
if not defined GIT_TOP_LEVEL (
	echo [OBS Reset] ERROR: Unable to resolve the Git top-level path: "%OBS_STUDIO_DIR%". 1>&2
	exit /b 1
)
if /I not "%GIT_TOP_LEVEL%"=="%OBS_STUDIO_DIR%" (
	echo [OBS Reset] ERROR: The target is not the Git worktree root: "%OBS_STUDIO_DIR%". 1>&2
	echo [OBS Reset] ERROR: Resolved Git root: "%GIT_TOP_LEVEL%". 1>&2
	exit /b 1
)
exit /b 0

:clean_obs_tree
set "RESET_STAGE=%~1 OBS root"
git -C "%OBS_STUDIO_DIR%" reset --hard HEAD
if ERRORLEVEL 1 exit /b 1
git -C "%OBS_STUDIO_DIR%" clean -fd
if ERRORLEVEL 1 exit /b 1

set "RESET_STAGE=%~1 initialized recursive submodules"
git -C "%OBS_STUDIO_DIR%" submodule foreach --recursive "git reset --hard HEAD && git clean -fd"
if ERRORLEVEL 1 exit /b 1
exit /b 0

:update_recursive_submodules
set "RESET_STAGE=synchronize recursive submodule URLs"
git -C "%OBS_STUDIO_DIR%" submodule sync --recursive
if ERRORLEVEL 1 exit /b 1

set "RESET_STAGE=initialize and checkout recorded recursive submodule commits"
git -C "%OBS_STUDIO_DIR%" submodule update --init --recursive --force
if ERRORLEVEL 1 exit /b 1
exit /b 0

:align_to_project_gitlink
set "RESET_STAGE=synchronize the main repository OBS submodule URL"
git -C "%PROJECT_ROOT%" submodule sync -- "src/obs-studio"
if ERRORLEVEL 1 exit /b 1

set "RESET_STAGE=checkout main-repository-recorded OBS commit %EXPECTED_OBS_COMMIT%"
git -C "%PROJECT_ROOT%" submodule update --init --force -- "src/obs-studio"
if ERRORLEVEL 1 (
	echo [OBS Reset] ERROR: Commit %EXPECTED_OBS_COMMIT% is unavailable. Push it to the configured OBS remote or fetch it into the local submodule object database. 1>&2
	exit /b 1
)

set "ACTUAL_OBS_COMMIT="
for /f "usebackq delims=" %%I in (`git -C "%OBS_STUDIO_DIR%" rev-parse HEAD 2^>nul`) do set "ACTUAL_OBS_COMMIT=%%I"
if /I not "%ACTUAL_OBS_COMMIT%"=="%EXPECTED_OBS_COMMIT%" (
	echo [OBS Reset] ERROR: OBS commit mismatch. Expected %EXPECTED_OBS_COMMIT%, actual %ACTUAL_OBS_COMMIT%. 1>&2
	exit /b 1
)

call :update_recursive_submodules
if ERRORLEVEL 1 (
	echo [OBS Reset] ERROR: A recursive submodule commit recorded by OBS is unavailable. 1>&2
	exit /b 1
)
exit /b 0
