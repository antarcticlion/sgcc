// target_x86_64.c — AMD64（x86-64）のロングモードのバックエンド (MIT License)
// Athlon 64 / Opteron（K8）と Phenom / Opteron（K10）。出力は Linux の ELF64（LP64・System V の
// 呼び出し規約）と Windows の PE32+（LLP64・Win64 の呼び出し規約）
//
// 値の持ち方:
//   - 整数・ポインタは RAX。4 バイト未満の型は 32 ビットへ広げた形で持ち、4 バイト以下の型では
//     RAX の上位 32 ビットは不定（8 バイトの型へ変えるときに広げる）
//   - float / double は XMM0
//   - 構造体・共用体・配列・複素数は、置き場の番地を RAX に持つ
//   - 式の途中の値は push / pop。alloca や式の途中からの分岐がある関数では、代わりにフレームの
//     中の置き場を使う（RSP が動いても壊れない）
#include "sgcc.h"
#include "sgcc_link.h"
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef enum { X64_FMT_ELF = 0, X64_FMT_PE } x64_fmt_t;
enum { X64_SEC_TEXT = 0, X64_SEC_RODATA, X64_SEC_DATA, X64_SEC_BSS };
enum { X64_FX_PC32 = 0, X64_FX_CALL, X64_FX_IAT };

enum {
    RAX = 0, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15
};
enum {
    CC_O = 0x0, CC_S = 0x8, CC_B = 0x2, CC_AE = 0x3, CC_E = 0x4, CC_NE = 0x5, CC_BE = 0x6, CC_A = 0x7,
    CC_P = 0xA, CC_NP = 0xB, CC_L = 0xC, CC_GE = 0xD, CC_LE = 0xE, CC_G = 0xF
};

typedef struct { uint8_t *data; uint32_t len, cap; } x64_buf_t;
typedef struct { char *name; int sec; uint32_t off; bool is_global; } x64_sym_t;
typedef struct { uint32_t off; char *sym; int kind; int32_t addend; } x64_fix_t;
typedef struct { int sec; uint32_t off; char *sym; int64_t addend; } x64_grel_t;
typedef struct { uint32_t *p; int n, cap; } x64_plist_t;
typedef struct { char *key, *dll, *sym; uint32_t iat_rva; } x64_imp_t;
typedef struct { char *name; uint32_t addr; bool defined; x64_plist_t patches; } x64_lbl_t;
typedef struct { x64_plist_t brk, cont; bool allow_cont; } x64_loop_t;
typedef struct { const sgcc_node_t *node; x64_plist_t from; } x64_sw_t;
typedef struct { uint64_t bits; bool f32; uint32_t off; int id; } x64_fpc_t;

// 番地: base が負なら RIP 相対で sym + disp、そうでなければ [base + disp]
typedef struct { int base; int32_t disp; const char *sym; } x64_mem_t;
// 整数の値の形
typedef struct { int sz; bool uns, bl; } x64_ity_t;

typedef struct {
    const sgcc_unit_t *unit;
    const sgcc_opts_t *opts;
    sgcc_diag_t *diag;
    x64_fmt_t fmt;
    bool obj_mode;
    unsigned feat; // SGCC_X64_*

    x64_buf_t code, rodata, data;
    uint32_t bss_len;
    x64_sym_t *syms;
    int nsym, cap_sym;
    int *hash; // syms の添字 + 1
    int cap_hash;
    x64_fix_t *fix;
    int nfix, cap_fix;
    x64_grel_t *grel;
    int ngrel, cap_grel;
    x64_imp_t *imps;
    int nimp, cap_imp;
    char **exps;
    int nexp, cap_exp;
    x64_plist_t fstart, fend; // 関数の範囲（PE の .pdata）
    x64_fpc_t *fpc;
    int nfpc, cap_fpc;

    // 関数ごと
    const sgcc_obj_t *cur_fn;
    int frame;       // ここまでに使ったフレームの大きさ
    bool slots;      // 途中の値を push せず、フレームの中に置く
    int depth;       // 途中の値の数
    int adj;         // 呼び出しのために RSP を下げている分（8 バイト単位）
    int *spill;      // slots のときの置き場
    int cap_spill;
    int va_save, va_gp, va_fp, va_stack; // 可変長引数の置き場
    int sret_off;    // 隠し引数（戻り値の番地）の置き場
    uint32_t last_here; // 最後に飛び先になった番地
    x64_plist_t rets;
    x64_lbl_t *lbls;
    int nlbl, cap_lbl;
    x64_loop_t loops[128];
    int nloop;
    x64_sw_t *swp;
    int nswp, cap_swp;
} x64_ctx_t;

// ---- 出力先 ----
static void bn(x64_buf_t *b, const void *p, uint32_t n) {
    if (b->len + n > b->cap) {
        uint32_t nc = b->cap ? b->cap * 2u : 512u;
        while (nc < b->len + n) nc *= 2u;
        b->data = (uint8_t *)realloc(b->data, nc);
        b->cap = nc;
    }
    if (p) memcpy(b->data + b->len, p, n);
    else memset(b->data + b->len, 0, n);
    b->len += n;
}
static void w32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (i * 8));
}
static void w16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void w64(uint8_t *p, uint64_t v) { w32(p, (uint32_t)v); w32(p + 4, (uint32_t)(v >> 32)); }
static void e8(x64_ctx_t *c, unsigned v) { const uint8_t b = (uint8_t)v; bn(&c->code, &b, 1); }
static void e32(x64_ctx_t *c, uint32_t v) { uint8_t b[4]; w32(b, v); bn(&c->code, b, 4); }
static void e64(x64_ctx_t *c, uint64_t v) { uint8_t b[8]; w64(b, v); bn(&c->code, b, 8); }
// 機械語のバイト列。x64_raw(c, 3, 0x0F, 0xAE, 0xF8)
static void x64_raw(x64_ctx_t *c, int n, unsigned a, unsigned b, unsigned d, unsigned e) {
    const unsigned v[4] = {a, b, d, e};
    for (int i = 0; i < n; i++) e8(c, v[i]);
}

static char *x64_dup(const char *s) {
    const size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    memcpy(p, s, n);
    return p;
}

// ---- 記号・再配置 ----
static uint32_t x64_hash(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}
static int x64_find_sym(const x64_ctx_t *c, const char *name) {
    if (c->cap_hash == 0) return -1;
    for (uint32_t h = x64_hash(name);; h++) {
        const int k = c->hash[h & (uint32_t)(c->cap_hash - 1)];
        if (k == 0) return -1;
        if (strcmp(c->syms[k - 1].name, name) == 0) return k - 1;
    }
}
static void x64_hash_put(x64_ctx_t *c, int idx) {
    uint32_t h = x64_hash(c->syms[idx].name);
    while (c->hash[h & (uint32_t)(c->cap_hash - 1)] != 0) h++;
    c->hash[h & (uint32_t)(c->cap_hash - 1)] = idx + 1;
}
static void x64_def_sym(x64_ctx_t *c, const char *name, int sec, uint32_t off, bool global) {
    const int i = x64_find_sym(c, name);
    if (i >= 0) {
        c->syms[i].sec = sec;
        c->syms[i].off = off;
        c->syms[i].is_global = global;
        return;
    }
    if (c->nsym >= c->cap_sym) {
        c->cap_sym = c->cap_sym ? c->cap_sym * 2 : 64;
        c->syms = (x64_sym_t *)realloc(c->syms, (size_t)c->cap_sym * sizeof *c->syms);
    }
    c->syms[c->nsym] = (x64_sym_t){x64_dup(name), sec, off, global};
    c->nsym++;
    if (c->nsym * 2 > c->cap_hash) {
        c->cap_hash = c->cap_hash ? c->cap_hash * 2 : 256;
        free(c->hash);
        c->hash = (int *)calloc((size_t)c->cap_hash, sizeof(int));
        for (int k = 0; k < c->nsym; k++) x64_hash_put(c, k);
    } else {
        x64_hash_put(c, c->nsym - 1);
    }
}
static void x64_add_fix(x64_ctx_t *c, uint32_t off, const char *sym, int kind, int32_t addend) {
    if (c->nfix >= c->cap_fix) {
        c->cap_fix = c->cap_fix ? c->cap_fix * 2 : 128;
        c->fix = (x64_fix_t *)realloc(c->fix, (size_t)c->cap_fix * sizeof *c->fix);
    }
    c->fix[c->nfix++] = (x64_fix_t){off, x64_dup(sym), kind, addend};
}
static void x64_add_grel(x64_ctx_t *c, int sec, uint32_t off, const char *sym, int64_t addend) {
    if (c->ngrel >= c->cap_grel) {
        c->cap_grel = c->cap_grel ? c->cap_grel * 2 : 32;
        c->grel = (x64_grel_t *)realloc(c->grel, (size_t)c->cap_grel * sizeof *c->grel);
    }
    c->grel[c->ngrel++] = (x64_grel_t){sec, off, x64_dup(sym), addend};
}
static void x64_ensure_import(x64_ctx_t *c, const char *key, const char *dll, const char *sym) {
    for (int i = 0; i < c->nimp; i++)
        if (strcmp(c->imps[i].key, key) == 0) return;
    if (c->nimp >= c->cap_imp) {
        c->cap_imp = c->cap_imp ? c->cap_imp * 2 : 32;
        c->imps = (x64_imp_t *)realloc(c->imps, (size_t)c->cap_imp * sizeof *c->imps);
    }
    c->imps[c->nimp++] = (x64_imp_t){x64_dup(key), x64_dup(dll), x64_dup(sym), 0};
}
static void x64_add_export(x64_ctx_t *c, const char *name) {
    for (int i = 0; i < c->nexp; i++)
        if (strcmp(c->exps[i], name) == 0) return;
    if (c->nexp >= c->cap_exp) {
        c->cap_exp = c->cap_exp ? c->cap_exp * 2 : 16;
        c->exps = (char **)realloc(c->exps, (size_t)c->cap_exp * sizeof(char *));
    }
    c->exps[c->nexp++] = x64_dup(name);
}
static void x64_ctx_free(x64_ctx_t *c) {
    free(c->code.data); free(c->rodata.data); free(c->data.data);
    for (int i = 0; i < c->nsym; i++) free(c->syms[i].name);
    free(c->syms); free(c->hash);
    for (int i = 0; i < c->nfix; i++) free(c->fix[i].sym);
    free(c->fix);
    for (int i = 0; i < c->ngrel; i++) free(c->grel[i].sym);
    free(c->grel);
    for (int i = 0; i < c->nimp; i++) { free(c->imps[i].key); free(c->imps[i].dll); free(c->imps[i].sym); }
    free(c->imps);
    for (int i = 0; i < c->nexp; i++) free(c->exps[i]);
    free(c->exps); free(c->fpc); free(c->spill); free(c->rets.p);
    free(c->fstart.p); free(c->fend.p);
    for (int i = 0; i < c->nlbl; i++) { free(c->lbls[i].name); free(c->lbls[i].patches.p); }
    free(c->lbls); free(c->swp);
}

