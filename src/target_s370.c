// target_s370.c — IBM System/370 Model 168 (3168) ネイティブコード生成器（.370）
// 2026-12-25 (MIT License)
//
//   sgcc --target=s370 file.c [-o out.370]
//   sgcc --target=s370 file.c -o out.obj     IBM の Object Deck（80 バイトのカード。s370m168 で走らせる）
//   sgcc --target=s370 -S file.c [-o out.s]
//
// 32-bit ビッグエンディアン・フラットイメージ（ロード番地 0x010000、初期 SP=0x0FF000）。
//   - R0      : スクラッチ / SVC 200 syscall 番号（ベース・インデックス不使用）
//   - R1      : 式評価結果・関数戻り値 / SVC 200 引数 1
//   - R2, R3  : 演算補助・乗除算ペア (R2:R3) / SVC 200 引数 2, 3
//   - R4, R5  : アドレス計算・スクラッチ
//   - R6      : インライン定数ロード・長距離分岐ベース (BALR 6,0)
//   - R7, R8  : ブロックコピー・ループ補助
//   - R11     : フレームポインタ (FP)
//   - R13     : スタックポインタ (SP、降順 4 バイト整列)
//   - R14     : リンクレジスタ (LR)
//   - R15     : 呼び出し先アドレス / SVC 200 戻り値
//   - OS 連携 : comrun の S/370 HLE SVC 200（exit/putchar/getchar/file I/O/argc/argv/gfx）
#include "sgcc.h"
#include "sgcc_target_defs.h"
#include "fdisasm.h"
#if defined(SGCC_BUILD_SGX) && !defined(SGCC_HOST_TEST)
#include "sgx_api.h"
extern const sgx_api_t *sgx;
#endif
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define S370_LOAD_BASE  0x010000u
#define S370_STACK_TOP  0x0FF000u

/* GPR indices */
enum {
    R0 = 0, R1 = 1, R2 = 2, R3 = 3, R4 = 4, R5 = 5, R6 = 6, R7 = 7,
    R8 = 8, R9 = 9, R10 = 10, R11 = 11, R12 = 12, R13 = 13, R14 = 14, R15 = 15
};

/* Condition code masks for BC / BCR (bit0=CC0(eq/0), bit1=CC1(lt/neg), bit2=CC2(gt/pos), bit3=CC3(ovf)) */
enum {
    CC_ALL = 15,
    CC_EQ  = 8,
    CC_NE  = 7,
    CC_LT  = 4,
    CC_GT  = 2,
    CC_LE  = 12, /* CC0 | CC1 */
    CC_GE  = 10  /* CC0 | CC2 */
};

typedef struct {
    uint8_t *data;
    uint32_t len;
    uint32_t cap;
} s370_buf_t;

typedef struct {
    char *name;
    uint32_t addr; /* absolute guest address */
    bool defined;
} s370_sym_t;

typedef struct {
    uint32_t off;  /* byte offset inside img */
    int sym;       /* index in syms */
    int32_t addend;
} s370_fix_t;

typedef struct {
    const sgcc_unit_t *unit;
    sgcc_diag_t *diag;
    bool err;

    s370_buf_t img; /* bytes past cap are counted in len but not stored */
    s370_sym_t *syms;
    int n_syms, cap_syms;
    s370_fix_t *fixes;
    int n_fixes, cap_fixes;

    uint32_t bss_start;
    uint32_t bss_end;

    int lbl_seq;
    const sgcc_obj_t *cur_fn;
    uint32_t cur_va_off;
    char cur_ret_lbl[48];
    char break_lbl[48];
    char cont_lbl[48];
    bool has_break;
    bool has_cont;
    int local_top; /* positive bytes below R11 */

    /* Builtin runtime requirements */
    bool need_udivmod;
    bool need_putchar;
    bool need_getchar;
    bool need_puts;
    bool need_putint;
    bool need_strlen;
    bool need_strcmp;
    bool need_strcpy;
    bool need_strncpy;
    bool need_memcpy;
    bool need_memmove;
    bool need_memset;
    bool need_memcmp;
    bool need_exit;
    bool need_uexit;
    bool need_abort;
    bool need_sys;
    bool need_gfx;
    bool need_setjmp;
    bool need_s370_wto;
    bool need_s370_stidp;
    bool need_s370_stck;

    bool os360;       /* --target=s370-os360: OS/360 services instead of SVC 200 */
    unsigned os_want; /* referenced entries of k_os_alias */
} s370_cg_t;

static void cg_err(s370_cg_t *c, int line, const char *fmt, ...)
    SGCC_PRINTF_ATTR(3, 4);
static void cg_err(s370_cg_t *c, int line, const char *fmt, ...) {
    if (c->err) return;
    c->err = true;
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    sgcc_error(c->diag, NULL, line, "s370: %s", msg);
}

static char *xstrdup_s(const char *s) {
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1u);
    memcpy(p, s, n + 1u);
    return p;
}

static void b8(s370_cg_t *c, uint8_t v) {
    if (c->img.len < c->img.cap) c->img.data[c->img.len] = v;
    c->img.len++;
}

static void b16(s370_cg_t *c, uint16_t v) {
    b8(c, (uint8_t)(v >> 8));
    b8(c, (uint8_t)(v & 0xFFu));
}

static void b32(s370_cg_t *c, uint32_t v) {
    b16(c, (uint16_t)(v >> 16));
    b16(c, (uint16_t)(v & 0xFFFFu));
}

static void patch32(s370_cg_t *c, uint32_t off, uint32_t v) {
    if (off + 4u > c->img.cap) return;
    c->img.data[off + 0u] = (uint8_t)(v >> 24);
    c->img.data[off + 1u] = (uint8_t)((v >> 16) & 0xFFu);
    c->img.data[off + 2u] = (uint8_t)((v >> 8) & 0xFFu);
    c->img.data[off + 3u] = (uint8_t)(v & 0xFFu);
}

static void align_img(s370_cg_t *c, uint32_t a) {
    while ((c->img.len & (a - 1u)) != 0u) b8(c, 0u);
}

static uint32_t cur_addr(const s370_cg_t *c) {
    return S370_LOAD_BASE + c->img.len;
}

static int sym_find_or_add(s370_cg_t *c, const char *name) {
    for (int i = c->n_syms - 1; i >= 0; i--) { /* local labels are near the end */
        if (strcmp(c->syms[i].name, name) == 0) return i;
    }
    if (c->n_syms >= c->cap_syms) {
        c->cap_syms = c->cap_syms ? c->cap_syms * 2 : 128;
        c->syms = (s370_sym_t *)realloc(c->syms, (size_t)c->cap_syms * sizeof(s370_sym_t));
    }
    int idx = c->n_syms++;
    c->syms[idx].name = xstrdup_s(name);
    c->syms[idx].addr = 0u;
    c->syms[idx].defined = false;
    return idx;
}

static void sym_define_addr(s370_cg_t *c, const char *name, uint32_t addr) {
    int idx = sym_find_or_add(c, name);
    c->syms[idx].addr = addr;
    c->syms[idx].defined = true;
}

static void sym_define_here(s370_cg_t *c, const char *name) {
    sym_define_addr(c, name, cur_addr(c));
}

static void add_fix32(s370_cg_t *c, uint32_t off, const char *sym, int32_t addend) {
    if (c->n_fixes >= c->cap_fixes) {
        c->cap_fixes = c->cap_fixes ? c->cap_fixes * 2 : 256;
        c->fixes = (s370_fix_t *)realloc(c->fixes, (size_t)c->cap_fixes * sizeof(s370_fix_t));
    }
    s370_fix_t *f = &c->fixes[c->n_fixes++];
    f->off = off;
    f->sym = sym_find_or_add(c, sym);
    f->addend = addend;
}

static void new_lbl(s370_cg_t *c, char out[48]) {
    snprintf(out, 48, ".L%d", ++c->lbl_seq);
}

static bool user_defines_func(const s370_cg_t *c, const char *name) {
    for (const sgcc_obj_t *g = c->unit->globals; g; g = g->next) {
        if (g->is_func && g->is_defined && strcmp(g->name, name) == 0) return true;
    }
    return false;
}

/* ---- S/370 Instruction Emitters ---- */
static void e_rr(s370_cg_t *c, uint8_t op, int r1, int r2) {
    b8(c, op);
    b8(c, (uint8_t)(((r1 & 15) << 4) | (r2 & 15)));
}

static void e_rx(s370_cg_t *c, uint8_t op, int r1, int x2, int b2, uint16_t d2) {
    b8(c, op);
    b8(c, (uint8_t)(((r1 & 15) << 4) | (x2 & 15)));
    b16(c, (uint16_t)(((b2 & 15) << 12) | (d2 & 0x0FFFu)));
}

static void e_rs(s370_cg_t *c, uint8_t op, int r1, int r3, int b2, uint16_t d2) {
    b8(c, op);
    b8(c, (uint8_t)(((r1 & 15) << 4) | (r3 & 15)));
    b16(c, (uint16_t)(((b2 & 15) << 12) | (d2 & 0x0FFFu)));
}

static void e_b2(s370_cg_t *c, uint8_t sub, int b2, uint16_t d2) {
    b8(c, 0xB2u);
    b8(c, sub);
    b16(c, (uint16_t)(((b2 & 15) << 12) | (d2 & 0x0FFFu)));
}

/* RR helpers */
static void e_balr(s370_cg_t *c, int r1, int r2) { e_rr(c, 0x05u, r1, r2); }
static void e_bcr(s370_cg_t *c, int m1, int r2)  { e_rr(c, 0x07u, m1, r2); }
static void e_bctr(s370_cg_t *c, int r1, int r2) { e_rr(c, 0x06u, r1, r2); }
static void e_svc(s370_cg_t *c, uint8_t n)       { b8(c, 0x0Au); b8(c, n); }
static void e_ltr(s370_cg_t *c, int r1, int r2)  { e_rr(c, 0x12u, r1, r2); }
static void e_lcr(s370_cg_t *c, int r1, int r2)  { e_rr(c, 0x13u, r1, r2); }
static void e_nr(s370_cg_t *c, int r1, int r2)   { e_rr(c, 0x14u, r1, r2); }
static void e_clr(s370_cg_t *c, int r1, int r2)  { e_rr(c, 0x15u, r1, r2); }
static void e_or(s370_cg_t *c, int r1, int r2)   { e_rr(c, 0x16u, r1, r2); }
static void e_xr(s370_cg_t *c, int r1, int r2)   { e_rr(c, 0x17u, r1, r2); }
static void e_lr(s370_cg_t *c, int r1, int r2)   { e_rr(c, 0x18u, r1, r2); }
static void e_cr(s370_cg_t *c, int r1, int r2)   { e_rr(c, 0x19u, r1, r2); }
static void e_ar(s370_cg_t *c, int r1, int r2)   { e_rr(c, 0x1Au, r1, r2); }
static void e_sr(s370_cg_t *c, int r1, int r2)   { e_rr(c, 0x1Bu, r1, r2); }
static void e_mr(s370_cg_t *c, int r1, int r2)   { e_rr(c, 0x1Cu, r1, r2); }
static void e_dr(s370_cg_t *c, int r1, int r2)   { e_rr(c, 0x1Du, r1, r2); }
static void e_alr(s370_cg_t *c, int r1, int r2)  { e_rr(c, 0x1Eu, r1, r2); }
static void e_slr(s370_cg_t *c, int r1, int r2)  { e_rr(c, 0x1Fu, r1, r2); }

