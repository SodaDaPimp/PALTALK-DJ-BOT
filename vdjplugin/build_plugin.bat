@echo off
rem Builds the DJ Bot's VirtualDJ plugin (DJBotNowPlaying.dll, 64-bit) with Visual C++ - the compiler VirtualDJ itself is built
rem with, so the plugin's class matches VirtualDJ's exactly. Needs Visual Studio 2022 (or its Build Tools) with C++.
rem The DLL goes into ..\djbot\, where Build DJ Bot.bat puts it inside the bot (its Install VirtualDJ plugin button).
setlocal
cd /d "%~dp0"
set "VS="
for %%e in (Community Professional Enterprise BuildTools) do (
  if not defined VS if exist "%ProgramFiles%\Microsoft Visual Studio\2022\%%e\VC\Auxiliary\Build\vcvars64.bat" set "VS=%ProgramFiles%\Microsoft Visual Studio\2022\%%e"
  if not defined VS if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\%%e\VC\Auxiliary\Build\vcvars64.bat" set "VS=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\%%e"
)
if not exist "%VS%\VC\Auxiliary\Build\vcvars64.bat" (
  echo Visual Studio with C++ wasn't found.
  if not defined NOPAUSE pause
  exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
cl /nologo /O2 /EHsc /MT /W3 /LD /utf-8 djbot_vdj.cpp /Fe:..\djbot\DJBotNowPlaying.dll /link user32.lib
set "ERR=%errorlevel%"
del djbot_vdj.obj ..\djbot\DJBotNowPlaying.exp ..\djbot\DJBotNowPlaying.lib >nul 2>nul
if not "%ERR%"=="0" (
  echo The plugin build failed.
  if not defined NOPAUSE pause
  exit /b 1
)
echo Done: djbot\DJBotNowPlaying.dll
if not defined NOPAUSE pause
