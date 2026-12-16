# vlc-wav-loop

VLC 3.0 で WAV ファイルを再生するとき、WAV に埋め込まれたループポイント(`smpl` チャンク)を読み、その区間をサンプル精度・ギャップレスでループ再生する stream_filter プラグインです。ゲーム BGM などのループ素材の確認を想定しています。

## 仕組み

プラグインは VLC の stream_filter として WAV ファイルの手前に入り、`smpl` のループ区間 `[start, end]` を見つけると、ループ区間をバイト列の段階で繰り返した「仮想的な WAV」を後段の標準 WAV demuxer に渡します。

```
元の data:   [ 導入部 | ループ区間 | ループ後 ]
仮想 data:   [ 導入部 | ループ区間 | ループ区間 | ... (N 回) | ループ後 ]
```

デコーダへ渡るバイト列が途切れないため、継ぎ目にシークや再バッファリングが発生しません。ヘッダ部は元のままで、`data` チャンクのサイズ欄だけを展開後の長さに書き換えます。設計の詳細と他方式との比較は [docs/DESIGN.md](docs/DESIGN.md) を参照してください。

## 対応する WAV

- RIFF/WAVE。`smpl` チャンクがファイル内のどこにあっても(`data` の後ろでも)読めます。
- サンプル形式: PCM(8/16/24/32 bit)、IEEE float、A-law、μ-law。`WAVE_FORMAT_EXTENSIBLE` はサブフォーマットで判定します。
- 未知チャンクの読み飛ばし、奇数サイズチャンクの偶数パディング、壊れた(途中で切れた)チャンクに対応します。
- 非対応: RF64/BW64、ADPCM などブロック圧縮形式(サンプル位置とバイト位置が対応しないため)。非対応のファイルは何もせず、そのまま再生されます。
- `smpl` のループ種別(forward 以外)と、ループごとの `play_count` は使いません。回数はオプションで指定します。
- `cue` / `labl` は使いません。

## 必要なもの

