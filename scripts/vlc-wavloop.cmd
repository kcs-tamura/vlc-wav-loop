@echo off
rem vlc-wav-loop: start VLC with this plugin loaded (this process only).
rem   scripts\vlc-wavloop.cmd [VLC arguments / files ...]
rem Does not modify the VLC install folder or user settings.
rem Adds the folder populated by "make install" to VLC_PLUGIN_PATH for this vlc.exe only.
rem Set VLC_EXE beforehand if VLC is installed elsewhere.

setlocal
if not defined VLC_EXE set "VLC_EXE=%ProgramFiles%\VideoLAN\VLC\vlc.exe"
set "WAVLOOP_PLUGINS=%LOCALAPPDATA%\vlc-wav-loop\plugins"

if not exist "%VLC_EXE%" (
    echo vlc.exe not found: %VLC_EXE%
    exit /b 1
)
if not exist "%WAVLOOP_PLUGINS%\stream_filter\libwavloop_plugin.dll" (
    echo Plugin not installed: run "make install" first.
    exit /b 1
)

if defined VLC_PLUGIN_PATH (
    set "VLC_PLUGIN_PATH=%VLC_PLUGIN_PATH%;%WAVLOOP_PLUGINS%"
) else (
    set "VLC_PLUGIN_PATH=%WAVLOOP_PLUGINS%"
)
"%VLC_EXE%" %*
