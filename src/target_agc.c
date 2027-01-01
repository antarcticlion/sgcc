// target_agc.c — Apollo Guidance Computer (AGC) Block II バックエンド（.agc）
// 2026-12-25 (MIT License)
//
//   sgcc --target=agc file.c [-o out.agc]
//   sgcc --target=agc -S file.c [-o out.s]
//
// Block II AGC (15-bit 1の補数、非切替 Erasable 0000..1377 / Fixed-Fixed 04000..07777)
// 向けのネイティブコード生成器。
//   - 0032..0057 : コンパイラ作業レジスタ（SP/FP/RES/LHS/RHS/PTR/T0..T3/SW/ARG0..7）
//   - 0100..0777 : グローバル・静的変数（初期値付きは起動時に ROM からコピー）
//   - 1000..1377 : ソフトウェアスタック（降順 256 語、再帰呼出対応）
//   - 04000..07777 : コード・組込みランタイム・定数プール・文字列リテラル
//   2,048 語に収まらないプログラムは、実機の ROM 全体（36 バンク x 1,024 語 =
//   36,864 語）に分けて置く（target_agc_rom.inc）
//
// --target=agc-64k は、ROM・RAM とも 64K 語まで使う拡張（target_agc_ext.inc）。
// 実機には無く、sgnano の comrun だけで動く
#include "sgcc.h"

#include "fdisasm.h"
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Block II AGC hardware register & channel constants (octal) */
#define AGC_REG_A      00000u
#define AGC_REG_L      00001u
#define AGC_REG_Q      00002u
#define AGC_REG_ZERO   00007u
#define AGC_REG_SR     00021u
#define AGC_REG_CYL    00022u
#define AGC_REG_TIME2  00024u
#define AGC_REG_TIME1  00025u

#define AGC_CH_DSKYOUT 0010u
#define AGC_CH_DSKYIND 0011u
#define AGC_CH_MNKEYIN 0015u
#define AGC_CH_DNTM1   0034u
#define AGC_CH_DNTM2   0035u
#define AGC_CH_EMUHALT 0077u

/* Block II AGC instruction encodings (15-bit) */
#define OP_TC(a)     ((uint16_t)(000000u | ((a) & 07777u)))
#define OP_RETURN    ((uint16_t)000002u)
#define OP_RELINT    ((uint16_t)000003u)
#define OP_INHINT    ((uint16_t)000004u)
#define OP_EXTEND    ((uint16_t)000006u)
#define OP_CCS(e)    ((uint16_t)(010000u | ((e) & 01777u)))
#define OP_TCF(k)    ((uint16_t)(010000u | ((k) & 07777u)))
#define OP_LXCH(e)   ((uint16_t)(022000u | ((e) & 01777u)))
#define OP_INCR(e)   ((uint16_t)(024000u | ((e) & 01777u)))
#define OP_CA(k)     ((uint16_t)(030000u | ((k) & 07777u)))
#define OP_NOOP      ((uint16_t)030000u)
#define OP_CS(k)     ((uint16_t)(040000u | ((k) & 07777u)))
#define OP_INDEX(e)  ((uint16_t)(050000u | ((e) & 01777u)))
#define OP_TS(e)     ((uint16_t)(054000u | ((e) & 01777u)))
#define OP_XCH(e)    ((uint16_t)(056000u | ((e) & 01777u)))
#define OP_AD(k)     ((uint16_t)(060000u | ((k) & 07777u)))
#define OP_MASK(k)   ((uint16_t)(070000u | ((k) & 07777u)))

/* Extracodes (must be preceded by OP_EXTEND) */
#define EXT_READ(c)  ((uint16_t)(000000u | ((c) & 0777u)))
#define EXT_WRITE(c) ((uint16_t)(001000u | ((c) & 0777u)))
#define EXT_DV(e)    ((uint16_t)(010000u | ((e) & 01777u)))
#define EXT_BZF(k)   ((uint16_t)(010000u | ((k) & 07777u)))
#define EXT_BZMF(k)  ((uint16_t)(060000u | ((k) & 07777u)))
#define EXT_MP(k)    ((uint16_t)(070000u | ((k) & 07777u)))

/* Compiler scratch registers in unswitched Bank 0 (0032..0057) */
#define R_SP     00032u
#define R_FP     00033u
#define R_RES    00034u
#define R_LHS    00035u
#define R_RHS    00036u
#define R_PTR    00037u
#define R_T0     00040u
#define R_T1     00041u
#define R_T2     00042u
#define R_T3     00043u
#define R_SW     00044u
#define R_RETQ   00045u
#define R_CALLP  00046u
#define R_ARG0   00050u
#define R_MAX_ARGS 16 /* 0050..0067 (globals start at 0100) */

#define AGC_RAM_GLOB_START 00100u
#define AGC_RAM_GLOB_LIMIT 01000u
#define AGC_STACK_TOP      01377u
#define AGC_FRAME_MAX      250 /* 戻り番地と FP のぶんを残す */
#define AGC_ROM_BASE       04000u
#define AGC_ROM_MAX        2048u /* 04000..07777 Fixed-Fixed */

/* 36 バンクに分けたときの作業場（呼び手のレジスタと重ならない所） */
#define R_FADR   00070u /* 飛び先・呼び先の FCADR */
#define R_FSV    00071u /* 戻り値・元の FB を控える */
#define R_FPTR   00072u /* far_ld の番地 */
#define R_FSW    00073u /* 呼び先のスーパーバンクの印 */
#define R_LEAFQ  00074u /* ROM を読む部品の戻り先 */

#define AGC_REG_FB       00004u
#define AGC_CH_SUPERBNK  0007u
#define AGC_SUPER_BIT    00100u
#define AGC_BANK_WINDOW  02000u
#define AGC_BANK_BITS    076000u /* FCADR のうちバンクの所 */
#define AGC_OFFSET_BITS  001777u /* FCADR のうちバンクの中の位置 */
#define AGC_ROM_BANKS    36u
#define AGC_BANK_WORDS   1024u
#define AGC_ROM_WORDS    (AGC_ROM_BANKS * AGC_BANK_WORDS)
#define AGC_X_ROM_BANKS  64u /* 拡張: FEB 4..7 で 040..077 も */
#define AGC_SPLIT_MIN    64u /* これより短い塊は分けない */

/* agc_fixup_t.base_op の特別な値（ほかは命令そのもの） */
#define AGC_FIX_SPECIAL  0xFFF0u
#define AGC_FIX_XLO      0xFFFBu /* 拡張: ROM の番地の下 14 ビット（元の語を足す） */
#define AGC_FIX_XHI      0xFFFCu /* 拡張: ROM の番地のページ（4 か 5） */
#define AGC_FIX_FARJMP   0xFFFDu /* 2 語: ほかの塊への飛び先 */
#define AGC_FIX_FARCALL  0xFFFEu /* 2 語: 関数の呼び出し */
#define AGC_FIX_WORD     0xFFFFu /* 番地そのもの */

/* 64K 語の拡張（target_agc_ext.inc）の作業場と、近い大域変数 */
#define AGC_REG_EB       00003u
#define R_PHI            00100u /* 2 語の値の上（ページ） */
#define R_XLO            00101u
#define R_XT             00102u
#define R_XV             00103u
#define R_DLO            00104u /* 書く先の番地 */
#define R_DHI            00105u
#define R_SLO            00106u /* 写す元の番地 */
#define R_SHI            00107u
#define R_XN             00110u
#define R_XQ             00111u
#define R_XQ2            00112u
#define R_XRL            00113u
#define R_XRH            00114u
#define R_POFF           00115u
#define R_FMTL           00116u
#define R_FMTH           00117u
#define R_APTR           00120u
#define R_XC             00121u
#define AGC_X_NEAR_START 00130u
#define AGC_X_NEAR_LIMIT 00400u /* 0400..01377 はスタック */
#define AGC_X_FRAME_MAX  448
#define AGC_X_INIT_PIECE 256u   /* 初期値の像を分ける語数 */
#define AGC_X_HELPERS    32
#define AGC_X_HEADER     16u    /* 像の頭のバイト数 */

static uint16_t agc_i15(int32_t v) {
    if (v < 0) {
        uint32_t mag = (uint32_t)(-v) & 037777u;
        return (uint16_t)((~mag) & 077777u);
    }
    return (uint16_t)((uint32_t)v & 037777u);
}

typedef struct {
    int pos; /* rom[] の中の位置（-1 = まだ置いていない） */
    int chunk;
    int stub_chunk, stub; /* この塊に作った飛び先（stub）のラベル */
    int mark;             /* rom_chunk_need の数え済みの印 */
    bool fixed;           /* 実行時の部品（いつも固定の領域） */
    bool is_const;        /* 塊の後ろに置く定数 */
    bool addr_taken;      /* 番地がポインタになる */
    bool split;           /* 2 つ以上の塊に分かれた関数 */
} agc_lbl_t;

typedef struct {
    uint32_t rom_idx;
    int chunk;
    int lbl;
    uint16_t base_op; /* 命令か AGC_FIX_* */
} agc_fixup_t;

typedef enum {
    AGC_CHUNK_FIXED = 0, /* 起動のコードと部品（固定の領域） */
    AGC_CHUNK_CODE,
    AGC_CHUNK_DATA
} agc_chunk_kind_t;

/* 1 つのバンクに丸ごと置く単位 */
typedef struct {
    uint32_t start, len; /* rom[] の中の位置と語数 */
    int fix0;            /* この塊の最初の fixup */
    uint8_t kind;        /* agc_chunk_kind_t */
    bool no_super;       /* 15 ビットの番地で指すので、バンク 32..35 に置けない */
    int16_t bank;
    uint16_t off;
} agc_chunk_t;

typedef struct {
    uint16_t w15;
    int lbl;
} agc_const_t;

typedef struct {
    const sgcc_obj_t *obj;
    int lbl;
    uint16_t ram_addr; /* 0 if ROM-only (string literal or function) */
    bool is_rom_str;
} agc_sym_t;

typedef struct {
    const char *name;
    int lbl;
} agc_glbl_t;

typedef struct {
    const sgcc_node_t *node;
    int lbl;
} agc_sw_case_t;

typedef struct {
    int target_lbl;
    int lbl;
    uint16_t fix; /* AGC_FIX_WORD / XLO / XHI */
} agc_addr_const_t;

typedef struct {
    const sgcc_node_t *node;
    int delta;
} agc_xtmp_t;

typedef struct {
    const sgcc_unit_t *unit;
    sgcc_diag_t *diag;
    bool err;

    uint16_t *rom; /* 作った順の並び。置き場は塊ごとに決める */
    uint32_t pc, cap_rom;

    bool ext;       /* 64K 語の拡張 */
    bool banked;    /* 36 バンクに分ける */
    bool use_super; /* バンク 32..35 も使う */
    bool low_full;       /* 先頭の 32 バンクにしか置けないものが入りきらなかった */
    bool over;      /* 収まらなかった（組み直せば入るかもしれない） */
    uint32_t reserve; /* 文の頭で空けておく語数 */
    int scan_mark;
    agc_chunk_t *chunks;
    int n_chunks, cap_chunks, cur_chunk;
    uint16_t *img; /* 実機の並びの像（AGC_ROM_WORDS） */
    uint32_t img_words, rom_used;

    agc_lbl_t *lbls;
    int n_lbls, cap_lbls;

    agc_fixup_t *fixups;
    int n_fixups, cap_fixups;

    agc_const_t *consts;
    int n_consts, cap_consts;

    agc_addr_const_t *aconsts;
    int n_aconsts, cap_aconsts;

    agc_sym_t *syms;
    int n_syms, cap_syms;

    uint32_t ram_next;

    /* 64K 語の拡張 */
    int lbl_x[AGC_X_HELPERS];
    bool need_x[AGC_X_HELPERS];
    int l_cpy_loop;
    uint32_t xnear_init, xfar_init; /* 初期値のある大域変数の終わり */
    uint32_t xret_addr;             /* 構造体の戻り値の置き場 */
    agc_xtmp_t *xtmps;              /* 構造体を返す呼び出しの、局所の写し先 */
    int n_xtmps, cap_xtmps;
    const sgcc_type_t *cur_ret_ty;

    /* Per-function state */
    int cur_ret_lbl;
    int cur_va_delta;
    bool cur_is_variadic;
    int break_lbl;
    int cont_lbl;
    agc_glbl_t *fn_lbls;
    int n_fn_lbls, cap_fn_lbls;
    agc_sw_case_t *sw_cases;
    int n_sw_cases, cap_sw_cases;

    /* Built-in helper labels & usage flags */
    int lbl_push, lbl_pop;
    int lbl_shl, lbl_shr;
    int lbl_canon, lbl_neg, lbl_tou;
    int lbl_puts, lbl_putstr, lbl_putdec, lbl_putoct, lbl_puthex, lbl_printf;
    int lbl_setjmp, lbl_longjmp;
    int lbl_memset, lbl_memcpy, lbl_strlen, lbl_strcpy, lbl_strcmp;
    int lbl_farcall, lbl_farcall_ind, lbl_farjmp, lbl_far_ld;
    int lbl_farcall_s[4], lbl_farjmp_s[4]; /* FEB 4..7（実機は 4 だけ） */
    bool need_push, need_pop;
    bool need_shl, need_shr;
    bool need_canon, need_tou;
    bool need_puts, need_putstr, need_putdec, need_putoct, need_puthex, need_printf;
    bool need_setjmp, need_longjmp;
    bool need_memset, need_memcpy, need_strlen, need_strcpy, need_strcmp;
    bool need_far_ld;
} agc_cg_t;

#ifndef SGCC_PRINTF_ATTR
#define SGCC_PRINTF_ATTR(f, a) __attribute__((format(printf, f, a)))
#endif
static void cg_err(agc_cg_t *c, int line, const char *fmt, ...)
    SGCC_PRINTF_ATTR(3, 4);
static void cg_err(agc_cg_t *c, int line, const char *fmt, ...) {
    if (c->err) return;
    c->err = true;
    char msg[384];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    sgcc_error(c->diag, NULL, line, "agc: %s", msg);
}

static int new_lbl(agc_cg_t *c) {
    if (c->n_lbls >= c->cap_lbls) {
        int nc = c->cap_lbls ? c->cap_lbls * 2 : 128;
        agc_lbl_t *nl = (agc_lbl_t *)realloc(c->lbls, (size_t)nc * sizeof(agc_lbl_t));
        if (!nl) { cg_err(c, 0, "out of memory"); return 0; }
        c->lbls = nl;
        c->cap_lbls = nc;
    }
    int id = c->n_lbls++;
    c->lbls[id] = (agc_lbl_t){ .pos = -1, .chunk = -1, .stub_chunk = -1, .stub = -1 };
    return id;
}

static int new_fixed_lbl(agc_cg_t *c) {
    int id = new_lbl(c);
    if (!c->err) c->lbls[id].fixed = true;
    return id;
}

static int new_const_lbl(agc_cg_t *c) {
    int id = new_lbl(c);
    if (!c->err) c->lbls[id].is_const = true;
    return id;
}

static void bind_lbl(agc_cg_t *c, int lbl) {
    if (lbl >= 0 && lbl < c->n_lbls) {
        c->lbls[lbl].pos = (int)c->pc;
        c->lbls[lbl].chunk = c->cur_chunk;
    }
}

static void emit(agc_cg_t *c, uint16_t w) {
    if (c->err) return;
    uint32_t max = (c->banked && c->chunks[c->cur_chunk].kind == AGC_CHUNK_CODE)
                       ? AGC_BANK_WORDS : AGC_ROM_MAX;
    if (c->pc - c->chunks[c->cur_chunk].start >= max) {
        /* 知らせずに止める。呼び手がバンクに分けて（または細かく分けて）組み直す */
        c->over = true;
        c->err = true;
        return;
    }
    if (c->pc >= c->cap_rom) {
        uint32_t nc = c->cap_rom ? c->cap_rom * 2u : AGC_ROM_MAX;
        uint16_t *nr = (uint16_t *)realloc(c->rom, (size_t)nc * sizeof(uint16_t));
        if (!nr) { cg_err(c, 0, "out of memory"); return; }
        c->rom = nr;
        c->cap_rom = nc;
    }
    c->rom[c->pc++] = w & 077777u;
}

static void emit_fixup(agc_cg_t *c, uint16_t base_op, int lbl) {
    if (c->err) return;
    if (c->n_fixups >= c->cap_fixups) {
        int nc = c->cap_fixups ? c->cap_fixups * 2 : 256;
        agc_fixup_t *nf = (agc_fixup_t *)realloc(c->fixups, (size_t)nc * sizeof(agc_fixup_t));
        if (!nf) { cg_err(c, 0, "out of memory"); return; }
        c->fixups = nf;
        c->cap_fixups = nc;
    }
    c->fixups[c->n_fixups++] = (agc_fixup_t){ c->pc, c->cur_chunk, lbl, base_op };
    emit(c, (base_op >= AGC_FIX_SPECIAL) ? 0u : base_op);
}

/* 2 語の組（AGC_FIX_FARJMP・AGC_FIX_FARCALL）。中身は置き場が決まってから書く */
static void emit_pair(agc_cg_t *c, uint16_t kind, int lbl) {
    emit_fixup(c, kind, lbl);
    emit(c, 0u);
}

