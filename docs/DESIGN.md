# 設計メモ

VLC 3.0.x で WAV の `smpl` ループを再生する方式の比較と、採用した方式の内容です。VLC の仕様は 3.0.x ブランチ(3.0.23 の公式 tarball)のソースとヘッダで確認しました。

## 方式の比較

| | A. Lua 拡張 / インターフェーススクリプト | B1. C の stream_filter(採用) | B2. C の demux ラッパー |
| --- | --- | --- | --- |
| 仕組み | 再生位置を監視し、終了位置で開始位置へシーク | demuxer へ渡すバイト列を、ループ区間で繰り返す | 独自の demux で WAV を読み、`es_out` へ送る |
| サンプル精度 | 出ない見込み | 出る(バイト列を直接つなぐ) | 出る |
| ギャップレス | 出ない見込み | 出る | 出る |
| 実装量 | 小さい | 小さい(約 250 行 + パーサ) | 大きい(WAV の fmt 解釈、チャンネル並べ替え等を `wav.c` から複製) |
| ビルド | 不要 | 必要(gcc + VLC ヘッダ) | 必要 |
| 配布 | `.lua` を置くだけ | DLL を置き、`VLC_PLUGIN_PATH` を設定 | 同左 |

### A. Lua 方式を採用しなかった理由

実装も計測もしていません。VLC 3.0 の Lua API ドキュメント(`share/lua/README.txt`)から次の点が分かっており、サンプル精度とギャップレスは期待できないと判断しました。

- 位置の取得と設定は `vlc.var.get/set(input, "time")` などの変数経由です。シークは入力スレッドへの要求として非同期に処理され、オーディオ出力のバッファの再構築を伴うと考えられます(ソースでの追跡まではしていません)。
- 終了位置の検出はポーリングです。`vlc.misc.mdate()` / `mwait()` は「インターフェーススクリプトのみ」と書かれており(`Misc (Interfaces only)`)、拡張からは使えません。拡張は定期実行の手段が乏しく、インターフェーススクリプトが必要になります。
- ポーリング間隔 + シーク処理の遅延の分だけ、終了位置を過ぎてから戻ります。ループ素材では、継ぎ目の欠落または重複が聴こえる可能性が高いです。

手軽さは魅力ですが、ループ素材の確認という目的には精度が足りないと考え、実装しませんでした。

### B2. demux ラッパーを採用しなかった理由

`wav.c` の処理(`fmt` の解釈、`WAVE_FORMAT_EXTENSIBLE`、チャンネル並べ替え、PTS 計算)を複製する必要があります。stream_filter なら、標準の WAV demuxer をそのまま使えます。

### 他のフック

- audio filter(デコード後): ファイル上の位置を知らないため、ループ位置をサンプル単位で扱えません。
- access_filter / stream_extractor: stream_filter と役割が重なり、WAV の中身を見て介入するなら stream_filter が標準的な位置です。

## 採用方式 (B1) の設計

VLC 3.0 の入力パイプラインは、access(`file`)→ stream_filter(自動で最大 16 段)→ demux です(`src/input/stream_filter.c` の `stream_FilterAutoNew`)。`set_capability("stream_filter", 60)` で登録すると、`prefetch` / `cache_read` / `record` などと同じ仕組みで、全ファイルに対して `Open` が呼ばれます。

1. `Open`: 先頭 12 バイトが `RIFF....WAVE` で、入力がシーク可能な場合だけ続けます。それ以外は `VLC_EGENERIC` を返して素通りします。自分の上に自分を重ねないよう、`p_source` の連鎖に自分の `pf_read` があれば断ります。
2. `smpl` の読み取り: `wavloop_parse()`(VLC 非依存)が、チャンクを順にたどって `fmt` / `data` / `smpl` を読みます。`smpl` が `data` の後ろにあっても、シークして読みます。
3. 計画: `wavloop_make_plan()` が、ループ位置をバイト位置に直します(`start * block_align`、`(end + 1) * block_align`)。仮想データ長は `data + 回数 * ループ長` です。無限(0)は、`data` チャンクの 32 bit サイズ欄に入る最大値までです。
4. 仮想ストリーム: ヘッダ部(`data` 本体の直前まで)はメモリに置き、`data` のサイズ欄と RIFF サイズだけを書き換えます。データ部は `wavloop_real_of()` で仮想位置を実位置に写して、元のストリームから読みます。ループ区間の終端に着くと、元のストリームをループ開始位置へシークします。
5. `STREAM_GET_SIZE` は仮想長を返します。標準の `wav` demuxer は、サイズ欄とストリーム長を比べて `data` の終端を決めるため、この組み合わせで展開後の長さまで再生されます(確認済み)。`DEMUX_SET_POSITION` によるシークも仮想位置で動く設計ですが、未検証です(下の「検証状況」)。
6. 後ろの `data` 以降のチャンク(`smpl`、`LIST` など)は仮想ストリームに含まれないため、音として再生されません。

PTS は WAV demuxer が自分のカウンタで増やすため、継ぎ目でも連続します。

### 使っている VLC の API(3.0.23 のヘッダで確認)

`vlc_plugin.h`(`vlc_module_begin`、`add_bool`、`add_integer_with_range`、`set_capability("stream_filter", ...)`)、`vlc_stream.h`(`stream_t` の `pf_read` / `pf_seek` / `pf_control` / `p_source` / `p_sys`、`vlc_stream_Peek/Read/Seek/Tell/Control/GetSize`、`STREAM_GET_SIZE`、`STREAM_CAN_SEEK`)、`vlc_common.h`(`var_InheritBool/Integer`、`msg_*`)。実装の参考に、同じ種類の標準モジュール `modules/stream_filter/skiptags.c` を読みました。

