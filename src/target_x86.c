// target_x86.c — Intel 8086/80186/80286（16 ビット DOS .COM）バックエンド
// 2026-12-15 (MIT License)
//
//   sgcc --target=x86 --cpu=8086|186|286 --fpu=none|8087|287 file.c -o file.com
//
// いまは .COM のみ。小さなモデル（CS=DS=ES=SS の 1 セグメント、near 16 ビット
// ポインタ）で、関数の引数は全部スタックに積む（呼ぶ側が片づける）。int は 16 ビット、
// long は 32 ビット。浮動小数点は --fpu=8087/287 のときだけ x87 で生成し、
// --fpu=none で浮動小数点を使うとエラーにする。
#include "sgcc.h"
#include "sgcc_link.h"
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- 動的バイトバッファ ----
typedef struct {
    uint8_t *data;
    uint32_t len, cap;
    // -O1 / -Os のためのもの（sgcc_x86_opt.inc）
    uint32_t *j; // 分岐の位置（最上位ビット = 条件つき）
    uint32_t n_j, cap_j;
    uint32_t ax_at, zf_at; // len がこの値のままなら、AX に局所変数 ax_d・ZF に AX の真偽がある
    int ax_d, ax_size;
} xbuf_t;

static void xb_reserve(xbuf_t *b, uint32_t add) {
    if (b->len + add <= b->cap) return;
    uint32_t nc = b->cap ? b->cap * 2u : 4096u;
    while (nc < b->len + add) nc *= 2u;
    uint8_t *nd = (uint8_t *)realloc(b->data, nc);
    if (!nd) return;
    b->data = nd;
    b->cap = nc;
}

static void xb8(xbuf_t *b, uint8_t v) {
    xb_reserve(b, 1);
    b->data[b->len++] = v;
}
static void xb16(xbuf_t *b, uint16_t v) {
    xb8(b, (uint8_t)(v & 0xFFu));
    xb8(b, (uint8_t)(v >> 8));
}
static void xb_patch16(xbuf_t *b, uint32_t off, uint16_t v) {
    b->data[off] = (uint8_t)(v & 0xFFu);
    b->data[off + 1] = (uint8_t)(v >> 8);
}
static void xb_align2(xbuf_t *b) {
    if (b->len & 1u) xb8(b, 0x90u); // NOP
}

static void xb_note_jump(xbuf_t *b, uint32_t at) {
    if (b->n_j >= b->cap_j) {
        const uint32_t nc = ((b->cap_j != 0u) ? (b->cap_j * 2u) : 64u);
        uint32_t *nj = (uint32_t *)realloc(b->j, (nc * sizeof(uint32_t)));
        if (nj == NULL) return;
        b->j = nj;
        b->cap_j = nc;
    }
    b->j[b->n_j++] = at;
}

// ---- x86 の世代・FPU・メモリモデル ----
typedef enum {
    X86_CPU_8086 = 0,
    X86_CPU_186 = 1,
    X86_CPU_286 = 2,
    X86_CPU_V20 = 3, // NEC V20/V30 (80186 + bit/BCD/bitfield/BRKEM/REPC/REPNC)
    X86_CPU_V25 = 4, // NEC V25/V35 (V30 without BRKEM + STOP/FINT/RETRBI/MOVSPA/MOVSPB/TSKSW/BRKCS/BTCLR)
    X86_CPU_V33 = 5  // NEC V33/V53 (V30 without BRKEM + BRKXA/RETXA 16MB XA)
} x86_cpu_t;
typedef enum { X86_FPU_NONE = 0, X86_FPU_8087 = 1, X86_FPU_287 = 2 } x86_fpu_t;
typedef enum {
    X86_MODEL_TINY = 0,
    X86_MODEL_SMALL = 1,
    X86_MODEL_COMPACT = 2,
    X86_MODEL_MEDIUM = 3,
    X86_MODEL_LARGE = 4,
    X86_MODEL_HUGE = 5
} x86_model_t;

static bool eq_ci(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return false;
        a++;
        b++;
    }
    return (*a == 0 && *b == 0);
}

static bool x86_parse_opts(const sgcc_opts_t *opts, x86_cpu_t *cpu, x86_fpu_t *fpu,
                           sgcc_diag_t *diag) {
    *cpu = X86_CPU_8086;
    *fpu = X86_FPU_NONE;
    if (opts && opts->cpu_name && *opts->cpu_name) {
        if (eq_ci(opts->cpu_name, "8086") || eq_ci(opts->cpu_name, "i8086") ||
            eq_ci(opts->cpu_name, "86")) {
            *cpu = X86_CPU_8086;
        } else if (eq_ci(opts->cpu_name, "186") || eq_ci(opts->cpu_name, "80186") ||
                   eq_ci(opts->cpu_name, "i186")) {
            *cpu = X86_CPU_186;
        } else if (eq_ci(opts->cpu_name, "286") || eq_ci(opts->cpu_name, "80286") ||
                   eq_ci(opts->cpu_name, "i286")) {
            *cpu = X86_CPU_286;
        } else if (eq_ci(opts->cpu_name, "v20") || eq_ci(opts->cpu_name, "v30") ||
                   eq_ci(opts->cpu_name, "nec-v20") || eq_ci(opts->cpu_name, "nec-v30")) {
            *cpu = X86_CPU_V20;
        } else if (eq_ci(opts->cpu_name, "v25") || eq_ci(opts->cpu_name, "v35") ||
                   eq_ci(opts->cpu_name, "nec-v25") || eq_ci(opts->cpu_name, "nec-v35")) {
            *cpu = X86_CPU_V25;
        } else if (eq_ci(opts->cpu_name, "v33") || eq_ci(opts->cpu_name, "v33a") ||
                   eq_ci(opts->cpu_name, "v53") || eq_ci(opts->cpu_name, "v53a") ||
                   eq_ci(opts->cpu_name, "nec-v33") || eq_ci(opts->cpu_name, "nec-v53")) {
            *cpu = X86_CPU_V33;
        } else {
            sgcc_error(diag, NULL, 0,
                       "x86: unknown CPU '%s' (use 8086, 186, 286, v20/v30, v25/v35, or v33/v53)", opts->cpu_name);
            return false;
        }
    }
    if (opts && opts->fpu_name && *opts->fpu_name) {
        if (eq_ci(opts->fpu_name, "none") || eq_ci(opts->fpu_name, "no") ||
            eq_ci(opts->fpu_name, "off") || eq_ci(opts->fpu_name, "0")) {
            *fpu = X86_FPU_NONE;
        } else if (eq_ci(opts->fpu_name, "8087")) {
            *fpu = X86_FPU_8087;
        } else if (eq_ci(opts->fpu_name, "87") || eq_ci(opts->fpu_name, "on") ||
                   eq_ci(opts->fpu_name, "yes") || eq_ci(opts->fpu_name, "1")) {
            *fpu = (*cpu == X86_CPU_286) ? X86_FPU_287 : X86_FPU_8087;
        } else if (eq_ci(opts->fpu_name, "287")) {
            *fpu = X86_FPU_287;
        } else {
            sgcc_error(diag, NULL, 0,
                       "x86: unknown FPU '%s' (use none, 8087 or 287)", opts->fpu_name);
            return false;
        }
    }
    return true;
}

// ---- .COM の配置 ----
// ファイルの先頭がセグメントの 0x100。コード・初期値ありデータ・bss の順。
#define X86_COM_BASE 0x100u
#define X86_COM_LIMIT 0xF000u // スタック（SP=0xFFFE）とぶつからない上限の目安
// .EXE（small モデル）: コードは CS:0x100 から（CS = 読み込み先 - 0x10 で、番地は .COM と同じ）、
// データ・bss・スタックは別の 1 セグメント（DS = SS）。データは DS:0x10 から。
#define X86_EXE_DATA_BASE 0x10u

typedef enum {
    X86_FIX_ABS16 = 0,
    X86_FIX_REL16 = 1,
    X86_FIX_FPCONST = 2,      // 浮動小数点の定数（addend は fpdata の中の位置）
    X86_FIX_SEG16 = 3,        // 16-bit segment paragraph (MZ reloc)
    X86_FIX_FAR_CALL = 4,     // 4-byte off16:seg16 for CALL FAR / JMP FAR (MZ reloc at +2)
    X86_FIX_FAR_PTR = 5,      // 4-byte off16:seg16 in data (MZ reloc at +2)
    X86_FIX_LOAD_FAR_PTR = 6, // MOV AX,off16 (+1); MOV DX,seg16 (+4, MZ reloc)
    X86_FIX_MED_THUNK = 7,    // Medium model 16-bit thunk offset in CSEG[0]
    X86_FIX_NE_IMPORT = 8     // Win16 NE CALL FAR import (sym="MOD:ord")
} x86_fix_kind_t;

typedef struct x86_fixup {
    uint32_t off; // 書き換える位置（コードまたはデータ）
    x86_fix_kind_t kind;
    bool in_data;
    int seg_idx;  // code/data segment index for multi-segment .EXE
    char *sym;
    int32_t addend;
    struct x86_fixup *next;
} x86_fixup_t;

typedef struct {
    xbuf_t buf;
    uint16_t para;
} x86_seg_t;

typedef struct {
    const char *name;
    int seg_idx;        // code: cseg idx; data: dseg idx; bss: -1
    uint16_t para;      // resolved paragraph relative to MZ load seg
    uint16_t off;       // offset within segment
    bool is_func;
    uint16_t thunk_off; // medium model: CSEG[0] thunk offset
} x86_msym_t;

typedef struct {
    uint16_t off;
    uint16_t seg;
} x86_mz_reloc_t;

struct x86_dyn_rt_sym;

typedef struct {
    const char *name;
    uint32_t addr;
} x86_label_t;

typedef struct {
    const char *name;
    uint32_t inst_off;
} x86_goto_t;

typedef struct {
    const sgcc_node_t *node;
    uint32_t j_off;
    bool is_default;
} x86_sw_patch_t;

#define X86_MAX_CASES 1024 // 入れ子の switch を合わせた case の数
#define X86_MAX_LABELS 256
#define X86_MAX_LOOPS 64

typedef struct {
    const sgcc_unit_t *unit;
    sgcc_diag_t *diag;
    const sgcc_opts_t *opts;
    x86_cpu_t cpu;
    x86_fpu_t fpu;
    x86_model_t model;
    bool exe_mode;
    bool multi_exe; // compact / medium / large / huge (or x86-ne)
    bool ne_mode;   // 16-bit Windows NE .EXE / .DLL
    bool far_code;
    bool far_data;
    bool huge_data;
    int ptr_bytes;
    int arg_base_off;
    int cur_cseg;
    x86_seg_t *csegs;
    int n_csegs, cap_csegs;
    x86_seg_t *dsegs;
    int n_dsegs, cap_dsegs;
    x86_msym_t *msyms;
    int n_msyms, cap_msyms;
    x86_mz_reloc_t *mz_relocs;
    int n_mz_relocs, cap_mz_relocs;
    void *dyn_rt;
    int n_dyn_rt, cap_dyn_rt;
    uint32_t addr_heap_cur;
    uint32_t addr_heap_end;
    uint32_t startup_heap_cur_off;
    uint32_t startup_ebss_para_off;
    uint32_t startup_ebss_nparas_off;

    xbuf_t code;
    xbuf_t data;
    xbuf_t fpdata;

    x86_fixup_t *fixups;

    uint32_t *ret_jumps;
    uint32_t n_ret, cap_ret;
    uint32_t *break_jumps[X86_MAX_LOOPS];
    uint32_t n_break[X86_MAX_LOOPS], cap_break[X86_MAX_LOOPS];
    uint32_t *cont_jumps[X86_MAX_LOOPS];
    uint32_t n_cont[X86_MAX_LOOPS], cap_cont[X86_MAX_LOOPS];
    bool is_switch_frame[X86_MAX_LOOPS];
    int loop_depth;

    x86_label_t labels[X86_MAX_LABELS];
    int n_labels;
    x86_goto_t gotos[X86_MAX_LABELS];
    int n_gotos;

    x86_sw_patch_t sw_patches[X86_MAX_CASES + 16]; // 後ろの 16 は default の分
    int n_sw_patches;

    const sgcc_type_t *cur_ret_ty;
    uint32_t cur_va_off;
    int fp_depth; // current x87 register stack depth (0..7) for spill decisions

    // -O1 / -Os（sgcc_x86_opt.inc）
    int opt;
    bool fo;                        // いまの関数を新しい形で出している
    uint32_t *ol;                   // 札の番地
    uint32_t n_ol, cap_ol;
    uint32_t *op;                   // 分岐の位置と札の番号の組
    uint32_t n_op, cap_op;
    int obrk[X86_MAX_LOOPS];
    int ocont[X86_MAX_LOOPS];

    // 最終配置で決まるもの
    uint32_t data_file_off; // データのファイル内の位置
    uint32_t data_len;
    uint32_t bss_start; // セグメント内の番地
    uint32_t bss_size;
    uint32_t rt_base; // ランタイムのコード内の位置
    uint32_t fp_base_addr; // 浮動小数点の定数の並びのセグメント内番地
    uint32_t startup_bss_start_off;
    uint32_t startup_bss_words_off;
    uint32_t startup_main_call_off;
    uint32_t startup_dseg_off; // EXE: MOV AX, imm16（データセグメント）の位置
    uint32_t addr_stdin;
    uint32_t addr_stdout;
    uint32_t addr_stderr;
    uint32_t addr_errno;
    uint32_t addr_sig_tbl;
    uint32_t addr_image_end; // 像と .bss の終わり（__bss_end）

    // リンカースクリプト（-T）のときの断片と ELF オブジェクト（-c）
    bool link_mode;
    bool object_mode;
    sgcc_link_script_t *link_script;
    sgcc_link_chunk_t *chunks;
    uint32_t *chunk_old;
    uint8_t *chunk_kind; // 0 = code、1 = data、2 = bss
    int n_chunks, cap_chunks;
    int startup_chunk, runtime_chunk, fp_chunk, builtins_chunk;
    uint32_t old_data_base, old_bss_base;
} x86_ctx_t;

static void x86_error(x86_ctx_t *c, const sgcc_node_t *n, const char *fmt, ...)
    SGCC_PRINTF_ATTR(3, 4);
static void x86_error(x86_ctx_t *c, const sgcc_node_t *n, const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    sgcc_error(c->diag, NULL, n ? n->line : 0, "%s", buf);
}

static void u32_vec_push(uint32_t **arr, uint32_t *n, uint32_t *cap, uint32_t v) {
    if (*n >= *cap) {
        uint32_t nc = *cap ? *cap * 2u : 64u;
        uint32_t *na = (uint32_t *)realloc(*arr, (size_t)nc * sizeof(uint32_t));
        if (!na) return;
        *arr = na;
        *cap = nc;
    }
    (*arr)[(*n)++] = v;
}

static void add_fix_seg(x86_ctx_t *c, uint32_t off, x86_fix_kind_t kind, bool in_data,
                        int seg_idx, const char *sym, int32_t addend) {
    x86_fixup_t *f = (x86_fixup_t *)calloc(1, sizeof(x86_fixup_t));
    if (!f) return;
    f->off = off;
    f->kind = kind;
    f->in_data = in_data;
    f->seg_idx = seg_idx;
    size_t l = strlen(sym);
    f->sym = (char *)malloc(l + 1);
    if (f->sym) memcpy(f->sym, sym, l + 1);
    f->addend = addend;
    f->next = c->fixups;
    c->fixups = f;
}

static void add_fix(x86_ctx_t *c, uint32_t off, x86_fix_kind_t kind, bool in_data,
                    const char *sym, int32_t addend) {
    add_fix_seg(c, off, kind, in_data, in_data ? 0 : c->cur_cseg, sym, addend);
}


// ---- x86 命令の小道具（すべて 8086 の範囲。CPU 世代で使えるものだけ選ぶ）----
enum {
    R_AX = 0, R_CX = 1, R_DX = 2, R_BX = 3,
    R_SP = 4, R_BP = 5, R_SI = 6, R_DI = 7
};

static void xb_push_reg(xbuf_t *b, int r) { xb8(b, (uint8_t)(0x50u + (uint8_t)r)); }
static void xb_pop_reg(xbuf_t *b, int r) { xb8(b, (uint8_t)(0x58u + (uint8_t)r)); }
static void xb_mov_reg_imm16(xbuf_t *b, int r, uint16_t v) {
    xb8(b, (uint8_t)(0xB8u + (uint8_t)r));
    xb16(b, v);
}
static void xb_mov_rr(xbuf_t *b, int dst, int src) {
    xb8(b, 0x89u);
    xb8(b, (uint8_t)(0xC0u | ((uint8_t)src << 3) | (uint8_t)dst));
}
static void xb_alu_rr(xbuf_t *b, uint8_t op, int dst, int src) {
    xb8(b, op);
    xb8(b, (uint8_t)(0xC0u | ((uint8_t)src << 3) | (uint8_t)dst));
}
static void xb_alu_ax_imm16(xbuf_t *b, uint8_t op, uint16_t v) {
    xb8(b, op);
    xb16(b, v);
}
static void xb_lea_ax_bp(xbuf_t *b, uint16_t disp) {
    xb8(b, 0x8Du);
    xb8(b, 0x86u); // mod=10, reg=AX, rm=BP
    xb16(b, disp);
}
static void xb_mov_ax_mem_bp(xbuf_t *b, uint16_t disp) {
    xb8(b, 0x8Bu);
    xb8(b, 0x86u);
    xb16(b, disp);
}
static void xb_mov_ax_mem_bx(xbuf_t *b) { xb8(b, 0x8Bu); xb8(b, 0x07u); }
static void xb_mov_mem_bx_ax(xbuf_t *b) { xb8(b, 0x89u); xb8(b, 0x07u); }
static void xb_mov_al_mem_bx(xbuf_t *b) { xb8(b, 0x8Au); xb8(b, 0x07u); }
static void xb_mov_mem_bx_al(xbuf_t *b) { xb8(b, 0x88u); xb8(b, 0x07u); }
static void xb_mov_ax_mem_bx_disp8(xbuf_t *b, uint8_t disp) {
    xb8(b, 0x8Bu);
    xb8(b, 0x47u);
    xb8(b, disp);
}
static void xb_mov_dx_mem_bx_disp8(xbuf_t *b, uint8_t disp) {
    xb8(b, 0x8Bu);
    xb8(b, 0x57u);
    xb8(b, disp);
}
static void xb_mov_mem_bx_disp8_dx(xbuf_t *b, uint8_t disp) {
    xb8(b, 0x89u);
    xb8(b, 0x57u);
    xb8(b, disp);
}
static void xb_mov_bx_sp(xbuf_t *b) { xb8(b, 0x89u); xb8(b, 0xE3u); }
static void xb_sub_sp_imm16(xbuf_t *b, uint16_t v) {
    xb8(b, 0x81u); xb8(b, 0xECu); xb16(b, v);
}
static void xb_add_sp_imm16(xbuf_t *b, uint16_t v) {
    xb8(b, 0x81u); xb8(b, 0xC4u); xb16(b, v);
}
static void xb_cbw(xbuf_t *b) { xb8(b, 0x98u); }
static void xb_cwd(xbuf_t *b) { xb8(b, 0x99u); }

// 16 ビットの比較結果を AX=0/1 にする。CX との CMP 直後に使う。
static void xb_setcc_16(xbuf_t *b, int cond) {
    xb_mov_reg_imm16(b, R_AX, 0); // MOV AX,0（フラグは変えない）
    xb8(b, (uint8_t)(0x70u + (uint8_t)(cond ^ 1))); // J<!cond> short
    xb8(b, 0x03u);                                  // 3 バイト先（MOV AX,1）へ
    xb_mov_reg_imm16(b, R_AX, 1);
}

// 近い Jcc / JMP / CALL（rel16）を置き、あとで埋める
static uint32_t xb_jmp_placeholder(xbuf_t *b) {
    uint32_t off = b->len;
    xb_note_jump(b, off);
    xb8(b, 0xE9u);
    xb16(b, 0);
    return off;
}
// 8086/286 には近い Jcc（0F 8x）が無いので、逆の短い Jcc で JMP rel16 を飛ばす:
//   J!cond short +3 ; JMP rel16 target
static uint32_t xb_jcc_placeholder(xbuf_t *b, int cond) {
    xb8(b, (uint8_t)(0x70u + (uint8_t)(cond ^ 1)));
    xb8(b, 0x03u);
    uint32_t off = b->len;
    xb_note_jump(b, (off | 0x80000000u));
    xb8(b, 0xE9u);
    xb16(b, 0);
    return off;
}
static uint32_t xb_call_placeholder(xbuf_t *b) {
    uint32_t off = b->len;
    xb8(b, 0xE8u);
    xb16(b, 0);
    return off;
}
static void xb_patch_rel16(xbuf_t *b, uint32_t inst_off, uint32_t target) {
    int32_t d = (int32_t)target - (int32_t)(inst_off + 3u);
    if (target == b->len) { // ここで合流する
        b->ax_at = 0xFFFFFFFFu;
        b->zf_at = 0xFFFFFFFFu;
    }
    xb_patch16(b, inst_off + 1u, (uint16_t)d);
}
static void xb_patch_jcc16(xbuf_t *b, uint32_t inst_off, uint32_t target) {
    xb_patch_rel16(b, inst_off, target);
}

static void ne_emit_import_call(x86_ctx_t *c, const char *mod, uint16_t ord) {
    char sym[64];
    snprintf(sym, sizeof sym, "%s:%u", mod, (unsigned)ord);
    uint32_t co = c->code.len;
    xb8(&c->code, 0x9Au); // CALL FAR 0000:FFFF (NE POINTER32 IMPORTORDINAL)
    xb16(&c->code, 0xFFFFu);
    xb16(&c->code, 0x0000u);
    add_fix(c, co, X86_FIX_NE_IMPORT, false, sym, 0);
}

// ---- 実行時の関数（x86_runtime.s を as で組み、そのバイト列）----
#include "target_x86_rt.inc"
#include "target_x86_dynrt.inc"

// ---- 型の幅 ----
static bool ty_is_i64(const sgcc_type_t *t) { return t && t->kind == TY_LLONG; }
static bool ty_is_fp(const sgcc_type_t *t) {
    return t && (t->kind == TY_FLOAT || t->kind == TY_DOUBLE);
}
static bool ty_is_mem_c(const x86_ctx_t *c, const sgcc_type_t *t) {
    if (!t) return false;
    if (c->fpu != X86_FPU_NONE && (t->kind == TY_FLOAT || t->kind == TY_DOUBLE)) return false;
    return (t->kind == TY_LLONG || t->kind == TY_FLOAT ||
            t->kind == TY_DOUBLE || t->kind == TY_COMPLEX);
}
static bool ty_is_agg_c(const x86_ctx_t *c, const sgcc_type_t *t) {
    if (!t) return false;
    if (c->fpu != X86_FPU_NONE && (t->kind == TY_FLOAT || t->kind == TY_DOUBLE)) return false;
    return (t->kind == TY_STRUCT || t->kind == TY_UNION ||
            t->kind == TY_ARRAY || t->kind == TY_FUNC ||
            t->kind == TY_LLONG || t->kind == TY_FLOAT ||
            t->kind == TY_DOUBLE || t->kind == TY_COMPLEX);
}
static bool ty_is_mem(const sgcc_type_t *t) {
    return t && (t->kind == TY_LLONG || t->kind == TY_FLOAT ||
                 t->kind == TY_DOUBLE || t->kind == TY_COMPLEX);
}
static bool ty_is_agg(const sgcc_type_t *t) {
    return t && (t->kind == TY_STRUCT || t->kind == TY_UNION ||
                 t->kind == TY_ARRAY || t->kind == TY_FUNC ||
                 t->kind == TY_LLONG || t->kind == TY_FLOAT ||
                 t->kind == TY_DOUBLE || t->kind == TY_COMPLEX);
}
static bool ty_is_ptr_like(const sgcc_type_t *t) {
    return t && (t->kind == TY_PTR || t->kind == TY_ARRAY);
}
static int ty_bytes(const sgcc_type_t *t) {
    if (!t) return 2;
    if (t->kind == TY_PTR || t->kind == TY_ARRAY || t->kind == TY_FUNC)
        return 2;
    return t->size;
}
static int ty_bytes_c(const x86_ctx_t *c, const sgcc_type_t *t) {
    if (!t) return 2;
    if (t->kind == TY_PTR || t->kind == TY_ARRAY || t->kind == TY_FUNC)
        return c->ptr_bytes;
    return t->size;
}
static bool ty_is_unsigned(const sgcc_type_t *t) {
    return t && t->is_unsigned;
}
static bool expr_is_32_c(const x86_ctx_t *c, const sgcc_node_t *n) {
    return n && n->ty && ty_bytes_c(c, n->ty) == 4;
}

static void emit_call_sym(x86_ctx_t *c, const char *sym) {
    if (c->far_code) {
        uint32_t co = c->code.len;
        xb8(&c->code, 0x9Au); // CALL FAR off16:seg16
        xb16(&c->code, 0);
        xb16(&c->code, 0);
        add_fix(c, co, X86_FIX_FAR_CALL, false, sym, 0);
    } else {
        uint32_t co = xb_call_placeholder(&c->code);
        add_fix(c, co, X86_FIX_REL16, false, sym, 0);
    }
}

static const sgcc_type_t k_ty_int_x86 = {
    .kind = TY_INT, .size = 2, .align = 2, .is_unsigned = false};
static const sgcc_type_t k_ty_long32_x86 = {
    .kind = TY_LONG, .size = 4, .align = 2, .is_unsigned = false};
static const sgcc_type_t k_ty_ulong32_x86 = {
    .kind = TY_LONG, .size = 4, .align = 2, .is_unsigned = true};
static const sgcc_type_t k_ty_float_x86 = {
    .kind = TY_FLOAT, .size = 4, .align = 2, .is_unsigned = false};
static const sgcc_type_t k_ty_double_x86 = {
    .kind = TY_DOUBLE, .size = 8, .align = 2, .is_unsigned = false};

static bool common_is_unsigned(const sgcc_type_t *a, const sgcc_type_t *b) {
    // int より狭い型は、符号なしでも int に上がる（2026-12-18 に直した）
    if (a && a->size < 2) a = &k_ty_int_x86;
    if (b && b->size < 2) b = &k_ty_int_x86;
    if (!a) return (b && b->is_unsigned);
    if (!b) return a->is_unsigned;
    if (a->size != b->size) return (a->size > b->size) ? a->is_unsigned : b->is_unsigned;
    return (a->is_unsigned || b->is_unsigned);
}

static const sgcc_type_t *call_func_type(const sgcc_node_t *n) {
    const sgcc_type_t *t = NULL;
    if (n->var && n->var->ty) t = n->var->ty;
    else if (n->lhs && n->lhs->ty) t = n->lhs->ty;
    if (t && t->kind == TY_PTR) t = t->base;
    return (t && t->kind == TY_FUNC) ? t : NULL;
}

static void gen_expr(x86_ctx_t *c, const sgcc_node_t *n);
static void gen_stmt(x86_ctx_t *c, const sgcc_node_t *n);
static void gen_addr(x86_ctx_t *c, const sgcc_node_t *n);
static sgcc_obj_t *x86_find_global2(const sgcc_unit_t *u, const char *name);

static bool x86_fpu_on(const x86_ctx_t *c) { return c->fpu != X86_FPU_NONE; }

// 8087 requires explicit FWAIT (9B) before waiting ESC instructions; 80287 auto-syncs via BUSY#
static void xb_fwait(x86_ctx_t *c) {
    if (c->fpu == X86_FPU_8087) xb8(&c->code, 0x9Bu);
}
// Both 8087 and 80287 need FWAIT before CPU reads memory written by the coprocessor
static void xb_fwait_mem(x86_ctx_t *c) {
    xb8(&c->code, 0x9Bu);
}
static void emit_fp_pop(x86_ctx_t *c) {
    xb_fwait(c);
    xb8(&c->code, 0xDDu); xb8(&c->code, 0xD8u); // FSTP ST(0)
}
// Load x87 status word into AX: 80287 uses FNSTSW AX (DF E0), 8087 stores via memory (DD /7)
static void emit_fp_stsw_ax(x86_ctx_t *c) {
    if (c->fpu == X86_FPU_287) {
        xb8(&c->code, 0xDFu); xb8(&c->code, 0xE0u); // FNSTSW AX (80287+)
    } else {
        xb_sub_sp_imm16(&c->code, 2);
        xb_mov_bx_sp(&c->code);
        xb_fwait(c);
        if (c->multi_exe) xb8(&c->code, 0x36u); // SS:
        xb8(&c->code, 0xDDu); xb8(&c->code, 0x3Fu); // FNSTSW word [BX]
        xb_fwait_mem(c);
        if (c->multi_exe) xb8(&c->code, 0x36u); // SS:
        xb_mov_ax_mem_bx(&c->code);
        xb_add_sp_imm16(&c->code, 2);
    }
}