static int const_lbl_w15(agc_cg_t *c, uint16_t w15) {
    w15 &= 077777u;
    for (int i = 0; i < c->n_consts; i++) {
        if (c->consts[i].w15 == w15) return c->consts[i].lbl;
    }
    if (c->n_consts >= c->cap_consts) {
        int nc = c->cap_consts ? c->cap_consts * 2 : 64;
        agc_const_t *na = (agc_const_t *)realloc(c->consts, (size_t)nc * sizeof(agc_const_t));
        if (!na) { cg_err(c, 0, "out of memory"); return 0; }
        c->consts = na;
        c->cap_consts = nc;
    }
    int l = new_const_lbl(c);
    c->consts[c->n_consts++] = (agc_const_t){ w15, l };
    return l;
}

static int const_lbl(agc_cg_t *c, int32_t val) {
    return const_lbl_w15(c, agc_i15(val));
}

static void emit_load_const(agc_cg_t *c, int32_t val) {
    if (val == 0) {
        emit(c, OP_CA(AGC_REG_ZERO));
    } else {
        emit_fixup(c, 030000u, const_lbl(c, val));
    }
}

static void emit_ts(agc_cg_t *c, uint16_t reg) {
    emit(c, OP_TS(reg));
}

static void emit_ts_safe(agc_cg_t *c, uint16_t reg) {
    emit(c, OP_TS(reg));
    emit(c, OP_NOOP);
}

static int addr_const_part(agc_cg_t *c, int target_lbl, uint16_t fix) {
    for (int i = 0; i < c->n_aconsts; i++) {
        if (c->aconsts[i].target_lbl == target_lbl && c->aconsts[i].fix == fix)
            return c->aconsts[i].lbl;
    }
    if (c->n_aconsts >= c->cap_aconsts) {
        int nc = c->cap_aconsts ? c->cap_aconsts * 2 : 32;
        agc_addr_const_t *na = (agc_addr_const_t *)realloc(c->aconsts, (size_t)nc * sizeof(agc_addr_const_t));
        if (!na) { cg_err(c, 0, "out of memory"); return 0; }
        c->aconsts = na;
        c->cap_aconsts = nc;
    }
    int l = new_const_lbl(c);
    if (!c->err) c->lbls[target_lbl].addr_taken = true;
    c->aconsts[c->n_aconsts++] = (agc_addr_const_t){ target_lbl, l, fix };
    return l;
}

static int addr_const_lbl(agc_cg_t *c, int target_lbl) {
    return addr_const_part(c, target_lbl, AGC_FIX_WORD);
}

#include "target_agc_rom.inc"

static void emit_push(agc_cg_t *c) {
    c->need_push = true;
    emit_fixup(c, 000000u, c->lbl_push);
}

static void emit_pop(agc_cg_t *c) {
    c->need_pop = true;
    emit_fixup(c, 000000u, c->lbl_pop);
}

/* 計算の結果（A）の -0 を +0 に揃える。1 の補数では 5 + (-5) が -0（全部 1）になり、
 * そのままではビット演算や添字の計算で 0 と違う値になる。~0 のようにビット演算で
 * 作った -0 には使わない（C の規格の 6.2.6.2 と同じ分け方） */
static void emit_canon(agc_cg_t *c) {
    c->need_canon = true;
    emit_fixup(c, 000000u, c->lbl_canon);
}

/* 足し算の結果（A。あふれているかもしれない）を値にする。nonneg = 足した両方が 0 以上。
 * そのときは -0 にならない。あふれは TS が捨てるので、符号なしの折り返しにもなる */
static void emit_sum_result(agc_cg_t *c, bool nonneg) {
    if (nonneg) {
        emit_ts_safe(c, R_T0);
        emit(c, OP_CA(R_T0));
        return;
    }
    emit_canon(c);
}

static agc_sym_t *find_sym_by_obj(agc_cg_t *c, const sgcc_obj_t *o) {
    for (int i = 0; i < c->n_syms; i++) {
        if (c->syms[i].obj == o) return &c->syms[i];
    }
    return NULL;
}

static agc_sym_t *find_sym_by_name(agc_cg_t *c, const char *name, bool want_func) {
    if (!name) return NULL;
    for (int i = 0; i < c->n_syms; i++) {
        const sgcc_obj_t *o = c->syms[i].obj;
        if (o && o->name && strcmp(o->name, name) == 0 && o->is_func == want_func) {
            return &c->syms[i];
        }
    }
    return NULL;
}

static int get_fn_label(agc_cg_t *c, const char *name) {
    for (int i = 0; i < c->n_fn_lbls; i++) {
        if (strcmp(c->fn_lbls[i].name, name) == 0) return c->fn_lbls[i].lbl;
    }
    if (c->n_fn_lbls >= c->cap_fn_lbls) {
        int nc = c->cap_fn_lbls ? c->cap_fn_lbls * 2 : 16;
        agc_glbl_t *na = (agc_glbl_t *)realloc(c->fn_lbls, (size_t)nc * sizeof(agc_glbl_t));
        if (!na) { cg_err(c, 0, "out of memory"); return 0; }
        c->fn_lbls = na;
        c->cap_fn_lbls = nc;
    }
    int l = new_lbl(c);
    c->fn_lbls[c->n_fn_lbls++] = (agc_glbl_t){ name, l };
    return l;
}

static void add_sw_case(agc_cg_t *c, const sgcc_node_t *node, int lbl) {
    if (!node) return;
    if (c->n_sw_cases >= c->cap_sw_cases) {
        int nc = c->cap_sw_cases ? c->cap_sw_cases * 2 : 32;
        agc_sw_case_t *na = (agc_sw_case_t *)realloc(c->sw_cases, (size_t)nc * sizeof(agc_sw_case_t));
        if (!na) { cg_err(c, 0, "out of memory"); return; }
        c->sw_cases = na;
        c->cap_sw_cases = nc;
    }
    c->sw_cases[c->n_sw_cases++] = (agc_sw_case_t){ node, lbl };
}

static int find_sw_case(const agc_cg_t *c, const sgcc_node_t *node) {
    for (int i = c->n_sw_cases - 1; i >= 0; i--) {
        if (c->sw_cases[i].node == node) return c->sw_cases[i].lbl;
    }
    return -1;
}

static void emit_load_rom_lbl_addr(agc_cg_t *c, int target_lbl) {
    emit_fixup(c, 030000u, addr_const_lbl(c, target_lbl));
}

static bool is_scalar_ty(const sgcc_type_t *ty) {
    return !ty || (ty->kind != TY_ARRAY && ty->kind != TY_FUNC &&
                   ty->kind != TY_STRUCT && ty->kind != TY_UNION);
}

static void emit_local_ptr(agc_cg_t *c, const sgcc_obj_t *v) {
    int delta = -(v->offset - 1);
    emit(c, OP_CA(R_FP));
    if (delta != 0) emit_fixup(c, 060000u, const_lbl(c, delta));
    emit_ts(c, R_PTR);
}

static uint16_t get_ram_global_addr(agc_cg_t *c, const sgcc_obj_t *v) {
    if (!v || v->is_local || v->is_func) return 0;
    agc_sym_t *s = find_sym_by_obj(c, v);
    if (!s && v->name) s = find_sym_by_name(c, v->name, false);
    return s ? s->ram_addr : 0;
}

static void gen_expr(agc_cg_t *c, const sgcc_node_t *n);
static void gen_stmt(agc_cg_t *c, const sgcc_node_t *n);
static void gen_branch_if_false(agc_cg_t *c, const sgcc_node_t *n, int l_false);
static void gen_branch_if_true(agc_cg_t *c, const sgcc_node_t *n, int l_true);

/* Emit lvalue address into A */
static void gen_addr(agc_cg_t *c, const sgcc_node_t *n) {
    if (!n) { emit(c, OP_CA(AGC_REG_ZERO)); return; }
    switch (n->kind) {
    case ND_STR:
    case ND_VAR: {
        const sgcc_obj_t *v = n->var;
        if (!v) { cg_err(c, n->line, "null variable"); return; }
        if (v->is_local) {
            /* &local = FP - (v->offset - 1) (01000..01377, never overflows) */
            int delta = -(v->offset - 1);
            emit(c, OP_CA(R_FP));
            if (delta != 0) {
                emit_fixup(c, 060000u, const_lbl(c, delta));
            }
        } else {
            agc_sym_t *s = find_sym_by_obj(c, v);
            if (!s && v->name) s = find_sym_by_name(c, v->name, v->is_func);
            if (!s) {
                cg_err(c, n->line, "undefined symbol '%s'", v->name ? v->name : "?");
                return;
            }
            if (s->ram_addr) {
                emit_load_const(c, (int32_t)s->ram_addr);
            } else {
                emit_load_rom_lbl_addr(c, s->lbl);
            }
        }
        return;
    }
    case ND_DEREF:
        gen_expr(c, n->lhs);
        return;
    case ND_MEMBER:
        gen_addr(c, n->lhs);
        if (n->member && n->member->offset != 0) {
            emit_fixup(c, 060000u, const_lbl(c, n->member->offset));
        }
        return;
    case ND_COMMA:
        gen_expr(c, n->lhs);
        gen_addr(c, n->rhs);
        return;
    case ND_STMT_EXPR: /* 複合リテラルのメンバー ((struct S){ 1, 2 }).x */
        for (const sgcc_node_t *s = n->body; s; s = s->next) {
            if (!s->next && s->kind == ND_EXPR_STMT) gen_addr(c, s->lhs);
            else gen_stmt(c, s);
        }
        return;
    case ND_CALL:
    case ND_ASSIGN:
    case ND_COND: /* 構造体の値は番地で持つ（呼び出しの分は keep_struct_result） */
        if (n->ty && (n->ty->kind == TY_STRUCT || n->ty->kind == TY_UNION)) {
            gen_expr(c, n);
            return;
        }
        /* fall through */
    default:
        cg_err(c, n->line, "not an lvalue (kind=%d)", (int)n->kind);
        return;
    }
}

static bool lvalue_in_ram(agc_cg_t *c, const sgcc_node_t *n);

/* ポインタの式が、必ず RAM を指すと分かるか（分からなければ偽） */
static bool pointer_in_ram(agc_cg_t *c, const sgcc_node_t *n) {
    if (!n) return false;
    switch (n->kind) {
    case ND_ADDR: return lvalue_in_ram(c, n->lhs);
    case ND_ADD:  return pointer_in_ram(c, n->lhs) || pointer_in_ram(c, n->rhs);
    case ND_SUB:
    case ND_CAST: return pointer_in_ram(c, n->lhs);
    case ND_VAR:
    case ND_MEMBER:
    case ND_DEREF:
        return n->ty && n->ty->kind == TY_ARRAY && lvalue_in_ram(c, n);
    default: return false;
    }
}

static bool lvalue_in_ram(agc_cg_t *c, const sgcc_node_t *n) {
    if (!n) return false;
    switch (n->kind) {
    case ND_VAR:    return n->var && (n->var->is_local || get_ram_global_addr(c, n->var) != 0u);
    case ND_DEREF:  return pointer_in_ram(c, n->lhs);
    case ND_MEMBER: return lvalue_in_ram(c, n->lhs);
    default:        return false;
    }
}

/* Load value from address in A into A (ram: the address is known to be in erasable) */
static void emit_load_indirect(agc_cg_t *c, const sgcc_type_t *ty, bool ram) {
    if (!is_scalar_ty(ty)) return;
    emit_load_a(c, ram);
}

/* 構造体を写す。R_T1 の番地から R_T2 の番地へ nwords 語。写した先の番地が A に残る */
static void emit_copy_words(agc_cg_t *c, int nwords) {
    if (nwords >= 3) { /* 語ごとに並べるより memcpy の部品のほうが小さい */
        emit(c, OP_CA(R_T1));
        emit_ts(c, R_ARG0 + 1u);
        emit(c, OP_CA(R_T2));
        emit_ts(c, R_ARG0);
        emit_load_const(c, nwords);
        emit_ts(c, R_ARG0 + 2u);
        c->need_memcpy = true;
        emit_fixup(c, 000000u, c->lbl_memcpy);
        return;
    }
    for (int i = 0; i < nwords; i++) {
        emit(c, OP_CA(R_T1));
        if (i > 0) emit_fixup(c, 060000u, const_lbl(c, i));
        emit_load_a(c, false);
        emit_ts(c, R_T0);

        emit(c, OP_CA(R_T2));
        if (i > 0) emit_fixup(c, 060000u, const_lbl(c, i));
        emit_ts(c, R_PTR);
        emit(c, OP_CA(R_T0));
        emit(c, OP_INDEX(R_PTR));
        emit(c, OP_TS(0000u));
    }
    emit(c, OP_CA(R_T2));
}

/* Store value in A to address popped from stack (or R_PTR); leaves value in A */
static void emit_store_indirect(agc_cg_t *c, const sgcc_type_t *ty) {
    if (ty && (ty->kind == TY_STRUCT || ty->kind == TY_UNION)) {
        emit_ts(c, R_T1); /* src */
        emit_pop(c);
        emit_ts(c, R_T2); /* dst */
        emit_copy_words(c, ty->size > 0 ? ty->size : 1);
        return;
    }
    emit_ts(c, R_T0);
    emit_pop(c);
    emit_ts(c, R_PTR);
    emit(c, OP_CA(R_T0));
    emit(c, OP_INDEX(R_PTR));
    emit(c, OP_TS(0000u));
    emit(c, OP_CA(R_T0));
}

/* Check if AST node is a compile-time integer constant */

static bool is_agc_builtin_name(const char *fn) {
    if (!fn) return false;
    return strcmp(fn, "putchar") == 0 || strcmp(fn, "agc_telem1") == 0 ||
           strcmp(fn, "agc_telem2") == 0 || strcmp(fn, "agc_dsky_out") == 0 ||
           strcmp(fn, "agc_dsky_ind") == 0 || strcmp(fn, "exit") == 0 ||
           strcmp(fn, "_Exit") == 0 || strcmp(fn, "agc_halt") == 0 ||
           strcmp(fn, "abort") == 0 || strcmp(fn, "putint") == 0 ||
           strcmp(fn, "__agc_heap_base") == 0 || strcmp(fn, "__agc_heap_limit") == 0 ||
           strcmp(fn, "agc_time1") == 0 || strcmp(fn, "agc_time2") == 0 ||
           strcmp(fn, "__sgcc_va_start") == 0 || strcmp(fn, "setjmp") == 0 ||
           strcmp(fn, "longjmp") == 0 || strcmp(fn, "agc_relint") == 0 ||
           strcmp(fn, "agc_inhint") == 0 || strcmp(fn, "agc_in") == 0 ||
           strcmp(fn, "agc_out") == 0 || strcmp(fn, "getchar") == 0 ||
           strcmp(fn, "puts") == 0 || strcmp(fn, "printf") == 0 ||
           strcmp(fn, "memset") == 0 || strcmp(fn, "memcpy") == 0 ||
           strcmp(fn, "strlen") == 0 || strcmp(fn, "strcpy") == 0 ||
           strcmp(fn, "strcmp") == 0;
}

static const sgcc_greloc_t *find_greloc(const sgcc_obj_t *g, int byte_off);
static bool try_emit_builtin_call(agc_cg_t *c, const sgcc_node_t *n);

/* 符号なしの整数の型（値は 14 ビットで、語の符号のビットはいつも 0）か */
static bool is_uns_ty(const sgcc_type_t *t) {
    return t && sgcc_ty_is_int(t) && t->is_unsigned && t->kind != TY_BOOL;
}

/* 符号なしのまま計算する型か（unsigned char は int に上がってから計算する） */
static bool is_uint_op(const sgcc_type_t *t) {
    return is_uns_ty(t) && t->kind != TY_CHAR;
}

/* 負（と -0）にならないと分かる整数の式か */
static bool never_negative(const sgcc_node_t *n) {
    if (!n || !n->ty || !sgcc_ty_is_int(n->ty)) return false;
    if (n->ty->is_unsigned || n->ty->kind == TY_BOOL) return true;
    switch (n->kind) {
    case ND_NUM:
        return n->ival >= 0;
    case ND_EQ: case ND_NE: case ND_LT: case ND_LE:
    case ND_LOGNOT: case ND_LOGAND: case ND_LOGOR:
        return true;
    case ND_BITAND:
        return never_negative(n->lhs) || never_negative(n->rhs);
    case ND_ADD: case ND_MUL: case ND_DIV: case ND_BITOR: case ND_BITXOR:
        return never_negative(n->lhs) && never_negative(n->rhs);
    case ND_MOD: case ND_SHL: case ND_SHR: case ND_CAST:
        return never_negative(n->lhs);
    case ND_COND:
        return never_negative(n->then_br) && never_negative(n->else_br);
    default:
        return false;
    }
}

/* char も 1 語なので、memset の値は 8 ビットに丸めない（memset(p, -1, n) で int も char も -1 になる）。
   書く先が unsigned char のときだけ、代入と同じに 0〜255 へ直す。t[0] に直した呼び出しの写しを作る */
