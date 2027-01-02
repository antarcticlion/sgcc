// runner.c — QEMU（mps2-an505）で sgcc.sgx と sgcc.ovl をそのまま走らせる (MIT License)
// 2027-01-02
//   引数（セミホスティング）: <sgcc.sgx> <sgcc への引数...>。ファイルはホストのものを読み書きする。
//   ファームの代わりに、sgcc が使う口だけを用意する。像と部品は psram_alloc の置き場（先頭から詰める）、
//   malloc は別の置き場に取る。引数の中の空白は 0x01 で渡す
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sgx_api.h"
#include "sgx_heap_abi.h"

#define POOL ((uint8_t *)0x80000000u) // psram_alloc の置き場
#define HEAP ((uint8_t *)0x80800000u) // malloc の置き場
#define HALF (8u << 20)

extern uint32_t __bss_start, __bss_end, __stack_top;
extern const void *const dtab[];
extern const unsigned dtab_n;
void reset_handler(void);
void fault_c(const uint32_t *sp);

// ---- セミホスティング ----
static int semi(int op, const void *arg) {
    register int r0 __asm("r0") = op;
    register const void *r1 __asm("r1") = arg;
    __asm volatile("bkpt 0xab" : "+r"(r0) : "r"(r1) : "memory");
    return r0;
}
#define SEMI(op, ...) semi(op, (const uint32_t[]){__VA_ARGS__})
static int h_open(const char *p, unsigned mode) { return SEMI(0x01, (uint32_t)p, mode, strlen(p)); }
static int h_read(int h, void *b, uint32_t n) { return n ? SEMI(0x06, (uint32_t)h, (uint32_t)b, n) : 0; }
static int h_write(int h, const void *b, uint32_t n) { return n ? SEMI(0x05, (uint32_t)h, (uint32_t)b, n) : 0; }
static uint32_t h_len(int h) { return (uint32_t)SEMI(0x0C, (uint32_t)h); }
static void h_close(int h) { SEMI(0x02, (uint32_t)h); }
static int h_out, h_err;

__attribute__((noreturn)) static void finish(int code) {
    h_close(h_out);
    h_close(h_err);
    SEMI(0x20, 0x20026u, (uint32_t)code);
    for (;;) {}
}
static void say(const char *s) { h_write(h_err, s, strlen(s)); }

void fault_c(const uint32_t *sp) {
    char t[128];
    snprintf(t, sizeof t, "runner: fault at %08lx (lr %08lx, cfsr %08lx)\n", (unsigned long)sp[6],
             (unsigned long)sp[5], (unsigned long)*(volatile uint32_t *)0xE000ED28u);
    say(t);
    finish(99);
}
__attribute__((naked)) static void fault(void) {
    __asm volatile("tst lr, #4\n ite eq\n mrseq r0, msp\n mrsne r0, psp\n b fault_c");
}
__attribute__((section(".vectors"), used)) static void (*const vectors[16])(void) = {
    (void (*)(void))&__stack_top, reset_handler, fault, fault, fault, fault, fault, fault};

// ---- psram_alloc: 空いている最初の所。返した所は塗りつぶして、あとから使えば分かるようにする ----
typedef struct blk {
    struct blk *next;
    uint32_t at, n;
} blk_t;
static blk_t blks[64], *used;
static void *psram_alloc(uint32_t n, uint32_t al) {
    if (al < 8u) al = 8u;
    n = (n + 15u) & ~15u;
    blk_t *b = blks, **p = &used;
    while (b < blks + 64 && b->n) b++;
    uint32_t at = 0;
    for (;; p = &(*p)->next) {
        at = (at + al - 1u) & ~(al - 1u);
        if (at + n <= (*p ? (*p)->at : HALF)) break;
        if (!*p) return NULL;
        at = (*p)->at + (*p)->n;
    }
    if (b == blks + 64) return NULL;
    *b = (blk_t){*p, at, n};
    *p = b;
    memset(POOL + at, 0xA5, n);
    return POOL + at;
}
static void psram_free(void *q) {
    for (blk_t **p = &used; *p; p = &(*p)->next) {
        blk_t *const b = *p;
        if (POOL + b->at != (uint8_t *)q) continue;
        memset(q, 0x5A, b->n);
        *p = b->next;
        b->n = 0;
        return;
    }
}
void *_sbrk(ptrdiff_t d);
void *_sbrk(ptrdiff_t d) {
    static uint32_t top;
    if (top + (uint32_t)d > HALF) return (void *)-1;
    void *const p = HEAP + top;
    top += (uint32_t)d;
    return p;
}
void *sgx_hf_malloc(sgx_heap_t *h, size_t n) { (void)h; return malloc(n ? n : 1u); }
void sgx_hf_free(sgx_heap_t *h, void *q) { (void)h; free(q); }
void *sgx_hf_realloc(sgx_heap_t *h, void *q, size_t n) { (void)h; return realloc(q, n ? n : 1u); }
uint32_t sgx_hf_reserve(sgx_heap_t *h, uint32_t n) { (void)h; return n; }
int sgx_hf_add_region(sgx_heap_t *h, void *p, uint32_t n) { (void)h; (void)p; (void)n; return -1; }