// 条件のための「0 かどうか」。ZF=1 のとき 0（浮動小数点では NaN は 0 でない）
static void emit_test_zero(x86_ctx_t *c, const sgcc_type_t *ty) {
    if (ty_is_fp(ty)) {
        if (!x86_fpu_on(c)) {
            x86_error(c, NULL, "floating point requires --fpu=8087 or --fpu=287");
            return;
        }
        xb_fwait(c);
        xb8(&c->code, 0xD9u); xb8(&c->code, 0xE4u); // FTST
        emit_fp_stsw_ax(c);
        xb_alu_ax_imm16(&c->code, 0x25u, 0x4500u);   // AND AX,C3|C2|C0
        xb_alu_ax_imm16(&c->code, 0x3Du, 0x4000u);   // CMP AX,C3（0 のときだけ等しい）
        emit_fp_pop(c);                              // FSTP ST(0)（フラグを変えない）
    } else if (ty_bytes_c(c, ty) == 4) {
        xb_mov_rr(&c->code, R_CX, R_AX);
        xb_alu_rr(&c->code, 0x0Bu, R_CX, R_DX); // OR CX,DX
    } else {
        xb_alu_rr(&c->code, 0x09u, R_AX, R_AX); // OR AX,AX
    }
}

// 浮動小数点の値を x87 の ST(0) に置く。+0.0/+1.0 は FLDZ/FLD1、その他は fpdata（DGROUP / DS 内）。
static void emit_fp_const(x86_ctx_t *c, double val, const sgcc_type_t *ty) {
    uint64_t dbits = 0;
    memcpy(&dbits, &val, 8);
    if (dbits == 0u) {
        xb_fwait(c);
        xb8(&c->code, 0xD9u); xb8(&c->code, 0xEEu); // FLDZ (+0.0)
        return;
    }
    if (dbits == 0x3FF0000000000000ULL) {
        xb_fwait(c);
        xb8(&c->code, 0xD9u); xb8(&c->code, 0xE8u); // FLD1 (+1.0)
        return;
    }
    uint32_t off = c->fpdata.len;
    if (ty->kind == TY_FLOAT) {
        uint32_t bits = sgcc_f64_to_f32_bits(val);
        xb8(&c->fpdata, (uint8_t)(bits & 0xFFu));
        xb8(&c->fpdata, (uint8_t)((bits >> 8) & 0xFFu));
        xb8(&c->fpdata, (uint8_t)((bits >> 16) & 0xFFu));
        xb8(&c->fpdata, (uint8_t)((bits >> 24) & 0xFFu));
    } else {
        for (int i = 0; i < 8; i++) xb8(&c->fpdata, (uint8_t)((dbits >> (8 * i)) & 0xFFu));
    }
    xb8(&c->code, 0xB8u); // MOV AX, imm16（fpdata の番地）
    uint32_t w = c->code.len;
    xb16(&c->code, 0);
    add_fix(c, w, X86_FIX_FPCONST, false, "", (int32_t)off);
    xb_mov_rr(&c->code, R_BX, R_AX);
    xb_fwait(c);
    xb8(&c->code, (ty->kind == TY_FLOAT) ? 0xD9u : 0xDDu);
    xb8(&c->code, 0x07u); // FLD dword/qword DS:[BX]
}

static void emit_fp_load_bx(x86_ctx_t *c, const sgcc_type_t *t) {
    xb_fwait(c);
    if (c->far_data) xb8(&c->code, 0x26u); // ES:
    xb8(&c->code, (t->kind == TY_FLOAT) ? 0xD9u : 0xDDu);
    xb8(&c->code, 0x07u); // FLD [BX]
}

static void emit_fp_store_bx(x86_ctx_t *c, const sgcc_type_t *t, bool pop) {
    xb_fwait(c);
    if (c->far_data) xb8(&c->code, 0x26u); // ES:
    xb8(&c->code, (t->kind == TY_FLOAT) ? 0xD9u : 0xDDu);
    xb8(&c->code, pop ? 0x1Fu : 0x17u); // FSTP/FST dword/qword [BX]
    xb_fwait_mem(c);
}

static void emit_fp_store_ss_bx(x86_ctx_t *c, const sgcc_type_t *t, bool pop) {
    xb_fwait(c);
    if (c->multi_exe) xb8(&c->code, 0x36u); // SS:
    xb8(&c->code, (t->kind == TY_FLOAT) ? 0xD9u : 0xDDu);
    xb8(&c->code, pop ? 0x1Fu : 0x17u); // FSTP/FST dword/qword SS:[BX]
    xb_fwait_mem(c);
}

// ST0 を整数へ（切り捨て）。unsigned int は 32-bit FISTP、unsigned long は 64-bit FISTP を使用
static void emit_fp_to_int_real(x86_ctx_t *c, int sz, bool is_unsigned) {
    const int need = 12; // [BX+0]=old_cw, [BX+2]=trunc_cw, [BX+4..11]=int result
    xb_sub_sp_imm16(&c->code, (uint16_t)need);
    xb_mov_bx_sp(&c->code);
    xb_fwait(c);
    if (c->multi_exe) xb8(&c->code, 0x36u); // SS:
    xb8(&c->code, 0xD9u); xb8(&c->code, 0x3Fu); // FNSTCW [BX]
    xb_fwait_mem(c);
    if (c->multi_exe) xb8(&c->code, 0x36u);
    xb_mov_ax_mem_bx(&c->code);
    xb_alu_ax_imm16(&c->code, 0x0Du, 0x0C00u); // OR AX,0C00h (RC=truncate)
    if (c->multi_exe) xb8(&c->code, 0x36u);
    xb8(&c->code, 0x89u); xb8(&c->code, 0x47u); xb8(&c->code, 0x02u); // MOV [BX+2],AX
    xb_fwait(c);
    if (c->multi_exe) xb8(&c->code, 0x36u);
    xb8(&c->code, 0xD9u); xb8(&c->code, 0x6Fu); xb8(&c->code, 0x02u); // FLDCW [BX+2]
    xb_fwait(c);
    if (sz == 2 && !is_unsigned) {
        if (c->multi_exe) xb8(&c->code, 0x36u);
        xb8(&c->code, 0xDFu); xb8(&c->code, 0x5Fu); xb8(&c->code, 0x04u); // FISTP word [BX+4]
        xb_fwait_mem(c);
        if (c->multi_exe) xb8(&c->code, 0x36u);
        xb_mov_ax_mem_bx_disp8(&c->code, 4);
    } else if (sz == 4 && is_unsigned) {
        if (c->multi_exe) xb8(&c->code, 0x36u);
        xb8(&c->code, 0xDFu); xb8(&c->code, 0x7Fu); xb8(&c->code, 0x04u); // FISTP qword [BX+4]
        xb_fwait_mem(c);
        if (c->multi_exe) xb8(&c->code, 0x36u);
        xb_mov_ax_mem_bx_disp8(&c->code, 4);
        if (c->multi_exe) xb8(&c->code, 0x36u);
        xb_mov_dx_mem_bx_disp8(&c->code, 6);
    } else {
        if (c->multi_exe) xb8(&c->code, 0x36u);
        xb8(&c->code, 0xDBu); xb8(&c->code, 0x5Fu); xb8(&c->code, 0x04u); // FISTP dword [BX+4]
        xb_fwait_mem(c);
        if (c->multi_exe) xb8(&c->code, 0x36u);
        xb_mov_ax_mem_bx_disp8(&c->code, 4);
        if (sz == 4) {
            if (c->multi_exe) xb8(&c->code, 0x36u);
            xb_mov_dx_mem_bx_disp8(&c->code, 6);
        }
    }
    xb_fwait(c);
    if (c->multi_exe) xb8(&c->code, 0x36u);
    xb8(&c->code, 0xD9u); xb8(&c->code, 0x2Fu); // FLDCW [BX]（元へ）
    xb_add_sp_imm16(&c->code, (uint16_t)need);
}

// ---- 式の値（AX / DX:AX、浮動小数点は x87 の ST0）----
static void emit_convert(x86_ctx_t *c, const sgcc_type_t *from, const sgcc_type_t *to) {
    if (!from || !to) return;
    if (ty_is_agg_c(c, from) || ty_is_agg_c(c, to)) return;
    if (ty_is_fp(from) || ty_is_fp(to)) {
        if (!x86_fpu_on(c)) {
            x86_error(c, NULL, "floating point requires --fpu=8087 or --fpu=287");
            return;
        }
        if (ty_is_fp(from) && ty_is_fp(to)) {
            if (from->kind == TY_DOUBLE && to->kind == TY_FLOAT) {
                // Enforce IEEE-754 single-precision rounding on explicit (float) conversion
                xb_sub_sp_imm16(&c->code, 4);
                xb_mov_bx_sp(&c->code);
                emit_fp_store_ss_bx(c, to, true);
                xb_fwait(c);
                if (c->multi_exe) xb8(&c->code, 0x36u); // SS:
                xb8(&c->code, 0xD9u); xb8(&c->code, 0x07u); // FLD dword SS:[BX]
                xb_add_sp_imm16(&c->code, 4);
            }
            return;
        }
        if (ty_is_fp(from)) {
            if (to->kind == TY_BOOL) {
                emit_test_zero(c, from);
                xb_mov_reg_imm16(&c->code, R_AX, 0);
                xb8(&c->code, 0x74u); xb8(&c->code, 0x03u); // JE +3
                xb_mov_reg_imm16(&c->code, R_AX, 1);
                return;
            }
            if (ty_bytes_c(c, to) == 4) {
                emit_fp_to_int_real(c, 4, ty_is_unsigned(to));
                return;
            }
            emit_fp_to_int_real(c, 2, ty_is_unsigned(to));
            if (ty_bytes_c(c, to) == 1) {
                if (ty_is_unsigned(to)) { xb8(&c->code, 0x30u); xb8(&c->code, 0xE4u); }
                else xb_cbw(&c->code);
            }
            return;
        }
        // 整数から浮動小数点へ
        int fsz = ty_bytes_c(c, from);
        if (fsz == 4 && ty_is_unsigned(from)) {
            // unsigned long -> 64-bit signed integer on stack -> FILD qword SS:[BX] (8087+)
            xb_alu_rr(&c->code, 0x31u, R_CX, R_CX); // XOR CX,CX
            xb_push_reg(&c->code, R_CX);
            xb_push_reg(&c->code, R_CX);
            xb_push_reg(&c->code, R_DX);
            xb_push_reg(&c->code, R_AX);
            xb_mov_bx_sp(&c->code);
            xb_fwait(c);
            if (c->multi_exe) xb8(&c->code, 0x36u);
            xb8(&c->code, 0xDFu); xb8(&c->code, 0x2Fu); // FILD qword [BX]
            xb_add_sp_imm16(&c->code, 8);
        } else if (fsz == 4) {
            xb_push_reg(&c->code, R_DX);
            xb_push_reg(&c->code, R_AX);
            xb_mov_bx_sp(&c->code);
            xb_fwait(c);
            if (c->multi_exe) xb8(&c->code, 0x36u);
            xb8(&c->code, 0xDBu); xb8(&c->code, 0x07u); // FILD dword [BX]
            xb_add_sp_imm16(&c->code, 4);
        } else if (fsz == 2 && ty_is_unsigned(from)) {
            xb8(&c->code, 0x31u); xb8(&c->code, 0xD2u); // XOR DX,DX
            xb_push_reg(&c->code, R_DX);
            xb_push_reg(&c->code, R_AX);
            xb_mov_bx_sp(&c->code);
            xb_fwait(c);
            if (c->multi_exe) xb8(&c->code, 0x36u);
            xb8(&c->code, 0xDBu); xb8(&c->code, 0x07u); // FILD dword [BX]
            xb_add_sp_imm16(&c->code, 4);
        } else {
            if (fsz == 1) {
                if (ty_is_unsigned(from)) { xb8(&c->code, 0x30u); xb8(&c->code, 0xE4u); }
                else xb_cbw(&c->code);
            }
            xb_push_reg(&c->code, R_AX);
            xb_mov_bx_sp(&c->code);
            xb_fwait(c);
            if (c->multi_exe) xb8(&c->code, 0x36u);
            xb8(&c->code, 0xDFu); xb8(&c->code, 0x07u); // FILD word [BX]
            xb_add_sp_imm16(&c->code, 2);
        }
        return;
    }
    if (ty_is_i64(from) || ty_is_i64(to)) {
        x86_error(c, NULL, "long long is not implemented for x86 yet");
        return;
    }
    if (to->kind == TY_BOOL) {
        if (ty_bytes_c(c, from) == 4) {
            xb_mov_rr(&c->code, R_CX, R_AX);
            xb_alu_rr(&c->code, 0x0Bu, R_CX, R_DX); // OR CX,DX
        } else {
            xb_alu_rr(&c->code, 0x09u, R_AX, R_AX); // OR AX,AX
        }
        xb_mov_reg_imm16(&c->code, R_AX, 0);
        xb8(&c->code, 0x74u); // JE +3（0 なら 0 のまま）
        xb8(&c->code, 0x03u);
        xb_mov_reg_imm16(&c->code, R_AX, 1);
        return;
    }
    int fsz = ty_bytes_c(c, from), tsz = ty_bytes_c(c, to);
    if (tsz == 1) {
        if (ty_is_unsigned(to)) {
            xb8(&c->code, 0x30u); xb8(&c->code, 0xE4u); // XOR AH,AH
        } else {
            xb_cbw(&c->code);
        }
        return;
    }
    if (tsz == 2 && fsz == 4) return; // 下位 16 ビット
    if (tsz == 4 && fsz < 4) {
        if (ty_is_unsigned(from) || to->kind == TY_PTR) {
            xb8(&c->code, 0x31u); xb8(&c->code, 0xD2u); // XOR DX,DX
        } else {
            xb_cwd(&c->code);
        }
    }
    if (tsz == 2 && fsz == 1) {
        if (ty_is_unsigned(from)) { xb8(&c->code, 0x30u); xb8(&c->code, 0xE4u); }
        else xb_cbw(&c->code);
    }
}

static void emit_load_from_bx(x86_ctx_t *c, const sgcc_type_t *t) {
    if (!t || ty_is_agg_c(c, t)) return;
    if (ty_is_fp(t) || ty_is_i64(t)) {
        x86_error(c, NULL, "type is not supported on x86 yet");
        return;
    }
    int sz = ty_bytes_c(c, t);
    if (sz == 1) {
        if (c->far_data) xb8(&c->code, 0x26u);
        xb_mov_al_mem_bx(&c->code);
        if (ty_is_unsigned(t)) { xb8(&c->code, 0x30u); xb8(&c->code, 0xE4u); }
        else xb_cbw(&c->code);
    } else if (sz == 2) {
        if (c->far_data) xb8(&c->code, 0x26u);
        xb_mov_ax_mem_bx(&c->code);
    } else if (sz == 4) {
        if (c->far_data) xb8(&c->code, 0x26u);
        xb_mov_ax_mem_bx(&c->code);
        if (c->far_data) xb8(&c->code, 0x26u);
        xb_mov_dx_mem_bx_disp8(&c->code, 2);
    } else {
        x86_error(c, NULL, "type size %d is not supported on x86 yet", sz);
    }
}

static void emit_store_to_bx(x86_ctx_t *c, const sgcc_type_t *t) {
    if (!t || ty_is_agg_c(c, t)) return;
    if (ty_is_fp(t) || ty_is_i64(t)) {
        x86_error(c, NULL, "type is not supported on x86 yet");
        return;
    }
    int sz = ty_bytes_c(c, t);
    if (sz == 1) {
        if (c->far_data) xb8(&c->code, 0x26u);
        xb_mov_mem_bx_al(&c->code);
    } else if (sz == 2) {
        if (c->far_data) xb8(&c->code, 0x26u);
        xb_mov_mem_bx_ax(&c->code);
    } else if (sz == 4) {
        if (c->far_data) xb8(&c->code, 0x26u);
        xb_mov_mem_bx_ax(&c->code);
        if (c->far_data) xb8(&c->code, 0x26u);
        xb_mov_mem_bx_disp8_dx(&c->code, 2);
    } else {
        x86_error(c, NULL, "type size %d is not supported on x86 yet", sz);
    }
}

// Move address (AX or DX:AX) into BX (or ES:BX for far_data)
static void emit_addr_to_bx(x86_ctx_t *c) {
    if (c->far_data) {
        xb8(&c->code, 0x8Eu); xb8(&c->code, 0xC2u); // MOV ES, DX
    }
    xb_mov_rr(&c->code, R_BX, R_AX);
}

static int loop_enter(x86_ctx_t *c, const sgcc_node_t *n);
static uint32_t align_up(uint32_t v, uint32_t a);
#include "sgcc_x86_opt.inc"

static void emit_addr_add_const(x86_ctx_t *c, uint32_t off) {
    if (off == 0) return;
    if (c->huge_data) {
        xb_mov_reg_imm16(&c->code, R_BX, (uint16_t)(off & 0xFFFFu));
        xb_mov_reg_imm16(&c->code, R_CX, (uint16_t)(off >> 16));
        emit_call_sym(c, "__x86_huge_add");
    } else {
        xb_alu_ax_imm16(&c->code, 0x05u, (uint16_t)off);
    }
}

// ---- アドレス ----
static void gen_addr(x86_ctx_t *c, const sgcc_node_t *n) {
    if (!n) return;
    if (c->fo && ox_addr(c, n)) return;
    if (n->kind == ND_VAR && n->var) {
        if (n->var->is_local) {
            uint16_t d = (uint16_t)(0u - (uint16_t)n->var->offset);
            xb_lea_ax_bp(&c->code, d);
            if (c->far_data) {
                xb8(&c->code, 0x8Cu); xb8(&c->code, 0xD2u); // MOV DX, SS
            }
        } else if (c->far_data) {
            // MOV AX, off16 (+1); MOV DX, seg16 (+4, MZ reloc)
            uint32_t w = c->code.len;
            xb8(&c->code, 0xB8u); xb16(&c->code, 0);
            xb8(&c->code, 0xBAu); xb16(&c->code, 0);
            add_fix(c, w, X86_FIX_LOAD_FAR_PTR, false, n->var->name, 0);
        } else if (c->far_code && n->var->is_func) {
            // Medium model: 16-bit thunk offset in CSEG[0]
            xb8(&c->code, 0xB8u);
            uint32_t w = c->code.len;
            xb16(&c->code, 0);
            add_fix(c, w, X86_FIX_MED_THUNK, false, n->var->name, 0);
        } else {
            xb8(&c->code, 0xB8u); // MOV AX, imm16
            uint32_t w = c->code.len;
            xb16(&c->code, 0);
            add_fix(c, w, X86_FIX_ABS16, false, n->var->name, 0);
        }
        return;
    }
    if (n->kind == ND_DEREF) {
        gen_expr(c, n->lhs);
        return;
    }
    if (n->kind == ND_MEMBER && n->member) {
        gen_addr(c, n->lhs);
        if (n->member->offset > 0) emit_addr_add_const(c, (uint32_t)n->member->offset);
        return;
    }
    if (n->kind == ND_CPART) {
        gen_expr(c, n->lhs);
        if (n->ival != 0) {
            int sz = (n->lhs && n->lhs->ty && n->lhs->ty->base) ? n->lhs->ty->base->size : 8;
            emit_addr_add_const(c, (uint32_t)sz);
        }
        return;
    }
    if (n->kind == ND_COMMA) {
        gen_expr(c, n->lhs);
        if (x86_fpu_on(c) && n->lhs && ty_is_fp(n->lhs->ty)) emit_fp_pop(c);
        gen_addr(c, n->rhs);
        return;
    }
    if ((n->kind == ND_CALL || n->kind == ND_COND || n->kind == ND_STMT_EXPR) &&
        n->ty && (n->ty->kind == TY_STRUCT || n->ty->kind == TY_UNION ||
                  ty_is_mem_c(c, n->ty))) {
        gen_expr(c, n);
        return;
    }
    x86_error(c, n, "not an lvalue");
}

static int x86_fp_need(const sgcc_node_t *n) {
    if (!n) return 0;
    switch (n->kind) {
    case ND_NUM:
    case ND_VAR:
    case ND_STR:
        return ty_is_fp(n->ty) ? 1 : 0;
    case ND_CALL:
    case ND_COND:
    case ND_STMT_EXPR:
        return 8;
    case ND_NEG:
    case ND_CAST:
    case ND_DEREF:
    case ND_MEMBER:
    case ND_CPART:
    case ND_LOGNOT:
        return x86_fp_need(n->lhs);
    case ND_ASSIGN: {
        int a = x86_fp_need(n->lhs);
        int b = x86_fp_need(n->rhs);
        int m = (a > b) ? a : b;
        return (m < 1 && ty_is_fp(n->ty)) ? 1 : m;
    }
    case ND_COMMA: {
        int a = x86_fp_need(n->lhs);
        int b = x86_fp_need(n->rhs);
        return (a > b) ? a : b;
    }
    case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV:
    case ND_EQ: case ND_NE: case ND_LT: case ND_LE:
        if ((n->lhs && ty_is_fp(n->lhs->ty)) || (n->rhs && ty_is_fp(n->rhs->ty))) {
            int l = x86_fp_need(n->lhs);
            int r = x86_fp_need(n->rhs);
            if (l < 1) l = 1;
            if (r < 1) r = 1;
            int d = (l > (r + 1)) ? l : (r + 1);
            return (d > 8) ? 8 : d;
        }
        /* fall through */
    default: {
        int l = x86_fp_need(n->lhs);
        int r = x86_fp_need(n->rhs);
        return (l > r) ? l : r;
    }
    }
}

