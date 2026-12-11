@echo off
rem Starts the game (after setup.bat has built it). Saves, settings.ini and run.log are in the play folder.
if not exist "%~dp0build-game\botw.exe" (
  echo The game is not built yet. Run setup.bat first.
  pause
  exit /b 1
)
if not exist "%~dp0play" mkdir "%~dp0play"
cd /d "%~dp0play"
"%~dp0build-game\botw.exe" 2> run.log
