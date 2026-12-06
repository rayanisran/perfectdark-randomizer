@echo off
rem Opens the randomizer launcher (settings, race codes, PLAY) from the source tree.
cd /d "%~dp0"
start "" pythonw -m randomizer.launcher