// ---- 式 ----
static void gen_expr(x86_ctx_t *c, const sgcc_node_t *n) {
    if (!n || c->diag->has_error) return;
    if (c->fo && ox_expr(c, n)) return;
    switch (n->kind) {
    case ND_NUM:
        if (ty_is_fp(n->ty)) {
            if (!x86_fpu_on(c)) {
                x86_error(c, n, "floating point requires --fpu=8087 or --fpu=287");
                return;
            }
            emit_fp_const(c, n->fval, n->ty);
            return;
        }
        if (ty_is_i64(n->ty)) {
            x86_error(c, n, "long long is not implemented for x86 yet");
            return;
        }
        xb_mov_reg_imm16(&c->code, R_AX, (uint16_t)n->ival);
        if (ty_bytes_c(c, n->ty) == 4)
            xb_mov_reg_imm16(&c->code, R_DX, (uint16_t)((uint64_t)n->ival >> 16));
        return;
    case ND_VAR:
        gen_addr(c, n);
        if (!ty_is_agg_c(c, n->ty)) {
            emit_addr_to_bx(c);
            if (ty_is_fp(n->ty)) {
                if (!x86_fpu_on(c)) {
                    x86_error(c, n, "floating point requires --fpu=8087 or --fpu=287");
                    return;
                }
                emit_fp_load_bx(c, n->ty);
            } else {
                emit_load_from_bx(c, n->ty);
            }
        }
        return;
    case ND_STR:
        gen_addr(c, n);
        return;
    case ND_ADDR:
        gen_addr(c, n->lhs);
        return;
    case ND_DEREF:
        gen_expr(c, n->lhs);
        if (!ty_is_agg_c(c, n->ty)) {
            emit_addr_to_bx(c);
            if (ty_is_fp(n->ty)) emit_fp_load_bx(c, n->ty);
            else emit_load_from_bx(c, n->ty);
        }
        return;
    case ND_MEMBER:
        gen_addr(c, n);
        if (!ty_is_agg_c(c, n->ty)) {
            emit_addr_to_bx(c);
            if (ty_is_fp(n->ty)) emit_fp_load_bx(c, n->ty);
            else emit_load_from_bx(c, n->ty);
        }
        return;
    case ND_CPART:
        gen_addr(c, n);
        if (!ty_is_agg_c(c, n->ty)) {
            emit_addr_to_bx(c);
            if (ty_is_fp(n->ty)) {
                if (!x86_fpu_on(c)) {
                    x86_error(c, n, "floating point requires --fpu=8087 or --fpu=287");
                    return;
                }
                emit_fp_load_bx(c, n->ty);
            } else {
                emit_load_from_bx(c, n->ty);
            }
        }
        return;
    case ND_STMT_EXPR:
        for (const sgcc_node_t *s = n->body; s; s = s->next) {
            if (!s->next && s->kind == ND_EXPR_STMT)
                gen_expr(c, s->lhs);
            else
                gen_stmt(c, s);
        }
        return;
    case ND_CAST:
        gen_expr(c, n->lhs);
        if (x86_fpu_on(c) && n->ty && n->ty->kind == TY_VOID && n->lhs && ty_is_fp(n->lhs->ty)) {
            emit_fp_pop(c);
            return;
        }
        emit_convert(c, n->lhs->ty, n->ty);
        return;
    case ND_NEG:
        gen_expr(c, n->lhs);
        emit_convert(c, n->lhs->ty, n->ty);
        if (ty_is_fp(n->ty)) {
            xb_fwait(c);
            xb8(&c->code, 0xD9u); xb8(&c->code, 0xE0u); // FCHS
            return;
        }
        if (ty_bytes_c(c, n->ty) == 4) {
            xb8(&c->code, 0xF7u); xb8(&c->code, 0xD0u); // NOT AX
            xb8(&c->code, 0xF7u); xb8(&c->code, 0xD2u); // NOT DX
            xb_alu_ax_imm16(&c->code, 0x05u, 1);          // ADD AX,1
            xb8(&c->code, 0x81u); xb8(&c->code, 0xD2u); xb16(&c->code, 0); // ADC DX,0
        } else {
            xb8(&c->code, 0xF7u); xb8(&c->code, 0xD8u); // NEG AX
        }
        return;
    case ND_BITNOT:
        gen_expr(c, n->lhs);
        if (ty_bytes_c(c, n->ty) == 4) {
            xb8(&c->code, 0xF7u); xb8(&c->code, 0xD0u);
            xb8(&c->code, 0xF7u); xb8(&c->code, 0xD2u);
        } else {
            xb8(&c->code, 0xF7u); xb8(&c->code, 0xD0u);
        }
        return;
    case ND_LOGNOT:
        gen_expr(c, n->lhs);
        emit_test_zero(c, n->lhs->ty);
        xb_mov_reg_imm16(&c->code, R_AX, 0);
        xb8(&c->code, 0x75u); xb8(&c->code, 0x03u); // JNE +3
        xb_mov_reg_imm16(&c->code, R_AX, 1);
        return;
    case ND_ASSIGN: {
        if (n->lhs->ty &&
            (n->lhs->ty->kind == TY_STRUCT || n->lhs->ty->kind == TY_UNION ||
             n->lhs->ty->kind == TY_COMPLEX || ty_is_mem_c(c, n->lhs->ty))) {
            if (c->far_data) {
                // Use __x86_far_memcpy(dst, src, size) — returns dst in DX:AX
                uint32_t sz = (uint32_t)n->lhs->ty->size;
                gen_expr(c, n->rhs);
                xb_push_reg(&c->code, R_DX);
                xb_push_reg(&c->code, R_AX);
                gen_addr(c, n->lhs);
                xb_pop_reg(&c->code, R_BX);
                xb_pop_reg(&c->code, R_CX); // CX:BX = src, DX:AX = dst
                xb_mov_reg_imm16(&c->code, R_SI, (uint16_t)(sz >> 16));
                xb_push_reg(&c->code, R_SI);
                xb_mov_reg_imm16(&c->code, R_SI, (uint16_t)(sz & 0xFFFFu));
                xb_push_reg(&c->code, R_SI);
                xb_push_reg(&c->code, R_CX);
                xb_push_reg(&c->code, R_BX);
                xb_push_reg(&c->code, R_DX);
                xb_push_reg(&c->code, R_AX);
                emit_call_sym(c, "__x86_far_memcpy");
                xb_add_sp_imm16(&c->code, 12);
                return;
            }
            // 構造体・共用体・複素数・メモリ型はアドレスからアドレスへバイト写し
            gen_expr(c, n->rhs);
            xb_push_reg(&c->code, R_AX);
            gen_addr(c, n->lhs);
            xb_mov_rr(&c->code, R_BX, R_AX);
            xb_pop_reg(&c->code, R_AX);
            xb8(&c->code, 0x06u); // PUSH ES
            xb8(&c->code, 0x1Eu); // PUSH DS
            xb8(&c->code, 0x07u); // POP ES
            xb8(&c->code, 0x89u); xb8(&c->code, 0xC6u); // MOV SI,AX
            xb8(&c->code, 0x89u); xb8(&c->code, 0xDFu); // MOV DI,BX
            xb8(&c->code, 0xB9u); xb16(&c->code, (uint16_t)n->lhs->ty->size); // MOV CX,size
            xb8(&c->code, 0xFCu); // CLD
            xb8(&c->code, 0xF3u); xb8(&c->code, 0xA4u); // REP MOVSB
            xb8(&c->code, 0x07u); // POP ES
            xb_mov_rr(&c->code, R_AX, R_BX); // 式の値は左辺の番地
            return;
        }
        if (ty_is_fp(n->lhs->ty)) {
            if (!x86_fpu_on(c)) {
                x86_error(c, n, "floating point requires --fpu=8087 or --fpu=287");
                return;
            }
            // Compute LHS address first so RHS evaluation can freely use x87 without clobbering it
            gen_addr(c, n->lhs);
            if (c->far_data) xb_push_reg(&c->code, R_DX);
            xb_push_reg(&c->code, R_AX);
            gen_expr(c, n->rhs);
            emit_convert(c, n->rhs->ty, n->lhs->ty);
            xb_pop_reg(&c->code, R_AX);
            if (c->far_data) xb_pop_reg(&c->code, R_DX);
            emit_addr_to_bx(c);
            emit_fp_store_bx(c, n->lhs->ty, false); // FST（値を残す）
            return;
        }
        bool w32 = ty_bytes_c(c, n->lhs->ty) == 4;
        gen_expr(c, n->rhs);
        emit_convert(c, n->rhs->ty, n->lhs->ty);
        if (w32) {
            xb_push_reg(&c->code, R_DX);
            xb_push_reg(&c->code, R_AX);
        } else {
            xb_push_reg(&c->code, R_AX);
        }
        gen_addr(c, n->lhs);
        emit_addr_to_bx(c);
        if (w32) {
            xb_pop_reg(&c->code, R_AX);
            xb_pop_reg(&c->code, R_DX);
        } else {
            xb_pop_reg(&c->code, R_AX);
        }
        emit_store_to_bx(c, n->lhs->ty);
        return;
    }
    case ND_COMMA:
        gen_expr(c, n->lhs);
        if (x86_fpu_on(c) && n->lhs && ty_is_fp(n->lhs->ty)) emit_fp_pop(c);
        gen_expr(c, n->rhs);
        return;
    case ND_COND: {
        gen_expr(c, n->cond);
        emit_test_zero(c, n->cond->ty);
        uint32_t j_else = xb_jcc_placeholder(&c->code, 4); // JE
        gen_expr(c, n->then_br);
        emit_convert(c, n->then_br->ty, n->ty);
        uint32_t j_end = xb_jmp_placeholder(&c->code);
        uint32_t lbl_else = c->code.len;
        gen_expr(c, n->else_br);
        emit_convert(c, n->else_br->ty, n->ty);
        uint32_t lbl_end = c->code.len;
        xb_patch_jcc16(&c->code, j_else, lbl_else);
        xb_patch_rel16(&c->code, j_end, lbl_end);
        return;
    }
    case ND_LOGAND:
    case ND_LOGOR: {
        bool is_and = (n->kind == ND_LOGAND);
        gen_expr(c, n->lhs);
        emit_test_zero(c, n->lhs->ty);
        uint32_t j1 = xb_jcc_placeholder(&c->code, is_and ? 4 : 5); // JE / JNE
        gen_expr(c, n->rhs);
        emit_test_zero(c, n->rhs->ty);
        uint32_t j2 = xb_jcc_placeholder(&c->code, is_and ? 4 : 5);
        xb_mov_reg_imm16(&c->code, R_AX, is_and ? 1 : 0);
        uint32_t j_end = xb_jmp_placeholder(&c->code);
        uint32_t lbl_short = c->code.len;
        xb_mov_reg_imm16(&c->code, R_AX, is_and ? 0 : 1);
        uint32_t lbl_end = c->code.len;
        xb_patch_jcc16(&c->code, j1, lbl_short);
        xb_patch_jcc16(&c->code, j2, lbl_short);
        xb_patch_rel16(&c->code, j_end, lbl_end);
        return;
    }
    case ND_CALL: {
        bool indirect = (n->func_name == NULL);
        if (!indirect && strcmp(n->func_name, "__sgcc_va_start") == 0) {
            xb_lea_ax_bp(&c->code, (uint16_t)c->cur_va_off);
            if (c->far_data) {
                xb8(&c->code, 0x8Cu); xb8(&c->code, 0xD2u); // MOV DX, SS
            }
            return;
        }
        // Hardware 8087/80287 intrinsics for fabs/sqrt (1-arg direct calls)
        if (!indirect && x86_fpu_on(c) && n->args && !n->args->next && ty_is_fp(n->ty)) {
            const char *fn = n->func_name;
            bool is_fabs = (strcmp(fn, "fabs") == 0 || strcmp(fn, "fabsf") == 0 ||
                            strcmp(fn, "__sgcc_std_fabs") == 0 || strcmp(fn, "__sgcc_std_fabsf") == 0);
            bool is_sqrt = (strcmp(fn, "sqrt") == 0 || strcmp(fn, "sqrtf") == 0 ||
                            strcmp(fn, "__sgcc_std_sqrt") == 0 || strcmp(fn, "__sgcc_std_sqrtf") == 0);
            if (is_fabs || is_sqrt) {
                gen_expr(c, n->args);
                emit_convert(c, n->args->ty, n->ty);
                xb_fwait(c);
                xb8(&c->code, 0xD9u);
                xb8(&c->code, is_fabs ? 0xE1u : 0xFAu); // FABS / FSQRT (8087+)
                return;
            }
        }
        // NEC V20/V30/V25/V35/V33/V53 intrinsics (<necv.h>)
        if (!indirect && n->func_name && strncmp(n->func_name, "__nec_", 6) == 0) {
            const char *nf = n->func_name + 6;
            if (c->cpu < X86_CPU_V20) {
                x86_error(c, n, "NEC V-series intrinsic '%s' requires --cpu=v20|v30|v25|v35|v33|v53", n->func_name);
                return;
            }
            if ((strcmp(nf, "test1") == 0 || strcmp(nf, "clr1") == 0 ||
                 strcmp(nf, "set1") == 0 || strcmp(nf, "not1") == 0) &&
                n->args && n->args->next) {
                gen_expr(c, n->args);        // val -> AX
                xb_push_reg(&c->code, R_AX);
                gen_expr(c, n->args->next);  // bit -> AX
                xb_mov_rr(&c->code, R_CX, R_AX);
                xb_pop_reg(&c->code, R_AX);
                uint8_t op2 = (strcmp(nf, "test1") == 0) ? 0x11u :
                              (strcmp(nf, "clr1") == 0)  ? 0x13u :
                              (strcmp(nf, "set1") == 0)  ? 0x15u : 0x17u;
                xb8(&c->code, 0x0Fu); xb8(&c->code, op2); xb8(&c->code, 0xC0u); // OP1 AX, CL
                if (op2 == 0x11u) { // TEST1 sets ZF=1 if bit==0, ZF=0 if bit==1 -> return !ZF
                    xb_mov_reg_imm16(&c->code, R_AX, 0);
                    xb8(&c->code, 0x74u); xb8(&c->code, 0x01u); // JZ +1
                    xb8(&c->code, 0x40u);                        // INC AX
                }
                return;
            }
            if ((strcmp(nf, "test1_imm") == 0 || strcmp(nf, "clr1_imm") == 0 ||
                 strcmp(nf, "set1_imm") == 0 || strcmp(nf, "not1_imm") == 0) &&
                n->args && n->args->next) {
                uint8_t bit = (uint8_t)(n->args->next->ival & 15);
                gen_expr(c, n->args);
                uint8_t op2 = (strcmp(nf, "test1_imm") == 0) ? 0x19u :
                              (strcmp(nf, "clr1_imm") == 0)  ? 0x1Bu :
                              (strcmp(nf, "set1_imm") == 0)  ? 0x1Du : 0x1Fu;
                xb8(&c->code, 0x0Fu); xb8(&c->code, op2); xb8(&c->code, 0xC0u); xb8(&c->code, bit);
                if (op2 == 0x19u) {
                    xb_mov_reg_imm16(&c->code, R_AX, 0);
                    xb8(&c->code, 0x74u); xb8(&c->code, 0x01u);
                    xb8(&c->code, 0x40u);
                }
                return;
            }
            if ((strcmp(nf, "rol4") == 0 || strcmp(nf, "ror4") == 0) && n->args && n->args->next) {
                uint8_t op2 = (strcmp(nf, "rol4") == 0) ? 0x28u : 0x2Au;
                gen_expr(c, n->args->next); // nibble -> AX
                xb_push_reg(&c->code, R_AX);
                gen_expr(c, n->args);       // mem -> AX (or DX:AX if far_data)
                xb_mov_rr(&c->code, R_BX, R_AX);
                xb_pop_reg(&c->code, R_AX);
                if (c->far_data) {
                    xb8(&c->code, 0x1Eu); // PUSH DS
                    xb8(&c->code, 0x8Eu); xb8(&c->code, 0xDAu); // MOV DS, DX
                }
                xb8(&c->code, 0x0Fu); xb8(&c->code, op2); xb8(&c->code, 0x07u); // ROL4/ROR4 [BX]
                if (c->far_data) xb8(&c->code, 0x1Fu); // POP DS
                xb8(&c->code, 0x25u); xb16(&c->code, 0x000Fu); // AND AX, 0x000F
                return;
            }
            if ((strcmp(nf, "add4s") == 0 || strcmp(nf, "sub4s") == 0 || strcmp(nf, "cmp4s") == 0) &&
                n->args && n->args->next && n->args->next->next) {
                uint8_t op2 = (strcmp(nf, "add4s") == 0) ? 0x20u :
                              (strcmp(nf, "sub4s") == 0) ? 0x22u : 0x26u;
                xb_push_reg(&c->code, R_SI);
                xb_push_reg(&c->code, R_DI);
                xb8(&c->code, 0x06u); // PUSH ES
                if (c->far_data) xb8(&c->code, 0x1Eu); // PUSH DS
                // Evaluate ndigits, dst, src and save on stack
                gen_expr(c, n->args->next->next); // ndigits
                xb_push_reg(&c->code, R_AX);
                gen_expr(c, n->args);             // dst
                if (c->far_data) xb_push_reg(&c->code, R_DX);
                xb_push_reg(&c->code, R_AX);
                gen_expr(c, n->args->next);       // src -> (DX:)AX
                xb_mov_rr(&c->code, R_SI, R_AX);
                if (c->far_data) { xb8(&c->code, 0x8Eu); xb8(&c->code, 0xDAu); } // MOV DS, DX
                xb_pop_reg(&c->code, R_DI);
                if (c->far_data) { xb_pop_reg(&c->code, R_AX); xb8(&c->code, 0x8Eu); xb8(&c->code, 0xC0u); } // MOV ES, AX
                else             { xb8(&c->code, 0x1Eu); xb8(&c->code, 0x07u); } // PUSH DS; POP ES
                xb_pop_reg(&c->code, R_CX);       // CL = ndigits
                xb8(&c->code, 0x0Fu); xb8(&c->code, op2); // ADD4S / SUB4S / CMP4S
                xb8(&c->code, 0x9Cu);             // PUSHF
                xb_pop_reg(&c->code, R_AX);       // AX = flags
                if (c->far_data) xb8(&c->code, 0x1Fu); // POP DS
                xb8(&c->code, 0x07u);             // POP ES
                xb_pop_reg(&c->code, R_DI);
                xb_pop_reg(&c->code, R_SI);
                xb8(&c->code, 0x25u); xb16(&c->code, op2 == 0x26u ? 0x0041u : 0x0001u); // CF (or ZF|CF)
                return;
            }
            if (strcmp(nf, "ins") == 0 && n->args && n->args->next &&
                n->args->next->next && n->args->next->next->next) {
                xb_push_reg(&c->code, R_DI);
                xb8(&c->code, 0x06u); // PUSH ES
                gen_expr(c, n->args); // dst -> (DX:)AX
                if (c->far_data) xb_push_reg(&c->code, R_DX);
                xb_push_reg(&c->code, R_AX);
                gen_expr(c, n->args->next); // bit_off
                xb_push_reg(&c->code, R_AX);
                gen_expr(c, n->args->next->next); // bit_len (1..16)
                xb_push_reg(&c->code, R_AX);
                gen_expr(c, n->args->next->next->next); // val -> AX
                xb_pop_reg(&c->code, R_CX);       // CL = bit_len
                xb8(&c->code, 0xFEu); xb8(&c->code, 0xC9u); // DEC CL (0..15 = 1..16 bits)
                xb_pop_reg(&c->code, R_BX);       // BL = bit_off
                xb8(&c->code, 0x88u); xb8(&c->code, 0xDDu); // MOV CH, BL
                xb_pop_reg(&c->code, R_DI);
                if (c->far_data) { xb_pop_reg(&c->code, R_BX); xb8(&c->code, 0x8Eu); xb8(&c->code, 0xC3u); } // MOV ES, BX
                else             { xb8(&c->code, 0x1Eu); xb8(&c->code, 0x07u); } // PUSH DS; POP ES
                xb8(&c->code, 0x0Fu); xb8(&c->code, 0x31u); xb8(&c->code, 0xCDu); // INS CH, CL
                xb8(&c->code, 0x07u); // POP ES
                xb_pop_reg(&c->code, R_DI);
                return;
            }
            if (strcmp(nf, "ext") == 0 && n->args && n->args->next && n->args->next->next) {
                xb_push_reg(&c->code, R_SI);
                if (c->far_data) xb8(&c->code, 0x1Eu); // PUSH DS
                gen_expr(c, n->args->next);       // bit_off
                xb_push_reg(&c->code, R_AX);
                gen_expr(c, n->args->next->next); // bit_len (1..16)
                xb_push_reg(&c->code, R_AX);
                gen_expr(c, n->args);             // src -> (DX:)AX
                xb_mov_rr(&c->code, R_SI, R_AX);
                if (c->far_data) { xb8(&c->code, 0x8Eu); xb8(&c->code, 0xDAu); } // MOV DS, DX
                xb_pop_reg(&c->code, R_CX);       // CL = bit_len
                xb8(&c->code, 0xFEu); xb8(&c->code, 0xC9u); // DEC CL
                xb_pop_reg(&c->code, R_BX);       // BL = bit_off
                xb8(&c->code, 0x88u); xb8(&c->code, 0xDDu); // MOV CH, BL
                xb8(&c->code, 0x0Fu); xb8(&c->code, 0x33u); xb8(&c->code, 0xCDu); // EXT CH, CL -> AX
                if (c->far_data) xb8(&c->code, 0x1Fu); // POP DS
                xb_pop_reg(&c->code, R_SI);
                return;
            }
            if (strcmp(nf, "brkem") == 0 && n->args) {
                if (c->cpu != X86_CPU_V20) {
                    x86_error(c, n, "BRKEM (8080 emulation) requires NEC V20/V30 (--cpu=v20|v30)");
                    return;
                }
                xb8(&c->code, 0x0Fu); xb8(&c->code, 0xFFu); xb8(&c->code, (uint8_t)(n->args->ival & 0xFF));
                return;
            }
            if (strcmp(nf, "stop") == 0 || strcmp(nf, "fint") == 0 ||
                strcmp(nf, "retrbi") == 0 || strcmp(nf, "movspa") == 0) {
                if (c->cpu != X86_CPU_V25) {
                    x86_error(c, n, "NEC V25/V35 intrinsic '%s' requires --cpu=v25|v35", n->func_name);
                    return;
                }
                uint8_t op2 = (strcmp(nf, "stop") == 0) ? 0x9Eu :
                              (strcmp(nf, "fint") == 0) ? 0x92u :
                              (strcmp(nf, "retrbi") == 0) ? 0x91u : 0x25u;
                xb8(&c->code, 0x0Fu); xb8(&c->code, op2);
                return;
            }
            if ((strcmp(nf, "brkxa") == 0 || strcmp(nf, "retxa") == 0) && n->args) {
                if (c->cpu != X86_CPU_V33) {
                    x86_error(c, n, "XA instruction '%s' requires NEC V33/V53 (--cpu=v33|v53)", n->func_name);
                    return;
                }
                xb8(&c->code, 0x0Fu);
                xb8(&c->code, strcmp(nf, "brkxa") == 0 ? 0xE0u : 0xF0u);
                xb8(&c->code, (uint8_t)(n->args->ival & 0xFF));
                return;
            }
        }
        const sgcc_type_t *fty = call_func_type(n);
        const sgcc_obj_t *callee_obj = (!indirect && n->func_name)
                                           ? x86_find_global2(c->unit, n->func_name)
                                           : NULL;
        bool is_win16_imp = c->ne_mode && callee_obj &&
                            ((callee_obj->win16_flags & SGCC_W16_IMPORT) != 0) &&
                            callee_obj->import_mod != NULL;
        bool is_pascal = c->ne_mode &&
                         ((fty && fty->is_pascal) ||
                          (callee_obj && (callee_obj->win16_flags &
                                          (SGCC_W16_PASCAL | SGCC_W16_CALLBACK | SGCC_W16_IMPORT)) != 0));
        bool call_far = c->far_code || is_win16_imp ||
                        (c->ne_mode && (is_pascal ||
                                        (callee_obj && (callee_obj->win16_flags &
                                                        (SGCC_W16_CALLBACK | SGCC_W16_EXPORT)) != 0)));
        const sgcc_node_t *argv[16];
        const sgcc_type_t *aty[16];
        int argc = 0;
        for (const sgcc_node_t *a = n->args; a && argc < 16; a = a->next) argv[argc++] = a;
        for (int i = 0; i < argc; i++) {
            const sgcc_type_t *t = argv[i]->ty;
            if (fty && fty->has_proto && i < fty->n_params && fty->param_tys && fty->param_tys[i])
                t = fty->param_tys[i];
            else if (t && t->size == 1) t = &k_ty_int_x86;
            else if (t && t->kind == TY_FLOAT) t = &k_ty_double_x86;
            aty[i] = t;
        }
        bool ret_mem = n->ty && (ty_is_mem_c(c, n->ty) ||
                                 n->ty->kind == TY_STRUCT ||
                                 n->ty->kind == TY_UNION);
        uint32_t total = 0;
        uint32_t ind_slot = 0;
        if (indirect) {
            gen_expr(c, n->lhs);
            if (call_far) {
                if (!c->far_data) {
                    // Medium model / Small NE: AX = CSEG[0] offset, load DX = CSEG[0] selector/para
                    xb8(&c->code, 0xBAu);
                    uint32_t sw = c->code.len;
                    xb16(&c->code, 0);
                    add_fix(c, sw, X86_FIX_SEG16, false, "__x86_cseg0", 0);
                }
                xb_push_reg(&c->code, R_DX);
                xb_push_reg(&c->code, R_AX);
                ind_slot = 4;
            } else {
                xb_push_reg(&c->code, R_AX);
                ind_slot = 2;
            }
            total += ind_slot;
        }
        if (ret_mem && is_pascal) {
            if (!n->ret_var) {
                x86_error(c, n, "missing hidden return storage");
                return;
            }
            uint16_t d = (uint16_t)(0u - (uint16_t)n->ret_var->offset);
            xb_lea_ax_bp(&c->code, d);
            if (c->far_data) {
                xb8(&c->code, 0x8Cu); xb8(&c->code, 0xD2u); // MOV DX, SS
                xb_push_reg(&c->code, R_DX);
                xb_push_reg(&c->code, R_AX);
                total += 4;
            } else {
                xb_push_reg(&c->code, R_AX);
                total += 2;
            }
        }
        for (int idx = 0; idx < argc; idx++) {
            int i = is_pascal ? idx : (argc - 1 - idx);
            if (ty_is_mem_c(c, aty[i]) || aty[i]->kind == TY_STRUCT ||
                aty[i]->kind == TY_UNION) {
                gen_expr(c, argv[i]); // 番地を渡す（near=2B, far=4B）
                if (c->far_data) {
                    xb_push_reg(&c->code, R_DX);
                    xb_push_reg(&c->code, R_AX);
                    total += 4;
                } else {
                    xb_push_reg(&c->code, R_AX);
                    total += 2;
                }
                continue;
            }
            if (ty_is_fp(aty[i])) {
                int asz = ty_bytes_c(c, aty[i]);
                if (!x86_fpu_on(c)) {
                    x86_error(c, argv[i], "floating point requires --fpu=8087 or --fpu=287");
                    return;
                }
                gen_expr(c, argv[i]);
                emit_convert(c, argv[i]->ty, aty[i]);
                int nn = (asz == 4) ? 4 : 8;
                xb_sub_sp_imm16(&c->code, (uint16_t)nn);
                xb_mov_bx_sp(&c->code);
                emit_fp_store_ss_bx(c, aty[i], true);
                total += (uint32_t)nn;
                continue;
            }
            int asz = ty_bytes_c(c, aty[i]);
            if (asz > 8) {
                x86_error(c, argv[i], "argument size is not supported on x86 yet");
                return;
            }
            gen_expr(c, argv[i]);
            emit_convert(c, argv[i]->ty, aty[i]);
            if (asz == 4) {
                xb_push_reg(&c->code, R_DX);
                xb_push_reg(&c->code, R_AX);
                total += 4;
            } else {
                xb_push_reg(&c->code, R_AX);
                total += 2;
            }
        }
        if (ret_mem && !is_pascal) {
            if (!n->ret_var) {
                x86_error(c, n, "missing hidden return storage");
                return;
            }
            uint16_t d = (uint16_t)(0u - (uint16_t)n->ret_var->offset);
            xb_lea_ax_bp(&c->code, d);
            if (c->far_data) {
                xb8(&c->code, 0x8Cu); xb8(&c->code, 0xD2u); // MOV DX, SS
                xb_push_reg(&c->code, R_DX);
                xb_push_reg(&c->code, R_AX);
                total += 4;
            } else {
                xb_push_reg(&c->code, R_AX);
                total += 2;
            }
        }
        uint32_t arg_total = total;
        if (indirect) {
            uint32_t off = arg_total - ind_slot;
            xb_mov_bx_sp(&c->code);
            if (call_far) {
                // CALL FAR DWORD PTR SS:[BX + off] (36 FF 9F off16)
                xb8(&c->code, 0x36u);
                xb8(&c->code, 0xFFu); xb8(&c->code, 0x9Fu);
                xb16(&c->code, (uint16_t)off);
            } else {
                if (c->multi_exe) xb8(&c->code, 0x36u); // SS:
                xb8(&c->code, 0x8Bu); // MOV BX,[BX+off]
                xb8(&c->code, 0x9Fu);
                xb16(&c->code, (uint16_t)off);
                xb8(&c->code, 0xFFu); xb8(&c->code, 0xD3u); // CALL BX
            }
        } else if (is_win16_imp) {
            ne_emit_import_call(c, callee_obj->import_mod, callee_obj->import_ord);
        } else if (call_far && !c->far_code) {
            uint32_t co = c->code.len;
            xb8(&c->code, 0x9Au); xb16(&c->code, 0); xb16(&c->code, 0);
            add_fix(c, co, X86_FIX_FAR_CALL, false, n->func_name, 0);
        } else {
            emit_call_sym(c, n->func_name);
        }
        uint32_t caller_clean = is_pascal ? ind_slot : arg_total;
        if (caller_clean) xb_add_sp_imm16(&c->code, (uint16_t)caller_clean);
        if (ret_mem) {
            if (n->ret_var) {
                uint16_t d = (uint16_t)(0u - (uint16_t)n->ret_var->offset);
                xb_lea_ax_bp(&c->code, d);
                if (c->far_data) {
                    xb8(&c->code, 0x8Cu); xb8(&c->code, 0xD2u); // MOV DX, SS
                }
            }
        }
        return;
    }
    default:
        break;
    }

    // 二項演算・比較
    bool cmp = (n->kind == ND_EQ || n->kind == ND_NE || n->kind == ND_LT || n->kind == ND_LE);
    bool shift = (n->kind == ND_SHL || n->kind == ND_SHR);
    bool lhs_ptr = ty_is_ptr_like(n->lhs->ty);
    bool rhs_ptr = ty_is_ptr_like(n->rhs->ty);
    if (c->far_data && (lhs_ptr || rhs_ptr)) {
        if (n->kind == ND_ADD) {
            const sgcc_node_t *pn = lhs_ptr ? n->lhs : n->rhs;
            const sgcc_node_t *in = lhs_ptr ? n->rhs : n->lhs;
            gen_expr(c, pn);
            xb_push_reg(&c->code, R_DX);
            xb_push_reg(&c->code, R_AX);
            gen_expr(c, in);
            emit_convert(c, in->ty, &k_ty_long32_x86);
            xb_mov_rr(&c->code, R_CX, R_DX);
            xb_mov_rr(&c->code, R_BX, R_AX);
            xb_pop_reg(&c->code, R_AX);
            xb_pop_reg(&c->code, R_DX);
            if (c->huge_data) emit_call_sym(c, "__x86_huge_add");
            else xb_alu_rr(&c->code, 0x01u, R_AX, R_BX); // ADD AX, BX (preserve DX seg)
            return;
        }
        if (n->kind == ND_SUB && lhs_ptr && !rhs_ptr) {
            gen_expr(c, n->lhs);
            xb_push_reg(&c->code, R_DX);
            xb_push_reg(&c->code, R_AX);
            gen_expr(c, n->rhs);
            emit_convert(c, n->rhs->ty, &k_ty_long32_x86);
            xb_mov_rr(&c->code, R_CX, R_DX);
            xb_mov_rr(&c->code, R_BX, R_AX);
            xb_pop_reg(&c->code, R_AX);
            xb_pop_reg(&c->code, R_DX);
            if (c->huge_data) {
                // Negate CX:BX then add
                xb8(&c->code, 0xF7u); xb8(&c->code, 0xD3u); // NOT BX
                xb8(&c->code, 0xF7u); xb8(&c->code, 0xD1u); // NOT CX
                xb8(&c->code, 0x83u); xb8(&c->code, 0xC3u); xb8(&c->code, 1); // ADD BX, 1
                xb8(&c->code, 0x83u); xb8(&c->code, 0xD1u); xb8(&c->code, 0); // ADC CX, 0
                emit_call_sym(c, "__x86_huge_add");
            } else {
                xb_alu_rr(&c->code, 0x29u, R_AX, R_BX); // SUB AX, BX (preserve DX seg)
            }
            return;
        }
        if (n->kind == ND_SUB && lhs_ptr && rhs_ptr) {
            gen_expr(c, n->lhs);
            xb_push_reg(&c->code, R_DX);
            xb_push_reg(&c->code, R_AX);
            gen_expr(c, n->rhs);
            xb_mov_rr(&c->code, R_CX, R_DX);
            xb_mov_rr(&c->code, R_BX, R_AX);
            xb_pop_reg(&c->code, R_AX);
            xb_pop_reg(&c->code, R_DX);
            emit_call_sym(c, "__x86_ptr_diff");
            return;
        }
        if (cmp) {
            gen_expr(c, n->lhs);
            if (!lhs_ptr) emit_convert(c, n->lhs->ty, &k_ty_ulong32_x86);
            xb_push_reg(&c->code, R_DX);
            xb_push_reg(&c->code, R_AX);
            gen_expr(c, n->rhs);
            if (!rhs_ptr) emit_convert(c, n->rhs->ty, &k_ty_ulong32_x86);
            xb_mov_rr(&c->code, R_CX, R_DX);
            xb_mov_rr(&c->code, R_BX, R_AX);
            xb_pop_reg(&c->code, R_AX);
            xb_pop_reg(&c->code, R_DX);
            emit_call_sym(c, "__x86_ptr_cmp");
            xb_alu_ax_imm16(&c->code, 0x3Du, 0); // CMP AX, 0
            int cond = (n->kind == ND_EQ) ? 4 : (n->kind == ND_NE) ? 5 : (n->kind == ND_LT) ? 12 : 14;
            xb_setcc_16(&c->code, cond);
            return;
        }
    }
    bool w32 = expr_is_32_c(c, n->lhs) || expr_is_32_c(c, n->rhs) ||
               (n->ty && ty_bytes_c(c, n->ty) == 4);
    bool is_u = common_is_unsigned(n->lhs->ty, n->rhs->ty);
    if (shift) is_u = (n->ty && n->ty->is_unsigned);
    if (ty_is_fp(n->lhs->ty) || ty_is_fp(n->rhs->ty)) {
        if (!x86_fpu_on(c)) {
            x86_error(c, n, "floating point requires --fpu=8087 or --fpu=287");
            return;
        }
        if (ty_is_i64(n->lhs->ty) || ty_is_i64(n->rhs->ty)) {
            x86_error(c, n, "long long expressions are not implemented for x86 yet");
            return;
        }
        bool is_cmp = (n->kind == ND_EQ || n->kind == ND_NE ||
                       n->kind == ND_LT || n->kind == ND_LE);
        const sgcc_type_t *cty =
            ((n->ty && n->ty->kind == TY_DOUBLE) ||
             (n->lhs->ty && n->lhs->ty->kind == TY_DOUBLE) ||
             (n->rhs->ty && n->rhs->ty->kind == TY_DOUBLE))
                ? &k_ty_double_x86 : &k_ty_float_x86;
        int rneed = x86_fp_need(n->rhs);
        bool spill_lhs = sgcc_has_call(n->rhs) ||
                         (n->rhs->kind == ND_COND) || (n->rhs->kind == ND_STMT_EXPR) ||
                         (c->fp_depth + 1 + rneed >= 7);
        gen_expr(c, n->lhs);
        emit_convert(c, n->lhs->ty, cty);
        if (spill_lhs) {
            xb_sub_sp_imm16(&c->code, 8);
            xb_mov_bx_sp(&c->code);
            emit_fp_store_ss_bx(c, &k_ty_double_x86, true);
            gen_expr(c, n->rhs);
            emit_convert(c, n->rhs->ty, cty);
            xb_mov_bx_sp(&c->code);
            xb_fwait(c);
            if (c->multi_exe) xb8(&c->code, 0x36u); // SS:
            xb8(&c->code, 0xDDu); xb8(&c->code, 0x07u); // FLD qword SS:[BX] -> ST(0)=lhs, ST(1)=rhs
            xb_add_sp_imm16(&c->code, 8);
            xb_fwait(c);
            xb8(&c->code, 0xD9u); xb8(&c->code, 0xC9u); // FXCH ST(1) -> ST(1)=lhs, ST(0)=rhs
        } else {
            c->fp_depth++;
            gen_expr(c, n->rhs);
            emit_convert(c, n->rhs->ty, cty);
            c->fp_depth--;
        }
        if (is_cmp) {
            xb_fwait(c);
            xb8(&c->code, 0xD9u); xb8(&c->code, 0xC9u); // FXCH ST(1)
            xb_fwait(c);
            xb8(&c->code, 0xDEu); xb8(&c->code, 0xD9u); // FCOMPP
            emit_fp_stsw_ax(c);
            xb8(&c->code, 0x9Eu);                        // SAHF: CF=C0 ZF=C3 PF=C2
            if (n->kind == ND_EQ) {
                uint32_t j_pf = xb_jcc_placeholder(&c->code, 0xA); // JP
                uint32_t j_nz = xb_jcc_placeholder(&c->code, 5);   // JNE
                xb_mov_reg_imm16(&c->code, R_AX, 1);
                uint32_t j_end = xb_jmp_placeholder(&c->code);
                uint32_t lbl_false = c->code.len;
                xb_mov_reg_imm16(&c->code, R_AX, 0);
                uint32_t lbl_end = c->code.len;
                xb_patch_jcc16(&c->code, j_pf, lbl_false);
                xb_patch_jcc16(&c->code, j_nz, lbl_false);
                xb_patch_rel16(&c->code, j_end, lbl_end);
            } else if (n->kind == ND_NE) {
                uint32_t j_pf = xb_jcc_placeholder(&c->code, 0xA); // JP
                uint32_t j_nz = xb_jcc_placeholder(&c->code, 5);   // JNE
                xb_mov_reg_imm16(&c->code, R_AX, 0);
                uint32_t j_end = xb_jmp_placeholder(&c->code);
                uint32_t lbl_true = c->code.len;
                xb_mov_reg_imm16(&c->code, R_AX, 1);
                uint32_t lbl_end = c->code.len;
                xb_patch_jcc16(&c->code, j_pf, lbl_true);
                xb_patch_jcc16(&c->code, j_nz, lbl_true);
                xb_patch_rel16(&c->code, j_end, lbl_end);
            } else {
                uint32_t j_pf = xb_jcc_placeholder(&c->code, 0xA); // JP -> false
                uint32_t j_true = xb_jcc_placeholder(
                    &c->code, (n->kind == ND_LT) ? 2 : 4); // JB / JE
                uint32_t j_true2 = 0;
                if (n->kind == ND_LE) j_true2 = xb_jcc_placeholder(&c->code, 2); // JB
                uint32_t lbl_false = c->code.len;
                xb_mov_reg_imm16(&c->code, R_AX, 0);
                uint32_t j_end = xb_jmp_placeholder(&c->code);
                uint32_t lbl_true = c->code.len;
                xb_mov_reg_imm16(&c->code, R_AX, 1);
                uint32_t lbl_end = c->code.len;
                xb_patch_jcc16(&c->code, j_pf, lbl_false);
                xb_patch_jcc16(&c->code, j_true, lbl_true);
                if (j_true2) xb_patch_jcc16(&c->code, j_true2, lbl_true);
                xb_patch_rel16(&c->code, j_end, lbl_end);
            }
            return;
        }
        xb_fwait(c);
        switch (n->kind) {
        case ND_ADD: xb8(&c->code, 0xDEu); xb8(&c->code, 0xC1u); break; // FADDP
        case ND_MUL: xb8(&c->code, 0xDEu); xb8(&c->code, 0xC9u); break; // FMULP
        case ND_SUB: xb8(&c->code, 0xDEu); xb8(&c->code, 0xE9u); break; // FSUBP
        case ND_DIV: xb8(&c->code, 0xDEu); xb8(&c->code, 0xF9u); break; // FDIVP
        default:
            x86_error(c, n, "unsupported floating point operation");
            return;
        }
        return;
    }
    if (ty_is_i64(n->lhs->ty) || ty_is_i64(n->rhs->ty)) {
        x86_error(c, n, "long long expressions are not implemented for x86 yet");
        return;
    }
    if (!w32) {
        gen_expr(c, n->lhs);
        xb_push_reg(&c->code, R_AX);
        gen_expr(c, n->rhs);
        xb_mov_rr(&c->code, R_CX, R_AX);
        xb_pop_reg(&c->code, R_AX);
        if (shift) {
            int sh = 0;
            bool const_shift = (n->rhs->kind == ND_NUM);
            if (const_shift) sh = (int)(n->rhs->ival & 31);
            if (const_shift && (c->cpu >= X86_CPU_186)) {
                uint8_t op = 0xC1u;
                xb8(&c->code, op);
                if (n->kind == ND_SHL) xb8(&c->code, 0xE0u);
                else if (is_u) xb8(&c->code, 0xE8u);
                else xb8(&c->code, 0xF8u);
                xb8(&c->code, (uint8_t)sh);
            } else {
                // 変数の回数はもう CX にある（AX で上書きしていた。2026-12-18）
                if (const_shift) {
                    xb8(&c->code, 0xB1u);
                    xb8(&c->code, (uint8_t)sh);
                }
                if (n->kind == ND_SHL) xb8(&c->code, 0xD3u), xb8(&c->code, 0xE0u);
                else if (is_u) xb8(&c->code, 0xD3u), xb8(&c->code, 0xE8u);
                else xb8(&c->code, 0xD3u), xb8(&c->code, 0xF8u);
            }
            return;
        }
        if (cmp) {
            xb_alu_rr(&c->code, 0x39u, R_AX, R_CX); // CMP AX,CX
            int cond = 4;
            switch (n->kind) {
            case ND_EQ: cond = 4; break;
            case ND_NE: cond = 5; break;
            case ND_LT: cond = is_u ? 2 : 12; break;
            case ND_LE: cond = is_u ? 6 : 14; break;
            default: break;
            }
            xb_setcc_16(&c->code, cond);
            return;
        }
        switch (n->kind) {
        case ND_ADD: xb_alu_rr(&c->code, 0x01u, R_AX, R_CX); break;
        case ND_SUB: xb_alu_rr(&c->code, 0x29u, R_AX, R_CX); break;
        case ND_BITAND:
            if (c->cpu >= X86_CPU_V20 && n->rhs->kind == ND_NUM) {
                uint16_t inv = (uint16_t)~(uint16_t)n->rhs->ival;
                if (inv && (inv & (inv - 1u)) == 0) {
                    uint8_t b = 0; while ((inv >> b) != 1u) b++;
                    xb8(&c->code, 0x0Fu); xb8(&c->code, 0x1Bu); xb8(&c->code, 0xC0u); xb8(&c->code, b); // CLR1 AX, b
                    break;
                }
            }
            xb_alu_rr(&c->code, 0x21u, R_AX, R_CX);
            break;
        case ND_BITOR:
            if (c->cpu >= X86_CPU_V20 && n->rhs->kind == ND_NUM) {
                uint16_t m = (uint16_t)n->rhs->ival;
                if (m && (m & (m - 1u)) == 0) {
                    uint8_t b = 0; while ((m >> b) != 1u) b++;
                    xb8(&c->code, 0x0Fu); xb8(&c->code, 0x1Du); xb8(&c->code, 0xC0u); xb8(&c->code, b); // SET1 AX, b
                    break;
                }
            }
            xb_alu_rr(&c->code, 0x09u, R_AX, R_CX);
            break;
        case ND_BITXOR:
            if (c->cpu >= X86_CPU_V20 && n->rhs->kind == ND_NUM) {
                uint16_t m = (uint16_t)n->rhs->ival;
                if (m && (m & (m - 1u)) == 0) {
                    uint8_t b = 0; while ((m >> b) != 1u) b++;
                    xb8(&c->code, 0x0Fu); xb8(&c->code, 0x1Fu); xb8(&c->code, 0xC0u); xb8(&c->code, b); // NOT1 AX, b
                    break;
                }
            }
            xb_alu_rr(&c->code, 0x31u, R_AX, R_CX);
            break;
        case ND_MUL:
            if (is_u) { xb8(&c->code, 0xF7u); xb8(&c->code, 0xE1u); } // MUL CX
            else { xb8(&c->code, 0xF7u); xb8(&c->code, 0xE9u); }      // IMUL CX
            break;
        case ND_DIV:
            if (is_u) { xb8(&c->code, 0x31u); xb8(&c->code, 0xD2u); }
            else xb_cwd(&c->code);
            if (is_u) { xb8(&c->code, 0xF7u); xb8(&c->code, 0xF1u); } // DIV CX
            else { xb8(&c->code, 0xF7u); xb8(&c->code, 0xF9u); }      // IDIV CX
            break;
        case ND_MOD:
            if (is_u) { xb8(&c->code, 0x31u); xb8(&c->code, 0xD2u); }
            else xb_cwd(&c->code);
            if (is_u) { xb8(&c->code, 0xF7u); xb8(&c->code, 0xF1u); }
            else { xb8(&c->code, 0xF7u); xb8(&c->code, 0xF9u); }
            xb_mov_rr(&c->code, R_AX, R_DX);
            break;
        default:
            x86_error(c, n, "unsupported expression node %d", (int)n->kind);
            break;
        }
        return;
    }

    // 32 ビット（long）: 左を DX:AX、右を CX:BX に置く
    const sgcc_type_t *lt32 = (n->lhs->ty && (n->lhs->ty->is_unsigned ||
                                               n->lhs->ty->kind == TY_PTR))
                                  ? &k_ty_ulong32_x86 : &k_ty_long32_x86;
    const sgcc_type_t *rt32 = (n->rhs->ty && (n->rhs->ty->is_unsigned ||
                                               n->rhs->ty->kind == TY_PTR))
                                  ? &k_ty_ulong32_x86 : &k_ty_long32_x86;
    if (shift) {
        gen_expr(c, n->lhs);
        emit_convert(c, n->lhs->ty, lt32);
        xb_push_reg(&c->code, R_DX);
        xb_push_reg(&c->code, R_AX);
        gen_expr(c, n->rhs);
        emit_convert(c, n->rhs->ty, &k_ty_int_x86);
        xb_push_reg(&c->code, R_AX); // 回数
        emit_call_sym(c, (n->kind == ND_SHL) ? "shl32" : (is_u ? "lsr32" : "asr32"));
        xb_add_sp_imm16(&c->code, 6);
        return;
    }
    gen_expr(c, n->lhs);
    emit_convert(c, n->lhs->ty, lt32);
    xb_push_reg(&c->code, R_DX);
    xb_push_reg(&c->code, R_AX);
    gen_expr(c, n->rhs);
    emit_convert(c, n->rhs->ty, rt32);
    xb_mov_rr(&c->code, R_CX, R_DX);
    xb_mov_rr(&c->code, R_BX, R_AX);
    xb_pop_reg(&c->code, R_AX);
    xb_pop_reg(&c->code, R_DX);
    if (cmp) {
        // いったん 0/1 を AX に作る（高語 → 低語の順に比べる）
        if (n->kind == ND_EQ || n->kind == ND_NE) {
            xb_alu_rr(&c->code, 0x39u, R_DX, R_CX); // CMP DX,CX
            uint32_t j_false = xb_jcc_placeholder(&c->code, 5); // JNE
            xb_alu_rr(&c->code, 0x39u, R_AX, R_BX);
            uint32_t j_false2 = xb_jcc_placeholder(&c->code, 5);
            xb_mov_reg_imm16(&c->code, R_AX, 1);
            uint32_t j_end = xb_jmp_placeholder(&c->code);
            uint32_t lbl_false = c->code.len;
            xb_mov_reg_imm16(&c->code, R_AX, 0);
            uint32_t lbl_end = c->code.len;
            xb_patch_jcc16(&c->code, j_false, lbl_false);
            xb_patch_jcc16(&c->code, j_false2, lbl_false);
            xb_patch_rel16(&c->code, j_end, lbl_end);
            if (n->kind == ND_NE) {
                xb8(&c->code, 0x34u); xb8(&c->code, 0x01u); // XOR AL,1
            }
            return;
        }
        int hi_cond = is_u ? 2 : 12; // JB / JL
        // 下位の語は符号によらず符号なしで比べる（2026-12-18 に直した）
        int lo_cond = (n->kind == ND_LE) ? 6 : 2; // JBE / JB
        xb_alu_rr(&c->code, 0x39u, R_DX, R_CX); // CMP DX,CX
        uint32_t j_true1 = xb_jcc_placeholder(&c->code, hi_cond);
        uint32_t j_false1 = xb_jcc_placeholder(&c->code, 5); // JNE
        xb_alu_rr(&c->code, 0x39u, R_AX, R_BX); // CMP AX,BX
        uint32_t j_true2 = xb_jcc_placeholder(&c->code, lo_cond);
        uint32_t lbl_false = c->code.len;
        xb_mov_reg_imm16(&c->code, R_AX, 0);
        uint32_t j_end = xb_jmp_placeholder(&c->code);
        uint32_t lbl_true = c->code.len;
        xb_mov_reg_imm16(&c->code, R_AX, 1);
        uint32_t lbl_end = c->code.len;
        xb_patch_jcc16(&c->code, j_true1, lbl_true);
        xb_patch_jcc16(&c->code, j_false1, lbl_false);
        xb_patch_jcc16(&c->code, j_true2, lbl_true);
        xb_patch_rel16(&c->code, j_end, lbl_end);
        return;
    }
    switch (n->kind) {
    case ND_DIV:
    case ND_MOD: {
        xb_push_reg(&c->code, R_CX);
        xb_push_reg(&c->code, R_BX);
        xb_push_reg(&c->code, R_DX);
        xb_push_reg(&c->code, R_AX);
        emit_call_sym(c, is_u ? "udiv32" : "sdiv32");
        xb_add_sp_imm16(&c->code, 8);
        if (n->kind == ND_MOD) {
            xb_mov_rr(&c->code, R_AX, R_BX); // 余りは CX:BX（BX が下位）
            xb_mov_rr(&c->code, R_DX, R_CX);
        }
        break;
    }
    case ND_ADD:
        xb_alu_rr(&c->code, 0x01u, R_AX, R_BX);
        xb_alu_rr(&c->code, 0x11u, R_DX, R_CX);
        break;
    case ND_SUB:
        xb_alu_rr(&c->code, 0x29u, R_AX, R_BX);
        xb_alu_rr(&c->code, 0x19u, R_DX, R_CX);
        break;
    case ND_BITAND:
        xb_alu_rr(&c->code, 0x21u, R_AX, R_BX);
        xb_alu_rr(&c->code, 0x21u, R_DX, R_CX);
        break;
    case ND_BITOR:
        xb_alu_rr(&c->code, 0x09u, R_AX, R_BX);
        xb_alu_rr(&c->code, 0x09u, R_DX, R_CX);
        break;
    case ND_BITXOR:
        xb_alu_rr(&c->code, 0x31u, R_AX, R_BX);
        xb_alu_rr(&c->code, 0x31u, R_DX, R_CX);
        break;
    case ND_MUL:
        // 左 DX:AX, 右 CX:BX。低位 32 ビットだけを求める
        xb_push_reg(&c->code, R_DX); // 左の上位
        xb_push_reg(&c->code, R_AX); // 左の下位
        xb_push_reg(&c->code, R_CX); // 右の上位
        xb_push_reg(&c->code, R_BX); // 右の下位
        xb8(&c->code, 0x89u); xb8(&c->code, 0xE7u); // MOV DI,SP
        if (c->multi_exe) xb8(&c->code, 0x36u);
        xb8(&c->code, 0x8Bu); xb8(&c->code, 0x05u); // MOV AX,[DI] (右の下位)
        if (c->multi_exe) xb8(&c->code, 0x36u);
        xb8(&c->code, 0xF7u); xb8(&c->code, 0x65u); xb8(&c->code, 0x04u); // MUL word [DI+4]
        xb_mov_rr(&c->code, R_BX, R_AX);
        xb_mov_rr(&c->code, R_CX, R_DX);
        if (c->multi_exe) xb8(&c->code, 0x36u);
        xb8(&c->code, 0x8Bu); xb8(&c->code, 0x05u); // MOV AX,[DI]
        if (c->multi_exe) xb8(&c->code, 0x36u);
        xb8(&c->code, 0xF7u); xb8(&c->code, 0x65u); xb8(&c->code, 0x06u); // MUL word [DI+6]
        xb_alu_rr(&c->code, 0x01u, R_CX, R_AX);
        if (c->multi_exe) xb8(&c->code, 0x36u);
        xb8(&c->code, 0x8Bu); xb8(&c->code, 0x45u); xb8(&c->code, 0x02u); // MOV AX,[DI+2]
        if (c->multi_exe) xb8(&c->code, 0x36u);
        xb8(&c->code, 0xF7u); xb8(&c->code, 0x65u); xb8(&c->code, 0x04u); // MUL word [DI+4]
        xb_alu_rr(&c->code, 0x01u, R_CX, R_AX);
        xb_mov_rr(&c->code, R_AX, R_BX);
        xb_mov_rr(&c->code, R_DX, R_CX);
        xb_add_sp_imm16(&c->code, 8);
        break;
    default:
        x86_error(c, n, "unsupported 32-bit expression node %d", (int)n->kind);
        break;
    }
}