/* RX helpers */
static void e_sth(s370_cg_t *c, int r1, int b2, uint16_t d2) { e_rx(c, 0x40u, r1, 0, b2, d2); }
static void e_la(s370_cg_t *c, int r1, int x2, int b2, uint16_t d2) { e_rx(c, 0x41u, r1, x2, b2, d2); }
static void e_stc(s370_cg_t *c, int r1, int b2, uint16_t d2) { e_rx(c, 0x42u, r1, 0, b2, d2); }
static void e_ic(s370_cg_t *c, int r1, int b2, uint16_t d2)  { e_rx(c, 0x43u, r1, 0, b2, d2); }
static void e_bc(s370_cg_t *c, int m1, int b2, uint16_t d2)  { e_rx(c, 0x47u, m1, 0, b2, d2); }
static void e_lh(s370_cg_t *c, int r1, int b2, uint16_t d2)  { e_rx(c, 0x48u, r1, 0, b2, d2); }
static void e_st(s370_cg_t *c, int r1, int b2, uint16_t d2)  { e_rx(c, 0x50u, r1, 0, b2, d2); }
static void e_l(s370_cg_t *c, int r1, int b2, uint16_t d2)   { e_rx(c, 0x58u, r1, 0, b2, d2); }

/* RS helpers */
static void e_srl(s370_cg_t *c, int r1, int b2, uint16_t d2)  { e_rs(c, 0x88u, r1, 0, b2, d2); }
static void e_sll(s370_cg_t *c, int r1, int b2, uint16_t d2)  { e_rs(c, 0x89u, r1, 0, b2, d2); }
static void e_sra(s370_cg_t *c, int r1, int b2, uint16_t d2)  { e_rs(c, 0x8Au, r1, 0, b2, d2); }
static void e_srda(s370_cg_t *c, int r1, int b2, uint16_t d2) { e_rs(c, 0x8Eu, r1, 0, b2, d2); }

/* ---- Base-independent long-reach primitives (immune to 4KB S/370 displacement limit) ---- */
static void e_imm32(s370_cg_t *c, int reg, uint32_t val) {
    if (val == 0u) {
        e_sr(c, reg, reg);
        return;
    }
    if (val <= 4095u) {
        e_la(c, reg, 0, 0, (uint16_t)val);
        return;
    }
    /* +0: BALR 6,0 (R6 = +2); +2: L reg,8(,6); +6: B 12(,6); +10: imm32; +14: next */
    e_balr(c, R6, 0);
    e_l(c, reg, R6, 8u);
    e_bc(c, CC_ALL, R6, 12u);
    b32(c, val);
}

static void e_load_sym(s370_cg_t *c, int reg, const char *sym, int32_t addend) {
    e_balr(c, R6, 0);
    e_l(c, reg, R6, 8u);
    e_bc(c, CC_ALL, R6, 12u);
    add_fix32(c, c->img.len, sym, addend);
    b32(c, 0u);
}

static void e_jmp(s370_cg_t *c, const char *lbl) {
    /* +0: BALR 6,0 (R6=+2); +2: L 6,6(,6); +6: BR 6; +8: target32 */
    e_balr(c, R6, 0);
    e_l(c, R6, R6, 6u);
    e_bcr(c, CC_ALL, R6);
    add_fix32(c, c->img.len, lbl, 0);
    b32(c, 0u);
}

static void e_jcc(s370_cg_t *c, int mask, const char *lbl) {
    if (mask == CC_ALL) { e_jmp(c, lbl); return; }
    /* +0: BALR 6,0 (R6=+2); +2: BC inv,14(,6); +6: L 6,10(,6); +10: BR 6; +12: target32; +16: next */
    e_balr(c, R6, 0);
    e_bc(c, CC_ALL ^ (mask & 15), R6, 14u);
    e_l(c, R6, R6, 10u);
    e_bcr(c, CC_ALL, R6);
    add_fix32(c, c->img.len, lbl, 0);
    b32(c, 0u);
}

static void e_call_sym(s370_cg_t *c, const char *sym) {
    /* +0: BALR 6,0 (R6=+2); +2: L 15,8(,6); +6: B 12(,6); +10: target32; +14: BALR 14,15; +16: next */
    e_balr(c, R6, 0);
    e_l(c, R15, R6, 8u);
    e_bc(c, CC_ALL, R6, 12u);
    add_fix32(c, c->img.len, sym, 0);
    b32(c, 0u);
    e_balr(c, R14, R15);
}

/* Stack push / pop (32-bit big-endian word, descending R13) */
static void e_sub_sp(s370_cg_t *c, uint32_t n) {
    if (n == 0u) return;
    e_imm32(c, R5, n);
    e_sr(c, R13, R5);
}

static void e_add_sp(s370_cg_t *c, uint32_t n) {
    if (n == 0u) return;
    if (n <= 4095u) {
        e_la(c, R13, 0, R13, (uint16_t)n);
    } else {
        e_imm32(c, R5, n);
        e_ar(c, R13, R5);
    }
}

static void e_push(s370_cg_t *c, int reg) {
    e_sub_sp(c, 4u);
    e_st(c, reg, R13, 0u);
}

static void e_pop(s370_cg_t *c, int reg) {
    e_l(c, reg, R13, 0u);
    e_la(c, R13, 0, R13, 4u);
}

/* Compute FP + signed offset into dst_reg (dst_reg != R0, R5 clobbered if off < 0 or > 4095) */
static void e_fp_addr(s370_cg_t *c, int dst_reg, int32_t off) {
    if (off >= 0 && off <= 4095) {
        e_la(c, dst_reg, 0, R11, (uint16_t)off);
    } else if (off < 0) {
        uint32_t mag = (uint32_t)(-(int64_t)off);
        e_imm32(c, R5, mag);
        e_lr(c, dst_reg, R11);
        e_sr(c, dst_reg, R5);
    } else {
        e_imm32(c, R5, (uint32_t)off);
        e_lr(c, dst_reg, R11);
        e_ar(c, dst_reg, R5);
    }
}

/* Load scalar of type ty from [addr_reg] (addr_reg != R0) into dst_reg */
static void e_load_typed(s370_cg_t *c, const sgcc_type_t *ty, int addr_reg, int dst_reg) {
    if (!ty) { e_l(c, dst_reg, addr_reg, 0u); return; }
    if (ty->kind == TY_ARRAY || ty->kind == TY_FUNC) {
        if (dst_reg != addr_reg) e_lr(c, dst_reg, addr_reg);
        return;
    }
    int sz = ty->size;
    if (sz == 1) {
        int areg = addr_reg;
        if (dst_reg == areg) {
            e_lr(c, R4, areg);
            areg = R4;
        }
        e_sr(c, dst_reg, dst_reg);
        e_ic(c, dst_reg, areg, 0u);
        if (!ty->is_unsigned && ty->kind != TY_BOOL) {
            e_sll(c, dst_reg, 0, 24u);
            e_sra(c, dst_reg, 0, 24u);
        }
    } else if (sz == 2) {
        e_lh(c, dst_reg, addr_reg, 0u);
        if (ty->is_unsigned) {
            e_sll(c, dst_reg, 0, 16u);
            e_srl(c, dst_reg, 0, 16u);
        }
    } else {
        e_l(c, dst_reg, addr_reg, 0u);
    }
}

/* Store scalar of type ty from val_reg into [addr_reg] (addr_reg != R0) */
static void e_store_typed(s370_cg_t *c, const sgcc_type_t *ty, int addr_reg, int val_reg) {
    int sz = ty ? ty->size : 4;
    if (sz == 1) {
        e_stc(c, val_reg, addr_reg, 0u);
    } else if (sz == 2) {
        e_sth(c, val_reg, addr_reg, 0u);
    } else {
        e_st(c, val_reg, addr_reg, 0u);
    }
}

/* Copy n bytes from [src_reg] to [dst_reg] (clobbers R5, R7, R8; preserves R1 if not one of them) */
// MVC d1(len,b1),d2(b2)（len は 1〜256）
static void e_mvc(s370_cg_t *c, uint32_t len, int b1, uint16_t d1, int b2, uint16_t d2) {
    b8(c, 0xD2u); b8(c, (uint8_t)(len - 1u));
    b8(c, (uint8_t)((b1 << 4) | (d1 >> 8))); b8(c, (uint8_t)d1);
    b8(c, (uint8_t)((b2 << 4) | (d2 >> 8))); b8(c, (uint8_t)d2);
}

// (b1) <- (b2)、len1 + 1 バイト（len1 は長さ - 1 の入ったレジスタで 0〜255）
static void e_ex_mvc(s370_cg_t *c, int len1, int b1, int b2) {
    /* +0: BALR 6,0 (R6=+2); +2: B 10(,6); +6: MVC 0(1,b1),0(b2); +12: EX len1,4(,6) */
    e_balr(c, R6, 0);
    e_bc(c, CC_ALL, R6, 10u);
    e_mvc(c, 1u, b1, 0u, b2, 0u);
    e_rx(c, 0x44u, len1, 0, R6, 4u);
}

static void e_copy_bytes(s370_cg_t *c, int dst_reg, int src_reg, uint32_t n) {
    if (n == 0u) return;
    if (n == 4u) {
        e_l(c, R5, src_reg, 0u);
        e_st(c, R5, dst_reg, 0u);
        return;
    }
    if (n == 8u) {
        e_l(c, R5, src_reg, 0u);
        e_st(c, R5, dst_reg, 0u);
        e_l(c, R5, src_reg, 4u);
        e_st(c, R5, dst_reg, 4u);
        return;
    }
    if (n <= 2048u) { // ループより短い
        for (uint32_t at = 0u; at < n; at += 256u) {
            e_mvc(c, (n - at) < 256u ? (n - at) : 256u, dst_reg, (uint16_t)at, src_reg, (uint16_t)at);
        }
        return;
    }
    e_lr(c, R7, dst_reg);
    e_lr(c, R8, src_reg);
    e_imm32(c, R5, n / 256u);
    char l_lp[48];
    new_lbl(c, l_lp);
    sym_define_here(c, l_lp);
    e_mvc(c, 256u, R7, 0u, R8, 0u);
    e_la(c, R7, 0, R7, 256u);
    e_la(c, R8, 0, R8, 256u);
    e_la(c, R0, 0, 0, 1u);
    e_sr(c, R5, R0);
    e_jcc(c, CC_NE, l_lp);
    if ((n % 256u) != 0u) e_mvc(c, n % 256u, R7, 0u, R8, 0u);
}

/* ---- Builtin recognition ---- */
static bool is_sys_name(const char *s) {
    return strncmp(s, "__sgcc_f_", 9) == 0;
}

/* <gfx.h>: comrun's bridge operation for each function (ms and checksum come in two halves) */
static const struct {
    const char *name;
    uint8_t op;
    uint8_t op_high;
} k_gfx[] = {
    {"gfx_open", 1u, 0u},      {"gfx_clear", 2u, 0u},   {"gfx_pixel", 3u, 0u},
    {"gfx_line", 4u, 0u},      {"gfx_fill_rect", 5u, 0u}, {"gfx_palette", 6u, 0u},
    {"gfx_present", 7u, 0u},   {"gfx_ms", 8u, 9u},      {"gfx_key", 10u, 0u},
    {"gfx_checksum", 11u, 12u},
};

static bool is_gfx_name(const char *s) {
    for (unsigned i = 0; i < sizeof k_gfx / sizeof k_gfx[0]; i++) {
        if (strcmp(s, k_gfx[i].name) == 0) return true;
    }
    return false;
}

static bool is_builtin_name(const char *name) {
    if (!name) return false;
    if (is_sys_name(name) || is_gfx_name(name)) return true;
    static const char *const k_names[] = {
        "putchar", "getchar", "puts", "putint",
        "strlen", "strcmp", "strcpy", "strncpy",
        "memcpy", "memmove", "memset", "memcmp",
        "exit", "_exit", "abort",
        "setjmp", "longjmp",
        "s370_wto", "s370_stidp", "s370_stck",
        NULL
    };
    for (int i = 0; k_names[i]; i++) {
        if (strcmp(name, k_names[i]) == 0) return true;
    }
    return false;
}

static bool os_mark(s370_cg_t *c, const char *name);