static const sgcc_node_t *memset_as_uchar(const sgcc_node_t *n, const char *fn, sgcc_node_t t[3]) {
    if (strcmp(fn, "memset") != 0 || !n->args || !n->args->next) return n;
    const sgcc_node_t *d = n->args;
    while (d->kind == ND_CAST && d->lhs && sgcc_ty_is_ptr_like(d->ty) && sgcc_ty_is_ptr_like(d->lhs->ty)) d = d->lhs;
    sgcc_type_t *e = d->ty ? d->ty->base : NULL;
    while (e && e->kind == TY_ARRAY) e = e->base;
    if (!e || e->kind != TY_CHAR || !e->is_unsigned) return n;
    t[0] = *n;
    t[1] = *n->args;
    t[2] = *n->args->next;
    t[0].args = &t[1];
    t[1].next = &t[2];
    t[2].kind = ND_CAST;
    t[2].ty = e;
    t[2].lhs = n->args->next;
    t[2].rhs = NULL;
    return &t[0];
}

/* ~x の形の式か。値でなくビットの並びを使うつもりで書かれている */
static const sgcc_node_t *as_bitnot(const sgcc_node_t *n) {
    while (n && n->kind == ND_CAST && n->ty && n->lhs && n->lhs->ty && !is_uns_ty(n->ty) &&
           sgcc_ty_is_int(n->ty) && n->ty->kind != TY_BOOL && sgcc_ty_is_int(n->lhs->ty)) n = n->lhs;
    return n && n->kind == ND_BITNOT && !is_uint_op(n->ty) ? n : NULL;
}

/* 整数の値 v を ty の値にする（符号なしなら 2 の冪で割った余り） */
static int32_t conv_const(const sgcc_type_t *ty, int32_t v) {
    if (ty && ty->kind == TY_BOOL) return v != 0;
    if (!is_uns_ty(ty)) return v;
    return v & (ty->kind == TY_CHAR ? 0xFF : 037777);
}

/* 15 ビットの 1 語に書ける定数か。16384〜32767 は、語の並び（040000 など）を書いたものとみなす */
static bool fits_word(int64_t v) {
    return v >= -037777 && v <= 077777;
}

/* 1 語で表せない型か */
static bool is_wide_ty(const sgcc_type_t *t) {
    return t && (t->kind == TY_FLOAT || t->kind == TY_DOUBLE || t->kind == TY_COMPLEX || t->kind == TY_LLONG);
}

/* 1 語で表せない型と定数は、黙って違う答えにせず断る */
static bool refuse_wide(agc_cg_t *c, const sgcc_node_t *n) {
    if (n->kind == ND_NUM && sgcc_ty_is_int(n->ty) &&
        (is_wide_ty(n->ty) || !n->ty->is_unsigned) && !fits_word(n->ival)) {
        cg_err(c, n->line, "constant %lld does not fit in a 15-bit word", (long long)n->ival);
        return true;
    }
    if (is_wide_ty(n->ty)) {
        cg_err(c, n->line, n->ty->kind == TY_LLONG
                   ? "long long is not supported (int and long are one 15-bit word)"
                   : "floating point is not supported");
        return true;
    }
    return false;
}

/* 大域変数の初期値（1 語）を、その型の値にする */
static int32_t init_const(agc_cg_t *c, const sgcc_obj_t *g, const sgcc_type_t *ty, int32_t v) {
    if (v != 0 && (is_wide_ty(ty) || (sgcc_ty_is_int(ty) && !ty->is_unsigned && ty->kind != TY_BOOL && !fits_word(v)))) {
        cg_err(c, 0, "the initial value of '%s' does not fit in a 15-bit word", g->name ? g->name : "?");
    }
    return conv_const(ty, v);
}

static bool const_num_raw(const sgcc_node_t *n, int32_t *out) {
    if (!n) return false;
    if (n->kind == ND_NUM) {
        if (out) *out = (int32_t)n->ival;
        return true;
    }
    if (n->kind == ND_CAST && n->lhs && n->lhs->kind == ND_NUM) {
        if (out) *out = conv_const(n->ty, (int32_t)n->lhs->ival);
        return true;
    }
    return false;
}

/* 計算にそのまま使える定数か */
static bool is_const_num(const sgcc_node_t *n, int32_t *out) {
    int32_t v = 0;
    if (!const_num_raw(n, &v) || is_wide_ty(n->ty) || !fits_word(v)) return false;
    if (out) *out = v;
    return true;
}

/* ビット演算の相手になる定数の、語の並びか。uop = 符号なしの演算（-8 は 16376 になる）。
 * ~7 は、どちらでも 2 の補数の機械と同じ並び */
static bool const_pattern(const sgcc_node_t *n, bool uop, uint16_t *w) {
    int32_t k = 0;
    if (const_num_raw(n, &k)) {
        *w = agc_i15(uop ? k & 037777 : k);
        return true;
    }
    const sgcc_node_t *b = as_bitnot(n);
    if (!b && n && n->kind == ND_BITNOT) b = n;
    if (!b || !const_num_raw(b->lhs, &k)) return false;
    *w = (uint16_t)(~agc_i15(k) & (uop ? 037777u : 077777u));
    return true;
}

/* 負の値かもしれない A を、14 ビットの符号なしの値にする */
static void emit_to_uint(agc_cg_t *c) {
    c->need_tou = true;
    emit_fixup(c, 000000u, c->lbl_tou);
}

/* A を 0 か 1 に */
static void emit_to_bool(agc_cg_t *c) {
    const int l_zero = new_lbl(c), l_end = new_lbl(c);
    emit(c, OP_EXTEND);
    emit_fixup(c, 010000u, l_zero);
    emit_load_const(c, 1);
    emit_fixup(c, 010000u, l_end);
    bind_lbl(c, l_zero);
    emit(c, OP_CA(AGC_REG_ZERO));
    bind_lbl(c, l_end);
}

/* 0 か 1 にしかならない式か */
static bool is_truth(const sgcc_node_t *n) {
    switch (n->kind) {
    case ND_EQ: case ND_NE: case ND_LT: case ND_LE:
    case ND_LOGNOT: case ND_LOGAND: case ND_LOGOR:
        return true;
    default:
        return n->ty->kind == TY_BOOL;
    }
}

/* 式 n の値（A）を ty に変える。変わるのは符号なしの型と _Bool。signed char は 1 語のまま使う */
static void emit_conv(agc_cg_t *c, const sgcc_node_t *n, const sgcc_type_t *ty) {
    if (n && n->ty && ty && ty->kind == TY_BOOL && !is_truth(n)) {
        emit_to_bool(c);
        return;
    }
    if (!n || !n->ty || !is_uns_ty(ty)) return;
    const bool byte = ty->kind == TY_CHAR;
    if (sgcc_ty_is_int(n->ty)) {
        if (n->ty->kind == TY_BOOL || (byte && is_uns_ty(n->ty) && n->ty->kind == TY_CHAR)) return;
        if (n->kind == ND_NUM && conv_const(ty, (int32_t)n->ival) == n->ival) return;
        if (as_bitnot(n)) {
            if (!byte) emit_fixup(c, 070000u, const_lbl(c, 037777));
        } else if (!never_negative(n)) {
            emit_to_uint(c);
        }
    }
    if (byte) emit_fixup(c, 070000u, const_lbl(c, 0xFF));
}

#include "target_agc_ext.inc"

/* 構造体を返す関数は、値の番地を A で返す。それが関数の中の変数なら、戻ったあとは
 * スタックの使い終わった所にあり、次に積むまでしか残らない。すぐ写されない値は、
 * 呼んだ側の自分の場所へ先に写す（場所は x_find_tmps が決める） */
static void keep_struct_result(agc_cg_t *c, const sgcc_node_t *n) {
    if (!is_struct_ty(n->ty)) return;
    for (int i = 0; i < c->n_xtmps; i++) {
        if (c->xtmps[i].node != n) continue;
        emit_ts(c, R_T1);
        emit(c, OP_CA(R_FP));
        if (c->xtmps[i].delta != 0) emit_fixup(c, 060000u, const_lbl(c, c->xtmps[i].delta));
        emit_ts(c, R_T2);
        emit_copy_words(c, n->ty->size);
        return;
    }
}

static const sgcc_type_t *arg_ty(const sgcc_type_t *fty, const sgcc_node_t *arg, int i) {
    return (fty && fty->has_proto && i < fty->n_params && fty->param_tys[i]) ? fty->param_tys[i] : arg->ty;
}

static void emit_eval_args_to_regs(agc_cg_t *c, const sgcc_type_t *fty,
                                   const sgcc_node_t *const *args, int nargs) {
    if (nargs == 1) {
        gen_as(c, args[0], arg_ty(fty, args[0], 0));
        emit_ts(c, R_ARG0);
        return;
    }
    for (int i = 0; i < nargs; i++) {
        gen_as(c, args[i], arg_ty(fty, args[i], i));
        emit_push(c);
    }
    for (int i = nargs - 1; i >= 0; i--) {
        emit_pop(c);
        emit_ts(c, (uint16_t)(R_ARG0 + (uint16_t)i));
    }
}

static bool try_emit_builtin_call(agc_cg_t *c, const sgcc_node_t *n) {
    const char *fn = n->func_name;
    if (!fn && n->lhs && n->lhs->kind == ND_VAR && n->lhs->var) {
        fn = n->lhs->var->name;
    }
    if (!fn) return false;

    /* Count arguments */
    const sgcc_node_t *args[R_MAX_ARGS];
    int nargs = 0;
    for (const sgcc_node_t *a = n->args; a && nargs < R_MAX_ARGS; a = a->next) {
        args[nargs++] = a;
    }

    if (strcmp(fn, "putchar") == 0 || strcmp(fn, "agc_telem1") == 0) {
        if (nargs >= 1) gen_expr(c, args[0]);
        else emit(c, OP_CA(AGC_REG_ZERO));
        emit_ts(c, R_T0);
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_DNTM1));
        emit(c, OP_CA(R_T0));
        return true;
    }
    if (strcmp(fn, "agc_telem2") == 0) {
        if (nargs >= 1) gen_expr(c, args[0]);
        else emit(c, OP_CA(AGC_REG_ZERO));
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_DNTM2));
        return true;
    }
    if (strcmp(fn, "agc_dsky_out") == 0) {
        if (nargs >= 1) gen_expr(c, args[0]);
        else emit(c, OP_CA(AGC_REG_ZERO));
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_DSKYOUT));
        return true;
    }
    if (strcmp(fn, "agc_dsky_ind") == 0) {
        if (nargs >= 1) gen_expr(c, args[0]);
        else emit(c, OP_CA(AGC_REG_ZERO));
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_DSKYIND));
        return true;
    }
    if (strcmp(fn, "exit") == 0 || strcmp(fn, "_Exit") == 0 || strcmp(fn, "agc_halt") == 0) {
        if (nargs >= 1) gen_expr(c, args[0]);
        else emit(c, OP_CA(AGC_REG_ZERO));
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_EMUHALT));
        return true;
    }
    if (strcmp(fn, "abort") == 0) {
        emit_load_const(c, 134);
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_EMUHALT));
        return true;
    }
    if (strcmp(fn, "putint") == 0) {
        if (nargs >= 1) gen_expr(c, args[0]);
        else emit(c, OP_CA(AGC_REG_ZERO));
        emit_ts(c, R_T1);
        c->need_putdec = true;
        emit_fixup(c, 000000u, c->lbl_putdec);
        emit(c, OP_CA(AGC_REG_ZERO));
        return true;
    }
    if (strcmp(fn, "__agc_heap_base") == 0) {
        emit_load_const(c, (int32_t)c->ram_next);
        return true;
    }
    if (strcmp(fn, "__agc_heap_limit") == 0) {
        emit_load_const(c, (int32_t)AGC_RAM_GLOB_LIMIT);
        return true;
    }
    if (strcmp(fn, "agc_time1") == 0) {
        emit(c, OP_CA(AGC_REG_TIME1));
        return true;
    }
    if (strcmp(fn, "agc_time2") == 0) {
        emit(c, OP_CA(AGC_REG_TIME2));
        return true;
    }
    if (strcmp(fn, "__sgcc_va_start") == 0) {
        emit(c, OP_CA(R_FP));
        if (c->cur_va_delta != 0) {
            emit_fixup(c, 060000u, const_lbl(c, c->cur_va_delta));
        }
        return true;
    }
    if (strcmp(fn, "setjmp") == 0) {
        if (nargs >= 1) gen_expr(c, args[0]);
        else emit(c, OP_CA(AGC_REG_ZERO));
        emit_ts(c, R_ARG0);
        c->need_setjmp = true;
        emit_fixup(c, 000000u, c->lbl_setjmp);
        return true;
    }
    if (strcmp(fn, "longjmp") == 0) {
        if (nargs >= 1) gen_expr(c, args[0]);
        else emit(c, OP_CA(AGC_REG_ZERO));
        emit_push(c);
        if (nargs >= 2) gen_expr(c, args[1]);
        else emit_load_const(c, 1);
        emit_ts(c, (R_ARG0 + 1u));
        emit_pop(c);
        emit_ts(c, R_ARG0);
        c->need_longjmp = true;
        emit_fixup(c, 000000u, c->lbl_longjmp);
        return true;
    }
    if (strcmp(fn, "agc_relint") == 0) {
        emit(c, OP_RELINT);
        emit(c, OP_CA(AGC_REG_ZERO));
        return true;
    }
    if (strcmp(fn, "agc_inhint") == 0) {
        emit(c, OP_INHINT);
        emit(c, OP_CA(AGC_REG_ZERO));
        return true;
    }
    if (strcmp(fn, "agc_in") == 0 && nargs >= 1) {
        int32_t ch = 0;
        if (!is_const_num(args[0], &ch)) {
            cg_err(c, n->line, "agc_in() requires constant channel number");
            return true;
        }
        emit(c, OP_EXTEND);
        emit(c, EXT_READ((uint16_t)ch));
        return true;
    }
    if (strcmp(fn, "agc_out") == 0 && nargs >= 2) {
        int32_t ch = 0;
        if (!is_const_num(args[0], &ch)) {
            cg_err(c, n->line, "agc_out() requires constant channel number");
            return true;
        }
        gen_expr(c, args[1]);
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE((uint16_t)ch));
        return true;
    }
    if (strcmp(fn, "getchar") == 0) {
        emit(c, OP_EXTEND);
        emit(c, EXT_READ(AGC_CH_MNKEYIN));
        return true;
    }
    if (strcmp(fn, "puts") == 0) {
        if (nargs >= 1) gen_expr(c, args[0]);
        else emit(c, OP_CA(AGC_REG_ZERO));
        emit_ts(c, R_ARG0);
        c->need_puts = true;
        c->need_putstr = true;
        emit_fixup(c, 000000u, c->lbl_puts);
        return true;
    }
    if (strcmp(fn, "printf") == 0) {
        emit_eval_args_to_regs(c, NULL, args, nargs);
        c->need_printf = true;
        c->need_putstr = true;
        c->need_putdec = true;
        c->need_putoct = true;
        c->need_puthex = true;
        emit_fixup(c, 000000u, c->lbl_printf);
        return true;
    }
    if (strcmp(fn, "memset") == 0 && nargs >= 3) {
        sgcc_node_t t[3];
        if (memset_as_uchar(n, fn, t) != n) args[1] = &t[2];
        emit_eval_args_to_regs(c, NULL, args, 3);
        c->need_memset = true;
        emit_fixup(c, 000000u, c->lbl_memset);
        return true;
    }
    if (strcmp(fn, "memcpy") == 0 && nargs >= 3) {
        emit_eval_args_to_regs(c, NULL, args, 3);
        c->need_memcpy = true;
        emit_fixup(c, 000000u, c->lbl_memcpy);
        return true;
    }
    if (strcmp(fn, "strlen") == 0 && nargs >= 1) {
        emit_eval_args_to_regs(c, NULL, args, 1);
        c->need_strlen = true;
        emit_fixup(c, 000000u, c->lbl_strlen);
        return true;
    }
    if (strcmp(fn, "strcpy") == 0 && nargs >= 2) {
        emit_eval_args_to_regs(c, NULL, args, 2);
        c->need_strcpy = true;
        emit_fixup(c, 000000u, c->lbl_strcpy);
        return true;
    }
    if (strcmp(fn, "strcmp") == 0 && nargs >= 2) {
        emit_eval_args_to_regs(c, NULL, args, 2);
        c->need_strcmp = true;
        emit_fixup(c, 000000u, c->lbl_strcmp);
        return true;
    }
    return false;
}

/* 2 つの整数の式を R_LHS と R_RHS に。ty が NULL でなければ、どちらもその型にする */
static void gen_operands(agc_cg_t *c, const sgcc_node_t *lhs, const sgcc_node_t *rhs,
                         const sgcc_type_t *ty) {
    gen_as(c, lhs, ty ? ty : lhs->ty);
    if (c->ext && x_leaf(c, rhs)) { /* 右が変数や定数なら、積まなくてよい */
        emit_ts(c, R_LHS);
        gen_as(c, rhs, ty ? ty : rhs->ty);
        emit_ts(c, R_RHS);
        return;
    }
    emit_push(c);
    gen_as(c, rhs, ty ? ty : rhs->ty);
    emit_ts(c, R_RHS);
    emit_pop(c);
    emit_ts(c, R_LHS);
}