// ---- 文 ----
#include "sgcc_inline_x86.inc"

// 輪・switch の入れ子に入る。深すぎれば -1
static int loop_enter(x86_ctx_t *c, const sgcc_node_t *n) {
    if (c->loop_depth >= X86_MAX_LOOPS) {
        sgcc_error(c->diag, NULL, n->line, "loops are nested too deeply");
        return -1;
    }
    return c->loop_depth++;
}

static void gen_stmt(x86_ctx_t *c, const sgcc_node_t *n) {
    if (!n || c->diag->has_error) return;
    if (c->fo && ox_stmt(c, n)) return;
    switch (n->kind) {
    case ND_BLOCK:
        for (const sgcc_node_t *s = n->body; s; s = s->next) gen_stmt(c, s);
        return;
    case ND_ASM:
        emit_inline_asm_x86(c, n->asm_text, n->line);
        return;
    case ND_EXPR_STMT:
        gen_expr(c, n->lhs);
        if (x86_fpu_on(c) && n->lhs && ty_is_fp(n->lhs->ty)) emit_fp_pop(c);
        return;
    case ND_RETURN:
        if (n->lhs) {
            gen_expr(c, n->lhs);
            if (c->cur_ret_ty && c->cur_ret_ty->kind != TY_VOID)
                emit_convert(c, n->lhs->ty, c->cur_ret_ty);
        }
        u32_vec_push(&c->ret_jumps, &c->n_ret, &c->cap_ret, c->code.len);
        xb_jmp_placeholder(&c->code);
        return;
    case ND_BREAK:
        if (c->loop_depth <= 0) {
            x86_error(c, n, "break outside loop");
            return;
        }
        u32_vec_push(&c->break_jumps[c->loop_depth - 1],
                     &c->n_break[c->loop_depth - 1],
                     &c->cap_break[c->loop_depth - 1], c->code.len);
        xb_jmp_placeholder(&c->code);
        return;
    case ND_CONTINUE: {
        int d = c->loop_depth - 1;
        while (d >= 0 && c->is_switch_frame[d]) d--;
        if (d < 0) {
            x86_error(c, n, "continue outside loop");
            return;
        }
        u32_vec_push(&c->cont_jumps[d], &c->n_cont[d], &c->cap_cont[d], c->code.len);
        xb_jmp_placeholder(&c->code);
        return;
    }
    case ND_LABEL:
        if (c->n_labels < X86_MAX_LABELS && n->label_name) {
            c->labels[c->n_labels].name = n->label_name;
            c->labels[c->n_labels].addr = c->code.len;
            c->n_labels++;
        } else {
            x86_error(c, n, "too many labels");
        }
        gen_stmt(c, n->lhs);
        return;
    case ND_GOTO:
        if (c->n_gotos < X86_MAX_LABELS && n->label_name) {
            c->gotos[c->n_gotos].name = n->label_name;
            c->gotos[c->n_gotos].inst_off = c->code.len;
            c->n_gotos++;
            xb_jmp_placeholder(&c->code);
        } else {
            x86_error(c, n, "too many goto statements");
        }
        return;
    case ND_SWITCH: {
        gen_expr(c, n->cond);
        const bool sw32 = (ty_bytes_c(c, n->cond->ty) == 4);
        int d = loop_enter(c, n);
        if (d < 0) return;
        c->n_break[d] = 0;
        c->n_cont[d] = 0;
        c->is_switch_frame[d] = true;
        int sw_base = c->n_sw_patches;
        for (const sgcc_node_t *cs = n->case_next; cs; cs = cs->case_next) {
            uint32_t j_hi = 0;
            if (sw32) {
                xb_mov_reg_imm16(&c->code, R_CX,
                                 (uint16_t)((uint64_t)cs->ival >> 16));
                xb_alu_rr(&c->code, 0x39u, R_DX, R_CX); // CMP DX,CX
                j_hi = xb_jcc_placeholder(&c->code, 5); // JNE 次の case
            }
            xb_mov_reg_imm16(&c->code, R_CX, (uint16_t)cs->ival);
            xb_alu_rr(&c->code, 0x39u, R_AX, R_CX);
            // 埋める位置は短い Jcc の後ろの JMP（戻り値）。前は Jcc の頭を書き潰していた
            uint32_t j_case = xb_jcc_placeholder(&c->code, 4);
            if (sw32) xb_patch_jcc16(&c->code, j_hi, c->code.len);
            if (c->n_sw_patches >= X86_MAX_CASES) {
                x86_error(c, cs, "too many case labels");
                return;
            }
            c->sw_patches[c->n_sw_patches].node = cs;
            c->sw_patches[c->n_sw_patches].j_off = j_case;
            c->sw_patches[c->n_sw_patches].is_default = false;
            c->n_sw_patches++;
        }
        uint32_t j_def = xb_jmp_placeholder(&c->code);
        if (n->default_case && c->n_sw_patches < (X86_MAX_CASES + 16)) {
            c->sw_patches[c->n_sw_patches].node = n->default_case;
            c->sw_patches[c->n_sw_patches].j_off = j_def;
            c->sw_patches[c->n_sw_patches].is_default = true;
            c->n_sw_patches++;
        }
        gen_stmt(c, n->then_br);
        uint32_t lbl_end = c->code.len;
        if (!n->default_case) xb_patch_rel16(&c->code, j_def, lbl_end);
        for (uint32_t i = 0; i < c->n_break[d]; i++)
            xb_patch_rel16(&c->code, c->break_jumps[d][i], lbl_end);
        c->n_sw_patches = sw_base;
        c->is_switch_frame[d] = false;
        c->loop_depth--;
        return;
    }
    case ND_CASE:
    case ND_DEFAULT:
        for (int i = 0; i < c->n_sw_patches; i++) {
            if (c->sw_patches[i].node == n) {
                if (c->sw_patches[i].is_default)
                    xb_patch_rel16(&c->code, c->sw_patches[i].j_off, c->code.len);
                else
                    xb_patch_jcc16(&c->code, c->sw_patches[i].j_off, c->code.len);
                break;
            }
        }
        gen_stmt(c, n->lhs);
        return;
    case ND_IF: {
        gen_expr(c, n->cond);
        emit_test_zero(c, n->cond->ty);
        uint32_t j_else = xb_jcc_placeholder(&c->code, 4);
        gen_stmt(c, n->then_br);
        if (n->else_br) {
            uint32_t j_end = xb_jmp_placeholder(&c->code);
            uint32_t lbl_else = c->code.len;
            gen_stmt(c, n->else_br);
            uint32_t lbl_end = c->code.len;
            xb_patch_jcc16(&c->code, j_else, lbl_else);
            xb_patch_rel16(&c->code, j_end, lbl_end);
        } else {
            uint32_t lbl_end = c->code.len;
            xb_patch_jcc16(&c->code, j_else, lbl_end);
        }
        return;
    }
    case ND_WHILE: {
        int d = loop_enter(c, n);
        if (d < 0) return;
        c->n_break[d] = 0;
        c->n_cont[d] = 0;
        uint32_t lbl_top = c->code.len;
        gen_expr(c, n->cond);
        emit_test_zero(c, n->cond->ty);
        uint32_t j_end = xb_jcc_placeholder(&c->code, 4);
        gen_stmt(c, n->then_br);
        uint32_t b_top = xb_jmp_placeholder(&c->code);
        uint32_t lbl_end = c->code.len;
        xb_patch_jcc16(&c->code, j_end, lbl_end);
        xb_patch_rel16(&c->code, b_top, lbl_top);
        for (uint32_t i = 0; i < c->n_break[d]; i++)
            xb_patch_rel16(&c->code, c->break_jumps[d][i], lbl_end);
        for (uint32_t i = 0; i < c->n_cont[d]; i++)
            xb_patch_rel16(&c->code, c->cont_jumps[d][i], lbl_top);
        c->loop_depth--;
        return;
    }
    case ND_DO: {
        int d = loop_enter(c, n);
        if (d < 0) return;
        c->n_break[d] = 0;
        c->n_cont[d] = 0;
        uint32_t lbl_top = c->code.len;
        gen_stmt(c, n->then_br);
        uint32_t lbl_cond = c->code.len;
        gen_expr(c, n->cond);
        emit_test_zero(c, n->cond->ty);
        uint32_t j_top = xb_jcc_placeholder(&c->code, 5);
        uint32_t lbl_end = c->code.len;
        xb_patch_jcc16(&c->code, j_top, lbl_top);
        for (uint32_t i = 0; i < c->n_break[d]; i++)
            xb_patch_rel16(&c->code, c->break_jumps[d][i], lbl_end);
        for (uint32_t i = 0; i < c->n_cont[d]; i++)
            xb_patch_rel16(&c->code, c->cont_jumps[d][i], lbl_cond);
        c->loop_depth--;
        return;
    }
    case ND_FOR: {
        int d = loop_enter(c, n);
        if (d < 0) return;
        c->n_break[d] = 0;
        c->n_cont[d] = 0;
        if (n->init) gen_stmt(c, n->init);
        uint32_t lbl_cond = c->code.len;
        uint32_t j_end = 0;
        if (n->cond) {
            gen_expr(c, n->cond);
            emit_test_zero(c, n->cond->ty);
            j_end = xb_jcc_placeholder(&c->code, 4);
        }
        gen_stmt(c, n->then_br);
        uint32_t lbl_inc = c->code.len;
        if (n->inc) {
            gen_expr(c, n->inc);
            if (x86_fpu_on(c) && ty_is_fp(n->inc->ty)) emit_fp_pop(c);
        }
        uint32_t b_cond = xb_jmp_placeholder(&c->code);
        uint32_t lbl_end = c->code.len;
        if (n->cond) xb_patch_jcc16(&c->code, j_end, lbl_end);
        xb_patch_rel16(&c->code, b_cond, lbl_cond);
        for (uint32_t i = 0; i < c->n_break[d]; i++)
            xb_patch_rel16(&c->code, c->break_jumps[d][i], lbl_end);
        for (uint32_t i = 0; i < c->n_cont[d]; i++)
            xb_patch_rel16(&c->code, c->cont_jumps[d][i], lbl_inc);
        c->loop_depth--;
        return;
    }
    default:
        x86_error(c, n, "unsupported statement node %d", (int)n->kind);
        return;
    }
}

// ---- データ・シンボルの配置 ----
typedef struct {
    sgcc_obj_t *g;
    uint32_t off;
} x86_glob_t;

static uint32_t align_up(uint32_t v, uint32_t a) {
    if (a <= 1) return v;
    return (v + a - 1u) & ~(a - 1u);
}

static const char *x86_obj_section_name(const sgcc_obj_t *g) {
    if (g->section && *g->section) return g->section;
    if (g->name && strncmp(g->name, ".Lstr_", 6) == 0) return ".rodata";
    if (g->has_init) return ".data";
    return ".bss";
}
static int x86_chunk_add(x86_ctx_t *c, const char *name, const char *owner,
                         uint32_t align, uint32_t size, uint32_t old_off,
                         uint8_t kind) {
    if (!c->link_mode && !c->object_mode) return -1;
    if (c->n_chunks >= c->cap_chunks) {
        int nc = c->cap_chunks ? c->cap_chunks * 2 : 32;
        sgcc_link_chunk_t *nch = (sgcc_link_chunk_t *)realloc(c->chunks, (size_t)nc * sizeof *nch);
        uint32_t *nold = (uint32_t *)realloc(c->chunk_old, (size_t)nc * sizeof *nold);
        uint8_t *nk = (uint8_t *)realloc(c->chunk_kind, (size_t)nc * sizeof *nk);
        if (!nch || !nold || !nk) {
            if (nch) c->chunks = nch;
            if (nold) c->chunk_old = nold;
            if (nk) c->chunk_kind = nk;
            sgcc_error(c->diag, NULL, 0, "x86: out of memory");
            return -1;
        }
        c->chunks = nch; c->chunk_old = nold; c->chunk_kind = nk; c->cap_chunks = nc;
    }
    int idx = c->n_chunks++;
    memset(&c->chunks[idx], 0, sizeof c->chunks[idx]);
    c->chunks[idx].name = name;
    c->chunks[idx].owner = owner;
    c->chunks[idx].align = align < 1 ? 1 : align;
    c->chunks[idx].size = size;
    c->chunks[idx].is_bss = (kind == 2);
    c->chunk_old[idx] = old_off;
    c->chunk_kind[idx] = kind;
    return idx;
}