static void mark_builtin(s370_cg_t *c, const char *name) {
    if (!name || user_defines_func(c, name)) return;
    if (c->os360 && os_mark(c, name)) return;
    if (is_sys_name(name)) { c->need_sys = true; return; }
    if (is_gfx_name(name)) { c->need_gfx = true; return; }
    if (strcmp(name, "putchar") == 0) c->need_putchar = true;
    else if (strcmp(name, "getchar") == 0) c->need_getchar = true;
    else if (strcmp(name, "puts") == 0) c->need_puts = true;
    else if (strcmp(name, "putint") == 0) { c->need_putint = true; c->need_putchar = true; }
    else if (strcmp(name, "strlen") == 0) c->need_strlen = true;
    else if (strcmp(name, "strcmp") == 0) c->need_strcmp = true;
    else if (strcmp(name, "strcpy") == 0) c->need_strcpy = true;
    else if (strcmp(name, "strncpy") == 0) c->need_strncpy = true;
    else if (strcmp(name, "memcpy") == 0) c->need_memcpy = true;
    else if (strcmp(name, "memmove") == 0) c->need_memmove = true;
    else if (strcmp(name, "memset") == 0) c->need_memset = true;
    else if (strcmp(name, "memcmp") == 0) c->need_memcmp = true;
    else if (strcmp(name, "exit") == 0) c->need_exit = true;
    else if (strcmp(name, "_exit") == 0) c->need_uexit = true;
    else if (strcmp(name, "abort") == 0) c->need_abort = true;
    else if (strcmp(name, "setjmp") == 0 || strcmp(name, "longjmp") == 0) c->need_setjmp = true;
    else if (strcmp(name, "s370_wto") == 0) c->need_s370_wto = true;
    else if (strcmp(name, "s370_stidp") == 0) c->need_s370_stidp = true;
    else if (strcmp(name, "s370_stck") == 0) c->need_s370_stck = true;
}

static bool is_agg_type(const sgcc_type_t *ty) {
    return ty && (ty->kind == TY_STRUCT || ty->kind == TY_UNION ||
                  ty->kind == TY_LLONG || ty->kind == TY_FLOAT ||
                  ty->kind == TY_DOUBLE || ty->kind == TY_COMPLEX);
}

/* ---- Forward declarations ---- */
static void gen_expr(s370_cg_t *c, const sgcc_node_t *n);
static void gen_stmt(s370_cg_t *c, const sgcc_node_t *n);

/* Evaluate lvalue address into R1 */
static void gen_addr(s370_cg_t *c, const sgcc_node_t *n) {
    if (!n || c->err) return;
    switch (n->kind) {
    case ND_VAR:
        if (!n->var) { cg_err(c, n->line, "null variable"); return; }
        if (n->var->is_local) {
            e_fp_addr(c, R1, n->var->offset);
        } else {
            if (n->var->is_func && !n->var->is_defined && is_builtin_name(n->var->name)) {
                mark_builtin(c, n->var->name);
            }
            e_load_sym(c, R1, n->var->name, 0);
        }
        return;
    case ND_DEREF:
        gen_expr(c, n->lhs);
        return;
    case ND_MEMBER:
        gen_addr(c, n->lhs);
        if (n->member && n->member->offset != 0) {
            if (n->member->offset > 0 && n->member->offset <= 4095) {
                e_la(c, R1, 0, R1, (uint16_t)n->member->offset);
            } else {
                e_imm32(c, R5, (uint32_t)n->member->offset);
                e_ar(c, R1, R5);
            }
        }
        return;
    case ND_COMMA:
        gen_expr(c, n->lhs);
        gen_addr(c, n->rhs);
        return;
    case ND_CALL:
    case ND_COND:
    case ND_STMT_EXPR:
        /* f().x, (c ? a : b).x: an aggregate value is already its address */
        if (is_agg_type(n->ty)) {
            gen_expr(c, n);
            return;
        }
        cg_err(c, n->line, "not an lvalue (kind=%d)", (int)n->kind);
        return;
    default:
        cg_err(c, n->line, "not an lvalue (kind=%d)", (int)n->kind);
        return;
    }
}

static void e_cast_r1(s370_cg_t *c, const sgcc_type_t *dst, const sgcc_type_t *src) {
    (void)src;
    if (!dst || dst->kind == TY_VOID) return;
    if (dst->kind == TY_BOOL) {
        char l_z[48];
        new_lbl(c, l_z);
        e_ltr(c, R1, R1);
        e_jcc(c, CC_EQ, l_z);
        e_la(c, R1, 0, 0, 1u);
        sym_define_here(c, l_z);
        return;
    }
    if (dst->size == 1) {
        e_sll(c, R1, 0, 24u);
        if (dst->is_unsigned) e_srl(c, R1, 0, 24u);
        else                  e_sra(c, R1, 0, 24u);
    } else if (dst->size == 2) {
        e_sll(c, R1, 0, 16u);
        if (dst->is_unsigned) e_srl(c, R1, 0, 16u);
        else                  e_sra(c, R1, 0, 16u);
    }
}

/* Unsigned after the integer promotions: narrower unsigned types become (signed) int */
static bool is_uns_word(const sgcc_type_t *ty) {
    if (!ty) return false;
    if (ty->kind == TY_PTR || ty->kind == TY_ARRAY || ty->kind == TY_FUNC) return true;
    return ty->is_unsigned && ty->size >= 4;
}

static const sgcc_type_t *call_func_type(const sgcc_node_t *n) {
    const sgcc_type_t *t = NULL;
    if (n->var && n->var->ty) t = n->var->ty;
    else if (n->lhs && n->lhs->ty) t = n->lhs->ty;
    if (t && t->kind == TY_PTR) t = t->base;
    return (t && t->kind == TY_FUNC) ? t : NULL;
}

static void gen_call(s370_cg_t *c, const sgcc_node_t *n) {
    bool indirect = (n->func_name == NULL);
    /* Inline __sgcc_va_start(): returns pointer to first variadic arg on stack */
    if (!indirect && strcmp(n->func_name, "__sgcc_va_start") == 0) {
        e_fp_addr(c, R1, (int32_t)c->cur_va_off);
        return;
    }

    /* Collect arguments in array to push right-to-left (uniform 4B slots, matching 68000 ABI) */
    const sgcc_node_t *argv[64];
    int nargs = 0;
    for (const sgcc_node_t *a = n->args; a && nargs < 64; a = a->next) {
        argv[nargs++] = a;
    }

    bool sret = is_agg_type(n->ty);
    int sret_off = 0;
    if (sret) {
        if (n->ret_var) {
            sret_off = n->ret_var->offset;
        } else {
            int rsz = (n->ty->size + 3) & ~3;
            if (rsz < 4) rsz = 4;
            c->local_top += rsz;
            sret_off = -c->local_top;
        }
    }

    /* Evaluate indirect callee pointer first and keep it below pushed args */
    if (indirect) {
        gen_expr(c, n->lhs);
        e_push(c, R1);
    }

    uint32_t pushed = 0u;
    const sgcc_type_t *fty = call_func_type(n);
    for (int i = nargs - 1; i >= 0; i--) {
        gen_expr(c, argv[i]);
        if (fty && fty->has_proto && i < fty->n_params && fty->param_tys && fty->param_tys[i] &&
            !is_agg_type(fty->param_tys[i]) && !is_agg_type(argv[i]->ty)) {
            e_cast_r1(c, fty->param_tys[i], argv[i]->ty);
        }
        e_push(c, R1);
        pushed += 4u;
    }

    if (sret) {
        e_fp_addr(c, R1, sret_off);
        e_push(c, R1);
        pushed += 4u;
    }

    if (indirect) {
        /* Saved callee pointer is at pushed(R13) */
        if (pushed <= 4095u) {
            e_l(c, R15, R13, (uint16_t)pushed);
        } else {
            e_imm32(c, R4, pushed);
            e_ar(c, R4, R13);
            e_l(c, R15, R4, 0u);
        }
        e_balr(c, R14, R15);
        pushed += 4u; /* also pop saved callee pointer */
    } else {
        const char *fn = n->func_name ? n->func_name : "";
        if (!user_defines_func(c, fn) && is_builtin_name(fn)) {
            mark_builtin(c, fn);
        }
        e_call_sym(c, fn);
    }

    if (pushed > 0u) e_add_sp(c, pushed);
    if (sret) {
        e_fp_addr(c, R1, sret_off);
    }
}