static void emit_cmp_diff(agc_cg_t *c, const sgcc_node_t *lhs, const sgcc_node_t *rhs) {
    int32_t k = 0;
    if (c->ext && (wide_ty(c, lhs->ty) || wide_ty(c, rhs->ty))) {
        x_cmp_diff(c, lhs, rhs);
        return;
    }
    const sgcc_type_t *ty = is_uint_op(lhs->ty) ? lhs->ty : is_uint_op(rhs->ty) ? rhs->ty : NULL;
    if (is_const_num(rhs, &k)) {
        gen_as(c, lhs, ty ? ty : lhs->ty);
        k = conv_const(ty, k);
        if (k != 0) {
            emit_fixup(c, 060000u, const_lbl(c, -k));
            emit_ts_safe(c, R_T0);
        } else {
            emit_ts(c, R_T0);
        }
        return;
    }
    gen_operands(c, lhs, rhs, ty);
    emit(c, OP_CS(R_RHS));
    emit(c, OP_AD(R_LHS));
    emit_ts_safe(c, R_T0);
}

static void gen_branch_if_true(agc_cg_t *c, const sgcc_node_t *n, int l_true) {
    if (!n || c->err) return;
    switch (n->kind) {
    case ND_LOGNOT:
        gen_branch_if_false(c, n->lhs, l_true);
        return;
    case ND_LOGOR:
        gen_branch_if_true(c, n->lhs, l_true);
        gen_branch_if_true(c, n->rhs, l_true);
        return;
    case ND_LOGAND: {
        int l_skip = new_lbl(c);
        gen_branch_if_false(c, n->lhs, l_skip);
        gen_branch_if_true(c, n->rhs, l_true);
        bind_lbl(c, l_skip);
        return;
    }
    case ND_EQ:
        emit_cmp_diff(c, n->lhs, n->rhs);
        emit(c, OP_CA(R_T0));
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_true);
        return;
    case ND_NE: {
        int l_skip = new_lbl(c);
        emit_cmp_diff(c, n->lhs, n->rhs);
        emit(c, OP_CA(R_T0));
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_skip);
        emit_fixup(c, 010000u, l_true);
        bind_lbl(c, l_skip);
        return;
    }
    case ND_LT:
    case ND_LE: {
        int l_skip = new_lbl(c);
        int l_zero = (n->kind == ND_LE) ? l_true : l_skip;
        emit_cmp_diff(c, n->lhs, n->rhs);
        emit(c, OP_CCS(R_T0));
        emit_fixup(c, 010000u, l_skip);
        emit_fixup(c, 010000u, l_zero);
        emit_fixup(c, 010000u, l_true);
        emit_fixup(c, 010000u, l_zero);
        bind_lbl(c, l_skip);
        return;
    }
    default: {
        int l_skip = new_lbl(c);
        gen_cond_value(c, n);
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_skip);
        emit_fixup(c, 010000u, l_true);
        bind_lbl(c, l_skip);
        return;
    }
    }
}

static void gen_branch_if_false(agc_cg_t *c, const sgcc_node_t *n, int l_false) {
    if (!n || c->err) return;
    switch (n->kind) {
    case ND_LOGNOT:
        gen_branch_if_true(c, n->lhs, l_false);
        return;
    case ND_LOGAND:
        gen_branch_if_false(c, n->lhs, l_false);
        gen_branch_if_false(c, n->rhs, l_false);
        return;
    case ND_LOGOR: {
        int l_keep = new_lbl(c);
        gen_branch_if_true(c, n->lhs, l_keep);
        gen_branch_if_false(c, n->rhs, l_false);
        bind_lbl(c, l_keep);
        return;
    }
    case ND_EQ: {
        int l_keep = new_lbl(c);
        emit_cmp_diff(c, n->lhs, n->rhs);
        emit(c, OP_CA(R_T0));
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_keep);
        emit_fixup(c, 010000u, l_false);
        bind_lbl(c, l_keep);
        return;
    }
    case ND_NE:
        emit_cmp_diff(c, n->lhs, n->rhs);
        emit(c, OP_CA(R_T0));
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_false);
        return;
    case ND_LT:
    case ND_LE: {
        int l_keep = new_lbl(c);
        int l_zero = (n->kind == ND_LE) ? l_keep : l_false;
        emit_cmp_diff(c, n->lhs, n->rhs);
        emit(c, OP_CCS(R_T0));
        emit_fixup(c, 010000u, l_false);
        emit_fixup(c, 010000u, l_zero);
        emit_fixup(c, 010000u, l_keep);
        emit_fixup(c, 010000u, l_zero);
        bind_lbl(c, l_keep);
        return;
    }
    default:
        gen_cond_value(c, n);
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_false);
        return;
    }
}

static void gen_expr(agc_cg_t *c, const sgcc_node_t *n) {
    if (!n || c->err || refuse_wide(c, n)) { emit(c, OP_CA(AGC_REG_ZERO)); return; }
    if (c->ext && xgen_expr(c, n)) return;

    switch (n->kind) {
    case ND_NUM:
        emit_load_const(c, (int32_t)n->ival);
        return;

    case ND_STR:
        gen_addr(c, n);
        return;

    case ND_VAR:
        if (n->var && is_scalar_ty(n->ty)) {
            if (n->var->is_local) {
                emit_local_ptr(c, n->var);
                emit(c, OP_INDEX(R_PTR));
                emit(c, OP_CA(0000u));
                return;
            }
            uint16_t raddr = get_ram_global_addr(c, n->var);
            if (raddr) {
                emit(c, OP_CA(raddr));
                return;
            }
        }
        gen_addr(c, n);
        emit_load_indirect(c, n->ty, lvalue_in_ram(c, n));
        return;

    case ND_ADDR:
        gen_addr(c, n->lhs);
        return;

    case ND_DEREF:
        gen_expr(c, n->lhs);
        emit_load_indirect(c, n->ty, lvalue_in_ram(c, n));
        return;

    case ND_MEMBER:
        gen_addr(c, n);
        emit_load_indirect(c, n->ty, lvalue_in_ram(c, n));
        return;

    case ND_ASSIGN:
        if (is_scalar_ty(n->ty) && n->lhs && n->lhs->kind == ND_VAR && n->lhs->var) {
            if (n->lhs->var->is_local) {
                gen_as(c, n->rhs, n->ty);
                emit_ts(c, R_T0);
                emit_local_ptr(c, n->lhs->var);
                emit(c, OP_CA(R_T0));
                emit(c, OP_INDEX(R_PTR));
                emit(c, OP_TS(0000u));
                emit(c, OP_CA(R_T0));
                return;
            }
            uint16_t raddr = get_ram_global_addr(c, n->lhs->var);
            if (raddr) {
                gen_as(c, n->rhs, n->ty);
                emit_ts(c, raddr);
                return;
            }
        }
        if (is_scalar_ty(n->ty) && n->lhs && n->lhs->kind == ND_DEREF) {
            int32_t kv = 0;
            if (is_const_num(n->rhs, &kv)) {
                gen_expr(c, n->lhs->lhs);
                emit_ts(c, R_PTR);
                emit_load_const(c, conv_const(n->ty, kv));
                emit(c, OP_INDEX(R_PTR));
                emit(c, OP_TS(0000u));
                return;
            }
        }
        gen_addr(c, n->lhs);
        emit_push(c);
        gen_as(c, n->rhs, n->ty);
        emit_store_indirect(c, n->ty);
        return;

    case ND_COMMA:
        gen_expr(c, n->lhs);
        gen_expr(c, n->rhs);
        return;

    case ND_STMT_EXPR:
        for (const sgcc_node_t *s = n->body; s; s = s->next) {
            if (!s->next && s->kind == ND_EXPR_STMT) {
                gen_expr(c, s->lhs);
            } else {
                gen_stmt(c, s);
            }
        }
        return;

    case ND_CAST:
        gen_as(c, n->lhs, n->ty);
        return;

    case ND_NEG:
        gen_expr(c, n->lhs);
        c->need_canon = true;
        emit_fixup(c, 000000u, c->lbl_neg);
        if (is_uint_op(n->ty)) emit_to_uint(c);
        return;

    case ND_BITNOT: {
        uint16_t w = 0;
        if (const_pattern(n, is_uint_op(n->ty), &w)) {
            emit_fixup(c, 030000u, const_lbl_w15(c, w));
            return;
        }
        gen_expr(c, n->lhs);
        emit_ts(c, R_T0);
        emit(c, OP_CS(R_T0));
        if (is_uint_op(n->ty)) emit_fixup(c, 070000u, const_lbl(c, 037777));
        return;
    }

    case ND_LOGNOT: {
        int l_zero = new_lbl(c), l_end = new_lbl(c);
        gen_cond_value(c, n->lhs);
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_zero);
        emit(c, OP_CA(AGC_REG_ZERO));
        emit_fixup(c, 010000u, l_end);
        bind_lbl(c, l_zero);
        emit_load_const(c, 1);
        bind_lbl(c, l_end);
        return;
    }

    case ND_LOGAND: {
        int l_false = new_lbl(c), l_end = new_lbl(c);
        gen_branch_if_false(c, n->lhs, l_false);
        gen_branch_if_false(c, n->rhs, l_false);
        emit_load_const(c, 1);
        emit_fixup(c, 010000u, l_end);
        bind_lbl(c, l_false);
        emit(c, OP_CA(AGC_REG_ZERO));
        bind_lbl(c, l_end);
        return;
    }

    case ND_LOGOR: {
        int l_true = new_lbl(c), l_false = new_lbl(c), l_end = new_lbl(c);
        gen_branch_if_true(c, n->lhs, l_true);
        gen_branch_if_false(c, n->rhs, l_false);
        bind_lbl(c, l_true);
        emit_load_const(c, 1);
        emit_fixup(c, 010000u, l_end);
        bind_lbl(c, l_false);
        emit(c, OP_CA(AGC_REG_ZERO));
        bind_lbl(c, l_end);
        return;
    }

    case ND_COND: {
        int l_else = new_lbl(c), l_end = new_lbl(c);
        gen_branch_if_false(c, n->cond, l_else);
        gen_as(c, n->then_br, n->ty);
        emit_fixup(c, 010000u, l_end);
        bind_lbl(c, l_else);
        gen_as(c, n->else_br, n->ty);
        bind_lbl(c, l_end);
        return;
    }

    case ND_CALL: {
        int n_args = 0;
        for (const sgcc_node_t *a = n->args; a; a = a->next) n_args++;
        if (n_args > R_MAX_ARGS) {
            cg_err(c, n->line, "too many arguments in a call to '%s' (at most %d)",
                   n->func_name ? n->func_name : "?", R_MAX_ARGS);
            return;
        }
        if (try_emit_builtin_call(c, n)) return;

        const sgcc_node_t *args[R_MAX_ARGS];
        int nargs = 0;
        for (const sgcc_node_t *a = n->args; a && nargs < R_MAX_ARGS; a = a->next) {
            args[nargs++] = a;
        }
        const sgcc_type_t *fty = x_call_fty(c, n);
        /* Direct or indirect target */
        agc_sym_t *direct = NULL;
        if (n->func_name) {
            direct = find_sym_by_name(c, n->func_name, true);
        } else if (n->lhs && n->lhs->kind == ND_VAR && n->lhs->var && n->lhs->var->is_func) {
            direct = find_sym_by_obj(c, n->lhs->var);
            if (!direct && n->lhs->var->name)
                direct = find_sym_by_name(c, n->lhs->var->name, true);
        }
        if (direct) {
            if (nargs > 0) emit_eval_args_to_regs(c, fty, args, nargs);
            if (c->banked) emit_pair(c, AGC_FIX_FARCALL, direct->lbl);
            else emit_fixup(c, 000000u, direct->lbl);
        } else if (n->lhs) {
            gen_expr(c, n->lhs);
            emit_push(c);
            for (int i = 0; i < nargs; i++) {
                gen_as(c, args[i], arg_ty(fty, args[i], i));
                emit_push(c);
            }
            for (int i = nargs - 1; i >= 0; i--) {
                emit_pop(c);
                emit_ts(c, (uint16_t)(R_ARG0 + (uint16_t)i));
            }
            emit_pop(c);
            if (c->banked) {
                emit_ts(c, R_FADR);
                emit_fixup(c, 000000u, c->lbl_farcall_ind);
            } else {
                emit_ts(c, R_CALLP);
                emit(c, OP_INDEX(R_CALLP));
                emit(c, OP_TC(0000u));
            }
        } else {
            cg_err(c, n->line, "undefined function '%s'", n->func_name ? n->func_name : "?");
        }
        keep_struct_result(c, n);
        return;
    }

    case ND_ADD:
    case ND_SUB:
    case ND_MUL:
    case ND_DIV:
    case ND_MOD:
    case ND_BITAND:
    case ND_BITOR:
    case ND_BITXOR:
    case ND_SHL:
    case ND_SHR:
    case ND_EQ:
    case ND_NE:
    case ND_LT:
    case ND_LE: {
        int32_t k = 0;
        uint16_t w = 0;
        const sgcc_type_t *uty = is_uint_op(n->ty) ? n->ty : NULL;
        const bool nonneg = uty || (n->ty && n->ty->kind == TY_PTR) || never_negative(n);
        if ((n->kind == ND_ADD || n->kind == ND_SUB) && is_const_num(n->rhs, &k)) {
            if (n->kind == ND_SUB) k = -k;
            k = conv_const(uty, k); /* 符号なしの u - 1 は u + 16383 */
            gen_as(c, n->lhs, uty ? uty : n->lhs->ty);
            if (k != 0) {
                emit_fixup(c, 060000u, const_lbl(c, k));
                emit_sum_result(c, nonneg);
            }
            return;
        }
        if (n->kind == ND_BITAND && const_pattern(n->rhs, uty != NULL, &w)) {
            gen_as(c, n->lhs, uty ? uty : n->lhs->ty);
            emit_fixup(c, 070000u, const_lbl_w15(c, w));
            return;
        }
        if (n->kind == ND_EQ || n->kind == ND_NE) {
            int l_zero = new_lbl(c), l_end = new_lbl(c);
            emit_cmp_diff(c, n->lhs, n->rhs);
            emit(c, OP_CA(R_T0));
            emit(c, OP_EXTEND);
            emit_fixup(c, 010000u, l_zero);
            emit_load_const(c, (n->kind == ND_NE) ? 1 : 0);
            emit_fixup(c, 010000u, l_end);
            bind_lbl(c, l_zero);
            emit_load_const(c, (n->kind == ND_EQ) ? 1 : 0);
            bind_lbl(c, l_end);
            return;
        }
        if (n->kind == ND_LT || n->kind == ND_LE) {
            int l_pos = new_lbl(c), l_zero = new_lbl(c), l_neg = new_lbl(c), l_end = new_lbl(c);
            emit_cmp_diff(c, n->lhs, n->rhs);
            emit(c, OP_CCS(R_T0));
            emit_fixup(c, 010000u, l_pos);
            emit_fixup(c, 010000u, l_zero);
            emit_fixup(c, 010000u, l_neg);
            emit_fixup(c, 010000u, l_zero);
            bind_lbl(c, l_pos);
            emit(c, OP_CA(AGC_REG_ZERO));
            emit_fixup(c, 010000u, l_end);
            bind_lbl(c, l_zero);
            emit_load_const(c, (n->kind == ND_LE) ? 1 : 0);
            emit_fixup(c, 010000u, l_end);
            bind_lbl(c, l_neg);
            emit_load_const(c, 1);
            bind_lbl(c, l_end);
            return;
        }

        gen_operands(c, n->lhs, n->rhs,
                     (n->kind == ND_SHL || n->kind == ND_SHR) ? NULL : uty);

        switch (n->kind) {
        case ND_ADD:
            emit(c, OP_CA(R_LHS));
            emit(c, OP_AD(R_RHS));
            emit_sum_result(c, nonneg);
            return;

        case ND_SUB:
            /* 逆に引いて符号を替えると、差が 0 のとき +0 になる */
            emit(c, OP_CS(R_LHS));
            emit(c, OP_AD(R_RHS));
            emit_ts_safe(c, R_T0);
            emit(c, OP_CS(R_T0));
            if (uty) emit_to_uint(c);
            return;

        case ND_MUL:
            emit(c, OP_CA(R_LHS));
            emit(c, OP_EXTEND);
            emit(c, EXT_MP(R_RHS));
            emit(c, OP_CA(AGC_REG_L));
            if (!nonneg) emit_canon(c);
            return;

        case ND_DIV:
            emit(c, OP_CA(R_LHS));
            emit_ts(c, AGC_REG_L);
            emit(c, OP_CA(AGC_REG_ZERO));
            emit(c, OP_EXTEND);
            emit(c, EXT_DV(R_RHS));
            if (!nonneg) emit_canon(c);
            return;

        case ND_MOD:
            emit(c, OP_CA(R_LHS));
            emit_ts(c, AGC_REG_L);
            emit(c, OP_CA(AGC_REG_ZERO));
            emit(c, OP_EXTEND);
            emit(c, EXT_DV(R_RHS));
            emit(c, OP_CA(AGC_REG_L));
            if (!nonneg) emit_canon(c);
            return;

        case ND_BITAND:
            emit(c, OP_CA(R_LHS));
            emit(c, OP_MASK(R_RHS));
            return;

        case ND_BITOR:
            /* a | b = ~((~a) & (~b)) */
            emit(c, OP_CS(R_LHS));
            emit_ts(c, R_T0);
            emit(c, OP_CS(R_RHS));
            emit(c, OP_MASK(R_T0));
            emit_ts(c, R_T0);
            emit(c, OP_CS(R_T0));
            return;

        case ND_BITXOR:
            /* a ^ b = (a | b) & ~(a & b) */
            emit(c, OP_CA(R_LHS));
            emit(c, OP_MASK(R_RHS));
            emit_ts(c, R_T1);
            emit(c, OP_CS(R_T1));
            emit_ts(c, R_T1); /* ~(a & b) */
            emit(c, OP_CS(R_LHS));
            emit_ts(c, R_T0);
            emit(c, OP_CS(R_RHS));
            emit(c, OP_MASK(R_T0));
            emit_ts(c, R_T0);
            emit(c, OP_CS(R_T0));  /* a | b */
            emit(c, OP_MASK(R_T1));
            return;

        case ND_SHL:
            c->need_shl = true;
            emit_fixup(c, 000000u, c->lbl_shl);
            return;

        case ND_SHR:
            c->need_shr = true;
            emit_fixup(c, 000000u, c->lbl_shr);
            return;

        default:
            return;
        }
    }

    default:
        cg_err(c, n->line, "unsupported expression kind %d", (int)n->kind);
        return;
    }
}

