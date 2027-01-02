// sgcc_mod.c — sgcc.ovl から部品を読み込む（sgnano 版だけ。決まりは sgcc_mod.h） (MIT License)
// 2027-01-02
//   sgcc.ovl（tools/sgx_modules.py が書く。語はリトルエンディアン）:
//     頭 { "SGCO", 版, 像と対の番号, 部品の数 }、部品の表 ent_t x 数、部品ごとに 像と直す所の表
//   常駐の像と部品は続きの番地に 1 回で結んであるので、置いた番地との差を足せば動く:
//     in   部品の中の、部品を指す語      += 部品のずれ
//     res  部品の中の、常駐を指す語      += 常駐の置き場
//     call 部品から常駐への BL / B.W     相対の距離を、ずれの差だけ直す
//     back 常駐の中の、部品を指す語      読み込むと本物の番地、返すと元の印
#include "sgcc.h"

#if defined(SGCC_SGX_MODULES)
#include <sgx_api.h>
#include "disasm/fdisasm.h"

extern const sgx_api_t *sgx;
extern const sgx_header_t sgx_header; // 像の頭 = 常駐の置き場（結んだ番地は 0）

#define OVL_MAGIC 0x4F434753u // "SGCO"
#define OVL_VERSION 1u
#define MARK 0xE5C00000u // 読み込む前の値 = MARK | 部品の番号。呼んでしまえば必ず止まる番地

typedef struct {
    uint32_t magic, version, id, count;
} ovl_head_t;
typedef struct {
    char name[20];
    uint32_t off;              // ファイルの中の位置。像、in、res、call、back の順に並ぶ
    uint32_t image, mem, link; // 像の長さ（後ろの 0 は省く）・置き場の長さ・結んだ番地
    uint32_t n_in, n_res, n_call, n_back;
} ent_t;

// 道具が書き込む。0 のままなら、分ける前の像
const volatile uint32_t sgcc_mod_id = 0u;

typedef struct loaded {
    struct loaded *next;
    uint8_t *base;
    uint32_t mem, index, refs, n_back;
    uint32_t *back; // 常駐の中の位置
} loaded_t;
static loaded_t *g_loaded;
static char g_path[200];

int sgx_main(const sgx_api_t *api, int argc, char **argv);
void sgcc_mod_init(const char *argv0);

__attribute__((noreturn)) static void fail(const char *why) {
    char b[320];
    const int n = snprintf(b, sizeof b, "sgcc: %s: %s\n", g_path, why);
    if (n > 0) sgx->term_write_err(b, ((unsigned)n < sizeof b) ? (unsigned)n : (unsigned)sizeof b - 1u);
    exit(1);
}

// sgcc.ovl は sgcc.sgx と同じフォルダに置く
void sgcc_mod_init(const char *argv0) {
    size_t n = 0;
    for (size_t i = 0; argv0 && argv0[i]; i++)
        if (argv0[i] == '/' || argv0[i] == '\\' || argv0[i] == ':') n = i + 1u;
    if (n > sizeof g_path - 9u) n = 0;
    memcpy(g_path, argv0 ? argv0 : "", n);
    memcpy(g_path + n, "sgcc.ovl", 9u);
}

static void rd(sgx_file_t *f, uint32_t off, void *dst, uint32_t len) {
    if (len && sgx->ra_read(f, off, dst, len)) fail("read error");
}

static void *take(uint32_t n) {
    void *const p = sgx->psram_alloc(n, 16u);
    if (!p) {
        char b[80];
        snprintf(b, sizeof b, "out of memory (%lu bytes for a module)", (unsigned long)n);
        fail(b);
    }
    return p;
}

// BL（T1）と B.W（T4）: 飛び先までの距離に d を足す
static void fix_call(uint8_t *p, uint32_t d) {
    uint16_t h[2];
    memcpy(h, p, 4);
    const uint32_t s = (h[0] >> 10) & 1u, j1 = (h[1] >> 13) & 1u, j2 = (h[1] >> 11) & 1u;
    uint32_t v = (s << 24) | ((1u ^ j1 ^ s) << 23) | ((1u ^ j2 ^ s) << 22) | ((h[0] & 0x3FFu) << 12) |
                 ((h[1] & 0x7FFu) << 1);
    if (s) v |= 0xFE000000u;
    v += d;
    if (v + 0x1000000u >= 0x2000000u) fail("a module is too far from the program");
    const uint32_t t = (v >> 24) & 1u, i1 = (v >> 23) & 1u, i2 = (v >> 22) & 1u;
    h[0] = (uint16_t)((h[0] & 0xF800u) | (t << 10) | ((v >> 12) & 0x3FFu));
    h[1] = (uint16_t)((h[1] & 0xD000u) | ((1u ^ i1 ^ t) << 13) | ((1u ^ i2 ^ t) << 11) | ((v >> 1) & 0x7FFu));
    memcpy(p, h, 4);
}

enum { FIX_IN, FIX_RES, FIX_CALL };
static uint32_t fix_list(sgx_file_t *f, uint32_t off, uint32_t n, int kind, uint8_t *m, uint32_t mem,
                         uint32_t shift) {
    const uint32_t base = (uint32_t)(uintptr_t)&sgx_header;
    uint32_t at[64];
    while (n > 0) {
        const uint32_t k = (n < 64u) ? n : 64u;
        rd(f, off, at, k * 4u);
        for (uint32_t i = 0; i < k; i++) {
            if (at[i] + 4u > mem) fail("damaged file");
            if (kind == FIX_CALL) {
                fix_call(m + at[i], base - shift);
            } else {
                uint32_t w;
                memcpy(&w, m + at[i], 4);
                w += (kind == FIX_IN) ? shift : base;
                memcpy(m + at[i], &w, 4);
            }
        }
        off += k * 4u;
        n -= k;
    }
    return off;
}

