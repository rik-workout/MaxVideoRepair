@echo off
rem build.cmd          - Release, program goes to bin
rem build.cmd debug    - Debug, program stays in build\debug
rem build.cmd test     - Release with test hooks, program stays in build\test
cd /d "%~dp0"
set "PATH=%~dp0.tools\cmake\bin;%~dp0.tools\ninja;%PATH%"
set "PROFILE=release"
if /i "%~1"=="debug" set "PROFILE=debug"
if /i "%~1"=="test" set "PROFILE=test"
if not exist "build\%PROFILE%\build.ninja" cmake --preset %PROFILE% || exit /b 1
cmake --build build\%PROFILE% || exit /b 1
echo.
if "%PROFILE%"=="release" (echo Done: bin\MaxVideoRepair.exe) else (echo Done: build\%PROFILE%\MaxVideoRepair.exe)