static bool x86_lookup_runtime(const char *name, uint32_t *off) {
    for (int i = 0; k_x86_rt_syms[i].name != NULL; i++) {
        if (strcmp(name, k_x86_rt_syms[i].name) == 0) {
            *off = k_x86_rt_syms[i].off;
            return true;
        }
    }
    return false;
}

static bool x86_resolve(const x86_ctx_t *c, const char *name, uint32_t *addr) {
    uint32_t roff = 0;
    // プログラムが自分で定義した同じ名前の関数を先に（2026-12-19）
    for (sgcc_obj_t *g = c->unit->globals; g; g = g->next) {
        if (g->is_func && g->is_defined && (g->sym_addr != 0) && (strcmp(g->name, name) == 0)) {
            *addr = g->sym_addr;
            return true;
        }
    }
    if (x86_lookup_runtime(name, &roff)) {
        *addr = (uint32_t)X86_COM_BASE + c->rt_base + roff;
        return true;
    }
    if (strcmp(name, "stdin") == 0) { *addr = c->addr_stdin; return true; }
    if (strcmp(name, "stdout") == 0) { *addr = c->addr_stdout; return true; }
    if (strcmp(name, "stderr") == 0) { *addr = c->addr_stderr; return true; }
    if (strcmp(name, "errno") == 0) { *addr = c->addr_errno; return true; }
    if (strcmp(name, "_sgcc_sig_tbl") == 0) { *addr = c->addr_sig_tbl; return true; }
    // 像と .bss の終わり。malloc のヒープの始まり（2026-12-19）
    if (strcmp(name, "__bss_end") == 0) { *addr = c->addr_image_end; return true; }
    // 内蔵ヘッダの静的な関数が参照する外部名の受け皿
    if (strcmp(name, "__sgx_read_file") == 0 || strcmp(name, "__sgx_write_file") == 0 ||
        strcmp(name, "remove") == 0 || strcmp(name, "rename") == 0) {
        *addr = (uint32_t)X86_COM_BASE + c->rt_base + 0x344u; // rt_err
        return true;
    }
    if (strcmp(name, "__sgx_ms") == 0 || strcmp(name, "malloc") == 0 ||
        strcmp(name, "calloc") == 0 || strcmp(name, "realloc") == 0 ||
        strcmp(name, "__sgcc_get_fpscr") == 0) {
        *addr = (uint32_t)X86_COM_BASE + c->rt_base + 0x341u; // rt_zero
        return true;
    }
    if (strcmp(name, "free") == 0 || strcmp(name, "__sgcc_set_fpscr") == 0) {
        *addr = (uint32_t)X86_COM_BASE + c->rt_base + 0x348u; // rt_noop
        return true;
    }
    for (sgcc_obj_t *g = c->unit->globals; g; g = g->next) {
        if (strcmp(g->name, name) == 0 && g->sym_addr != 0) {
            *addr = g->sym_addr;
            return true;
        }
    }
    return false;
}

static void x86_emit_function(x86_ctx_t *c, sgcc_obj_t *fn) {
    if (!c->multi_exe && (c->opt != SGCC_O0) && ox_function(c, fn)) return;
    bool fn_pascal = c->ne_mode &&
                     ((fn->win16_flags & (SGCC_W16_PASCAL | SGCC_W16_CALLBACK)) != 0 ||
                      (fn->ty && fn->ty->is_pascal));
    bool fn_cb = c->ne_mode && ((fn->win16_flags & SGCC_W16_CALLBACK) != 0);
    bool fn_far = c->far_code ||
                  (c->ne_mode && (fn_pascal || fn_cb || (fn->win16_flags & SGCC_W16_EXPORT) != 0));

    // ローカルのオフセット (Win16 CALLBACK reserves [BP-2] for saved caller DS)
    int off = fn_cb ? 2 : 0;
    for (sgcc_obj_t *l = fn->locals; l; l = l->next) {
        int al = (l->ty->align > 0) ? l->ty->align : 1;
        int sz = (l->ty->size > 0) ? l->ty->size : 1;
        off = (int)align_up((uint32_t)off, (uint32_t)al);
        off += sz;
        l->offset = off;
    }
    int frame_size = (off + 1) & ~1;
    fn->stack_size = frame_size;
    fn->sym_addr = c->multi_exe ? c->code.len : ((uint32_t)X86_COM_BASE + c->code.len);

    if (fn_cb) {
        // Win16 CALLBACK prologue: INC BP; PUSH BP; MOV BP,SP; PUSH DS; MOV AX,DGROUP; MOV DS,AX
        xb8(&c->code, 0x45u);                       // INC BP
        xb8(&c->code, 0x55u);                       // PUSH BP
        xb8(&c->code, 0x89u); xb8(&c->code, 0xE5u); // MOV BP,SP
        xb8(&c->code, 0x1Eu);                       // PUSH DS (saved at [BP-2])
        xb8(&c->code, 0xB8u);                       // MOV AX, seg(DGROUP)
        uint32_t sw = c->code.len;
        xb16(&c->code, 0xFFFFu);
        add_fix(c, sw, X86_FIX_SEG16, false, "__x86_dgroup", 0);
        xb8(&c->code, 0x8Eu); xb8(&c->code, 0xD8u); // MOV DS, AX
        if (frame_size > 2) xb_sub_sp_imm16(&c->code, (uint16_t)(frame_size - 2));
    } else {
        xb8(&c->code, 0x55u);             // PUSH BP
        xb8(&c->code, 0x89u); xb8(&c->code, 0xE5u); // MOV BP,SP
        if (frame_size > 0) xb_sub_sp_imm16(&c->code, (uint16_t)frame_size);
    }

    // 仮引数を呼び出し元のスタックからローカルへ写す
    sgcc_obj_t *plist[16];
    int np = 0;
    for (sgcc_obj_t *p = fn->params; p && np < 16; p = p->next) plist[np++] = p;
    int base_off = fn_far ? 6 : 4;
    int in_off = base_off;
    for (int i = 0; i < np; i++) {
        const sgcc_obj_t *po = fn_pascal ? plist[i] : plist[np - 1 - i];
        int sz = ty_bytes_c(c, po->ty);
        int words = (sz + 1) >> 1;
        for (int w = 0; w < words; w++) {
            xb_mov_ax_mem_bp(&c->code, (uint16_t)(in_off + w * 2));
            uint16_t d = (uint16_t)(0u - (uint16_t)po->offset + (uint16_t)(w * 2));
            if (sz == 1) {
                xb8(&c->code, 0x88u); xb8(&c->code, 0x86u); // MOV [BP+d], AL
                xb16(&c->code, (uint16_t)(0u - (uint16_t)po->offset));
                break;
            }
            xb8(&c->code, 0x89u); xb8(&c->code, 0x86u); // MOV [BP+d], AX
            xb16(&c->code, d);
        }
        in_off += (sz + 1) & ~1;
    }
    uint16_t pascal_arg_bytes = (uint16_t)(in_off - base_off);
    c->cur_va_off = (uint32_t)in_off;

    c->cur_ret_ty = fn->ty ? fn->ty->ret_ty : NULL;
    c->fp_depth = 0;
    c->n_ret = 0;
    c->n_labels = 0;
    c->n_gotos = 0;
    c->loop_depth = 0;
    gen_stmt(c, fn->body);

    uint32_t lbl_epi = c->code.len;
    for (uint32_t i = 0; i < c->n_ret; i++)
        xb_patch_rel16(&c->code, c->ret_jumps[i], lbl_epi);
    for (int gi = 0; gi < c->n_gotos; gi++) {
        bool found = false;
        for (int li = 0; li < c->n_labels; li++) {
            if (strcmp(c->gotos[gi].name, c->labels[li].name) == 0) {
                xb_patch_rel16(&c->code, c->gotos[gi].inst_off, c->labels[li].addr);
                found = true;
                break;
            }
        }
        if (!found) {
            x86_error(c, NULL, "undefined label '%s'", c->gotos[gi].name);
            break;
        }
    }
    if (fn_cb) {
        xb8(&c->code, 0x8Du); xb8(&c->code, 0x66u); xb8(&c->code, 0xFEu); // LEA SP, [BP-2]
        xb8(&c->code, 0x1Fu); // POP DS
        xb8(&c->code, 0x5Du); // POP BP
        xb8(&c->code, 0x4Du); // DEC BP
    } else {
        xb8(&c->code, 0x89u); xb8(&c->code, 0xECu); // MOV SP,BP
        xb8(&c->code, 0x5Du);                        // POP BP
    }
    if (fn_pascal && pascal_arg_bytes > 0) {
        xb8(&c->code, fn_far ? 0xCAu : 0xC2u); // RETF imm16 / RET imm16
        xb16(&c->code, pascal_arg_bytes);
    } else {
        xb8(&c->code, fn_far ? 0xCBu : 0xC3u); // RETF / RET
    }
}

static bool x86_map_old_addr(x86_ctx_t *c, uint32_t old, uint32_t *out) {
    if (old == 0) return false;
    for (int i = 0; i < c->n_chunks; i++) {
        const sgcc_link_chunk_t *ch = &c->chunks[i];
        if (!ch->placed) continue;
        uint32_t base_old;
        if (c->chunk_kind[i] == 0) base_old = (uint32_t)X86_COM_BASE + c->chunk_old[i];
        else if (c->chunk_kind[i] == 1) base_old = c->old_data_base + c->chunk_old[i];
        else base_old = c->old_bss_base + c->chunk_old[i];
        if (old >= base_old && old < base_old + ch->size) {
            *out = ch->vma + (old - base_old);
            return true;
        }
    }
    return false;
}
static bool x86_resolve_linked(const x86_ctx_t *c, const char *name, uint32_t *addr) {
    uint32_t sv = 0;
    if (sgcc_link_symbol(c->link_script, name, &sv)) {
        *addr = sv;
        return true;
    }
    uint32_t a = 0;
    if (x86_resolve(c, name, &a) && a != 0) {
        *addr = a;
        return true;
    }
    return false;
}
static bool x86_locate_fixup(x86_ctx_t *c, const x86_fixup_t *f, uint32_t *loc) {
    uint8_t want_kind = f->in_data ? 1 : 0;
    for (int i = 0; i < c->n_chunks; i++) {
        if (c->chunk_kind[i] != want_kind) continue;
        const sgcc_link_chunk_t *ch = &c->chunks[i];
        if (!ch->placed) continue;
        uint32_t off = c->chunk_old[i];
        if (f->off >= off && f->off < off + ch->size) {
            *loc = ch->vma + (f->off - off);
            return true;
        }
    }
    return false;
}
static void x86_put16_out(uint8_t *buf, uint32_t file_len, uint32_t addr, uint16_t v) {
    if (addr < X86_COM_BASE) return;
    uint32_t pos = addr - X86_COM_BASE;
    if (pos + 1u >= file_len) return;
    buf[pos] = (uint8_t)(v & 0xFFu);
    buf[pos + 1u] = (uint8_t)(v >> 8);
}
static bool emit_linked_x86(x86_ctx_t *c, const sgcc_unit_t *unit, const char *out_path) {
    if (!sgcc_link_layout(c->link_script, c->chunks, c->n_chunks, c->diag))
        return false;
    for (int i = 0; i < c->n_chunks; i++) {
        sgcc_link_chunk_t *ch = &c->chunks[i];
        if (!ch->placed) continue;
        if (ch->vma < X86_COM_BASE) {
            sgcc_error(c->diag, NULL, 0,
                       "x86: section '%s' at 0x%04X is below the .COM load address 0x0100",
                       ch->owner ? ch->owner : ch->name, (unsigned)ch->vma);
            return false;
        }
        if ((uint64_t)ch->vma + ch->size > 0x10000u) {
            sgcc_error(c->diag, NULL, 0, "x86: section '%s' overflows the 16-bit address space",
                       ch->owner ? ch->owner : ch->name);
            return false;
        }
        if (c->chunk_kind[i] != 2) {
            if (ch->noload) {
                sgcc_error(c->diag, NULL, 0,
                           "x86: code/data section '%s' cannot be NOLOAD in a .COM image",
                           ch->owner ? ch->owner : ch->name);
                return false;
            }
            if (ch->lma != ch->vma) {
                sgcc_error(c->diag, NULL, 0,
                           "x86: .COM requires VMA == LMA for section '%s' (0x%04X != 0x%04X)",
                           ch->owner ? ch->owner : ch->name, (unsigned)ch->vma, (unsigned)ch->lma);
                return false;
            }
        }
    }
    if (c->startup_chunk < 0 || c->startup_chunk >= c->n_chunks ||
        !c->chunks[c->startup_chunk].placed ||
        c->chunks[c->startup_chunk].vma != X86_COM_BASE) {
        sgcc_error(c->diag, NULL, 0,
                   "x86: .COM startup code must be placed at 0x0100 (put .text/startup first at 0x0100)");
        return false;
    }
    uint32_t startup_vma = c->chunks[c->startup_chunk].vma;
    uint32_t startup_old = c->chunk_old[c->startup_chunk];

    // 再配置のためのシンボル（グローバル・実行時関数）を新しい番地へ更新
    for (sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (g->sym_addr == 0) continue;
        uint32_t nv = 0;
        if (!x86_map_old_addr(c, g->sym_addr, &nv)) {
            if (!g->is_extern) {
                sgcc_error(c->diag, NULL, 0, "x86: symbol '%s' is not in any placed section", g->name);
                return false;
            }
            continue;
        }
        g->sym_addr = nv;
    }
    uint32_t nv = 0;
    if (x86_map_old_addr(c, c->addr_stdin, &nv)) c->addr_stdin = nv;
    if (x86_map_old_addr(c, c->addr_stdout, &nv)) c->addr_stdout = nv;
    if (x86_map_old_addr(c, c->addr_stderr, &nv)) c->addr_stderr = nv;
    if (x86_map_old_addr(c, c->addr_errno, &nv)) c->addr_errno = nv;
    if (x86_map_old_addr(c, c->addr_sig_tbl, &nv)) c->addr_sig_tbl = nv;
    if (c->runtime_chunk < 0 || c->runtime_chunk >= c->n_chunks ||
        !c->chunks[c->runtime_chunk].placed) {
        sgcc_error(c->diag, NULL, 0, "x86: runtime section is not placed");
        return false;
    }
    c->rt_base = c->chunks[c->runtime_chunk].vma - X86_COM_BASE;
    if (c->fp_chunk >= 0 && c->fp_chunk < c->n_chunks && c->chunks[c->fp_chunk].placed)
        c->fp_base_addr = c->chunks[c->fp_chunk].vma;

    uint32_t file_end = X86_COM_BASE;
    uint32_t bss_lo = 0xFFFFFFFFu, bss_hi = 0;
    for (int i = 0; i < c->n_chunks; i++) {
        const sgcc_link_chunk_t *ch = &c->chunks[i];
        if (!ch->placed) continue;
        uint32_t end = ch->vma + ch->size;
        if (c->chunk_kind[i] == 2) {
            if (ch->size == 0) continue;
            if (ch->vma < bss_lo) bss_lo = ch->vma;
            if (end > bss_hi) bss_hi = end;
        } else if (end > file_end) {
            file_end = end;
        }
    }
    uint32_t zero_start = 0, zero_end = 0;
    if (bss_hi > bss_lo) {
        zero_start = bss_lo & ~1u;
        zero_end = align_up(bss_hi, 2);
        for (int i = 0; i < c->n_chunks; i++) {
            if (c->chunk_kind[i] == 2 || !c->chunks[i].placed) continue;
            uint32_t s = c->chunks[i].vma, e = s + c->chunks[i].size;
            if (s < zero_end && zero_start < e) {
                sgcc_error(c->diag, NULL, 0,
                           "x86: .bss region [0x%04X,0x%04X) overlaps loaded section '%s'",
                           (unsigned)zero_start, (unsigned)zero_end,
                           c->chunks[i].owner ? c->chunks[i].owner : c->chunks[i].name);
                return false;
            }
        }
    }
    if (file_end < X86_COM_BASE + 1u) file_end = X86_COM_BASE + 1u;
    c->addr_image_end = (zero_end > file_end) ? zero_end : align_up(file_end, 2);
    uint32_t file_len = file_end - X86_COM_BASE;
    uint8_t *buf = (uint8_t *)calloc(1, file_len ? file_len : 1);
    if (!buf) { sgcc_error(c->diag, NULL, 0, "x86: out of memory"); return false; }
    int nouts = 0;
    const sgcc_link_output_t *outs = sgcc_link_outputs(c->link_script, &nouts);
    for (int i = 0; i < nouts; i++) {
        if (outs[i].fill == 0 || outs[i].size == 0 || outs[i].vma < X86_COM_BASE) continue;
        uint64_t a = outs[i].vma, e = (uint64_t)outs[i].vma + outs[i].size;
        if (a >= file_end) continue;
        if (e > file_end) e = file_end;
        memset(buf + (a - X86_COM_BASE), outs[i].fill, (size_t)(e - a));
    }
    for (int i = 0; i < c->n_chunks; i++) {
        sgcc_link_chunk_t *ch = &c->chunks[i];
        if (!ch->placed || c->chunk_kind[i] == 2 || ch->size == 0) continue;
        const xbuf_t *src = (c->chunk_kind[i] == 0) ? &c->code : &c->data;
        uint32_t off = c->chunk_old[i];
        if ((uint64_t)off + ch->size > src->len) {
            sgcc_error(c->diag, NULL, 0, "x86: internal chunk range error");
            free(buf); return false;
        }
        memcpy(buf + (ch->vma - X86_COM_BASE), src->data + off, ch->size);
    }
    // fixup を新しい配置へ適用
    for (x86_fixup_t *f = c->fixups; f; f = f->next) {
        uint32_t loc = 0;
        if (!x86_locate_fixup(c, f, &loc)) {
            sgcc_error(c->diag, NULL, 0, "x86: internal fixup location not found");
            free(buf); return false;
        }
        uint32_t addr = 0;
        if (f->kind == X86_FIX_FPCONST) {
            if (c->fp_chunk < 0 || c->fp_chunk >= c->n_chunks || !c->chunks[c->fp_chunk].placed) {
                sgcc_error(c->diag, NULL, 0, "x86: floating-point constants are not placed");
                free(buf); return false;
            }
            addr = c->chunks[c->fp_chunk].vma + (uint32_t)f->addend;
            uint32_t p = loc - X86_COM_BASE;
            if (p + 1u >= file_len) {
                sgcc_error(c->diag, NULL, 0, "x86: fixup is outside the image");
                free(buf); return false;
            }
            buf[p] = (uint8_t)(addr & 0xFFu);
            buf[p + 1u] = (uint8_t)((addr >> 8) & 0xFFu);
            continue;
        }
        if (!x86_resolve_linked(c, f->sym, &addr)) {
            if (strcmp(f->sym, "main") == 0) {
                for (sgcc_obj_t *g = unit->globals; g; g = g->next)
                    if (g->is_func && g->is_defined && strcmp(g->name, "main") == 0)
                        addr = g->sym_addr;
            }
        }
        if (addr == 0) {
            sgcc_error(c->diag, NULL, 0, "x86: undefined reference to '%s'", f->sym);
            free(buf); return false;
        }
        addr = (uint32_t)(addr + (uint32_t)f->addend);
        uint32_t p = loc - X86_COM_BASE;
        if (f->in_data) {
            if (p + 1u >= file_len) {
                sgcc_error(c->diag, NULL, 0, "x86: data fixup is outside the image");
                free(buf); return false;
            }
            buf[p] = (uint8_t)(addr & 0xFFu);
            buf[p + 1u] = (uint8_t)((addr >> 8) & 0xFFu);
        } else if (f->kind == X86_FIX_ABS16) {
            if (p + 1u >= file_len) {
                sgcc_error(c->diag, NULL, 0, "x86: fixup is outside the image");
                free(buf); return false;
            }
            buf[p] = (uint8_t)(addr & 0xFFu);
            buf[p + 1u] = (uint8_t)((addr >> 8) & 0xFFu);
        } else {
            int32_t d = (int32_t)addr - (int32_t)(loc + 3u);
            if (p + 2u >= file_len) {
                sgcc_error(c->diag, NULL, 0, "x86: relative fixup is outside the image");
                free(buf); return false;
            }
            buf[p + 1u] = (uint8_t)(d & 0xFF);
            buf[p + 2u] = (uint8_t)((uint32_t)d >> 8);
        }
    }
    // 起動コードの bss クリア範囲と main 呼び出し
    uint32_t loc_bss_start = startup_vma + (c->startup_bss_start_off - startup_old);
    uint32_t loc_bss_words = startup_vma + (c->startup_bss_words_off - startup_old);
    uint32_t loc_main = startup_vma + (c->startup_main_call_off - startup_old);
    if (loc_bss_start + 1u >= file_end || loc_bss_words + 1u >= file_end || loc_main + 2u >= file_end) {
        sgcc_error(c->diag, NULL, 0, "x86: startup code is not inside the image");
        free(buf); return false;
    }
    uint32_t bss_words = zero_end > zero_start ? (zero_end - zero_start) / 2u : 0u;
    if (bss_words > 0xFFFFu) {
        sgcc_error(c->diag, NULL, 0, "x86: bss is too large for a .COM file");
        free(buf); return false;
    }
    x86_put16_out(buf, file_len, loc_bss_start, (uint16_t)zero_start);
    x86_put16_out(buf, file_len, loc_bss_words, (uint16_t)bss_words);
    uint32_t main_addr = 0;
    for (sgcc_obj_t *g = unit->globals; g; g = g->next)
        if (g->is_func && g->is_defined && strcmp(g->name, "main") == 0)
            main_addr = g->sym_addr;
    if (main_addr == 0) {
        sgcc_error(c->diag, NULL, 0, "x86: main() is not defined");
        free(buf); return false;
    }
    int32_t md = (int32_t)main_addr - (int32_t)(loc_main + 3u);
    {
        uint32_t p = loc_main - X86_COM_BASE;
        buf[p + 1u] = (uint8_t)(md & 0xFF);
        buf[p + 2u] = (uint8_t)((uint32_t)md >> 8);
    }
    uint32_t max_end = file_end;
    if (zero_end > max_end) max_end = zero_end;
    if ((uint64_t)(max_end - X86_COM_BASE) >= X86_COM_LIMIT) {
        sgcc_error(c->diag, NULL, 0, "x86: .COM image is too large (%lu bytes)",
                   (unsigned long)(max_end - X86_COM_BASE));
        free(buf); return false;
    }
    FILE *fp = fopen(out_path, "wb");
    bool ok = true;
    if (!fp) {
        sgcc_error(c->diag, out_path, 0, "cannot open output file for writing");
        ok = false;
    } else {
        if (file_len > 0 && fwrite(buf, 1, file_len, fp) != file_len) ok = false;
        fclose(fp);
    }
    free(buf);
    return ok;
}

typedef struct {
    const sgcc_unit_t *unit;
    const char **names;
    int n, cap;
    bool has_asm;
} x86_reach_t;
static sgcc_obj_t *x86_find_defined_func(const sgcc_unit_t *u, const char *name) {
    for (sgcc_obj_t *g = u->globals; g; g = g->next)
        if (g->is_func && g->is_defined && strcmp(g->name, name) == 0) return g;
    return NULL;
}
static bool x86_reach_has(const x86_reach_t *r, const char *name) {
    for (int i = 0; i < r->n; i++) if (strcmp(r->names[i], name) == 0) return true;
    return false;
}
static void x86_reach_mark(x86_reach_t *r, const char *name) {
    if (!name || !*name || x86_reach_has(r, name)) return;
    const sgcc_obj_t *const fn = x86_find_defined_func(r->unit, name);
    if (fn == NULL) return;
    if (r->n >= r->cap) {
        int nc = r->cap ? r->cap * 2 : 64;
        const char **na = (const char **)realloc(r->names, (size_t)nc * sizeof(char *));
        if (!na) return;
        r->names = na; r->cap = nc;
    }
    r->names[r->n++] = fn->name; // 節の名前は先に返されるので、関数の側の名前を持つ
}
static void x86_reach_walk(x86_reach_t *r, const sgcc_node_t *n) {
    if (!n) return;
    if (n->kind == ND_ASM) r->has_asm = true;
    if (n->kind == ND_CALL && n->func_name) x86_reach_mark(r, n->func_name);
    if (n->kind == ND_VAR && n->var && n->var->is_func) x86_reach_mark(r, n->var->name);
    x86_reach_walk(r, n->lhs); x86_reach_walk(r, n->rhs);
    x86_reach_walk(r, n->cond); x86_reach_walk(r, n->then_br);
    x86_reach_walk(r, n->else_br); x86_reach_walk(r, n->init);
    x86_reach_walk(r, n->inc);
    for (const sgcc_node_t *x = n->body; x; x = x->next) x86_reach_walk(r, x);
    for (const sgcc_node_t *x = n->args; x; x = x->next) x86_reach_walk(r, x);
}
static void x86_build_reach(const sgcc_unit_t *u, x86_reach_t *r, bool all_globals) {
    memset(r, 0, sizeof *r);
    r->unit = u;
    if (u->reach_roots) {
        for (int i = 0; i < u->n_reach_roots; i++) x86_reach_mark(r, u->reach_roots[i]);
    } else {
        x86_reach_mark(r, u->args_wrapper ? "__sgcc_start_main" : "main");
        x86_reach_mark(r, "WinMain");
        x86_reach_mark(r, "LibMain");
        x86_reach_mark(r, "WEP");
        for (sgcc_obj_t *g = u->globals; g; g = g->next) {
            if (g->is_func && g->is_defined &&
                ((!g->is_static && (all_globals || strncmp(g->name, "__sgcc_", 7) != 0)) ||
                 (g->win16_flags & (SGCC_W16_CALLBACK | SGCC_W16_EXPORT)) != 0))
                x86_reach_mark(r, g->name);
        }
    }
    for (sgcc_obj_t *g = u->globals; g; g = g->next) {
        if (!g->is_func) {
            for (const sgcc_greloc_t *gr = g->init_relocs; gr; gr = gr->next)
                x86_reach_mark(r, gr->sym_name);
        }
    }
    for (int i = 0; i < r->n; i++) {
        const sgcc_obj_t *fn = x86_find_defined_func(u, r->names[i]);
        if (fn) x86_reach_walk(r, fn->body);
    }
    if (r->has_asm) {
        for (sgcc_obj_t *g = u->globals; g; g = g->next)
            if (g->is_func && g->is_defined) x86_reach_mark(r, g->name);
        for (int i = 0; i < r->n; i++) {
            const sgcc_obj_t *fn = x86_find_defined_func(u, r->names[i]);
            if (fn) x86_reach_walk(r, fn->body);
        }
    }
}