static void gen_expr(s370_cg_t *c, const sgcc_node_t *n) {
    if (!n || c->err) return;

    switch (n->kind) {
    case ND_NUM:
        e_imm32(c, R1, (uint32_t)n->ival);
        return;

    case ND_STR:
        if (n->var) e_load_sym(c, R1, n->var->name, 0);
        return;

    case ND_VAR:
        gen_addr(c, n);
        if (!is_agg_type(n->ty) && n->ty->kind != TY_ARRAY && n->ty->kind != TY_FUNC) {
            e_load_typed(c, n->ty, R1, R1);
        }
        return;

    case ND_MEMBER:
        gen_addr(c, n);
        if (!is_agg_type(n->ty) && n->ty->kind != TY_ARRAY) {
            e_load_typed(c, n->ty, R1, R1);
        }
        return;

    case ND_ADDR:
        gen_addr(c, n->lhs);
        return;

    case ND_DEREF:
        gen_expr(c, n->lhs);
        if (!is_agg_type(n->ty) && n->ty->kind != TY_ARRAY && n->ty->kind != TY_FUNC) {
            e_load_typed(c, n->ty, R1, R1);
        }
        return;

    case ND_ASSIGN:
        if (is_agg_type(n->ty)) {
            gen_addr(c, n->lhs);
            e_push(c, R1);
            gen_expr(c, n->rhs); /* yields address of rhs aggregate */
            e_pop(c, R4);
            e_copy_bytes(c, R4, R1, (uint32_t)n->ty->size);
            e_lr(c, R1, R4);
        } else if (n->lhs && n->lhs->kind == ND_VAR && n->lhs->var) {
            /* Evaluate rhs first so calls like 'v = setjmp(env)' leave no temp addr on stack */
            gen_expr(c, n->rhs);
            e_cast_r1(c, n->ty, n->rhs ? n->rhs->ty : NULL);
            if (n->lhs->var->is_local) {
                e_fp_addr(c, R4, n->lhs->var->offset);
            } else {
                e_load_sym(c, R4, n->lhs->var->name, 0);
            }
            e_store_typed(c, n->ty, R4, R1);
        } else {
            gen_addr(c, n->lhs);
            e_push(c, R1);
            gen_expr(c, n->rhs);
            e_cast_r1(c, n->ty, n->rhs ? n->rhs->ty : NULL);
            e_pop(c, R4);
            e_store_typed(c, n->ty, R4, R1);
        }
        return;

    case ND_NEG:
        gen_expr(c, n->lhs);
        e_lcr(c, R1, R1);
        return;

    case ND_BITNOT:
        gen_expr(c, n->lhs);
        e_imm32(c, R2, 0xFFFFFFFFu);
        e_xr(c, R1, R2);
        return;

    case ND_LOGNOT: {
        char l_z[48], l_done[48];
        new_lbl(c, l_z);
        new_lbl(c, l_done);
        gen_expr(c, n->lhs);
        e_ltr(c, R1, R1);
        e_jcc(c, CC_EQ, l_z);
        e_sr(c, R1, R1);
        e_jmp(c, l_done);
        sym_define_here(c, l_z);
        e_la(c, R1, 0, 0, 1u);
        sym_define_here(c, l_done);
        return;
    }

    case ND_CAST:
        gen_expr(c, n->lhs);
        e_cast_r1(c, n->ty, n->lhs ? n->lhs->ty : NULL);
        return;

    case ND_COMMA:
        gen_expr(c, n->lhs);
        gen_expr(c, n->rhs);
        return;

    case ND_COND: {
        char l_else[48], l_end[48];
        new_lbl(c, l_else);
        new_lbl(c, l_end);
        gen_expr(c, n->cond);
        e_ltr(c, R1, R1);
        e_jcc(c, CC_EQ, l_else);
        gen_expr(c, n->then_br);
        e_jmp(c, l_end);
        sym_define_here(c, l_else);
        gen_expr(c, n->else_br);
        sym_define_here(c, l_end);
        return;
    }

    case ND_LOGAND: {
        char l_false[48], l_end[48];
        new_lbl(c, l_false);
        new_lbl(c, l_end);
        gen_expr(c, n->lhs);
        e_ltr(c, R1, R1);
        e_jcc(c, CC_EQ, l_false);
        gen_expr(c, n->rhs);
        e_ltr(c, R1, R1);
        e_jcc(c, CC_EQ, l_false);
        e_la(c, R1, 0, 0, 1u);
        e_jmp(c, l_end);
        sym_define_here(c, l_false);
        e_sr(c, R1, R1);
        sym_define_here(c, l_end);
        return;
    }

    case ND_LOGOR: {
        char l_true[48], l_end[48];
        new_lbl(c, l_true);
        new_lbl(c, l_end);
        gen_expr(c, n->lhs);
        e_ltr(c, R1, R1);
        e_jcc(c, CC_NE, l_true);
        gen_expr(c, n->rhs);
        e_ltr(c, R1, R1);
        e_jcc(c, CC_NE, l_true);
        e_sr(c, R1, R1);
        e_jmp(c, l_end);
        sym_define_here(c, l_true);
        e_la(c, R1, 0, 0, 1u);
        sym_define_here(c, l_end);
        return;
    }

    case ND_CALL:
        gen_call(c, n);
        return;

    case ND_STMT_EXPR:
        for (const sgcc_node_t *s = n->body; s; s = s->next) {
            if (!s->next && s->kind == ND_EXPR_STMT) gen_expr(c, s->lhs);
            else gen_stmt(c, s);
        }
        return;

    case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_MOD:
    case ND_BITAND: case ND_BITOR: case ND_BITXOR: case ND_SHL: case ND_SHR:
    case ND_EQ: case ND_NE: case ND_LT: case ND_LE: {
        gen_expr(c, n->lhs);
        e_push(c, R1);
        gen_expr(c, n->rhs);
        e_lr(c, R2, R1); /* R2 = rhs */
        e_pop(c, R1);    /* R1 = lhs */

        /* A shift takes its sign from the left operand alone; the others from both */
        bool uns = is_uns_word(n->lhs ? n->lhs->ty : NULL) ||
                   (n->kind != ND_SHR && is_uns_word(n->rhs ? n->rhs->ty : NULL));

        switch (n->kind) {
        case ND_ADD:
            e_alr(c, R1, R2);
            return;
        case ND_SUB:
            e_slr(c, R1, R2);
            return;
        case ND_BITAND:
            e_nr(c, R1, R2);
            return;
        case ND_BITOR:
            e_or(c, R1, R2);
            return;
        case ND_BITXOR:
            e_xr(c, R1, R2);
            return;
        case ND_MUL:
            /* S/370 MR R2, R4: multiplies R3 * R4 -> 64-bit signed (R2:R3), low 32 bits in R3 match signed & unsigned! */
            e_lr(c, R3, R1);
            e_lr(c, R4, R2);
            e_mr(c, R2, R4);
            e_lr(c, R1, R3);
            return;
        case ND_DIV:
        case ND_MOD:
            if (uns) {
                c->need_udivmod = true;
                /* __s370_udivmod: R1=dividend, R2=divisor -> R1=quot, R2=rem */
                e_call_sym(c, "__s370_udivmod");
                if (n->kind == ND_MOD) e_lr(c, R1, R2);
            } else {
                /* Signed 32-bit divide: SRDA R2,32; DR R2,R4 -> R2=rem, R3=quot */
                e_lr(c, R4, R2);
                e_lr(c, R2, R1);
                e_srda(c, R2, 0, 32u);
                e_dr(c, R2, R4);
                e_lr(c, R1, (n->kind == ND_DIV) ? R3 : R2);
            }
            return;
        case ND_SHL:
            /* SLL R1, 0(R2) — note: base register R2 must be non-zero (R2 != R0) */
            e_la(c, R5, 0, 0, 31u);
            e_nr(c, R2, R5);
            e_sll(c, R1, R2, 0u);
            return;
        case ND_SHR:
            e_la(c, R5, 0, 0, 31u);
            e_nr(c, R2, R5);
            if (uns) e_srl(c, R1, R2, 0u);
            else     e_sra(c, R1, R2, 0u);
            return;
        case ND_EQ: case ND_NE: case ND_LT: case ND_LE: {
            char l_true[48], l_end[48];
            new_lbl(c, l_true);
            new_lbl(c, l_end);
            if (uns && (n->kind == ND_LT || n->kind == ND_LE)) e_clr(c, R1, R2);
            else                                               e_cr(c, R1, R2);
            int mask = (n->kind == ND_EQ) ? CC_EQ :
                       (n->kind == ND_NE) ? CC_NE :
                       (n->kind == ND_LT) ? CC_LT : CC_LE;
            e_jcc(c, mask, l_true);
            e_sr(c, R1, R1);
            e_jmp(c, l_end);
            sym_define_here(c, l_true);
            e_la(c, R1, 0, 0, 1u);
            sym_define_here(c, l_end);
            return;
        }
        default:
            break;
        }
        return;
    }

    default:
        cg_err(c, n->line, "unsupported expression node kind %d", (int)n->kind);
        return;
    }
}

static void gen_stmt(s370_cg_t *c, const sgcc_node_t *n) {
    if (!n || c->err) return;

    switch (n->kind) {
    case ND_BLOCK:
        for (const sgcc_node_t *s = n->body; s && !c->err; s = s->next) {
            gen_stmt(c, s);
        }
        return;

    case ND_EXPR_STMT:
        if (n->lhs) gen_expr(c, n->lhs);
        return;

    case ND_RETURN:
        if (n->lhs) {
            gen_expr(c, n->lhs);
            const sgcc_type_t *rty = (c->cur_fn && c->cur_fn->ty) ? c->cur_fn->ty->ret_ty : NULL;
            if (rty && !is_agg_type(rty) && !is_agg_type(n->lhs->ty)) {
                e_cast_r1(c, rty, n->lhs->ty);
            }
        }
        e_jmp(c, c->cur_ret_lbl);
        return;

    case ND_IF: {
        char l_else[48], l_end[48];
        new_lbl(c, l_else);
        new_lbl(c, l_end);
        gen_expr(c, n->cond);
        e_ltr(c, R1, R1);
        e_jcc(c, CC_EQ, n->else_br ? l_else : l_end);
        gen_stmt(c, n->then_br);
        if (n->else_br) {
            e_jmp(c, l_end);
            sym_define_here(c, l_else);
            gen_stmt(c, n->else_br);
        }
        sym_define_here(c, l_end);
        return;
    }

    case ND_WHILE: {
        char l_top[48], l_end[48];
        new_lbl(c, l_top);
        new_lbl(c, l_end);
        char prev_brk[48], prev_cnt[48];
        bool had_brk = c->has_break, had_cnt = c->has_cont;
        memcpy(prev_brk, c->break_lbl, sizeof prev_brk);
        memcpy(prev_cnt, c->cont_lbl, sizeof prev_cnt);
        strcpy(c->break_lbl, l_end); c->has_break = true;
        strcpy(c->cont_lbl, l_top);  c->has_cont = true;

        sym_define_here(c, l_top);
        gen_expr(c, n->cond);
        e_ltr(c, R1, R1);
        e_jcc(c, CC_EQ, l_end);
        gen_stmt(c, n->then_br);
        e_jmp(c, l_top);
        sym_define_here(c, l_end);

        memcpy(c->break_lbl, prev_brk, sizeof prev_brk); c->has_break = had_brk;
        memcpy(c->cont_lbl, prev_cnt, sizeof prev_cnt);  c->has_cont = had_cnt;
        return;
    }

    case ND_DO: {
        char l_top[48], l_cnt[48], l_end[48];
        new_lbl(c, l_top);
        new_lbl(c, l_cnt);
        new_lbl(c, l_end);
        char prev_brk[48], prev_cnt[48];
        bool had_brk = c->has_break, had_cnt = c->has_cont;
        memcpy(prev_brk, c->break_lbl, sizeof prev_brk);
        memcpy(prev_cnt, c->cont_lbl, sizeof prev_cnt);
        strcpy(c->break_lbl, l_end); c->has_break = true;
        strcpy(c->cont_lbl, l_cnt);  c->has_cont = true;

        sym_define_here(c, l_top);
        gen_stmt(c, n->then_br);
        sym_define_here(c, l_cnt);
        gen_expr(c, n->cond);
        e_ltr(c, R1, R1);
        e_jcc(c, CC_NE, l_top);
        sym_define_here(c, l_end);

        memcpy(c->break_lbl, prev_brk, sizeof prev_brk); c->has_break = had_brk;
        memcpy(c->cont_lbl, prev_cnt, sizeof prev_cnt);  c->has_cont = had_cnt;
        return;
    }

    case ND_FOR: {
        char l_top[48], l_cnt[48], l_end[48];
        new_lbl(c, l_top);
        new_lbl(c, l_cnt);
        new_lbl(c, l_end);
        char prev_brk[48], prev_cnt[48];
        bool had_brk = c->has_break, had_cnt = c->has_cont;
        memcpy(prev_brk, c->break_lbl, sizeof prev_brk);
        memcpy(prev_cnt, c->cont_lbl, sizeof prev_cnt);
        strcpy(c->break_lbl, l_end); c->has_break = true;
        strcpy(c->cont_lbl, l_cnt);  c->has_cont = true;

        if (n->init) gen_stmt(c, n->init);
        sym_define_here(c, l_top);
        if (n->cond) {
            gen_expr(c, n->cond);
            e_ltr(c, R1, R1);
            e_jcc(c, CC_EQ, l_end);
        }
        gen_stmt(c, n->then_br);
        sym_define_here(c, l_cnt);
        if (n->inc) gen_expr(c, n->inc);
        e_jmp(c, l_top);
        sym_define_here(c, l_end);

        memcpy(c->break_lbl, prev_brk, sizeof prev_brk); c->has_break = had_brk;
        memcpy(c->cont_lbl, prev_cnt, sizeof prev_cnt);  c->has_cont = had_cnt;
        return;
    }

    case ND_SWITCH: {
        char l_end[48];
        new_lbl(c, l_end);
        char prev_brk[48];
        bool had_brk = c->has_break;
        memcpy(prev_brk, c->break_lbl, sizeof prev_brk);
        strcpy(c->break_lbl, l_end); c->has_break = true;

        gen_expr(c, n->cond);
        /* Compare R1 against each case value */
        for (const sgcc_node_t *cs = n->case_next; cs; cs = cs->case_next) {
            char clbl[48];
            snprintf(clbl, sizeof clbl, ".Lsw_%p", (const void *)cs);
            e_imm32(c, R2, (uint32_t)cs->ival);
            e_cr(c, R1, R2);
            e_jcc(c, CC_EQ, clbl);
        }
        if (n->default_case) {
            char dlbl[48];
            snprintf(dlbl, sizeof dlbl, ".Lsw_%p", (const void *)n->default_case);
            e_jmp(c, dlbl);
        } else {
            e_jmp(c, l_end);
        }
        gen_stmt(c, n->then_br);
        sym_define_here(c, l_end);

        memcpy(c->break_lbl, prev_brk, sizeof prev_brk); c->has_break = had_brk;
        return;
    }

    case ND_CASE:
    case ND_DEFAULT: {
        char clbl[48];
        snprintf(clbl, sizeof clbl, ".Lsw_%p", (const void *)n);
        sym_define_here(c, clbl);
        if (n->lhs) gen_stmt(c, n->lhs);
        return;
    }

    case ND_BREAK:
        if (c->has_break) e_jmp(c, c->break_lbl);
        return;

    case ND_CONTINUE:
        if (c->has_cont) e_jmp(c, c->cont_lbl);
        return;

    case ND_LABEL: {
        char glbl[96];
        snprintf(glbl, sizeof glbl, ".Lg_%s_%s", c->cur_fn ? c->cur_fn->name : "",
                 n->label_name ? n->label_name : "");
        sym_define_here(c, glbl);
        if (n->lhs) gen_stmt(c, n->lhs);
        return;
    }

    case ND_GOTO: {
        char glbl[96];
        snprintf(glbl, sizeof glbl, ".Lg_%s_%s", c->cur_fn ? c->cur_fn->name : "",
                 n->label_name ? n->label_name : "");
        e_jmp(c, glbl);
        return;
    }

    default:
        gen_expr(c, n);
        return;
    }
}

