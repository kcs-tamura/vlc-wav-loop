#!/usr/bin/env python3
"""テスト用 WAV を自作 (正弦波/ノコギリ波のみ) し、期待値の manifest.txt を書き出す。

使い方: python tools/gen_test_wavs.py <出力ディレクトリ>

manifest.txt の 1 行 = 1 ファイル:
  <ファイル名> <parse結果: ok|<エラー名>> key=value ...
tests/test_parse.c が C の解析結果と照合する。
"""
import math
import struct
import sys
from pathlib import Path

RATE = 8000


def chunk(cid: bytes, body: bytes) -> bytes:
    pad = b"\0" if len(body) % 2 else b""
    return cid + struct.pack("<I", len(body)) + body + pad


def fmt_pcm(ch, bits, tag=1, rate=RATE):
    align = ch * bits // 8
    return chunk(b"fmt ", struct.pack("<HHIIHH", tag, ch, rate, rate * align, align, bits))


def fmt_extensible(ch, bits, mask, subtag=1, valid=None):
    align = ch * bits // 8
    guid = struct.pack("<H", subtag) + bytes.fromhex("000000001000800000aa00389b71")
    body = struct.pack("<HHIIHH", 0xFFFE, ch, RATE, RATE * align, align, bits)
    body += struct.pack("<HHI", 22, valid or bits, mask) + guid
    return chunk(b"fmt ", body)