static bool x86_find_chunk_old(const x86_ctx_t *c, uint8_t kind, uint32_t old,
                               int *ch, uint32_t *coff) {
    for (int i = 0; i < c->n_chunks; i++) {
        if (c->chunk_kind[i] != kind) continue;
        uint32_t st = c->chunk_old[i], en = st + c->chunks[i].size;
        if (old >= st && old < en) { *ch = i; *coff = old - st; return true; }
    }
    return false;
}
static sgcc_obj_t *x86_find_global2(const sgcc_unit_t *u, const char *name) {
    for (sgcc_obj_t *g = u ? u->globals : NULL; g; g = g->next)
        if (g->name && strcmp(g->name, name) == 0) return g;
    return NULL;
}
static const char *x86_alias_sym(const sgcc_unit_t *u, const char *s) {
    if (!s) return s;
    const char *const lc = sgcc_libc_ref(u, s); // malloc・ファイルはリンクで足す
    if (lc != NULL) return lc;
    if (strcmp(s, "__sgx_ms") == 0 || strcmp(s, "__sgcc_get_fpscr") == 0)
        return "rt_zero";
    if (strcmp(s, "__sgcc_set_fpscr") == 0)
        return "rt_noop";
    return s;
}
// .o の e_flags: CPU・FPU・メモリモデル（リンクのときに混ざりを断る）
static uint32_t x86_elf_flags(const x86_ctx_t *c) {
    return (uint32_t)c->cpu | ((uint32_t)c->fpu << 8) | ((uint32_t)c->model << SGCC_ELF_X86_MODEL_SHIFT);
}
static bool emit_object_x86(x86_ctx_t *c, uint8_t **out_data, uint32_t *out_len) {
    if (!out_data || !out_len) return false;
    *out_data = NULL; *out_len = 0;
    int nch = c->n_chunks;
    int *csec = (int *)calloc((size_t)(nch > 0 ? nch : 1), sizeof(int));
    uint32_t *coff = (uint32_t *)calloc((size_t)(nch > 0 ? nch : 1), sizeof(uint32_t));
    if (!csec || !coff) {
        sgcc_error(c->diag, NULL, 0, "x86: out of memory");
        free(csec); free(coff); return false;
    }
    sgcc_elf_module_t *m = sgcc_elf_module_new(SGCC_ELF_MACHINE_X86, x86_elf_flags(c), false, c->diag);
    if (!m) { free(csec); free(coff); return false; }
    bool ok = true;
    for (int i = 0; i < nch && ok; i++) {
        const char *nm = c->chunks[i].name ? c->chunks[i].name : ".text";
        bool is_bss = (c->chunk_kind[i] == 2) || strncmp(nm, ".bss", 4) == 0;
        int sec = sgcc_elf_module_add_section(m, nm, c->chunks[i].align, is_bss, c->diag);
        if (sec < 0) { ok = false; break; }
        uint32_t sz = c->chunks[i].size, old = c->chunk_old[i];
        const uint8_t *src = NULL;
        if (c->chunk_kind[i] == 0) {
            if ((uint64_t)old + sz > c->code.len) {
                sgcc_error(c->diag, NULL, 0, "x86: internal chunk range error");
                ok = false; break;
            }
            src = c->code.data + old;
        } else if (c->chunk_kind[i] == 1) {
            if ((uint64_t)old + sz > c->data.len) {
                sgcc_error(c->diag, NULL, 0, "x86: internal chunk range error");
                ok = false; break;
            }
            src = c->data.data + old;
        }
        uint32_t off = sgcc_elf_module_reserve(m, sec, sz, c->chunks[i].align, src, c->diag);
        if (c->diag->has_error) { ok = false; break; }
        csec[i] = sec; coff[i] = off;
    }
    // ユーザーのグローバル関数・変数
    for (sgcc_obj_t *g = c->unit->globals; g && ok; g = g->next) {
        if (g->is_func && !g->is_defined) continue;
        if (!g->is_func && g->is_extern) continue;
        if (!g->name || !*g->name) continue;
        int kind = g->is_func ? 0 : (g->has_init ? 1 : 2);
        uint32_t old = g->is_func ? (g->sym_addr - (uint32_t)X86_COM_BASE)
                                  : (g->has_init ? (g->sym_addr - c->old_data_base)
                                                 : (g->sym_addr - c->old_bss_base));
        int ch = -1; uint32_t choff = 0;
        if (!x86_find_chunk_old(c, (uint8_t)kind, old, &ch, &choff)) continue;
        int bind = (g->is_static || g->name[0] == '.') ? SGCC_ELFB_LOCAL : SGCC_ELFB_GLOBAL;
        int type = g->is_func ? SGCC_ELFT_FUNC : SGCC_ELFT_OBJECT;
        uint32_t sz = g->is_func ? 0u : (g->ty && g->ty->size > 0 ? (uint32_t)g->ty->size : 0u);
        if (!sgcc_elf_module_add_symbol(m, g->name, csec[ch], coff[ch] + choff, sz,
                                        bind, type, c->diag)) { ok = false; break; }
    }
    // 組み込み BSS
    static const struct { const char *n; size_t off; } kB[] = {
        {"stdin", offsetof(x86_ctx_t, addr_stdin)},
        {"stdout", offsetof(x86_ctx_t, addr_stdout)},
        {"stderr", offsetof(x86_ctx_t, addr_stderr)},
        {"errno", offsetof(x86_ctx_t, addr_errno)},
        {"_sgcc_sig_tbl", offsetof(x86_ctx_t, addr_sig_tbl)},
    };
    for (int i = 0; i < 5 && ok; i++) {
        uint32_t old = (*(const uint32_t *)((const uint8_t *)c + kB[i].off)) - c->old_bss_base;
        int ch = -1; uint32_t choff = 0;
        if (!x86_find_chunk_old(c, 2, old, &ch, &choff)) continue;
        const sgcc_obj_t *g = x86_find_global2(c->unit, kB[i].n);
        if (g && g->is_defined) continue;
        if (!sgcc_elf_module_add_symbol(m, kB[i].n, csec[ch], coff[ch] + choff, 2,
                                        sgcc_is_shared_var(kB[i].n) ? SGCC_ELFB_WEAK : SGCC_ELFB_LOCAL,
                                        SGCC_ELFT_OBJECT, c->diag)) {
            ok = false; break;
        }
    }
    // ランタイムのシンボル（k_x86_rt_syms）
    if (ok && c->runtime_chunk >= 0 && c->runtime_chunk < nch) {
        int rch = c->runtime_chunk;
        for (int i = 0; k_x86_rt_syms[i].name != NULL && ok; i++) {
            const sgcc_obj_t *g = x86_find_global2(c->unit, k_x86_rt_syms[i].name);
            if (g && g->is_defined) continue;
            if (!sgcc_elf_module_add_symbol(m, k_x86_rt_syms[i].name, csec[rch],
                                            coff[rch] + k_x86_rt_syms[i].off, 0,
                                            SGCC_ELFB_LOCAL, SGCC_ELFT_FUNC, c->diag)) {
                ok = false; break;
            }
        }
    }
    // fp 定数の先頭シンボル
    if (ok && c->fp_chunk >= 0 && c->fp_chunk < nch) {
        if (!sgcc_elf_module_add_symbol(m, "__x86_fpconst", csec[c->fp_chunk],
                                        coff[c->fp_chunk], 0, SGCC_ELFB_LOCAL,
                                        SGCC_ELFT_OBJECT, c->diag)) ok = false;
    }
    // 再配置
    for (x86_fixup_t *f = c->fixups; f && ok; f = f->next) {
        int ch = -1; uint32_t choff = 0;
        uint8_t kind = f->in_data ? 1 : 0;
        if (!x86_find_chunk_old(c, kind, f->off, &ch, &choff)) {
            sgcc_error(c->diag, NULL, 0, "x86: fixup offset is not in any section");
            ok = false; break;
        }
        uint32_t type;
        const char *sym;
        int32_t addend = f->addend;
        if (f->kind == X86_FIX_FPCONST) {
            type = 20; // R_386_16
            sym = "__x86_fpconst";
        } else if (f->kind == X86_FIX_ABS16) {
            type = 20;
            sym = x86_alias_sym(c->unit, f->sym);
        } else if (f->kind == X86_FIX_SEG16) {
            type = SGCC_ELF_R_X86_SEG16;
            sym = f->sym;
        } else {
            type = 21; // R_386_PC16
            sym = x86_alias_sym(c->unit, f->sym);
            // 命令は E8/E9 + rel16。再配置位置は rel16 の先頭（命令 + 1）、
            // PC は命令 + 3 なので ELF の S + A - P に合わせて A を -2 にする。
            choff += 1u;
            addend -= 2;
        }
        if (!sgcc_elf_module_add_reloc(m, csec[ch], coff[ch] + choff, type, sym,
                                       addend, c->diag)) { ok = false; break; }
    }
    uint8_t *buf = NULL; uint32_t blen = 0;
    if (ok) ok = sgcc_elf_module_write(m, &buf, &blen, c->diag);
    sgcc_elf_module_free(m); free(csec); free(coff);
    if (!ok) { free(buf); return false; }
    *out_data = buf; *out_len = blen;
    return true;
}

static void x86_ctx_free(x86_ctx_t *c) {
    for (x86_fixup_t *f = c->fixups; f;) {
        x86_fixup_t *nx = f->next;
        free(f->sym);
        free(f);
        f = nx;
    }
    for (int i = 0; i < X86_MAX_LOOPS; i++) {
        free(c->break_jumps[i]);
        free(c->cont_jumps[i]);
    }
    free(c->ret_jumps);
    free(c->chunks);
    free(c->chunk_old);
    free(c->chunk_kind);
    if (c->link_script) sgcc_link_free(c->link_script);
    if (c->n_csegs > 0 && c->csegs) {
        if (c->cur_cseg >= 0 && c->cur_cseg < c->n_csegs)
            c->csegs[c->cur_cseg].buf = c->code;
        for (int i = 0; i < c->n_csegs; i++) {
            free(c->csegs[i].buf.data);
            free(c->csegs[i].buf.j);
        }
        free(c->csegs);
        c->code.data = NULL;
        c->code.j = NULL;
    } else {
        free(c->code.data);
        free(c->code.j);
    }
    if (c->dsegs) {
        for (int i = 0; i < c->n_dsegs; i++) {
            free(c->dsegs[i].buf.data);
            free(c->dsegs[i].buf.j);
        }
        free(c->dsegs);
    }
    free(c->msyms);
    free(c->mz_relocs);
    free(c->dyn_rt);
    free(c->ol);
    free(c->op);
    free(c->data.data);
    free(c->fpdata.data);
}

// ---- Multi-segment MZ .EXE helpers (compact / medium / large / huge) ----
static int x86_cseg_new(x86_ctx_t *c) {
    if (c->n_csegs > 0 && c->cur_cseg >= 0 && c->cur_cseg < c->n_csegs)
        c->csegs[c->cur_cseg].buf = c->code;
    if (c->n_csegs >= c->cap_csegs) {
        int nc = c->cap_csegs ? c->cap_csegs * 2 : 8;
        x86_seg_t *na = (x86_seg_t *)realloc(c->csegs, (size_t)nc * sizeof(x86_seg_t));
        if (!na) return -1;
        c->csegs = na;
        c->cap_csegs = nc;
    }
    int idx = c->n_csegs++;
    memset(&c->csegs[idx], 0, sizeof(x86_seg_t));
    c->cur_cseg = idx;
    c->code = c->csegs[idx].buf;
    return idx;
}

static void x86_cseg_switch(x86_ctx_t *c, int idx) {
    if (c->cur_cseg == idx) return;
    if (c->cur_cseg >= 0 && c->cur_cseg < c->n_csegs)
        c->csegs[c->cur_cseg].buf = c->code;
    c->cur_cseg = idx;
    c->code = c->csegs[idx].buf;
}

static int x86_dseg_new(x86_ctx_t *c) {
    if (c->n_dsegs >= c->cap_dsegs) {
        int nc = c->cap_dsegs ? c->cap_dsegs * 2 : 8;
        x86_seg_t *na = (x86_seg_t *)realloc(c->dsegs, (size_t)nc * sizeof(x86_seg_t));
        if (!na) return -1;
        c->dsegs = na;
        c->cap_dsegs = nc;
    }
    int idx = c->n_dsegs++;
    memset(&c->dsegs[idx], 0, sizeof(x86_seg_t));
    return idx;
}

static int x86_msym_add(x86_ctx_t *c, const char *name, int seg_idx,
                        uint16_t para, uint16_t off, bool is_func) {
    if (c->n_msyms >= c->cap_msyms) {
        int nc = c->cap_msyms ? c->cap_msyms * 2 : 64;
        x86_msym_t *na = (x86_msym_t *)realloc(c->msyms, (size_t)nc * sizeof(x86_msym_t));
        if (!na) return -1;
        c->msyms = na;
        c->cap_msyms = nc;
    }
    int idx = c->n_msyms++;
    c->msyms[idx].name = name;
    c->msyms[idx].seg_idx = seg_idx;
    c->msyms[idx].para = para;
    c->msyms[idx].off = off;
    c->msyms[idx].is_func = is_func;
    c->msyms[idx].thunk_off = 0;
    return idx;
}

static void x86_mz_add_reloc(x86_ctx_t *c, uint16_t seg_para, uint32_t byte_off) {
    if (c->n_mz_relocs >= c->cap_mz_relocs) {
        int nc = c->cap_mz_relocs ? c->cap_mz_relocs * 2 : 64;
        x86_mz_reloc_t *na = (x86_mz_reloc_t *)realloc(
            c->mz_relocs, (size_t)nc * sizeof(x86_mz_reloc_t));
        if (!na) return;
        c->mz_relocs = na;
        c->cap_mz_relocs = nc;
    }
    uint16_t r_seg = (uint16_t)(seg_para + (uint16_t)(byte_off >> 4));
    uint16_t r_off = (uint16_t)(byte_off & 15u);
    c->mz_relocs[c->n_mz_relocs].off = r_off;
    c->mz_relocs[c->n_mz_relocs].seg = r_seg;
    c->n_mz_relocs++;
}

static bool x86_mresolve(const x86_ctx_t *c, const char *name,
                         uint16_t *out_para, uint16_t *out_off,
                         bool *out_is_func, uint16_t *out_thunk) {
    if (!name) return false;
    if (out_thunk) *out_thunk = 0;
    if (strcmp(name, "__x86_cseg0") == 0) {
        *out_para = 0; *out_off = 0;
        if (out_is_func) *out_is_func = true;
        return true;
    }
    // 1. User-defined functions first (allows overriding runtime functions)
    for (int i = 0; i < c->n_msyms; i++) {
        if (c->msyms[i].is_func && strcmp(c->msyms[i].name, name) == 0) {
            *out_para = c->msyms[i].para;
            *out_off = c->msyms[i].off;
            if (out_is_func) *out_is_func = true;
            if (out_thunk) *out_thunk = c->msyms[i].thunk_off;
            return true;
        }
    }
    // 2. Dynamic runtime functions (in CSEG[0], para = 0)
    uint32_t roff = 0;
    if (x86_lookup_dyn_rt(c, name, &roff)) {
        *out_para = 0;
        *out_off = (uint16_t)roff;
        if (out_is_func) *out_is_func = true;
        if (out_thunk) *out_thunk = (uint16_t)roff; // already in CSEG[0]
        return true;
    }
    // 3. Built-in data symbols (in DGROUP = dsegs[0])
    uint16_t dg_para = (c->n_dsegs > 0) ? c->dsegs[0].para : 0;
    if (strcmp(name, "stdin") == 0)          { *out_para = dg_para; *out_off = (uint16_t)c->addr_stdin;    if (out_is_func) *out_is_func = false; return true; }
    if (strcmp(name, "stdout") == 0)         { *out_para = dg_para; *out_off = (uint16_t)c->addr_stdout;   if (out_is_func) *out_is_func = false; return true; }
    if (strcmp(name, "stderr") == 0)         { *out_para = dg_para; *out_off = (uint16_t)c->addr_stderr;   if (out_is_func) *out_is_func = false; return true; }
    if (strcmp(name, "errno") == 0)          { *out_para = dg_para; *out_off = (uint16_t)c->addr_errno;    if (out_is_func) *out_is_func = false; return true; }
    if (strcmp(name, "_sgcc_sig_tbl") == 0)  { *out_para = dg_para; *out_off = (uint16_t)c->addr_sig_tbl;  if (out_is_func) *out_is_func = false; return true; }
    if (strcmp(name, "__x86_heap_cur") == 0) { *out_para = dg_para; *out_off = (uint16_t)c->addr_heap_cur; if (out_is_func) *out_is_func = false; return true; }
    if (strcmp(name, "__x86_heap_end") == 0) { *out_para = dg_para; *out_off = (uint16_t)c->addr_heap_end; if (out_is_func) *out_is_func = false; return true; }
    if (strcmp(name, "__bss_end") == 0)      { *out_para = dg_para; *out_off = (uint16_t)c->addr_image_end;if (out_is_func) *out_is_func = false; return true; }
    // 4. Stubbed external symbols
    if (strcmp(name, "__sgx_read_file") == 0 || strcmp(name, "__sgx_write_file") == 0 ||
        strcmp(name, "remove") == 0 || strcmp(name, "rename") == 0) {
        if (x86_lookup_dyn_rt(c, "rt_err", &roff)) {
            *out_para = 0; *out_off = (uint16_t)roff;
            if (out_is_func) *out_is_func = true;
            if (out_thunk) *out_thunk = (uint16_t)roff;
            return true;
        }
    }
    if (strcmp(name, "__sgx_ms") == 0 || strcmp(name, "__sgcc_get_fpscr") == 0 ||
        (!c->far_data && !c->ne_mode && (strcmp(name, "malloc") == 0 || strcmp(name, "calloc") == 0 ||
                          strcmp(name, "realloc") == 0))) {
        if (x86_lookup_dyn_rt(c, "rt_zero", &roff)) {
            *out_para = 0; *out_off = (uint16_t)roff;
            if (out_is_func) *out_is_func = true;
            if (out_thunk) *out_thunk = (uint16_t)roff;
            return true;
        }
    }
    if (strcmp(name, "__sgcc_set_fpscr") == 0 || (!c->far_data && !c->ne_mode && strcmp(name, "free") == 0)) {
        if (x86_lookup_dyn_rt(c, "rt_noop", &roff)) {
            *out_para = 0; *out_off = (uint16_t)roff;
            if (out_is_func) *out_is_func = true;
            if (out_thunk) *out_thunk = (uint16_t)roff;
            return true;
        }
    }
    // 5. User data / BSS / string symbols
    for (int i = 0; i < c->n_msyms; i++) {
        if (!c->msyms[i].is_func && strcmp(c->msyms[i].name, name) == 0) {
            *out_para = c->msyms[i].para;
            *out_off = c->msyms[i].off;
            if (out_is_func) *out_is_func = false;
            return true;
        }
    }
    return false;
}

static uint32_t x86_main_arg_bytes(const x86_ctx_t *c, const sgcc_unit_t *unit) {
    if (unit->args_wrapper) return 0;
    for (sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (g->is_func && g->is_defined && strcmp(g->name, "main") == 0) {
            if (!g->ty || g->ty->kind != TY_FUNC || g->ty->n_params <= 0) return 0;
            uint32_t tot = 0;
            for (int i = 0; i < g->ty->n_params; i++) {
                const sgcc_type_t *pt = (g->ty->param_tys && g->ty->param_tys[i])
                                            ? g->ty->param_tys[i]
                                            : &k_ty_int_x86;
                tot += (uint32_t)((ty_bytes_c(c, pt) + 1) & ~1);
            }
            return tot;
        }
    }
    return 0;
}

// ---- -c（compact / medium / large / huge）----
// セグメントへの割り付けはリンカ（el_link_x86_exe）がする。ここでは、起動・実行時・関数・
// データをそれぞれの節に分けて置く
static int x86_mobj_code_sec(x86_ctx_t *c, sgcc_elf_module_t *m, const char *name,
                             const uint8_t *p, uint32_t n) {
    const int sec = sgcc_elf_module_add_section(m, name, 2, false, c->diag);
    if (sec >= 0) sgcc_elf_module_reserve(m, sec, n, 2, p, c->diag);
    return sec;
}
// 大きさの決まった節へ詰め、あふれたら次の番号の節へ移る
static int x86_mobj_data_sec(x86_ctx_t *c, sgcc_elf_module_t *m, bool bss, uint32_t size,
                             uint32_t limit, uint32_t *used, int *no) {
    const bool own = size > 0xF000u; // huge の大きな物は 0 番地から 1 つだけ
    if (c->far_data && *used > 0u && (own || *used >= limit || *used + 1u + size > 0xFFF0u)) {
        ++*no;
        *used = 0;
    }
    char nm[24];
    if (*no == 0) snprintf(nm, sizeof nm, "%s", bss ? ".bss" : ".data");
    else snprintf(nm, sizeof nm, "%s.%d", bss ? ".bss" : ".data", *no);
    *used = own ? 0xFFF0u : (((*used + 1u) & ~1u) + size);
    return sgcc_elf_module_add_section(m, nm, 2, bss, c->diag);
}
static const char *x86_mobj_sym(const x86_ctx_t *c, const char *name) {
    uint32_t roff = 0;
    if (x86_find_defined_func(c->unit, name) || x86_lookup_dyn_rt(c, name, &roff)) return name;
    return x86_alias_sym(c->unit, name);
}
static bool x86_emit_object_multi(x86_ctx_t *c, uint32_t startup_len, uint32_t rt_end,
                                  uint32_t dseg_limit, uint8_t **out_data, uint32_t *out_len) {
    const sgcc_unit_t *const unit = c->unit;
    sgcc_diag_t *diag = c->diag;
    c->csegs[c->cur_cseg].buf = c->code;
    sgcc_elf_module_t *m = sgcc_elf_module_new(SGCC_ELF_MACHINE_X86, x86_elf_flags(c), false, diag);
    int *csec = (int *)malloc((size_t)c->n_csegs * sizeof(int));
    bool ok = (m != NULL) && (csec != NULL);
    int startup_sec = -1, rt_sec = -1, fp_sec = -1;
    // 実行時は使うオブジェクトにだけ入れる（リンカは 1 つだけ残す）
    bool use_rt = false;
    for (x86_fixup_t *f = c->fixups; f && !use_rt; f = f->next) {
        uint32_t roff = 0;
        if (!f->in_data && f->seg_idx == 0 && f->off >= startup_len && f->off < rt_end) continue;
        const char *const sn = x86_mobj_sym(c, f->sym);
        use_rt = !x86_find_defined_func(unit, sn) && x86_lookup_dyn_rt(c, sn, &roff);
    }
    if (ok && startup_len > 0u)
        startup_sec = x86_mobj_code_sec(c, m, ".text.startup", c->csegs[0].buf.data, startup_len);
    if (ok && use_rt)
        rt_sec = x86_mobj_code_sec(c, m, SGCC_ELF_X86_RT_SEC, c->csegs[0].buf.data + startup_len,
                                   rt_end - startup_len);
    for (int i = 0; ok && i < c->n_csegs; i++) {
        const uint32_t at = (i == 0) ? rt_end : 0u;
        char nm[24];
        if (i == 0) snprintf(nm, sizeof nm, ".text");
        else snprintf(nm, sizeof nm, ".text.%d", i);
        csec[i] = -1;
        if (c->csegs[i].buf.len > at)
            csec[i] = x86_mobj_code_sec(c, m, nm, c->csegs[i].buf.data + at, c->csegs[i].buf.len - at);
    }
    if (ok && c->fpdata.len > 0u) {
        fp_sec = sgcc_elf_module_add_section(m, SGCC_ELF_X86_FP_SEC, 2, false, diag);
        sgcc_elf_module_reserve(m, fp_sec, c->fpdata.len, 2, c->fpdata.data, diag);
        ok = sgcc_elf_module_add_symbol(m, "__x86_fpconst", fp_sec, 0, 0, SGCC_ELFB_LOCAL,
                                        SGCC_ELFT_OBJECT, diag);
    }
    for (int i = 0; ok && i < c->n_msyms; i++) {
        const sgcc_obj_t *const g = x86_find_defined_func(unit, c->msyms[i].name);
        const int seg = c->msyms[i].seg_idx;
        ok = sgcc_elf_module_add_symbol(m, c->msyms[i].name, csec[seg],
                                        c->msyms[i].off - (seg == 0 ? rt_end : 0u), 0,
                                        (g && g->is_static) ? SGCC_ELFB_LOCAL : SGCC_ELFB_GLOBAL,
                                        SGCC_ELFT_FUNC, diag);
    }
    const x86_dyn_rt_sym_t *const rt = (const x86_dyn_rt_sym_t *)c->dyn_rt;
    for (int i = 0; ok && rt_sec >= 0 && i < c->n_dyn_rt; i++) {
        if (x86_find_defined_func(unit, rt[i].name)) continue;
        ok = sgcc_elf_module_add_symbol(m, rt[i].name, rt_sec, rt[i].off - startup_len, 0,
                                        SGCC_ELFB_LOCAL, SGCC_ELFT_FUNC, diag);
    }
    // データ: 1 周目は初期値のあるもの、2 周目は .bss
    for (int pass = 0; ok && pass < 2; pass++) {
        uint32_t used = 0;
        int no = 0;
        for (sgcc_obj_t *g = unit->globals; ok && g; g = g->next) {
            if (g->is_func || g->is_extern || (g->has_init ? 0 : 1) != pass) continue;
            const uint32_t n = pass == 0 ? (uint32_t)(g->init_len > 0 ? g->init_len : 1)
                                         : (uint32_t)(g->ty->size > 0 ? g->ty->size : 1);
            if (!c->huge_data && n > 0xFFF0u) {
                sgcc_error(diag, NULL, 0,
                           "x86: object '%s' (%lu bytes) exceeds 64KB segment limit (use --model=huge)",
                           g->name, (unsigned long)n);
                ok = false;
                break;
            }
            const int sec = x86_mobj_data_sec(c, m, pass == 1, n, dseg_limit, &used, &no);
            if (sec < 0) { ok = false; break; }
            const uint32_t off = sgcc_elf_module_reserve(m, sec, n, g->ty->align > 1 ? 2u : 1u,
                                                         pass == 0 ? g->init_data : NULL, diag);
            ok = sgcc_elf_module_add_symbol(m, g->name, sec, off, n,
                                            (g->is_static || g->name[0] == '.') ? SGCC_ELFB_LOCAL : SGCC_ELFB_GLOBAL,
                                            SGCC_ELFT_OBJECT, diag);
            for (const sgcc_greloc_t *gr = g->init_relocs; ok && pass == 0 && gr; gr = gr->next)
                ok = sgcc_elf_module_add_reloc(m, sec, off + (uint32_t)gr->offset,
                                               c->far_data ? SGCC_ELF_R_X86_FAR32 : 20u,
                                               x86_mobj_sym(c, gr->sym_name), (int32_t)gr->addend, diag);
        }
    }
    for (x86_fixup_t *f = c->fixups; ok && f; f = f->next) {
        int sec = csec[f->seg_idx];
        uint32_t off = f->off;
        if (f->seg_idx == 0) {
            if (off < startup_len) sec = startup_sec;
            else if (off < rt_end) { sec = rt_sec; off -= startup_len; }
            else off -= rt_end;
        }
        if (sec < 0) continue; // 入れなかった実行時の中
        uint32_t type = 20;    // R_386_16（medium の関数は、リンカが CSEG0 の中継の番地にする）
        int32_t add = f->addend;
        const char *sym = f->kind == X86_FIX_FPCONST ? "__x86_fpconst" : x86_mobj_sym(c, f->sym);
        switch (f->kind) {
        case X86_FIX_SEG16: type = SGCC_ELF_R_X86_SEG16; break;
        case X86_FIX_FAR_CALL: type = SGCC_ELF_R_X86_FAR32; off += 1u; break;
        case X86_FIX_LOAD_FAR_PTR: type = SGCC_ELF_R_X86_LDFAR; off += 1u; break;
        case X86_FIX_REL16: type = 21; off += 1u; add -= 2; break; // R_386_PC16
        default: break;
        }
        ok = sgcc_elf_module_add_reloc(m, sec, off, type, sym, add, diag);
    }
    ok = ok && !diag->has_error && sgcc_elf_module_write(m, out_data, out_len, diag);
    sgcc_elf_module_free(m);
    free(csec);
    return ok;
}

