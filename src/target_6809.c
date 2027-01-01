// target_6809.c — Motorola MC6809 のバックエンド (MIT License)
// 出力は $0000 から走るフラットバイナリ（6809）と OS-9/6809 のプログラムモジュール（6809-os9）
//
// 値の持ち方（int とポインタは 16 ビット、long は 32 ビット、ビッグエンディアン）:
//   - 8 ビットは B、16 ビットは D、32 ビットは X:D（X が上位）
//   - 構造体・配列・long long・浮動小数点は、置き場の番地で扱う（計算は sgcc_soft が関数にする）
//   - 壊してよいのは D・X・CC。U・Y・DP・S は呼ばれた側が守る。OS-9 の Y はデータ領域の先頭
//   - 引数は右から積み、呼んだ側が片づける。1 つの大きさは型のとおり（char は 1 バイト）
// 局所変数は S からの位置で指す（積んだ深さは命令ごとに覚え、符号化のときに足す）。よく使う
// ポインタや回数は U（フラットでは Y も）に置く。大きさの変わる確保をする関数だけ U をフレームにする。
#include "sgcc.h"
#include "sgcc_link.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

// ---- 命令表 ----
// 名前、接頭辞、引数なし、即値、直接、添字、拡張（-1 は無い）、即値の大きさ、読む / 書くレジスタ
enum { RA = 1, RB = 2, RX = 4, RY = 8, RU = 16, RS = 32, FN = 64, FC = 128, RDP = 256, RMEM = 512,
       RD = RA | RB, RF = FN | FC }; // FN は N・Z・V
#define M09_ALU(nm, lo, w, r, rw)                                                             \
    M(nm, 0, -1, 0x80 | (lo), 0x90 | (lo), 0xA0 | (lo), 0xB0 | (lo), w, r, rw)
#define M09_ALUB(nm, lo, w, r, rw)                                                            \
    M(nm, 0, -1, 0xC0 | (lo), 0xD0 | (lo), 0xE0 | (lo), 0xF0 | (lo), w, r, rw)
