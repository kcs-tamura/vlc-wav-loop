# vlc-wav-loop: VLC 3.0 用 stream_filter プラグイン (Windows x64 / macOS)
# Windows: w64devkit (gcc, make)。 macOS: Xcode Command Line Tools (clang) と make。
# 使い方は README.md を参照。
#
#   make          プラグインをビルド (Windows: build/libwavloop_plugin.dll, macOS: build/libwavloop_plugin.dylib)
#   make test     WAV パーサの単体テスト (テスト用 WAV の生成を含む)
#   make vlc-check  実際の VLC でループ展開されることを確認 (音は出さず、WAV ファイルへ書き出して照合)
#   make install  ユーザー領域へコピー。 VLC のインストール先は触らない
#                 (Windows: %LOCALAPPDATA%\vlc-wav-loop\plugins, macOS: ~/Library/Application Support/vlc-wav-loop/plugins)
#   make clean

VLC_VERSION ?= 3.0.23
BUILD       ?= build
VLC_SRC     ?= $(BUILD)/vlc-$(VLC_VERSION)
CFLAGS      ?= -O2 -g0
WARN        := -std=gnu11 -Wall -Wextra -Wno-unused-parameter
PLUGIN_DEFS := -D__PLUGIN__ -DMODULE_STRING=\"wavloop\"
SRCS        := src/wavloop.c src/wavloop_parse.c

ifeq ($(OS),Windows_NT)
# --- Windows (w64devkit): libvlccore.dll からインポートライブラリを作ってリンクする
PYTHON      ?= python
CC          ?= gcc
VLC_DIR     ?= C:/Program Files/VideoLAN/VLC
VLC_EXE     ?= $(VLC_DIR)/vlc.exe
PLUGIN      := $(BUILD)/libwavloop_plugin.dll
TEST_EXE    := $(BUILD)/test_parse.exe
IMPLIB      := $(BUILD)/libvlccore.a
INSTALL_DIR ?= $(LOCALAPPDATA)/vlc-wav-loop/plugins/stream_filter
PIC         :=
PLUGIN_LINK := -shared -L$(BUILD) -lvlccore -static-libgcc -s
INSTALL_NOTE := VLC 3.0 does not scan this folder by itself. Set VLC_PLUGIN_PATH to the parent folder, or use scripts/vlc-wavloop.cmd
else
# --- macOS: VLC 本体が読み込み済みの libvlccore のシンボルを実行時に解決する (-undefined dynamic_lookup)
# VLC の Mac 版プラグインは lib*_plugin.dylib (VLC.app/Contents/MacOS/plugins/)。
PYTHON      ?= python3
VLC_EXE     ?= /Applications/VLC.app/Contents/MacOS/VLC
PLUGIN      := $(BUILD)/libwavloop_plugin.dylib
TEST_EXE    := $(BUILD)/test_parse
IMPLIB      :=
INSTALL_DIR ?= $(HOME)/Library/Application Support/vlc-wav-loop/plugins/stream_filter
PIC         := -fPIC
PLUGIN_LINK := -dynamiclib -undefined dynamic_lookup
INSTALL_NOTE := VLC 3.0 does not scan this folder by itself. Start VLC with VLC_PLUGIN_PATH set to the parent folder.
endif

.PHONY: all test vlc-check install clean headers
all: $(PLUGIN)

$(BUILD):
	mkdir -p $(BUILD)

# --- VLC 公式ソース tarball から include/ だけを取得 (sha256 検証あり)
$(VLC_SRC)/include/vlc_plugin.h: | $(BUILD)
	$(PYTHON) tools/fetch_vlc_headers.py $(VLC_VERSION) $(VLC_SRC)

headers: $(VLC_SRC)/include/vlc_plugin.h

# --- (Windows のみ) インストール済みの libvlccore.dll からインポートライブラリを生成 (DLL はコピーしない)
ifneq ($(IMPLIB),)
$(IMPLIB): | $(BUILD)
	cd $(BUILD) && gendef "$(VLC_DIR)/libvlccore.dll"
	cd $(BUILD) && dlltool -d libvlccore.def -l libvlccore.a
endif

$(PLUGIN): $(SRCS) src/wavloop_parse.h $(VLC_SRC)/include/vlc_plugin.h $(IMPLIB)
	$(CC) $(CFLAGS) $(WARN) $(PLUGIN_DEFS) $(PIC) -I$(VLC_SRC)/include -I$(VLC_SRC) \
		$(SRCS) -o $@ $(PLUGIN_LINK)

# --- 単体テスト (VLC 不要)
$(TEST_EXE): tests/test_parse.c src/wavloop_parse.c src/wavloop_parse.h | $(BUILD)
	$(CC) $(CFLAGS) $(WARN) tests/test_parse.c src/wavloop_parse.c -o $@

test: $(TEST_EXE)
	$(PYTHON) tools/gen_test_wavs.py tests/data
	$(TEST_EXE) tests/data

# --- 実 VLC での確認 (音は出さず、WAV ファイルへ書き出して展開結果を照合)
vlc-check: $(PLUGIN)
	$(PYTHON) tools/check_vlc.py --vlc-exe "$(VLC_EXE)" --plugin $(PLUGIN) --work $(BUILD)/vlc-check

# --- ユーザー領域へコピーするだけ。 VLC 本体のフォルダには書き込まない。
install: $(PLUGIN)
	mkdir -p "$(INSTALL_DIR)"
	cp $(PLUGIN) "$(INSTALL_DIR)/"
	@echo Installed to $(INSTALL_DIR)
	@echo $(INSTALL_NOTE)

clean:
	rm -rf $(BUILD)/*.dll $(BUILD)/*.dylib $(BUILD)/*.exe $(BUILD)/test_parse $(BUILD)/*.a $(BUILD)/*.def $(BUILD)/vlc-check