static bool x86_emit_multi_exe(x86_ctx_t *c, const sgcc_unit_t *unit, const char *out_path,
                               uint8_t **out_data, uint32_t *out_len) {
    sgcc_diag_t *diag = c->diag;
    const char *entry_sym = unit->args_wrapper ? "__sgcc_start_main" : "main";
    uint32_t main_arg_bytes = x86_main_arg_bytes(c, unit);
    const bool obj = out_data != NULL;
    // 起動の中の番地は、オブジェクトではリンカの記号にする
#define MSTART_FIX(k, name) do { if (obj) add_fix(c, c->code.len, (k), false, (name), 0); } while (0)

    uint32_t cseg_limit = 0xD000u; // ~52KB per code segment (leaves room for thunks & last fn)
    uint32_t dseg_limit = 0xE000u; // ~56KB per data segment
#ifdef SGCC_HOST_TEST
    const char *env_c = getenv("SGCC_X86_CSEG_LIMIT");
    if (env_c && *env_c) {
        unsigned long v = strtoul(env_c, NULL, 0);
        if (v >= 64 && v <= 0xF000u) cseg_limit = (uint32_t)v;
    }
    const char *env_d = getenv("SGCC_X86_DSEG_LIMIT");
    if (env_d && *env_d) {
        unsigned long v = strtoul(env_d, NULL, 0);
        if (v >= 64 && v <= 0xF000u) dseg_limit = (uint32_t)v;
    }
#endif

    // ---- 1. CSEG[0]: startup + dynamic runtime ----
    if (x86_cseg_new(c) < 0) { sgcc_error(diag, NULL, 0, "x86: out of memory"); return false; }

    if (obj && !x86_find_defined_func(unit, "main")) goto startup_done; // main のあるファイルにだけ置く
    // Startup at CS:0x0000 (ES=DS=PSP on DOS entry)
    // Save DOS memory top paragraph from PSP:0002 into BX
    xb8(&c->code, 0x26u); xb8(&c->code, 0x8Bu); xb8(&c->code, 0x1Eu); xb16(&c->code, 0x0002u); // MOV BX, ES:[0002h]
    xb8(&c->code, 0xB8u); // MOV AX, dgroup_para (MZ reloc)
    c->startup_dseg_off = c->code.len;
    MSTART_FIX(X86_FIX_SEG16, "__x86_dgroup");
    xb16(&c->code, 0);
    xb8(&c->code, 0x8Eu); xb8(&c->code, 0xD8u); // MOV DS, AX
    xb8(&c->code, 0x8Eu); xb8(&c->code, 0xC0u); // MOV ES, AX

    if (c->far_data) {
        // Initialize heap_end (BX; fallback 0x9FF0 if 0) and heap_cur (MZ reloc)
        xb_alu_rr(&c->code, 0x09u, R_BX, R_BX); // OR BX, BX
        uint32_t jnz_top = xb_jcc_placeholder(&c->code, 5);
        xb_mov_reg_imm16(&c->code, R_BX, 0x9FF0u);
        xb_patch_jcc16(&c->code, jnz_top, c->code.len);
        xb_mov_rr(&c->code, R_AX, R_BX);
        xb8(&c->code, 0xA3u);
        add_fix(c, c->code.len, X86_FIX_ABS16, false, "__x86_heap_end", 0);
        xb16(&c->code, 0);
        xb8(&c->code, 0xB8u); // MOV AX, heap_start_para (MZ reloc)
        c->startup_heap_cur_off = c->code.len;
        MSTART_FIX(X86_FIX_SEG16, "__x86_heap_start");
        xb16(&c->code, 0);
        xb8(&c->code, 0xA3u);
        add_fix(c, c->code.len, X86_FIX_ABS16, false, "__x86_heap_cur", 0);
        xb16(&c->code, 0);
        // Initialize initial free block header at (heap_cur):0000 if heap_cur < heap_end
        xb_alu_rr(&c->code, 0x39u, R_AX, R_BX); // CMP AX, BX
        uint32_t jae_noheap = xb_jcc_placeholder(&c->code, 3);
        xb8(&c->code, 0x8Eu); xb8(&c->code, 0xC0u); // MOV ES, AX
        xb_alu_rr(&c->code, 0x29u, R_BX, R_AX);     // SUB BX, AX (free paras)
        xb8(&c->code, 0x26u); xb8(&c->code, 0x89u); xb8(&c->code, 0x1Eu); xb16(&c->code, 0); // MOV ES:[0], BX
        xb8(&c->code, 0x26u); xb8(&c->code, 0xC7u); xb8(&c->code, 0x06u); xb16(&c->code, 2); xb16(&c->code, 0); // MOV ES:[2], 0
        xb_patch_jcc16(&c->code, jae_noheap, c->code.len);

        // Zero all BSS paragraphs [extra_bss_para .. extra_bss_para + extra_bss_nparas)
        // in 32KB (2048-para = 16384-word) chunks (pure 8086 safe!)
        xb8(&c->code, 0xBEu); // MOV SI, extra_bss_para (MZ reloc if nparas > 0)
        c->startup_ebss_para_off = c->code.len;
        MSTART_FIX(X86_FIX_SEG16, "__x86_ebss");
        xb16(&c->code, 0);
        xb8(&c->code, 0xBAu); // MOV DX, extra_bss_nparas
        c->startup_ebss_nparas_off = c->code.len;
        MSTART_FIX(X86_FIX_ABS16, "__x86_ebss_paras");
        xb16(&c->code, 0);
        xb8(&c->code, 0xFCu); // CLD
        uint32_t lp_bss = c->code.len;
        xb_alu_rr(&c->code, 0x09u, R_DX, R_DX); // OR DX, DX
        uint32_t jz_bss_done = xb_jcc_placeholder(&c->code, 4);
        xb_mov_rr(&c->code, R_CX, R_DX);
        xb8(&c->code, 0x81u); xb8(&c->code, 0xF9u); xb16(&c->code, 2048u); // CMP CX, 2048
        uint32_t jbe_chunk = xb_jcc_placeholder(&c->code, 6);
        xb_mov_reg_imm16(&c->code, R_CX, 2048u);
        xb_patch_jcc16(&c->code, jbe_chunk, c->code.len);
        xb8(&c->code, 0x8Eu); xb8(&c->code, 0xC6u); // MOV ES, SI
        xb_alu_rr(&c->code, 0x31u, R_DI, R_DI);     // XOR DI, DI
        xb_alu_rr(&c->code, 0x31u, R_AX, R_AX);     // XOR AX, AX
        xb_push_reg(&c->code, R_CX);
        xb8(&c->code, 0xD1u); xb8(&c->code, 0xE1u); // SHL CX, 1
        xb8(&c->code, 0xD1u); xb8(&c->code, 0xE1u); // SHL CX, 1
        xb8(&c->code, 0xD1u); xb8(&c->code, 0xE1u); // SHL CX, 1 (words = paras * 8)
        xb8(&c->code, 0xF3u); xb8(&c->code, 0xABu); // REP STOSW
        xb_pop_reg(&c->code, R_CX);
        xb_alu_rr(&c->code, 0x01u, R_SI, R_CX);     // ADD SI, CX
        xb_alu_rr(&c->code, 0x29u, R_DX, R_CX);     // SUB DX, CX
        uint32_t j_bss = xb_jmp_placeholder(&c->code);
        xb_patch_rel16(&c->code, j_bss, lp_bss);
        xb_patch_jcc16(&c->code, jz_bss_done, c->code.len);
        // Restore ES = DS
        xb8(&c->code, 0x1Eu); xb8(&c->code, 0x07u); // PUSH DS; POP ES
    } else {
        // Medium model: clear DGROUP BSS [bss_start .. bss_start + bss_words*2)
        xb_alu_rr(&c->code, 0x31u, R_AX, R_AX);
        xb8(&c->code, 0xFCu); // CLD
        xb8(&c->code, 0xBFu);
        c->startup_bss_start_off = c->code.len;
        MSTART_FIX(X86_FIX_ABS16, "__x86_bss_start");
        xb16(&c->code, 0);
        xb8(&c->code, 0xB9u);
        c->startup_bss_words_off = c->code.len;
        MSTART_FIX(X86_FIX_ABS16, "__x86_bss_words");
        xb16(&c->code, 0);
        xb8(&c->code, 0xF3u); xb8(&c->code, 0xABu); // REP STOSW
    }

    if (x86_fpu_on(c)) {
        xb8(&c->code, 0xDBu); xb8(&c->code, 0xE3u); // FNINIT
    }
    // Push zero dummy arguments for main(argc, argv) if needed
    if (main_arg_bytes > 0) {
        xb_alu_rr(&c->code, 0x31u, R_AX, R_AX);
        for (uint32_t w = 0; w < main_arg_bytes / 2u; w++) xb_push_reg(&c->code, R_AX);
    }
    emit_call_sym(c, entry_sym);
    if (main_arg_bytes > 0) xb_add_sp_imm16(&c->code, (uint16_t)main_arg_bytes);
    xb8(&c->code, 0xB4u); xb8(&c->code, 0x4Cu); // MOV AH, 4Ch
    xb8(&c->code, 0xCDu); xb8(&c->code, 0x21u); // INT 21h

startup_done:;
#undef MSTART_FIX
    // Dynamic runtime in CSEG[0]
    if (obj) xb_align2(&c->code);
    const uint32_t startup_len = c->code.len;
    x86_emit_dyn_runtime(c);
    if (obj) xb_align2(&c->code);
    const uint32_t rt_end = c->code.len;

    // ---- 2. Emit reachable user functions (auto-splitting CSEG for far_code) ----
    x86_reach_t reach;
    x86_build_reach(unit, &reach, obj);
    for (sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (!g->is_func || !g->is_defined) continue;
        if (!x86_reach_has(&reach, g->name)) continue;
        if (c->far_code && c->code.len >= cseg_limit) {
            if (x86_cseg_new(c) < 0) {
                free(reach.names);
                sgcc_error(diag, NULL, 0, "x86: out of memory");
                return false;
            }
        }
        uint32_t foff = c->code.len;
        int fseg = c->cur_cseg;
        x86_emit_function(c, g);
        if (c->code.len > 0xFFFFu) {
            free(reach.names);
            sgcc_error(diag, NULL, 0, "x86: code segment %d overflows 64KB (%lu bytes)",
                       fseg, (unsigned long)c->code.len);
            return false;
        }
        x86_msym_add(c, g->name, fseg, 0, (uint16_t)foff, true);
        sgcc_fn_emitted(unit, g);
    }
    free(reach.names);
    if (diag->has_error) return false;
    if (obj) return x86_emit_object_multi(c, startup_len, rt_end, dseg_limit, out_data, out_len);

    // For medium model: emit 5-byte JMP FAR thunks in CSEG[0] for all user functions
    if (c->model == X86_MODEL_MEDIUM) {
        x86_cseg_switch(c, 0);
        for (int i = 0; i < c->n_msyms; i++) {
            if (!c->msyms[i].is_func) continue;
            if (c->msyms[i].seg_idx == 0) {
                // Already in CSEG[0]: thunk offset can be its direct offset!
                c->msyms[i].thunk_off = c->msyms[i].off;
            } else {
                uint32_t toff = c->code.len;
                c->msyms[i].thunk_off = (uint16_t)toff;
                xb8(&c->code, 0xEAu); // JMP FAR off16:seg16
                xb16(&c->code, c->msyms[i].off);
                xb16(&c->code, 0);    // patched after cseg paras assigned
                // Record a FAR_CALL fixup on the JMP FAR (same layout: +1=off, +3=seg+reloc)
                add_fix_seg(c, toff, X86_FIX_FAR_CALL, false, 0, c->msyms[i].name, 0);
            }
        }
        if (c->code.len > 0xFFFFu) {
            sgcc_error(diag, NULL, 0, "x86: medium model CSEG[0] overflows 64KB");
            return false;
        }
    }

    // Flush active cseg buffer & assign paragraphs to all code segments
    c->csegs[c->cur_cseg].buf = c->code;
    uint32_t cur_para = 0;
    for (int i = 0; i < c->n_csegs; i++) {
        uint32_t padded = align_up(c->csegs[i].buf.len, 16u);
        if (padded > 0x10000u) {
            sgcc_error(diag, NULL, 0, "x86: code segment %d exceeds 64KB", i);
            return false;
        }
        while (c->csegs[i].buf.len < padded) xb8(&c->csegs[i].buf, 0);
        c->csegs[i].para = (uint16_t)cur_para;
        cur_para += padded >> 4;
    }
    // Keep c->code synced with active cseg for safe cleanup
    c->code = c->csegs[c->cur_cseg].buf;

    // Update function symbol paragraphs now that cseg paras are known
    for (int i = 0; i < c->n_msyms; i++) {
        if (c->msyms[i].is_func)
            c->msyms[i].para = c->csegs[c->msyms[i].seg_idx].para;
    }

    // ---- 3. Build DGROUP (dsegs[0]) and additional initialized data segments ----
    if (x86_dseg_new(c) < 0) { sgcc_error(diag, NULL, 0, "x86: out of memory"); return false; }
    // Reserve first 16 bytes of DGROUP so no object has offset 0 (NULL safety)
    for (uint32_t k = 0; k < X86_EXE_DATA_BASE; k++) xb8(&c->dsegs[0].buf, 0);

    // Place fpdata in DGROUP (always accessible via DS:[BX])
    xb_align2(&c->dsegs[0].buf);
    c->fp_base_addr = c->dsegs[0].buf.len;
    for (uint32_t k = 0; k < c->fpdata.len; k++) xb8(&c->dsegs[0].buf, c->fpdata.data[k]);

    // For far_data: place built-in globals (stdin/stdout/stderr/errno/sig_tbl/heap_cur/heap_end)
    // directly in DGROUP as zero-initialized data so DGROUP never collides with dsegs[1]
    if (c->far_data) {
        xb_align2(&c->dsegs[0].buf);
        c->addr_stdin    = c->dsegs[0].buf.len; for (int k = 0; k < 4; k++) xb8(&c->dsegs[0].buf, 0);
        c->addr_stdout   = c->dsegs[0].buf.len; for (int k = 0; k < 4; k++) xb8(&c->dsegs[0].buf, 0);
        c->addr_stderr   = c->dsegs[0].buf.len; for (int k = 0; k < 4; k++) xb8(&c->dsegs[0].buf, 0);
        c->addr_errno    = c->dsegs[0].buf.len; for (int k = 0; k < 2; k++) xb8(&c->dsegs[0].buf, 0);
        c->addr_sig_tbl  = c->dsegs[0].buf.len; for (int k = 0; k < 64; k++) xb8(&c->dsegs[0].buf, 0);
        c->addr_heap_cur = c->dsegs[0].buf.len; for (int k = 0; k < 2; k++) xb8(&c->dsegs[0].buf, 0);
        c->addr_heap_end = c->dsegs[0].buf.len; for (int k = 0; k < 2; k++) xb8(&c->dsegs[0].buf, 0);
    }

    int cur_dseg = 0;
    for (sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (g->is_func || !g->has_init || g->is_extern) continue;
        uint32_t al = (g->ty->align > 0) ? (uint32_t)g->ty->align : 1u;
        if (al > 2u) al = 2u;
        uint32_t gsz = (uint32_t)(g->init_len > 0 ? g->init_len : 1);
        if (!c->huge_data && gsz > 0xFFF0u) {
            sgcc_error(diag, NULL, 0,
                       "x86: object '%s' (%lu bytes) exceeds 64KB segment limit (use --model=huge)",
                       g->name, (unsigned long)gsz);
            return false;
        }
        int target_dseg = cur_dseg;
        if (c->far_data) {
            if (gsz > 0xF000u) {
                // Huge (>64KB) initialized object gets its own multi-paragraph segment at offset 0
                target_dseg = x86_dseg_new(c);
                if (target_dseg < 0) { sgcc_error(diag, NULL, 0, "x86: out of memory"); return false; }
                // Subsequent normal objects should not append after a >64KB object
                cur_dseg = x86_dseg_new(c);
                if (cur_dseg < 0) { sgcc_error(diag, NULL, 0, "x86: out of memory"); return false; }
            } else {
                uint32_t next_off = align_up(c->dsegs[cur_dseg].buf.len, al);
                if ((c->dsegs[cur_dseg].buf.len > 0 && next_off >= dseg_limit) ||
                    next_off + gsz > 0xFFF0u) {
                    cur_dseg = x86_dseg_new(c);
                    if (cur_dseg < 0) { sgcc_error(diag, NULL, 0, "x86: out of memory"); return false; }
                }
                target_dseg = cur_dseg;
            }
        }
        xbuf_t *db = &c->dsegs[target_dseg].buf;
        uint32_t doff = align_up(db->len, al);
        while (db->len < doff) xb8(db, 0);
        xb_reserve(db, gsz);
        if (g->init_data && gsz > 0) {
            memcpy(db->data + db->len, g->init_data, (size_t)gsz);
            db->len += gsz;
        } else {
            for (uint32_t k = 0; k < gsz; k++) xb8(db, 0);
        }
        x86_msym_add(c, g->name, target_dseg, 0, (uint16_t)doff, false);
        for (const sgcc_greloc_t *gr = g->init_relocs; gr; gr = gr->next) {
            x86_fix_kind_t fk = c->far_data ? X86_FIX_FAR_PTR : X86_FIX_ABS16;
            add_fix_seg(c, doff + (uint32_t)gr->offset, fk, true,
                        target_dseg, gr->sym_name, (int32_t)gr->addend);
        }
    }

    // Pad all data segments to 16-byte paragraph boundaries & assign paragraphs
    for (int i = 0; i < c->n_dsegs; i++) {
        uint32_t padded = align_up(c->dsegs[i].buf.len, 16u);
        while (c->dsegs[i].buf.len < padded) xb8(&c->dsegs[i].buf, 0);
        c->dsegs[i].para = (uint16_t)cur_para;
        cur_para += padded >> 4;
    }
    const uint32_t img_end_para = cur_para;
    const uint16_t dgroup_para = c->dsegs[0].para;

    // Update initialized data symbol paragraphs
    for (int i = 0; i < c->n_msyms; i++) {
        if (!c->msyms[i].is_func && c->msyms[i].seg_idx >= 0)
            c->msyms[i].para = c->dsegs[c->msyms[i].seg_idx].para;
    }

    // ---- 4. Layout BSS & stack & heap ----
    uint16_t stack_para = dgroup_para;
    uint16_t stack_sp = 0xFFFEu;
    uint32_t extra_bss_start_para = img_end_para;
    uint32_t extra_bss_nparas = 0;
    uint32_t heap_start_para = img_end_para;
    uint32_t minalloc_paras = 0;

    if (!c->far_data) {
        // Medium model: single DGROUP holds data + BSS + stack
        uint32_t bss_off = align_up(c->dsegs[0].buf.len, 2u);
        uint32_t bss_start = bss_off;
        for (sgcc_obj_t *g = unit->globals; g; g = g->next) {
            if (g->is_func || g->has_init || g->is_extern) continue;
            uint32_t al = (g->ty->align > 0) ? (uint32_t)g->ty->align : 1u;
            if (al > 2u) al = 2u;
            uint32_t sz = (g->ty->size > 0) ? (uint32_t)g->ty->size : 1u;
            bss_off = align_up(bss_off, al);
            x86_msym_add(c, g->name, -1, dgroup_para, (uint16_t)bss_off, false);
            bss_off += sz;
        }
        bss_off = align_up(bss_off, 2u);
        c->addr_stdin   = bss_off; bss_off += 2;
        c->addr_stdout  = bss_off; bss_off += 2;
        c->addr_stderr  = bss_off; bss_off += 2;
        c->addr_errno   = bss_off; bss_off += 2;
        c->addr_sig_tbl = bss_off; bss_off += 32;
        bss_off = align_up(bss_off, 2u);
        if (bss_off >= X86_COM_LIMIT) {
            sgcc_error(diag, NULL, 0, "x86: medium model DGROUP limit exceeded (%lu bytes)",
                       (unsigned long)bss_off);
            return false;
        }
        c->bss_start = bss_start;
        c->bss_size = bss_off - bss_start;
        c->addr_image_end = bss_off;
        uint32_t dgroup_file_paras = (c->dsegs[0].buf.len + 15u) >> 4;
        minalloc_paras = (dgroup_file_paras < 0x1000u) ? (0x1000u - dgroup_file_paras) : 0u;
        xb_patch16(&c->csegs[0].buf, c->startup_bss_start_off, (uint16_t)c->bss_start);
        xb_patch16(&c->csegs[0].buf, c->startup_bss_words_off, (uint16_t)(c->bss_size / 2u));
    } else {
        // Far data (compact / large / huge): user BSS starts at img_end_para
        uint32_t cur_bpara = img_end_para;
        uint32_t cur_boff = 0;
        uint32_t next_bpara = img_end_para;
        for (sgcc_obj_t *g = unit->globals; g; g = g->next) {
            if (g->is_func || g->has_init || g->is_extern) continue;
            uint32_t al = (g->ty->align > 0) ? (uint32_t)g->ty->align : 1u;
            if (al > 2u) al = 2u;
            uint32_t sz = (g->ty->size > 0) ? (uint32_t)g->ty->size : 1u;
            if (!c->huge_data && sz > 0xFFF0u) {
                sgcc_error(diag, NULL, 0,
                           "x86: object '%s' (%lu bytes) exceeds 64KB segment limit (use --model=huge)",
                           g->name, (unsigned long)sz);
                return false;
            }
            if (sz > 0xF000u) {
                // Huge (>64KB) BSS object gets its own contiguous paragraph range at offset 0
                uint32_t p = next_bpara;
                uint32_t np = (sz + 15u) >> 4;
                x86_msym_add(c, g->name, -1, (uint16_t)p, 0, false);
                next_bpara += np;
                cur_bpara = next_bpara;
                cur_boff = 0;
            } else {
                uint32_t off_a = align_up(cur_boff, al);
                if ((cur_boff > 0 && off_a >= dseg_limit) || off_a + sz > 0xFFF0u) {
                    cur_bpara = next_bpara;
                    cur_boff = 0;
                    off_a = 0;
                }
                x86_msym_add(c, g->name, -1, (uint16_t)cur_bpara, (uint16_t)off_a, false);
                cur_boff = off_a + sz;
                uint32_t end_p = cur_bpara + ((cur_boff + 15u) >> 4);
                if (end_p > next_bpara) next_bpara = end_p;
            }
        }
        extra_bss_nparas = next_bpara - extra_bss_start_para;
        if (next_bpara + 0x0900u > 0x9000u) {
            sgcc_error(diag, NULL, 0, "x86: image + BSS exceeds DOS conventional memory (%lu KB)",
                       (unsigned long)(next_bpara / 64u));
            return false;
        }
        // Dedicated 32KB stack segment after BSS
        stack_para = (uint16_t)next_bpara;
        stack_sp = 0x8000u;
        heap_start_para = next_bpara + 0x0800u; // 32KB stack = 0x0800 paras
        c->addr_image_end = c->dsegs[0].buf.len;
        minalloc_paras = (heap_start_para - img_end_para) + 0x0100u; // BSS + stack + 4KB min heap

        xb_patch16(&c->csegs[0].buf, c->startup_heap_cur_off, (uint16_t)heap_start_para);
        x86_mz_add_reloc(c, 0, c->startup_heap_cur_off);
        xb_patch16(&c->csegs[0].buf, c->startup_ebss_para_off, (uint16_t)extra_bss_start_para);
        if (extra_bss_nparas > 0) x86_mz_add_reloc(c, 0, c->startup_ebss_para_off);
        xb_patch16(&c->csegs[0].buf, c->startup_ebss_nparas_off, (uint16_t)extra_bss_nparas);
    }

    // Patch DGROUP segment in startup
    xb_patch16(&c->csegs[0].buf, c->startup_dseg_off, dgroup_para);
    x86_mz_add_reloc(c, 0, c->startup_dseg_off);

    // ---- 5. Apply all code & data fixups and collect MZ relocations ----
    for (x86_fixup_t *f = c->fixups; f; f = f->next) {
        xbuf_t *tb = f->in_data ? &c->dsegs[f->seg_idx].buf : &c->csegs[f->seg_idx].buf;
        uint16_t tpara = f->in_data ? c->dsegs[f->seg_idx].para : c->csegs[f->seg_idx].para;

        if (f->kind == X86_FIX_FPCONST) {
            uint32_t addr = c->fp_base_addr + (uint32_t)f->addend;
            xb_patch16(tb, f->off, (uint16_t)(addr & 0xFFFFu));
            continue;
        }
        uint16_t spara = 0, soff = 0, sthunk = 0;
        bool sis_func = false;
        if (!x86_mresolve(c, f->sym, &spara, &soff, &sis_func, &sthunk)) {
            sgcc_error(diag, NULL, 0, "x86: undefined reference to '%s'", f->sym);
            return false;
        }
        if (f->kind == X86_FIX_SEG16) {
            xb_patch16(tb, f->off, spara);
            x86_mz_add_reloc(c, tpara, f->off);
        } else if (f->kind == X86_FIX_FAR_CALL) {
            // 9A/EA off16 (+1) seg16 (+3, MZ reloc)
            xb_patch16(tb, f->off + 1u, (uint16_t)(soff + (uint16_t)f->addend));
            xb_patch16(tb, f->off + 3u, spara);
            x86_mz_add_reloc(c, tpara, f->off + 3u);
        } else if (f->kind == X86_FIX_LOAD_FAR_PTR) {
            // B8 off16 (+1); BA seg16 (+4, MZ reloc)
            uint16_t op = spara, oo = soff;
            if (f->addend != 0) {
                int32_t lin = ((int32_t)spara << 4) + (int32_t)soff + f->addend;
                if (!c->huge_data && (int32_t)soff + f->addend >= 0 &&
                    (int32_t)soff + f->addend <= 0xFFFF) {
                    oo = (uint16_t)((int32_t)soff + f->addend);
                } else {
                    op = (uint16_t)((uint32_t)lin >> 4);
                    oo = (uint16_t)((uint32_t)lin & 0x0Fu);
                }
            }
            xb_patch16(tb, f->off + 1u, oo);
            xb_patch16(tb, f->off + 4u, op);
            x86_mz_add_reloc(c, tpara, f->off + 4u);
        } else if (f->kind == X86_FIX_FAR_PTR) {
            // 4-byte far pointer in data: off16 (+0), seg16 (+2, MZ reloc)
            uint16_t op = spara, oo = soff;
            if (f->addend != 0) {
                int32_t lin = ((int32_t)spara << 4) + (int32_t)soff + f->addend;
                if (!c->huge_data && (int32_t)soff + f->addend >= 0 &&
                    (int32_t)soff + f->addend <= 0xFFFF) {
                    oo = (uint16_t)((int32_t)soff + f->addend);
                } else {
                    op = (uint16_t)((uint32_t)lin >> 4);
                    oo = (uint16_t)((uint32_t)lin & 0x0Fu);
                }
            }
            xb_patch16(tb, f->off, oo);
            xb_patch16(tb, f->off + 2u, op);
            x86_mz_add_reloc(c, tpara, f->off + 2u);
        } else if (f->kind == X86_FIX_MED_THUNK) {
            xb_patch16(tb, f->off, sthunk);
        } else if (f->kind == X86_FIX_ABS16) {
            if (c->model == X86_MODEL_MEDIUM && sis_func) {
                xb_patch16(tb, f->off, (uint16_t)(sthunk + (uint16_t)f->addend));
            } else {
                xb_patch16(tb, f->off, (uint16_t)(soff + (uint16_t)f->addend));
            }
        } else { // X86_FIX_REL16 (near call in compact model)
            xb_patch_rel16(tb, f->off, (uint32_t)soff + (uint32_t)f->addend);
        }
    }

    // ---- 6. Write MZ .EXE header + reloc table + code segments + data segments ----
    const uint32_t nrel = (uint32_t)c->n_mz_relocs;
    if (nrel > 0xFFFFu) {
        sgcc_error(diag, NULL, 0, "x86: too many MZ relocations (%lu)", (unsigned long)nrel);
        return false;
    }
    const uint32_t hdr_bytes = align_up(28u + nrel * 4u, 16u);
    const uint32_t img_bytes = img_end_para << 4;
    const uint32_t total = hdr_bytes + img_bytes;
    uint8_t *hdr = (uint8_t *)calloc(1, hdr_bytes);
    if (!hdr) { sgcc_error(diag, NULL, 0, "x86: out of memory"); return false; }

    hdr[0] = 'M'; hdr[1] = 'Z';
#define MPUT16(o, v) do { hdr[o] = (uint8_t)((v) & 0xFFu); hdr[(o) + 1] = (uint8_t)(((v) >> 8) & 0xFFu); } while (0)
    MPUT16(0x02, (total % 512u));
    MPUT16(0x04, ((total + 511u) / 512u));
    MPUT16(0x06, nrel);
    MPUT16(0x08, (hdr_bytes >> 4));
    MPUT16(0x0A, (minalloc_paras > 0xFFFFu ? 0xFFFFu : minalloc_paras));
    MPUT16(0x0C, 0xFFFFu);
    MPUT16(0x0E, stack_para);
    MPUT16(0x10, stack_sp);
    MPUT16(0x14, 0x0000u); // IP
    MPUT16(0x16, 0x0000u); // CS
    MPUT16(0x18, 28u);     // relocation table offset
    for (uint32_t i = 0; i < nrel; i++) {
        MPUT16(28u + i * 4u,      c->mz_relocs[i].off);
        MPUT16(28u + i * 4u + 2u, c->mz_relocs[i].seg);
    }
#undef MPUT16

    FILE *fp = fopen(out_path, "wb");
    if (!fp) {
        free(hdr);
        sgcc_error(diag, out_path, 0, "cannot open output file for writing");
        return false;
    }
    bool ok = (fwrite(hdr, 1, hdr_bytes, fp) == hdr_bytes);
    free(hdr);
    for (int i = 0; ok && i < c->n_csegs; i++) {
        if (c->csegs[i].buf.len > 0)
            ok = (fwrite(c->csegs[i].buf.data, 1, c->csegs[i].buf.len, fp) == c->csegs[i].buf.len);
    }
    for (int i = 0; ok && i < c->n_dsegs; i++) {
        if (c->dsegs[i].buf.len > 0)
            ok = (fwrite(c->dsegs[i].buf.data, 1, c->dsegs[i].buf.len, fp) == c->dsegs[i].buf.len);
    }
    fclose(fp);
    return ok;
}

#include "target_x86_ne.inc"

static x86_model_t x86_model_for_target(const sgcc_target_t *tgt);

// .EXE（small）: ヘッダを付けて書く。CS=読み込み先-0x10（番地を .COM と揃える）、DS=SS=データセグメント
static bool x86_finish_exe(x86_ctx_t *c, const char *out_path) {
    sgcc_diag_t *diag = c->diag;
    if (c->code.len > 0xFF00u ||
        (X86_EXE_DATA_BASE + c->data_len + c->bss_size) >= X86_COM_LIMIT) {
        sgcc_error(diag, NULL, 0, "x86: small model limit exceeded (code %lu bytes, data+bss %lu bytes)",
                   (unsigned long)c->code.len,
                   (unsigned long)(X86_EXE_DATA_BASE + c->data_len + c->bss_size));
        return false;
    }
    const uint32_t code_paras = c->data_file_off >> 4;
    xb_patch16(&c->code, c->startup_dseg_off, (uint16_t)code_paras);
    const uint32_t reloc_pos = c->startup_dseg_off;
    const uint32_t data_paras = (X86_EXE_DATA_BASE + c->data_len + 15u) >> 4;
    uint8_t hdr[32];
    memset(hdr, 0, sizeof hdr);
    const uint32_t total = 32u + c->data_file_off + X86_EXE_DATA_BASE + c->data_len;
    hdr[0] = 'M'; hdr[1] = 'Z';
#define PUT16(o, v) do { hdr[o] = (uint8_t)((v) & 0xFFu); hdr[(o) + 1] = (uint8_t)(((v) >> 8) & 0xFFu); } while (0)
    PUT16(0x02, (total % 512u));
    PUT16(0x04, ((total + 511u) / 512u));
    PUT16(0x06, 1u);                       // 再配置 1 件
    PUT16(0x08, 2u);                       // ヘッダ 32 バイト
    PUT16(0x0A, (0x1000u - data_paras));   // min alloc（データセグメントを 64KB まで）
    PUT16(0x0C, 0xFFFFu);
    PUT16(0x0E, code_paras);               // SS
    PUT16(0x10, 0xFFFEu);                  // SP
    PUT16(0x14, (uint32_t)X86_COM_BASE);   // IP
    PUT16(0x16, 0xFFF0u);                  // CS
    PUT16(0x18, 28u);                      // 再配置表の位置
    PUT16(28, (reloc_pos & 15u));          // offset
    PUT16(30, (reloc_pos >> 4));           // segment
#undef PUT16
    FILE *fp = fopen(out_path, "wb");
    if (!fp) {
        sgcc_error(diag, out_path, 0, "cannot open output file for writing");
        return false;
    }
    static const uint8_t pad[X86_EXE_DATA_BASE] = {0};
    bool ok = fwrite(hdr, 1, sizeof hdr, fp) == sizeof hdr;
    ok = ok && fwrite(c->code.data, 1, c->data_file_off, fp) == c->data_file_off;
    ok = ok && fwrite(pad, 1, sizeof pad, fp) == sizeof pad;
    if (ok && c->data_len != 0 && c->data.data)
        ok = fwrite(c->data.data, 1, c->data_len, fp) == c->data_len;
    fclose(fp);
    return ok;
}

