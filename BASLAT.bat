@echo off
chcp 65001 >nul
cd /d "%~dp0"
title RIFFTONE - ton cikarma studyosu
echo.
echo   RIFFTONE  -  sarkidan gitar tonu, Helix preseti
echo   ------------------------------------------------
if not exist tonx.exe (echo   tonx.exe bulunamadi. Once derleyin. & pause & exit /b 1)
if not exist tonx_server.exe (echo   tonx_server.exe bulunamadi. Once derleyin. & pause & exit /b 1)
if not exist tools\ffmpeg.exe echo   not: tools\ffmpeg.exe yok - MP3/M4A destegi kapali.
if not exist tools\yt-dlp.exe echo   not: tools\yt-dlp.exe yok - YouTube baglantisi kapali.
echo.
start "" http://127.0.0.1:8765
tonx_server.exe
pause
