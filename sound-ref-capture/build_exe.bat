@echo off
rem Builds dist\SoundRef_Capture.exe (one file, no console, no Python needed to run it).
rem Needs Python 3.10+ with PyInstaller:  py -3 -m pip install pyinstaller
cd /d "%~dp0"
py -3 -m PyInstaller --noconfirm --clean --onefile --windowed --name SoundRef_Capture ^
    --hidden-import setup_gui --hidden-import capture_ui --hidden-import obs_client ^
    sound_ref_capture.py
if errorlevel 1 (
    echo Build failed.
    pause
    exit /b 1
)
echo.
echo Built: %~dp0dist\SoundRef_Capture.exe