static void gen_stmt(agc_cg_t *c, const sgcc_node_t *n) {
    if (!n || c->err) return;
    rom_split_if_full(c);

    switch (n->kind) {
    case ND_BLOCK:
        for (const sgcc_node_t *s = n->body; s; s = s->next) gen_stmt(c, s);
        return;

    case ND_EXPR_STMT:
        if (c->ext && n->lhs && n->lhs->kind == ND_ASSIGN) x_assign(c, n->lhs, false);
        else if (n->lhs) gen_expr(c, n->lhs);
        return;

    case ND_RETURN:
        if (c->ext) {
            x_return(c, n->lhs);
            return;
        }
        if (n->lhs) gen_as(c, n->lhs, c->cur_ret_ty);
        else emit(c, OP_CA(AGC_REG_ZERO));
        emit_fixup(c, 010000u, c->cur_ret_lbl);
        return;

    case ND_IF: {
        int l_else = new_lbl(c), l_end = new_lbl(c);
        gen_branch_if_false(c, n->cond, l_else);
        gen_stmt(c, n->then_br);
        if (n->else_br) {
            emit_fixup(c, 010000u, l_end);
            bind_lbl(c, l_else);
            gen_stmt(c, n->else_br);
            bind_lbl(c, l_end);
        } else {
            bind_lbl(c, l_else);
        }
        return;
    }

    case ND_WHILE: {
        int l_top = new_lbl(c), l_end = new_lbl(c);
        int ob = c->break_lbl, oc = c->cont_lbl;
        c->break_lbl = l_end;
        c->cont_lbl = l_top;
        bind_lbl(c, l_top);
        if (n->cond) {
            gen_branch_if_false(c, n->cond, l_end);
        }
        gen_stmt(c, n->then_br);
        emit_fixup(c, 010000u, l_top);
        bind_lbl(c, l_end);
        c->break_lbl = ob;
        c->cont_lbl = oc;
        return;
    }

    case ND_DO: {
        int l_top = new_lbl(c), l_cont = new_lbl(c), l_end = new_lbl(c);
        int ob = c->break_lbl, oc = c->cont_lbl;
        c->break_lbl = l_end;
        c->cont_lbl = l_cont;
        bind_lbl(c, l_top);
        gen_stmt(c, n->then_br);
        bind_lbl(c, l_cont);
        if (n->cond) {
            gen_branch_if_true(c, n->cond, l_top);
        } else {
            emit_fixup(c, 010000u, l_top);
        }
        bind_lbl(c, l_end);
        c->break_lbl = ob;
        c->cont_lbl = oc;
        return;
    }

    case ND_FOR: {
        int l_top = new_lbl(c), l_cont = new_lbl(c), l_end = new_lbl(c);
        int ob = c->break_lbl, oc = c->cont_lbl;
        c->break_lbl = l_end;
        c->cont_lbl = l_cont;
        if (n->init) gen_stmt(c, n->init);
        bind_lbl(c, l_top);
        if (n->cond) {
            gen_branch_if_false(c, n->cond, l_end);
        }
        gen_stmt(c, n->then_br);
        bind_lbl(c, l_cont);
        if (c->ext && n->inc && n->inc->kind == ND_ASSIGN) x_assign(c, n->inc, false);
        else if (n->inc) gen_expr(c, n->inc);
        emit_fixup(c, 010000u, l_top);
        bind_lbl(c, l_end);
        c->break_lbl = ob;
        c->cont_lbl = oc;
        return;
    }

    case ND_SWITCH: {
        int l_end = new_lbl(c);
        int ob = c->break_lbl;
        int saved_sw = c->n_sw_cases;
        c->break_lbl = l_end;

        gen_expr(c, n->cond);
        emit_ts(c, R_SW);

        for (const sgcc_node_t *cs = n->case_next; cs; cs = cs->case_next) {
            int cl = new_lbl(c);
            add_sw_case(c, cs, cl);
            rom_split_if_full(c); /* 選ぶ値は R_SW にあるので、間で分けてよい */
            emit(c, OP_CS(R_SW));
            emit_fixup(c, 060000u, const_lbl(c, (int32_t)cs->ival));
            emit_ts_safe(c, R_T0);
            emit(c, OP_CA(R_T0));
            emit(c, OP_EXTEND);
            emit_fixup(c, 010000u, cl);
        }
        int def_lbl = n->default_case ? new_lbl(c) : l_end;
        if (n->default_case) {
            add_sw_case(c, n->default_case, def_lbl);
        }
        emit_fixup(c, 010000u, def_lbl);

        gen_stmt(c, n->then_br);

        bind_lbl(c, l_end);
        c->n_sw_cases = saved_sw;
        c->break_lbl = ob;
        return;
    }

    case ND_BREAK:
        if (c->break_lbl < 0) cg_err(c, n->line, "stray break");
        else emit_fixup(c, 010000u, c->break_lbl);
        return;

    case ND_CONTINUE:
        if (c->cont_lbl < 0) cg_err(c, n->line, "stray continue");
        else emit_fixup(c, 010000u, c->cont_lbl);
        return;

    case ND_GOTO:
        if (n->label_name) emit_fixup(c, 010000u, get_fn_label(c, n->label_name));
        return;

    case ND_LABEL:
        if (n->label_name) bind_lbl(c, get_fn_label(c, n->label_name));
        if (n->lhs) gen_stmt(c, n->lhs);
        return;

    case ND_CASE:
    case ND_DEFAULT: {
        int cl = find_sw_case(c, n);
        if (cl >= 0) bind_lbl(c, cl);
        if (n->lhs) gen_stmt(c, n->lhs);
        return;
    }

    default:
        gen_expr(c, n);
        return;
    }
}

