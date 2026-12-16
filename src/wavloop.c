/*
 * wavloop.c - VLC 3.0 stream_filter: WAV の smpl ループをバイト単位で展開する
 *
 * WAV ファイルの先頭を読み、smpl チャンクのループ区間 [start, end] を見つけたら、
 * ループ区間をバイト列の段階で繰り返した「仮想的な WAV」を後段 (wav demuxer) に見せる。
 * ヘッダ部は元のまま (data チャンクのサイズ欄だけ展開後の長さに書き換え)、データ部は
 *   導入部 + ループ区間 x (1 + 繰り返し回数) + ループ後の残り
 * になる。デコーダへ渡るバイト列が連続するので、サンプル精度かつギャップレスになる。
 *
 * Copyright (c) 2026 kcs-tamura  -  MIT License (LICENSE を参照)
 * VLC のヘッダ (LGPL-2.1+) をインクルードしてビルドする。README のライセンス節を参照。
 */
#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

/* VLC の configure が作る config.h / vlc_fixups.h を使わずにビルドするための最小限の補完 */
#ifdef _WIN32
# ifndef _WIN32_WINNT
#  define _WIN32_WINNT 0x0601
# endif
# include <winsock2.h> /* struct pollfd (vlc_threads.h が使う) */
int poll(struct pollfd *, unsigned, int); /* vlc_poll() の宣言解決用。このプラグインは呼ばない */
#endif
#ifndef N_
# define N_(str) (str)
#endif
#include <vlc_common.h>

#define VLC_MODULE_COPYRIGHT "Copyright (c) 2026 kcs-tamura"
#define VLC_MODULE_LICENSE "MIT License"
#include <vlc_plugin.h>
#include <vlc_stream.h>

#include "wavloop_parse.h"

#define HEADER_MAX (1u << 20) /* data チャンクより前のヘッダ部の上限 (1 MiB) */

struct wavloop_sys {
    wavloop_plan plan;
    uint8_t *hdr;   /* パッチ済みのヘッダ部 */
    uint64_t vpos;  /* 仮想ストリーム上の現在位置 */
    uint64_t vtotal;
};

static int64_t source_read(void *ctx, uint64_t off, void *buf, size_t n)
{
    stream_t *s = ctx;
    if (vlc_stream_Seek(s, off))
        return -1;
    ssize_t got = vlc_stream_Read(s, buf, n);
    return got;
}

static ssize_t Read(stream_t *stream, void *buf, size_t len)
{
    struct wavloop_sys *sys = stream->p_sys;
    uint8_t *out = buf;
    size_t total = 0;

    while (len > 0 && sys->vpos < sys->vtotal) {
        size_t n;
        uint64_t hdr = sys->plan.hdr;

        if (sys->vpos < hdr) {
            n = (size_t)(hdr - sys->vpos < len ? hdr - sys->vpos : len);
            if (out)
                memcpy(out + total, sys->hdr + sys->vpos, n);
        } else {
            uint64_t run;
            uint64_t real = hdr + wavloop_real_of(&sys->plan, sys->vpos - hdr, &run);
            n = (size_t)(run < len ? run : len);
            if (out) {
                if (vlc_stream_Tell(stream->p_source) != real
                 && vlc_stream_Seek(stream->p_source, real))
                    return total ? (ssize_t)total : -1;
                ssize_t got = vlc_stream_Read(stream->p_source, out + total, n);
                if (got < 0)
                    return total ? (ssize_t)total : -1;
                n = (size_t)got;
                if (n == 0)
                    break;
            }
        }
        sys->vpos += n;
        total += n;
        len -= n;
    }
    return (ssize_t)total;
}

static int Seek(stream_t *stream, uint64_t offset)
{
    struct wavloop_sys *sys = stream->p_sys;

    if (offset > sys->vtotal)
        return -1;
    sys->vpos = offset;
    return 0;
}

static int ReadDir(stream_t *stream, input_item_node_t *node)
{
    (void)stream; (void)node;
    return VLC_EGENERIC;
}

static int Control(stream_t *stream, int query, va_list args)
{
    struct wavloop_sys *sys = stream->p_sys;

    if (query == STREAM_GET_SIZE) {
        *va_arg(args, uint64_t *) = sys->vtotal;
        return VLC_SUCCESS;
    }
    return vlc_stream_vaControl(stream->p_source, query, args);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF;
    p[2] = (v >> 16) & 0xFF; p[3] = (v >> 24) & 0xFF;
}

