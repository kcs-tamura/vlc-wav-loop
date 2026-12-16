#!/bin/sh
# vlc-wav-loop (macOS): start VLC with this plugin loaded (this process only).
#   scripts/vlc-wavloop.sh [VLC arguments / files ...]
# Does not modify VLC.app or user settings. Run "make install" first, or set WAVLOOP_PLUGINS
# to a folder that contains stream_filter/libwavloop_plugin.dylib.
# Set VLC_EXE if VLC is installed elsewhere.

VLC_EXE="${VLC_EXE:-/Applications/VLC.app/Contents/MacOS/VLC}"
WAVLOOP_PLUGINS="${WAVLOOP_PLUGINS:-$HOME/Library/Application Support/vlc-wav-loop/plugins}"

if [ ! -x "$VLC_EXE" ]; then
    echo "VLC not found: $VLC_EXE" >&2
    exit 1
fi
if [ ! -f "$WAVLOOP_PLUGINS/stream_filter/libwavloop_plugin.dylib" ]; then
    echo "Plugin not installed: $WAVLOOP_PLUGINS/stream_filter/libwavloop_plugin.dylib" >&2
    exit 1
fi

if [ -n "$VLC_PLUGIN_PATH" ]; then
    VLC_PLUGIN_PATH="$VLC_PLUGIN_PATH:$WAVLOOP_PLUGINS"
else
    VLC_PLUGIN_PATH="$WAVLOOP_PLUGINS"
fi
export VLC_PLUGIN_PATH
exec "$VLC_EXE" "$@"