// ---- 命令 ----
static x64_mem_t x64_m(int base, int32_t disp) { return (x64_mem_t){base, disp, NULL}; }
static x64_mem_t x64_ms(const char *sym, int32_t disp) { return (x64_mem_t){-1, disp, sym}; }

enum { F_W = 1, F_B = 2 }; // REX.W / 8 ビットのレジスタ（SPL〜DIL に REX が要る）

static void x64_opc(x64_ctx_t *c, unsigned op) {
    if ((op >> 8) == 0x38u || (op >> 8) == 0x3Au) e8(c, 0x0F); // 0x38xx・0x3Axx は 3 バイトの命令
    if (op > 0xFFFFu) e8(c, op >> 16);
    if (op > 0xFFu) e8(c, op >> 8);
    e8(c, op);
}
// op reg, [m]。immsz は後ろに続く即値の大きさ（RIP 相対の基準がずれる）
static void x64_rm(x64_ctx_t *c, unsigned pfx, unsigned fl, unsigned op, int reg, x64_mem_t m,
                   int immsz) {
    if (pfx) e8(c, pfx);
    unsigned rex = 0x40u | ((fl & F_W) ? 8u : 0u) | ((reg & 8) ? 4u : 0u) |
                   ((m.base >= 8) ? 1u : 0u);
    if (rex != 0x40u || ((fl & F_B) && reg >= 4 && reg < 8)) e8(c, rex);
    x64_opc(c, op);
    const unsigned r = (unsigned)(reg & 7) << 3;
    if (m.base < 0) {
        e8(c, r | 5u);
        x64_add_fix(c, c->code.len, m.sym, X64_FX_PC32, m.disp - immsz);
        e32(c, 0);
        return;
    }
    const unsigned b = (unsigned)(m.base & 7);
    const bool d8 = (m.disp >= -128 && m.disp <= 127);
    const unsigned mod = (m.disp == 0 && b != 5u) ? 0u : (d8 ? 0x40u : 0x80u);
    e8(c, mod | r | b);
    if (b == 4u) e8(c, 0x24);
    if (mod == 0x40u) e8(c, (unsigned)m.disp);
    if (mod == 0x80u) e32(c, (uint32_t)m.disp);
}
static void x64_rr(x64_ctx_t *c, unsigned pfx, unsigned fl, unsigned op, int reg, int rm) {
    if (pfx) e8(c, pfx);
    unsigned rex = 0x40u | ((fl & F_W) ? 8u : 0u) | ((reg & 8) ? 4u : 0u) | ((rm & 8) ? 1u : 0u);
    if (rex != 0x40u || ((fl & F_B) && ((reg >= 4 && reg < 8) || (rm >= 4 && rm < 8)))) e8(c, rex);
    x64_opc(c, op);
    e8(c, 0xC0u | ((unsigned)(reg & 7) << 3) | (unsigned)(rm & 7));
}
static unsigned x64_w(int sz) { return (sz == 8) ? F_W : 0u; }

static void x64_mov_rr(x64_ctx_t *c, int d, int s) { if (d != s) x64_rr(c, 0, F_W, 0x8B, d, s); }
static void x64_mov32_rr(x64_ctx_t *c, int d, int s) { x64_rr(c, 0, 0, 0x8B, d, s); }
static void x64_lea(x64_ctx_t *c, int d, x64_mem_t m) {
    if (m.base >= 0 && m.disp == 0) { x64_mov_rr(c, d, m.base); return; }
    x64_rm(c, 0, F_W, 0x8D, d, m, 0);
}
static void x64_ld64(x64_ctx_t *c, int d, x64_mem_t m) { x64_rm(c, 0, F_W, 0x8B, d, m, 0); }
static void x64_st64(x64_ctx_t *c, x64_mem_t m, int s) { x64_rm(c, 0, F_W, 0x89, s, m, 0); }
static void x64_mov_imm(x64_ctx_t *c, int r, int64_t v, bool keep_flags) {
    if (v == 0 && !keep_flags) {
        x64_rr(c, 0, 0, 0x33, r, r);
    } else if (v >= 0 && v <= 0xFFFFFFFFll) {
        if (r >= 8) e8(c, 0x41);
        e8(c, 0xB8u | (unsigned)(r & 7));
        e32(c, (uint32_t)v);
    } else if (v >= INT32_MIN && v < 0) {
        x64_rr(c, 0, F_W, 0xC7, 0, r);
        e32(c, (uint32_t)v);
    } else {
        e8(c, (r >= 8) ? 0x49 : 0x48);
        e8(c, 0xB8u | (unsigned)(r & 7));
        e64(c, (uint64_t)v);
    }
}
// ADD=0 OR=1 AND=4 SUB=5 XOR=6 CMP=7
static void x64_alu_imm(x64_ctx_t *c, int ext, int r, int32_t v, int sz) {
    const bool s8 = (v >= -128 && v <= 127);
    x64_rr(c, 0, x64_w(sz), s8 ? 0x83 : 0x81, ext, r);
    if (s8) e8(c, (unsigned)v); else e32(c, (uint32_t)v);
}
static void x64_shift_imm(x64_ctx_t *c, int ext, int r, unsigned n, int sz) {
    x64_rr(c, 0, x64_w(sz), 0xC1, ext, r);
    e8(c, n);
}
static void x64_push_r(x64_ctx_t *c, int r) { if (r >= 8) e8(c, 0x41); e8(c, 0x50u | (unsigned)(r & 7)); }
static void x64_pop_r(x64_ctx_t *c, int r) { if (r >= 8) e8(c, 0x41); e8(c, 0x58u | (unsigned)(r & 7)); }
static void x64_test(x64_ctx_t *c, int r, int sz) { x64_rr(c, 0, x64_w(sz), 0x85, r, r); }
static void x64_setcc(x64_ctx_t *c, int cc, int r) { x64_rr(c, 0, F_B, 0x0F90u + (unsigned)cc, 0, r); }
static void x64_setcc_eax(x64_ctx_t *c, int cc) {
    x64_setcc(c, cc, RAX);
    x64_rr(c, 0, F_B, 0x0FB6, RAX, RAX);
}
static void x64_call_sym(x64_ctx_t *c, const char *sym) {
    e8(c, 0xE8);
    x64_add_fix(c, c->code.len, sym, X64_FX_CALL, 0);
    e32(c, 0);
}
static void x64_iat(x64_ctx_t *c, unsigned modrm, const char *dll, const char *sym) {
    char key[160];
    snprintf(key, sizeof key, "__imp_%s", sym);
    x64_ensure_import(c, key, dll, sym);
    e8(c, 0xFF);
    e8(c, modrm); // 0x15 = CALL [RIP+d]、0x25 = JMP [RIP+d]
    x64_add_fix(c, c->code.len, key, X64_FX_IAT, 0);
    e32(c, 0);
}

// ---- 分岐 ----
static void pl_add(x64_plist_t *l, uint32_t v) {
    if (l->n >= l->cap) {
        l->cap = l->cap ? l->cap * 2 : 8;
        l->p = (uint32_t *)realloc(l->p, (size_t)l->cap * sizeof *l->p);
    }
    l->p[l->n++] = v;
}
static uint32_t x64_jmp(x64_ctx_t *c) { e8(c, 0xE9); e32(c, 0); return c->code.len - 4u; }
static uint32_t x64_jcc(x64_ctx_t *c, int cc) {
    e8(c, 0x0F); e8(c, 0x80u + (unsigned)cc); e32(c, 0);
    return c->code.len - 4u;
}
static void x64_patch(x64_ctx_t *c, uint32_t at, uint32_t target) {
    w32(c->code.data + at, target - (at + 4u));
}
static uint32_t x64_here(x64_ctx_t *c) { c->last_here = c->code.len; return c->code.len; }
static void x64_patch_here(x64_ctx_t *c, uint32_t at) { x64_patch(c, at, x64_here(c)); }
static void pl_patch(x64_ctx_t *c, x64_plist_t *l, uint32_t target) {
    for (int i = 0; i < l->n; i++) x64_patch(c, l->p[i], target);
    free(l->p);
    memset(l, 0, sizeof *l);
}
static void pl_patch_here(x64_ctx_t *c, x64_plist_t *l) {
    if (l->n > 0) pl_patch(c, l, x64_here(c));
}

// ---- 型 ----
static bool x64_is_fp(const sgcc_type_t *t) { return t && (t->kind == TY_FLOAT || t->kind == TY_DOUBLE); }
static bool x64_is_mem(const sgcc_type_t *t) {
    return t && (t->kind == TY_STRUCT || t->kind == TY_UNION || t->kind == TY_ARRAY ||
                 t->kind == TY_COMPLEX);
}
static const x64_ity_t IT_INT = {4, false, false}, IT_U64 = {8, true, false};
static x64_ity_t x64_ity(const sgcc_type_t *t) {
    if (!t) return IT_INT;
    if (t->kind == TY_PTR || t->kind == TY_FUNC || x64_is_mem(t)) return IT_U64;
    if (t->kind == TY_BOOL) return (x64_ity_t){1, true, true};
    return (x64_ity_t){(t->size == 1 || t->size == 2 || t->size == 8) ? t->size : 4,
                       t->is_unsigned, false};
}
static x64_ity_t x64_promote(x64_ity_t t) { return (t.sz < 4) ? IT_INT : t; }
static x64_ity_t x64_common(x64_ity_t a, x64_ity_t b) {
    a = x64_promote(a);
    b = x64_promote(b);
    if (a.sz != b.sz) return (a.sz > b.sz) ? a : b;
    a.uns = a.uns || b.uns;
    return a;
}
static int64_t x64_norm(int64_t v, x64_ity_t t) {
    if (t.bl) return v != 0;
    if (t.sz >= 8) return v;
    const int k = 64 - t.sz * 8;
    const uint64_t u = (uint64_t)v << k;
    return t.uns ? (int64_t)(u >> k) : ((int64_t)u >> k);
}

