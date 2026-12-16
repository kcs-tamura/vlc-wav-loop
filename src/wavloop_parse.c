/*
 * wavloop_parse.c - WAV の smpl ループ情報の解析と、ループ展開の位置計算
 * Copyright (c) 2026 kcs-tamura  -  MIT License (LICENSE を参照)
 */
#include "wavloop_parse.h"

#include <string.h>

#define SIZE_FIELD_MAX 0xFFFFFFF0u /* data チャンクの 32bit サイズ欄に使える上限 */

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static int read_exact(wavloop_read_fn rd, void *ctx, uint64_t off, void *buf,
                      size_t n)
{
    int64_t got = rd(ctx, off, buf, n);
    return got == (int64_t)n ? 0 : -1;
}

static void parse_fmt(const uint8_t *b, size_t len, wavloop_info *o)
{
    o->format_tag = le16(b);
    o->channels = le16(b + 2);
    o->sample_rate = le32(b + 4);
    o->block_align = le16(b + 12);
    o->bits = le16(b + 14);
    /* WAVE_FORMAT_EXTENSIBLE: cbSize(2) validBits(2) mask(4) GUID(16) = 40 バイト。
     * GUID の先頭 2 バイトが実際のフォーマットタグ。 */
    if (o->format_tag == 0xFFFE && len >= 40)
        o->format_tag = le16(b + 24);
}

static void parse_smpl(const uint8_t *b, size_t avail, wavloop_info *o)
{
    /* smpl: 36 バイトのヘッダ + ループ 24 バイト x n。壊れていれば入る分だけ採用。 */
    if (avail < 36)
        return;
    uint32_t n = le32(b + 28);
    size_t fit = (avail - 36) / 24;
    if (n > fit)
        n = (uint32_t)fit;
    if (n > WAVLOOP_MAX_LOOPS)
        n = WAVLOOP_MAX_LOOPS;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *l = b + 36 + (size_t)i * 24;
        wavloop_loop *d = &o->loops[i];
        d->id = le32(l);
        d->type = le32(l + 4);
        d->start = le32(l + 8);
        d->end = le32(l + 12);
        d->play_count = le32(l + 20);
    }
    o->num_loops = n;
}

int wavloop_parse(wavloop_read_fn rd, void *ctx, uint64_t file_size,
                  wavloop_info *out)
{
    uint8_t h[12];
    int have_fmt = 0, have_data = 0, have_smpl = 0;
    uint64_t pos = 12;

    memset(out, 0, sizeof(*out));
    if (file_size < 12 || read_exact(rd, ctx, 0, h, 12))
        return WL_E_NOT_WAV;
    if (!memcmp(h, "RF64", 4) || !memcmp(h, "BW64", 4))
        return WL_E_UNSUPPORTED;
    if (memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4))
        return WL_E_NOT_WAV;

    while (pos + 8 <= file_size) {
        uint8_t ch[8];
        if (read_exact(rd, ctx, pos, ch, 8))
            return WL_E_IO;
        uint64_t sz = le32(ch + 4);
        uint64_t pl = pos + 8;

        if (!memcmp(ch, "fmt ", 4) && !have_fmt) {
            uint8_t buf[40];
            size_t want = sz < sizeof(buf) ? (size_t)sz : sizeof(buf);
            if (want >= 16 && pl + want <= file_size) {
                memset(buf, 0, sizeof(buf));
                if (read_exact(rd, ctx, pl, buf, want))
                    return WL_E_IO;
                parse_fmt(buf, want, out);
                have_fmt = 1;
            }
        } else if (!memcmp(ch, "data", 4) && !have_data) {
            have_data = 1;
            out->data_off = pl;
            out->data_size = sz;
            if (pl + sz > file_size) { /* 壊れた/途中で切れたファイル */
                out->data_size = file_size - pl;
                out->data_truncated = 1;
            }
        } else if (!memcmp(ch, "smpl", 4) && !have_smpl) {
            uint8_t buf[36 + 24 * WAVLOOP_MAX_LOOPS];
            uint64_t avail = pl >= file_size ? 0 : file_size - pl;
            if (avail > sz)
                avail = sz;
            if (avail > sizeof(buf))
                avail = sizeof(buf);
            have_smpl = 1;
            if (avail >= 36) {
                if (read_exact(rd, ctx, pl, buf, (size_t)avail))
                    return WL_E_IO;
                parse_smpl(buf, (size_t)avail, out);
            }
        }

        if (pl + sz > file_size)
            break; /* チャンクがファイル末尾を越えている: ここで打ち切る */
        uint64_t next = pl + sz + (sz & 1); /* チャンクは偶数境界に揃える */
        if (next <= pos)
            break;
        pos = next;
    }

    if (!have_fmt)
        return WL_E_NO_FMT;
    if (!have_data)
        return WL_E_NO_DATA;
    return WL_OK;
}

int wavloop_make_plan(const wavloop_info *info, unsigned loop_index,
                      uint64_t reps, wavloop_plan *p)
{
    memset(p, 0, sizeof(*p));
    if (loop_index >= info->num_loops)
        return WL_E_NO_LOOP;
    switch (info->format_tag) { /* バイト位置 = サンプル位置 x block_align が成り立つ形式のみ */
    case 1: case 3: case 6: case 7:
        break;
    default:
        return WL_E_BAD_FORMAT;
    }
    if (info->block_align == 0)
        return WL_E_BAD_FORMAT;

    const wavloop_loop *l = &info->loops[loop_index];
    uint64_t a = info->block_align;
    p->hdr = info->data_off;
    p->data = info->data_size;
    p->l0 = (uint64_t)l->start * a;
    p->l1 = ((uint64_t)l->end + 1) * a;
    if (l->end < l->start || p->l1 > p->data)
        return WL_E_LOOP_RANGE;
    p->body = p->l1 - p->l0;
    if (p->data >= SIZE_FIELD_MAX)
        return WL_E_TOO_BIG;

    uint64_t max_reps = (SIZE_FIELD_MAX - p->data) / p->body;
    if (max_reps == 0)
        return WL_E_TOO_BIG;
    if (reps == 0 || reps > max_reps) {
        p->clamped = reps != 0;
        reps = max_reps;
    }
    p->reps = reps;
    p->vdata = p->data + reps * p->body;
    return WL_OK;
}

uint64_t wavloop_real_of(const wavloop_plan *p, uint64_t v, uint64_t *run)
{
    uint64_t loop_end_v = p->l1 + p->reps * p->body;

    if (v >= p->vdata) {
        *run = 0;
        return p->data;
    }
    if (v < p->l1) {
        *run = p->l1 - v;
        return v;
    }
    if (v < loop_end_v) {
        uint64_t k = (v - p->l1) % p->body;
        *run = p->body - k;
        return p->l0 + k;
    }
    *run = p->vdata - v;
    return v - p->reps * p->body;
}

const char *wavloop_strerror(int code)
{
    switch (code) {
    case WL_OK:             return "ok";
    case WL_E_IO:           return "read error";
    case WL_E_NOT_WAV:      return "not a RIFF/WAVE file";
    case WL_E_UNSUPPORTED:  return "RF64/BW64 is not supported";
    case WL_E_NO_FMT:       return "no fmt chunk";
    case WL_E_NO_DATA:      return "no data chunk";
    case WL_E_NO_LOOP:      return "no usable smpl loop";
    case WL_E_BAD_FORMAT:   return "sample format not supported for loop";
    case WL_E_LOOP_RANGE:   return "loop points are out of the data range";
    case WL_E_TOO_BIG:      return "data is too large";
    default:                return "unknown error";
    }
}
