@echo off
rem SoundRef capture launcher (Stream Deck, shortcut, REAPER action).
rem Needs Python 3.10+ (py launcher or python on PATH). Without Python, use SoundRef_Capture.exe.
title SoundRef Capture
where py >NUL 2>NUL
if not errorlevel 1 (
    py -3 "%~dp0sound_ref_capture.py" %*
    goto done
)
where python >NUL 2>NUL
if not errorlevel 1 (
    python "%~dp0sound_ref_capture.py" %*
    goto done
)
echo Python was not found. Use SoundRef_Capture.exe instead (no Python needed),
echo or install Python 3 from https://www.python.org/downloads/
pause
exit /b 1
:done
if errorlevel 1 pause