// レジスタ r の値を from から to へ
static void x64_conv_int(x64_ctx_t *c, int r, x64_ity_t from, x64_ity_t to) {
    if (to.bl) {
        if (from.bl) return;
        x64_test(c, r, from.sz);
        x64_setcc(c, CC_NE, r);
        x64_rr(c, 0, F_B, 0x0FB6, r, r);
        return;
    }
    if (to.sz == 8) {
        if (from.sz == 8) return;
        if (from.uns) x64_mov32_rr(c, r, r);
        else if (r == RAX) x64_raw(c, 2, 0x48, 0x98, 0, 0); // CDQE
        else x64_rr(c, 0, F_W, 0x63, r, r);
        return;
    }
    if (to.sz >= 4) return;
    if (from.sz < to.sz && (from.uns || !to.uns)) return;
    if (from.sz == to.sz && from.uns == to.uns) return;
    x64_rr(c, 0, (to.sz == 1) ? F_B : 0u, (to.uns ? 0x0FB6u : 0x0FBEu) + ((to.sz == 2) ? 1u : 0u), r, r);
}
static void x64_load_int(x64_ctx_t *c, int r, x64_ity_t t, x64_mem_t m) {
    if (t.sz >= 4) x64_rm(c, 0, x64_w(t.sz), 0x8B, r, m, 0);
    else x64_rm(c, 0, 0, (t.uns ? 0x0FB6u : 0x0FBEu) + ((t.sz == 2) ? 1u : 0u), r, m, 0);
}
static void x64_store_int(x64_ctx_t *c, int sz, x64_mem_t m, int r) {
    if (sz == 1) x64_rm(c, 0, F_B, 0x88, r, m, 0);
    else x64_rm(c, (sz == 2) ? 0x66 : 0, x64_w(sz), 0x89, r, m, 0);
}
static unsigned x64_fpfx(bool f32) { return f32 ? 0xF3u : 0xF2u; }
static bool x64_f32(const sgcc_type_t *t) { return t && t->kind == TY_FLOAT; }
static void x64_load_fp(x64_ctx_t *c, int x, bool f32, x64_mem_t m) { x64_rm(c, x64_fpfx(f32), 0, 0x0F10, x, m, 0); }
static void x64_store_fp(x64_ctx_t *c, bool f32, x64_mem_t m, int x) { x64_rm(c, x64_fpfx(f32), 0, 0x0F11, x, m, 0); }

static x64_mem_t x64_fp_const(x64_ctx_t *c, double v, bool f32) {
    uint64_t bits = 0;
    if (f32) bits = sgcc_f64_to_f32_bits(v);
    else memcpy(&bits, &v, 8);
    char nm[32];
    for (int i = 0; i < c->nfpc; i++) {
        if (c->fpc[i].bits == bits && c->fpc[i].f32 == f32) {
            snprintf(nm, sizeof nm, ".Lfp_%d", c->fpc[i].id);
            return x64_ms(c->syms[x64_find_sym(c, nm)].name, 0);
        }
    }
    while (c->rodata.len & (f32 ? 3u : 7u)) bn(&c->rodata, NULL, 1);
    if (c->nfpc >= c->cap_fpc) {
        c->cap_fpc = c->cap_fpc ? c->cap_fpc * 2 : 16;
        c->fpc = (x64_fpc_t *)realloc(c->fpc, (size_t)c->cap_fpc * sizeof *c->fpc);
    }
    c->fpc[c->nfpc] = (x64_fpc_t){bits, f32, c->rodata.len, c->nfpc};
    snprintf(nm, sizeof nm, ".Lfp_%d", c->nfpc++);
    x64_def_sym(c, nm, X64_SEC_RODATA, c->rodata.len, false);
    uint8_t b[8];
    w64(b, bits);
    bn(&c->rodata, b, f32 ? 4 : 8);
    return x64_ms(c->syms[x64_find_sym(c, nm)].name, 0);
}

// 整数（RAX）-> XMM0
static void x64_int_to_fp(x64_ctx_t *c, x64_ity_t from, bool f32) {
    if (from.sz < 8 && from.uns && from.sz == 4) { x64_mov32_rr(c, RAX, RAX); from.sz = 8; from.uns = false; }
    x64_rr(c, 0, 0, 0x0F57, 0, 0); // XORPS（前の値への依存を切る）
    if (from.sz == 8 && from.uns) {
        // 最上位ビットが立っていたら、半分（落とす 1 ビットは残す）にして変え、2 倍する
        x64_test(c, RAX, 8);
        const uint32_t big = x64_jcc(c, 0x8); // JS
        x64_rr(c, x64_fpfx(f32), F_W, 0x0F2A, 0, RAX);
        const uint32_t done = x64_jmp(c);
        x64_patch_here(c, big);
        x64_mov32_rr(c, RCX, RAX);
        x64_alu_imm(c, 4, RCX, 1, 4);
        x64_shift_imm(c, 5, RAX, 1, 8);
        x64_rr(c, 0, F_W, 0x0B, RAX, RCX);
        x64_rr(c, x64_fpfx(f32), F_W, 0x0F2A, 0, RAX);
        x64_rr(c, x64_fpfx(f32), 0, 0x0F58, 0, 0);
        x64_patch_here(c, done);
        return;
    }
    x64_rr(c, x64_fpfx(f32), x64_w(from.sz), 0x0F2A, 0, RAX);
}
// XMM0 -> 整数（RAX）。0 の方向へ切り捨てる
static void x64_fp_to_int(x64_ctx_t *c, bool f32, x64_ity_t to) {
    if (to.bl) { // NaN も真
        x64_rr(c, 0, 0, 0x0F57, 1, 1);
        x64_rr(c, f32 ? 0u : 0x66u, 0, 0x0F2E, 0, 1);
        x64_setcc(c, CC_NE, RAX);
        x64_setcc(c, CC_P, RCX);
        x64_rr(c, 0, F_B, 0x0A, RAX, RCX);
        x64_rr(c, 0, F_B, 0x0FB6, RAX, RAX);
        return;
    }
    if (to.sz == 8 && to.uns) {
        const x64_mem_t lim = x64_fp_const(c, 9223372036854775808.0, f32);
        x64_rm(c, f32 ? 0u : 0x66u, 0, 0x0F2E, 0, lim, 0);
        const uint32_t big = x64_jcc(c, CC_AE);
        x64_rr(c, x64_fpfx(f32), F_W, 0x0F2C, RAX, 0);
        const uint32_t done = x64_jmp(c);
        x64_patch_here(c, big);
        x64_rm(c, x64_fpfx(f32), 0, 0x0F5C, 0, lim, 0);
        x64_rr(c, x64_fpfx(f32), F_W, 0x0F2C, RAX, 0);
        x64_rr(c, 0, F_W, 0x0FBA, 7, RAX); // BTC RAX, 63
        e8(c, 63);
        x64_patch_here(c, done);
        return;
    }
    const bool wide = (to.sz == 8 || (to.sz == 4 && to.uns));
    x64_rr(c, x64_fpfx(f32), wide ? F_W : 0u, 0x0F2C, RAX, 0);
    if (to.sz < 4) x64_conv_int(c, RAX, IT_INT, to);
}
static void x64_conv(x64_ctx_t *c, const sgcc_type_t *from, const sgcc_type_t *to) {
    if (!to || to->kind == TY_VOID || !from || from->kind == TY_VOID) return;
    if (x64_is_mem(to)) return;
    const bool ff = x64_is_fp(from), tf = x64_is_fp(to);
    if (ff && tf) {
        if (x64_f32(from) != x64_f32(to)) x64_rr(c, x64_fpfx(x64_f32(from)), 0, 0x0F5A, 0, 0);
    } else if (ff) {
        x64_fp_to_int(c, x64_f32(from), x64_ity(to));
    } else if (tf) {
        x64_int_to_fp(c, x64_ity(from), x64_f32(to));
    } else {
        x64_conv_int(c, RAX, x64_ity(from), x64_ity(to));
    }
}

// ---- フレームと途中の値 ----
static int x64_frame_alloc(x64_ctx_t *c, int size, int align) {
    if (align < 1) align = 1;
    c->frame = (c->frame + size + align - 1) & ~(align - 1);
    return -c->frame;
}
static int x64_spill_off(x64_ctx_t *c, int k) {
    if (k >= c->cap_spill) {
        const int nc = k * 2 + 16;
        c->spill = (int *)realloc(c->spill, (size_t)nc * sizeof(int));
        memset(c->spill + c->cap_spill, 0, (size_t)(nc - c->cap_spill) * sizeof(int));
        c->cap_spill = nc;
    }
    if (c->spill[k] == 0) c->spill[k] = x64_frame_alloc(c, 8, 8);
    return c->spill[k];
}
static void x64_push(x64_ctx_t *c) {
    if (c->slots) x64_st64(c, x64_m(RBP, x64_spill_off(c, c->depth)), RAX);
    else x64_push_r(c, RAX);
    c->depth++;
}
static void x64_pop(x64_ctx_t *c, int r) {
    c->depth--;
    if (c->slots) x64_ld64(c, r, x64_m(RBP, x64_spill_off(c, c->depth)));
    else x64_pop_r(c, r);
}
static void x64_push_x(x64_ctx_t *c) {
    if (c->slots) {
        x64_store_fp(c, false, x64_m(RBP, x64_spill_off(c, c->depth)), 0);
    } else {
        x64_alu_imm(c, 5, RSP, 8, 8);
        x64_store_fp(c, false, x64_m(RSP, 0), 0);
    }
    c->depth++;
}
static void x64_pop_x(x64_ctx_t *c, int x) {
    c->depth--;
    if (c->slots) {
        x64_load_fp(c, x, false, x64_m(RBP, x64_spill_off(c, c->depth)));
    } else {
        x64_load_fp(c, x, false, x64_m(RSP, 0));
        x64_alu_imm(c, 0, RSP, 8, 8);
    }
}
// k 番目に積んだ途中の値の場所
static x64_mem_t x64_tmp(x64_ctx_t *c, int k) {
    if (c->slots) return x64_m(RBP, x64_spill_off(c, k));
    return x64_m(RSP, (c->depth - k - 1 + c->adj) * 8);
}
static void x64_rsp_sub(x64_ctx_t *c, int bytes) {
    if (bytes > 0) x64_alu_imm(c, 5, RSP, bytes, 8);
    c->adj += bytes / 8;
}

// dst と src の基底は RAX・RCX・RSP・RBP・R11 か RIP。R8〜R11・RDX・XMM5 のほかは壊さない
static x64_mem_t x64_mo(x64_mem_t m, int k) { m.disp += k; return m; }
static void x64_copy(x64_ctx_t *c, x64_mem_t dst, x64_mem_t src, int size) {
    if (size > 128) {
        x64_lea(c, RDX, src);
        x64_lea(c, R8, dst);
        x64_mov_rr(c, R9, RCX);
        x64_mov_rr(c, R10, RSI);
        x64_mov_rr(c, R11, RDI);
        x64_mov_rr(c, RSI, RDX);
        x64_mov_rr(c, RDI, R8);
        x64_mov_imm(c, RCX, size / 8, false);
        x64_raw(c, 3, 0xF3, 0x48, 0xA5, 0); // REP MOVSQ
        if (size & 7) {
            x64_mov_imm(c, RCX, size & 7, false);
            x64_raw(c, 2, 0xF3, 0xA4, 0, 0);
        }
        x64_mov_rr(c, RCX, R9);
        x64_mov_rr(c, RSI, R10);
        x64_mov_rr(c, RDI, R11);
        return;
    }
    int k = 0;
    for (; size - k >= 16; k += 16) {
        x64_rm(c, 0, 0, 0x0F10, 5, x64_mo(src, k), 0);
        x64_rm(c, 0, 0, 0x0F11, 5, x64_mo(dst, k), 0);
    }
    for (int s = 8; s > 0; s >>= 1) {
        for (; size - k >= s; k += s) {
            x64_load_int(c, R10, (x64_ity_t){s, true, false}, x64_mo(src, k));
            x64_store_int(c, s, x64_mo(dst, k), R10);
        }
    }
}