/* ---- Builtin Runtime Emitters ---- */
static void e_enter(s370_cg_t *c, uint32_t frame_sz) {
    e_sub_sp(c, 8u);
    e_st(c, R14, R13, 4u);
    e_st(c, R11, R13, 0u);
    e_lr(c, R11, R13);
    if (frame_sz > 0u) e_sub_sp(c, frame_sz);
}

static void e_leave(s370_cg_t *c) {
    e_lr(c, R13, R11);
    e_l(c, R11, R13, 0u);
    e_l(c, R14, R13, 4u);
    e_la(c, R13, 0, R13, 8u);
    e_bcr(c, CC_ALL, R14);
}

/* Unsigned 32-bit divide/mod: R1=dividend, R2=divisor -> R1=quot, R2=rem (clobbers R0,R3,R4,R5,R7) */
static void emit_rt_udivmod(s370_cg_t *c) {
    align_img(c, 2u);
    sym_define_here(c, "__s370_udivmod");
    char l_nz[48], l_lp[48], l_skip[48], l_done[48];
    new_lbl(c, l_nz); new_lbl(c, l_lp); new_lbl(c, l_skip); new_lbl(c, l_done);
    e_ltr(c, R2, R2);
    e_jcc(c, CC_NE, l_nz);
    e_sr(c, R1, R1);
    e_sr(c, R2, R2);
    e_bcr(c, CC_ALL, R14);
    sym_define_here(c, l_nz);
    /* Binary restoring division: R3=dividend(shift out MSB), R4=rem, R5=quot, R7=32 */
    e_lr(c, R3, R1);
    e_sr(c, R4, R4);
    e_sr(c, R5, R5);
    e_la(c, R7, 0, 0, 32u);
    sym_define_here(c, l_lp);
    /* Shift (R4:R3) left by 1 bit */
    e_sll(c, R4, 0, 1u);
    e_ltr(c, R3, R3);
    char l_nobit[48];
    new_lbl(c, l_nobit);
    e_jcc(c, CC_GE, l_nobit);
    e_la(c, R0, 0, 0, 1u);
    e_or(c, R4, R0);
    sym_define_here(c, l_nobit);
    e_sll(c, R3, 0, 1u);
    e_sll(c, R5, 0, 1u);
    /* If R4 >= R2 (unsigned): R4 -= R2; R5 |= 1 */
    e_clr(c, R4, R2);
    e_jcc(c, CC_LT, l_skip);
    e_slr(c, R4, R2);
    e_la(c, R0, 0, 0, 1u);
    e_or(c, R5, R0);
    sym_define_here(c, l_skip);
    e_la(c, R0, 0, 0, 1u);
    e_sr(c, R7, R0);
    e_ltr(c, R7, R7);
    e_jcc(c, CC_GT, l_lp);
    sym_define_here(c, l_done);
    e_lr(c, R1, R5);
    e_lr(c, R2, R4);
    e_bcr(c, CC_ALL, R14);
}

static void emit_rt_putchar(s370_cg_t *c) {
    align_img(c, 2u);
    sym_define_here(c, "putchar");
    e_enter(c, 0u);
    e_la(c, R0, 0, 0, 1u); /* SVC 200 op=1 putchar */
    e_l(c, R1, R11, 8u);
    e_svc(c, 200u);
    e_lr(c, R1, R15);
    e_leave(c);
}

static void emit_rt_getchar(s370_cg_t *c) {
    align_img(c, 2u);
    sym_define_here(c, "getchar");
    e_enter(c, 0u);
    e_la(c, R0, 0, 0, 2u); /* SVC 200 op=2 getchar */
    e_svc(c, 200u);
    e_lr(c, R1, R15);
    e_leave(c);
}

static void emit_rt_puts(s370_cg_t *c) {
    align_img(c, 2u);
    sym_define_here(c, "puts");
    e_enter(c, 0u);
    e_l(c, R4, R11, 8u);
    char l_lp[48], l_dn[48];
    new_lbl(c, l_lp); new_lbl(c, l_dn);
    sym_define_here(c, l_lp);
    e_sr(c, R1, R1);
    e_ic(c, R1, R4, 0u);
    e_ltr(c, R1, R1);
    e_jcc(c, CC_EQ, l_dn);
    e_la(c, R0, 0, 0, 1u);
    e_svc(c, 200u);
    e_la(c, R4, 0, R4, 1u);
    e_jmp(c, l_lp);
    sym_define_here(c, l_dn);
    e_la(c, R0, 0, 0, 1u);
    e_la(c, R1, 0, 0, 10u);
    e_svc(c, 200u);
    e_sr(c, R1, R1);
    e_leave(c);
}

static void emit_rt_putint(s370_cg_t *c) {
    align_img(c, 2u);
    sym_define_here(c, "putint");
    e_enter(c, 16u); /* buf at R11-16 */
    e_l(c, R1, R11, 8u);
    char l_pos[48], l_nz[48], l_dig[48], l_out[48], l_dn[48];
    new_lbl(c, l_pos); new_lbl(c, l_nz); new_lbl(c, l_dig); new_lbl(c, l_out); new_lbl(c, l_dn);
    e_ltr(c, R1, R1);
    e_jcc(c, CC_GE, l_pos);
    e_lr(c, R7, R1);
    e_la(c, R0, 0, 0, 1u);
    e_la(c, R1, 0, 0, (uint16_t)'-');
    e_svc(c, 200u);
    e_lcr(c, R1, R7);
    sym_define_here(c, l_pos);
    e_ltr(c, R1, R1);
    e_jcc(c, CC_NE, l_nz);
    e_la(c, R0, 0, 0, 1u);
    e_la(c, R1, 0, 0, (uint16_t)'0');
    e_svc(c, 200u);
    e_jmp(c, l_dn);
    sym_define_here(c, l_nz);
    e_fp_addr(c, R7, -16); /* p = buf */
    e_sr(c, R8, R8);       /* len = 0 */
    sym_define_here(c, l_dig);
    e_ltr(c, R1, R1);
    e_jcc(c, CC_EQ, l_out);
    e_la(c, R2, 0, 0, 10u);
    e_push(c, R7);
    e_push(c, R8);
    e_call_sym(c, "__s370_udivmod");
    e_pop(c, R8);
    e_pop(c, R7);
    e_la(c, R2, 0, R2, (uint16_t)'0');
    e_stc(c, R2, R7, 0u);
    e_la(c, R7, 0, R7, 1u);
    e_la(c, R8, 0, R8, 1u);
    e_jmp(c, l_dig);
    sym_define_here(c, l_out);
    e_ltr(c, R8, R8);
    e_jcc(c, CC_LE, l_dn);
    e_la(c, R0, 0, 0, 1u);
    e_sr(c, R7, R0);
    e_sr(c, R8, R0);
    e_sr(c, R1, R1);
    e_ic(c, R1, R7, 0u);
    e_la(c, R0, 0, 0, 1u);
    e_svc(c, 200u);
    e_jmp(c, l_out);
    sym_define_here(c, l_dn);
    e_sr(c, R1, R1);
    e_leave(c);
}

static void emit_rt_exit(s370_cg_t *c, const char *name, bool use_arg) {
    align_img(c, 2u);
    sym_define_here(c, name);
    e_enter(c, 0u);
    e_sr(c, R0, R0); /* SVC 200 op=0 exit */
    if (use_arg) e_l(c, R1, R11, 8u);
    else         e_la(c, R1, 0, 0, 1u);
    e_svc(c, 200u);
    e_leave(c);
}

static void emit_rt_strlen(s370_cg_t *c) {
    align_img(c, 2u);
    sym_define_here(c, "strlen");
    e_enter(c, 0u);
    e_l(c, R4, R11, 8u);
    e_sr(c, R1, R1);
    char l_lp[48], l_dn[48];
    new_lbl(c, l_lp); new_lbl(c, l_dn);
    sym_define_here(c, l_lp);
    e_sr(c, R2, R2);
    e_ic(c, R2, R4, 0u);
    e_ltr(c, R2, R2);
    e_jcc(c, CC_EQ, l_dn);
    e_la(c, R4, 0, R4, 1u);
    e_la(c, R1, 0, R1, 1u);
    e_jmp(c, l_lp);
    sym_define_here(c, l_dn);
    e_leave(c);
}

static void emit_rt_strcmp(s370_cg_t *c) {
    align_img(c, 2u);
    sym_define_here(c, "strcmp");
    e_enter(c, 0u);
    e_l(c, R4, R11, 8u);
    e_l(c, R5, R11, 12u);
    char l_lp[48], l_dn[48];
    new_lbl(c, l_lp); new_lbl(c, l_dn);
    sym_define_here(c, l_lp);
    e_sr(c, R1, R1); e_ic(c, R1, R4, 0u);
    e_sr(c, R2, R2); e_ic(c, R2, R5, 0u);
    e_cr(c, R1, R2);
    e_jcc(c, CC_NE, l_dn);
    e_ltr(c, R1, R1);
    e_jcc(c, CC_EQ, l_dn);
    e_la(c, R4, 0, R4, 1u);
    e_la(c, R5, 0, R5, 1u);
    e_jmp(c, l_lp);
    sym_define_here(c, l_dn);
    e_sr(c, R1, R2);
    e_leave(c);
}

static void emit_rt_strcpy(s370_cg_t *c) {
    align_img(c, 2u);
    sym_define_here(c, "strcpy");
    e_enter(c, 0u);
    e_l(c, R4, R11, 8u);
    e_l(c, R5, R11, 12u);
    e_lr(c, R1, R4);
    char l_lp[48], l_dn[48];
    new_lbl(c, l_lp); new_lbl(c, l_dn);
    sym_define_here(c, l_lp);
    e_sr(c, R2, R2);
    e_ic(c, R2, R5, 0u);
    e_stc(c, R2, R4, 0u);
    e_ltr(c, R2, R2);
    e_jcc(c, CC_EQ, l_dn);
    e_la(c, R4, 0, R4, 1u);
    e_la(c, R5, 0, R5, 1u);
    e_jmp(c, l_lp);
    sym_define_here(c, l_dn);
    e_leave(c);
}

static void emit_rt_strncpy(s370_cg_t *c) {
    align_img(c, 2u);
    sym_define_here(c, "strncpy");
    e_enter(c, 0u);
    e_l(c, R4, R11, 8u);
    e_l(c, R5, R11, 12u);
    e_l(c, R7, R11, 16u);
    e_lr(c, R1, R4);
    char l_lp[48], l_pad[48], l_dn[48];
    new_lbl(c, l_lp); new_lbl(c, l_pad); new_lbl(c, l_dn);
    sym_define_here(c, l_lp);
    e_ltr(c, R7, R7);
    e_jcc(c, CC_LE, l_dn);
    e_sr(c, R2, R2);
    e_ic(c, R2, R5, 0u);
    e_stc(c, R2, R4, 0u);
    e_la(c, R4, 0, R4, 1u);
    e_la(c, R5, 0, R5, 1u);
    e_la(c, R0, 0, 0, 1u);
    e_sr(c, R7, R0);
    e_ltr(c, R2, R2);
    e_jcc(c, CC_NE, l_lp);
    sym_define_here(c, l_pad);
    e_ltr(c, R7, R7);
    e_jcc(c, CC_LE, l_dn);
    e_sr(c, R2, R2);
    e_stc(c, R2, R4, 0u);
    e_la(c, R4, 0, R4, 1u);
    e_la(c, R0, 0, 0, 1u);
    e_sr(c, R7, R0);
    e_jmp(c, l_pad);
    sym_define_here(c, l_dn);
    e_leave(c);
}

