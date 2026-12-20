@echo off
rem Tests DJBotNowPlaying.dll in a stand-in VirtualDJ (test_host.cpp): loads it, answers with made-up decks, checks its file.
setlocal
cd /d "%~dp0"
set "VS="
for %%e in (Community Professional Enterprise BuildTools) do (
  if not defined VS if exist "%ProgramFiles%\Microsoft Visual Studio\2022\%%e\VC\Auxiliary\Build\vcvars64.bat" set "VS=%ProgramFiles%\Microsoft Visual Studio\2022\%%e"
)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
set "T=%TEMP%\djbot_plugin_test"
if not exist "%T%\Plugins64\AutoStart" mkdir "%T%\Plugins64\AutoStart"
if not exist "%T%\Plugins64\SoundEffect" mkdir "%T%\Plugins64\SoundEffect"
copy /y ..\djbot\DJBotNowPlaying.dll "%T%\Plugins64\AutoStart\" >nul
copy /y ..\djbot\DJBotNowPlaying.dll "%T%\Plugins64\SoundEffect\" >nul
cl /nologo /O2 /EHsc /MT /W3 /utf-8 test_host.cpp /Fe:"%T%\test_host.exe" /Fo:"%T%\test_host.obj" /link user32.lib >nul
if errorlevel 1 ( echo test_host didn't build & exit /b 1 )
"%T%\test_host.exe" "%T%"