// ---- 先に計算しなくてよい式（葉）----
static void x64_expr(x64_ctx_t *c, const sgcc_node_t *n);
static void x64_void(x64_ctx_t *c, const sgcc_node_t *n);
static void x64_stmt(x64_ctx_t *c, const sgcc_node_t *n);

static bool x64_is_import(const x64_ctx_t *c, const sgcc_obj_t *o) {
    return c->fmt == X64_FMT_PE && o && o->is_func && (o->win16_flags & SGCC_W32_IMPORT) &&
           o->import_mod && o->import_sym;
}
static x64_mem_t x64_var_mem(x64_ctx_t *c, const sgcc_obj_t *v, int off) {
    if (v->is_local) return x64_m(RBP, v->offset + off);
    if (x64_is_import(c, v)) {
        char thk[160], key[160];
        snprintf(thk, sizeof thk, "__thk_%s", v->name);
        snprintf(key, sizeof key, "__imp_%s", v->import_sym);
        x64_ensure_import(c, key, v->import_mod, v->import_sym);
        // 名前の置き場は記号表が持つ。番地は後で決める
        if (x64_find_sym(c, thk) < 0) x64_def_sym(c, thk, -1, 0, false);
        return x64_ms(c->syms[x64_find_sym(c, thk)].name, off);
    }
    return x64_ms(v->name, off);
}
static bool x64_bitfield(const sgcc_node_t *n) {
    return n->kind == ND_MEMBER && n->member && n->member->bit_width > 0;
}
// 番地が「変数 + 定数」の左辺値
static bool x64_direct(x64_ctx_t *c, const sgcc_node_t *n, x64_mem_t *m) {
    const sgcc_obj_t *v = NULL;
    int off = 0;
    if (n->kind != ND_VAR && n->kind != ND_MEMBER && n->kind != ND_DEREF) return false;
    if (x64_bitfield(n) || !sgcc_addr_const(n, &v, &off)) return false;
    *m = x64_var_mem(c, v, off);
    return true;
}
static bool x64_leaf_addr(const sgcc_node_t *n) {
    const sgcc_obj_t *v = NULL;
    int off = 0;
    if (n->kind == ND_VAR && n->var && n->var->is_func) return true;
    return sgcc_addr_value_const(n, &v, &off);
}
static bool x64_leaf(const sgcc_node_t *n) {
    if (!n || x64_is_fp(n->ty)) return false;
    if (n->kind == ND_NUM) return true;
    if (n->kind == ND_CAST)
        return n->ty && n->ty->kind != TY_VOID && n->lhs && !x64_is_fp(n->lhs->ty) &&
               !(x64_is_mem(n->ty) && n->ty->kind != TY_ARRAY) && x64_leaf(n->lhs);
    if (x64_leaf_addr(n)) return true;
    const sgcc_obj_t *v = NULL;
    int off = 0;
    return (n->kind == ND_VAR || n->kind == ND_MEMBER || n->kind == ND_DEREF) &&
           !x64_bitfield(n) && sgcc_addr_const(n, &v, &off);
}
// 葉の値を r へ（ほかのレジスタは壊さない）
static void x64_leaf_load(x64_ctx_t *c, const sgcc_node_t *n, int r, bool keep_flags) {
    if (n->kind == ND_NUM) {
        x64_mov_imm(c, r, x64_norm(n->ival, x64_ity(n->ty)), keep_flags);
        return;
    }
    const sgcc_obj_t *v = NULL;
    int off = 0;
    if (n->kind == ND_VAR && n->var && n->var->is_func) {
        x64_lea(c, r, x64_var_mem(c, n->var, 0));
        return;
    }
    if (sgcc_addr_value_const(n, &v, &off)) {
        x64_lea(c, r, x64_var_mem(c, v, off));
        return;
    }
    if (n->kind == ND_CAST) {
        x64_leaf_load(c, n->lhs, r, keep_flags);
        x64_conv_int(c, r, x64_ity(n->lhs->ty), x64_ity(n->ty));
        return;
    }
    x64_mem_t m;
    if (!x64_direct(c, n, &m)) return;
    if (x64_is_mem(n->ty)) x64_lea(c, r, m);
    else x64_load_int(c, r, x64_ity(n->ty), m);
}
// 浮動小数点の値がそのままメモリにある
static bool x64_fp_mem(x64_ctx_t *c, const sgcc_node_t *n, x64_mem_t *m) {
    if (!x64_is_fp(n->ty)) return false;
    if (n->kind == ND_NUM) {
        *m = x64_fp_const(c, n->fval, x64_f32(n->ty));
        return true;
    }
    return x64_direct(c, n, m);
}
static bool x64_fleaf(const sgcc_node_t *n) {
    if (!n || !x64_is_fp(n->ty)) return false;
    if (n->kind == ND_NUM) return true;
    if (n->kind == ND_CAST) return x64_fleaf(n->lhs);
    const sgcc_obj_t *v = NULL;
    int off = 0;
    return (n->kind == ND_VAR || n->kind == ND_MEMBER || n->kind == ND_DEREF) &&
           sgcc_addr_const(n, &v, &off);
}
static void x64_fleaf_load(x64_ctx_t *c, const sgcc_node_t *n, int x) {
    const bool f32 = x64_f32(n->ty);
    x64_mem_t m;
    if (n->kind == ND_NUM && n->fval == 0.0 && !signbit(n->fval)) {
        x64_rr(c, 0, 0, 0x0F57, x, x);
    } else if (n->kind == ND_CAST) {
        x64_fleaf_load(c, n->lhs, x);
        if (x64_f32(n->lhs->ty) != f32) x64_rr(c, x64_fpfx(!f32), 0, 0x0F5A, x, x);
    } else if (x64_fp_mem(c, n, &m)) {
        x64_load_fp(c, x, f32, m);
    }
}

// ポインタの値 e = p + 定数 の p を返す
static const sgcc_node_t *x64_ptr_base(const sgcc_node_t *e, int64_t *off) {
    for (;;) {
        if (e->kind == ND_CAST && e->ty && e->ty->kind == TY_PTR && e->lhs &&
            sgcc_ty_is_ptr_like(e->lhs->ty)) {
            e = e->lhs;
        } else if ((e->kind == ND_ADD || e->kind == ND_SUB) && sgcc_ty_is_ptr_like(e->ty) &&
                   e->lhs && sgcc_ty_is_ptr_like(e->lhs->ty) && sgcc_is_num(e->rhs)) {
            *off += (e->kind == ND_ADD) ? e->rhs->ival : -e->rhs->ival;
            e = e->lhs;
        } else {
            return e;
        }
    }
}
// 左辺値の番地を求める。葉のポインタ越しなら r だけを使う（ほかは RAX を使う）
static bool x64_lv_leaf(x64_ctx_t *c, const sgcc_node_t *n, int r, x64_mem_t *m) {
    if (x64_direct(c, n, m)) return true;
    if (n->kind == ND_MEMBER && n->member && !x64_bitfield(n)) {
        if (!x64_lv_leaf(c, n->lhs, r, m)) return false;
        m->disp += n->member->offset;
        return true;
    }
    if (n->kind != ND_DEREF) return false;
    int64_t off = 0;
    const sgcc_node_t *p = x64_ptr_base(n->lhs, &off);
    if (!x64_leaf(p) || off < -0x40000000 || off > 0x40000000) return false;
    x64_leaf_load(c, p, r, false);
    *m = x64_m(r, (int32_t)off);
    return true;
}
static void x64_lv(x64_ctx_t *c, const sgcc_node_t *n, x64_mem_t *m) {
    if (x64_direct(c, n, m)) return;
    switch (n->kind) {
    case ND_VAR:
        *m = x64_var_mem(c, n->var, 0);
        return;
    case ND_MEMBER:
        x64_lv(c, n->lhs, m);
        if (n->member) m->disp += n->member->offset;
        return;
    case ND_CPART:
        x64_lv(c, n->lhs, m);
        if (n->ival) m->disp += n->lhs->ty->size / 2;
        return;
    case ND_DEREF: {
        int64_t off = 0;
        const sgcc_node_t *p = x64_ptr_base(n->lhs, &off);
        if (off < -0x40000000 || off > 0x40000000) { p = n->lhs; off = 0; }
        x64_expr(c, p);
        *m = x64_m(RAX, (int32_t)off);
        return;
    }
    case ND_COMMA:
        x64_void(c, n->lhs);
        x64_lv(c, n->rhs, m);
        return;
    case ND_STMT_EXPR: case ND_CALL: case ND_ASSIGN: case ND_COND: case ND_CAST:
        x64_expr(c, n); // メモリ型の値は番地
        *m = x64_m(RAX, 0);
        return;
    default:
        sgcc_error(c->diag, NULL, n->line, "x86-64: not an lvalue (kind %d)", (int)n->kind);
        *m = x64_m(RAX, 0);
        return;
    }
}

// ---- 二項演算 ----
typedef struct { enum { OP_IMM, OP_MEM, OP_REG } k; int32_t imm; x64_mem_t m; } x64_opnd_t;

static bool x64_is_imm(const sgcc_node_t *n, x64_ity_t t, int64_t *v) {
    if (!sgcc_is_num(n)) return false;
    *v = x64_norm(x64_norm(n->ival, x64_ity(n->ty)), t);
    if (t.sz == 4) *v = (int32_t)*v;
    return *v >= INT32_MIN && *v <= INT32_MAX;
}

