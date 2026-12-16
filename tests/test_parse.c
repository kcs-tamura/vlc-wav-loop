/*
 * test_parse.c - wavloop_parse / wavloop_plan の単体テスト
 *
 * 使い方: test_parse <manifest.txt のあるディレクトリ>
 * manifest.txt は tools/gen_test_wavs.py が WAV と一緒に生成する。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/wavloop_parse.h"

static int failures, checks;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; \
    printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static int64_t file_read(void *ctx, uint64_t off, void *buf, size_t n)
{
    FILE *f = ctx;
    if (fseek(f, (long)off, SEEK_SET))
        return -1;
    return (int64_t)fread(buf, 1, n, f);
}

static int err_code(const char *name)
{
    static const struct { const char *n; int c; } t[] = {
        {"E_NOT_WAV", WL_E_NOT_WAV}, {"E_UNSUPPORTED", WL_E_UNSUPPORTED},
        {"E_NO_FMT", WL_E_NO_FMT}, {"E_NO_DATA", WL_E_NO_DATA}, {"ok", WL_OK},
    };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
        if (!strcmp(name, t[i].n))
            return t[i].c;
    return 12345;
}

static void loops_to_string(const wavloop_info *in, char *out, size_t cap)
{
    out[0] = 0;
    for (unsigned i = 0; i < in->num_loops; i++) {
        char tmp[64];
        snprintf(tmp, sizeof(tmp), "%s%u:%u-%u", i ? "," : "", in->loops[i].type,
                 in->loops[i].start, in->loops[i].end);
        strncat(out, tmp, cap - strlen(out) - 1);
    }
}

static void check_manifest_line(const char *dir, char *line)
{
    char *name = strtok(line, " \r\n");
    char *res = strtok(NULL, " \r\n");
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    printf("%s\n", name);

    FILE *f = fopen(path, "rb");
    CHECK(f != NULL, "cannot open %s", path);
    if (!f)
        return;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    wavloop_info info;
    int rc = wavloop_parse(file_read, f, (uint64_t)size, &info);
    fclose(f);

    CHECK(rc == err_code(res), "result %d (%s), expected %s", rc, wavloop_strerror(rc), res);
    if (rc != WL_OK || strcmp(res, "ok"))
        return;

    char got[256];
    for (char *kv; (kv = strtok(NULL, " \r\n")) != NULL;) {
        char *eq = strchr(kv, '=');
        *eq = 0;
        const char *k = kv, *v = eq + 1;
        unsigned long long n = strtoull(v, NULL, 10);
        if (!strcmp(k, "tag")) CHECK(info.format_tag == n, "tag %u != %llu", info.format_tag, n);
        else if (!strcmp(k, "ch")) CHECK(info.channels == n, "ch %u != %llu", info.channels, n);
        else if (!strcmp(k, "rate")) CHECK(info.sample_rate == n, "rate %u != %llu", info.sample_rate, n);
        else if (!strcmp(k, "bits")) CHECK(info.bits == n, "bits %u != %llu", info.bits, n);
        else if (!strcmp(k, "align")) CHECK(info.block_align == n, "align %u != %llu", info.block_align, n);
        else if (!strcmp(k, "data_off")) CHECK(info.data_off == n, "data_off %llu != %llu", (unsigned long long)info.data_off, n);
        else if (!strcmp(k, "data_size")) CHECK(info.data_size == n, "data_size %llu != %llu", (unsigned long long)info.data_size, n);
        else if (!strcmp(k, "data_truncated")) CHECK(info.data_truncated == (int)n, "data_truncated %d != %llu", info.data_truncated, n);
        else if (!strcmp(k, "loops")) {
            loops_to_string(&info, got, sizeof(got));
            CHECK(!strcmp(got, v), "loops '%s' != '%s'", got, v);
        }
    }
}

/* 参照実装: 仮想ストリームを 1 バイトずつ組み立てて wavloop_real_of と比べる */
static void check_mapping(uint64_t data, uint64_t l0, uint64_t l1, uint64_t reps)
{
    wavloop_info info;
    wavloop_plan p;
    memset(&info, 0, sizeof(info));
    info.format_tag = 1;
    info.block_align = 1;
    info.data_off = 44;
    info.data_size = data;
    info.num_loops = 1;
    info.loops[0].start = (uint32_t)l0;
    info.loops[0].end = (uint32_t)(l1 - 1);

    int rc = wavloop_make_plan(&info, 0, reps, &p);
    CHECK(rc == WL_OK, "plan data=%llu l0=%llu l1=%llu reps=%llu: %s",
          (unsigned long long)data, (unsigned long long)l0, (unsigned long long)l1,
          (unsigned long long)reps, wavloop_strerror(rc));
    if (rc != WL_OK)
        return;

    uint64_t v = 0;
    uint64_t expect_len = data + reps * (l1 - l0);
    CHECK(p.vdata == expect_len, "vdata %llu != %llu", (unsigned long long)p.vdata,
          (unsigned long long)expect_len);

    uint64_t real = 0; /* 参照: 実位置を進め、l1 に着いたら l0 へ戻る (reps 回) */
    uint64_t left = reps;
    int bad = 0;
    while (v < expect_len && !bad) {
        uint64_t run, r = wavloop_real_of(&p, v, &run);
        if (r != real || run == 0 || v + run > expect_len)
            bad = 1;
        /* run の範囲内が連続していること */
        for (uint64_t i = 0; i < run && !bad; i++) {
            if (wavloop_real_of(&p, v + i, &(uint64_t){0}) != real + i)
                bad = 1;
        }
        if (bad)
            break;
        v += run;
        real += run;
        if (real == l1 && left) {
            real = l0;
            left--;
        }
    }
    CHECK(!bad && v == expect_len, "mapping mismatch data=%llu l0=%llu l1=%llu reps=%llu at v=%llu",
          (unsigned long long)data, (unsigned long long)l0, (unsigned long long)l1,
          (unsigned long long)reps, (unsigned long long)v);
    CHECK(real == data, "end real=%llu", (unsigned long long)real);
}

