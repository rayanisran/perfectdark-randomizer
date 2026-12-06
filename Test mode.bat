@echo off
rem Test mode: every mission open on every difficulty, every level mirrored.
rem Your own seed is set aside and comes back when the game closes.
cd /d "%~dp0"
start "" pythonw -m randomizer.testmode