/* ---- Runtime Helpers (emitted on demand) ---- */
static void emit_runtime_helpers(agc_cg_t *c) {
    if (c->ext) emit_x_helpers(c);

    /* __rt_push: push A onto descending software stack at R_SP */
    if (c->need_push) {
        bind_lbl(c, c->lbl_push);
        emit_ts(c, R_T0);
        emit(c, OP_INDEX(R_SP));
        emit(c, OP_TS(0000u));
        emit(c, OP_CA(R_SP));
        emit_fixup(c, 060000u, const_lbl(c, -1));
        emit_ts(c, R_SP);
        emit(c, OP_RETURN);
    }

    /* __rt_pop: pop top of software stack into A */
    if (c->need_pop) {
        bind_lbl(c, c->lbl_pop);
        emit(c, OP_INCR(R_SP));
        emit(c, OP_INDEX(R_SP));
        emit(c, OP_CA(0000u));
        emit(c, OP_RETURN);
    }

    /* __rt_shl: R_LHS << R_RHS -> A */
    if (c->need_shl) {
        int l_lp = new_lbl(c), l_done = new_lbl(c);
        bind_lbl(c, c->lbl_shl);
        emit(c, OP_CA(R_RHS));
        emit_ts(c, R_T0);
        bind_lbl(c, l_lp);
        emit(c, OP_CCS(R_T0));
        int l_step = new_lbl(c);
        emit_fixup(c, 010000u, l_step);
        emit_fixup(c, 010000u, l_done);
        emit_fixup(c, 010000u, l_done);
        emit_fixup(c, 010000u, l_done);
        bind_lbl(c, l_step);
        emit_ts(c, R_T0); /* CCS leaves (val - 1) in A! */
        emit(c, OP_CA(R_LHS));
        emit(c, OP_AD(R_LHS));
        emit_ts_safe(c, R_LHS);
        emit_fixup(c, 010000u, l_lp);
        bind_lbl(c, l_done);
        emit(c, OP_CA(R_LHS));
        emit(c, OP_RETURN);
    }

    /* __rt_shr: R_LHS >> R_RHS -> A (arithmetic right shift via SR) */
    if (c->need_shr) {
        int l_lp = new_lbl(c), l_done = new_lbl(c), l_step = new_lbl(c);
        bind_lbl(c, c->lbl_shr);
        emit(c, OP_CA(R_RHS));
        emit_ts(c, R_T0);
        bind_lbl(c, l_lp);
        emit(c, OP_CCS(R_T0));
        emit_fixup(c, 010000u, l_step);
        emit_fixup(c, 010000u, l_done);
        emit_fixup(c, 010000u, l_done);
        emit_fixup(c, 010000u, l_done);
        bind_lbl(c, l_step);
        emit_ts(c, R_T0);
        emit(c, OP_CA(R_LHS));
        emit_ts(c, AGC_REG_SR);
        emit(c, OP_CA(AGC_REG_SR));
        emit_ts(c, R_LHS);
        emit_fixup(c, 010000u, l_lp);
        bind_lbl(c, l_done);
        emit(c, OP_CA(R_LHS));
        c->need_canon = true;
        emit_fixup(c, 010000u, c->lbl_canon); /* -1 >> 1 は 0 */
    }

    /* __rt_canon: A の -0 を +0 に（あふれも直す）。__rt_neg: -A を A に。
     * x + (-0) は、x が 0 のときだけ -0 で、ほかは x のまま。符号を替えると +0 になる */
    if (c->need_canon) {
        bind_lbl(c, c->lbl_canon);
        emit_ts_safe(c, R_T0);
        emit(c, OP_CS(R_T0));
        bind_lbl(c, c->lbl_neg);
        emit_fixup(c, 060000u, const_lbl_w15(c, 077777u));
        emit_ts(c, R_T0);
        emit(c, OP_CS(R_T0));
        emit(c, OP_RETURN);
    }

    /* __rt_tou: 負の値 A を、14 ビットの符号なしの値（16384 + A）に。0 以上はそのまま */
    if (c->need_tou) {
        const int l_pos = new_lbl(c);
        bind_lbl(c, c->lbl_tou);
        emit_ts(c, R_T0);
        emit(c, OP_CCS(R_T0)); /* 負なら A = |A| - 1 で 2 つ飛ぶ */
        emit_fixup(c, 010000u, l_pos);
        emit(c, OP_RETURN); /* +0 */
        emit(c, OP_NOOP);
        emit_ts(c, R_T0);
        emit(c, OP_CS(R_T0));
        emit_fixup(c, 070000u, const_lbl(c, 037777));
        emit(c, OP_RETURN);
        bind_lbl(c, l_pos);
        emit(c, OP_CA(R_T0));
        emit(c, OP_RETURN);
    }

    /* __rt_setjmp: env in R_ARG0 -> save Q, FP, SP into env[0..2]
     * (banked: env[3] = FB), return 0 */
    if (c->need_setjmp) {
        bind_lbl(c, c->lbl_setjmp);
        emit(c, OP_CA(AGC_REG_Q));
        emit_ts(c, R_T0);
        emit(c, OP_CA(R_ARG0));
        emit_ts(c, R_PTR);
        emit(c, OP_CA(R_T0));
        emit(c, OP_INDEX(R_PTR));
        emit(c, OP_TS(0000u));
        emit(c, OP_INCR(R_PTR));
        emit(c, OP_CA(R_FP));
        emit(c, OP_INDEX(R_PTR));
        emit(c, OP_TS(0000u));
        emit(c, OP_INCR(R_PTR));
        emit(c, OP_CA(R_SP));
        emit(c, OP_INDEX(R_PTR));
        emit(c, OP_TS(0000u));
        if (c->banked) { /* 4 語目 = 呼び手のバンク */
            emit(c, OP_INCR(R_PTR));
            emit_get_bank(c);
            emit(c, OP_INDEX(R_PTR));
            emit(c, OP_TS(0000u));
        }
        emit(c, OP_CA(R_T0));
        emit_ts(c, AGC_REG_Q);
        emit(c, OP_CA(AGC_REG_ZERO));
        emit(c, OP_RETURN);
    }

    /* __rt_longjmp: env in R_ARG0, val in (R_ARG0 + 1u) -> restore Q, FP, SP, return val?val:1 */
    if (c->need_longjmp) {
        int l_fix = new_lbl(c), l_ok = new_lbl(c);
        bind_lbl(c, c->lbl_longjmp);
        emit(c, OP_CA((R_ARG0 + 1u)));
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_fix);
        emit_fixup(c, 010000u, l_ok);
        bind_lbl(c, l_fix);
        emit_load_const(c, 1);
        emit_ts(c, (R_ARG0 + 1u));
        bind_lbl(c, l_ok);
        emit(c, OP_CA(R_ARG0));
        emit_ts(c, R_PTR);
        emit(c, OP_INDEX(R_PTR));
        emit(c, OP_CA(0000u));
        emit_ts(c, R_T0);
        emit(c, OP_INCR(R_PTR));
        emit(c, OP_INDEX(R_PTR));
        emit(c, OP_CA(0000u));
        emit_ts(c, R_FP);
        emit(c, OP_INCR(R_PTR));
        emit(c, OP_INDEX(R_PTR));
        emit(c, OP_CA(0000u));
        emit_ts(c, R_SP);
        if (c->banked) {
            emit(c, OP_INCR(R_PTR));
            emit(c, OP_INDEX(R_PTR));
            emit(c, OP_CA(0000u));
            emit_set_bank(c);
        }
        emit(c, OP_CA(R_T0));
        emit_ts(c, AGC_REG_Q);
        emit(c, OP_CA((R_ARG0 + 1u)));
        emit(c, OP_RETURN);
    }

    /* __rt_memset: R_ARG0=dst, R_ARG1=val, R_ARG2=n -> dst */
    if (c->need_memset) {
        int l_lp = new_lbl(c), l_step = new_lbl(c), l_done = new_lbl(c);
        bind_lbl(c, c->lbl_memset);
        emit(c, OP_CA(R_ARG0));
        emit_ts(c, R_PTR);
        emit(c, OP_CA((R_ARG0 + 2u)));
        emit_ts(c, R_T2);
        bind_lbl(c, l_lp);
        emit(c, OP_CCS(R_T2));
        emit_fixup(c, 010000u, l_step);
        emit_fixup(c, 010000u, l_done);
        emit_fixup(c, 010000u, l_done);
        emit_fixup(c, 010000u, l_done);
        bind_lbl(c, l_step);
        emit_ts(c, R_T2);
        emit(c, OP_CA((R_ARG0 + 1u)));
        emit(c, OP_INDEX(R_PTR));
        emit(c, OP_TS(0000u));
        emit(c, OP_INCR(R_PTR));
        emit_fixup(c, 010000u, l_lp);
        bind_lbl(c, l_done);
        emit(c, OP_CA(R_ARG0));
        emit(c, OP_RETURN);
    }

    /* __rt_memcpy: R_ARG0=dst, R_ARG1=src, R_ARG2=n -> dst */
    if (c->need_memcpy) {
        int l_lp = new_lbl(c), l_step = new_lbl(c), l_done = new_lbl(c);
        bind_lbl(c, c->lbl_memcpy);
        emit_leaf_enter(c);
        emit(c, OP_CA(R_ARG0));
        emit_ts(c, R_T0);
        emit(c, OP_CA((R_ARG0 + 1u)));
        emit_ts(c, R_T1);
        emit(c, OP_CA((R_ARG0 + 2u)));
        emit_ts(c, R_T2);
        bind_lbl(c, l_lp);
        emit(c, OP_CCS(R_T2));
        emit_fixup(c, 010000u, l_step);
        emit_fixup(c, 010000u, l_done);
        emit_fixup(c, 010000u, l_done);
        emit_fixup(c, 010000u, l_done);
        bind_lbl(c, l_step);
        emit_ts(c, R_T2);
        emit_load_reg(c, R_T1);
        emit(c, OP_INDEX(R_T0));
        emit(c, OP_TS(0000u));
        emit(c, OP_INCR(R_T1));
        emit(c, OP_INCR(R_T0));
        emit_fixup(c, 010000u, l_lp);
        bind_lbl(c, l_done);
        emit(c, OP_CA(R_ARG0));
        emit_leaf_return(c);
    }

    /* __rt_strlen: R_ARG0=s -> len */
    if (c->need_strlen) {
        int l_lp = new_lbl(c), l_done = new_lbl(c);
        bind_lbl(c, c->lbl_strlen);
        emit_leaf_enter(c);
        emit(c, OP_CA(R_ARG0));
        emit_ts(c, R_PTR);
        emit(c, OP_CA(AGC_REG_ZERO));
        emit_ts(c, R_T0);
        bind_lbl(c, l_lp);
        emit_load_reg(c, R_PTR);
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_done);
        emit(c, OP_INCR(R_PTR));
        emit(c, OP_INCR(R_T0));
        emit_fixup(c, 010000u, l_lp);
        bind_lbl(c, l_done);
        emit(c, OP_CA(R_T0));
        emit_leaf_return(c);
    }

    /* __rt_strcpy: R_ARG0=dst, R_ARG1=src -> dst */
    if (c->need_strcpy) {
        int l_lp = new_lbl(c), l_done = new_lbl(c);
        bind_lbl(c, c->lbl_strcpy);
        emit_leaf_enter(c);
        emit(c, OP_CA(R_ARG0));
        emit_ts(c, R_T0);
        emit(c, OP_CA((R_ARG0 + 1u)));
        emit_ts(c, R_T1);
        bind_lbl(c, l_lp);
        emit_load_reg(c, R_T1);
        emit(c, OP_INDEX(R_T0));
        emit(c, OP_TS(0000u));
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_done);
        emit(c, OP_INCR(R_T1));
        emit(c, OP_INCR(R_T0));
        emit_fixup(c, 010000u, l_lp);
        bind_lbl(c, l_done);
        emit(c, OP_CA(R_ARG0));
        emit_leaf_return(c);
    }

    /* __rt_strcmp: R_ARG0=a, R_ARG1=b -> diff */
    if (c->need_strcmp) {
        int l_lp = new_lbl(c), l_eq = new_lbl(c), l_done = new_lbl(c);
        bind_lbl(c, c->lbl_strcmp);
        emit_leaf_enter(c);
        emit(c, OP_CA(R_ARG0));
        emit_ts(c, R_T0);
        emit(c, OP_CA((R_ARG0 + 1u)));
        emit_ts(c, R_T1);
        bind_lbl(c, l_lp);
        emit_load_reg(c, R_T0);
        emit_fixup(c, 070000u, const_lbl(c, 0xFF));
        emit_ts(c, R_LHS);
        emit_load_reg(c, R_T1);
        emit_fixup(c, 070000u, const_lbl(c, 0xFF));
        emit_ts(c, R_RHS);
        emit(c, OP_CS(R_RHS));
        emit(c, OP_AD(R_LHS));
        emit_ts(c, R_T2);
        emit(c, OP_CA(R_T2));
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_eq);
        emit_leaf_return(c);
        bind_lbl(c, l_eq);
        emit(c, OP_CA(R_LHS));
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_done);
        emit(c, OP_INCR(R_T0));
        emit(c, OP_INCR(R_T1));
        emit_fixup(c, 010000u, l_lp);
        bind_lbl(c, l_done);
        emit(c, OP_CA(AGC_REG_ZERO));
        emit_leaf_return(c);
    }

    /* __rt_putstr: write NUL-terminated string at R_ARG0 to DNTM1 (CH 034) */
    if (c->need_putstr) {
        int l_lp = new_lbl(c), l_done = new_lbl(c);
        bind_lbl(c, c->lbl_putstr);
        emit_leaf_enter(c);
        emit(c, OP_CA(R_ARG0));
        emit_ts(c, R_PTR);
        bind_lbl(c, l_lp);
        emit_load_reg(c, R_PTR);
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_done);
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_DNTM1));
        emit(c, OP_INCR(R_PTR));
        emit_fixup(c, 010000u, l_lp);
        bind_lbl(c, l_done);
        emit(c, OP_CA(AGC_REG_ZERO));
        emit_leaf_return(c);
    }

    /* __rt_puts: putstr(R_ARG0) + '\n' */
    if (c->need_puts) {
        bind_lbl(c, c->lbl_puts);
        emit(c, OP_CA(AGC_REG_Q));
        emit_push(c);
        emit_fixup(c, 000000u, c->lbl_putstr);
        emit_load_const(c, '\n');
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_DNTM1));
        emit_pop(c);
        emit_ts_safe(c, AGC_REG_Q);
        emit(c, OP_CA(AGC_REG_ZERO));
        emit(c, OP_RETURN);
    }

    /* __rt_putdec: print signed integer in R_T1 to DNTM1 using software stack */
    if (c->need_putdec) {
        int l_pos = new_lbl(c), l_neg = new_lbl(c), l_zero = new_lbl(c);
        int l_div = new_lbl(c), l_prt = new_lbl(c), l_done = new_lbl(c);
        bind_lbl(c, c->lbl_putdec);
        emit(c, OP_CA(AGC_REG_Q));
        emit_push(c);

        /* Check sign of R_T1 */
        emit(c, OP_CCS(R_T1));
        emit_fixup(c, 010000u, l_pos);
        emit_fixup(c, 010000u, l_zero);
        emit_fixup(c, 010000u, l_neg);
        emit_fixup(c, 010000u, l_zero);

        bind_lbl(c, l_zero);
        emit_load_const(c, '0');
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_DNTM1));
        emit_fixup(c, 010000u, l_done);

        bind_lbl(c, l_neg);
        emit_load_const(c, '-');
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_DNTM1));
        emit(c, OP_CS(R_T1));
        emit_ts_safe(c, R_T1);

        bind_lbl(c, l_pos);
        /* Push 0 sentinel, then digits in reverse via DV R_T3 (= 10) */
        emit(c, OP_CA(AGC_REG_ZERO));
        emit_push(c);
        emit_load_const(c, 10);
        emit_ts_safe(c, R_T3);
        bind_lbl(c, l_div);
        emit(c, OP_CA(R_T1));
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_prt);
        emit_ts_safe(c, AGC_REG_L);
        emit(c, OP_CA(AGC_REG_ZERO));
        emit(c, OP_EXTEND);
        emit(c, EXT_DV(R_T3));
        emit_ts_safe(c, R_T1);
        emit(c, OP_CA(AGC_REG_L));
        emit_fixup(c, 060000u, const_lbl(c, '0'));
        emit_push(c);
        emit_fixup(c, 010000u, l_div);
        bind_lbl(c, l_prt);
        emit_pop(c);
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_done);
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_DNTM1));
        emit_fixup(c, 010000u, l_prt);
        bind_lbl(c, l_done);
        emit_pop(c);
        emit_ts_safe(c, AGC_REG_Q);
        emit(c, OP_RETURN);
    }

    /* __rt_putoct: print 5-digit octal of R_T1 to DNTM1 */
    if (c->need_putoct) {
        bind_lbl(c, c->lbl_putoct);
        emit(c, OP_CA(AGC_REG_Q));
        emit_push(c);
        /* 5 octal digits: rotate left by 3 bits using CYL x3 */
        emit_load_const(c, 5);
        emit_ts_safe(c, R_T3);
        int l_lp = new_lbl(c), l_step = new_lbl(c), l_done = new_lbl(c);
        bind_lbl(c, l_lp);
        emit(c, OP_CCS(R_T3));
        emit_fixup(c, 010000u, l_step);
        emit_fixup(c, 010000u, l_done);
        emit_fixup(c, 010000u, l_done);
        emit_fixup(c, 010000u, l_done);
        bind_lbl(c, l_step);
        emit_ts_safe(c, R_T3);
        for (int k = 0; k < 3; k++) {
            emit(c, OP_CA(R_T1));
            emit_ts_safe(c, AGC_REG_CYL);
            emit(c, OP_CA(AGC_REG_CYL));
            emit_ts_safe(c, R_T1);
        }
        emit(c, OP_CA(R_T1));
        emit_fixup(c, 070000u, const_lbl(c, 7));
        emit_fixup(c, 060000u, const_lbl(c, '0'));
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_DNTM1));
        emit_fixup(c, 010000u, l_lp);
        bind_lbl(c, l_done);
        emit_pop(c);
        emit_ts_safe(c, AGC_REG_Q);
        emit(c, OP_RETURN);
    }

    /* __rt_puthex: print unsigned hex of R_T1 (0..16383) */
    if (c->need_puthex) {
        int l_div = new_lbl(c), l_prt = new_lbl(c), l_done = new_lbl(c);
        int l_gt9 = new_lbl(c), l_outc = new_lbl(c), l_zero = new_lbl(c);
        bind_lbl(c, c->lbl_puthex);
        emit(c, OP_CA(AGC_REG_Q));
        emit_push(c);
        emit(c, OP_CA(R_T1));
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_zero);
        emit(c, OP_CA(AGC_REG_ZERO));
        emit_push(c);
        emit_load_const(c, 16);
        emit_ts_safe(c, R_T3);
        bind_lbl(c, l_div);
        emit(c, OP_CA(R_T1));
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_prt);
        emit_ts_safe(c, AGC_REG_L);
        emit(c, OP_CA(AGC_REG_ZERO));
        emit(c, OP_EXTEND);
        emit(c, EXT_DV(R_T3));
        emit_ts_safe(c, R_T1);
        emit(c, OP_CA(AGC_REG_L));
        emit_ts_safe(c, R_T0);
        emit_fixup(c, 060000u, const_lbl(c, -9));
        emit_ts_safe(c, R_LHS);
        emit(c, OP_CCS(R_LHS));
        emit_fixup(c, 010000u, l_gt9);
        int l_le9 = new_lbl(c);
        emit_fixup(c, 010000u, l_le9);
        emit_fixup(c, 010000u, l_le9);
        emit_fixup(c, 010000u, l_le9);
        bind_lbl(c, l_le9);
        emit(c, OP_CA(R_T0));
        emit_fixup(c, 060000u, const_lbl(c, '0'));
        emit_fixup(c, 010000u, l_outc);
        bind_lbl(c, l_gt9);
        emit(c, OP_CA(R_T0));
        emit_fixup(c, 060000u, const_lbl(c, 'a' - 10));
        bind_lbl(c, l_outc);
        emit_push(c);
        emit_fixup(c, 010000u, l_div);
        bind_lbl(c, l_zero);
        emit_load_const(c, '0');
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_DNTM1));
        emit_fixup(c, 010000u, l_done);
        bind_lbl(c, l_prt);
        emit_pop(c);
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_done);
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_DNTM1));
        emit_fixup(c, 010000u, l_prt);
        bind_lbl(c, l_done);
        emit_pop(c);
        emit_ts_safe(c, AGC_REG_Q);
        emit(c, OP_RETURN);
    }

    /* __rt_printf: fmt in R_ARG0, varargs in (R_ARG0 + 1u)..R_ARG7 */
    if (c->need_printf) {
        int l_lp = new_lbl(c), l_done = new_lbl(c), l_fmt = new_lbl(c);
        int l_lit = new_lbl(c), l_next = new_lbl(c);
        int l_d = new_lbl(c), l_o = new_lbl(c), l_x = new_lbl(c), l_c = new_lbl(c), l_s = new_lbl(c);
        bind_lbl(c, c->lbl_printf);
        emit(c, OP_CA(AGC_REG_Q));
        emit_push(c);
        /* Push fmt ptr and arg ptr onto stack across calls */
        emit(c, OP_CA(R_ARG0));
        emit_ts_safe(c, R_T2); /* fmt ptr */
        emit_load_const(c, (int32_t)(R_ARG0 + 1u));
        emit_ts_safe(c, R_LHS); /* next arg reg addr */

        bind_lbl(c, l_lp);
        emit_load_reg(c, R_T2);
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_done);
        emit_ts_safe(c, R_RHS);
        emit_fixup(c, 060000u, const_lbl(c, -'%'));
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_fmt);
        bind_lbl(c, l_lit);
        emit(c, OP_CA(R_RHS));
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_DNTM1));
        bind_lbl(c, l_next);
        emit(c, OP_INCR(R_T2));
        emit_fixup(c, 010000u, l_lp);

        bind_lbl(c, l_fmt);
        emit(c, OP_INCR(R_T2));
        emit_load_reg(c, R_T2);
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_done);
        emit_ts_safe(c, R_RHS);

        /* %% */
        emit_fixup(c, 060000u, const_lbl(c, -'%'));
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_lit);

        /* %ld などの l は読み飛ばす（long も 1 語） */
        emit(c, OP_CA(R_RHS)); emit_fixup(c, 060000u, const_lbl(c, -'l'));
        emit(c, OP_EXTEND); emit_fixup(c, 010000u, l_fmt);

        /* Fetch next arg into R_T1, save fmt ptr & arg ptr (push clobbers R_T0, NOT R_RHS) */
        emit(c, OP_INDEX(R_LHS));
        emit(c, OP_CA(0000u));
        emit_ts_safe(c, R_T1);
        emit(c, OP_INCR(R_LHS));

        emit(c, OP_CA(R_T2));  emit_push(c);
        emit(c, OP_CA(R_LHS)); emit_push(c);

        /* %d / %i / %u */
        emit(c, OP_CA(R_RHS)); emit_fixup(c, 060000u, const_lbl(c, -'d'));
        emit(c, OP_EXTEND); emit_fixup(c, 010000u, l_d);
        emit(c, OP_CA(R_RHS)); emit_fixup(c, 060000u, const_lbl(c, -'i'));
        emit(c, OP_EXTEND); emit_fixup(c, 010000u, l_d);
        emit(c, OP_CA(R_RHS)); emit_fixup(c, 060000u, const_lbl(c, -'u'));
        emit(c, OP_EXTEND); emit_fixup(c, 010000u, l_d);
        /* %o */
        emit(c, OP_CA(R_RHS)); emit_fixup(c, 060000u, const_lbl(c, -'o'));
        emit(c, OP_EXTEND); emit_fixup(c, 010000u, l_o);
        /* %x / %X */
        emit(c, OP_CA(R_RHS)); emit_fixup(c, 060000u, const_lbl(c, -'x'));
        emit(c, OP_EXTEND); emit_fixup(c, 010000u, l_x);
        emit(c, OP_CA(R_RHS)); emit_fixup(c, 060000u, const_lbl(c, -'X'));
        emit(c, OP_EXTEND); emit_fixup(c, 010000u, l_x);
        /* %c */
        emit(c, OP_CA(R_RHS)); emit_fixup(c, 060000u, const_lbl(c, -'c'));
        emit(c, OP_EXTEND); emit_fixup(c, 010000u, l_c);
        /* %s */
        emit(c, OP_CA(R_RHS)); emit_fixup(c, 060000u, const_lbl(c, -'s'));
        emit(c, OP_EXTEND); emit_fixup(c, 010000u, l_s);

        int l_rest = new_lbl(c);
        emit_fixup(c, 010000u, l_rest);

        bind_lbl(c, l_d);
        emit_fixup(c, 000000u, c->lbl_putdec);
        emit_fixup(c, 010000u, l_rest);

        bind_lbl(c, l_o);
        emit_fixup(c, 000000u, c->lbl_putoct);
        emit_fixup(c, 010000u, l_rest);

        bind_lbl(c, l_x);
        emit_fixup(c, 000000u, c->lbl_puthex);
        emit_fixup(c, 010000u, l_rest);

        bind_lbl(c, l_c);
        emit(c, OP_CA(R_T1));
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_DNTM1));
        emit_fixup(c, 010000u, l_rest);

        bind_lbl(c, l_s);
        emit(c, OP_CA(R_T1));
        emit_ts_safe(c, R_ARG0);
        emit_fixup(c, 000000u, c->lbl_putstr);

        bind_lbl(c, l_rest);
        emit_pop(c); emit_ts_safe(c, R_LHS);
        emit_pop(c); emit_ts_safe(c, R_T2);
        emit_fixup(c, 010000u, l_next);

        bind_lbl(c, l_done);
        emit_pop(c);
        emit_ts_safe(c, AGC_REG_Q);
        emit(c, OP_CA(AGC_REG_ZERO));
        emit(c, OP_RETURN);
    }

    /* 上の部品が使うかどうか（far_ld）が決まったあとに */
    if (c->banked) emit_far_helpers(c);
}

static bool is_rom_string_obj(const sgcc_obj_t *g) {
    if (!g || g->is_func || g->is_local || !g->has_init || !g->init_data) return false;
    if (g->name && (strncmp(g->name, ".Lstr_", 6) == 0 || strncmp(g->name, ".L.str", 6) == 0))
        return true;
    return false;
}

static const sgcc_greloc_t *find_greloc(const sgcc_obj_t *g, int byte_off) {
    for (const sgcc_greloc_t *r = g->init_relocs; r; r = r->next) {
        if (r->offset == byte_off) return r;
    }
    return NULL;
}