static bool x86_emit_impl(const sgcc_unit_t *unit, const sgcc_opts_t *opts,
                          const char *out_path, uint8_t **out_data,
                          uint32_t *out_len, sgcc_diag_t *diag) {
    // 大きいのでスタックには置かない（実機のスタックは小さい）
    static x86_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.unit = unit;
    c.diag = diag;
    c.opts = opts;
    c.startup_chunk = c.runtime_chunk = c.fp_chunk = c.builtins_chunk = -1;
    if (!x86_parse_opts(opts, &c.cpu, &c.fpu, diag)) return false;
    c.model = x86_model_for_target(unit->target);
    c.ne_mode = sgcc_target_is_x86_ne(unit->target);
    c.exe_mode = (c.model != X86_MODEL_TINY) || c.ne_mode;
    c.multi_exe = (c.model >= X86_MODEL_COMPACT) || c.ne_mode;
    c.far_code = (c.model == X86_MODEL_MEDIUM || c.model == X86_MODEL_LARGE ||
                  c.model == X86_MODEL_HUGE);
    c.far_data = (c.model == X86_MODEL_COMPACT || c.model == X86_MODEL_LARGE ||
                  c.model == X86_MODEL_HUGE);
    c.huge_data = (c.model == X86_MODEL_HUGE);
    c.ptr_bytes = c.far_data ? 4 : 2;
    c.arg_base_off = c.far_code ? 6 : 4;
    c.opt = ((opts != NULL) ? opts->opt_level : SGCC_OS);

    if (c.ne_mode) {
        bool ok = x86_emit_ne_exe(&c, unit, out_path);
        x86_ctx_free(&c);
        return ok;
    }
    if (c.multi_exe) {
        bool ok = x86_emit_multi_exe(&c, unit, out_path, out_data, out_len);
        x86_ctx_free(&c);
        return ok;
    }

    c.object_mode = (opts && opts->emit_object) ? true : false;
    if (!c.object_mode && opts && opts->linker_script) {
        c.link_mode = true;
        c.link_script = sgcc_link_parse_file(opts->linker_script, diag);
        if (!c.link_script) return false;
    }

    int main_np = 0;
    bool has_main = false;
    for (sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (g->is_func && g->is_defined && strcmp(g->name, "main") == 0) {
            has_main = true;
            if (g->ty && g->ty->kind == TY_FUNC) main_np = g->ty->n_params;
        }
    }
    if (unit->args_wrapper) main_np = 0; // __sgcc_start_main が main(argc, argv) を呼ぶ
    const char *entry_sym = unit->args_wrapper ? "__sgcc_start_main" : "main";

    // スタートアップ（オブジェクトでは main のあるファイルだけ .text.startup へ）
    if (!c.object_mode || has_main) {
        if (c.exe_mode) {
            xb8(&c.code, 0xB8u);                  // MOV AX, データセグメント（MZ 再配置）
            c.startup_dseg_off = c.code.len;
            if (c.object_mode) add_fix(&c, c.code.len, X86_FIX_SEG16, false, "__x86_dgroup", 0);
            xb16(&c.code, 0);
        } else {
            xb8(&c.code, 0x8Cu); xb8(&c.code, 0xC8u); // MOV AX,CS
        }
        xb8(&c.code, 0x8Eu); xb8(&c.code, 0xD8u); // MOV DS,AX
        xb8(&c.code, 0x8Eu); xb8(&c.code, 0xC0u); // MOV ES,AX
        xb8(&c.code, 0x31u); xb8(&c.code, 0xC0u); // XOR AX,AX
        xb8(&c.code, 0xFCu);                        // CLD
        xb8(&c.code, 0xBFu);                        // MOV DI, bss_start
        c.startup_bss_start_off = c.code.len;
        xb16(&c.code, 0);
        xb8(&c.code, 0xB9u);                        // MOV CX, bss_words
        c.startup_bss_words_off = c.code.len;
        xb16(&c.code, 0);
        xb8(&c.code, 0xF3u); xb8(&c.code, 0xABu);   // REP STOSW
        if (x86_fpu_on(&c)) {
            xb8(&c.code, 0xDBu); xb8(&c.code, 0xE3u); // FNINIT
        }
        xb8(&c.code, 0x31u); xb8(&c.code, 0xC0u);   // XOR AX,AX
        for (int i = 0; i < main_np; i++) xb_push_reg(&c.code, R_AX); // argc/argv はラッパーが渡す
        c.startup_main_call_off = xb_call_placeholder(&c.code);
        if (main_np > 0) xb_add_sp_imm16(&c.code, (uint16_t)(main_np * 2));
        xb8(&c.code, 0xB4u); xb8(&c.code, 0x4Cu);   // MOV AH,4Ch
        xb8(&c.code, 0xCDu); xb8(&c.code, 0x21u);   // INT 21h
        c.startup_chunk = x86_chunk_add(
            &c, c.object_mode ? ".text.startup" : ".text", "startup",
            2, c.code.len, 0, 0);
        if (c.object_mode) {
            // オブジェクトでは BSS の範囲と main の呼び出しを再配置にする
            add_fix(&c, c.startup_bss_start_off, X86_FIX_ABS16, false,
                    "__x86_bss_start", 0);
            add_fix(&c, c.startup_bss_words_off, X86_FIX_ABS16, false,
                    "__x86_bss_words", 0);
            add_fix(&c, c.startup_main_call_off, X86_FIX_REL16, false,
                    entry_sym, 0);
        }
    }

    // 関数（main から届くものだけ）
    x86_reach_t reach;
    x86_build_reach(unit, &reach, c.object_mode);
    for (sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (!g->is_func || !g->is_defined) continue;
        if (!x86_reach_has(&reach, g->name)) continue;
        uint32_t cstart = c.code.len;
        x86_emit_function(&c, g);
        x86_chunk_add(&c, (g->section && *g->section) ? g->section : ".text",
                      g->name, 1, c.code.len - cstart, cstart, 0);
        sgcc_fn_emitted(unit, g);
    }
    free(reach.names);

    if (diag->has_error) {
        x86_ctx_free(&c);
        return false;
    }

    // ランタイム
    xb_align2(&c.code);
    c.rt_base = c.code.len;
    for (uint32_t i = 0; i < (uint32_t)sizeof k_x86_rt; i++) xb8(&c.code, k_x86_rt[i]);
    c.runtime_chunk = x86_chunk_add(&c, c.exe_mode ? SGCC_ELF_X86_RT_SEC : ".text", "runtime", 2,
                                    (uint32_t)sizeof k_x86_rt, c.rt_base, 0);

    // グローバル・文字列のデータ配置
    uint32_t data_off = 0;
    int n_glob = 0;
    for (sgcc_obj_t *g = unit->globals; g; g = g->next) n_glob++;
    x86_glob_t *gl = (x86_glob_t *)calloc((size_t)(n_glob > 0 ? n_glob : 1), sizeof(x86_glob_t));
    if (!gl) {
        sgcc_error(diag, NULL, 0, "x86: out of memory");
        x86_ctx_free(&c);
        return false;
    }
    int gi = 0;
    for (sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (g->is_func || !g->has_init || g->is_extern) continue;
        uint32_t al = (g->ty->align > 0) ? (uint32_t)g->ty->align : 1u;
        if (al > 2u) al = 2u; // .COM の小さなモデル
        data_off = align_up(data_off, al);
        gl[gi].g = g;
        gl[gi].off = data_off;
        uint32_t gsz = (uint32_t)(g->init_len > 0 ? g->init_len : 1);
        x86_chunk_add(&c, x86_obj_section_name(g), g->name, al, gsz, data_off, 1);
        data_off += gsz;
        gi++;
    }
    xb_align2(&c.data);
    data_off = align_up(data_off, 2);
    uint32_t fp_base_off = data_off;
    data_off += c.fpdata.len;
    c.data_len = data_off;
    if (c.fpdata.len > 0)
        c.fp_chunk = x86_chunk_add(&c, ".rodata", "__fpconst", 2,
                                   c.fpdata.len, fp_base_off, 1);

    // bss（いったん bss の中の相対位置を sym_addr に置く）
    uint32_t bss_off = 0;
    for (sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (g->is_func || g->has_init || g->is_extern) continue;
        uint32_t al = (g->ty->align > 0) ? (uint32_t)g->ty->align : 1u;
        if (al > 2u) al = 2u;
        uint32_t sz = (g->ty->size > 0) ? (uint32_t)g->ty->size : 1u;
        bss_off = align_up(bss_off, al);
        g->sym_addr = bss_off;
        x86_chunk_add(&c, x86_obj_section_name(g), g->name, al, sz, bss_off, 2);
        bss_off += sz;
    }
    uint32_t builtin_off = bss_off;
    uint32_t bss_builtin = 0;
    c.addr_stdin = bss_off + bss_builtin; bss_builtin += 2;
    c.addr_stdout = bss_off + bss_builtin; bss_builtin += 2;
    c.addr_stderr = bss_off + bss_builtin; bss_builtin += 2;
    c.addr_errno = bss_off + bss_builtin; bss_builtin += 2;
    c.addr_sig_tbl = bss_off + bss_builtin; bss_builtin += 32;
    c.builtins_chunk = x86_chunk_add(&c, ".bss", "__builtins", 2,
                                     bss_builtin, builtin_off, 2);
    bss_off += bss_builtin;
    bss_off = align_up(bss_off, 2);
    c.bss_size = bss_off;

    // コード＋データの絶対番地
    uint32_t code_end = c.code.len;
    c.data_file_off = align_up(code_end, c.exe_mode ? 16u : 2u);
    while (c.code.len < c.data_file_off) xb8(&c.code, 0);
    // EXE（small）: データは別セグメント（DS=SS）。0 番地は NULL のため 16 バイト空ける
    const uint32_t data_org = c.exe_mode ? (uint32_t)X86_EXE_DATA_BASE
                                         : ((uint32_t)X86_COM_BASE + c.data_file_off);
    c.bss_start = data_org + c.data_len;
    uint32_t data_seg_base = data_org;
    uint32_t bss_seg_base = c.bss_start;
    c.fp_base_addr = data_seg_base + fp_base_off;
    c.old_data_base = data_seg_base;
    c.old_bss_base = bss_seg_base;

    // 初期値データを作る
    for (int i = 0; i < gi; i++) {
        sgcc_obj_t *g = gl[i].g;
        g->sym_addr = data_seg_base + gl[i].off;
    }
    // data を c.data に詰める
    c.data.len = 0;
    uint32_t need = c.data_len;
    xb_reserve(&c.data, need);
    while (c.data.len < need) xb8(&c.data, 0);
    for (int i = 0; i < gi; i++) {
        sgcc_obj_t *g = gl[i].g;
        uint32_t n = (uint32_t)(g->init_len > 0 ? g->init_len : 1);
        if (g->init_data && n > 0)
            memcpy(c.data.data + gl[i].off, g->init_data, (size_t)n);
        for (const sgcc_greloc_t *gr = g->init_relocs; gr; gr = gr->next) {
            add_fix(&c, gl[i].off + (uint32_t)gr->offset, X86_FIX_ABS16, true,
                    gr->sym_name, (int32_t)gr->addend);
        }
    }
    if (c.fpdata.len > 0 && c.fpdata.data != NULL) {
        memcpy(c.data.data + fp_base_off, c.fpdata.data, c.fpdata.len);
    }

    // bss の絶対番地
    for (sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (g->is_func || g->has_init || g->is_extern) continue;
        g->sym_addr = bss_seg_base + g->sym_addr;
    }
    c.addr_stdin = bss_seg_base + c.addr_stdin;
    c.addr_stdout = bss_seg_base + c.addr_stdout;
    c.addr_stderr = bss_seg_base + c.addr_stderr;
    c.addr_errno = bss_seg_base + c.addr_errno;
    c.addr_sig_tbl = bss_seg_base + c.addr_sig_tbl;

    if (c.object_mode) {
        bool ok = emit_object_x86(&c, out_data, out_len);
        free(gl);
        x86_ctx_free(&c);
        return ok;
    }
    if (c.link_mode) {
        bool ok = emit_linked_x86(&c, unit, out_path);
        free(gl);
        x86_ctx_free(&c);
        return ok;
    }

    c.addr_image_end = c.bss_start + c.bss_size;
    // 起動コードの bss と main の埋め
    if (c.bss_size > 0xFFFFu) {
        sgcc_error(diag, NULL, 0, "x86: bss is too large for a .COM file");
        free(gl);
        x86_ctx_free(&c);
        return false;
    }
    xb_patch16(&c.code, c.startup_bss_start_off, (uint16_t)c.bss_start);
    xb_patch16(&c.code, c.startup_bss_words_off, (uint16_t)(c.bss_size / 2u));

    // シンボル解決（コードとデータの fixup）
    for (x86_fixup_t *f = c.fixups; f; f = f->next) {
        uint32_t addr = 0;
        if (f->kind == X86_FIX_FPCONST) {
            addr = c.fp_base_addr + (uint32_t)f->addend;
            xb_patch16(&c.code, f->off, (uint16_t)(addr & 0xFFFFu));
            continue;
        }
        if (!x86_resolve(&c, f->sym, &addr)) {
            if (strcmp(f->sym, "main") == 0) {
                for (sgcc_obj_t *g = unit->globals; g; g = g->next)
                    if (g->is_func && g->is_defined && strcmp(g->name, "main") == 0)
                        addr = g->sym_addr;
            }
        }
        if (addr == 0) {
            sgcc_error(diag, NULL, 0, "x86: undefined reference to '%s'", f->sym);
            free(gl);
            x86_ctx_free(&c);
            return false;
        }
        addr = (uint32_t)(addr + (uint32_t)f->addend);
        if (f->in_data) {
            xb_patch16(&c.data, f->off, (uint16_t)(addr & 0xFFFFu));
        } else if (f->kind == X86_FIX_ABS16) {
            xb_patch16(&c.code, f->off, (uint16_t)(addr & 0xFFFFu));
        } else {
            xb_patch_rel16(&c.code, f->off, addr - (uint32_t)X86_COM_BASE);
        }
    }
    // 起動の main 呼び出しは fixup に入れていないので、名前で解決
    uint32_t main_addr = 0;
    for (sgcc_obj_t *g = unit->globals; g; g = g->next)
        if (g->is_func && g->is_defined && strcmp(g->name, entry_sym) == 0)
            main_addr = g->sym_addr;
    if (main_addr == 0) {
        sgcc_error(diag, NULL, 0, "x86: main() is not defined");
        free(gl);
        x86_ctx_free(&c);
        return false;
    }
    xb_patch_rel16(&c.code, c.startup_main_call_off, main_addr - (uint32_t)X86_COM_BASE);

    if (c.exe_mode) {
        bool eok = x86_finish_exe(&c, out_path);
        free(gl);
        x86_ctx_free(&c);
        return eok;
    }

    // ファイル: コード + データ（.COM は先頭が 0x100）
    uint32_t image_size = c.data_file_off + c.data_len;
    if ((image_size + c.bss_size) >= X86_COM_LIMIT) {
        sgcc_error(diag, NULL, 0, "x86: .COM image is too large (%lu bytes)", (unsigned long)image_size);
        free(gl);
        x86_ctx_free(&c);
        return false;
    }
    FILE *fp = fopen(out_path, "wb");
    if (!fp) {
        sgcc_error(diag, out_path, 0, "cannot open output file for writing");
        free(gl);
        x86_ctx_free(&c);
        return false;
    }
    bool ok = true;
    if (fwrite(c.code.data, 1, c.data_file_off, fp) != c.data_file_off) ok = false;
    if (ok && (c.data_len != 0) &&
        (fwrite(c.data.data, 1, c.data_len, fp) != c.data_len)) {
        ok = false;
    }
    fclose(fp);
    free(gl);
    x86_ctx_free(&c);
    return ok;
}

static bool x86_emit_file(const sgcc_unit_t *unit, const sgcc_opts_t *opts,
                          const char *out_path, sgcc_diag_t *diag) {
    return x86_emit_impl(unit, opts, out_path, NULL, NULL, diag);
}
static bool x86_build_object(const sgcc_unit_t *unit, const sgcc_opts_t *opts,
                             uint8_t **out, uint32_t *out_len, sgcc_diag_t *diag) {
    return x86_emit_impl(unit, opts, NULL, out, out_len, diag);
}

static const char *const k_x86_predefs_tiny[] = {
    "__SGCC_X86__=1", "__X86__=1", "__DOS__=1", "__i86__=1",
    "__TINY__=1", "__SMALL__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=2",
    NULL
};
static const char *const k_x86_predefs_small[] = {
    "__SGCC_X86__=1", "__X86__=1", "__DOS__=1", "__i86__=1",
    "__SMALL__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=2",
    NULL
};
static const char *const k_x86_predefs_medium[] = {
    "__SGCC_X86__=1", "__X86__=1", "__DOS__=1", "__i86__=1",
    "__MEDIUM__=1", "__FAR_CODE__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=2",
    NULL
};
static const char *const k_x86_predefs_compact[] = {
    "__SGCC_X86__=1", "__X86__=1", "__DOS__=1", "__i86__=1",
    "__COMPACT__=1", "__FAR_DATA__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=4",
    NULL
};
static const char *const k_x86_predefs_large[] = {
    "__SGCC_X86__=1", "__X86__=1", "__DOS__=1", "__i86__=1",
    "__LARGE__=1", "__FAR_CODE__=1", "__FAR_DATA__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=4",
    NULL
};
static const char *const k_x86_predefs_huge[] = {
    "__SGCC_X86__=1", "__X86__=1", "__DOS__=1", "__i86__=1",
    "__HUGE__=1", "__FAR_CODE__=1", "__FAR_DATA__=1", "__HUGE_DATA__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=4",
    NULL
};
static const char *const k_x86_predefs_ne_small[] = {
    "__SGCC_X86__=1", "__SGCC_X86_NE__=1", "__X86__=1", "__i86__=1",
    "__WINDOWS__=1", "__WINDOWS_16__=1", "_WIN16=1", "_WINDOWS=1",
    "__SMALL__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=2",
    NULL
};
static const char *const k_x86_predefs_ne_medium[] = {
    "__SGCC_X86__=1", "__SGCC_X86_NE__=1", "__X86__=1", "__i86__=1",
    "__WINDOWS__=1", "__WINDOWS_16__=1", "_WIN16=1", "_WINDOWS=1",
    "__MEDIUM__=1", "__FAR_CODE__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=2",
    NULL
};
static const char *const k_x86_predefs_ne_compact[] = {
    "__SGCC_X86__=1", "__SGCC_X86_NE__=1", "__X86__=1", "__i86__=1",
    "__WINDOWS__=1", "__WINDOWS_16__=1", "_WIN16=1", "_WINDOWS=1",
    "__COMPACT__=1", "__FAR_DATA__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=4",
    NULL
};
static const char *const k_x86_predefs_ne_large[] = {
    "__SGCC_X86__=1", "__SGCC_X86_NE__=1", "__X86__=1", "__i86__=1",
    "__WINDOWS__=1", "__WINDOWS_16__=1", "_WIN16=1", "_WINDOWS=1",
    "__LARGE__=1", "__FAR_CODE__=1", "__FAR_DATA__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=4",
    NULL
};

const sgcc_target_t g_sgcc_target_x86_exe = {
    .name = "x86-exe",
    .desc = "Intel 8086/80186/80286 (16-bit DOS MZ .EXE; --model=small|compact|medium|large|huge)",
    .ptr_size = 2,
    .ptr_align = 2,
    .long_size = 4,
    .long_align = 2,
    .int_size = 2,
    .int_align = 2,
    .double_align = 2,
    .is_little_endian = true,
    .char_is_unsigned = true,
    .out_ext = ".exe",
    .predef_macros = k_x86_predefs_small,
    .emit_file = x86_emit_file,
    .emit_asm = NULL,
    .build_object = x86_build_object,
};

static const sgcc_target_t g_sgcc_target_x86_medium = {
    .name = "x86-exe",
    .desc = "Intel 8086/80186/80286 (16-bit DOS MZ .EXE, medium model)",
    .ptr_size = 2, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = true, .char_is_unsigned = true,
    .out_ext = ".exe", .predef_macros = k_x86_predefs_medium,
    .emit_file = x86_emit_file, .emit_asm = NULL, .build_object = x86_build_object,
};
static const sgcc_target_t g_sgcc_target_x86_compact = {
    .name = "x86-exe",
    .desc = "Intel 8086/80186/80286 (16-bit DOS MZ .EXE, compact model)",
    .ptr_size = 4, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = true, .char_is_unsigned = true,
    .out_ext = ".exe", .predef_macros = k_x86_predefs_compact,
    .emit_file = x86_emit_file, .emit_asm = NULL, .build_object = x86_build_object,
};
static const sgcc_target_t g_sgcc_target_x86_large = {
    .name = "x86-exe",
    .desc = "Intel 8086/80186/80286 (16-bit DOS MZ .EXE, large model)",
    .ptr_size = 4, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = true, .char_is_unsigned = true,
    .out_ext = ".exe", .predef_macros = k_x86_predefs_large,
    .emit_file = x86_emit_file, .emit_asm = NULL, .build_object = x86_build_object,
};
static const sgcc_target_t g_sgcc_target_x86_huge = {
    .name = "x86-exe",
    .desc = "Intel 8086/80186/80286 (16-bit DOS MZ .EXE, huge model)",
    .ptr_size = 4, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = true, .char_is_unsigned = true,
    .out_ext = ".exe", .predef_macros = k_x86_predefs_huge,
    .emit_file = x86_emit_file, .emit_asm = NULL, .build_object = x86_build_object,
};

const sgcc_target_t g_sgcc_target_x86_ne = {
    .name = "x86-ne",
    .desc = "Intel 8086/80286 (16-bit Windows 3.x NE .EXE/.DLL; --model=large|compact|medium|small)",
    .ptr_size = 4, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = true, .char_is_unsigned = true,
    .out_ext = ".exe", .predef_macros = k_x86_predefs_ne_large,
    .emit_file = x86_emit_file, .emit_asm = NULL, .build_object = NULL,
};
static const sgcc_target_t g_sgcc_target_x86_ne_small = {
    .name = "x86-ne",
    .desc = "Intel 8086/80286 (16-bit Windows 3.x NE .EXE/.DLL, small model)",
    .ptr_size = 2, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = true, .char_is_unsigned = true,
    .out_ext = ".exe", .predef_macros = k_x86_predefs_ne_small,
    .emit_file = x86_emit_file, .emit_asm = NULL, .build_object = NULL,
};
static const sgcc_target_t g_sgcc_target_x86_ne_medium = {
    .name = "x86-ne",
    .desc = "Intel 8086/80286 (16-bit Windows 3.x NE .EXE/.DLL, medium model)",
    .ptr_size = 2, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = true, .char_is_unsigned = true,
    .out_ext = ".exe", .predef_macros = k_x86_predefs_ne_medium,
    .emit_file = x86_emit_file, .emit_asm = NULL, .build_object = NULL,
};
static const sgcc_target_t g_sgcc_target_x86_ne_compact = {
    .name = "x86-ne",
    .desc = "Intel 8086/80286 (16-bit Windows 3.x NE .EXE/.DLL, compact model)",
    .ptr_size = 4, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = true, .char_is_unsigned = true,
    .out_ext = ".exe", .predef_macros = k_x86_predefs_ne_compact,
    .emit_file = x86_emit_file, .emit_asm = NULL, .build_object = NULL,
};

static x86_model_t x86_model_for_target(const sgcc_target_t *tgt) {
    if (tgt == &g_sgcc_target_x86_exe || tgt == &g_sgcc_target_x86_ne_small)     return X86_MODEL_SMALL;
    if (tgt == &g_sgcc_target_x86_compact || tgt == &g_sgcc_target_x86_ne_compact) return X86_MODEL_COMPACT;
    if (tgt == &g_sgcc_target_x86_medium || tgt == &g_sgcc_target_x86_ne_medium)  return X86_MODEL_MEDIUM;
    if (tgt == &g_sgcc_target_x86_large || tgt == &g_sgcc_target_x86_ne)          return X86_MODEL_LARGE;
    if (tgt == &g_sgcc_target_x86_huge)                                           return X86_MODEL_HUGE;
    return X86_MODEL_TINY;
}

bool sgcc_target_is_x86_ne(const sgcc_target_t *t) {
    return t == &g_sgcc_target_x86_ne ||
           t == &g_sgcc_target_x86_ne_small ||
           t == &g_sgcc_target_x86_ne_medium ||
           t == &g_sgcc_target_x86_ne_compact;
}
bool sgcc_target_is_x86_exe(const sgcc_target_t *t) {
    return t == &g_sgcc_target_x86_exe ||
           t == &g_sgcc_target_x86_medium ||
           t == &g_sgcc_target_x86_compact ||
           t == &g_sgcc_target_x86_large ||
           t == &g_sgcc_target_x86_huge ||
           sgcc_target_is_x86_ne(t);
}
bool sgcc_target_is_x86(const sgcc_target_t *t) {
    return t == &g_sgcc_target_x86 || sgcc_target_is_x86_exe(t);
}
bool sgcc_x86_has_fpu(const sgcc_target_t *t, const sgcc_opts_t *opts) {
    if (!sgcc_target_is_x86(t)) return false;
    if (!opts || !opts->fpu_name || !*opts->fpu_name) return false;
    return !(eq_ci(opts->fpu_name, "none") || eq_ci(opts->fpu_name, "no") ||
             eq_ci(opts->fpu_name, "off") || eq_ci(opts->fpu_name, "0"));
}

#ifndef SGCC_X86_EXE
#define SGCC_X86_EXE 1
#endif

// --model でメモリモデルを選ぶ (DOS MZ: tiny..huge / Win16 NE: small|compact|medium|large)
const sgcc_target_t *sgcc_x86_select_target(const sgcc_target_t *tgt, const sgcc_opts_t *opts,
                                            sgcc_diag_t *diag) {
    if (sgcc_target_is_x86_ne(tgt)) {
        const sgcc_target_t *res = tgt;
        const char *m = opts ? opts->model_name : NULL;
        if (m && *m) {
            if (eq_ci(m, "small"))        res = &g_sgcc_target_x86_ne_small;
            else if (eq_ci(m, "medium"))  res = &g_sgcc_target_x86_ne_medium;
            else if (eq_ci(m, "compact")) res = &g_sgcc_target_x86_ne_compact;
            else if (eq_ci(m, "large"))   res = &g_sgcc_target_x86_ne;
            else {
                sgcc_error(diag, NULL, 0,
                           "x86-ne: unsupported memory model '%s' (use small, medium, compact or large)", m);
                return NULL;
            }
        }
        return res;
    }
    const sgcc_target_t *res = sgcc_target_is_x86_exe(tgt) ? tgt : &g_sgcc_target_x86;
    const char *m = opts ? opts->model_name : NULL;
    if (m && *m) {
        if (eq_ci(m, "tiny"))         res = &g_sgcc_target_x86;
        else if (eq_ci(m, "small"))   res = &g_sgcc_target_x86_exe;
        else if (eq_ci(m, "compact")) res = &g_sgcc_target_x86_compact;
        else if (eq_ci(m, "medium"))  res = &g_sgcc_target_x86_medium;
        else if (eq_ci(m, "large"))   res = &g_sgcc_target_x86_large;
        else if (eq_ci(m, "huge"))    res = &g_sgcc_target_x86_huge;
        else {
            sgcc_error(diag, NULL, 0,
                       "x86: unknown memory model '%s' (use tiny, small, compact, medium, large or huge)", m);
            return NULL;
        }
    }
    if (sgcc_target_is_x86_exe(res) && !SGCC_X86_EXE) {
        sgcc_error(diag, NULL, 0,
                   "x86: DOS .EXE output is not implemented yet (use --target=x86 for a .COM)");
        return NULL;
    }
    return res;
}

const sgcc_target_t g_sgcc_target_x86 = {
    .name = "x86",
    .desc = "Intel 8086/186/286 & NEC V20/V30/V25/V35/V33/V53 (16-bit DOS .COM; --cpu=8086|186|286|v20|v30|v25|v35|v33|v53 --fpu=none|8087|287)",
    .ptr_size = 2,
    .ptr_align = 2,
    .long_size = 4,
    .long_align = 2,
    .int_size = 2,
    .int_align = 2,
    .double_align = 2,
    .is_little_endian = true,
    .char_is_unsigned = true,
    .out_ext = ".com",
    .predef_macros = k_x86_predefs_tiny,
    .emit_file = x86_emit_file,
    .emit_asm = NULL,
    .build_object = x86_build_object,
};