static void load(uint32_t index) {
    int e = 0;
    sgx_file_t *const f = sgx->ra_open(g_path, &e);
    if (!f) fail("cannot open (put it in the same folder as sgcc.sgx)");
    ovl_head_t h;
    ent_t t;
    rd(f, 0, &h, sizeof h);
    if (h.magic != OVL_MAGIC || h.version != OVL_VERSION) fail("not a sgcc overlay file");
    if (h.id != sgcc_mod_id) fail("does not match this sgcc.sgx (install both files from the same version)");
    if (index >= h.count) fail("damaged file");
    rd(f, (uint32_t)(sizeof h + index * sizeof t), &t, sizeof t);
    if (t.image > t.mem) fail("damaged file");
    loaded_t *const l = (loaded_t *)calloc(1, sizeof *l);
    l->index = index;
    l->mem = t.mem;
    l->base = (uint8_t *)take(t.mem);
    rd(f, t.off, l->base, t.image);
    memset(l->base + t.image, 0, t.mem - t.image);
    const uint32_t shift = (uint32_t)(uintptr_t)l->base - t.link;
    uint32_t off = fix_list(f, t.off + t.image, t.n_in, FIX_IN, l->base, t.mem, shift);
    off = fix_list(f, off, t.n_res, FIX_RES, l->base, t.mem, shift);
    off = fix_list(f, off, t.n_call, FIX_CALL, l->base, t.mem, shift);
    l->n_back = t.n_back;
    l->back = (uint32_t *)malloc((size_t)t.n_back * 8u); // { 常駐の中の位置, 部品の番地 }
    rd(f, off, l->back, t.n_back * 8u);
    sgx->ra_close(f);
    for (uint32_t i = 0; i < t.n_back; i++) {
        if (l->back[i * 2u] + 4u > sgx_header.image_size) fail("damaged file");
        *(volatile uint32_t *)((uintptr_t)&sgx_header + l->back[i * 2u]) = l->back[i * 2u + 1u] + shift;
    }
    l->next = g_loaded;
    g_loaded = l;
    __asm volatile("dsb\n isb" ::: "memory"); // 書いたコードを取り込み直す
}

static loaded_t **find(uint32_t v) {
    loaded_t **p = &g_loaded;
    while (*p && v - (uint32_t)(uintptr_t)(*p)->base >= (*p)->mem) p = &(*p)->next;
    return p;
}

void sgcc_mod_need(const void *slot) {
    const volatile uint32_t *const w = (const volatile uint32_t *)slot;
    if ((*w & 0xFFFF0000u) == MARK) load(*w & 0xFFFFu);
    loaded_t *const l = *find(*w);
    if (l) l->refs++; // 分けていない像では、どれにも当たらない
}

void sgcc_mod_release(const void *slot) {
    loaded_t **const p = find(*(const volatile uint32_t *)slot);
    loaded_t *const l = *p;
    if (!l || --l->refs > 0) return;
    for (uint32_t i = 0; i < l->n_back; i++)
        *(volatile uint32_t *)((uintptr_t)&sgx_header + l->back[i * 2u]) = MARK | l->index;
    *p = l->next;
    sgx->psram_free(l->base);
    free(l->back);
    free(l);
}

// ---- 部品の関数を名前で呼ぶ所（--wrap で差し替える。CMakeLists.txt）----
// 逆アセンブラは、初めて使うときに読み込んだまま置く
#define DIS(ret, fn, params, args)                                                   \
    ret __real_##fn params;                                                          \
    ret __wrap_##fn params;                                                          \
    ret __wrap_##fn params {                                                         \
        static ret (*const k_mod_##fn) params = __real_##fn;                         \
        if ((SGCC_MOD_PTR(uint32_t, k_mod_##fn) & 0xFFFF0000u) == MARK) sgcc_mod_need(&k_mod_##fn); \
        return (*(ret (*const volatile *) params)&k_mod_##fn)args;                   \
    }
DIS(const char *, fdis_cpu_label, (fdis_cpu_t cpu), (cpu))
DIS(uint32_t, fdis_entry_off, (fdis_cpu_t cpu, const uint8_t *p, uint32_t n), (cpu, p, n))
DIS(bool, fdis_decode, (fdis_cpu_t cpu, const uint8_t *p, uint32_t n, uint32_t addr, fdis_insn_t *out),
    (cpu, p, n, addr, out))

void __real_sgcc_cray1_prepare(sgcc_unit_t *u, const sgcc_opts_t *opts, sgcc_diag_t *diag);
void __wrap_sgcc_cray1_prepare(sgcc_unit_t *u, const sgcc_opts_t *opts, sgcc_diag_t *diag);
void __wrap_sgcc_cray1_prepare(sgcc_unit_t *u, const sgcc_opts_t *opts, sgcc_diag_t *diag) {
    static void (*const k_mod_cray1)(sgcc_unit_t *, const sgcc_opts_t *, sgcc_diag_t *) = __real_sgcc_cray1_prepare;
    (*(void (*const volatile *)(sgcc_unit_t *, const sgcc_opts_t *, sgcc_diag_t *))&k_mod_cray1)(u, opts, diag);
}
#endif