// 左を RAX に、右を op（RCX のこともある）に。どちらも型 t に変えておく
static void x64_operands(x64_ctx_t *c, const sgcc_node_t *l, const sgcc_node_t *r, x64_ity_t t,
                         x64_opnd_t *op, bool need_reg) {
    int64_t v = 0;
    x64_mem_t m;
    if (!need_reg && x64_is_imm(r, t, &v)) {
        x64_expr(c, l);
        x64_conv_int(c, RAX, x64_ity(l->ty), t);
        op->k = OP_IMM;
        op->imm = (int32_t)v;
        return;
    }
    if (!need_reg && !x64_is_mem(r->ty) && !x64_leaf_addr(r) && !x64_is_fp(r->ty) &&
        x64_ity(r->ty).sz == t.sz && t.sz >= 4 && x64_direct(c, r, &m)) {
        x64_expr(c, l);
        x64_conv_int(c, RAX, x64_ity(l->ty), t);
        op->k = OP_MEM;
        op->m = m;
        return;
    }
    op->k = OP_REG;
    if (x64_leaf(r)) {
        x64_expr(c, l);
        x64_conv_int(c, RAX, x64_ity(l->ty), t);
        x64_leaf_load(c, r, RCX, false);
        x64_conv_int(c, RCX, x64_ity(r->ty), t);
        return;
    }
    if (x64_leaf(l) && sgcc_no_side(r)) {
        x64_expr(c, r);
        x64_conv_int(c, RAX, x64_ity(r->ty), t);
        x64_mov_rr(c, RCX, RAX);
        x64_leaf_load(c, l, RAX, false);
        x64_conv_int(c, RAX, x64_ity(l->ty), t);
        return;
    }
    x64_expr(c, l);
    x64_conv_int(c, RAX, x64_ity(l->ty), t);
    x64_push(c);
    x64_expr(c, r);
    x64_conv_int(c, RAX, x64_ity(r->ty), t);
    x64_mov_rr(c, RCX, RAX);
    x64_pop(c, RAX);
}
// op RAX, 右。ext は ADD=0 OR=1 AND=4 SUB=5 XOR=6 CMP=7
static void x64_alu(x64_ctx_t *c, int ext, const x64_opnd_t *op, int sz) {
    const unsigned code = (unsigned)ext * 8u + 3u;
    if (op->k == OP_IMM) x64_alu_imm(c, ext, RAX, op->imm, sz);
    else if (op->k == OP_MEM) x64_rm(c, 0, x64_w(sz), code, RAX, op->m, 0);
    else x64_rr(c, 0, x64_w(sz), code, RAX, RCX);
}

// 整数の比較。フラグを立て、真になる条件を返す
static int x64_icmp(x64_ctx_t *c, const sgcc_node_t *n) {
    const x64_ity_t t = x64_common(x64_ity(n->lhs->ty), x64_ity(n->rhs->ty));
    const sgcc_node_t *l = n->lhs, *r = n->rhs;
    int kind = n->kind;
    bool swap = false;
    if (sgcc_is_num(l) && !sgcc_is_num(r)) { // 定数は右へ
        const sgcc_node_t *x = l;
        l = r;
        r = x;
        swap = true;
    }
    int64_t v = 0;
    x64_mem_t m;
    if (x64_is_imm(r, t, &v)) {
        const x64_ity_t lt = x64_ity(l->ty);
        if (lt.sz == t.sz && !x64_is_mem(l->ty) && !x64_leaf_addr(l) && x64_direct(c, l, &m)) {
            const bool s8 = (v >= -128 && v <= 127);
            x64_rm(c, 0, x64_w(t.sz), s8 ? 0x83 : 0x81, 7, m, s8 ? 1 : 4);
            if (s8) e8(c, (unsigned)v); else e32(c, (uint32_t)v);
        } else {
            x64_expr(c, l);
            x64_conv_int(c, RAX, lt, t);
            if (v == 0) x64_test(c, RAX, t.sz);
            else x64_alu_imm(c, 7, RAX, (int32_t)v, t.sz);
        }
    } else {
        x64_opnd_t op;
        x64_operands(c, l, r, t, &op, false);
        x64_alu(c, 7, &op, t.sz);
    }
    switch (kind) {
    case ND_EQ: return CC_E;
    case ND_NE: return CC_NE;
    case ND_LT: return swap ? (t.uns ? CC_A : CC_G) : (t.uns ? CC_B : CC_L);
    default:    return swap ? (t.uns ? CC_AE : CC_GE) : (t.uns ? CC_BE : CC_LE);
    }
}

// 浮動小数点の 2 つの値を XMM0 と、XMM1 かメモリに
static bool x64_fp_operands(x64_ctx_t *c, const sgcc_node_t *l, const sgcc_node_t *r,
                            const sgcc_type_t *t, x64_mem_t *m) {
    const bool f32 = x64_f32(t);
    if (x64_is_fp(r->ty) && x64_f32(r->ty) == f32 && (r->kind != ND_NUM) && x64_direct(c, r, m)) {
        x64_expr(c, l);
        x64_conv(c, l->ty, t);
        return true;
    }
    if (r->kind == ND_NUM && x64_is_fp(r->ty) && x64_f32(r->ty) == f32) {
        x64_expr(c, l);
        x64_conv(c, l->ty, t);
        *m = x64_fp_const(c, r->fval, f32);
        return true;
    }
    if (x64_fleaf(r)) {
        x64_expr(c, l);
        x64_conv(c, l->ty, t);
        x64_fleaf_load(c, r, 1);
        if (x64_f32(r->ty) != f32) x64_rr(c, x64_fpfx(!f32), 0, 0x0F5A, 1, 1);
        return false;
    }
    if (x64_fleaf(l) && sgcc_no_side(r)) {
        x64_expr(c, r);
        x64_conv(c, r->ty, t);
        x64_rr(c, 0, 0, 0x0F28, 1, 0);
        x64_fleaf_load(c, l, 0);
        x64_conv(c, l->ty, t);
        return false;
    }
    x64_expr(c, l);
    x64_conv(c, l->ty, t);
    x64_push_x(c);
    x64_expr(c, r);
    x64_conv(c, r->ty, t);
    x64_rr(c, 0, 0, 0x0F28, 1, 0);
    x64_pop_x(c, 0);
    return false;
}
static const sgcc_type_t *x64_fp_common(const sgcc_node_t *n) {
    const sgcc_type_t *a = n->lhs->ty, *b = n->rhs->ty;
    if (a->kind == TY_DOUBLE) return a;
    if (b->kind == TY_DOUBLE) return b;
    return x64_is_fp(a) ? a : b;
}
static bool x64_is_cmp(const sgcc_node_t *n) {
    return n->kind == ND_EQ || n->kind == ND_NE || n->kind == ND_LT || n->kind == ND_LE;
}
static bool x64_is_fpcmp(const sgcc_node_t *n) {
    return x64_is_cmp(n) && (x64_is_fp(n->lhs->ty) || x64_is_fp(n->rhs->ty));
}
// UCOMIS。LT・LE は左右を入れ替えて A・AE で見る（比べられないときは偽になる）
static void x64_fcmp(x64_ctx_t *c, const sgcc_node_t *n) {
    const sgcc_type_t *t = x64_fp_common(n);
    const bool swap = (n->kind == ND_LT || n->kind == ND_LE);
    x64_mem_t m;
    if (x64_fp_operands(c, swap ? n->rhs : n->lhs, swap ? n->lhs : n->rhs, t, &m))
        x64_rm(c, x64_f32(t) ? 0u : 0x66u, 0, 0x0F2E, 0, m, 0);
    else
        x64_rr(c, x64_f32(t) ? 0u : 0x66u, 0, 0x0F2E, 0, 1);
}

// 真偽が on と同じなら飛ぶ
static void x64_branch(x64_ctx_t *c, const sgcc_node_t *n, bool on, x64_plist_t *to) {
    switch (n->kind) {
    case ND_NUM: {
        const bool v = x64_is_fp(n->ty) ? (n->fval != 0.0) : (x64_norm(n->ival, x64_ity(n->ty)) != 0);
        if (v == on) pl_add(to, x64_jmp(c));
        return;
    }
    case ND_LOGNOT:
        x64_branch(c, n->lhs, !on, to);
        return;
    case ND_LOGAND:
    case ND_LOGOR:
        if ((n->kind == ND_LOGAND) != on) {
            x64_branch(c, n->lhs, on, to);
            x64_branch(c, n->rhs, on, to);
        } else {
            x64_plist_t skip = {0};
            x64_branch(c, n->lhs, !on, &skip);
            x64_branch(c, n->rhs, on, to);
            pl_patch_here(c, &skip);
        }
        return;
    case ND_COMMA:
        x64_void(c, n->lhs);
        x64_branch(c, n->rhs, on, to);
        return;
    case ND_CAST:
        if (n->ty && n->lhs->ty && !x64_is_fp(n->ty) && !x64_is_mem(n->lhs->ty) &&
            (n->ty->kind == TY_BOOL ||
             (!x64_is_fp(n->lhs->ty) && x64_ity(n->ty).sz >= x64_ity(n->lhs->ty).sz))) {
            x64_branch(c, n->lhs, on, to);
            return;
        }
        break;
    case ND_EQ: case ND_NE: case ND_LT: case ND_LE:
        if (!x64_is_fpcmp(n)) {
            const int cc = x64_icmp(c, n);
            pl_add(to, x64_jcc(c, on ? cc : (cc ^ 1)));
            return;
        }
        x64_fcmp(c, n);
        if (n->kind == ND_LT || n->kind == ND_LE) {
            const int cc = (n->kind == ND_LT) ? CC_A : CC_AE;
            pl_add(to, x64_jcc(c, on ? cc : (cc ^ 1)));
        } else if ((n->kind == ND_NE) == on) { // 等しくないとき（比べられないときも）
            pl_add(to, x64_jcc(c, CC_P));
            pl_add(to, x64_jcc(c, CC_NE));
        } else {
            const uint32_t p = x64_jcc(c, CC_P);
            pl_add(to, x64_jcc(c, CC_E));
            x64_patch_here(c, p);
        }
        return;
    default:
        break;
    }
    x64_expr(c, n);
    if (x64_is_fp(n->ty)) {
        const bool f32 = x64_f32(n->ty);
        x64_rr(c, 0, 0, 0x0F57, 1, 1);
        x64_rr(c, f32 ? 0u : 0x66u, 0, 0x0F2E, 0, 1);
        if (on) {
            pl_add(to, x64_jcc(c, CC_P));
            pl_add(to, x64_jcc(c, CC_NE));
        } else {
            const uint32_t p = x64_jcc(c, CC_P);
            pl_add(to, x64_jcc(c, CC_E));
            x64_patch_here(c, p);
        }
        return;
    }
    x64_test(c, RAX, x64_ity(n->ty).sz >= 8 ? 8 : 4);
    pl_add(to, x64_jcc(c, on ? CC_NE : CC_E));
}

static int x64_log2(uint64_t v) {
    if (v == 0 || (v & (v - 1u)) != 0) return -1;
    int k = 0;
    while (v >>= 1) k++;
    return k;
}