def smpl(loops, trailing=b""):
    head = struct.pack("<9I", 0, 0, 1_000_000_000 // RATE, 60, 0, 0, 0, len(loops), len(trailing))
    body = head + b"".join(struct.pack("<6I", i, t, s, e, 0, c) for i, (t, s, e, c) in enumerate(loops))
    return chunk(b"smpl", body + trailing)


def riff(*chunks, size_override=None):
    body = b"WAVE" + b"".join(chunks)
    size = len(body) if size_override is None else size_override
    return b"RIFF" + struct.pack("<I", size) + body


def pcm16(n, ch=1):
    out = b""
    for i in range(n):
        for c in range(ch):
            out += struct.pack("<h", int(12000 * math.sin(2 * math.pi * (220 + 110 * c) * i / RATE)))
    return out


def pcm24(n, ch=2):
    out = b""
    for i in range(n):
        for c in range(ch):
            v = int(2_000_000 * math.sin(2 * math.pi * (220 + 110 * c) * i / RATE))
            out += struct.pack("<i", v)[:3]
    return out


def f32(n, ch=1):
    out = b""
    for i in range(n):
        for c in range(ch):
            out += struct.pack("<f", 0.5 * math.sin(2 * math.pi * 330 * i / RATE))
    return out


def u8(n):
    return bytes(int(128 + 100 * math.sin(2 * math.pi * 440 * i / RATE)) for i in range(n))


def main(out_dir):
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    cases = []  # (name, bytes, expectation dict)

    def add(name, data, **exp):
        cases.append((name, data, exp))

    ok16 = dict(result="ok", tag=1, ch=1, rate=RATE, bits=16, align=2)

    d = pcm16(800)
    add("smpl_pcm16_mono.wav",
        riff(fmt_pcm(1, 16), chunk(b"data", d), smpl([(0, 200, 599, 0)])),
        **ok16, data_off=44, data_size=1600, loops="0:200-599")

    add("no_smpl.wav",
        riff(fmt_pcm(1, 16), chunk(b"data", d)),
        **ok16, data_off=44, data_size=1600, loops="")

    d2 = pcm16(400, 2)
    add("smpl_two_loops_stereo.wav",
        riff(fmt_pcm(2, 16), chunk(b"data", d2), smpl([(0, 100, 299, 0), (0, 50, 349, 3)])),
        result="ok", tag=1, ch=2, rate=RATE, bits=16, align=4, data_off=44, data_size=1600,
        loops="0:100-299,0:50-349")

    # 未知チャンク (LIST/fact) が data の前後にあり、smpl は data の後ろ
    add("extra_chunks.wav",
        riff(chunk(b"LIST", b"INFOISFT\x05\0\0\0test\0\0"), fmt_pcm(1, 16), chunk(b"fact", b"\0\0\0\0"),
             chunk(b"data", d), chunk(b"LIST", b"INFOICMT\x02\0\0\0x\0"), smpl([(0, 10, 790, 0)])),
        **ok16, data_off=12 + (8 + 18) + (8 + 16) + (8 + 4) + 8, data_size=1600, loops="0:10-790")

    d24 = pcm24(500, 2)
    add("extensible_pcm24_stereo.wav",
        riff(fmt_extensible(2, 24, 3), chunk(b"data", d24), smpl([(0, 100, 399, 0)])),
        result="ok", tag=1, ch=2, rate=RATE, bits=24, align=6, data_off=12 + 8 + 40 + 8,
        data_size=3000, loops="0:100-399")

    add("float32_mono.wav",
        riff(fmt_pcm(1, 32, tag=3), chunk(b"data", f32(400)), smpl([(0, 100, 299, 0)])),
        result="ok", tag=3, ch=1, rate=RATE, bits=32, align=4, data_off=44, data_size=1600,
        loops="0:100-299")

    # 偶数境界パディング: 奇数サイズの LIST と、奇数バイトの 8bit データ (パディング付き) の後に smpl
    d8 = u8(501)
    add("odd_padding_u8.wav",
        riff(chunk(b"LIST", b"abc"), fmt_pcm(1, 8), chunk(b"data", d8), smpl([(0, 100, 400, 0)])),
        result="ok", tag=1, ch=1, rate=RATE, bits=8, align=1, data_off=12 + (8 + 4) + (8 + 16) + 8,
        data_size=501, loops="0:100-400")

    # 壊れた smpl: ループ数がチャンク内に収まらない (ファイルを smpl の途中で切る)
    full = riff(fmt_pcm(1, 16), chunk(b"data", d), smpl([(0, 200, 599, 0)]))
    add("smpl_truncated.wav", full[:-10], **ok16, data_off=44, data_size=1600, loops="")

    # 壊れたチャンク: data の後ろに、ファイルを越えるサイズの未知チャンク
    add("bad_chunk_size.wav",
        riff(fmt_pcm(1, 16), chunk(b"data", d)) + b"JUNK" + struct.pack("<I", 0x7FFFFFFF) + b"xx",
        **ok16, data_off=44, data_size=1600, loops="")

    # data のサイズ欄がファイルより大きい (録音途中で切れたファイル)
    trunc = riff(fmt_pcm(1, 16), b"data" + struct.pack("<I", 100000) + d)
    add("data_truncated.wav", trunc, **ok16, data_off=44, data_size=1600, loops="", data_truncated=1)

    # smpl の loop 数が 0
    add("smpl_zero_loops.wav",
        riff(fmt_pcm(1, 16), chunk(b"data", d), smpl([])),
        **ok16, data_off=44, data_size=1600, loops="")

    # ループ終了がデータ範囲外 (解析は成功、計画作成で拒否される)
    add("loop_out_of_range.wav",
        riff(fmt_pcm(1, 16), chunk(b"data", d), smpl([(0, 200, 5000, 0)])),
        **ok16, data_off=44, data_size=1600, loops="0:200-5000")

    add("not_riff.wav", b"OggS" + bytes(60), result="E_NOT_WAV")
    add("rf64.wav", b"RF64" + bytes(4) + b"WAVE" + bytes(40), result="E_UNSUPPORTED")
    add("no_fmt.wav", riff(chunk(b"data", d)), result="E_NO_FMT")
    add("no_data.wav", riff(fmt_pcm(1, 16)), result="E_NO_DATA")

    lines = []
    for name, data, exp in cases:
        (out / name).write_bytes(data)
        kv = " ".join(f"{k}={v}" for k, v in exp.items() if k != "result")
        lines.append(f"{name} {exp['result']} {kv}".rstrip())
    (out / "manifest.txt").write_text("\n".join(lines) + "\n", encoding="ascii")
    print(f"{len(cases)} files -> {out}")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "tests/data")