// (R4) <- (R5)、R7 バイト（R7 <= 0 なら何もしない）。MVC は 1 バイトずつ低い番地から写す
static void emit_rt_mvc_loop(s370_cg_t *c, const char *l_dn) {
    char l_lp[48], l_tl[48];
    new_lbl(c, l_lp); new_lbl(c, l_tl);
    e_ltr(c, R7, R7);
    e_jcc(c, CC_LE, l_dn);
    e_la(c, R0, 0, 0, 256u);
    sym_define_here(c, l_lp);
    e_cr(c, R7, R0);
    e_jcc(c, CC_LE, l_tl);
    e_mvc(c, 256u, R4, 0u, R5, 0u);
    e_la(c, R4, 0, R4, 256u);
    e_la(c, R5, 0, R5, 256u);
    e_sr(c, R7, R0);
    e_jmp(c, l_lp);
    sym_define_here(c, l_tl);
    e_bctr(c, R7, 0);
    e_ex_mvc(c, R7, R4, R5);
}

static void emit_rt_memcpy(s370_cg_t *c) {
    align_img(c, 2u);
    sym_define_here(c, "memcpy");
    e_enter(c, 0u);
    e_l(c, R4, R11, 8u);
    e_l(c, R5, R11, 12u);
    e_l(c, R7, R11, 16u);
    e_lr(c, R1, R4);
    char l_dn[48];
    new_lbl(c, l_dn);
    emit_rt_mvc_loop(c, l_dn);
    sym_define_here(c, l_dn);
    e_leave(c);
}

static void emit_rt_memmove(s370_cg_t *c) {
    align_img(c, 2u);
    sym_define_here(c, "memmove");
    e_enter(c, 0u);
    e_l(c, R4, R11, 8u);
    e_l(c, R5, R11, 12u);
    e_l(c, R7, R11, 16u);
    e_lr(c, R1, R4);
    char l_fw[48], l_k[48], l_lp[48], l_dn[48];
    new_lbl(c, l_fw); new_lbl(c, l_k); new_lbl(c, l_lp); new_lbl(c, l_dn);
    e_lr(c, R3, R4);
    e_slr(c, R3, R5);
    e_ltr(c, R3, R3);
    e_jcc(c, CC_EQ, l_fw); // 同じ番地（幅 0 では進まない）
    e_clr(c, R3, R7);
    e_jcc(c, CC_GE, l_fw); // 先 - 元（符号なし）が長さ以上なら、前から
    // 重なる幅（256 まで）ごとに、後ろのかたまりから写す
    e_la(c, R0, 0, 0, 256u);
    e_cr(c, R3, R0);
    e_jcc(c, CC_GE, l_k);
    e_lr(c, R0, R3);
    sym_define_here(c, l_k);
    e_lr(c, R3, R0);
    e_bctr(c, R3, 0);
    sym_define_here(c, l_lp);
    e_cr(c, R7, R0);
    e_jcc(c, CC_LE, l_fw);
    e_sr(c, R7, R0);
    e_la(c, R8, R7, R4, 0u);
    e_la(c, R2, R7, R5, 0u);
    e_ex_mvc(c, R3, R8, R2);
    e_jmp(c, l_lp);
    sym_define_here(c, l_fw);
    emit_rt_mvc_loop(c, l_dn);
    sym_define_here(c, l_dn);
    e_leave(c);
}

static void emit_rt_memset(s370_cg_t *c) {
    align_img(c, 2u);
    sym_define_here(c, "memset");
    e_enter(c, 0u);
    e_l(c, R4, R11, 8u);
    e_l(c, R2, R11, 12u);
    e_l(c, R7, R11, 16u);
    e_lr(c, R1, R4);
    char l_lp[48], l_dn[48];
    new_lbl(c, l_lp); new_lbl(c, l_dn);
    sym_define_here(c, l_lp);
    e_ltr(c, R7, R7);
    e_jcc(c, CC_LE, l_dn);
    e_stc(c, R2, R4, 0u);
    e_la(c, R4, 0, R4, 1u);
    e_la(c, R0, 0, 0, 1u);
    e_sr(c, R7, R0);
    e_jmp(c, l_lp);
    sym_define_here(c, l_dn);
    e_leave(c);
}

static void emit_rt_memcmp(s370_cg_t *c) {
    align_img(c, 2u);
    sym_define_here(c, "memcmp");
    e_enter(c, 0u);
    e_l(c, R4, R11, 8u);
    e_l(c, R5, R11, 12u);
    e_l(c, R7, R11, 16u);
    e_sr(c, R1, R1);
    char l_lp[48], l_diff[48], l_dn[48];
    new_lbl(c, l_lp); new_lbl(c, l_diff); new_lbl(c, l_dn);
    sym_define_here(c, l_lp);
    e_ltr(c, R7, R7);
    e_jcc(c, CC_LE, l_dn);
    e_sr(c, R1, R1); e_ic(c, R1, R4, 0u);
    e_sr(c, R2, R2); e_ic(c, R2, R5, 0u);
    e_cr(c, R1, R2);
    e_jcc(c, CC_NE, l_diff);
    e_la(c, R4, 0, R4, 1u);
    e_la(c, R5, 0, R5, 1u);
    e_la(c, R0, 0, 0, 1u);
    e_sr(c, R7, R0);
    e_sr(c, R1, R1);
    e_jmp(c, l_lp);
    sym_define_here(c, l_diff);
    e_sr(c, R1, R2);
    sym_define_here(c, l_dn);
    e_leave(c);
}

static void emit_rt_sys(s370_cg_t *c) {
    /* __sgcc_f_open(path, create) -> SVC 200 op=5 (flags: create ? 3 : 0) */
    align_img(c, 2u);
    sym_define_here(c, "__sgcc_f_open");
    e_enter(c, 0u);
    e_l(c, R1, R11, 8u);
    e_l(c, R2, R11, 12u);
    char l_ro[48];
    new_lbl(c, l_ro);
    e_ltr(c, R2, R2);
    e_jcc(c, CC_EQ, l_ro);
    e_la(c, R2, 0, 0, 3u); /* CREAT | TRUNC */
    sym_define_here(c, l_ro);
    e_la(c, R0, 0, 0, 5u);
    e_svc(c, 200u);
    e_lr(c, R1, R15);
    e_leave(c);

    /* __sgcc_f_read(h, buf, n) -> SVC 200 op=4 */
    sym_define_here(c, "__sgcc_f_read");
    e_enter(c, 0u);
    e_l(c, R1, R11, 8u);
    e_l(c, R2, R11, 12u);
    e_l(c, R3, R11, 16u);
    e_la(c, R0, 0, 0, 4u);
    e_svc(c, 200u);
    e_lr(c, R1, R15);
    e_leave(c);

    /* __sgcc_f_write(h, buf, n) -> SVC 200 op=3 */
    sym_define_here(c, "__sgcc_f_write");
    e_enter(c, 0u);
    e_l(c, R1, R11, 8u);
    e_l(c, R2, R11, 12u);
    e_l(c, R3, R11, 16u);
    e_la(c, R0, 0, 0, 3u);
    e_svc(c, 200u);
    e_lr(c, R1, R15);
    e_leave(c);

    /* __sgcc_f_close(h) -> SVC 200 op=6 */
    sym_define_here(c, "__sgcc_f_close");
    e_enter(c, 0u);
    e_l(c, R1, R11, 8u);
    e_la(c, R0, 0, 0, 6u);
    e_svc(c, 200u);
    e_lr(c, R1, R15);
    e_leave(c);

    /* __sgcc_f_remove(path) -> SVC 200 op=8 */
    sym_define_here(c, "__sgcc_f_remove");
    e_enter(c, 0u);
    e_l(c, R1, R11, 8u);
    e_la(c, R0, 0, 0, 8u);
    e_svc(c, 200u);
    e_lr(c, R1, R15);
    e_leave(c);

    /* __sgcc_f_rename(old, new) -> SVC 200 op=9 */
    sym_define_here(c, "__sgcc_f_rename");
    e_enter(c, 0u);
    e_l(c, R1, R11, 8u);
    e_l(c, R2, R11, 12u);
    e_la(c, R0, 0, 0, 9u);
    e_svc(c, 200u);
    e_lr(c, R1, R15);
    e_leave(c);
}

/* gfx_*(...): SVC 200 op=14, R1 = bridge operation, R2 -> the arguments on the stack */
static void emit_rt_gfx(s370_cg_t *c) {
    for (unsigned i = 0; i < sizeof k_gfx / sizeof k_gfx[0]; i++) {
        if (user_defines_func(c, k_gfx[i].name)) continue;
        align_img(c, 2u);
        sym_define_here(c, k_gfx[i].name);
        e_la(c, R2, 0, R13, 0u);
        e_la(c, R1, 0, 0, k_gfx[i].op);
        e_la(c, R0, 0, 0, 14u);
        e_svc(c, 200u);
        e_lr(c, R3, R15);
        if (k_gfx[i].op_high != 0u) {
            e_sll(c, R3, 0, 16u);
            e_srl(c, R3, 0, 16u);
            e_la(c, R1, 0, 0, k_gfx[i].op_high);
            e_svc(c, 200u);
            e_sll(c, R15, 0, 16u);
            e_or(c, R3, R15);
        }
        e_lr(c, R1, R3);
        e_bcr(c, CC_ALL, R14);
    }
}

static void emit_rt_setjmp(s370_cg_t *c) {
    /* jmp_buf: 4 words [R13, R11, R14, 0] */
    align_img(c, 2u);
    sym_define_here(c, "setjmp");
    e_l(c, R4, R13, 0u); /* env = arg0 at 0(R13) before frame */
    e_st(c, R13, R4, 0u);
    e_st(c, R11, R4, 4u);
    e_st(c, R14, R4, 8u);
    e_sr(c, R1, R1);
    e_bcr(c, CC_ALL, R14);

    sym_define_here(c, "longjmp");
    e_l(c, R4, R13, 0u); /* env */
    e_l(c, R1, R13, 4u); /* val */
    char l_nz[48];
    new_lbl(c, l_nz);
    e_ltr(c, R1, R1);
    e_jcc(c, CC_NE, l_nz);
    e_la(c, R1, 0, 0, 1u);
    sym_define_here(c, l_nz);
    e_l(c, R13, R4, 0u);
    e_l(c, R11, R4, 4u);
    e_l(c, R14, R4, 8u);
    e_bcr(c, CC_ALL, R14);
}