static void check_plan_errors(void)
{
    wavloop_info info;
    wavloop_plan p;
    memset(&info, 0, sizeof(info));
    info.format_tag = 1; info.block_align = 2; info.data_off = 44; info.data_size = 1600;
    info.num_loops = 1;

    info.loops[0].start = 200; info.loops[0].end = 599;
    CHECK(wavloop_make_plan(&info, 0, 0, &p) == WL_OK, "basic plan");
    CHECK(p.l0 == 400 && p.l1 == 1200 && p.body == 800, "byte positions l0=%llu l1=%llu",
          (unsigned long long)p.l0, (unsigned long long)p.l1);
    CHECK(p.vdata <= 0xFFFFFFF0u && p.vdata > 0xFFFFFFF0u - 800, "infinite fills size field: %llu",
          (unsigned long long)p.vdata);
    CHECK(wavloop_make_plan(&info, 1, 0, &p) == WL_E_NO_LOOP, "index out of range");
    info.loops[0].end = 800;
    CHECK(wavloop_make_plan(&info, 0, 0, &p) == WL_E_LOOP_RANGE, "end beyond data");
    info.loops[0].start = 300; info.loops[0].end = 200;
    CHECK(wavloop_make_plan(&info, 0, 0, &p) == WL_E_LOOP_RANGE, "end < start");
    info.loops[0].start = 200; info.loops[0].end = 599;
    info.format_tag = 0x0002; /* ADPCM */
    CHECK(wavloop_make_plan(&info, 0, 0, &p) == WL_E_BAD_FORMAT, "ADPCM rejected");
    info.format_tag = 1; info.block_align = 2;
    CHECK(wavloop_make_plan(&info, 0, 1000000000ull, &p) == WL_OK && p.clamped, "huge reps clamped");
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "tests/data";
    char path[512], line[512];

    snprintf(path, sizeof(path), "%s/manifest.txt", dir);
    FILE *m = fopen(path, "r");
    if (!m) {
        printf("cannot open %s\n", path);
        return 2;
    }
    while (fgets(line, sizeof(line), m))
        if (line[0] && line[0] != '\n')
            check_manifest_line(dir, line);
    fclose(m);

    printf("mapping\n");
    check_mapping(1000, 200, 800, 1);
    check_mapping(1000, 0, 1000, 3);   /* 全体ループ */
    check_mapping(1000, 999, 1000, 5); /* 1 サンプルのループ、終端 */
    check_mapping(1000, 0, 1, 2);
    check_mapping(64, 10, 50, 7);

    printf("plan errors\n");
    check_plan_errors();

    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