static void x64_int_binary(x64_ctx_t *c, const sgcc_node_t *n) {
    const x64_ity_t rt = x64_ity(n->ty);
    const x64_ity_t lt = x64_ity(n->lhs->ty), rrt = x64_ity(n->rhs->ty);
    x64_opnd_t op;
    if (n->kind == ND_SHL || n->kind == ND_SHR) {
        const x64_ity_t t = x64_promote(lt);
        const int ext = (n->kind == ND_SHL) ? 4 : (t.uns ? 5 : 7);
        int64_t v = 0;
        if (x64_is_imm(n->rhs, IT_INT, &v)) {
            x64_expr(c, n->lhs);
            x64_conv_int(c, RAX, lt, t);
            v &= (t.sz * 8 - 1);
            if (v) x64_shift_imm(c, ext, RAX, (unsigned)v, t.sz);
        } else {
            // 右は低い 8 ビットだけを使うので、左の型に合わせて広げる必要はない
            if (x64_leaf(n->rhs)) {
                x64_expr(c, n->lhs);
                x64_conv_int(c, RAX, lt, t);
                x64_leaf_load(c, n->rhs, RCX, false);
            } else {
                x64_expr(c, n->lhs);
                x64_conv_int(c, RAX, lt, t);
                x64_push(c);
                x64_expr(c, n->rhs);
                x64_mov_rr(c, RCX, RAX);
                x64_pop(c, RAX);
            }
            x64_rr(c, 0, x64_w(t.sz), 0xD3, ext, RAX);
        }
        x64_conv_int(c, RAX, t, rt);
        return;
    }
    if (n->kind == ND_DIV || n->kind == ND_MOD) {
        const x64_ity_t t = x64_common(lt, rrt);
        int64_t v = 0;
        if (t.uns && x64_is_imm(n->rhs, t, &v)) {
            const uint64_t u = (t.sz == 4) ? (uint32_t)v : (uint64_t)v;
            const int k = x64_log2(u);
            if (k >= 0 && (n->kind == ND_DIV || k < 32)) {
                x64_expr(c, n->lhs);
                x64_conv_int(c, RAX, lt, t);
                if (n->kind == ND_DIV) { if (k) x64_shift_imm(c, 5, RAX, (unsigned)k, t.sz); }
                else if (k == 0) x64_mov_imm(c, RAX, 0, false);
                else if (k == 32) x64_mov32_rr(c, RAX, RAX);
                else x64_alu_imm(c, 4, RAX, (int32_t)(u - 1u), t.sz);
                x64_conv_int(c, RAX, t, rt);
                return;
            }
        }
        x64_operands(c, n->lhs, n->rhs, t, &op, true);
        if (t.uns) x64_rr(c, 0, 0, 0x33, RDX, RDX);
        else { if (t.sz == 8) e8(c, 0x48); e8(c, 0x99); } // CDQ / CQO
        x64_rr(c, 0, x64_w(t.sz), 0xF7, t.uns ? 6 : 7, RCX);
        if (n->kind == ND_MOD) x64_mov_rr(c, RAX, RDX);
        x64_conv_int(c, RAX, t, rt);
        return;
    }
    const x64_ity_t t = x64_promote(rt);
    const sgcc_node_t *l = n->lhs, *r = n->rhs;
    if (n->kind != ND_SUB && x64_leaf(l) && !x64_leaf(r) && sgcc_no_side(r)) { // 交換してよい演算
        l = n->rhs;
        r = n->lhs;
    }
    x64_operands(c, l, r, t, &op, false);
    switch (n->kind) {
    case ND_ADD:    x64_alu(c, 0, &op, t.sz); break;
    case ND_SUB:    x64_alu(c, 5, &op, t.sz); break;
    case ND_BITAND: x64_alu(c, 4, &op, t.sz); break;
    case ND_BITOR:  x64_alu(c, 1, &op, t.sz); break;
    case ND_BITXOR: x64_alu(c, 6, &op, t.sz); break;
    default: // ND_MUL
        if (op.k == OP_IMM) {
            const bool s8 = (op.imm >= -128 && op.imm <= 127);
            const int k = (op.imm > 0) ? x64_log2((uint64_t)op.imm) : -1;
            if (k >= 0) {
                if (k) x64_shift_imm(c, 4, RAX, (unsigned)k, t.sz);
                break;
            }
            x64_rr(c, 0, x64_w(t.sz), s8 ? 0x6B : 0x69, RAX, RAX);
            if (s8) e8(c, (unsigned)op.imm); else e32(c, (uint32_t)op.imm);
        } else if (op.k == OP_MEM) {
            x64_rm(c, 0, x64_w(t.sz), 0x0FAF, RAX, op.m, 0);
        } else {
            x64_rr(c, 0, x64_w(t.sz), 0x0FAF, RAX, RCX);
        }
        break;
    }
    x64_conv_int(c, RAX, t, rt);
}

// ---- 代入 ----
static void x64_store(x64_ctx_t *c, const sgcc_type_t *t, x64_mem_t m, int r) {
    if (x64_is_fp(t)) x64_store_fp(c, x64_f32(t), m, 0);
    else x64_store_int(c, x64_ity(t).sz, m, r);
}
static void x64_assign(x64_ctx_t *c, const sgcc_node_t *n, bool need) {
    const sgcc_type_t *t = n->ty ? n->ty : n->lhs->ty;
    x64_mem_t m;
    if (x64_is_mem(t)) {
        x64_mem_t s;
        if (x64_direct(c, n->lhs, &m)) {
            x64_lv(c, n->rhs, &s);
            x64_copy(c, m, s, t->size);
            if (need) x64_lea(c, RAX, m);
            return;
        }
        if (x64_direct(c, n->rhs, &s)) {
            x64_lv(c, n->lhs, &m);
            x64_copy(c, m, s, t->size);
            if (need) x64_lea(c, RAX, m);
            return;
        }
        x64_lv(c, n->lhs, &m);
        x64_lea(c, RAX, m);
        x64_push(c);
        x64_lv(c, n->rhs, &s);
        x64_pop(c, RCX);
        x64_copy(c, x64_m(RCX, 0), s, t->size);
        if (need) x64_mov_rr(c, RAX, RCX);
        return;
    }
    const bool fp = x64_is_fp(t);
    const x64_ity_t it = x64_ity(t);
    // 変数への代入と、副作用のない右辺は、値を先に計算する（番地を積んだまま setjmp を越えない）
    if (x64_direct(c, n->lhs, &m) || (sgcc_no_side(n->rhs) && x64_lv_leaf(c, n->lhs, RCX, &m))) {
        const bool direct = (m.base != RCX);
        int64_t v = 0;
        if (!need && !fp && !it.bl && x64_is_imm(n->rhs, it, &v)) {
            x64_rm(c, (it.sz == 2) ? 0x66 : 0, x64_w(it.sz), (it.sz == 1) ? 0xC6 : 0xC7, 0, m,
                   (it.sz == 1) ? 1 : ((it.sz == 2) ? 2 : 4));
            if (it.sz == 1) e8(c, (unsigned)v);
            else if (it.sz == 2) { e8(c, (unsigned)v); e8(c, (unsigned)v >> 8); }
            else e32(c, (uint32_t)v);
            return;
        }
        x64_expr(c, n->rhs);
        x64_conv(c, n->rhs->ty, t);
        if (!direct) (void)x64_lv_leaf(c, n->lhs, RCX, &m);
        x64_store(c, t, m, RAX);
        return;
    }
    if (fp && x64_fleaf(n->rhs)) {
        x64_lv(c, n->lhs, &m);
        x64_fleaf_load(c, n->rhs, 0);
        x64_conv(c, n->rhs->ty, t);
        x64_store(c, t, m, 0);
        return;
    }
    if (!fp && x64_leaf(n->rhs)) {
        x64_lv(c, n->lhs, &m);
        x64_leaf_load(c, n->rhs, RCX, false);
        x64_conv_int(c, RCX, x64_ity(n->rhs->ty), it);
        x64_store(c, t, m, RCX);
        if (need) x64_mov_rr(c, RAX, RCX);
        return;
    }
    x64_lv(c, n->lhs, &m);
    x64_lea(c, RAX, m);
    x64_push(c);
    x64_expr(c, n->rhs);
    x64_conv(c, n->rhs->ty, t);
    x64_pop(c, RCX);
    x64_store(c, t, x64_m(RCX, 0), RAX);
}

#include "target_x86_64_call.inc"

// ---- 式 ----
static void x64_void(x64_ctx_t *c, const sgcc_node_t *n) {
    if (!n) return;
    if (n->kind == ND_ASSIGN) { x64_assign(c, n, false); return; }
    if (n->kind == ND_CAST) { x64_void(c, n->lhs); return; }
    if (n->kind == ND_COMMA) { x64_void(c, n->lhs); x64_void(c, n->rhs); return; }
    if (n->kind == ND_NUM) return;
    // 値を使わない後置の ++ は (代入) - 1
    if ((n->kind == ND_SUB || n->kind == ND_ADD) && n->lhs->kind == ND_ASSIGN && sgcc_is_num(n->rhs)) {
        x64_assign(c, n->lhs, false);
        return;
    }
    if (n->kind == ND_STMT_EXPR) {
        for (const sgcc_node_t *s = n->body; s; s = s->next) x64_stmt(c, s);
        return;
    }
    if (n->kind == ND_COND) {
        x64_plist_t f = {0};
        x64_branch(c, n->cond, false, &f);
        x64_void(c, n->then_br);
        const uint32_t e = x64_jmp(c);
        pl_patch_here(c, &f);
        x64_void(c, n->else_br);
        x64_patch_here(c, e);
        return;
    }
    x64_expr(c, n);
}