static void emit_rt_s370_native(s370_cg_t *c) {
    if (c->need_s370_stidp) {
        /* unsigned int s370_stidp(void *out8): retrieves 8B CPUID via SVC 200 op=15 (returns model 0x3168) */
        align_img(c, 2u);
        sym_define_here(c, "s370_stidp");
        e_enter(c, 0u);
        e_la(c, R0, 0, 0, 15u);
        e_l(c, R1, R11, 8u);
        e_svc(c, 200u);
        e_lr(c, R1, R15);
        e_leave(c);
    }
    if (c->need_s370_stck) {
        /* unsigned int s370_stck(void *out8): stores 8B TOD clock via STCK, returns low 32 bits */
        align_img(c, 2u);
        sym_define_here(c, "s370_stck");
        e_enter(c, 8u);
        e_fp_addr(c, R4, -8);
        e_b2(c, 0x05u, R4, 0u); /* STCK 0(R4) */
        e_l(c, R2, R11, 8u);
        char l_no[48];
        new_lbl(c, l_no);
        e_ltr(c, R2, R2);
        e_jcc(c, CC_EQ, l_no);
        e_l(c, R5, R4, 0u); e_st(c, R5, R2, 0u);
        e_l(c, R5, R4, 4u); e_st(c, R5, R2, 4u);
        sym_define_here(c, l_no);
        e_l(c, R1, R4, 4u);
        e_leave(c);
    }
    if (c->need_s370_wto) {
        /* int s370_wto(const char *s): prints s + '\n' via SVC 200 putchar */
        align_img(c, 2u);
        sym_define_here(c, "s370_wto");
        e_enter(c, 0u);
        e_l(c, R4, R11, 8u);
        char l_lp[48], l_dn[48];
        new_lbl(c, l_lp); new_lbl(c, l_dn);
        sym_define_here(c, l_lp);
        e_sr(c, R1, R1);
        e_ic(c, R1, R4, 0u);
        e_ltr(c, R1, R1);
        e_jcc(c, CC_EQ, l_dn);
        e_la(c, R0, 0, 0, 1u);
        e_svc(c, 200u);
        e_la(c, R4, 0, R4, 1u);
        e_jmp(c, l_lp);
        sym_define_here(c, l_dn);
        e_la(c, R0, 0, 0, 1u);
        e_la(c, R1, 0, 0, 10u);
        e_svc(c, 200u);
        e_sr(c, R1, R1);
        e_leave(c);
    }
}

/* ---- Startup stub at 0x010000 ---- */
static void emit_startup(s370_cg_t *c) {
    sym_define_here(c, "_start");
    e_imm32(c, R13, S370_STACK_TOP);
    e_lr(c, R11, R13);

    /* Zero .bss (__bss_start .. __bss_end) */
    e_load_sym(c, R4, "__bss_start", 0);
    e_load_sym(c, R5, "__bss_end", 0);
    char l_blp[48], l_bdn[48];
    new_lbl(c, l_blp); new_lbl(c, l_bdn);
    sym_define_here(c, l_blp);
    e_clr(c, R4, R5);
    e_jcc(c, CC_GE, l_bdn);
    e_sr(c, R0, R0);
    e_stc(c, R0, R4, 0u);
    e_la(c, R4, 0, R4, 1u);
    e_jmp(c, l_blp);
    sym_define_here(c, l_bdn);

    if (c->unit->args_wrapper) {
        /* Build space-separated arg string from SVC 200 get_argc(11)/get_argv(12) on stack */
        e_sub_sp(c, 128u);
        e_lr(c, R7, R13);  /* R7 = buf start */
        e_lr(c, R8, R13);  /* R8 = write cursor */
        e_la(c, R9, 0, R7, 126u); /* R9 = end limit */
        e_sr(c, R0, R0);
        e_stc(c, R0, R8, 0u);
        e_la(c, R0, 0, 0, 11u);
        e_svc(c, 200u);
        e_lr(c, R10, R15); /* R10 = gargc */
        e_la(c, R4, 0, 0, 1u); /* i = 1 */
        char l_alp[48], l_adn[48], l_nosp[48];
        new_lbl(c, l_alp); new_lbl(c, l_adn); new_lbl(c, l_nosp);
        sym_define_here(c, l_alp);
        e_cr(c, R4, R10);
        e_jcc(c, CC_GE, l_adn);
        e_cr(c, R8, R9);
        e_jcc(c, CC_GE, l_adn);
        e_la(c, R0, 0, 0, 1u);
        e_cr(c, R4, R0);
        e_jcc(c, CC_EQ, l_nosp);
        e_la(c, R0, 0, 0, (uint16_t)' ');
        e_stc(c, R0, R8, 0u);
        e_la(c, R8, 0, R8, 1u);
        sym_define_here(c, l_nosp);
        /* cap = R9 - R8 + 1 */
        e_lr(c, R3, R9);
        e_sr(c, R3, R8);
        e_la(c, R3, 0, R3, 1u);
        e_lr(c, R1, R4);
        e_lr(c, R2, R8);
        e_la(c, R0, 0, 0, 12u);
        e_svc(c, 200u);
        e_ltr(c, R15, R15);
        e_jcc(c, CC_LE, l_adn);
        e_ar(c, R8, R15);
        e_la(c, R4, 0, R4, 1u);
        e_jmp(c, l_alp);
        sym_define_here(c, l_adn);
        e_sr(c, R0, R0);
        e_stc(c, R0, R8, 0u);
        e_push(c, R7);
        e_call_sym(c, "__sgcc_start_main");
        e_add_sp(c, 132u);
    } else {
        e_call_sym(c, "main");
    }

    /* Exit with R1 */
    e_sr(c, R0, R0);
    e_svc(c, 200u);
}

/* ---- OS/360 ---- */
#include "target_s370_os.inc"

/* ---- Function codegen ---- */
static void layout_locals(s370_cg_t *c, sgcc_obj_t *fn, sgcc_obj_t *plist[64], int *out_np) {
    int np = 0;
    for (sgcc_obj_t *p = fn->params; p && np < 64; p = p->next) {
        plist[np++] = p;
    }
    *out_np = np;

    int loff = 0;
    for (sgcc_obj_t *v = fn->locals; v; v = v->next) {
        int vsz = (v->ty && v->ty->size > 0) ? ((v->ty->size + 3) & ~3) : 4;
        loff += vsz;
        v->offset = -loff;
    }
    /* Ensure every parameter has a local slot (in case any param wasn't in fn->locals) */
    for (int i = 0; i < np; i++) {
        bool in_loc = false;
        for (sgcc_obj_t *v = fn->locals; v; v = v->next) {
            if (v == plist[i]) { in_loc = true; break; }
        }
        if (!in_loc) {
            int vsz = (plist[i]->ty && plist[i]->ty->size > 0) ? ((plist[i]->ty->size + 3) & ~3) : 4;
            loff += vsz;
            plist[i]->offset = -loff;
        }
    }
    c->local_top = loff;
}

static void emit_function(s370_cg_t *c, sgcc_obj_t *fn) {
    align_img(c, 2u);
    sym_define_here(c, fn->name);
    c->cur_fn = fn;
    c->has_break = false;
    c->has_cont = false;
    new_lbl(c, c->cur_ret_lbl);

    sgcc_obj_t *plist[64];
    int np = 0;
    layout_locals(c, fn, plist, &np);

    /* sgcc_soft_prepare already prepends any hidden sret parameter into fn->params */
    uint32_t arg_base = 8u;
    c->cur_va_off = arg_base + (uint32_t)np * 4u;

    /* Prologue with patchable frame allocation */
    e_sub_sp(c, 8u);
    e_st(c, R14, R13, 4u);
    e_st(c, R11, R13, 0u);
    e_lr(c, R11, R13);

    /* Reserve 14B for e_imm32(R5, frame_sz) + 2B SR R13, R5 (always 16B so we can patch exact size after body) */
    e_balr(c, R6, 0);
    e_l(c, R5, R6, 8u);
    e_bc(c, CC_ALL, R6, 12u);
    uint32_t frame_imm_off = c->img.len;
    b32(c, 0u);
    e_sr(c, R13, R5);

    /* Copy incoming stack arguments (fn->params is reversed: plist[np-1] is arg 0!) into local slots */
    for (int i = 0; i < np; i++) {
        const sgcc_obj_t *po = plist[np - 1 - i];
        uint32_t slot = arg_base + (uint32_t)i * 4u;
        e_fp_addr(c, R4, po->offset);
        if (is_agg_type(po->ty)) {
            /* Caller pushed pointer to aggregate in 4B slot */
            e_l(c, R2, R11, (uint16_t)slot);
            e_copy_bytes(c, R4, R2, (uint32_t)po->ty->size);
        } else {
            e_l(c, R1, R11, (uint16_t)slot);
            e_store_typed(c, po->ty, R4, R1);
        }
    }

    gen_stmt(c, fn->body);

    sym_define_here(c, c->cur_ret_lbl);
    e_leave(c);

    uint32_t fsz = (uint32_t)((c->local_top + 7) & ~7);
    patch32(c, frame_imm_off, fsz);
}

/* The heap and file parts are linked in only when the program itself uses them. What the
   built-in headers still refer to answers "none" (0) or "failed" (-1), as on the other targets. */
static bool optional_result(const char *name, bool *failed) {
    static const char *const k_zero[] = {"malloc", "calloc", "realloc", "free", "__sgx_ms",
                                         "__sgcc_get_fpscr", "__sgcc_set_fpscr"};
    static const char *const k_fail[] = {"__sgx_read_file", "__sgx_write_file", "remove", "rename"};
    for (unsigned i = 0; i < sizeof k_zero / sizeof k_zero[0]; i++) {
        if (strcmp(name, k_zero[i]) == 0) { *failed = false; return true; }
    }
    for (unsigned i = 0; i < sizeof k_fail / sizeof k_fail[0]; i++) {
        if (strcmp(name, k_fail[i]) == 0) { *failed = true; return true; }
    }
    return false;
}

static void emit_absent(s370_cg_t *c, const char *name) {
    bool failed = false;
    if (!name || !optional_result(name, &failed)) return;
    int idx = sym_find_or_add(c, name);
    if (c->syms[idx].defined) return;
    align_img(c, 2u);
    sym_define_here(c, name);
    e_sr(c, R1, R1);
    if (failed) e_bctr(c, R1, 0);
    e_bcr(c, CC_ALL, R14);
}

static void emit_rt_absent(s370_cg_t *c) {
    int n = c->n_fixes;
    for (int i = 0; i < n && !c->err; i++) emit_absent(c, c->syms[c->fixes[i].sym].name);
    for (const sgcc_obj_t *g = c->unit->globals; g && !c->err; g = g->next) {
        if (g->is_func) continue;
        for (const sgcc_greloc_t *r = g->init_relocs; r; r = r->next) emit_absent(c, r->sym_name);
    }
}

