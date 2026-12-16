/*
 * wavloop_parse.h - WAV (RIFF) の smpl ループ情報の解析と、ループ展開の位置計算
 *
 * VLC に依存しない純粋な C99。単体テスト (tests/test_parse.c) からもそのまま使う。
 * Copyright (c) 2026 kcs-tamura  -  MIT License (LICENSE を参照)
 */
#ifndef WAVLOOP_PARSE_H
#define WAVLOOP_PARSE_H

#include <stddef.h>
#include <stdint.h>

#define WAVLOOP_MAX_LOOPS 16

/* 戻り値 (0 が成功、負がエラー) */
enum {
    WL_OK = 0,
    WL_E_IO = -1,          /* 読み出し失敗 */
    WL_E_NOT_WAV = -2,     /* RIFF/WAVE ではない */
    WL_E_UNSUPPORTED = -3, /* RF64 など */
    WL_E_NO_FMT = -4,
    WL_E_NO_DATA = -5,
    WL_E_NO_LOOP = -6,     /* smpl が無い、または指定インデックスのループが無い */
    WL_E_BAD_FORMAT = -7,  /* PCM/float/A-law/mu-law 以外、または block_align = 0 */
    WL_E_LOOP_RANGE = -8,  /* ループ位置がデータ範囲外、または終了 < 開始 */
    WL_E_TOO_BIG = -9      /* データが大きすぎる (32bit サイズ欄に収まらない) */
};

/* off から n バイトを buf に読む。読めたバイト数 (EOF なら n 未満)、失敗なら負を返す */
typedef int64_t (*wavloop_read_fn)(void *ctx, uint64_t off, void *buf, size_t n);

typedef struct {
    uint32_t id;
    uint32_t type;       /* 0 = forward */
    uint32_t start;      /* サンプル位置 (先頭 = 0) */
    uint32_t end;        /* サンプル位置 (この位置のサンプルを含む) */
    uint32_t play_count; /* 0 = 無限 */
} wavloop_loop;

typedef struct {
    uint16_t format_tag;  /* WAVE_FORMAT_EXTENSIBLE の場合はサブフォーマット側の値 */
    uint16_t channels;
    uint32_t sample_rate;
    uint16_t bits;
    uint16_t block_align;
    uint64_t data_off;    /* data チャンク本体の先頭 (= ヘッダ部のバイト数) */
    uint64_t data_size;   /* ファイルサイズで切り詰めた後の値 */
    int      data_truncated;
    unsigned num_loops;
    wavloop_loop loops[WAVLOOP_MAX_LOOPS];
} wavloop_info;

int wavloop_parse(wavloop_read_fn rd, void *ctx, uint64_t file_size,
                  wavloop_info *out);

/* ループ展開の計画。データ部の仮想バイト位置 v を実ファイル上の位置へ写す:
 *   v <  l1                : 実位置 = v                         (導入部とループ 1 周目)
 *   l1 <= v < l1+reps*body : 実位置 = l0 + (v - l1) % body      (繰り返し)
 *   それ以降               : 実位置 = v - reps*body              (ループ後の残り)
 * 仮想データ長は data + reps * body。 */
typedef struct {
    uint64_t hdr;     /* ヘッダ部のバイト数 (実/仮想で共通) */
    uint64_t data;    /* 実データ長 */
    uint64_t l0, l1;  /* ループ開始 / 終了 (終了は含まない) のデータ内バイト位置 */
    uint64_t body;    /* l1 - l0 */
    uint64_t reps;    /* 追加で繰り返す回数 */
    uint64_t vdata;   /* 仮想データ長 */
    int      clamped; /* 要求した回数を 32bit サイズ欄の上限に合わせて減らした */
} wavloop_plan;

/* reps = 0 で「サイズ欄に収まる最大回数」(事実上の無限)。 */
int wavloop_make_plan(const wavloop_info *info, unsigned loop_index,
                      uint64_t reps, wavloop_plan *plan);

/* 仮想データ位置 v に対応する実データ位置を返し、*run に不連続になるまでの
 * 連続バイト数を入れる。v >= vdata の場合は *run = 0。 */
uint64_t wavloop_real_of(const wavloop_plan *p, uint64_t v, uint64_t *run);

const char *wavloop_strerror(int code);

#endif