static int Open(vlc_object_t *obj)
{
    stream_t *stream = (stream_t *)obj;
    stream_t *src = stream->p_source;
    struct wavloop_sys *sys = NULL;
    const uint8_t *peek;
    uint64_t size;
    bool can_seek = false;
    int ret;

    if (!var_InheritBool(obj, "wavloop-enable"))
        return VLC_EGENERIC;

    /* 自動 stream_filter は最大 16 段まで繰り返し呼ばれる。自分の上には重ねない。 */
    for (stream_t *s = src; s != NULL; s = s->p_source)
        if (s->pf_read == Read)
            return VLC_EGENERIC;

    if (vlc_stream_Peek(src, &peek, 12) < 12
     || memcmp(peek, "RIFF", 4) || memcmp(peek + 8, "WAVE", 4))
        return VLC_EGENERIC;

    if (vlc_stream_Control(src, STREAM_CAN_SEEK, &can_seek) || !can_seek
     || vlc_stream_GetSize(src, &size))
        return VLC_EGENERIC; /* ファイル末尾の smpl を読むためシーク必須 */

    wavloop_info info;
    wavloop_plan plan;

    int64_t opt_idx = var_InheritInteger(obj, "wavloop-index");
    int64_t opt_reps = var_InheritInteger(obj, "wavloop-count");
    unsigned idx = opt_idx < 0 ? 0 : (unsigned)opt_idx;

    ret = wavloop_parse(source_read, src, size, &info);
    if (ret == WL_OK)
        ret = wavloop_make_plan(&info, idx, opt_reps < 0 ? 0 : (uint64_t)opt_reps,
                                &plan);
    if (ret != WL_OK) {
        msg_Dbg(obj, "not looping (%s)", wavloop_strerror(ret));
        goto decline;
    }
    if (plan.hdr > HEADER_MAX) {
        msg_Warn(obj, "header too large (%"PRIu64" bytes)", plan.hdr);
        goto decline;
    }

    sys = calloc(1, sizeof(*sys));
    if (sys == NULL)
        goto decline;
    sys->hdr = malloc((size_t)plan.hdr);
    if (sys->hdr == NULL)
        goto decline;
    if (vlc_stream_Seek(src, 0)
     || vlc_stream_Read(src, sys->hdr, (size_t)plan.hdr) != (ssize_t)plan.hdr)
        goto decline;

    /* data チャンクのサイズ欄 (本体の直前の 4 バイト) と RIFF サイズを展開後の値にする */
    put_le32(sys->hdr + plan.hdr - 4, (uint32_t)plan.vdata);
    uint64_t riff = plan.hdr - 8 + plan.vdata;
    put_le32(sys->hdr + 4, riff > UINT32_MAX ? UINT32_MAX : (uint32_t)riff);

    sys->plan = plan;
    sys->vtotal = plan.hdr + plan.vdata;
    sys->vpos = 0;
    if (vlc_stream_Seek(src, 0))
        goto decline;

    msg_Info(obj, "loop %u of %u: samples %"PRIu32"-%"PRIu32
             ", repeats %"PRIu64"%s",
             idx, info.num_loops, info.loops[idx].start, info.loops[idx].end,
             plan.reps, plan.clamped ? " (clamped)" : "");

    stream->p_sys = sys;
    stream->pf_read = Read;
    stream->pf_readdir = ReadDir;
    stream->pf_seek = Seek;
    stream->pf_control = Control;
    return VLC_SUCCESS;

decline:
    if (sys) {
        free(sys->hdr);
        free(sys);
    }
    ret = vlc_stream_Seek(src, 0); /* 次のフィルタ/demux のために先頭へ戻す */
    (void)ret;
    return VLC_EGENERIC;
}

static void Close(vlc_object_t *obj)
{
    stream_t *stream = (stream_t *)obj;
    struct wavloop_sys *sys = stream->p_sys;

    free(sys->hdr);
    free(sys);
}

#define ENABLE_TEXT N_("WAV ループ再生を有効にする")
#define ENABLE_LONGTEXT N_("WAV の smpl チャンクのループ区間をサンプル精度でループ再生します。")
#define COUNT_TEXT N_("ループの繰り返し回数 (0 = 無限)")
#define COUNT_LONGTEXT N_("ループ区間の終端から先頭へ戻る回数。0 は無限 (データサイズ欄の上限まで展開)。")
#define INDEX_TEXT N_("使用する smpl ループの番号")
#define INDEX_LONGTEXT N_("smpl チャンクに複数のループがある場合に使う番号 (0 始まり)。")

vlc_module_begin()
    set_shortname("wavloop")
    set_description(N_("WAV smpl loop stream filter"))
    set_category(CAT_INPUT)
    set_subcategory(SUBCAT_INPUT_STREAM_FILTER)
    set_capability("stream_filter", 60)
    add_bool("wavloop-enable", true, ENABLE_TEXT, ENABLE_LONGTEXT, false)
    add_integer_with_range("wavloop-count", 0, 0, 1000000, COUNT_TEXT, COUNT_LONGTEXT, false)
    add_integer_with_range("wavloop-index", 0, 0, WAVLOOP_MAX_LOOPS - 1, INDEX_TEXT, INDEX_LONGTEXT, true)
    set_callbacks(Open, Close)
vlc_module_end()