// ---- ファームの口 ----
static void a_exit(int c) { finish(c); }
static void a_out(const char *s, unsigned n) { h_write(h_out, s, n); }
static void a_err(const char *s, unsigned n) { h_write(h_err, s, n); }
// 端末の 1 行: 作業フォルダの stdin.txt から読む
static unsigned a_getline(char *b, unsigned max) {
    static int h;
    if (!h) h = h_open("stdin.txt", 1);
    return h < 0 ? 0u : max - (unsigned)SEMI(0x06, (uint32_t)h, (uint32_t)b, max);
}
// newlib-nano の printf は長さの z・t・j を知らないので、同じ幅の l・ll に読み替える
static int a_vsnprintf(char *b, size_t n, const char *f, va_list ap) {
    static char g[8192];
    size_t k = 0;
    for (; *f && k < sizeof g - 32u; f++) {
        g[k++] = *f;
        if (*f != '%') continue;
        while (f[1] && strchr("-+ #0123456789.*", f[1])) g[k++] = *++f;
        if (f[1] == 'z' || f[1] == 't') { g[k++] = 'l'; f++; }
        else if (f[1] == 'j') { g[k++] = 'l'; g[k++] = 'l'; f++; }
        else if (f[1] == '%') g[k++] = *++f;
    }
    g[k] = 0;
    return vsnprintf(b, n, g, ap);
}
static uint32_t a_ms(void) { static uint32_t t; return ++t; }
typedef struct { int h; uint32_t size; } file_t;
static sgx_file_t *a_ra_open(const char *p, int *err) {
    const int h = h_open(p, 1);
    if (h < 0) { if (err) *err = SGX_ENOENT; return NULL; }
    file_t *const f = malloc(sizeof *f);
    *f = (file_t){h, h_len(h)};
    return (sgx_file_t *)f;
}
static int a_ra_read(sgx_file_t *q, uint32_t off, void *d, uint32_t n) {
    const file_t *const f = (const file_t *)q;
    if (off > f->size || n > f->size - off || SEMI(0x0A, (uint32_t)f->h, off) < 0) return SGX_EIO;
    return h_read(f->h, d, n) ? SGX_EIO : 0;
}
static uint32_t a_ra_size(sgx_file_t *q) { return ((const file_t *)q)->size; }
static void a_ra_close(sgx_file_t *q) { h_close(((const file_t *)q)->h); free(q); }
static int a_stat(const char *p, sgx_stat_t *st) {
    const int h = h_open(p, 1);
    if (h < 0) return SGX_ENOENT;
    memset(st, 0, sizeof *st);
    st->size = h_len(h);
    h_close(h);
    return 0;
}
static int a_read_file(const char *p, void *d, uint32_t max, uint32_t *got) {
    const int h = h_open(p, 1);
    if (h < 0) return SGX_ENOENT;
    const uint32_t size = h_len(h), n = size < max ? size : max;
    const int r = h_read(h, d, n);
    h_close(h);
    if (got) *got = n;
    return (r || size > max) ? SGX_EIO : 0;
}
static int a_write_file(const char *p, const void *s, uint32_t n) {
    const int h = h_open(p, 5);
    if (h < 0) return SGX_EIO;
    const int r = h_write(h, s, n);
    h_close(h);
    return r ? SGX_EIO : 0;
}
static int a_remove(const char *p) { return SEMI(0x0E, (uint32_t)p, strlen(p)) ? SGX_ENOENT : 0; }
static int a_rename(const char *f, const char *t) {
    return SEMI(0x0F, (uint32_t)f, strlen(f), (uint32_t)t, strlen(t)) ? SGX_EIO : 0;
}
static const void *const *a_double_funcs(unsigned *n) { *n = dtab_n; return dtab; }

void reset_handler(void) {
    for (uint32_t *p = &__bss_start; p < &__bss_end; p++) *p = 0;
    *(volatile uint32_t *)0xE000ED88u |= 0xFu << 20; // FPU
    __asm volatile("dsb\n isb");
    h_out = h_open(":tt", 4);
    h_err = h_open(":tt", 8);
    static char cmd[4096];
    static char *argv[128];
    int argc = 0;
    SEMI(0x15, (uint32_t)cmd, sizeof cmd);
    for (char *t = strtok(cmd, " "); t && argc < 127; t = strtok(NULL, " ")) {
        for (char *u = t; *u; u++) if (*u == 1) *u = ' ';
        argv[argc++] = t;
    }
    const int h = argc ? h_open(argv[0], 1) : -1;
    sgx_header_t hd;
    if (h < 0 || h_read(h, &hd, sizeof hd)) { say("runner: cannot read the program\n"); finish(98); }
    uint8_t *const img = psram_alloc(hd.image_size + hd.bss_size, 16u);
    SEMI(0x0A, (uint32_t)h, 0u);
    h_read(h, img, hd.image_size);
    memset(img + hd.image_size, 0, hd.bss_size);
    for (uint32_t i = 0; i < hd.reloc_count; i++) {
        uint32_t at;
        h_read(h, &at, 4);
        *(uint32_t *)(img + at) += (uint32_t)img - hd.link_base;
    }
    h_close(h);
    static sgx_api_t api;
    api.abi_major = SGX_ABI_MAJOR;
    api.abi_minor = SGX_ABI_MINOR;
    api.size = sizeof api;
    api.exit = a_exit;
    api.term_write = a_out;
    api.term_write_err = a_err;
    api.term_getline = a_getline;
    api.log = a_err;
    api.vsnprintf = a_vsnprintf;
    api.ms = a_ms;
    api.psram_alloc = psram_alloc;
    api.psram_free = psram_free;
    api.double_funcs = a_double_funcs;
    api.strtod = strtod;
    api.strtof = strtof;
    api.ra_open = a_ra_open;
    api.ra_read = a_ra_read;
    api.ra_size = a_ra_size;
    api.ra_close = a_ra_close;
    api.stat = a_stat;
    api.read_file = a_read_file;
    api.write_file = a_write_file;
    api.remove = a_remove;
    api.rename = a_rename;
    __asm volatile("dsb\n isb");
    finish(((sgx_entry_t)(img + (hd.entry - hd.link_base)))(&api, argc, argv));
}