static void x64_expr(x64_ctx_t *c, const sgcc_node_t *n) {
    if (!n || c->diag->has_error) return;
    x64_mem_t m;
    if (x64_leaf(n)) { x64_leaf_load(c, n, RAX, false); return; }
    if (x64_fleaf(n)) { x64_fleaf_load(c, n, 0); return; }
    switch (n->kind) {
    case ND_VAR: case ND_MEMBER: case ND_DEREF: case ND_CPART:
        x64_lv(c, n, &m);
        if (x64_is_mem(n->ty) || (n->ty && n->ty->kind == TY_FUNC)) x64_lea(c, RAX, m);
        else if (x64_is_fp(n->ty)) x64_load_fp(c, 0, x64_f32(n->ty), m);
        else x64_load_int(c, RAX, x64_ity(n->ty), m);
        return;
    case ND_ADDR:
        x64_lv(c, n->lhs, &m);
        x64_lea(c, RAX, m);
        return;
    case ND_ASSIGN:
        x64_assign(c, n, true);
        return;
    case ND_COMMA:
        x64_void(c, n->lhs);
        x64_expr(c, n->rhs);
        return;
    case ND_NEG:
        x64_expr(c, n->lhs);
        x64_conv(c, n->lhs->ty, n->ty);
        if (x64_is_fp(n->ty)) { // 符号のビットを反す
            const bool f32 = x64_f32(n->ty);
            x64_rr(c, 0x66, 0, 0x0F76, 1, 1); // PCMPEQD
            x64_rr(c, 0x66, 0, f32 ? 0x0F72 : 0x0F73, 6, 1);
            e8(c, f32 ? 31 : 63);
            x64_rr(c, 0, 0, 0x0F57, 0, 1);
        } else {
            const x64_ity_t t = x64_ity(n->ty);
            x64_rr(c, 0, x64_w(t.sz), 0xF7, 3, RAX);
            x64_conv_int(c, RAX, x64_promote(t), t);
        }
        return;
    case ND_BITNOT: {
        const x64_ity_t t = x64_ity(n->ty);
        x64_expr(c, n->lhs);
        x64_conv(c, n->lhs->ty, n->ty);
        x64_rr(c, 0, x64_w(t.sz), 0xF7, 2, RAX);
        x64_conv_int(c, RAX, x64_promote(t), t);
        return;
    }
    case ND_CAST:
        if (!n->ty || n->ty->kind == TY_VOID) { x64_void(c, n->lhs); return; }
        x64_expr(c, n->lhs);
        x64_conv(c, n->lhs->ty, n->ty);
        return;
    case ND_EQ: case ND_NE: case ND_LT: case ND_LE:
        if (!x64_is_fpcmp(n)) {
            x64_setcc_eax(c, x64_icmp(c, n));
            return;
        }
        x64_fcmp(c, n);
        if (n->kind == ND_LT || n->kind == ND_LE) {
            x64_setcc_eax(c, (n->kind == ND_LT) ? CC_A : CC_AE);
        } else {
            const bool eq = (n->kind == ND_EQ);
            x64_setcc(c, eq ? CC_E : CC_NE, RAX);
            x64_setcc(c, eq ? CC_NP : CC_P, RCX);
            x64_rr(c, 0, F_B, eq ? 0x22 : 0x0A, RAX, RCX);
            x64_rr(c, 0, F_B, 0x0FB6, RAX, RAX);
        }
        return;
    case ND_LOGNOT:
        if (!x64_is_fp(n->lhs->ty) && n->lhs->kind != ND_LOGAND && n->lhs->kind != ND_LOGOR) {
            x64_expr(c, n->lhs);
            x64_test(c, RAX, x64_ity(n->lhs->ty).sz >= 8 ? 8 : 4);
            x64_setcc_eax(c, CC_E);
            return;
        }
        // fallthrough
    case ND_LOGAND: case ND_LOGOR: {
        x64_plist_t f = {0};
        x64_branch(c, n, false, &f);
        x64_mov_imm(c, RAX, 1, false);
        const uint32_t e = x64_jmp(c);
        pl_patch_here(c, &f);
        x64_mov_imm(c, RAX, 0, false);
        x64_patch_here(c, e);
        return;
    }
    case ND_COND: {
        const sgcc_node_t *a = n->then_br, *b = n->else_br;
        const bool is_void = (!n->ty || n->ty->kind == TY_VOID);
        if (is_void) { x64_void(c, n); return; }
        const x64_ity_t t = x64_ity(n->ty);
        if (x64_leaf(a) && x64_leaf(b) && !x64_is_mem(n->ty) && !t.bl && x64_is_cmp(n->cond) &&
            !x64_is_fpcmp(n->cond)) { // 分岐なし（CMOV）。読み込みと符号の拡張はフラグを変えない
            const int cc = x64_icmp(c, n->cond);
            x64_leaf_load(c, b, RAX, true);
            x64_conv_int(c, RAX, x64_ity(b->ty), t);
            x64_leaf_load(c, a, RCX, true);
            x64_conv_int(c, RCX, x64_ity(a->ty), t);
            x64_rr(c, 0, x64_w(t.sz), 0x0F40u + (unsigned)cc, RAX, RCX);
            return;
        }
        x64_plist_t f = {0};
        x64_branch(c, n->cond, false, &f);
        x64_expr(c, a);
        x64_conv(c, a->ty, n->ty);
        const uint32_t e = x64_jmp(c);
        pl_patch_here(c, &f);
        x64_expr(c, b);
        x64_conv(c, b->ty, n->ty);
        x64_patch_here(c, e);
        return;
    }
    case ND_CALL:
        x64_call(c, n);
        return;
    case ND_STMT_EXPR:
        for (const sgcc_node_t *s = n->body; s; s = s->next) {
            if (!s->next && s->kind == ND_EXPR_STMT) {
                if (n->ty && n->ty->kind == TY_VOID) { x64_void(c, s->lhs); continue; }
                x64_expr(c, s->lhs);
                if (s->lhs) x64_conv(c, s->lhs->ty, n->ty);
            } else {
                x64_stmt(c, s);
            }
        }
        return;
    case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV:
        if (x64_is_fp(n->ty) || x64_is_fp(n->lhs->ty) || x64_is_fp(n->rhs->ty)) {
            const sgcc_type_t *t = x64_fp_common(n);
            const unsigned op = (n->kind == ND_ADD) ? 0x0F58u : (n->kind == ND_SUB) ? 0x0F5Cu :
                                (n->kind == ND_MUL) ? 0x0F59u : 0x0F5Eu;
            if (x64_fp_operands(c, n->lhs, n->rhs, t, &m)) x64_rm(c, x64_fpfx(x64_f32(t)), 0, op, 0, m, 0);
            else x64_rr(c, x64_fpfx(x64_f32(t)), 0, op, 0, 1);
            x64_conv(c, t, n->ty);
            return;
        }
        x64_int_binary(c, n);
        return;
    case ND_MOD: case ND_BITAND: case ND_BITOR: case ND_BITXOR: case ND_SHL: case ND_SHR:
        x64_int_binary(c, n);
        return;
    default:
        sgcc_error(c->diag, NULL, n->line, "x86-64: unsupported expression node %d", (int)n->kind);
        return;
    }
}

// ---- 文 ----
static x64_lbl_t *x64_lbl(x64_ctx_t *c, const char *name) {
    for (int i = 0; i < c->nlbl; i++)
        if (strcmp(c->lbls[i].name, name) == 0) return &c->lbls[i];
    if (c->nlbl >= c->cap_lbl) {
        c->cap_lbl = c->cap_lbl ? c->cap_lbl * 2 : 16;
        c->lbls = (x64_lbl_t *)realloc(c->lbls, (size_t)c->cap_lbl * sizeof *c->lbls);
    }
    x64_lbl_t *l = &c->lbls[c->nlbl++];
    memset(l, 0, sizeof *l);
    l->name = x64_dup(name);
    return l;
}
static void x64_loop_push(x64_ctx_t *c, bool cont, int line) {
    if (c->nloop >= 128) {
        sgcc_error(c->diag, NULL, line, "x86-64: loops are nested too deeply");
        return;
    }
    memset(&c->loops[c->nloop], 0, sizeof c->loops[0]);
    c->loops[c->nloop++].allow_cont = cont;
}
static void x64_loop_pop(x64_ctx_t *c, uint32_t cont_to) {
    if (c->nloop <= 0) return;
    x64_loop_t *l = &c->loops[--c->nloop];
    pl_patch(c, &l->cont, cont_to);
    pl_patch_here(c, &l->brk);
}

typedef struct { int64_t v; const sgcc_node_t *node; } x64_case_t;
static int x64_case_s(const void *a, const void *b) {
    const int64_t x = ((const x64_case_t *)a)->v, y = ((const x64_case_t *)b)->v;
    return (x > y) - (x < y);
}
static int x64_case_u(const void *a, const void *b) {
    const uint64_t x = (uint64_t)((const x64_case_t *)a)->v, y = (uint64_t)((const x64_case_t *)b)->v;
    return (x > y) - (x < y);
}
static void x64_cmp_case(x64_ctx_t *c, int64_t v, x64_ity_t t) {
    const int64_t s = (t.sz == 4) ? (int32_t)v : v;
    if (s >= INT32_MIN && s <= INT32_MAX) {
        x64_alu_imm(c, 7, RAX, (int32_t)s, t.sz);
    } else {
        x64_mov_imm(c, RCX, s, false);
        x64_rr(c, 0, F_W, 0x3B, RAX, RCX);
    }
}
// 値の並んだ case を二分して比べる
static void x64_switch_tree(x64_ctx_t *c, const x64_case_t *cs, int n, x64_ity_t t, int base,
                            x64_plist_t *def) {
    if (n <= 4) {
        for (int i = 0; i < n; i++) {
            x64_cmp_case(c, cs[i].v, t);
            const uint32_t j = x64_jcc(c, CC_E);
            for (int k = base; k < c->nswp; k++)
                if (c->swp[k].node == cs[i].node) { pl_add(&c->swp[k].from, j); break; }
        }
        pl_add(def, x64_jmp(c));
        return;
    }
    const int h = n / 2;
    x64_cmp_case(c, cs[h].v, t);
    const uint32_t hi = x64_jcc(c, t.uns ? CC_AE : CC_GE);
    x64_switch_tree(c, cs, h, t, base, def);
    x64_patch_here(c, hi);
    x64_switch_tree(c, cs + h, n - h, t, base, def);
}
static void x64_add_sw(x64_ctx_t *c, const sgcc_node_t *node) {
    if (c->nswp >= c->cap_swp) {
        c->cap_swp = c->cap_swp ? c->cap_swp * 2 : 32;
        c->swp = (x64_sw_t *)realloc(c->swp, (size_t)c->cap_swp * sizeof *c->swp);
    }
    c->swp[c->nswp++] = (x64_sw_t){node, {0}};
}
static void x64_switch(x64_ctx_t *c, const sgcc_node_t *n) {
    const x64_ity_t t = x64_promote(x64_ity(n->cond->ty));
    x64_expr(c, n->cond);
    x64_conv_int(c, RAX, x64_ity(n->cond->ty), t);
    x64_loop_push(c, false, n->line);
    const int base = c->nswp;
    int ncase = 0;
    for (const sgcc_node_t *k = n->case_next; k; k = k->case_next) ncase++;
    x64_case_t *cs = (x64_case_t *)malloc((size_t)(ncase + 1) * sizeof *cs);
    int i = 0;
    for (const sgcc_node_t *k = n->case_next; k; k = k->case_next) {
        cs[i++] = (x64_case_t){x64_norm(k->ival, t), k};
        x64_add_sw(c, k);
    }
    qsort(cs, (size_t)ncase, sizeof *cs, t.uns ? x64_case_u : x64_case_s);
    x64_plist_t def = {0};
    x64_switch_tree(c, cs, ncase, t, base, &def);
    free(cs);
    if (n->default_case) {
        x64_add_sw(c, n->default_case);
        c->swp[c->nswp - 1].from = def;
    } else if (c->nloop > 0) {
        for (int k = 0; k < def.n; k++) pl_add(&c->loops[c->nloop - 1].brk, def.p[k]);
        free(def.p);
    }
    x64_stmt(c, n->then_br);
    for (int k = base; k < c->nswp; k++) free(c->swp[k].from.p);
    c->nswp = base;
    x64_loop_pop(c, 0);
}

