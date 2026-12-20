@echo off
setlocal enabledelayedexpansion
title Build PALTALK DJ BOT
cd /d "%~dp0"
rem The PALTALK DJ BOT. djbot\ is the bot and its window; paltalk\ is its link to Paltalk (posting, reading the chat, !dot).
set "OUT=PALTALK DJ BOT Created by SodaDaPimp.exe"
set "SRC=djbot\dj_main_win.cpp djbot\dj_core.cpp paltalk\paltalk.cpp paltalk\parse.cpp paltalk\util.cpp paltalk\json.cpp paltalk\winapi_win.cpp paltalk\ui_win.cpp paltalk\menupic.cpp paltalk\png.cpp"
set "LIBS=-luser32 -lgdi32 -lcomctl32 -lole32 -loleaut32 -luxtheme -lshell32 -lcomdlg32 -lgdiplus -lshlwapi -ldwmapi -luuid -ladvapi32"
where g++ >nul 2>nul
if errorlevel 1 (
  echo This needs MinGW-w64 g++. See HOW TO BUILD.txt.
  pause
  exit /b 1
)
if not exist djbot\DJBotNowPlaying.dll (
  echo djbot\DJBotNowPlaying.dll ^(the VirtualDJ plugin^) is missing - build it first with vdjplugin\build_plugin.bat.
  if not defined NOPAUSE pause
  exit /b 1
)
set "SPECS="
if exist specs_nodm.txt set "SPECS=-specs=specs_nodm.txt"
set "RES="
where windres >nul 2>nul
if not errorlevel 1 (
  windres -I. djbot\djbot.rc -O coff -o dj_res.o
  if exist dj_res.o set "RES=dj_res.o"
)
echo Building PALTALK DJ BOT...
g++ !SPECS! -std=c++17 -O2 -fno-devirtualize -Ipaltalk -Idjbot -mwindows -municode -static -o "%OUT%" %SRC% %RES% %LIBS%
set "BUILD_ERR=!errorlevel!"
del dj_res.o >nul 2>nul
if not "!BUILD_ERR!"=="0" (
  echo The build failed - the messages above say why.
  if not defined NOPAUSE pause
  exit /b 1
)
echo.
echo Done: %~dp0%OUT%
echo It keeps djbot_config.json and a logs folder next to itself.
if not defined NOPAUSE pause
