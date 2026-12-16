#!/usr/bin/env python3
"""実際の vlc.exe にプラグインを読ませ、ループ展開されたかを確認する。

音は出さない: 出力は --aout=afile でファイルへ書き、期待するバイト列と照合する。
  - ユーザー設定を使わない (--ignore-config --no-plugins-cache)
  - プラグインは環境変数 VLC_PLUGIN_PATH (起動する vlc.exe だけに渡す) で作業フォルダを追加する
  - vlc.exe はタイムアウトで必ず終了させる
VLC のインストールフォルダには何も書き込まない。

使い方: python tools/check_vlc.py --vlc-exe <vlc.exe または VLC の実行ファイル> --plugin <dll/dylib> --work <作業ディレクトリ>
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def read_wav(path):
    """(fmt dict, data bytes, smpl loops) を返す。期待値の計算用の独立した小さな解析。"""
    b = Path(path).read_bytes()
    pos, fmt, data, loops = 12, None, None, []
    while pos + 8 <= len(b):
        cid, sz = b[pos:pos + 4], struct.unpack_from("<I", b, pos + 4)[0]
        body = b[pos + 8:pos + 8 + sz]
        if cid == b"fmt ":
            fmt = dict(zip(("tag", "ch", "rate", "byterate", "align", "bits"), struct.unpack_from("<HHIIHH", body)))
        elif cid == b"data":
            data = body
        elif cid == b"smpl":
            n = struct.unpack_from("<I", body, 28)[0]
            for i in range(n):
                _, _, s, e, _, _ = struct.unpack_from("<6I", body, 36 + 24 * i)
                loops.append((s, e))
        pos += 8 + sz + (sz & 1)
    return fmt, data, loops


def unroll(data, align, loop, reps):
    l0, l1 = loop[0] * align, (loop[1] + 1) * align
    return data[:l1] + data[l0:l1] * reps + data[l1:]


def run_vlc(vlc_exe, plugin_dir, wav, out_wav, log, extra, timeout):
    for p in (out_wav, log):
        p.unlink(missing_ok=True)
    # VLC 3.0 に --plugin-path は無い。環境変数 VLC_PLUGIN_PATH で追加フォルダを渡す (このプロセスだけ)
    env = dict(os.environ, VLC_PLUGIN_PATH=str(plugin_dir))
    cmd = [str(vlc_exe), "-I", "dummy", "--ignore-config",
           "--aout", "afile", f"--audiofile-file={out_wav}",
           "--audiofile-format=s16", "--no-video", "--file-logging", f"--logfile={log}",
           "--log-verbose=2", "--play-and-exit", *extra, str(wav)]
    proc = subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        proc.wait(timeout=timeout)
        timed_out = False
    except subprocess.TimeoutExpired:
        timed_out = True
        proc.kill()
        proc.wait()
    return timed_out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--vlc-exe", required=True, help="vlc.exe (Windows) / VLC.app/Contents/MacOS/VLC (macOS)")
    ap.add_argument("--plugin", required=True)
    ap.add_argument("--work", required=True)
    args = ap.parse_args()

    work = Path(args.work).resolve()
    plug = work / "plugins" / "stream_filter"
    plug.mkdir(parents=True, exist_ok=True)
    shutil.copy(args.plugin, plug / Path(args.plugin).name)
    plugin_root = work / "plugins"

    failures = 0

    def check(name, cond, detail=""):
        nonlocal failures
        print(("  ok   " if cond else "  FAIL ") + name + (f"  {detail}" if detail and not cond else ""))
        failures += 0 if cond else 1

    def case(title, wav_name, extra, expect_fn, timeout=40, allow_timeout=False):
        print(title)
        wav = ROOT / "tests" / "data" / wav_name
        out, log = work / "out.wav", work / "vlc.log"
        timed_out = run_vlc(args.vlc_exe, plugin_root, wav, out, log, extra, timeout)
        logtxt = log.read_text(errors="replace") if log.exists() else ""
        check("vlc が終了した" if not allow_timeout else "vlc を終了させた", allow_timeout or not timed_out)
        if not out.exists():
            check("出力ファイルがある", False)
            return logtxt
        _, got, _ = read_wav(out)
        expect_fn(got, logtxt)
        return logtxt

    # 1) 繰り返し 3 回 (モノラル 16bit, ループ 200-599): 展開結果がバイト単位で一致する
    fmt, data, loops = read_wav(ROOT / "tests/data/smpl_pcm16_mono.wav")
    want = unroll(data, fmt["align"], loops[0], 3)

    def e1(got, log):
        check("wavloop が適用された (ログ)", "loop 0 of 1: samples" in log, "ログに wavloop の行が無い")
        check(f"出力長 {len(got)} == 期待 {len(want)}", len(got) == len(want))
        check("展開結果がバイト単位で一致 (継ぎ目にギャップなし)", got == want)
    case("[1] smpl_pcm16_mono: --wavloop-count=3", "smpl_pcm16_mono.wav", ["--wavloop-count=3"], e1)

    # 2) 無効化: 元のデータと一致
    def e2(got, log):
        check("無効時は元データと一致", got == data, f"{len(got)} vs {len(data)}")
        check("wavloop は適用されない", "loop 0 of 1: samples" not in log)
    case("[2] --no-wavloop-enable", "smpl_pcm16_mono.wav", ["--no-wavloop-enable"], e2)

    # 3) smpl 無し: そのまま再生される
    fmt_n, data_n, _ = read_wav(ROOT / "tests/data/no_smpl.wav")
    case("[3] no_smpl.wav (smpl なし)", "no_smpl.wav", [],
         lambda got, log: check("元データと一致", got == data_n, f"{len(got)} vs {len(data_n)}"))

    # 4) ステレオ 2 つ目のループ (50-349)
    fmt_s, data_s, loops_s = read_wav(ROOT / "tests/data/smpl_two_loops_stereo.wav")
    want_s = unroll(data_s, fmt_s["align"], loops_s[1], 2)

    def e4(got, log):
        check(f"出力長 {len(got)} == 期待 {len(want_s)}", len(got) == len(want_s))
        check("展開結果が一致", got == want_s)
    case("[4] stereo, --wavloop-index=1 --wavloop-count=2", "smpl_two_loops_stereo.wav",
         ["--wavloop-index=1", "--wavloop-count=2"], e4)

    # 5) 無限ループ: 2 秒で止めて、先頭が無限展開の接頭辞と一致するか。 出力が元の長さを超えること。
    def e5(got, log):
        n = len(got)
        ref = unroll(data, fmt["align"], loops[0], n // (2 * (loops[0][1] - loops[0][0] + 1)) + 2)
        check(f"元の長さ {len(data)} を超えて出力 ({n} バイト)", n > len(data) * 3)
        k = min(n, len(ref))
        check("無限展開の接頭辞と一致", got[:k] == ref[:k])
    case("[5] 無限ループ (--stop-time=2)", "smpl_pcm16_mono.wav", ["--stop-time=2"], e5, timeout=30)

    print(f"\n{'ALL OK' if not failures else str(failures) + ' FAILURE(S)'}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
