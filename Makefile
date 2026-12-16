# vlc-wav-loop: VLC 3.0 (Windows x64) 用 stream_filter プラグイン
# w64devkit (gcc, make) 前提。 使い方は README.md を参照。
#
#   make          プラグイン DLL をビルド (build/libwavloop_plugin.dll)
#   make test     WAV パーサの単体テスト (テスト用 WAV の生成を含む)
#   make vlc-check  実際の vlc.exe でループ展開されることを確認 (音は出さず、WAV ファイルへ書き出して照合)
#   make install  ユーザー領域 (%LOCALAPPDATA%\vlc-wav-loop\plugins) へコピー。 VLC のインストール先は触らない
#   make clean

VLC_VERSION ?= 3.0.23
# 実行中の VLC のバージョンと合わせる。インポートライブラリ生成用の libvlccore.dll の場所。
VLC_DIR     ?= C:/Program Files/VideoLAN/VLC
BUILD       ?= build
VLC_SRC     ?= $(BUILD)/vlc-$(VLC_VERSION)
PYTHON      ?= python
CC          ?= gcc

PLUGIN      := $(BUILD)/libwavloop_plugin.dll
TEST_EXE    := $(BUILD)/test_parse.exe
IMPLIB      := $(BUILD)/libvlccore.a
INSTALL_DIR ?= $(LOCALAPPDATA)/vlc-wav-loop/plugins/stream_filter

CFLAGS  ?= -O2 -g0
WARN    := -std=gnu11 -Wall -Wextra -Wno-unused-parameter
PLUGIN_DEFS := -D__PLUGIN__ -DMODULE_STRING=\"wavloop\"

.PHONY: all test vlc-check install clean headers
all: $(PLUGIN)

$(BUILD):
	mkdir -p $(BUILD)

# --- VLC 公式ソース tarball から include/ だけを取得 (sha256 検証あり)
$(VLC_SRC)/include/vlc_plugin.h: | $(BUILD)
	$(PYTHON) tools/fetch_vlc_headers.py $(VLC_VERSION) $(VLC_SRC)

headers: $(VLC_SRC)/include/vlc_plugin.h

# --- インストール済みの libvlccore.dll からインポートライブラリを生成 (DLL はコピーしない)
$(IMPLIB): | $(BUILD)
	cd $(BUILD) && gendef "$(VLC_DIR)/libvlccore.dll"
	cd $(BUILD) && dlltool -d libvlccore.def -l libvlccore.a

$(PLUGIN): src/wavloop.c src/wavloop_parse.c src/wavloop_parse.h $(VLC_SRC)/include/vlc_plugin.h $(IMPLIB)
	$(CC) -shared $(CFLAGS) $(WARN) $(PLUGIN_DEFS) -I$(VLC_SRC)/include -I$(VLC_SRC) \
		src/wavloop.c src/wavloop_parse.c -o $@ -L$(BUILD) -lvlccore -static-libgcc -s

# --- 単体テスト (VLC 不要)
$(TEST_EXE): tests/test_parse.c src/wavloop_parse.c src/wavloop_parse.h | $(BUILD)
	$(CC) $(CFLAGS) $(WARN) tests/test_parse.c src/wavloop_parse.c -o $@

test: $(TEST_EXE)
	$(PYTHON) tools/gen_test_wavs.py tests/data
	$(TEST_EXE) tests/data

# --- 実 VLC での確認 (音は出さず、WAV ファイルへ書き出して展開結果を照合)
vlc-check: $(PLUGIN)
	$(PYTHON) tools/check_vlc.py --vlc-dir "$(VLC_DIR)" --plugin $(PLUGIN) --work $(BUILD)/vlc-check

# --- ユーザー領域へコピーするだけ。 VLC 本体のフォルダには書き込まない。
install: $(PLUGIN)
	mkdir -p "$(INSTALL_DIR)"
	cp $(PLUGIN) "$(INSTALL_DIR)/"
	@echo Installed to $(INSTALL_DIR)
	@echo VLC 3.0 does not scan this folder by itself. Set VLC_PLUGIN_PATH to the parent folder, or use scripts/vlc-wavloop.cmd

clean:
	rm -rf $(BUILD)/*.dll $(BUILD)/*.exe $(BUILD)/*.a $(BUILD)/*.def $(BUILD)/vlc-check