### ビルド上の注意

- VLC の SDK フォルダはインストーラーに含まれないため、ヘッダは公式 tarball から取り出し、インポートライブラリはインストール済みの `libvlccore.dll` から `gendef` / `dlltool` で作ります。
- `configure` が作る `config.h` が無いため、`N_()` と `struct pollfd`(`vlc_threads.h` が使う)だけ `src/wavloop.c` の先頭で補っています。
- プラグインのエントリ名は `vlc_entry__3_0_0f`(3.0 系の ABI)です。同じ 3.0.x であれば読み込めると想定していますが、3.0.23 以外は未確認です。

## 検証状況

確認できたこと(Windows x64、VLC 3.0.23、`make test` / `make vlc-check`):

- パーサと展開位置計算の単体テスト 157 項目(自作 WAV 16 ファイル、展開位置をバイト単位の参照実装と照合)。
- 実際の `vlc.exe` で、モノラル/ステレオの 16 bit WAV が、期待するバイト列(導入部 + ループ区間 x (1 + N) + 残り)と**バイト単位で一致**して出力されること(`--aout=afile` でファイルへ書き出して比較)。
- `--wavloop-count`、`--wavloop-index`、`--no-wavloop-enable` の動作。
- `smpl` が無い WAV は、プラグインが素通りして元どおり再生されること。
- 無限ループ(2 秒再生して停止)の出力が、無限展開の接頭辞と一致すること。
- `cache_read` / `record` など標準のフィルタと同時に有効でも動くこと。

未確認:

- 実際のオーディオデバイスへの出力(ここでは `afile` 出力のみ。継ぎ目は連続したバイト列ですが、耳での確認はしていません)。
- Qt の GUI での再生、シークバー操作、設定画面からのオプション変更。`--start-time` によるシークは、プラグイン無しの WAV でも失敗したため(`INPUT_CONTROL_SET_TIME ... failed`)検証に使えず、`pf_seek` 経由のシークは未検証です。
- 24 bit / float / `WAVE_FORMAT_EXTENSIBLE` の WAV を VLC で再生しての照合(パーサ単体では確認済み)。
- 長いファイル、大きなファイル(数百 MB)、ネットワーク入力。
- VLC 3.0.23 以外のバージョン、32 bit 版 VLC。

## ライセンス

以下は調査結果で、法的助言ではありません。配布前に、必要なら専門家へ確認してください。

### 前提(確認した事実)

- `libvlccore` と VLC の公開ヘッダ(`include/*.h`)は、LGPL-2.1-or-later です(`vlc_plugin.h`、`vlc_stream.h` のヘッダコメントで確認)。tarball の `COPYING.LIB` は LGPL 2.1 です。
- VLC 本体(`vlc.exe` と同梱プラグイン全体)は、GPL-2.0-or-later のモジュールを含むため、全体としては GPL として配布されています(tarball の `COPYING` は GPL v2)。
- 参考にした標準モジュール(`skiptags.c`、`stream_filter.c`)は LGPL-2.1-or-later です。

### Lua 拡張の場合

VLC の中でスクリプトとして解釈されるだけで、VLC のコードとリンクもコピーもしません。自作スクリプトのライセンスは自由に選べ、MIT のままで問題ありません。Lua の API を呼ぶことが VLC の派生物になるという扱いは、一般的ではありません。

### C モジュール(本リポジトリの方式)の場合

- 自作のソースコードは、MIT のまま公開できます。MIT は LGPL と矛盾せず、MIT のコードを LGPL / GPL のプログラムが取り込むことも、LGPL のライブラリを MIT のコードが利用することも可能です。
- ビルドでは LGPL のヘッダをインクルードし、`libvlccore.dll` を動的にリンクします。LGPL 2.1 の第 5 項は、ヘッダにあるデータ構造の配置、アクセサ、小さなマクロ、10 行以下の小さなインライン関数だけを使う場合、オブジェクトファイルの利用は制限されないと定めています(`COPYING.LIB`)。10 行を超えるインライン関数(例: `vlc_stream.h` や `vlc_threads.h` の一部)がバイナリに入る場合の扱いは、解釈に幅があります。
- **ソースだけを配布する**場合(現状): VLC のヘッダを同梱しなければ、LGPL の条件は自作コードにかかりません。このリポジトリは、ヘッダを同梱していません。
- **ビルド済みの DLL を配布する**場合: DLL には LGPL のヘッダ由来のコードが少量含まれます。安全側の運用として、次を推奨します。
  - README などに「VLC 3.0.x のヘッダ(LGPL-2.1-or-later)を使ってビルドしている」ことを明記する。
  - 対応するソースと、再ビルドの手順(本リポジトリの `make`)を提供する。MIT のソースが公開されているため、利用者が再リンクできる(LGPL の趣旨)状態は満たせます。
  - VLC のヘッダや DLL を同梱しない。同梱する場合は、LGPL の全文と著作権表示を付ける。
- 自作モジュールは `vlc_entry_license` に `MIT License` を返します(メタデータ。VLC 自身は参照しません)。
- 将来、GPL のみのコードを取り込むと、DLL 全体が GPL になる点に注意が必要です。LGPL のコードを取り込む場合は、そのファイルは LGPL のままにします。
- VLC の商標・ロゴの扱いは別の問題です。プラグインの名前に「VLC」を使う場合は、VideoLAN の商標ポリシーを確認してください。
