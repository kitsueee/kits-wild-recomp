@echo off
rem One-step setup: builds everything from your own game dump and starts the game. See setup.ps1 for options.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup.ps1" %*
if errorlevel 1 pause
