@echo off
rem SoundRef capture launcher (Stream Deck "Open" action, desktop shortcut...).
rem Opens the start window. Arguments are passed through, e.g. --setup.
rem The console stays open only if something went wrong, so you can read the error.
title SoundRef Capture
python "%~dp0sound_ref_capture.py" %*
if errorlevel 1 pause