static void emit_ginit_obj(agc_cg_t *c, const sgcc_obj_t *g, const sgcc_type_t *ty,
                           uint16_t ram_base, int byte_off) {
    if (!ty || c->err) return;
    rom_split_if_full(c);
    uint16_t dst = (uint16_t)(ram_base + (uint16_t)byte_off);
    /* 配列・構造体の先頭の要素の番地を、全体の番地と取り違えない（要素ごとに見る） */
    const bool aggregate = !is_scalar_ty(ty);
    const sgcc_greloc_t *rel = aggregate ? NULL : find_greloc(g, byte_off);
    if (rel && rel->sym_name) {
        const agc_sym_t *s = find_sym_by_name(c, rel->sym_name, false);
        if (!s) s = find_sym_by_name(c, rel->sym_name, true);
        if (!s) {
            cg_err(c, 0, "undefined global initializer symbol '%s'", rel->sym_name);
            return;
        }
        if (s->ram_addr) {
            emit_load_const(c, (int32_t)s->ram_addr + (int32_t)rel->addend);
        } else {
            emit_load_rom_lbl_addr(c, s->lbl);
            if (rel->addend != 0) {
                emit_fixup(c, 060000u, const_lbl(c, (int32_t)rel->addend));
            }
        }
        emit_ts_safe(c, dst);
        return;
    }

    switch (ty->kind) {
    case TY_ARRAY:
        if (ty->base && ty->base->size > 0) {
            int cnt = ty->array_len > 0 ? ty->array_len : (ty->size / ty->base->size);
            for (int k = 0; k < cnt; k++) {
                emit_ginit_obj(c, g, ty->base, ram_base, byte_off + k * ty->base->size);
            }
        }
        return;
    case TY_STRUCT:
        for (const sgcc_member_t *m = ty->members; m; m = m->next) {
            emit_ginit_obj(c, g, m->ty, ram_base, byte_off + m->offset);
        }
        return;
    case TY_UNION:
        if (ty->members) {
            emit_ginit_obj(c, g, ty->members->ty, ram_base, byte_off + ty->members->offset);
        }
        return;
    case TY_CHAR:
    case TY_BOOL:
        if (g->init_data && byte_off < g->init_len) {
            int32_t v = ty->is_unsigned ? (int32_t)(uint8_t)g->init_data[byte_off]
                                        : (int32_t)(int8_t)g->init_data[byte_off];
            if (v != 0) {
                emit_load_const(c, init_const(c, g, ty, v));
                emit_ts_safe(c, dst);
            }
        }
        return;
    default:
        /* 2-byte big-endian scalar (short, int, long, enum, ptr) */
        if (g->init_data && byte_off + 1 < g->init_len) {
            int16_t v = (int16_t)(((uint16_t)g->init_data[byte_off] << 8) |
                                  (uint16_t)g->init_data[byte_off + 1]);
            if (v != 0) {
                emit_load_const(c, init_const(c, g, ty, v));
                emit_ts_safe(c, dst);
            }
        }
        return;
    }
}

static bool add_sym(agc_cg_t *c, const sgcc_obj_t *obj, int lbl, uint16_t ram_addr, bool is_rom_str) {
    if (c->n_syms >= c->cap_syms) {
        int nc = c->cap_syms ? c->cap_syms * 2 : 64;
        agc_sym_t *ns = (agc_sym_t *)realloc(c->syms, (size_t)nc * sizeof(agc_sym_t));
        if (!ns) { cg_err(c, 0, "out of memory"); return false; }
        c->syms = ns;
        c->cap_syms = nc;
    }
    c->syms[c->n_syms++] = (agc_sym_t){ obj, lbl, ram_addr, is_rom_str };
    return true;
}

static bool agc_node_refs_obj(const sgcc_node_t *n, const sgcc_obj_t *target) {
    for (; n; n = n->next) {
        if ((n->kind == ND_VAR || n->kind == ND_STR) && n->var == target) return true;
        if (agc_node_refs_obj(n->lhs, target)) return true;
        if (agc_node_refs_obj(n->rhs, target)) return true;
        if (agc_node_refs_obj(n->cond, target)) return true;
        if (agc_node_refs_obj(n->then_br, target)) return true;
        if (agc_node_refs_obj(n->else_br, target)) return true;
        if (agc_node_refs_obj(n->init, target)) return true;
        if (agc_node_refs_obj(n->inc, target)) return true;
        if (agc_node_refs_obj(n->body, target)) return true;
        if (agc_node_refs_obj(n->args, target)) return true;
    }
    return false;
}

typedef struct {
    const sgcc_obj_t **fns;
    int n, cap;
} agc_reach_t;

static bool agc_reach_has(const agc_reach_t *r, const sgcc_obj_t *fn) {
    for (int i = 0; i < r->n; i++) if (r->fns[i] == fn) return true;
    return false;
}

static const sgcc_obj_t *agc_find_def_func(const sgcc_unit_t *unit, const char *name) {
    if (!name) return NULL;
    for (const sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (g->is_func && g->is_defined && g->name && strcmp(g->name, name) == 0) return g;
    }
    return NULL;
}

static void agc_reach_add(agc_reach_t *r, const sgcc_obj_t *fn) {
    if (!fn || !fn->is_func || !fn->is_defined || agc_reach_has(r, fn)) return;
    if (r->n >= r->cap) {
        int nc = r->cap ? r->cap * 2 : 32;
        const sgcc_obj_t **nf = (const sgcc_obj_t **)realloc(r->fns, (size_t)nc * sizeof(*nf));
        if (!nf) return;
        r->fns = nf;
        r->cap = nc;
    }
    r->fns[r->n++] = fn;
}

static void agc_reach_scan_node(const sgcc_unit_t *unit, agc_reach_t *r, const sgcc_node_t *n) {
    for (; n; n = n->next) {
        if (n->kind == ND_CALL) {
            const char *fn = n->func_name;
            if (!fn && n->lhs && n->lhs->kind == ND_VAR && n->lhs->var) fn = n->lhs->var->name;
            if (!is_agc_builtin_name(fn)) {
                if (n->lhs && n->lhs->kind == ND_VAR && n->lhs->var && n->lhs->var->is_func) {
                    if (n->lhs->var->is_defined) agc_reach_add(r, n->lhs->var);
                    else agc_reach_add(r, agc_find_def_func(unit, n->lhs->var->name));
                } else if (fn) {
                    agc_reach_add(r, agc_find_def_func(unit, fn));
                }
                if (n->lhs && !(n->lhs->kind == ND_VAR && n->lhs->var && n->lhs->var->is_func)) {
                    agc_reach_scan_node(unit, r, n->lhs);
                }
            }
            agc_reach_scan_node(unit, r, n->args);
            continue;
        }
        if (n->kind == ND_VAR && n->var && n->var->is_func) {
            if (n->var->is_defined) agc_reach_add(r, n->var);
            else agc_reach_add(r, agc_find_def_func(unit, n->var->name));
        }
        agc_reach_scan_node(unit, r, n->lhs);
        agc_reach_scan_node(unit, r, n->rhs);
        agc_reach_scan_node(unit, r, n->cond);
        agc_reach_scan_node(unit, r, n->then_br);
        agc_reach_scan_node(unit, r, n->else_br);
        agc_reach_scan_node(unit, r, n->init);
        agc_reach_scan_node(unit, r, n->inc);
        agc_reach_scan_node(unit, r, n->body);
        agc_reach_scan_node(unit, r, n->args);
    }
}

static bool agc_global_is_used(const sgcc_unit_t *unit, const agc_reach_t *reach,
                               const sgcc_obj_t *target) {
    if (!target->is_static) return true;
    for (int i = 0; i < reach->n; i++) {
        if (reach->fns[i]->body && agc_node_refs_obj(reach->fns[i]->body, target))
            return true;
    }
    for (const sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (!g->is_func) {
            for (const sgcc_greloc_t *r = g->init_relocs; r; r = r->next) {
                if (r->sym_name && target->name && strcmp(r->sym_name, target->name) == 0)
                    return true;
            }
        }
    }
    return false;
}

/* 初期値のある RAM の変数へ値を入れる */
static void emit_ginit_all(agc_cg_t *c) {
    for (int i = 0; i < c->n_syms && !c->err; i++) {
        const sgcc_obj_t *g = c->syms[i].obj;
        if (!c->syms[i].ram_addr || !g->has_init) continue;
        if (g->init_data || g->init_relocs) {
            emit_ginit_obj(c, g, g->ty, c->syms[i].ram_addr, 0);
        } else if (g->init_ival != 0) {
            emit_load_const(c, init_const(c, g, g->ty, (int32_t)g->init_ival));
            emit_ts(c, c->syms[i].ram_addr);
        }
    }
}

/* 関数 1 つ（c->syms[i]）を組む */
static void gen_function(agc_cg_t *c, int i) {
    const sgcc_obj_t *fn = c->syms[i].obj;

    /* Assign local + param frame offsets (fn->params is in reverse declaration order) */
    for (sgcc_obj_t *l = fn->locals; l; l = l->next) l->offset = 0;
    for (sgcc_obj_t *p = fn->params; p; p = p->next) p->offset = 0;
    int frame_sz = 0;
    int nparams = 0;
    const sgcc_obj_t *pobjs[R_MAX_ARGS];
    for (sgcc_obj_t *l = fn->locals; l; l = l->next) {
        int sz = (l->ty && l->ty->size > 0) ? l->ty->size : 2;
        frame_sz += sz;
        l->offset = frame_sz;
    }
    int param_words = 0;
    for (sgcc_obj_t *p = fn->params; p; p = p->next) {
        param_words += x_param_words(c, p->ty);
        if (param_words > R_MAX_ARGS) {
            cg_err(c, 0, "function '%s' has more than %d %s",
                   fn->name ? fn->name : "?", R_MAX_ARGS,
                   c->ext ? "words of parameters (pointers take 2)" : "parameters");
            return;
        }
        if (p->offset == 0) {
            int sz = (p->ty && p->ty->size > 0) ? p->ty->size : 2;
            frame_sz += sz;
            p->offset = frame_sz;
        }
        pobjs[nparams++] = p;
    }

    c->n_fn_lbls = 0;
    c->n_sw_cases = 0;
    c->cur_ret_lbl = new_lbl(c);
    c->cur_ret_ty = fn->ty ? fn->ty->ret_ty : NULL;
    c->cur_is_variadic = (fn->ty && fn->ty->is_variadic);
    c->cur_va_delta = 0;
    int va_count = 0;
    if (c->cur_is_variadic) {
        va_count = (param_words < R_MAX_ARGS) ? (R_MAX_ARGS - param_words) : 1;
        if (va_count > 8 && !c->ext) va_count = 8;
        frame_sz += va_count;
        c->cur_va_delta = -(frame_sz - 1);
    }

    if (c->ext) {
        x_function_body(c, i, pobjs, nparams, va_count, param_words, frame_sz);
        return;
    }
    c->n_xtmps = 0;
    x_find_tmps(c, fn->body, false, &frame_sz);
    if (frame_sz > AGC_FRAME_MAX) {
        cg_err(c, 0, "function '%s': local variables (%d words) do not fit in the stack "
               "(at most %d; make large arrays static)",
               fn->name ? fn->name : "?", frame_sz, AGC_FRAME_MAX);
        return;
    }
    bind_lbl(c, c->syms[i].lbl);
    /* Prologue: save Q, save FP, FP = SP, SP -= frame_sz */
    emit(c, OP_CA(AGC_REG_Q));
    emit_push(c);
    emit(c, OP_CA(R_FP));
    emit_push(c);
    emit(c, OP_CA(R_SP));
    emit_ts(c, R_FP);
    if (frame_sz > 0) {
        emit_fixup(c, 060000u, const_lbl(c, -frame_sz));
        emit_ts(c, R_SP);
    }
    /* Copy incoming arguments R_ARG0.. into param frame slots (pobjs is reversed) */
    for (int k = 0; k < nparams; k++) {
        const sgcc_obj_t *po = pobjs[nparams - 1 - k];
        emit_local_ptr(c, po);
        emit(c, OP_CA((uint16_t)(R_ARG0 + (uint16_t)k)));
        emit(c, OP_INDEX(R_PTR));
        emit(c, OP_TS(0000u));
    }
    /* For variadic functions, spill remaining R_ARG[nparams..] into contiguous frame slots */
    if (c->cur_is_variadic && va_count > 0) {
        for (int j = 0; j < va_count; j++) {
            int delta = c->cur_va_delta + j;
            emit(c, OP_CA(R_FP));
            if (delta != 0) emit_fixup(c, 060000u, const_lbl(c, delta));
            emit_ts(c, R_PTR);
            emit(c, OP_CA((uint16_t)(R_ARG0 + (uint16_t)(nparams + j))));
            emit(c, OP_INDEX(R_PTR));
            emit(c, OP_TS(0000u));
        }
    }
    /* 値で渡された構造体: 渡されたのは番地なので、中身を自分の場所へ写す
     * （写す部品が R_ARG0.. を使うので、引数をすべて置いてから） */
    for (int k = 0; k < nparams; k++) {
        const sgcc_obj_t *po = pobjs[nparams - 1 - k];
        if (!is_struct_ty(po->ty)) continue;
        emit_local_ptr(c, po);
        emit(c, OP_CA(R_PTR));
        emit_ts(c, R_T2);
        emit(c, OP_INDEX(R_PTR));
        emit(c, OP_CA(0000u));
        emit_ts(c, R_T1);
        emit_copy_words(c, po->ty->size);
    }

    gen_stmt(c, fn->body);
    emit(c, OP_CA(AGC_REG_ZERO));

    /* Epilogue */
    bind_lbl(c, c->cur_ret_lbl);
    emit_ts(c, R_RES);
    emit(c, OP_CA(R_FP));
    emit_ts(c, R_SP);
    emit_pop(c);
    emit_ts(c, R_FP);
    emit_pop(c);
    emit_ts(c, AGC_REG_Q);
    emit(c, OP_CA(R_RES));
    emit(c, OP_RETURN);
}

/* 関数を自分の塊に組む。1 つの文が長くて 1 バンクからあふれたら、文の頭で空けて
 * おく語数を増やして、その関数だけ組み直す */
static void gen_function_banked(agc_cg_t *c, int i) {
    static const uint16_t k_reserve[] = { 96u, 224u, 416u, 672u, 928u };
    const uint32_t pc0 = c->pc;
    const int lbls0 = c->n_lbls, fix0 = c->n_fixups, chunks0 = c->n_chunks;
    for (size_t t = 0; t < sizeof k_reserve / sizeof k_reserve[0]; t++) {
        c->reserve = k_reserve[t];
        rom_open_chunk(c, AGC_CHUNK_CODE);
        gen_function(c, i);
        rom_close_chunk(c);
        if (!c->err) {
            c->lbls[c->syms[i].lbl].split = c->n_chunks - chunks0 > 1;
            return;
        }
        if (!c->over) return;
        c->over = false;
        c->err = false;
        c->pc = pc0;
        c->n_lbls = lbls0;
        c->n_fixups = fix0;
        c->n_chunks = chunks0;
        c->n_consts = 0;
        c->n_aconsts = 0;
        for (int k = 0; k < c->n_lbls; k++) c->lbls[k].stub_chunk = -1;
    }
    const sgcc_obj_t *fn = c->syms[i].obj;
    cg_err(c, 0, "function '%s': one statement does not fit in a %u-word ROM bank",
           fn->name ? fn->name : "?", AGC_BANK_WORDS);
}

/* 部品を固定の領域に組み、残りの塊をバンクへ置く。バンク 0..31 に入らなければ、
 * スーパーバンク（32..35）も使う部品に組み替えてもう一度 */
static bool rom_layout(agc_cg_t *c) {
    const uint32_t pc0 = c->pc;
    const int lbls0 = c->n_lbls, fix0 = c->n_fixups, chunks0 = c->n_chunks;
    uint32_t total = 0;
    for (int pass = 0; pass < 2; pass++) {
        c->use_super = pass == 1;
        c->pc = pc0;
        c->n_lbls = lbls0;
        c->n_fixups = fix0;
        c->n_chunks = chunks0;
        rom_open_chunk(c, AGC_CHUNK_FIXED);
        emit_runtime_helpers(c);
        rom_close_chunk(c);
        if (c->err) {
            if (!c->over) return false;
            c->err = false; /* over のままだと知らせが出ない */
            cg_err(c, 0, "startup code and runtime do not fit in Fixed-Fixed 2048 words");
            return false;
        }
        uint32_t fixed_words = rom_place_fixed(c);
        if (fixed_words > AGC_ROM_MAX) {
            cg_err(c, 0, "startup code and runtime do not fit in Fixed-Fixed 2048 words");
            return false;
        }
        if (rom_place(c, fixed_words)) return true;
        if (c->err) return false;
    }
    uint32_t low = 0;
    for (int i = 0; i < c->n_chunks; i++) {
        const agc_chunk_t *ch = &c->chunks[i];
        total += ch->len;
        if (ch->kind == AGC_CHUNK_DATA || ch->no_super) low += ch->len;
    }
    if (c->low_full) {
        /* 番地が 1 語（FCADR）で表せるのは先頭の 32 バンクだけ */
        cg_err(c, 0, "constant data and functions whose address is taken do not fit in the first "
               "32 AGC ROM banks: %lu words", (unsigned long)low);
        return false;
    }
    cg_err(c, 0, "program does not fit in the AGC ROM: %lu words of code and data "
           "for %u banks of %u words (%u words)",
           (unsigned long)total, rom_max_banks(c), AGC_BANK_WORDS,
           rom_max_banks(c) * AGC_BANK_WORDS);
    return false;
}