static void x64_stmt(x64_ctx_t *c, const sgcc_node_t *n) {
    if (!n || c->diag->has_error) return;
    switch (n->kind) {
    case ND_BLOCK:
        for (const sgcc_node_t *s = n->body; s; s = s->next) x64_stmt(c, s);
        return;
    case ND_EXPR_STMT:
        x64_void(c, n->lhs);
        return;
    case ND_IF: {
        x64_plist_t f = {0};
        x64_branch(c, n->cond, false, &f);
        x64_stmt(c, n->then_br);
        if (n->else_br) {
            const uint32_t e = x64_jmp(c);
            pl_patch_here(c, &f);
            x64_stmt(c, n->else_br);
            x64_patch_here(c, e);
        } else {
            pl_patch_here(c, &f);
        }
        return;
    }
    case ND_WHILE: case ND_FOR: {
        // 条件は後ろに置く（1 周あたりの分岐を 1 つにする）
        if (n->kind == ND_FOR && n->init) x64_stmt(c, n->init);
        x64_loop_push(c, true, n->line);
        uint32_t to_cond = 0;
        if (n->cond) to_cond = x64_jmp(c);
        const uint32_t top = x64_here(c);
        x64_stmt(c, n->then_br);
        const uint32_t cont = x64_here(c);
        if (n->kind == ND_FOR && n->inc) x64_void(c, n->inc);
        x64_plist_t t = {0};
        if (n->cond) {
            x64_patch_here(c, to_cond);
            x64_branch(c, n->cond, true, &t);
        } else {
            pl_add(&t, x64_jmp(c));
        }
        pl_patch(c, &t, top);
        x64_loop_pop(c, cont);
        return;
    }
    case ND_DO: {
        x64_loop_push(c, true, n->line);
        const uint32_t top = x64_here(c);
        x64_stmt(c, n->then_br);
        const uint32_t cont = x64_here(c);
        x64_plist_t t = {0};
        x64_branch(c, n->cond, true, &t);
        pl_patch(c, &t, top);
        x64_loop_pop(c, cont);
        return;
    }
    case ND_SWITCH:
        x64_switch(c, n);
        return;
    case ND_CASE: case ND_DEFAULT:
        for (int i = c->nswp - 1; i >= 0; i--) {
            if (c->swp[i].node != n) continue;
            pl_patch_here(c, &c->swp[i].from);
            break;
        }
        x64_stmt(c, n->lhs);
        return;
    case ND_LABEL:
        if (n->label_name) {
            x64_lbl_t *l = x64_lbl(c, n->label_name);
            l->defined = true;
            l->addr = x64_here(c);
            pl_patch(c, &l->patches, l->addr);
        }
        x64_stmt(c, n->lhs);
        return;
    case ND_GOTO:
        if (n->label_name) {
            const uint32_t j = x64_jmp(c);
            x64_lbl_t *l = x64_lbl(c, n->label_name);
            if (l->defined) x64_patch(c, j, l->addr);
            else pl_add(&l->patches, j);
        }
        return;
    case ND_BREAK:
        if (c->nloop > 0) pl_add(&c->loops[c->nloop - 1].brk, x64_jmp(c));
        return;
    case ND_CONTINUE:
        for (int i = c->nloop - 1; i >= 0; i--) {
            if (!c->loops[i].allow_cont) continue;
            pl_add(&c->loops[i].cont, x64_jmp(c));
            break;
        }
        return;
    case ND_RETURN:
        x64_return(c, n);
        pl_add(&c->rets, x64_jmp(c));
        return;
    case ND_ASM:
        x64_asm(c, n->asm_text);
        return;
    default:
        x64_void(c, n);
        return;
    }
}

#include "target_x86_64_rt.inc"
#include "target_x86_64_fmt.inc"

// ---- ユニット全体 ----
static bool x64_compile_unit(const sgcc_unit_t *unit, const sgcc_opts_t *opts, x64_fmt_t fmt,
                             bool obj_mode, x64_ctx_t *c, bool *is_dll, bool *is_gui,
                             sgcc_diag_t *diag) {
    memset(c, 0, sizeof *c);
    c->unit = unit;
    c->opts = opts;
    c->diag = diag;
    c->fmt = fmt;
    c->obj_mode = obj_mode;
    const int feat = sgcc_x86_64_features(unit->target ? unit->target->name : NULL, opts ? opts->cpu_name : NULL);
    if (feat < 0) {
        sgcc_error(diag, NULL, 0, "x86-64: unknown --cpu=%s", opts->cpu_name);
        return false;
    }
    c->feat = (unsigned)feat;
    if (opts && opts->fmt_name && strcmp(opts->fmt_name, "flat") == 0) {
        sgcc_error(diag, NULL, 0, "x86-64: --fmt=flat is not supported");
        return false;
    }
    x64_entry_t e;
    memset(&e, 0, sizeof e);
    bool has_exports = false;
    for (const sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (!g->is_func || !g->is_defined) continue;
        if (strcmp(g->name, "main") == 0) { e.main = true; e.main_args = (g->params != NULL); }
        if (strcmp(g->name, "WinMain") == 0) e.winmain = true;
        if (strcmp(g->name, "DllMain") == 0) e.dllmain = true;
        if (g->win16_flags & SGCC_W16_EXPORT) has_exports = true;
    }
    e.dll = (fmt == X64_FMT_PE) && (e.dllmain || (!e.main && !e.winmain && has_exports));
    if (is_dll) *is_dll = e.dll;
    if (is_gui) *is_gui = (fmt == X64_FMT_PE) && !e.dll && e.winmain && !e.main;
    if (!obj_mode) x64_startup(c, &e);
    x64_unit_code(c, unit, false);
    if (diag->has_error) return false;
    if (!obj_mode) {
        x64_runtime(c, NULL, 0);
        x64_thunks(c);
    }
    return !diag->has_error;
}

static bool x64_emit_elf(const sgcc_unit_t *unit, const sgcc_opts_t *opts, const char *out_path,
                         sgcc_diag_t *diag) {
    x64_ctx_t c;
    const bool ok = x64_compile_unit(unit, opts, X64_FMT_ELF, false, &c, NULL, NULL, diag) &&
                    x64_write_elf(&c, out_path);
    x64_ctx_free(&c);
    return ok;
}
static bool x64_emit_pe(const sgcc_unit_t *unit, const sgcc_opts_t *opts, const char *out_path,
                        sgcc_diag_t *diag) {
    x64_ctx_t c;
    bool dll = false, gui = false;
    const bool ok = x64_compile_unit(unit, opts, X64_FMT_PE, false, &c, &dll, &gui, diag) &&
                    x64_write_pe(&c, out_path, dll, gui, (opts && opts->app_name) ? opts->app_name : "a.exe");
    x64_ctx_free(&c);
    return ok;
}
static bool x64_build_object(const sgcc_unit_t *unit, const sgcc_opts_t *opts, uint8_t **out,
                             uint32_t *out_len, sgcc_diag_t *diag) {
    x64_ctx_t c;
    const bool ok = x64_compile_unit(unit, opts, X64_FMT_ELF, true, &c, NULL, NULL, diag) &&
                    x64_write_obj(&c, unit, out, out_len);
    x64_ctx_free(&c);
    return ok;
}

// リンクのとき（sgcc_link.c）: _start と、足りない実行時の関数だけのオブジェクト
static bool x64_link_rt(const char *const *need, int n_need, uint8_t **out, uint32_t *out_len,
                        sgcc_diag_t *diag) {
    x64_ctx_t c;
    sgcc_unit_t u;
    memset(&c, 0, sizeof c);
    memset(&u, 0, sizeof u);
    u.target = &g_sgcc_targets_x86_64[0];
    c.unit = &u;
    c.diag = diag;
    c.fmt = X64_FMT_ELF;
    c.obj_mode = true;
    x64_entry_t e;
    memset(&e, 0, sizeof e);
    e.main = e.main_args = true;
    x64_startup(&c, &e);
    x64_runtime(&c, need, n_need);
    const bool ok = !diag->has_error && x64_write_obj(&c, NULL, out, out_len);
    x64_ctx_free(&c);
    return ok;
}
sgcc_x86_64_rt_hook_fn sgcc_x86_64_get_rt_hook(void) { return x64_link_rt; }

// ---- ターゲット ----
#define X64_COMMON_MACROS                                                                    \
    "__SGCC_X86_64__", "__x86_64__", "__x86_64", "__amd64__", "__amd64", \
    "__SIZEOF_INT__=4", "__SIZEOF_POINTER__=8", "__LITTLE_ENDIAN__=1"
static const char *const k_x64_elf_macros[] = {
    X64_COMMON_MACROS, "__LP64__", "_LP64", "__SIZEOF_LONG__=8", "__linux__", "__unix__",
    "__ELF__", NULL
};
static const char *const k_x64_pe_macros[] = {
    X64_COMMON_MACROS, "__SGCC_X86_64_PE__", "_WIN32", "_WIN64", "__WIN32__", "__WIN64__", "WIN32",
    "__PE__", "__SIZEOF_LONG__=4", NULL
};
#define X64_TARGET(nm, text, lsz, ext, mac, emit, build)                                     \
    {                                                                                        \
        .name = nm, .desc = text, .ptr_size = 8, .ptr_align = 8, .long_size = lsz,            \
        .long_align = lsz, .int_size = 4, .int_align = 4, .float_size = 4, .float_align = 4,  \
        .double_align = 8, .is_little_endian = true, .char_is_unsigned = false,               \
        .encode_fp64 = NULL, .out_ext = ext, .predef_macros = mac, .emit_file = emit,         \
        .emit_asm = NULL, .build_object = build                                               \
    }
#define X64_PAIR(nm, text)                                                                   \
    X64_TARGET(nm, text " (Linux ELF64)", 8, ".out", k_x64_elf_macros, x64_emit_elf, x64_build_object), \
    X64_TARGET(nm "-pe", text " (Windows PE32+ .EXE / .DLL)", 4, ".exe", k_x64_pe_macros, x64_emit_pe, NULL)
// 命令の組は sgcc_x86_64_cpu_bits（sgcc.h）が名前から決める
const sgcc_target_t g_sgcc_targets_x86_64[SGCC_X86_64_NTARGETS] = {
    X64_PAIR("x86-64", "x86-64 baseline, SSE2"),
    X64_PAIR("athlon64", "AMD Athlon 64 / Opteron (K8) x86-64 + SSE2 + 3DNow!"),
    X64_PAIR("k10", "AMD K10 (Phenom / Opteron) x86-64 + SSE3 + SSE4a + LZCNT/POPCNT"),
    X64_PAIR("bobcat", "AMD Bobcat x86-64 + SSSE3 + SSE4a + LZCNT/POPCNT"),
    X64_PAIR("bdver1", "AMD Bulldozer x86-64-v2 + SSE4a + LZCNT + AES (no AVX code)"),
    X64_PAIR("nocona", "Intel Pentium 4 EM64T / Pentium D x86-64 + SSE3"),
    X64_PAIR("core2", "Intel Core 2 (65 nm) x86-64 + SSSE3"),
    X64_PAIR("penryn", "Intel Core 2 (45 nm) x86-64 + SSE4.1"),
    X64_PAIR("nehalem", "Intel Core i7 (1st gen) x86-64-v2, SSE4.2 + POPCNT"),
    X64_PAIR("westmere", "Intel Westmere x86-64-v2 + AES + PCLMULQDQ"),
    X64_PAIR("x86-64-v2", "x86-64-v2, SSE4.2 + POPCNT + CMPXCHG16B"),
};