#define M09_RMW(nm, lo, r, w)                                                                 \
    M(nm, 0, -1, -1, lo, 0x60 | (lo), 0x70 | (lo), 0, r, w)                                   \
    M(nm##A, 0, 0x40 | (lo), -1, -1, -1, -1, 0, RA | ((r) & RF), RA | (w))                     \
    M(nm##B, 0, 0x50 | (lo), -1, -1, -1, -1, 0, RB | ((r) & RF), RB | (w))
#define M09_INH(nm, pre, op, r, w) M(nm, pre, op, -1, -1, -1, -1, 0, r, w)
#define M09_OPS                                                                               \
    M09_ALU(SUBA, 0x0, 1, RA, RA | RF) M09_ALU(CMPA, 0x1, 1, RA, RF)                           \
    M09_ALU(SBCA, 0x2, 1, RA | FC, RA | RF) M09_ALU(SUBD, 0x3, 2, RD, RD | RF)                 \
    M09_ALU(ANDA, 0x4, 1, RA, RA | FN) M09_ALU(BITA, 0x5, 1, RA, FN)                           \
    M09_ALU(LDA, 0x6, 1, 0, RA | FN) M09_ALU(EORA, 0x8, 1, RA, RA | FN)                        \
    M09_ALU(ADCA, 0x9, 1, RA | FC, RA | RF) M09_ALU(ORA, 0xA, 1, RA, RA | FN)                  \
    M09_ALU(ADDA, 0xB, 1, RA, RA | RF) M09_ALU(CMPX, 0xC, 2, RX, RF)                           \
    M09_ALU(LDX, 0xE, 2, 0, RX | FN)                                                           \
    M09_ALUB(SUBB, 0x0, 1, RB, RB | RF) M09_ALUB(CMPB, 0x1, 1, RB, RF)                         \
    M09_ALUB(SBCB, 0x2, 1, RB | FC, RB | RF) M09_ALUB(ADDD, 0x3, 2, RD, RD | RF)               \
    M09_ALUB(ANDB, 0x4, 1, RB, RB | FN) M09_ALUB(BITB, 0x5, 1, RB, FN)                         \
    M09_ALUB(LDB, 0x6, 1, 0, RB | FN) M09_ALUB(EORB, 0x8, 1, RB, RB | FN)                      \
    M09_ALUB(ADCB, 0x9, 1, RB | FC, RB | RF) M09_ALUB(ORB, 0xA, 1, RB, RB | FN)                \
    M09_ALUB(ADDB, 0xB, 1, RB, RB | RF) M09_ALUB(LDD, 0xC, 2, 0, RD | FN)                      \
    M09_ALUB(LDU, 0xE, 2, 0, RU | FN)                                                          \
    M(STA, 0, -1, -1, 0x97, 0xA7, 0xB7, 0, RA, FN | RMEM)                                      \
    M(STB, 0, -1, -1, 0xD7, 0xE7, 0xF7, 0, RB, FN | RMEM)                                      \
    M(STD, 0, -1, -1, 0xDD, 0xED, 0xFD, 0, RD, FN | RMEM)                                      \
    M(STX, 0, -1, -1, 0x9F, 0xAF, 0xBF, 0, RX, FN | RMEM)                                      \
    M(STU, 0, -1, -1, 0xDF, 0xEF, 0xFF, 0, RU, FN | RMEM)                                      \
    M(CMPD, 0x10, -1, 0x83, 0x93, 0xA3, 0xB3, 2, RD, RF)                                       \
    M(CMPY, 0x10, -1, 0x8C, 0x9C, 0xAC, 0xBC, 2, RY, RF)                                       \
    M(CMPU, 0x11, -1, 0x83, 0x93, 0xA3, 0xB3, 2, RU, RF)                                       \
    M(CMPS, 0x11, -1, 0x8C, 0x9C, 0xAC, 0xBC, 2, RS, RF)                                       \
    M(LDY, 0x10, -1, 0x8E, 0x9E, 0xAE, 0xBE, 2, 0, RY | FN)                                    \
    M(STY, 0x10, -1, -1, 0x9F, 0xAF, 0xBF, 0, RY, FN | RMEM)                                   \
    M(LDS, 0x10, -1, 0xCE, 0xDE, 0xEE, 0xFE, 2, 0, RS | FN)                                    \
    M(STS, 0x10, -1, -1, 0xDF, 0xEF, 0xFF, 0, RS, FN | RMEM)                                   \
    M(LEAX, 0, -1, -1, -1, 0x30, -1, 0, 0, RX | FN)                                            \
    M(LEAY, 0, -1, -1, -1, 0x31, -1, 0, 0, RY | FN)                                            \
    M(LEAS, 0, -1, -1, -1, 0x32, -1, 0, 0, RS)                                                 \
    M(LEAU, 0, -1, -1, -1, 0x33, -1, 0, 0, RU)                                                 \
    M09_RMW(NEG, 0x0, RMEM, RF | RMEM) M09_RMW(COM, 0x3, RMEM, RF | RMEM)                      \
    M09_RMW(LSR, 0x4, RMEM, RF | RMEM) M09_RMW(ROR, 0x6, RMEM | FC, RF | RMEM)                 \
    M09_RMW(ASR, 0x7, RMEM, RF | RMEM) M09_RMW(ASL, 0x8, RMEM, RF | RMEM)                      \
    M09_RMW(ROL, 0x9, RMEM | FC, RF | RMEM) M09_RMW(DEC, 0xA, RMEM, FN | RMEM)                 \
    M09_RMW(INC, 0xC, RMEM, FN | RMEM) M09_RMW(TST, 0xD, RMEM, FN)                             \
    M09_RMW(CLR, 0xF, 0, RF | RMEM)                                                            \
    M(JMP, 0, -1, -1, 0x0E, 0x6E, 0x7E, 0, 0, 0) M(JSR, 0, -1, -1, 0x9D, 0xAD, 0xBD, 0, 0, 0)  \
    M09_INH(NOP, 0, 0x12, 0, 0) M09_INH(SYNC, 0, 0x13, 0, 0)                                   \
    M09_INH(DAA, 0, 0x19, RA | RF, RA | RF) M09_INH(SEX, 0, 0x1D, RB, RA | FN)                 \
    M09_INH(ABX, 0, 0x3A, RX | RB, RX) M09_INH(RTS, 0, 0x39, 0, 0)                             \
    M09_INH(RTI, 0, 0x3B, 0, 0) M09_INH(MUL, 0, 0x3D, RD, RD | RF)                             \
    M09_INH(SWI, 0, 0x3F, 0, 0) M09_INH(SWI2, 0x10, 0x3F, 0, 0)                                \
    M09_INH(SWI3, 0x11, 0x3F, 0, 0)                                                            \
    M(ORCC, 0, -1, 0x1A, -1, -1, -1, 1, RF, RF) M(ANDCC, 0, -1, 0x1C, -1, -1, -1, 1, RF, RF)   \
    M(CWAI, 0, -1, 0x3C, -1, -1, -1, 1, RF, RF)
// 分岐: 短い形は 0x20 + 条件、長い形は 10 2x（BRA は 16、BSR は 8D / 17）
#define M09_BRS                                                                               \
    B(BRA, 0) B(BRN, 1) B(BHI, 2) B(BLS, 3) B(BHS, 4) B(BLO, 5) B(BNE, 6) B(BEQ, 7)            \
    B(BVC, 8) B(BVS, 9) B(BPL, 10) B(BMI, 11) B(BGE, 12) B(BLT, 13) B(BGT, 14) B(BLE, 15)      \
    B(BSR, 16)

enum {
#define M(nm, pre, inh, imm, dir, idx, ext, isz, r, w) O_##nm,
    M09_OPS
#undef M
#define B(nm, k) O_##nm,
    M09_BRS
#undef B
    O_PSHS, O_PULS, O_PSHU, O_PULU, O_TFR, O_EXG,
    O_LABEL, // ラベル lab（val = 積んだ深さ）
    O_GLOB,  // 記号 sym の定義
    O_FCB, O_FDB, // データ。FDB は記号 sym + val、または lab - val 番のラベル
    O_ADJ,   // ラベル lab の深さに S を合わせる（val = いまの深さ）
    O_DEL    // 消した命令
};
typedef struct {
    const char *name;
    uint8_t pre;
    int16_t inh, imm, dir, idx, ext;
    uint8_t isz;
    uint16_t rd, wr;
} m09_op_t;
static const m09_op_t k_m09_ops[] = {
#define M(nm, pre, inh, imm, dir, idx, ext, isz, r, w) {#nm, pre, inh, imm, dir, idx, ext, isz, r, w},
    M09_OPS
#undef M
};
#define M09_NOPS ((int)(sizeof k_m09_ops / sizeof k_m09_ops[0]))
static const char *const k_m09_br[] = {
#define B(nm, k) #nm,
    M09_BRS
#undef B
};

// 番地の形
enum { EM_NONE = 0, EM_IMM, EM_SYM, EM_ABS, EM_DIR, EM_FRM, EM_IX, EM_PCR, EM_REL };
enum { XR_X = 0, XR_Y, XR_U, XR_S }; // 添字のポストバイトの番号
enum { AC_NONE = 0, AC_A, AC_B, AC_D };
typedef struct {
    uint8_t mode, reg, acc;
    int8_t inc;   // +1 / +2 はあと、-1 / -2 は前
    bool ind;     // [ ]
    bool priv;    // 番地を取られていない局所変数（ポインタ越しには書かれない）
    int32_t off;
    int32_t sym;  // 記号（なければ -1）
} m09_ea_t;
typedef struct {
    uint16_t op;
    bool wide;    // 長い分岐
    m09_ea_t ea;  // PSHS などは ea.off にレジスタの組、TFR はポストバイト
    int32_t lab;  // 飛び先・ラベル（なければ -1）
    int32_t val;
    int32_t pos;
} m09_ins_t;

typedef struct { uint8_t *data; uint32_t len, cap; } m09_buf_t;
typedef struct { char *name; m09_buf_t b; uint32_t bss; bool is_bss, is_text; uint32_t align; } m09_sec_t;
typedef struct { char *name; int sec; uint32_t off, size; bool global, func, data; } m09_sym_t; // sec < 0: 未定義
typedef struct { int sec; uint32_t off; int type; int sym; int32_t add; } m09_rel_t;
typedef struct { char *name; int lab; } m09_lbl_t;
typedef struct { int brk, cont, depth, cdepth; } m09_loop_t;
typedef struct { const sgcc_node_t *node; int lab; } m09_sw_t;

typedef struct {
    const sgcc_unit_t *unit;
    const sgcc_opts_t *opts;
    sgcc_diag_t *diag;
    bool os9;
    int opt;
    FILE *list; // -S
    m09_sec_t *secs;
    int nsec, cap_sec;
    m09_sym_t *syms;
    int nsym, cap_sym;
    int *hash; // syms の添字 + 1
    int cap_hash;
    m09_rel_t *rels;
    int nrel, cap_rel;
    // 関数ごと
    m09_ins_t *ins;
    int nins, cap_ins;
    int *ldepth; // ラベルの深さ（-1 = まだ）
    int nlab, cap_lab;
    int depth;
    bool ufp;    // U がフレーム（alloca・VLA）
    bool noind;  // オペランドに [ ] を使わない
    int cur_sec;
    int epi;
    int va_off;
    const sgcc_type_t *ret_ty;
    m09_lbl_t *lbls;
    int nlbl, cap_lbl;
    m09_loop_t loops[128];
    int nloop;
    m09_sw_t *sw;
    int nsw, cap_sw;
} m09_ctx_t;

static void m09_err(m09_ctx_t *c, int line, const char *fmt, ...) SGCC_PRINTF_ATTR(3, 4);
static void m09_err(m09_ctx_t *c, int line, const char *fmt, ...) {
    char msg[224];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    sgcc_error(c->diag, NULL, line, "6809: %s", msg);
}

// ---- 出力先と記号 ----
static void m09_bytes(m09_buf_t *b, const void *p, uint32_t n) {
    if (b->len + n > b->cap) {
        uint32_t nc = b->cap ? b->cap * 2u : 256u;
        while (nc < b->len + n) nc *= 2u;
        b->data = (uint8_t *)realloc(b->data, nc);
        b->cap = nc;
    }
    if (n == 0) return;
    if (p) memcpy(b->data + b->len, p, n);
    else memset(b->data + b->len, 0, n);
    b->len += n;
}
static void m09_b8(m09_buf_t *b, unsigned v) { const uint8_t x = (uint8_t)v; m09_bytes(b, &x, 1); }
static void m09_b16(m09_buf_t *b, unsigned v) { m09_b8(b, v >> 8); m09_b8(b, v); }
static char *m09_dup(const char *s) {
    const size_t n = strlen(s) + 1u;
    char *p = (char *)malloc(n);
    memcpy(p, s, n);
    return p;
}
#define M09_GROW(arr, n, cap, first)                                                          \
    do {                                                                                      \
        if ((n) >= (cap)) {                                                                   \
            (cap) = (cap) ? (cap) * 2 : (first);                                              \
            (arr) = realloc((arr), (size_t)(cap) * sizeof *(arr));                            \
        }                                                                                     \
    } while (0)

static int m09_section(m09_ctx_t *c, const char *name, bool text, bool bss) {
    for (int i = 0; i < c->nsec; i++)
        if (strcmp(c->secs[i].name, name) == 0) return i;
    M09_GROW(c->secs, c->nsec, c->cap_sec, 8);
    m09_sec_t *s = &c->secs[c->nsec];
    memset(s, 0, sizeof *s);
    s->name = m09_dup(name);
    s->is_text = text;
    s->is_bss = bss;
    return c->nsec++;
}
static uint32_t m09_hash(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}
static int m09_find(const m09_ctx_t *c, const char *name) {
    if (c->cap_hash == 0) return -1;
    for (uint32_t h = m09_hash(name);; h++) {
        const int k = c->hash[h & (uint32_t)(c->cap_hash - 1)];
        if (k == 0) return -1;
        if (strcmp(c->syms[k - 1].name, name) == 0) return k - 1;
    }
}
static int m09_sym(m09_ctx_t *c, const char *name) {
    const int k = m09_find(c, name);
    if (k >= 0) return k;
    M09_GROW(c->syms, c->nsym, c->cap_sym, 64);
    m09_sym_t *s = &c->syms[c->nsym++];
    memset(s, 0, sizeof *s);
    s->name = m09_dup(name);
    s->sec = -1;
    if (c->nsym * 2 > c->cap_hash) {
        c->cap_hash = c->cap_hash ? c->cap_hash * 2 : 256;
        free(c->hash);
        c->hash = (int *)calloc((size_t)c->cap_hash, sizeof *c->hash);
        for (int i = 0; i < c->nsym; i++) {
            uint32_t h = m09_hash(c->syms[i].name);
            while (c->hash[h & (uint32_t)(c->cap_hash - 1)]) h++;
            c->hash[h & (uint32_t)(c->cap_hash - 1)] = i + 1;
        }
    } else {
        uint32_t h = m09_hash(name);
        while (c->hash[h & (uint32_t)(c->cap_hash - 1)]) h++;
        c->hash[h & (uint32_t)(c->cap_hash - 1)] = c->nsym;
    }
    return c->nsym - 1;
}
static void m09_def(m09_ctx_t *c, int sym, int sec, uint32_t off, uint32_t size, bool global, bool func) {
    m09_sym_t *s = &c->syms[sym];
    if (s->sec >= 0) { m09_err(c, 0, "duplicate definition of '%s'", s->name); return; }
    s->sec = sec;
    s->off = off;
    s->size = size;
    s->global = global;
    s->func = func;
}
static void m09_reloc(m09_ctx_t *c, int sec, uint32_t off, int type, int sym, int32_t add) {
    M09_GROW(c->rels, c->nrel, c->cap_rel, 128);
    c->rels[c->nrel++] = (m09_rel_t){sec, off, type, sym, add};
}
static void m09_free(m09_ctx_t *c) {
    for (int i = 0; i < c->nsec; i++) { free(c->secs[i].name); free(c->secs[i].b.data); }
    for (int i = 0; i < c->nsym; i++) free(c->syms[i].name);
    for (int i = 0; i < c->nlbl; i++) free(c->lbls[i].name);
    free(c->secs); free(c->syms); free(c->hash); free(c->rels); free(c->ins); free(c->ldepth);
    free(c->lbls); free(c->sw);
}

// ---- 命令を並べる ----
static m09_ins_t *m09_add(m09_ctx_t *c, int op) {
    M09_GROW(c->ins, c->nins, c->cap_ins, 256);
    m09_ins_t *i = &c->ins[c->nins++];
    memset(i, 0, sizeof *i);
    i->op = (uint16_t)op;
    i->lab = -1;
    i->ea.sym = -1;
    return i;
}
static m09_ea_t ea_new(int mode, int reg, int32_t off, int32_t sym) {
    m09_ea_t e;
    memset(&e, 0, sizeof e);
    e.mode = (uint8_t)mode;
    e.reg = (uint8_t)reg;
    e.off = off;
    e.sym = sym;
    return e;
}
static m09_ea_t ea_imm(int32_t v) { return ea_new(EM_IMM, 0, v, -1); }
static m09_ea_t ea_ix(int reg, int32_t off) { return ea_new(EM_IX, reg, off, -1); }
static m09_ea_t ea_inc(int reg, int inc) { m09_ea_t e = ea_ix(reg, 0); e.inc = (int8_t)inc; return e; }
static m09_ea_t ea_acc(int acc, int reg) { m09_ea_t e = ea_ix(reg, 0); e.acc = (uint8_t)acc; return e; }
static m09_ea_t ea_at(m09_ea_t e, int k) { e.off += k; return e; }
static void op0(m09_ctx_t *c, int op) { (void)m09_add(c, op); }
static void ope(m09_ctx_t *c, int op, m09_ea_t e) { m09_add(c, op)->ea = e; }
static void opi(m09_ctx_t *c, int op, int32_t v) { ope(c, op, ea_imm(v)); }
static int m09_newlab(m09_ctx_t *c) {
    M09_GROW(c->ldepth, c->nlab, c->cap_lab, 64);
    c->ldepth[c->nlab] = -1;
    return c->nlab++;
}
static void m09_label(m09_ctx_t *c, int lab) {
    m09_ins_t *i = m09_add(c, O_LABEL);
    i->lab = lab;
    i->val = c->depth;
    c->ldepth[lab] = c->depth;
}
static void m09_br(m09_ctx_t *c, int op, int lab) {
    m09_ins_t *i = m09_add(c, op);
    i->ea.mode = EM_REL;
    i->lab = lab;
}
static void m09_call(m09_ctx_t *c, const char *name) {
    m09_ins_t *i = m09_add(c, O_BSR);
    i->ea.mode = EM_REL;
    i->ea.sym = m09_sym(c, name);
}
static void m09_callp(m09_ctx_t *c, const char *name, int pop) { // 積んだ pop バイトは呼ばれた側が片づける
    m09_call(c, name);
    c->ins[c->nins - 1].val = pop;
    c->depth -= pop;
}
// レジスタの組は PSHS のポストバイトの形
enum { PM_CC = 1, PM_A = 2, PM_B = 4, PM_D = 6, PM_DP = 8, PM_X = 16, PM_Y = 32, PM_U = 64, PM_PC = 128 };
static int m09_mask_size(int m) {
    int n = 0;
    for (int b = 0; b < 8; b++)
        if (m & (1 << b)) n += (b >= 4) ? 2 : 1;
    return n;
}
static void m09_push(m09_ctx_t *c, int mask) {
    m09_add(c, O_PSHS)->ea.off = mask;
    c->depth += m09_mask_size(mask);
}
static void m09_pull(m09_ctx_t *c, int mask) {
    m09_add(c, O_PULS)->ea.off = mask;
    c->depth -= m09_mask_size(mask);
}
static void m09_drop(m09_ctx_t *c, int n) { // S を n 戻す
    if (n == 0) return;
    ope(c, O_LEAS, ea_ix(XR_S, n));
    c->depth -= n;
}
// 積んであるものを読みながら降ろす（,S+ / ,S++）
static void m09_popop(m09_ctx_t *c, int op, int n) {
    ope(c, op, ea_inc(XR_S, n));
    c->depth -= n;
}
enum { T_D = 0, T_X, T_Y, T_U, T_S, T_PC, T_A = 8, T_B, T_CC, T_DP };
static void m09_tfr(m09_ctx_t *c, int from, int to) { m09_add(c, O_TFR)->ea.off = (from << 4) | to; }
static void m09_exg_dx(m09_ctx_t *c) { m09_add(c, O_EXG)->ea.off = 0x01; }

#include "target_6809_asm.inc"
#include "target_6809_gen.inc"
#include "target_6809_rt.inc"

// ---- オブジェクト ----
static bool m09_write_obj(m09_ctx_t *c, const sgcc_unit_t *unit, uint8_t **out, uint32_t *out_len) {
    sgcc_diag_t *d = c->diag;
    if (d->has_error) return false;
    sgcc_elf_module_t *m = sgcc_elf_module_new(SGCC_ELF_MACHINE_6809, c->os9 ? SGCC_ELF_M09_OS9 : 0u, true, d);
    if (!m) return false;
    int *sec = (int *)malloc((size_t)(c->nsec + 1) * sizeof *sec);
    bool ok = true;
    for (int i = 0; i < c->nsec; i++) {
        m09_sec_t *s = &c->secs[i];
        sec[i] = sgcc_elf_module_add_section(m, s->name, 1, s->is_bss, d);
        const uint32_t n = s->is_bss ? s->bss : s->b.len;
        if (n) (void)sgcc_elf_module_reserve(m, sec[i], n, 1, s->is_bss ? NULL : s->b.data, d);
    }
    for (int i = 0; ok && i < c->nsym; i++) {
        const m09_sym_t *s = &c->syms[i];
        if (s->sec < 0) continue;
        ok = sgcc_elf_module_add_symbol(m, s->name, sec[s->sec], s->off, s->size,
                                        s->global ? SGCC_ELFB_GLOBAL : SGCC_ELFB_LOCAL,
                                        s->func ? SGCC_ELFT_FUNC : SGCC_ELFT_OBJECT, d);
    }
    for (int i = 0; ok && i < c->nrel; i++) {
        const m09_rel_t *r = &c->rels[i];
        const char *nm = c->syms[r->sym].name;
        const char *ref = (unit && c->syms[r->sym].sec < 0) ? sgcc_libc_ref(unit, nm) : NULL;
        ok = sgcc_elf_module_add_reloc(m, sec[r->sec], r->off, (uint32_t)r->type, ref ? ref : nm, r->add, d);
    }
    ok = ok && !d->has_error && sgcc_elf_module_write(m, out, out_len, d);
    sgcc_elf_module_free(m);
    free(sec);
    return ok;
}

static void m09_init(m09_ctx_t *c, const sgcc_unit_t *unit, const sgcc_opts_t *opts, bool os9, sgcc_diag_t *diag) {
    memset(c, 0, sizeof *c);
    c->unit = unit;
    c->opts = opts;
    c->diag = diag;
    c->os9 = os9;
    c->opt = opts ? opts->opt_level : SGCC_OS;
    c->cur_sec = m09_section(c, ".text", true, false);
}
static bool m09_check_opts(const sgcc_opts_t *opts, sgcc_diag_t *diag) {
    const char *const cpu = opts ? opts->cpu_name : NULL;
    if (cpu && *cpu && strcmp(cpu, "6809") != 0 && strcmp(cpu, "6809e") != 0 && strcmp(cpu, "mc6809") != 0 &&
        strcmp(cpu, "mc6809e") != 0 && strcmp(cpu, "6309") != 0 && strcmp(cpu, "hd6309") != 0) {
        sgcc_error(diag, NULL, 0, "6809: unknown --cpu=%s (6809 / 6809e / 6309)", cpu);
        return false;
    }
    return true;
}
static bool m09_is_os9(const sgcc_unit_t *u) {
    return u->target && u->target->name && strcmp(u->target->name, "6809-os9") == 0;
}
static bool m09_build_object(const sgcc_unit_t *unit, const sgcc_opts_t *opts, uint8_t **out,
                             uint32_t *out_len, sgcc_diag_t *diag) {
    if (!m09_check_opts(opts, diag)) return false;
    m09_ctx_t c;
    m09_init(&c, unit, opts, m09_is_os9(unit), diag);
    m09_unit(&c, unit);
    const bool ok = m09_write_obj(&c, unit, out, out_len);
    m09_free(&c);
    return ok;
}
// 1 本の C からの出力も、オブジェクトを作ってからリンクする（経路を 1 つにする）
static bool m09_emit_file(const sgcc_unit_t *unit, const sgcc_opts_t *opts, const char *out_path,
                          sgcc_diag_t *diag) {
    uint8_t *b = NULL;
    uint32_t n = 0;
    if (!m09_build_object(unit, opts, &b, &n, diag)) { free(b); return false; }
    sgcc_elf_obj_t *o = sgcc_elf_parse_memory(b, n, (opts && opts->app_name) ? opts->app_name : "a.o", diag);
    free(b);
    if (!o) return false;
    sgcc_elf_strip_optional(&o, 1);
    const bool ok = sgcc_elf_link_objects(&o, 1, unit->target, opts, out_path, diag);
    sgcc_elf_obj_free(o);
    return ok;
}
static bool m09_emit_asm(const sgcc_unit_t *unit, const sgcc_opts_t *opts, FILE *out, sgcc_diag_t *diag) {
    if (!m09_check_opts(opts, diag)) return false;
    m09_ctx_t c;
    m09_init(&c, unit, opts, m09_is_os9(unit), diag);
    c.list = out;
    fprintf(out, "; sgcc --target=%s\n", unit->target->name);
    m09_unit(&c, unit);
    const bool ok = !diag->has_error;
    m09_free(&c);
    return ok;
}

// リンクのとき（sgcc_link.c）: 起動コードと、足りない実行時の名前だけのオブジェクト
static bool m09_link_rt(bool os9, bool args, const char *const *need, int n_need, uint8_t **out,
                        uint32_t *out_len, sgcc_diag_t *diag) {
    m09_ctx_t c;
    m09_init(&c, NULL, NULL, os9, diag);
    m09_runtime(&c, args, need, n_need);
    const bool ok = m09_write_obj(&c, NULL, out, out_len);
    m09_free(&c);
    return ok;
}
sgcc_m6809_rt_hook_fn sgcc_m6809_get_rt_hook(void) { return m09_link_rt; }

// ---- ターゲット ----
#define M09_MACROS                                                                            \
    "__SGCC_6809__=1", "__6809__=1", "__MC6809__=1", "__M6809__=1", "__m6809__=1", "__BIG_ENDIAN__=1", \
    "__SIZEOF_SHORT__=2", "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=2"
static const char *const k_m09_flat_macros[] = {M09_MACROS, NULL};
static const char *const k_m09_os9_macros[] = {M09_MACROS, "__SGCC_6809_OS9__=1", "__OS9__=1", NULL};
#define M09_TARGET(nm, text, ex, mac)                                                         \
    {                                                                                         \
        .name = nm, .desc = text, .ptr_size = 2, .ptr_align = 1, .long_size = 4, .long_align = 1, \
        .int_size = 2, .int_align = 1, .float_size = 4, .float_align = 1, .double_align = 1,   \
        .is_little_endian = false, .char_is_unsigned = false, .encode_fp64 = NULL, .out_ext = ex, \
        .predef_macros = mac, .emit_file = m09_emit_file, .emit_asm = m09_emit_asm,            \
        .build_object = m09_build_object                                                      \
    }
const sgcc_target_t g_sgcc_target_6809 =
    M09_TARGET("6809", "Motorola MC6809 (flat image at $0000, big-endian)", ".689", k_m09_flat_macros);
const sgcc_target_t g_sgcc_target_6809_os9 =
    M09_TARGET("6809-os9", "Motorola MC6809 OS-9/6809 program module (87CD, PIC)", ".os9", k_m09_os9_macros);