static bool compile_unit(s370_cg_t *c, const sgcc_unit_t *unit, sgcc_diag_t *diag) {
    c->unit = unit;
    c->diag = diag;
    c->os360 = unit->target == &g_sgcc_target_s370_os360;

    if (!user_defines_func(c, "main")) {
        cg_err(c, 0, "undefined reference to 'main'");
        return false;
    }

    /* 1. Startup stub at 0x010000 */
    if (c->os360) os_start(c);
    else emit_startup(c);

    /* 2. Emit all defined functions */
    for (sgcc_obj_t *g = unit->globals; g && !c->err; g = g->next) {
        if (g->is_func && g->is_defined) {
            emit_function(c, g);
        }
    }
    if (c->err) return false;

    /* Scan fixups and relocations for any referenced builtin symbols */
    for (int i = 0; i < c->n_fixes; i++) {
        const char *name = c->syms[c->fixes[i].sym].name;
        if (is_builtin_name(name)) mark_builtin(c, name);
    }
    for (sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (!g->is_func) {
            for (const sgcc_greloc_t *r = g->init_relocs; r; r = r->next) {
                if (is_builtin_name(r->sym_name)) mark_builtin(c, r->sym_name);
            }
        }
    }
    if (c->need_putint) c->need_udivmod = true;
    emit_rt_absent(c);

    /* 3. Emit needed builtin runtime helpers */
    if (c->need_udivmod) emit_rt_udivmod(c);
    if (c->need_putchar) emit_rt_putchar(c);
    if (c->need_getchar) emit_rt_getchar(c);
    if (c->need_puts)    emit_rt_puts(c);
    if (c->need_putint)  emit_rt_putint(c);
    if (c->need_strlen)  emit_rt_strlen(c);
    if (c->need_strcmp)  emit_rt_strcmp(c);
    if (c->need_strcpy)  emit_rt_strcpy(c);
    if (c->need_strncpy) emit_rt_strncpy(c);
    if (c->need_memcpy)  emit_rt_memcpy(c);
    if (c->need_memmove) emit_rt_memmove(c);
    if (c->need_memset)  emit_rt_memset(c);
    if (c->need_memcmp)  emit_rt_memcmp(c);
    if (c->need_exit)    emit_rt_exit(c, "exit", true);
    if (c->need_uexit)   emit_rt_exit(c, "_exit", true);
    if (c->need_abort)   emit_rt_exit(c, "abort", false);
    if (c->need_sys)     emit_rt_sys(c);
    if (c->need_gfx)     emit_rt_gfx(c);
    if (c->need_setjmp)  emit_rt_setjmp(c);
    emit_rt_s370_native(c);
    if (c->os360) emit_rt_os(c);

    /* 4. Emit initialized global data & string literals */
    align_img(c, 4u);
    for (sgcc_obj_t *g = unit->globals; g && !c->err; g = g->next) {
        if (g->is_func || g->is_extern) continue;
        if (!g->init_data && !g->has_init) continue;
        uint32_t al = (g->ty && g->ty->align > 1) ? (uint32_t)g->ty->align : 1u;
        if (al > 8u) al = 8u;
        align_img(c, al);
        uint32_t base_off = c->img.len;
        sym_define_here(c, g->name);
        int sz = g->ty ? g->ty->size : g->init_len;
        if (sz < g->init_len) sz = g->init_len;
        if (sz < 1) sz = 1;
        if (g->init_data && g->init_len > 0) {
            for (int i = 0; i < sz; i++) b8(c, i < g->init_len ? (uint8_t)g->init_data[i] : 0u);
        } else {
            uint32_t v = (uint32_t)g->init_ival;
            if (sz == 1) b8(c, (uint8_t)v);
            else if (sz == 2) b16(c, (uint16_t)v);
            else if (sz == 4) b32(c, v);
            else {
                for (int k = 0; k < sz; k++) b8(c, 0u);
            }
        }
        for (const sgcc_greloc_t *r = g->init_relocs; r; r = r->next) {
            add_fix32(c, base_off + (uint32_t)r->offset, r->sym_name, (int32_t)r->addend);
        }
    }

    /* 5. Layout .bss globals after image */
    align_img(c, 8u);
    uint32_t bss = cur_addr(c);
    c->bss_start = bss;
    sym_define_addr(c, "__bss_start", bss);
    for (sgcc_obj_t *g = unit->globals; g && !c->err; g = g->next) {
        if (g->is_func || g->is_extern) continue;
        if (g->init_data || g->has_init) continue;
        uint32_t al = (g->ty && g->ty->align > 1) ? (uint32_t)g->ty->align : 1u;
        if (al > 8u) al = 8u;
        bss = (bss + al - 1u) & ~(al - 1u);
        sym_define_addr(c, g->name, bss);
        uint32_t sz = (g->ty && g->ty->size > 0) ? (uint32_t)g->ty->size : 4u;
        bss += sz;
    }
    /* <errno.h> and <signal.h> only declare these; they take space when something refers to them */
    static const struct { const char *name; uint32_t size; } k_rt[] = {{"errno", 4u}, {"_sgcc_sig_tbl", 64u}};
    for (unsigned k = 0; k < sizeof k_rt / sizeof k_rt[0]; k++) {
        for (int i = 0; i < c->n_syms; i++) {
            if (c->syms[i].defined || strcmp(c->syms[i].name, k_rt[k].name) != 0) continue;
            bss = (bss + 3u) & ~3u;
            sym_define_addr(c, k_rt[k].name, bss);
            bss += k_rt[k].size;
        }
    }
    bss = (bss + 7u) & ~7u;
    c->bss_end = bss;
    sym_define_addr(c, "__bss_end", bss);

    if (bss >= (c->os360 ? 0x1000000u : S370_STACK_TOP - 0x4000u)) {
        cg_err(c, 0, "image + bss (0x%X) exceeds %u MiB guest RAM", (unsigned)bss, c->os360 ? 16u : 1u);
        return false;
    }

    /* 6. Resolve all 32-bit big-endian fixups */
    for (int i = 0; i < c->n_fixes; i++) {
        const s370_sym_t *t = &c->syms[c->fixes[i].sym];
        if (!t->defined) {
            cg_err(c, 0, "undefined symbol '%s'", t->name);
            return false;
        }
        patch32(c, c->fixes[i].off,
                (uint32_t)((int64_t)t->addr + (int64_t)c->fixes[i].addend));
    }

    return !c->err;
}

static void free_cg(s370_cg_t *c) {
    free(c->img.data);
    for (int i = 0; i < c->n_syms; i++) free(c->syms[i].name);
    free(c->syms);
    free(c->fixes);
}

/* The first pass only counts (cap = 0), the second stores into a buffer of exactly that
   size: growing it would need the old and the new block at once, which a large program
   does not find in the PSRAM left beside the syntax tree */
static bool compile_image(s370_cg_t *c, const sgcc_unit_t *unit, sgcc_diag_t *diag) {
    const bool counted = compile_unit(c, unit, diag);
    const uint32_t size = c->img.len;
    free_cg(c);
    memset(c, 0, sizeof *c);
    if (!counted) return false;
    c->img.data = (uint8_t *)malloc(size);
    c->img.cap = size;
    if (!compile_unit(c, unit, diag)) return false;
    if (c->img.len != size) {
        cg_err(c, 0, "internal: the two passes differ (%u and %u bytes)", (unsigned)size,
               (unsigned)c->img.len);
        return false;
    }
    return true;
}

static bool write_image(const char *path, const uint8_t *data, uint32_t len) {
#if defined(SGCC_BUILD_SGX) && !defined(SGCC_HOST_TEST)
    return sgx->write_file(path, data, len) == 0; /* fwrite would keep a second copy */
#else
    FILE *fp = fopen(path, "wb");
    if (!fp) return false;
    const bool ok = fwrite(data, 1, len, fp) == len;
    return fclose(fp) == 0 && ok;
#endif
}

/* ---- IBM Object Deck (-o name.obj) ----
   80-byte cards without line ends: column 1 is X'02', 2-4 the type, 73-80 a sequence number, unused
   columns are EBCDIC blanks. One control section (ESDID 1) from address 0; the loader adds the load
   address to every 4-byte word listed in the RLD cards. */
#define DECK_TXT 56u /* text bytes on a TXT card */
#define DECK_RLD 7u  /* 8-byte items on an RLD card */

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put24(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 16); put16(p + 1, v); }

/* appends a blank card of this type; index 0 of the result is column 1 */
static uint8_t *deck_card(uint8_t *deck, uint32_t *n, uint8_t t0, uint8_t t1, uint8_t t2) {
    uint8_t *const p = deck + (size_t)*n * 80u;
    memset(p, 0x40, 80);
    p[0] = 0x02;
    p[1] = t0;
    p[2] = t1;
    p[3] = t2;
    uint32_t seq = ++*n;
    for (int i = 79; i >= 72; i--, seq /= 10u) p[i] = (uint8_t)(0xF0u + seq % 10u);
    return p;
}

static uint8_t *build_deck(s370_cg_t *c, uint32_t *out_len) {
    const uint32_t len = c->img.len;
    const uint32_t cards = 2u + (len + DECK_TXT - 1u) / DECK_TXT + ((uint32_t)c->n_fixes + DECK_RLD - 1u) / DECK_RLD;
    /* addresses inside the control section instead of addresses at 0x010000 */
    for (int i = 0; i < c->n_fixes; i++) {
        uint8_t *const w = c->img.data + c->fixes[i].off;
        const uint32_t v = ((uint32_t)w[0] << 24) | ((uint32_t)w[1] << 16) | ((uint32_t)w[2] << 8) | w[3];
        patch32(c, c->fixes[i].off, v - S370_LOAD_BASE);
    }
    uint8_t *const deck = (uint8_t *)malloc((size_t)cards * 80u);
    uint32_t n = 0;
    uint8_t *p = deck_card(deck, &n, 0xC5, 0xE2, 0xC4); /* ESD */
    put16(p + 10, 16u);
    put16(p + 14, 1u);
    p[16] = 0xD4; p[17] = 0xC1; p[18] = 0xC9; p[19] = 0xD5; /* MAIN */
    p[24] = 0x00; /* SD */
    put24(p + 25, 0u);
    put24(p + 29, c->bss_end - S370_LOAD_BASE); /* with .bss: the loader puts its heap after this */
    for (uint32_t at = 0; at < len; at += DECK_TXT) {
        const uint32_t k = len - at < DECK_TXT ? len - at : DECK_TXT;
        p = deck_card(deck, &n, 0xE3, 0xE7, 0xE3); /* TXT */
        put24(p + 5, at);
        put16(p + 10, k);
        put16(p + 14, 1u);
        memcpy(p + 16, c->img.data + at, k);
    }
    for (int i = 0; i < c->n_fixes;) {
        const uint32_t left = (uint32_t)(c->n_fixes - i), k = left < DECK_RLD ? left : DECK_RLD;
        p = deck_card(deck, &n, 0xD9, 0xD3, 0xC4); /* RLD */
        put16(p + 10, k * 8u);
        for (uint32_t j = 0; j < k; j++, i++) {
            uint8_t *const q = p + 16 + j * 8u;
            put16(q, 1u);
            put16(q + 2, 1u);
            q[4] = 0x0C; /* A-type, 4 bytes, positive */
            put24(q + 5, c->fixes[i].off);
        }
    }
    p = deck_card(deck, &n, 0xC5, 0xD5, 0xC4); /* END */
    put24(p + 5, 0u); /* _start */
    put16(p + 14, 1u);
    *out_len = n * 80u;
    return deck;
}

static bool is_obj_name(const char *path) {
    const size_t n = strlen(path);
    return n > 4u && eq_ci(path + n - 4u, ".obj");
}

bool ts370_emit_file(const sgcc_unit_t *unit, const sgcc_opts_t *opts,
                            const char *out_path, sgcc_diag_t *diag) {
    (void)opts;
    s370_cg_t *cg = (s370_cg_t *)calloc(1, sizeof(s370_cg_t));
    bool ok = compile_image(cg, unit, diag);
    if (ok && (cg->os360 || is_obj_name(out_path))) {
        uint32_t n = 0;
        uint8_t *const deck = build_deck(cg, &n);
        free(cg->img.data);
        cg->img.data = deck;
        cg->img.len = n;
    }
    if (ok && !write_image(out_path, cg->img.data, cg->img.len)) {
        sgcc_error(diag, NULL, 0, "s370: cannot write '%s'", out_path);
        ok = false;
    }
    free_cg(cg);
    free(cg);
    return ok;
}

bool ts370_emit_asm(const sgcc_unit_t *unit, const sgcc_opts_t *opts,
                           FILE *out, sgcc_diag_t *diag) {
    (void)opts;
    s370_cg_t *cg = (s370_cg_t *)calloc(1, sizeof(s370_cg_t));
    bool ok = compile_image(cg, unit, diag);
    if (ok && out) {
        fprintf(out, "* sgcc IBM System/370 Model 168 assembly (%u bytes, load=0x%06X)\n",
                (unsigned)cg->img.len, (unsigned)S370_LOAD_BASE);
        fprintf(out, "MAIN     CSECT\n");
        for (uint32_t i = 0; i < cg->img.len;) {
            fdis_insn_t ins;
            fdis_decode(FDIS_S370, cg->img.data + i, cg->img.len - i, S370_LOAD_BASE + i, &ins);
            uint32_t n = ins.len ? ins.len : 2u;
            fprintf(out, "         DC    X'");
            for (uint32_t k = 0; k < n && i + k < cg->img.len; k++) {
                fprintf(out, "%02X", (unsigned)cg->img.data[i + k]);
            }
            fprintf(out, "'");
            for (uint32_t k = n; k < 6u; k++) fprintf(out, "  ");
            fprintf(out, "  * %06X: %s\n", (unsigned)(S370_LOAD_BASE + i), ins.text);
            i += n;
        }
        fprintf(out, "         END   MAIN\n");
    }
    free_cg(cg);
    free(cg);
    return ok;
}
