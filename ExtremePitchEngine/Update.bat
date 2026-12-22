@echo off
rem Double-click: downloads the latest version of Extreme Pitch Engine into this folder.
setlocal
cd /d "%~dp0"
title Extreme Pitch Engine - update
set "URL=https://github.com/Jannots1/sound-tools/releases/download/epe-latest/ExtremePitchEngine_Windows.zip"
echo Downloading the latest version...
curl.exe -fL --retry 3 -o epe_update.zip "%URL%" || goto failed
"%SystemRoot%\System32\tar.exe" -xf epe_update.zip --strip-components 1 --exclude "*Update.bat" || goto failed
del epe_update.zip
echo.
echo UP TO DATE:
epe.exe --version
echo.
pause
exit /b 0

:failed
if exist epe_update.zip del epe_update.zip
echo.
echo The update did not work. Close epe.exe if it is running, check the connection, and try again.
echo.
pause
exit /b 1