static bool compile_unit(agc_cg_t *c, const sgcc_unit_t *unit, sgcc_diag_t *diag,
                         bool banked, bool ext) {
    memset(c, 0, sizeof *c);
    c->ext = ext;
    c->unit = unit;
    c->diag = diag;
    c->banked = banked;
    c->ram_next = AGC_RAM_GLOB_START;
    c->break_lbl = -1;
    c->cont_lbl = -1;

    c->lbl_push    = new_fixed_lbl(c);
    c->lbl_pop     = new_fixed_lbl(c);
    c->lbl_shl     = new_fixed_lbl(c);
    c->lbl_shr     = new_fixed_lbl(c);
    c->lbl_canon   = new_fixed_lbl(c);
    c->lbl_neg     = new_fixed_lbl(c);
    c->lbl_tou     = new_fixed_lbl(c);
    c->lbl_puts    = new_fixed_lbl(c);
    c->lbl_putstr  = new_fixed_lbl(c);
    c->lbl_putdec  = new_fixed_lbl(c);
    c->lbl_putoct  = new_fixed_lbl(c);
    c->lbl_puthex  = new_fixed_lbl(c);
    c->lbl_printf  = new_fixed_lbl(c);
    c->lbl_setjmp  = new_fixed_lbl(c);
    c->lbl_longjmp = new_fixed_lbl(c);
    c->lbl_memset  = new_fixed_lbl(c);
    c->lbl_memcpy  = new_fixed_lbl(c);
    c->lbl_strlen  = new_fixed_lbl(c);
    c->lbl_strcpy  = new_fixed_lbl(c);
    c->lbl_strcmp  = new_fixed_lbl(c);
    c->lbl_farcall     = new_fixed_lbl(c);
    for (int k = 0; k < 4; k++) {
        c->lbl_farcall_s[k] = new_fixed_lbl(c);
        c->lbl_farjmp_s[k]  = new_fixed_lbl(c);
    }
    for (int k = 0; k < AGC_X_HELPERS; k++) c->lbl_x[k] = new_fixed_lbl(c);
    c->lbl_farcall_ind = new_fixed_lbl(c);
    c->lbl_farjmp      = new_fixed_lbl(c);
    c->lbl_far_ld      = new_fixed_lbl(c);
    if (c->err) return false;

    /* Compute functions reachable from main() (and global initializers) */
    agc_reach_t reach = { 0 };
    const sgcc_obj_t *main_fn = agc_find_def_func(unit, "main");
    if (!main_fn) {
        cg_err(c, 0, "no main() function defined");
        return false;
    }
    agc_reach_add(&reach, main_fn);
    for (const sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (!g->is_func) {
            for (const sgcc_greloc_t *r = g->init_relocs; r; r = r->next) {
                if (r->sym_name) agc_reach_add(&reach, agc_find_def_func(unit, r->sym_name));
            }
        }
    }
    for (int i = 0; i < reach.n; i++) {
        if (reach.fns[i]->body) agc_reach_scan_node(unit, &reach, reach.fns[i]->body);
    }

    /* Register globals, string literals, and reachable defined functions */
    int main_lbl = -1;
    for (const sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (g->is_func) {
            if (!g->is_defined || !agc_reach_has(&reach, g)) continue;
            int l = new_lbl(c);
            if (!add_sym(c, g, l, 0u, false)) { free(reach.fns); return false; }
            if (g == main_fn) main_lbl = l;
        } else {
            if (!agc_global_is_used(unit, &reach, g)) continue;
            bool rom_str = is_rom_string_obj(g);
            int l = new_lbl(c);
            uint16_t raddr = 0;
            if (!rom_str && !ext) {
                int sz = (g->ty && g->ty->size > 0) ? g->ty->size : 2;
                if (c->ram_next + (uint32_t)sz > AGC_RAM_GLOB_LIMIT) {
                    free(reach.fns);
                    cg_err(c, 0, "global data exceeds unswitched Erasable RAM (0100..0777)");
                    return false;
                }
                raddr = (uint16_t)c->ram_next;
                c->ram_next += (uint32_t)sz;
            }
            if (!add_sym(c, g, l, raddr, rom_str)) { free(reach.fns); return false; }
        }
    }
    free(reach.fns);
    if (ext) {
        int ret_words = 0;
        for (int i = 0; i < c->n_syms; i++) {
            const sgcc_type_t *ft = c->syms[i].obj->is_func ? c->syms[i].obj->ty : NULL;
            if (ft && is_struct_ty(ft->ret_ty) && ft->ret_ty->size > ret_words)
                ret_words = ft->ret_ty->size;
        }
        if (!x_place_globals(c, ret_words)) return false;
    }

    /* 1. Startup vector at 04000 (GOJAM) */
    rom_open_chunk(c, AGC_CHUNK_FIXED);
    emit(c, OP_INHINT);
    emit_load_const(c, (int32_t)AGC_STACK_TOP);
    emit_ts(c, R_SP);
    emit_ts(c, R_FP);

    /* Copy initialized RAM globals */
    int l_ginit = -1;
    if (!banked) {
        emit_ginit_all(c);
    } else {
        for (int i = 0; i < c->n_syms && l_ginit < 0; i++) {
            if (c->syms[i].ram_addr && (ext ? x_has_init(c->syms[i].obj)
                                            : c->syms[i].obj->has_init)) l_ginit = new_lbl(c);
        }
        if (l_ginit >= 0) emit_pair(c, AGC_FIX_FARCALL, l_ginit);
    }

    /* Call main(), halt with return value via EMUHALT (CH 077) */
    if (banked) emit_pair(c, AGC_FIX_FARCALL, main_lbl);
    else emit_fixup(c, 000000u, main_lbl);
    emit(c, OP_EXTEND);
    emit(c, EXT_WRITE(AGC_CH_EMUHALT));
    int l_halt = new_lbl(c);
    bind_lbl(c, l_halt);
    emit_fixup(c, 010000u, l_halt);

    if (banked) {
        rom_close_chunk(c);
        if (l_ginit >= 0 && ext) {
            x_emit_ginit(c, l_ginit);
        } else if (l_ginit >= 0) {
            c->reserve = 32u;
            rom_open_chunk(c, AGC_CHUNK_CODE);
            bind_lbl(c, l_ginit);
            int first = c->n_chunks;
            emit_leaf_enter(c);
            emit_ginit_all(c);
            emit(c, OP_CA(R_LEAFQ));
            emit_ts(c, AGC_REG_Q);
            emit(c, OP_RETURN);
            rom_close_chunk(c);
            if (!c->err) c->lbls[l_ginit].split = c->n_chunks > first;
        }
    }

    /* 2. Compile all reachable defined functions */
    for (int i = 0; i < c->n_syms && !c->err; i++) {
        const sgcc_obj_t *fn = c->syms[i].obj;
        if (!fn || !fn->is_func || !fn->is_defined) continue;
        if (banked) gen_function_banked(c, i);
        else gen_function(c, i);
    }

    if (c->err) return false;

    /* 3. Fix putdec DV divisor (must use erasable R_T3 = 10) — emit runtime helpers */
    if (c->need_putdec || c->need_putoct || c->need_puthex || c->need_puts || c->need_printf) {
        c->need_push = true;
        c->need_pop = true;
    }
    if (!banked) emit_runtime_helpers(c);

    /* 4. Emit ROM string literals */
    for (int i = 0; i < c->n_syms && !c->err; i++) {
        if (!c->syms[i].is_rom_str) continue;
        const sgcc_obj_t *g = c->syms[i].obj;
        bool add_nul = g->init_len == 0 || g->init_data[g->init_len - 1] != 0;
        if (banked) {
            if (g->init_len + (add_nul ? 1 : 0) >= (int)AGC_BANK_WORDS) {
                cg_err(c, 0, "a string literal of %d characters does not fit in a %u-word ROM bank",
                       g->init_len, AGC_BANK_WORDS);
                break;
            }
            rom_open_chunk(c, AGC_CHUNK_DATA);
        }
        bind_lbl(c, c->syms[i].lbl);
        for (int k = 0; k < g->init_len; k++) {
            emit(c, (uint16_t)(uint8_t)g->init_data[k]);
        }
        if (add_nul) emit(c, 0u);
        if (banked) rom_close_chunk(c);
    }
    if (c->err) return false;

    /* 5. Close the last chunk (constant pool), place every chunk, resolve labels */
    if (banked) {
        if (!rom_layout(c)) return false;
    } else {
        rom_close_chunk(c);
        if (c->err) return false;
        (void)rom_place_fixed(c);
    }
    return rom_resolve(c) && rom_build_image(c);
}

static void free_cg(agc_cg_t *c) {
    free(c->rom);
    free(c->img);
    free(c->chunks);
    free(c->lbls);
    free(c->fixups);
    free(c->consts);
    free(c->aconsts);
    free(c->syms);
    free(c->fn_lbls);
    free(c->sw_cases);
    free(c->xtmps);
}

/* 固定の領域（2,048 語）に収まればそのまま、収まらなければ 36 バンクに分けて組む */
static bool compile_program(agc_cg_t *c, const sgcc_unit_t *unit, sgcc_diag_t *diag) {
    if (unit->target == &g_sgcc_target_agc_64k) return compile_unit(c, unit, diag, true, true);
    if (compile_unit(c, unit, diag, false, false)) return true;
    if (!c->over) return false;
    free_cg(c);
    return compile_unit(c, unit, diag, true, false);
}

/* 1 語を実機の ROM（ロープ）の形にする: 上 15 ビットがデータ、最下位が奇数パリティ */
static uint16_t agc_rope_word(uint16_t w15) {
    unsigned int p = 1u;
    for (unsigned int b = 0; b < 15u; b++) p ^= (w15 >> b) & 1u;
    return (uint16_t)((w15 << 1) | p);
}

static bool tagc_emit_file(const sgcc_unit_t *unit, const sgcc_opts_t *opts,
                           const char *out_path, sgcc_diag_t *diag) {
    agc_cg_t *cg = (agc_cg_t *)calloc(1, sizeof(agc_cg_t));
    if (!cg) {
        sgcc_error(diag, NULL, 0, "agc: out of memory");
        return false;
    }
    bool ok = compile_program(cg, unit, diag);
    if (ok) {
        FILE *fp = fopen(out_path, "wb");
        if (!fp) {
            sgcc_error(diag, NULL, 0, "agc: cannot open '%s' for writing", out_path);
            ok = false;
        } else {
            /* 既定は使った所まで。rope は実機の大きさ（36,864 語）を丸ごと */
            const bool rope = opts && opts->agc_rope;
            const uint32_t n = rope ? AGC_ROM_WORDS : cg->img_words;
            if (cg->ext) {
                /* 版 1・ROM のバンクの数・RAM のバンクの数（上位から 2 バイト） */
                static const uint8_t k_head[AGC_X_HEADER] = {
                    0x89u, 'A', 'G', 'X', 1u, AGC_X_ROM_BANKS, 1u, 0u
                };
                if (fwrite(k_head, 1, sizeof k_head, fp) != sizeof k_head) ok = false;
            }
            for (uint32_t i = 0; i < n && ok; i++) {
                /* ちょうど 36,864 語の flat は、読む側がバンク 0 から順とみなす */
                uint32_t at = i;
                if (!rope && !cg->ext && n == AGC_ROM_WORDS) {
                    at = rom_slot_bank(i / AGC_BANK_WORDS) * AGC_BANK_WORDS + i % AGC_BANK_WORDS;
                }
                uint16_t w = rope ? agc_rope_word(cg->img[at]) : cg->img[at];
                const uint8_t b[2] = { (uint8_t)(w >> 8), (uint8_t)(w & 0xFFu) };
                if (fwrite(b, 1, 2, fp) != 2) { ok = false; break; }
            }
            if (fclose(fp) != 0) ok = false;
            if (!ok) sgcc_error(diag, NULL, 0, "agc: write error on '%s'", out_path);
        }
    }
    free_cg(cg);
    free(cg);
    return ok;
}

/* バンク 1 つ（slot = 書き出す順）の語を、逆アセンブルの注記つきで書く */
static void emit_asm_bank(const agc_cg_t *cg, uint32_t slot, FILE *out) {
    const uint32_t bank = rom_slot_bank(slot);
    const uint16_t *w = &cg->img[slot * AGC_BANK_WORDS];
    const unsigned int org = rom_addr12(bank * AGC_BANK_WORDS);
    uint8_t bytes[4] = { 0 };
    uint32_t n = cg->img_words - slot * AGC_BANK_WORDS; /* 最後のバンクは使った所まで */

    if (n > AGC_BANK_WORDS) {
        n = AGC_BANK_WORDS;
        while (n > 0u && w[n - 1u] == 0u) n--;
    }
    if (n == 0u) return;
    if (slot == 0u) fprintf(out, "        SETLOC  04000\n");
    else fprintf(out, "        BANK    %02o\n", (unsigned)bank);
    for (uint32_t i = 0; i < n;) {
        uint32_t pair = (i + 1u < n) ? 2u : 1u;
        for (uint32_t k = 0; k < pair; k++) {
            bytes[k * 2u]      = (uint8_t)(w[i + k] >> 8);
            bytes[k * 2u + 1u] = (uint8_t)(w[i + k] & 0xFFu);
        }
        fdis_insn_t ins;
        fdis_decode(FDIS_AGC, bytes, pair * 2u, i * 2u, &ins);
        uint32_t len = (ins.len == 4u) ? 2u : 1u;
        for (uint32_t k = 0; k < len; k++) {
            fprintf(out, "        OCT     %05o           # ", (unsigned)w[i + k]);
            if (slot > 1u) fprintf(out, "%02o,", (unsigned)bank);
            fprintf(out, k == 0u ? "%04o: %s\n" : "%04o:\n", org + (unsigned)(i + k), ins.text);
        }
        i += len;
    }
}

static bool tagc_emit_asm(const sgcc_unit_t *unit, const sgcc_opts_t *opts,
                          FILE *out, sgcc_diag_t *diag) {
    (void)opts;
    agc_cg_t *cg = (agc_cg_t *)calloc(1, sizeof(agc_cg_t));
    if (!cg) {
        sgcc_error(diag, NULL, 0, "agc: out of memory");
        return false;
    }
    bool ok = compile_program(cg, unit, diag);
    if (ok && out) {
        fprintf(out, "# sgcc Apollo AGC Block II assembly (%lu of %u ROM words)\n",
                (unsigned long)cg->rom_used, rom_max_banks(cg) * AGC_BANK_WORDS);
        if (cg->ext) fprintf(out, "# assemble with: sgas --target=agc-64k\n");
        for (uint32_t slot = 0; slot * AGC_BANK_WORDS < cg->img_words; slot++) {
            emit_asm_bank(cg, slot, out);
        }
    }
    free_cg(cg);
    free(cg);
    return ok;
}

static const char *const k_agc_predefs[] = {
    "__AGC__=1",
    "__SGCC_AGC__=1",
    "__APOLLO_AGC__=1",
    "__SIZEOF_INT__=2",
    "__SIZEOF_LONG__=2",
    "__SIZEOF_POINTER__=2",
    NULL
};

static const char *const k_agc_64k_predefs[] = {
    "__AGC__=1",
    "__AGC_64K__=1",
    "__SGCC_AGC__=1",
    "__APOLLO_AGC__=1",
    "__SIZEOF_INT__=2",
    "__SIZEOF_LONG__=2",
    "__SIZEOF_POINTER__=2",
    NULL
};

const sgcc_target_t g_sgcc_target_agc = {
    .name = "agc",
    .desc = "Apollo Guidance Computer Block II (15-bit 1's comp) -> .agc",
    .ptr_size = 2,
    .ptr_align = 2,
    .long_size = 2,
    .long_align = 2,
    .int_size = 2,
    .int_align = 2,
    .double_align = 2,
    .is_little_endian = false,
    .char_is_unsigned = false,
    .out_ext = ".agc",
    .predef_macros = k_agc_predefs,
    .emit_file = tagc_emit_file,
    .emit_asm = tagc_emit_asm,
    .build_object = NULL,
};

const sgcc_target_t g_sgcc_target_agc_64k = {
    .name = "agc-64k",
    .desc = "AGC Block II with 64K words of ROM and RAM (sgnano comrun only) -> .agc",
    .ptr_size = 2,
    .ptr_align = 2,
    .long_size = 2,
    .long_align = 2,
    .int_size = 2,
    .int_align = 2,
    .double_align = 2,
    .is_little_endian = false,
    .char_is_unsigned = false,
    .out_ext = ".agc",
    .predef_macros = k_agc_64k_predefs,
    .emit_file = tagc_emit_file,
    .emit_asm = tagc_emit_asm,
    .build_object = NULL,
};