- Windows x64、VLC 3.0.x(64 bit。3.0.23 で確認)
- macOS(arm64 / Intel x64)、VLC 3.0.x の公式 VLC.app。GitHub Actions でビルドしています(下の「macOS」)
- ビルドする場合: [w64devkit](https://github.com/skeeto/w64devkit)(gcc、make、gendef、dlltool)と Python 3

## ビルド

```
make          # build/libwavloop_plugin.dll を作る
make test     # WAV パーサの単体テスト (VLC 不要)
make vlc-check  # 実際の vlc.exe に読ませて展開結果を照合 (音は出ません)
```

- `make` は、VLC 公式の `vlc-3.0.23.tar.xz`(sha256 を固定して検証)から `include/` だけを `build/` に取り出してヘッダとして使います。VLC のソースやヘッダはリポジトリに含めません。
- `libvlccore.dll` のインポートライブラリは、インストール済みの DLL から `gendef` / `dlltool` で `build/` に生成します。DLL はコピーしません。
- VLC のインストール先が異なる場合は `make VLC_DIR="D:/Apps/VLC"` のように指定します。
- 別バージョンのヘッダを使う場合は `VLC_VERSION` を指定します。`tools/fetch_vlc_headers.py` の `SHA256` に公式の値を追記してください。
- tarball を自動取得できない環境では、`vlc-3.0.23.tar.xz` を `build/` に置いてから `make` してください。

## インストール

VLC 3.0 には、ユーザー領域のプラグインフォルダを自動で探す仕組みがありません。プラグインを読み込むのは、VLC のインストール先の `plugins` フォルダと、環境変数 `VLC_PLUGIN_PATH` に書かれたフォルダだけです(VLC 3.0.23 のソース `src/modules/bank.c` で確認)。`--plugin-path` というオプションもありません。そのため、次の手順で使います。VLC のインストール先には何も書き込みません。

1. `make install` で `%LOCALAPPDATA%\vlc-wav-loop\plugins\stream_filter\` にコピーします(`INSTALL_DIR` で変更可)。
2. 次のどちらかで VLC に場所を教えます。
   - 都度: `scripts\vlc-wavloop.cmd 曲.wav`(このプロセスだけ `VLC_PLUGIN_PATH` を設定して `vlc.exe` を起動します)。
   - 常時: ユーザー環境変数を設定します(`setx VLC_PLUGIN_PATH "%LOCALAPPDATA%\vlc-wav-loop\plugins"`)。以降に起動した VLC から有効になります。他の用途で `VLC_PLUGIN_PATH` を使っている場合は、`;` 区切りで追記してください。

プラグインのキャッシュ(`plugins.dat`)の再生成は不要です。キャッシュが無いフォルダは起動時にスキャンされます。`vlc --reset-plugins-cache` は VLC 本体の `plugins\plugins.dat` を書き換えようとするため、使わないでください。

アンインストールは、`%LOCALAPPDATA%\vlc-wav-loop` を削除し、設定した場合は環境変数を戻すだけです。

## macOS

Mac 版は GitHub Actions(`.github/workflows/build.yml`)でビルドします。`make` / `make test` は Windows と同じ手順で、拡張子は `.dylib`、リンクは `-dynamiclib -undefined dynamic_lookup`(VLC 本体が読み込み済みの libvlccore に実行時に結びつける)です。インストール手順は [docs/INSTALL-macos.txt](docs/INSTALL-macos.txt) にあります。VLC.app の中にはコピーしません。

- 確認できたこと(Actions の macOS ランナー、VLC 3.0.23 公式 dmg): 単体テスト、公式 VLC.app への `VLC_PLUGIN_PATH` 経由での読み込み、`make vlc-check` と同じ出力照合(arm64 / x64 とも合格)。公式 VLC.app は Hardened Runtime ですが `disable-library-validation` の権限が付いているため、ad-hoc 署名(arm64 ではリンカが自動で付ける)または未署名のプラグインを読み込めました。
- 未確認: 実機での耳での確認、GUI、シーク、ブラウザでダウンロードした場合の隔離属性(Gatekeeper)の影響。ダウンロードした場合は `xattr -dr com.apple.quarantine` で隔離属性を外してください。

## 使い方

`smpl` を含む WAV を開くと、自動でループ区間を繰り返します。ログ(`-vv`)には `loop 0 of 1: samples 200-599, repeats ...` のように出ます。

| オプション | 既定値 | 内容 |
| --- | --- | --- |
| `--wavloop-enable` / `--no-wavloop-enable` | 有効 | プラグインの ON/OFF |
| `--wavloop-count=N` | 0 | ループ区間の終端から先頭へ戻る回数。0 は無限 |
| `--wavloop-index=N` | 0 | `smpl` に複数のループがある場合に使う番号(0 始まり) |

例:

```
scripts\vlc-wavloop.cmd --wavloop-count=3 bgm.wav
scripts\vlc-wavloop.cmd --no-wavloop-enable bgm.wav
```

GUI では、環境変数を設定したあと「ツール → 設定 → すべて(詳細設定)→ 入力 / コーデック → ストリームフィルタ → wavloop」からも変更できます(GUI 経由は未確認です)。

## 制限事項

- 表示される長さと再生位置は展開後のものです。無限ループは、`data` チャンクの 32 bit サイズ欄に収まる約 4 GiB 分(例: 44.1 kHz / 16 bit / ステレオで約 6.7 時間)まで展開し、そこで終了します。
- シークバーは展開後の長さに対する位置になります。
- ループ区間が `data` の範囲外、`end < start` などの不正な `smpl` は無視し、そのまま再生します。
- ファイルの先頭と `smpl` の位置を読むため、シークできる入力(ローカルファイルなど)だけが対象です。
- ビルドと動作確認は Windows x64 / VLC 3.0.23 のみです。確認した範囲と未確認の範囲は [docs/DESIGN.md](docs/DESIGN.md) の「検証状況」にあります。

## テスト

- `tests/test_parse.c`: パーサと展開位置計算の単体テスト。`tools/gen_test_wavs.py` が作る自作の WAV(正弦波。smpl あり/なし、複数ループ、拡張チャンク、`WAVE_FORMAT_EXTENSIBLE`、偶数パディング、壊れたチャンクなど。`tests/data/`)と、期待値の `manifest.txt` を照合します。
- `tools/check_vlc.py`: 実際の `vlc.exe`(`--aout=afile` でファイルへ出力、`--ignore-config`)で、出力が期待どおりにバイト単位で展開されているかを確認します。起動した `vlc.exe` はタイムアウトで必ず終了させます。

## ライセンス

[MIT License](LICENSE)

ビルドには VLC 3.0 のヘッダ(LGPL-2.1-or-later)を使い、実行時は VLC の `libvlccore.dll` を動的にリンクします。VLC のヘッダや DLL はこのリポジトリに含めていません。バイナリを配布する場合の注意点は [docs/DESIGN.md](docs/DESIGN.md) の「ライセンス」を参照してください。
