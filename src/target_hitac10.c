// target_hitac10.c — HITAC 10 (16-bit 32K-word / 64KB) C99 backend for sgcc (MIT License)
// 2026-12-26 (Checkpoint: Step 4a-4-1)

#include "sgcc.h"
#include "sgcc_link.h"
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define H10_MAX_WORDS    32768u
#define H10_CODE_START   0x0200u

#define H10_OP_L         0x01u
#define H10_OP_A         0x02u
#define H10_OP_S         0x03u
#define H10_OP_N         0x04u
#define H10_OP_X         0x05u
#define H10_OP_O         0x06u
#define H10_OP_ST        0x07u
#define H10_OP_B         0x08u
#define H10_OP_BAL       0x09u
#define H10_OP_KCT       0x0Au
#define H10_OP_SE        0x0Cu
#define H10_OP_CTRL      0x0Du
#define H10_OP_IO        0x0Eu
#define H10_OP_SRL       0x10u
#define H10_OP_SLL       0x11u
#define H10_OP_SRA       0x12u
#define H10_OP_SLA       0x13u
#define H10_OP_SRDL      0x14u
#define H10_OP_SLDL      0x15u
#define H10_OP_SRDA      0x16u
#define H10_OP_SLDA      0x17u
#define H10_OP_LE        0x18u
#define H10_OP_LD        0x19u
#define H10_OP_AD        0x1Au
#define H10_OP_SD        0x1Bu
#define H10_OP_M         0x1Cu
#define H10_OP_D         0x1Du
#define H10_OP_STE       0x1Eu
#define H10_OP_STD       0x1Fu

#define H10_W_NE         0x6800u
#define H10_W_LCAR       0x6900u
#define H10_W_SCAR       0x6A00u
#define H10_W_LDSW       0x6B00u
#define H10_W_HLT        0x6F00u
#define H10_W_KNC        0x6841u
#define H10_W_KZC        0x6861u
#define H10_W_KZA        0x6842u
#define H10_W_KNA        0x6862u
#define H10_W_KMA        0x6844u
#define H10_W_KPA        0x6864u
#define H10_W_KTI        0x7061u
#define H10_W_STI        0x7062u
#define H10_W_RTI_C      0x7074u
#define H10_W_KTO        0x7081u
#define H10_W_WTO        0x7084u

#define ZP_BOOT_JMP      0x0000u
#define ZP_BOOT_VEC      0x0001u

#define ZP_SP            0x0010u
#define ZP_FP            0x0011u
#define ZP_RES_HI        0x0012u
#define ZP_RES_LO        0x0013u
#define ZP_OP_HI         0x0014u
#define ZP_OP_LO         0x0015u
#define ZP_EA            0x0016u
#define ZP_WA            0x0017u
#define ZP_T0            0x0018u
#define ZP_T1            0x0019u
#define ZP_T2            0x001Au
#define ZP_T3            0x001Bu
#define ZP_T4            0x001Cu
#define ZP_T5            0x001Du
#define ZP_RET           0x001Eu
#define ZP_CALLT         0x001Fu

#define ZP_C_0           0x0020u
#define ZP_C_1           0x0021u
#define ZP_C_2           0x0022u
#define ZP_C_4           0x0023u
#define ZP_C_M1          0x0024u
#define ZP_C_M2          0x0025u
#define ZP_C_M4          0x0026u
#define ZP_C_00FF        0x0027u
#define ZP_C_FF00        0x0028u
#define ZP_C_8000        0x0029u
#define ZP_C_7FFF        0x002Au
#define ZP_C_SP_INIT     0x002Bu
#define ZP_C_0080        0x002Cu
#define ZP_C_16          0x002Du
#define ZP_C_M16         0x002Eu
#define ZP_C_32          0x002Fu
#define ZP_C_M32         0x0030u
#define ZP_SW_HI         0x0031u
#define ZP_SW_LO         0x0032u
#define ZP_C_10          0x0033u

#define ZP_VEC_IMM16     0x0034u
#define ZP_VEC_JMP       0x0035u
#define ZP_VEC_JZ        0x0036u
#define ZP_VEC_JNZ       0x0037u
#define ZP_VEC_PUSH8     0x0038u
#define ZP_VEC_PUSH16    0x0039u
#define ZP_VEC_POP16     0x003Au
#define ZP_VEC_LD8U      0x003Bu
#define ZP_VEC_LD8S      0x003Cu
#define ZP_VEC_ST8       0x003Du
#define ZP_VEC_LD16      0x003Eu
#define ZP_VEC_ST16      0x003Fu
#define ZP_VEC_LD32      0x0040u
#define ZP_VEC_ST32      0x0041u
#define ZP_VEC_LNOT16    0x0042u
#define ZP_VEC_BOOL16    0x0043u
#define ZP_VEC_SEXT8     0x0044u
#define ZP_VEC_LT16S     0x0045u
#define ZP_VEC_LE16S     0x0046u

#define ZP_VEC_SHL16     0x0047u
#define ZP_VEC_SHR16U    0x0048u
#define ZP_VEC_SHR16S    0x0049u
#define ZP_VEC_MUL16     0x004Au
#define ZP_VEC_UDIV16    0x004Bu
#define ZP_VEC_SDIV16    0x004Cu
#define ZP_VEC_ADD32     0x004Du
#define ZP_VEC_SUB32     0x004Eu
#define ZP_VEC_NEG32     0x004Fu
#define ZP_VEC_SHL32     0x0050u
#define ZP_VEC_SHR32U    0x0051u
#define ZP_VEC_SHR32S    0x0052u
#define ZP_VEC_MUL32     0x0053u
#define ZP_VEC_UDIV32    0x0054u
#define ZP_VEC_SDIV32    0x0055u
#define ZP_VEC_LT32U     0x0056u
#define ZP_VEC_LE32U     0x0057u
#define ZP_VEC_LT32S     0x0058u
#define ZP_VEC_LE32S     0x0059u
#define ZP_VEC_MEMCPY    0x005Au
#define ZP_VEC_FPA       0x005Bu
#define ZP_VEC_LDF8U     0x005Cu
#define ZP_VEC_LDF8S     0x005Du
#define ZP_VEC_STF8      0x005Eu
#define ZP_VEC_LDF16     0x005Fu
#define ZP_VEC_STF16     0x0060u
#define ZP_VEC_LDF32     0x0061u
#define ZP_VEC_STF32     0x0062u
#define ZP_VEC_CALL      0x0063u
#define ZP_VEC_PROL      0x0064u
#define ZP_VEC_EPIL      0x0065u
#define ZP_VEC_PUSH32    0x0066u
#define ZP_VEC_POP32     0x0067u

static inline uint16_t h10_z0(uint16_t op, bool ind, uint16_t zp_addr) {
    return (uint16_t)((op << 11) | (ind ? 0x0400u : 0u) | (zp_addr & 0x01FFu));
}
static inline uint16_t h10_cur(uint16_t op, bool ind, uint16_t cur_addr) {
    return (uint16_t)((op << 11) | (ind ? 0x0400u : 0u) | 0x0200u | (cur_addr & 0x01FFu));
}
static inline uint16_t h10_shift(uint16_t op, unsigned n) {
    return (uint16_t)((op << 11) | (n & 0x0Fu));
}

typedef enum { H10_CPU_EXT = 0, H10_CPU_BASIC = 1 } h10_cpu_mode_t;
typedef enum { FIX_WORD = 0, FIX_BYTE = 1, FIX_AUTO = 2 } h10_fix_kind_t;

typedef struct h10_sym {
    struct h10_sym *next;
    char *name;
    uint16_t word_addr;
    bool is_func;
    int chunk;
    uint32_t chunk_word_off;
} h10_sym_t;

typedef struct h10_fixup {
    struct h10_fixup *next;
    uint16_t at_word;
    char *sym;
    int32_t addend;
    h10_fix_kind_t kind;
    int chunk;
    uint32_t chunk_word_off;
} h10_fixup_t;

typedef struct {
    const char *sec_name;
    bool is_bss;
    uint32_t start_word;
    uint32_t nwords;
} h10_chunk_t;

typedef struct {
    const sgcc_node_t *node;
    char label[48];
} h10_sw_entry_t;

typedef struct {
    const sgcc_unit_t *unit;
    const char **names;
    int n, cap;
    bool has_asm;
} h10_reach_t;

typedef struct {
    const sgcc_unit_t *unit;
    const sgcc_opts_t *opts;
    sgcc_diag_t *diag;
    h10_cpu_mode_t cpu_mode;
    bool object_mode;
    h10_chunk_t *chunks;
    int n_chunks, cap_chunks, cur_chunk;
    uint16_t *mem;
    uint8_t  *is_code;
    uint32_t  pc, zp_pc;
    uint16_t  entry_word, bss_start_word, bss_end_word;
    h10_reach_t  reach;
    h10_sym_t   *syms;
    h10_fixup_t *fixups;
    int label_seq, fn_seq;
    sgcc_obj_t *cur_fn;
    const sgcc_type_t *cur_ret_ty;
    uint16_t cur_va_off;
    char epi_name[64];
    int loop_depth;
    bool frame_switch[32];
    char break_name[32][48];
    char cont_name[32][48];
    h10_sw_entry_t *sw_tab;
    int n_sw, cap_sw;
    bool need_shl16, need_shr16u, need_shr16s, need_mul16, need_udiv16, need_sdiv16;
    bool need_add32, need_sub32, need_neg32, need_shl32, need_shr32u, need_shr32s;
    bool need_mul32, need_udiv32, need_sdiv32, need_lt32u, need_le32u, need_lt32s, need_le32s;
    bool need_memcpy;
    bool need_bi_exit, need_bi_uexit, need_bi_abort;
    bool need_bi_putchar, need_bi_getchar, need_bi_puts, need_bi_putint, need_bi_memset, need_bi_memcpy;
    bool need_bi_strlen, need_bi_strcmp, need_bi_strcpy, need_bi_strncpy, need_bi_memcmp;
} h10_ctx_t;


static void h10_err(sgcc_diag_t *d, int line, const char *fmt, ...) {
    va_list ap; char msg[220];
    va_start(ap, fmt); vsnprintf(msg, sizeof(msg), fmt, ap); va_end(ap);
    sgcc_error(d, NULL, line, "%s", msg);
}
static bool eq_ci(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return false;
        a++; b++;
    }
    return (*a == '\0' && *b == '\0');
}
static bool h10_parse_cpu(const sgcc_opts_t *opts, h10_cpu_mode_t *out, sgcc_diag_t *diag) {
    *out = H10_CPU_EXT;
    if (!opts || !opts->cpu_name || !*opts->cpu_name) return true;
    const char *c = opts->cpu_name;
    if (eq_ci(c, "ext") || eq_ci(c, "extended") || eq_ci(c, "hitac10-ext") || eq_ci(c, "hitac10")) { *out = H10_CPU_EXT; return true; }
    if (eq_ci(c, "basic") || eq_ci(c, "std") || eq_ci(c, "hitac10-basic")) { *out = H10_CPU_BASIC; return true; }
    h10_err(diag, 0, "hitac10: unknown CPU '%s' (use ext or basic)", c);
    return false;
}

static const sgcc_obj_t *h10_find_defined_obj(const sgcc_unit_t *u, const char *name) {
    if (!u || !name) return NULL;
    const sgcc_obj_t *fb = NULL;
    for (const sgcc_obj_t *g = u->globals; g; g = g->next) {
        if (!g->name || strcmp(g->name, name) != 0) continue;
        if (g->is_func) { if (g->is_defined) return g; }
        else if (!g->is_extern) { if (g->has_init || g->init_len > 0) return g; if (!fb) fb = g; }
    }
    return fb;
}
static bool h10_reach_has(const h10_reach_t *r, const char *name) {
    if (!r || !name) return false;
    for (int i = 0; i < r->n; ++i) if (strcmp(r->names[i], name) == 0) return true;
    return false;
}
static void h10_reach_mark(h10_reach_t *r, const char *name) {
    if (!r || !name || !*name || h10_reach_has(r, name)) return;
    const sgcc_obj_t *obj = h10_find_defined_obj(r->unit, name);
    if (!obj) return;
    if (r->n >= r->cap) {
        int nc = r->cap ? r->cap * 2 : 64;
        r->names = (const char **)realloc(r->names, (size_t)nc * sizeof(const char *));
        r->cap = nc;
    }
    r->names[r->n++] = obj->name;
}
static void h10_reach_walk(h10_reach_t *r, const sgcc_node_t *n) {
    if (!n) return;
    if (n->kind == ND_ASM) r->has_asm = true;
    if (n->kind == ND_CALL && n->func_name) h10_reach_mark(r, n->func_name);
    if ((n->kind == ND_VAR || n->kind == ND_STR) && n->var && !n->var->is_local) h10_reach_mark(r, n->var->name);
    h10_reach_walk(r, n->lhs); h10_reach_walk(r, n->rhs); h10_reach_walk(r, n->cond);
    h10_reach_walk(r, n->then_br); h10_reach_walk(r, n->else_br);
    h10_reach_walk(r, n->init); h10_reach_walk(r, n->inc);
    for (const sgcc_node_t *s = n->body; s; s = s->next) h10_reach_walk(r, s);
    for (const sgcc_node_t *a = n->args; a; a = a->next) h10_reach_walk(r, a);
}
static void h10_build_reach(const sgcc_unit_t *u, h10_reach_t *r, bool object_mode) {
    memset(r, 0, sizeof(*r)); r->unit = u;
    if (u->reach_roots && u->n_reach_roots > 0) {
        for (int i = 0; i < u->n_reach_roots; ++i) h10_reach_mark(r, u->reach_roots[i]);
    } else if (object_mode) {
        for (const sgcc_obj_t *g = u->globals; g; g = g->next) {
            if (!g->name || g->is_static) continue;
            if ((g->is_func && g->is_defined) || (!g->is_func && !g->is_extern))
                h10_reach_mark(r, g->name);
        }
    } else {
        h10_reach_mark(r, "main");
    }
    for (int i = 0; i < r->n; ++i) {
        const char *nm = r->names[i];
        for (const sgcc_obj_t *g = u->globals; g; g = g->next) {
            if (!g->name || strcmp(g->name, nm) != 0) continue;
            if (g->is_func && g->is_defined) h10_reach_walk(r, g->body);
            else if (!g->is_func && !g->is_extern) {
                for (const sgcc_greloc_t *gr = g->init_relocs; gr; gr = gr->next) h10_reach_mark(r, gr->sym_name);
            }
        }
    }
    if (r->has_asm) {
        for (const sgcc_obj_t *g = u->globals; g; g = g->next)
            if ((g->is_func && g->is_defined) || (!g->is_func && !g->is_extern)) h10_reach_mark(r, g->name);
    }
}

static void emit_w(h10_ctx_t *c, uint16_t w, bool code) {
    if (c->diag->has_error) return;
    if (c->pc >= H10_MAX_WORDS) { h10_err(c->diag, 0, "hitac10: image exceeds 32K words (64 KB)"); return; }
    c->mem[c->pc] = w; c->is_code[c->pc] = code ? 1u : 0u; c->pc++;
}
static void emit_inst(h10_ctx_t *c, uint16_t w) { emit_w(c, w, true); }
static void emit_data(h10_ctx_t *c, uint16_t w) { emit_w(c, w, false); }
static void emit_zp_inst(h10_ctx_t *c, uint16_t w) {
    if (c->diag->has_error) return;
    if (c->zp_pc >= 0x0200u) { h10_err(c->diag, 0, "hitac10: page 0 runtime overflow"); return; }
    c->mem[c->zp_pc] = w; c->is_code[c->zp_pc] = 1u; c->zp_pc++;
}
static void ensure_same_page(h10_ctx_t *c, uint32_t need_words) {
    if ((c->pc & 0x01FFu) + need_words > 0x0200u)
        while ((c->pc & 0x01FFu) != 0u && !c->diag->has_error) emit_data(c, 0x0000u);
}
static void new_label(h10_ctx_t *c, char *buf, size_t cap) { snprintf(buf, cap, "__L%d", c->label_seq++); }
static void fn_label(h10_ctx_t *c, const char *ul, char *buf, size_t cap) { snprintf(buf, cap, "__UL%d_%s", c->fn_seq, ul); }
static int h10_chunk_begin(h10_ctx_t *c, const char *sec_name, bool is_bss, uint32_t start_word) {
    if (c->n_chunks >= c->cap_chunks) {
        int nc = c->cap_chunks ? c->cap_chunks * 2 : 32;
        c->chunks = (h10_chunk_t *)realloc(c->chunks, (size_t)nc * sizeof(h10_chunk_t));
        c->cap_chunks = nc;
    }
    int id = c->n_chunks++;
    c->chunks[id].sec_name = (sec_name && sec_name[0]) ? sec_name : (is_bss ? ".bss" : ".text");
    c->chunks[id].is_bss = is_bss;
    c->chunks[id].start_word = start_word;
    c->chunks[id].nwords = 0;
    c->cur_chunk = id;
    return id;
}
static void h10_chunk_end(h10_ctx_t *c, int id, uint32_t nwords) {
    if (id >= 0 && id < c->n_chunks) c->chunks[id].nwords = nwords;
    c->cur_chunk = -1;
}
static void sym_define(h10_ctx_t *c, const char *name, uint16_t addr, bool is_func) {
    h10_sym_t *s = (h10_sym_t *)calloc(1, sizeof(h10_sym_t));
    s->name = (char *)malloc(strlen(name) + 1u); strcpy(s->name, name);
    s->word_addr = addr; s->is_func = is_func;
    if (c->object_mode && c->cur_chunk >= 0) {
        s->chunk = c->cur_chunk;
        s->chunk_word_off = (uint32_t)addr - c->chunks[c->cur_chunk].start_word;
    } else {
        s->chunk = -1; s->chunk_word_off = 0;
    }
    s->next = c->syms; c->syms = s;
}
static const h10_sym_t *sym_find(const h10_ctx_t *c, const char *name) {
    for (const h10_sym_t *s = c->syms; s; s = s->next) if (strcmp(s->name, name) == 0) return s;
    return NULL;
}
static void add_fixup(h10_ctx_t *c, uint16_t at_word, const char *sym, int32_t addend, h10_fix_kind_t kind) {
    h10_fixup_t *f = (h10_fixup_t *)calloc(1, sizeof(h10_fixup_t));
    f->at_word = at_word; f->sym = (char *)malloc(strlen(sym) + 1u); strcpy(f->sym, sym);
    f->addend = addend; f->kind = kind;
    if (c->object_mode && c->cur_chunk >= 0) {
        f->chunk = c->cur_chunk;
        f->chunk_word_off = (uint32_t)at_word - c->chunks[c->cur_chunk].start_word;
    } else {
        f->chunk = -1; f->chunk_word_off = 0;
    }
    f->next = c->fixups; c->fixups = f;
}
static void sw_add(h10_ctx_t *c, const sgcc_node_t *node, const char *lbl) {
    if (c->n_sw >= c->cap_sw) {
        int nc = c->cap_sw ? c->cap_sw * 2 : 32;
        c->sw_tab = (h10_sw_entry_t *)realloc(c->sw_tab, (size_t)nc * sizeof(h10_sw_entry_t));
        c->cap_sw = nc;
    }
    c->sw_tab[c->n_sw].node = node;
    snprintf(c->sw_tab[c->n_sw].label, sizeof(c->sw_tab[c->n_sw].label), "%s", lbl);
    c->n_sw++;
}
static const char *sw_find(const h10_ctx_t *c, const sgcc_node_t *node) {
    for (int i = c->n_sw - 1; i >= 0; --i) if (c->sw_tab[i].node == node) return c->sw_tab[i].label;
    return NULL;
}

static void emit_page0_core(h10_ctx_t *c) {
    c->mem[ZP_C_0]=0; c->mem[ZP_C_1]=1; c->mem[ZP_C_2]=2; c->mem[ZP_C_4]=4;
    c->mem[ZP_C_M1]=0xFFFFu; c->mem[ZP_C_M2]=0xFFFEu; c->mem[ZP_C_M4]=0xFFFCu;
    c->mem[ZP_C_00FF]=0x00FFu; c->mem[ZP_C_FF00]=0xFF00u; c->mem[ZP_C_8000]=0x8000u;
    c->mem[ZP_C_7FFF]=0x7FFFu; c->mem[ZP_C_SP_INIT]=0xFFFEu; c->mem[ZP_C_0080]=0x0080u;
    c->mem[ZP_C_16]=16; c->mem[ZP_C_M16]=0xFFF0u; c->mem[ZP_C_32]=32; c->mem[ZP_C_M32]=0xFFE0u;
    c->mem[ZP_C_10]=10;
    c->zp_pc = 0x0068u;

    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_IMM16]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,true,rt)); emit_zp_inst(c, h10_z0(H10_OP_KCT,false,rt));
      emit_zp_inst(c, H10_W_NE); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_JMP]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,true,rt)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_RET));
      emit_zp_inst(c, h10_z0(H10_OP_B,true,ZP_RET)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_JZ]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, H10_W_KZA); uint16_t b=(uint16_t)c->zp_pc; emit_zp_inst(c,0);
      emit_zp_inst(c, h10_z0(H10_OP_L,true,rt)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_RET));
      emit_zp_inst(c, h10_z0(H10_OP_B,true,ZP_RET)); c->mem[b]=h10_z0(H10_OP_B,false,(uint16_t)c->zp_pc);
      emit_zp_inst(c, h10_z0(H10_OP_KCT,false,rt)); emit_zp_inst(c, H10_W_NE); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_JNZ]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, H10_W_KNA); uint16_t b=(uint16_t)c->zp_pc; emit_zp_inst(c,0);
      emit_zp_inst(c, h10_z0(H10_OP_L,true,rt)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_RET));
      emit_zp_inst(c, h10_z0(H10_OP_B,true,ZP_RET)); c->mem[b]=h10_z0(H10_OP_B,false,(uint16_t)c->zp_pc);
      emit_zp_inst(c, h10_z0(H10_OP_KCT,false,rt)); emit_zp_inst(c, H10_W_NE); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_LD8U]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_EA)); emit_zp_inst(c, h10_shift(H10_OP_SRL,1)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_WA));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_EA)); emit_zp_inst(c, h10_z0(H10_OP_N,false,ZP_C_1)); emit_zp_inst(c, H10_W_KZA);
      uint16_t b=(uint16_t)c->zp_pc; emit_zp_inst(c,0);
      emit_zp_inst(c, h10_z0(H10_OP_L,true,ZP_WA)); emit_zp_inst(c, h10_shift(H10_OP_SRL,8)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt));
      c->mem[b]=h10_z0(H10_OP_B,false,(uint16_t)c->zp_pc);
      emit_zp_inst(c, h10_z0(H10_OP_L,true,ZP_WA)); emit_zp_inst(c, h10_z0(H10_OP_N,false,ZP_C_00FF)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_SEXT8]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_N,false,ZP_C_00FF)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_T0));
      emit_zp_inst(c, h10_z0(H10_OP_N,false,ZP_C_0080)); emit_zp_inst(c, H10_W_KNA);
      uint16_t b=(uint16_t)c->zp_pc; emit_zp_inst(c,0);
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_T0)); emit_zp_inst(c, h10_z0(H10_OP_O,false,ZP_C_FF00)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt));
      c->mem[b]=h10_z0(H10_OP_B,false,(uint16_t)c->zp_pc);
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_T0)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_LD8S]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_LD8U)); emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_SEXT8)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_ST8]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_N,false,ZP_C_00FF)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_T0));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_EA)); emit_zp_inst(c, h10_shift(H10_OP_SRL,1)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_WA));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_EA)); emit_zp_inst(c, h10_z0(H10_OP_N,false,ZP_C_1)); emit_zp_inst(c, H10_W_KZA);
      uint16_t b=(uint16_t)c->zp_pc; emit_zp_inst(c,0);
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_T0)); emit_zp_inst(c, h10_shift(H10_OP_SLL,8)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_T1));
      emit_zp_inst(c, h10_z0(H10_OP_L,true,ZP_WA)); emit_zp_inst(c, h10_z0(H10_OP_N,false,ZP_C_00FF)); emit_zp_inst(c, h10_z0(H10_OP_O,false,ZP_T1));
      emit_zp_inst(c, h10_z0(H10_OP_ST,true,ZP_WA)); emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_T0)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt));
      c->mem[b]=h10_z0(H10_OP_B,false,(uint16_t)c->zp_pc);
      emit_zp_inst(c, h10_z0(H10_OP_L,true,ZP_WA)); emit_zp_inst(c, h10_z0(H10_OP_N,false,ZP_C_FF00)); emit_zp_inst(c, h10_z0(H10_OP_O,false,ZP_T0));
      emit_zp_inst(c, h10_z0(H10_OP_ST,true,ZP_WA)); emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_T0)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_LD16]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_EA)); emit_zp_inst(c, h10_shift(H10_OP_SRL,1)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_WA));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_EA)); emit_zp_inst(c, h10_z0(H10_OP_N,false,ZP_C_1)); emit_zp_inst(c, H10_W_KZA);
      uint16_t b=(uint16_t)c->zp_pc; emit_zp_inst(c,0);
      emit_zp_inst(c, h10_z0(H10_OP_L,true,ZP_WA)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt));
      c->mem[b]=h10_z0(H10_OP_B,false,(uint16_t)c->zp_pc);
      emit_zp_inst(c, h10_z0(H10_OP_L,true,ZP_WA)); emit_zp_inst(c, h10_shift(H10_OP_SLL,8)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_T0));
      emit_zp_inst(c, h10_z0(H10_OP_KCT,false,ZP_WA)); emit_zp_inst(c, H10_W_NE);
      emit_zp_inst(c, h10_z0(H10_OP_L,true,ZP_WA)); emit_zp_inst(c, h10_shift(H10_OP_SRL,8)); emit_zp_inst(c, h10_z0(H10_OP_O,false,ZP_T0));
      emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_ST16]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_T2));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_EA)); emit_zp_inst(c, h10_shift(H10_OP_SRL,1)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_WA));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_EA)); emit_zp_inst(c, h10_z0(H10_OP_N,false,ZP_C_1)); emit_zp_inst(c, H10_W_KZA);
      uint16_t b=(uint16_t)c->zp_pc; emit_zp_inst(c,0);
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_T2)); emit_zp_inst(c, h10_z0(H10_OP_ST,true,ZP_WA)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt));
      c->mem[b]=h10_z0(H10_OP_B,false,(uint16_t)c->zp_pc);
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_T2)); emit_zp_inst(c, h10_shift(H10_OP_SRL,8)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_T0));
      emit_zp_inst(c, h10_z0(H10_OP_L,true,ZP_WA)); emit_zp_inst(c, h10_z0(H10_OP_N,false,ZP_C_FF00)); emit_zp_inst(c, h10_z0(H10_OP_O,false,ZP_T0));
      emit_zp_inst(c, h10_z0(H10_OP_ST,true,ZP_WA)); emit_zp_inst(c, h10_z0(H10_OP_KCT,false,ZP_WA)); emit_zp_inst(c, H10_W_NE);
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_T2)); emit_zp_inst(c, h10_shift(H10_OP_SLL,8)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_T0));
      emit_zp_inst(c, h10_z0(H10_OP_L,true,ZP_WA)); emit_zp_inst(c, h10_z0(H10_OP_N,false,ZP_C_00FF)); emit_zp_inst(c, h10_z0(H10_OP_O,false,ZP_T0));
      emit_zp_inst(c, h10_z0(H10_OP_ST,true,ZP_WA)); emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_T2)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_PUSH8]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_T2)); emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_SP)); emit_zp_inst(c, h10_z0(H10_OP_S,false,ZP_C_1));
      emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_SP)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_EA));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_T2)); emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_ST8)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_PUSH16]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_T1)); emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_SP)); emit_zp_inst(c, h10_z0(H10_OP_S,false,ZP_C_2));
      emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_SP)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_EA));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_T1)); emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_ST16)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_POP16]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_SP)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_EA));
      emit_zp_inst(c, h10_z0(H10_OP_A,false,ZP_C_2)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_SP));
      emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_LD16)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_LD32]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_EA)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_T3));
      emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_LD16)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_RES_HI));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_T3)); emit_zp_inst(c, h10_z0(H10_OP_A,false,ZP_C_2)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_EA));
      emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_LD16)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_RES_LO));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_T3)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_EA)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_ST32]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_EA)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_T3));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_RES_HI)); emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_ST16));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_T3)); emit_zp_inst(c, h10_z0(H10_OP_A,false,ZP_C_2)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_EA));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_RES_LO)); emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_ST16));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_T3)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_EA)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_LNOT16]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, H10_W_KZA); uint16_t b=(uint16_t)c->zp_pc; emit_zp_inst(c,0);
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_C_1)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt));
      c->mem[b]=h10_z0(H10_OP_B,false,(uint16_t)c->zp_pc);
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_C_0)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_BOOL16]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, H10_W_KNA); uint16_t b=(uint16_t)c->zp_pc; emit_zp_inst(c,0);
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_C_1)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt));
      c->mem[b]=h10_z0(H10_OP_B,false,(uint16_t)c->zp_pc);
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_C_0)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_LT16S]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_RES_LO)); emit_zp_inst(c, h10_z0(H10_OP_X,false,ZP_C_8000)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_T0));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_OP_LO)); emit_zp_inst(c, h10_z0(H10_OP_X,false,ZP_C_8000)); emit_zp_inst(c, h10_z0(H10_OP_S,false,ZP_T0));
      emit_zp_inst(c, H10_W_LCAR); emit_zp_inst(c, h10_z0(H10_OP_X,false,ZP_C_1)); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_LE16S]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_OP_LO)); emit_zp_inst(c, h10_z0(H10_OP_X,false,ZP_C_8000)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_T0));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_RES_LO)); emit_zp_inst(c, h10_z0(H10_OP_X,false,ZP_C_8000)); emit_zp_inst(c, h10_z0(H10_OP_S,false,ZP_T0));
      emit_zp_inst(c, H10_W_LCAR); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    /* Step 4c: Compact Page-0 code-density helpers (FPA/LDF/STF/CALL/PROL/EPIL/PUSH32/POP32) */
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_FPA]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,true,rt)); emit_zp_inst(c, h10_z0(H10_OP_A,false,ZP_FP));
      emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_RES_LO));
      emit_zp_inst(c, h10_z0(H10_OP_KCT,false,rt)); emit_zp_inst(c, H10_W_NE); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_LDF8U]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,true,rt)); emit_zp_inst(c, h10_z0(H10_OP_A,false,ZP_FP)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_EA));
      emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_LD8U)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_RES_LO));
      emit_zp_inst(c, h10_z0(H10_OP_KCT,false,rt)); emit_zp_inst(c, H10_W_NE); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_LDF8S]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,true,rt)); emit_zp_inst(c, h10_z0(H10_OP_A,false,ZP_FP)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_EA));
      emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_LD8S)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_RES_LO));
      emit_zp_inst(c, h10_z0(H10_OP_KCT,false,rt)); emit_zp_inst(c, H10_W_NE); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_STF8]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,true,rt)); emit_zp_inst(c, h10_z0(H10_OP_A,false,ZP_FP)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_EA));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_RES_LO)); emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_ST8));
      emit_zp_inst(c, h10_z0(H10_OP_KCT,false,rt)); emit_zp_inst(c, H10_W_NE); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_LDF16]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,true,rt)); emit_zp_inst(c, h10_z0(H10_OP_A,false,ZP_FP)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_EA));
      emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_LD16)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_RES_LO));
      emit_zp_inst(c, h10_z0(H10_OP_KCT,false,rt)); emit_zp_inst(c, H10_W_NE); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_STF16]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,true,rt)); emit_zp_inst(c, h10_z0(H10_OP_A,false,ZP_FP)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_EA));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_RES_LO)); emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_ST16));
      emit_zp_inst(c, h10_z0(H10_OP_KCT,false,rt)); emit_zp_inst(c, H10_W_NE); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_LDF32]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,true,rt)); emit_zp_inst(c, h10_z0(H10_OP_A,false,ZP_FP)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_EA));
      emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_LD32));
      emit_zp_inst(c, h10_z0(H10_OP_KCT,false,rt)); emit_zp_inst(c, H10_W_NE); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_STF32]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,true,rt)); emit_zp_inst(c, h10_z0(H10_OP_A,false,ZP_FP)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_EA));
      emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_ST32));
      emit_zp_inst(c, h10_z0(H10_OP_KCT,false,rt)); emit_zp_inst(c, H10_W_NE); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_CALL]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,true,rt)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_CALLT));
      emit_zp_inst(c, h10_z0(H10_OP_KCT,false,rt)); emit_zp_inst(c, H10_W_NE);
      emit_zp_inst(c, h10_z0(H10_OP_L,false,rt)); emit_zp_inst(c, h10_z0(H10_OP_ST,true,ZP_CALLT));
      emit_zp_inst(c, h10_z0(H10_OP_KCT,false,ZP_CALLT)); emit_zp_inst(c, H10_W_NE);
      emit_zp_inst(c, h10_z0(H10_OP_B,true,ZP_CALLT)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_PROL]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,false,rt)); emit_zp_inst(c, h10_z0(H10_OP_S,false,ZP_C_2));
      emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_WA)); emit_zp_inst(c, h10_z0(H10_OP_L,true,ZP_WA));
      emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_PUSH16));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_FP)); emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_PUSH16));
      emit_zp_inst(c, h10_z0(H10_OP_L,true,rt)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_T0));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_SP)); emit_zp_inst(c, h10_z0(H10_OP_S,false,ZP_T0));
      emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_SP)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_FP));
      emit_zp_inst(c, h10_z0(H10_OP_KCT,false,rt)); emit_zp_inst(c, H10_W_NE); emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_EPIL]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,true,rt)); emit_zp_inst(c, h10_z0(H10_OP_A,false,ZP_FP));
      emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_EA)); emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_LD16));
      emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_T5));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_EA)); emit_zp_inst(c, h10_z0(H10_OP_A,false,ZP_C_2));
      emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_EA)); emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_LD16));
      emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_RET));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_EA)); emit_zp_inst(c, h10_z0(H10_OP_A,false,ZP_C_2));
      emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_SP));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_T5)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_FP));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_RES_LO)); emit_zp_inst(c, h10_z0(H10_OP_B,true,ZP_RET)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_PUSH32]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_RES_LO)); emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_PUSH16));
      emit_zp_inst(c, h10_z0(H10_OP_L,false,ZP_RES_HI)); emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_PUSH16));
      emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
    { uint16_t rt = (uint16_t)c->zp_pc; c->mem[ZP_VEC_POP32]=rt; c->mem[c->zp_pc++]=0;
      emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_POP16)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_OP_HI));
      emit_zp_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_POP16)); emit_zp_inst(c, h10_z0(H10_OP_ST,false,ZP_OP_LO));
      emit_zp_inst(c, h10_z0(H10_OP_B,true,rt)); }
}

/* Step 4a-4-4-1b: 16-bit dynamic shift helpers (__rt_shl16 / __rt_shr16u / __rt_shr16s)
 * Input:  ZP_OP_LO = value, ZP_RES_LO = shift count (unsigned 16-bit)
 * Output: ZP_RES_LO = shifted result (and AC)
 * Clobbers: ZP_T0, ZP_T1
 */
static void emit_rt_shift16(h10_ctx_t *c, uint16_t vec_zp, const char *name,
                            uint16_t shift_op, bool sign_fill_over16) {
    ensure_same_page(c, 32);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, name, rt, true);
    c->mem[vec_zp] = rt;
    emit_data(c, 0x0000u);

    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_LO));
    emit_inst(c, H10_W_KNA); /* skip next if count != 0 */
    uint16_t b_done0 = (uint16_t)c->pc; emit_inst(c, 0);

    /* Unsigned count >= 16 check: count - 16 has carry=1 iff count >= 16 */
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_C_16));
    emit_inst(c, H10_W_KZC); /* skip next if carry == 0 (count < 16) */
    uint16_t b_over = (uint16_t)c->pc; emit_inst(c, 0);

    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_RES_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T1));
    uint16_t lbl_loop = (uint16_t)c->pc;
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T0));
    emit_inst(c, h10_shift(shift_op, 1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T1));
    emit_inst(c, h10_cur(H10_OP_B, false, lbl_loop));

    c->mem[b_done0] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));

    c->mem[b_over] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    if (sign_fill_over16) {
        emit_inst(c, h10_z0(H10_OP_L, false, ZP_T0));
        emit_inst(c, h10_shift(H10_OP_SRA, 0)); /* SRA 16 -> sign fill */
    } else {
        emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_0));
    }
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));
}

/* Step 4a-4-4-1c: 16-bit multiplication helper (__rt_mul16, ext & basic)
 * Input:  ZP_OP_LO = lhs, ZP_RES_LO = rhs
 * Output: ZP_RES_LO = (lhs * rhs) & 0xFFFF (and AC in basic; EX->ZP_RES_LO in ext)
 * Clobbers: ZP_T0..ZP_T2 (basic), EX/AC (ext)
 */
static void emit_rt_mul16(h10_ctx_t *c) {
    ensure_same_page(c, 32);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, "__rt_mul16", rt, true);
    c->mem[ZP_VEC_MUL16] = rt;
    emit_data(c, 0x0000u);

    if (c->cpu_mode == H10_CPU_EXT) {
        emit_inst(c, h10_z0(H10_OP_LE,  false, ZP_OP_LO));
        emit_inst(c, h10_z0(H10_OP_M,   false, ZP_RES_LO));
        emit_inst(c, h10_z0(H10_OP_STE, false, ZP_RES_LO));
        emit_inst(c, h10_cur(H10_OP_B,  true,  rt));
        return;
    }

    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T1));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T2));

    uint16_t lbl_loop = (uint16_t)c->pc;
    emit_inst(c, h10_z0(H10_OP_L, false, ZP_T2));
    emit_inst(c, H10_W_KNA);
    uint16_t b_done = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_N, false, ZP_C_1));
    emit_inst(c, H10_W_KNA);
    uint16_t b_skip = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_A,  false, ZP_T1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));

    c->mem[b_skip] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T1));
    emit_inst(c, h10_shift(H10_OP_SLL, 1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T1));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T2));
    emit_inst(c, h10_shift(H10_OP_SRL, 1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T2));
    emit_inst(c, h10_cur(H10_OP_B, false, lbl_loop));

    c->mem[b_done] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));
}

static void emit_rt_udiv16(h10_ctx_t *c) {
    ensure_same_page(c, 56);
    uint16_t rt = (uint16_t)c->pc; sym_define(c, "__rt_udiv16", rt, true); c->mem[ZP_VEC_UDIV16] = rt; emit_data(c, 0);
    emit_inst(c, h10_z0(H10_OP_L,false,ZP_C_0)); emit_inst(c, h10_z0(H10_OP_ST,false,ZP_T1));
    emit_inst(c, h10_z0(H10_OP_L,false,ZP_RES_LO)); emit_inst(c, H10_W_KNA); uint16_t b_div0=(uint16_t)c->pc; emit_inst(c,0);
    emit_inst(c, h10_z0(H10_OP_L,false,ZP_OP_LO)); emit_inst(c, h10_z0(H10_OP_ST,false,ZP_T0));
    emit_inst(c, h10_z0(H10_OP_L,false,ZP_C_M16)); emit_inst(c, h10_z0(H10_OP_ST,false,ZP_T2));
    uint16_t lbl_loop=(uint16_t)c->pc;
    emit_inst(c, h10_z0(H10_OP_L,false,ZP_T1)); emit_inst(c, h10_z0(H10_OP_N,false,ZP_C_8000)); emit_inst(c, h10_z0(H10_OP_ST,false,ZP_T3));
    emit_inst(c, h10_z0(H10_OP_L,false,ZP_T1)); emit_inst(c, h10_shift(H10_OP_SLL,1)); emit_inst(c, h10_z0(H10_OP_ST,false,ZP_T1));
    emit_inst(c, h10_z0(H10_OP_L,false,ZP_T0)); emit_inst(c, H10_W_KMA); uint16_t b_nb=(uint16_t)c->pc; emit_inst(c,0);
    emit_inst(c, h10_z0(H10_OP_L,false,ZP_T1)); emit_inst(c, h10_z0(H10_OP_O,false,ZP_C_1)); emit_inst(c, h10_z0(H10_OP_ST,false,ZP_T1));
    c->mem[b_nb]=h10_cur(H10_OP_B,false,(uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,false,ZP_T0)); emit_inst(c, h10_shift(H10_OP_SLL,1)); emit_inst(c, h10_z0(H10_OP_ST,false,ZP_T0));
    emit_inst(c, h10_z0(H10_OP_L,false,ZP_T3)); emit_inst(c, H10_W_KZA); uint16_t b_ds=(uint16_t)c->pc; emit_inst(c,0);
    emit_inst(c, h10_z0(H10_OP_L,false,ZP_T1)); emit_inst(c, h10_z0(H10_OP_S,false,ZP_RES_LO)); emit_inst(c, H10_W_KNC);
    uint16_t b_ns=(uint16_t)c->pc; emit_inst(c,0); uint16_t b_cm=(uint16_t)c->pc; emit_inst(c,0);
    c->mem[b_ds]=h10_cur(H10_OP_B,false,(uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,false,ZP_T1)); emit_inst(c, h10_z0(H10_OP_S,false,ZP_RES_LO));
    c->mem[b_cm]=h10_cur(H10_OP_B,false,(uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_ST,false,ZP_T1)); emit_inst(c, h10_z0(H10_OP_L,false,ZP_T0));
    emit_inst(c, h10_z0(H10_OP_O,false,ZP_C_1)); emit_inst(c, h10_z0(H10_OP_ST,false,ZP_T0));
    c->mem[b_ns]=h10_cur(H10_OP_B,false,(uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_KCT,false,ZP_T2)); emit_inst(c, h10_cur(H10_OP_B,false,lbl_loop)); emit_inst(c, h10_cur(H10_OP_B,true,rt));
    c->mem[b_div0]=h10_cur(H10_OP_B,false,(uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,false,ZP_C_M1)); emit_inst(c, h10_z0(H10_OP_ST,false,ZP_T0)); emit_inst(c, h10_cur(H10_OP_B,true,rt));
}

/* Step 4a-4-4-1d: 16-bit signed division/modulo helper (__rt_sdiv16, ext & basic)
 * Input:  ZP_OP_LO = signed dividend (a), ZP_RES_LO = signed divisor (b)
 * Output: ZP_T0 = quotient (a / b, C99 trunc toward 0), ZP_T1 = remainder (a % b, sign of a)
 * Clobbers: ZP_T0..ZP_T5, ZP_OP_LO, ZP_RES_LO (basic); EX, AC, ZP_T0..ZP_T1 (ext)
 */
static void emit_rt_sdiv16(h10_ctx_t *c) {
    ensure_same_page(c, 52);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, "__rt_sdiv16", rt, true);
    c->mem[ZP_VEC_SDIV16] = rt;
    emit_data(c, 0x0000u);

    if (c->cpu_mode == H10_CPU_EXT) {
        emit_inst(c, h10_z0(H10_OP_LE,  false, ZP_OP_LO));
        emit_inst(c, h10_z0(H10_OP_L,   false, ZP_OP_LO));
        emit_inst(c, h10_shift(H10_OP_SRA, 0)); /* sign-extend EX into AC */
        emit_inst(c, h10_z0(H10_OP_D,   false, ZP_RES_LO));
        emit_inst(c, h10_z0(H10_OP_STE, false, ZP_T0));
        emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T1));
        emit_inst(c, h10_cur(H10_OP_B,  true,  rt));
        return;
    }

    /* Save remainder sign (a < 0) in ZP_T4 and quotient sign ((a ^ b) < 0) in ZP_T5 */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
    emit_inst(c, h10_z0(H10_OP_N,  false, ZP_C_8000));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T4));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
    emit_inst(c, h10_z0(H10_OP_X,  false, ZP_RES_LO));
    emit_inst(c, h10_z0(H10_OP_N,  false, ZP_C_8000));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T5));

    /* abs(a) as unsigned 16-bit (0x8000 stays 0x8000 = 32768u) */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
    emit_inst(c, H10_W_KPA); /* skip next if >= 0 */
    uint16_t b_neg_a = (uint16_t)c->pc; emit_inst(c, 0);
    uint16_t b_skip_a = (uint16_t)c->pc; emit_inst(c, 0);
    c->mem[b_neg_a] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_OP_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_OP_LO));
    c->mem[b_skip_a] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);

    /* abs(b) as unsigned 16-bit (0x8000 stays 0x8000 = 32768u) */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_LO));
    emit_inst(c, H10_W_KPA); /* skip next if >= 0 */
    uint16_t b_neg_b = (uint16_t)c->pc; emit_inst(c, 0);
    uint16_t b_skip_b = (uint16_t)c->pc; emit_inst(c, 0);
    c->mem[b_neg_b] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_RES_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    c->mem[b_skip_b] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);

    /* Unsigned division (preserves ZP_T4 and ZP_T5) */
    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_UDIV16));

    /* Apply quotient sign */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T5));
    emit_inst(c, H10_W_KNA);
    uint16_t b_pos_q = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
    c->mem[b_pos_q] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);

    /* Apply remainder sign */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T4));
    emit_inst(c, H10_W_KNA);
    uint16_t b_pos_r = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_T1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T1));
    c->mem[b_pos_r] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);

    emit_inst(c, h10_cur(H10_OP_B, true, rt));
}

/* Step 4a-4-4-2a: 32-bit add/sub/neg helpers (__rt_add32 / __rt_sub32 / __rt_neg32)
 * Contract: ZP_OP_HI:ZP_OP_LO (lhs), ZP_RES_HI:ZP_RES_LO (rhs) -> ZP_RES_HI:ZP_RES_LO
 * Preserves: ZP_OP_HI:ZP_OP_LO, ZP_T1..ZP_T5, ZP_SP, ZP_FP (clobbers at most ZP_T0 in basic)
 */
static void emit_rt_add32(h10_ctx_t *c) {
    ensure_same_page(c, 16);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, "__rt_add32", rt, true);
    c->mem[ZP_VEC_ADD32] = rt;
    emit_data(c, 0x0000u);

    if (c->cpu_mode == H10_CPU_EXT) {
        emit_inst(c, h10_z0(H10_OP_LD,  false, ZP_OP_HI));
        emit_inst(c, h10_z0(H10_OP_AD,  false, ZP_RES_HI));
        emit_inst(c, h10_z0(H10_OP_STD, false, ZP_RES_HI));
        emit_inst(c, h10_cur(H10_OP_B,  true,  rt));
        return;
    }

    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
    emit_inst(c, h10_z0(H10_OP_A,  false, ZP_RES_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    emit_inst(c, H10_W_LCAR);
    emit_inst(c, h10_z0(H10_OP_A,  false, ZP_OP_HI));
    emit_inst(c, h10_z0(H10_OP_A,  false, ZP_RES_HI));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));
}
static void emit_rt_sub32(h10_ctx_t *c) {
    ensure_same_page(c, 16);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, "__rt_sub32", rt, true);
    c->mem[ZP_VEC_SUB32] = rt;
    emit_data(c, 0x0000u);

    if (c->cpu_mode == H10_CPU_EXT) {
        emit_inst(c, h10_z0(H10_OP_LD,  false, ZP_OP_HI));
        emit_inst(c, h10_z0(H10_OP_SD,  false, ZP_RES_HI));
        emit_inst(c, h10_z0(H10_OP_STD, false, ZP_RES_HI));
        emit_inst(c, h10_cur(H10_OP_B,  true,  rt));
        return;
    }

    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_RES_LO)); /* C=1 if no borrow, 0 if borrow */
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    emit_inst(c, H10_W_LCAR);
    emit_inst(c, h10_z0(H10_OP_X,  false, ZP_C_1));    /* AC = borrow */
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_HI));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_RES_HI));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));
}
static void emit_rt_neg32(h10_ctx_t *c) {
    ensure_same_page(c, 16);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, "__rt_neg32", rt, true);
    c->mem[ZP_VEC_NEG32] = rt;
    emit_data(c, 0x0000u);

    if (c->cpu_mode == H10_CPU_EXT) {
        emit_inst(c, h10_z0(H10_OP_L,   false, ZP_C_0));
        emit_inst(c, h10_z0(H10_OP_LE,  false, ZP_C_0));
        emit_inst(c, h10_z0(H10_OP_SD,  false, ZP_RES_HI));
        emit_inst(c, h10_z0(H10_OP_STD, false, ZP_RES_HI));
        emit_inst(c, h10_cur(H10_OP_B,  true,  rt));
        return;
    }

    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_RES_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    emit_inst(c, H10_W_LCAR);
    emit_inst(c, h10_z0(H10_OP_X,  false, ZP_C_1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_RES_HI));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));
}

/* Step 4a-4-4-2b: 32-bit dynamic shift helpers (__rt_shl32 / __rt_shr32u / __rt_shr32s)
 * Input:  ZP_OP_HI:ZP_OP_LO = 32-bit value, ZP_RES_LO = shift count (unsigned 16-bit)
 * Output: ZP_RES_HI:ZP_RES_LO = shifted 32-bit result
 * Preserves: ZP_OP_HI:ZP_OP_LO, ZP_T3..ZP_T5, ZP_SP, ZP_FP (clobbers ZP_T0..ZP_T2)
 * kind: 0 = SHL32, 1 = SHR32U, 2 = SHR32S
 */
static void emit_rt_shift32(h10_ctx_t *c, uint16_t vec_zp, const char *name, int kind) {
    ensure_same_page(c, 48);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, name, rt, true);
    c->mem[vec_zp] = rt;
    emit_data(c, 0x0000u);

    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T2)); /* count */
    if (c->cpu_mode == H10_CPU_EXT) {
        emit_inst(c, h10_z0(H10_OP_LD,  false, ZP_OP_HI));
        emit_inst(c, h10_z0(H10_OP_STD, false, ZP_T0));
    } else {
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_HI));
        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T1));
    }

    /* count == 0 fast exit */
    emit_inst(c, h10_z0(H10_OP_L, false, ZP_T2));
    emit_inst(c, H10_W_KNA);
    uint16_t b_done0 = (uint16_t)c->pc; emit_inst(c, 0);

    /* unsigned count >= 32 check: count - 32 has carry=1 iff count >= 32 */
    emit_inst(c, h10_z0(H10_OP_S, false, ZP_C_32));
    emit_inst(c, H10_W_KZC);
    uint16_t b_over = (uint16_t)c->pc; emit_inst(c, 0);

    /* ZP_T2 = -count for KCT loop */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T2));

    if (c->cpu_mode == H10_CPU_EXT) {
        uint16_t sop = (kind == 0) ? H10_OP_SLDL : (kind == 1) ? H10_OP_SRDL : H10_OP_SRDA;
        emit_inst(c, h10_z0(H10_OP_LD, false, ZP_T0));
        uint16_t lbl_loop = (uint16_t)c->pc;
        emit_inst(c, h10_shift(sop, 1));
        emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T2));
        emit_inst(c, h10_cur(H10_OP_B,  false, lbl_loop));
        emit_inst(c, h10_z0(H10_OP_STD, false, ZP_RES_HI));
        emit_inst(c, h10_cur(H10_OP_B,  true,  rt));
    } else {
        uint16_t lbl_loop = (uint16_t)c->pc;
        if (kind == 0) { /* SHL32 */
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T0));
            emit_inst(c, h10_shift(H10_OP_SLL, 1));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T1));
            emit_inst(c, H10_W_KMA); /* skip next if T1 bit15 == 1 */
            uint16_t b_nc = (uint16_t)c->pc; emit_inst(c, 0);
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T0));
            emit_inst(c, h10_z0(H10_OP_O,  false, ZP_C_1));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
            c->mem[b_nc] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T1));
            emit_inst(c, h10_shift(H10_OP_SLL, 1));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T1));
        } else { /* SHR32U / SHR32S */
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T1));
            emit_inst(c, h10_shift(H10_OP_SRL, 1));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T1));
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T0));
            emit_inst(c, h10_z0(H10_OP_N,  false, ZP_C_1));
            emit_inst(c, H10_W_KNA); /* skip next if T0 bit0 == 1 */
            uint16_t b_nc = (uint16_t)c->pc; emit_inst(c, 0);
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T1));
            emit_inst(c, h10_z0(H10_OP_O,  false, ZP_C_8000));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T1));
            c->mem[b_nc] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T0));
            emit_inst(c, h10_shift((kind == 1) ? H10_OP_SRL : H10_OP_SRA, 1));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
        }
        emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T2));
        emit_inst(c, h10_cur(H10_OP_B,  false, lbl_loop));
    }

    c->mem[b_done0] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    if (c->cpu_mode == H10_CPU_EXT) {
        emit_inst(c, h10_z0(H10_OP_LD,  false, ZP_T0));
        emit_inst(c, h10_z0(H10_OP_STD, false, ZP_RES_HI));
    } else {
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T0));
        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T1));
        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    }
    emit_inst(c, h10_cur(H10_OP_B, true, rt));

    c->mem[b_over] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    if (kind == 2) {
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T0));
        emit_inst(c, h10_shift(H10_OP_SRA, 0)); /* SRA 16 -> sign fill */
    } else {
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    }
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));
}

/* Step 4a-4-4-2c: 32-bit multiplication helper (__rt_mul32, ext & basic)
 * Input:  ZP_OP_HI:ZP_OP_LO = lhs (a), ZP_RES_HI:ZP_RES_LO = rhs (b)
 * Output: ZP_RES_HI:ZP_RES_LO = (a * b) & 0xFFFFFFFF
 * Preserves: ZP_OP_HI:ZP_OP_LO, ZP_EA, ZP_WA, ZP_SP, ZP_FP
 * Clobbers: ZP_T0..ZP_T2 (ext), ZP_T0..ZP_T5 (basic)
 */
static void emit_rt_mul32(h10_ctx_t *c) {
    ensure_same_page(c, 60);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, "__rt_mul32", rt, true);
    c->mem[ZP_VEC_MUL32] = rt;
    emit_data(c, 0x0000u);

    if (c->cpu_mode == H10_CPU_EXT) {
        /* Signed 16x16->32 of low halves, then adjust to unsigned 16x16->32 mod 2^32:
         * x_u*y_u == x_s*y_s + 2^16*y_u*(x_u>=2^15) + 2^16*x_u*(y_u>=2^15) (mod 2^32) */
        emit_inst(c, h10_z0(H10_OP_LE,  false, ZP_OP_LO));
        emit_inst(c, h10_z0(H10_OP_M,   false, ZP_RES_LO));
        emit_inst(c, h10_z0(H10_OP_STD, false, ZP_T0)); /* T0:T1 = a_lo *s b_lo */

        emit_inst(c, h10_z0(H10_OP_L,   false, ZP_OP_LO));
        emit_inst(c, H10_W_KMA); /* skip next if a_lo bit15 == 1 */
        uint16_t b_na = (uint16_t)c->pc; emit_inst(c, 0);
        emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T0));
        emit_inst(c, h10_z0(H10_OP_A,   false, ZP_RES_LO));
        emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T0));
        c->mem[b_na] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);

        emit_inst(c, h10_z0(H10_OP_L,   false, ZP_RES_LO));
        emit_inst(c, H10_W_KMA); /* skip next if b_lo bit15 == 1 */
        uint16_t b_nb = (uint16_t)c->pc; emit_inst(c, 0);
        emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T0));
        emit_inst(c, h10_z0(H10_OP_A,   false, ZP_OP_LO));
        emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T0));
        c->mem[b_nb] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);

        /* Cross term 1: T0 += low16(a_hi * b_lo) */
        emit_inst(c, h10_z0(H10_OP_LE,  false, ZP_OP_HI));
        emit_inst(c, h10_z0(H10_OP_M,   false, ZP_RES_LO));
        emit_inst(c, h10_z0(H10_OP_STE, false, ZP_T2));
        emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T0));
        emit_inst(c, h10_z0(H10_OP_A,   false, ZP_T2));
        emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T0));

        /* Cross term 2: T0 += low16(a_lo * b_hi) */
        emit_inst(c, h10_z0(H10_OP_LE,  false, ZP_OP_LO));
        emit_inst(c, h10_z0(H10_OP_M,   false, ZP_RES_HI));
        emit_inst(c, h10_z0(H10_OP_STE, false, ZP_T2));
        emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T0));
        emit_inst(c, h10_z0(H10_OP_A,   false, ZP_T2));
        emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T0));

        emit_inst(c, h10_z0(H10_OP_LD,  false, ZP_T0));
        emit_inst(c, h10_z0(H10_OP_STD, false, ZP_RES_HI));
        emit_inst(c, h10_cur(H10_OP_B,  true,  rt));
        return;
    }

    /* Basic mode: 32-bit shift-and-add loop using T0:T1(acc), T2:T3(a), T4:T5(b) */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T1));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_HI));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T3));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_HI));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T4));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T5));

    uint16_t lbl_loop = (uint16_t)c->pc;
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T4));
    emit_inst(c, h10_z0(H10_OP_O,  false, ZP_T5));
    emit_inst(c, H10_W_KNA);
    uint16_t b_done = (uint16_t)c->pc; emit_inst(c, 0);

    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T5));
    emit_inst(c, h10_z0(H10_OP_N,  false, ZP_C_1));
    emit_inst(c, H10_W_KNA);
    uint16_t b_skip = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T1));
    emit_inst(c, h10_z0(H10_OP_A,  false, ZP_T3));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T1));
    emit_inst(c, H10_W_LCAR);
    emit_inst(c, h10_z0(H10_OP_A,  false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_A,  false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));

    c->mem[b_skip] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    /* T2:T3 <<= 1 */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T2));
    emit_inst(c, h10_shift(H10_OP_SLL, 1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T3));
    emit_inst(c, H10_W_KMA);
    uint16_t b_ncl = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_O,  false, ZP_C_1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T2));
    c->mem[b_ncl] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T3));
    emit_inst(c, h10_shift(H10_OP_SLL, 1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T3));

    /* T4:T5 >>= 1 (logical) */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T5));
    emit_inst(c, h10_shift(H10_OP_SRL, 1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T5));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T4));
    emit_inst(c, h10_z0(H10_OP_N,  false, ZP_C_1));
    emit_inst(c, H10_W_KNA);
    uint16_t b_ncr = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T5));
    emit_inst(c, h10_z0(H10_OP_O,  false, ZP_C_8000));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T5));
    c->mem[b_ncr] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T4));
    emit_inst(c, h10_shift(H10_OP_SRL, 1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T4));
    emit_inst(c, h10_cur(H10_OP_B, false, lbl_loop));

    c->mem[b_done] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));
}

/* Step 4a-4-4-2d: 32-bit unsigned & signed division/modulo (__rt_udiv32 / __rt_sdiv32)
 * Input:  ZP_OP_HI:ZP_OP_LO = dividend (a), ZP_RES_HI:ZP_RES_LO = divisor (b)
 * Output: ZP_T0:ZP_T1 = quotient (a / b; 0xFFFFFFFF if b == 0),
 *         ZP_T2:ZP_T3 = remainder (a % b; 0 if b == 0)
 * Preserves: ZP_EA, ZP_WA, ZP_SP, ZP_FP (udiv32 also preserves ZP_OP and ZP_RES)
 */
static void emit_neg32_pair(h10_ctx_t *c, uint16_t hi_zp, uint16_t lo_zp, uint16_t scratch_zp) {
    if (c->cpu_mode == H10_CPU_EXT) {
        emit_inst(c, h10_z0(H10_OP_L,   false, ZP_C_0));
        emit_inst(c, h10_z0(H10_OP_LE,  false, ZP_C_0));
        emit_inst(c, h10_z0(H10_OP_SD,  false, hi_zp));
        emit_inst(c, h10_z0(H10_OP_STD, false, hi_zp));
        return;
    }
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_S,  false, lo_zp));
    emit_inst(c, h10_z0(H10_OP_ST, false, lo_zp));
    emit_inst(c, H10_W_LCAR);
    emit_inst(c, h10_z0(H10_OP_X,  false, ZP_C_1));
    emit_inst(c, h10_z0(H10_OP_ST, false, scratch_zp));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_S,  false, hi_zp));
    emit_inst(c, h10_z0(H10_OP_S,  false, scratch_zp));
    emit_inst(c, h10_z0(H10_OP_ST, false, hi_zp));
}
static void emit_rt_udiv32(h10_ctx_t *c) {
    ensure_same_page(c, (c->cpu_mode == H10_CPU_EXT) ? 56u : 96u);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, "__rt_udiv32", rt, true);
    c->mem[ZP_VEC_UDIV32] = rt;
    emit_data(c, 0x0000u);

    /* R = ZP_T2:ZP_T3 = 0 */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T3));

    /* Divisor == 0 guard */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_HI));
    emit_inst(c, h10_z0(H10_OP_O,  false, ZP_RES_LO));
    emit_inst(c, H10_W_KNA);
    uint16_t b_div0 = (uint16_t)c->pc; emit_inst(c, 0);

    /* Q = ZP_T0:ZP_T1 = dividend (ZP_OP_HI:ZP_OP_LO), cnt = ZP_T4 = -32 */
    if (c->cpu_mode == H10_CPU_EXT) {
        emit_inst(c, h10_z0(H10_OP_LD,  false, ZP_OP_HI));
        emit_inst(c, h10_z0(H10_OP_STD, false, ZP_T0));
    } else {
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_HI));
        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T1));
    }
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_M32));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T4));

    uint16_t lbl_loop = (uint16_t)c->pc;
    /* Save bit 31 of R into ZP_T5 (r_top) */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_N,  false, ZP_C_8000));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T5));

    if (c->cpu_mode == H10_CPU_EXT) {
        /* R <<= 1 */
        emit_inst(c, h10_z0(H10_OP_LD,  false, ZP_T2));
        emit_inst(c, h10_shift(H10_OP_SLDL, 1));
        emit_inst(c, h10_z0(H10_OP_STD, false, ZP_T2));
        /* Pull MSB of Q into LSB of R */
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T0));
        emit_inst(c, H10_W_KMA);
        uint16_t b_nq = (uint16_t)c->pc; emit_inst(c, 0);
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T3));
        emit_inst(c, h10_z0(H10_OP_O,  false, ZP_C_1));
        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T3));
        c->mem[b_nq] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
        /* Q <<= 1 */
        emit_inst(c, h10_z0(H10_OP_LD,  false, ZP_T0));
        emit_inst(c, h10_shift(H10_OP_SLDL, 1));
        emit_inst(c, h10_z0(H10_OP_STD, false, ZP_T0));

        /* If r_top != 0 or R >= D: R -= D; Q |= 1 */
        emit_inst(c, h10_z0(H10_OP_L, false, ZP_T5));
        emit_inst(c, H10_W_KZA);
        uint16_t b_ds = (uint16_t)c->pc; emit_inst(c, 0);
        emit_inst(c, h10_z0(H10_OP_LD, false, ZP_T2));
        emit_inst(c, h10_z0(H10_OP_SD, false, ZP_RES_HI));
        emit_inst(c, H10_W_KNC);
        uint16_t b_ns = (uint16_t)c->pc; emit_inst(c, 0);
        uint16_t b_cm = (uint16_t)c->pc; emit_inst(c, 0);
        c->mem[b_ds] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
        emit_inst(c, h10_z0(H10_OP_LD, false, ZP_T2));
        emit_inst(c, h10_z0(H10_OP_SD, false, ZP_RES_HI));
        c->mem[b_cm] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
        emit_inst(c, h10_z0(H10_OP_STD, false, ZP_T2));
        emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T1));
        emit_inst(c, h10_z0(H10_OP_O,   false, ZP_C_1));
        emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T1));
        c->mem[b_ns] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);

        emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T4));
        emit_inst(c, h10_cur(H10_OP_B,  false, lbl_loop));
        emit_inst(c, h10_cur(H10_OP_B,  true,  rt));

        c->mem[b_div0] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_M1));
        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T1));
        emit_inst(c, h10_cur(H10_OP_B, true,  rt));
        return;
    }

    /* Basic mode: R <<= 1 */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T2));
    emit_inst(c, h10_shift(H10_OP_SLL, 1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T3));
    emit_inst(c, H10_W_KMA);
    uint16_t b_rnc = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_O,  false, ZP_C_1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T2));
    c->mem[b_rnc] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T3));
    emit_inst(c, h10_shift(H10_OP_SLL, 1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T3));

    /* Pull MSB of Q into LSB of R */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T0));
    emit_inst(c, H10_W_KMA);
    uint16_t b_nq = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T3));
    emit_inst(c, h10_z0(H10_OP_O,  false, ZP_C_1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T3));
    c->mem[b_nq] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);

    /* Q <<= 1 */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T0));
    emit_inst(c, h10_shift(H10_OP_SLL, 1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T1));
    emit_inst(c, H10_W_KMA);
    uint16_t b_qnc = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_O,  false, ZP_C_1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
    c->mem[b_qnc] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T1));
    emit_inst(c, h10_shift(H10_OP_SLL, 1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T1));

    /* Tentative 32-bit subtraction R - D using trailing same-page scratch words */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T3));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_RES_LO));
    uint16_t p_st_slo = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, H10_W_LCAR);
    emit_inst(c, h10_z0(H10_OP_X,  false, ZP_C_1));
    uint16_t p_st_bor = (uint16_t)c->pc; emit_inst(c, 0);

    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_RES_HI));
    uint16_t p_st_shi1 = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, H10_W_KNC); /* skip next if carry_a == 1 (R_hi >= D_hi) */
    uint16_t b_hi_bor = (uint16_t)c->pc; emit_inst(c, 0);

    uint16_t p_ld_shi1 = (uint16_t)c->pc; emit_inst(c, 0);
    uint16_t p_s_bor1  = (uint16_t)c->pc; emit_inst(c, 0);
    uint16_t p_st_shi2 = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, H10_W_KNC); /* skip next if carry_b == 1 (R >= D) */
    uint16_t b_chk_rt = (uint16_t)c->pc; emit_inst(c, 0);
    uint16_t b_commit = (uint16_t)c->pc; emit_inst(c, 0);

    c->mem[b_hi_bor] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    uint16_t p_ld_shi2 = (uint16_t)c->pc; emit_inst(c, 0);
    uint16_t p_s_bor2  = (uint16_t)c->pc; emit_inst(c, 0);
    uint16_t p_st_shi3 = (uint16_t)c->pc; emit_inst(c, 0);

    c->mem[b_chk_rt] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T5));
    emit_inst(c, H10_W_KNA); /* skip next if r_top != 0 */
    uint16_t b_ns = (uint16_t)c->pc; emit_inst(c, 0);

    c->mem[b_commit] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    uint16_t p_ld_shi3 = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T2));
    uint16_t p_ld_slo  = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T3));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T1));
    emit_inst(c, h10_z0(H10_OP_O,  false, ZP_C_1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T1));

    c->mem[b_ns] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T4));
    emit_inst(c, h10_cur(H10_OP_B,  false, lbl_loop));
    emit_inst(c, h10_cur(H10_OP_B,  true,  rt));

    c->mem[b_div0] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_M1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T1));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));

    uint16_t w_sub_lo = (uint16_t)c->pc; emit_data(c, 0x0000u);
    uint16_t w_sub_hi = (uint16_t)c->pc; emit_data(c, 0x0000u);
    uint16_t w_borrow = (uint16_t)c->pc; emit_data(c, 0x0000u);
    c->mem[p_st_slo]  = h10_cur(H10_OP_ST, false, w_sub_lo);
    c->mem[p_ld_slo]  = h10_cur(H10_OP_L,  false, w_sub_lo);
    c->mem[p_st_bor]  = h10_cur(H10_OP_ST, false, w_borrow);
    c->mem[p_s_bor1]  = h10_cur(H10_OP_S,  false, w_borrow);
    c->mem[p_s_bor2]  = h10_cur(H10_OP_S,  false, w_borrow);
    c->mem[p_st_shi1] = h10_cur(H10_OP_ST, false, w_sub_hi);
    c->mem[p_st_shi2] = h10_cur(H10_OP_ST, false, w_sub_hi);
    c->mem[p_st_shi3] = h10_cur(H10_OP_ST, false, w_sub_hi);
    c->mem[p_ld_shi1] = h10_cur(H10_OP_L,  false, w_sub_hi);
    c->mem[p_ld_shi2] = h10_cur(H10_OP_L,  false, w_sub_hi);
    c->mem[p_ld_shi3] = h10_cur(H10_OP_L,  false, w_sub_hi);
}
static void emit_rt_sdiv32(h10_ctx_t *c) {
    ensure_same_page(c, (c->cpu_mode == H10_CPU_EXT) ? 56u : 84u);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, "__rt_sdiv32", rt, true);
    c->mem[ZP_VEC_SDIV32] = rt;
    emit_data(c, 0x0000u);

    /* Divisor == 0 guard -> Q=0xFFFFFFFF, R=0 */
    emit_inst(c, h10_z0(H10_OP_L, false, ZP_RES_HI));
    emit_inst(c, h10_z0(H10_OP_O, false, ZP_RES_LO));
    emit_inst(c, H10_W_KNA);
    uint16_t b_div0 = (uint16_t)c->pc; emit_inst(c, 0);

    /* Save remainder sign (a < 0) and quotient sign ((a ^ b) < 0) in trailing words */
    emit_inst(c, h10_z0(H10_OP_L, false, ZP_OP_HI));
    emit_inst(c, h10_z0(H10_OP_N, false, ZP_C_8000));
    uint16_t p_st_srem = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_L, false, ZP_OP_HI));
    emit_inst(c, h10_z0(H10_OP_X, false, ZP_RES_HI));
    emit_inst(c, h10_z0(H10_OP_N, false, ZP_C_8000));
    uint16_t p_st_squot = (uint16_t)c->pc; emit_inst(c, 0);

    /* abs(a) as unsigned 32-bit (0x80000000 stays 0x80000000u) */
    emit_inst(c, h10_z0(H10_OP_L, false, ZP_OP_HI));
    emit_inst(c, H10_W_KPA);
    uint16_t b_neg_a  = (uint16_t)c->pc; emit_inst(c, 0);
    uint16_t b_skip_a = (uint16_t)c->pc; emit_inst(c, 0);
    c->mem[b_neg_a] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_neg32_pair(c, ZP_OP_HI, ZP_OP_LO, ZP_T4);
    c->mem[b_skip_a] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);

    /* abs(b) as unsigned 32-bit (0x80000000 stays 0x80000000u) */
    emit_inst(c, h10_z0(H10_OP_L, false, ZP_RES_HI));
    emit_inst(c, H10_W_KPA);
    uint16_t b_neg_b  = (uint16_t)c->pc; emit_inst(c, 0);
    uint16_t b_skip_b = (uint16_t)c->pc; emit_inst(c, 0);
    c->mem[b_neg_b] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_neg32_pair(c, ZP_RES_HI, ZP_RES_LO, ZP_T4);
    c->mem[b_skip_b] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);

    /* Unsigned 32-bit division: Q in ZP_T0:ZP_T1, R in ZP_T2:ZP_T3 */
    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_UDIV32));

    /* Apply quotient sign to ZP_T0:ZP_T1 */
    uint16_t p_ld_squot = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, H10_W_KNA);
    uint16_t b_pos_q = (uint16_t)c->pc; emit_inst(c, 0);
    emit_neg32_pair(c, ZP_T0, ZP_T1, ZP_T4);
    c->mem[b_pos_q] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);

    /* Apply remainder sign to ZP_T2:ZP_T3 */
    uint16_t p_ld_srem = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, H10_W_KNA);
    uint16_t b_pos_r = (uint16_t)c->pc; emit_inst(c, 0);
    emit_neg32_pair(c, ZP_T2, ZP_T3, ZP_T4);
    c->mem[b_pos_r] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_cur(H10_OP_B, true, rt));

    c->mem[b_div0] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_M1));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T1));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T3));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));

    uint16_t w_srem  = (uint16_t)c->pc; emit_data(c, 0x0000u);
    uint16_t w_squot = (uint16_t)c->pc; emit_data(c, 0x0000u);
    c->mem[p_st_srem]  = h10_cur(H10_OP_ST, false, w_srem);
    c->mem[p_ld_srem]  = h10_cur(H10_OP_L,  false, w_srem);
    c->mem[p_st_squot] = h10_cur(H10_OP_ST, false, w_squot);
    c->mem[p_ld_squot] = h10_cur(H10_OP_L,  false, w_squot);
}

/* Step 4a-4-4-2e: 32-bit unsigned & signed comparison helpers
 * (__rt_lt32u / __rt_le32u / __rt_lt32s / __rt_le32s)
 * Input:  ZP_OP_HI:ZP_OP_LO = lhs (a), ZP_RES_HI:ZP_RES_LO = rhs (b)
 * Output: ZP_RES_LO = AC = (0 or 1), ZP_RES_HI = 0
 * Preserves: ZP_OP_HI:ZP_OP_LO, ZP_T2..ZP_T5, ZP_EA, ZP_WA, ZP_SP, ZP_FP
 */
static void emit_rt_cmp32(h10_ctx_t *c, uint16_t vec_zp, const char *name,
                          bool is_signed, bool is_le) {
    ensure_same_page(c, 28);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, name, rt, true);
    c->mem[vec_zp] = rt;
    emit_data(c, 0x0000u);

    if (c->cpu_mode == H10_CPU_EXT && !is_signed) {
        if (!is_le) {
            emit_inst(c, h10_z0(H10_OP_LD, false, ZP_OP_HI));
            emit_inst(c, h10_z0(H10_OP_SD, false, ZP_RES_HI));
            emit_inst(c, H10_W_LCAR);
            emit_inst(c, h10_z0(H10_OP_X,  false, ZP_C_1));
        } else {
            emit_inst(c, h10_z0(H10_OP_LD, false, ZP_RES_HI));
            emit_inst(c, h10_z0(H10_OP_SD, false, ZP_OP_HI));
            emit_inst(c, H10_W_LCAR);
        }
        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_LO));
        emit_inst(c, h10_cur(H10_OP_B, true,  rt));
        return;
    }

    if (is_signed) {
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_HI));
        emit_inst(c, h10_z0(H10_OP_X,  false, ZP_C_8000));
        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_HI));
        emit_inst(c, h10_z0(H10_OP_X,  false, ZP_C_8000));
        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T1));
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T0));
        emit_inst(c, h10_z0(H10_OP_S,  false, ZP_T1));
    } else {
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_HI));
        emit_inst(c, h10_z0(H10_OP_S,  false, ZP_RES_HI));
    }
    /* High words differ -> C=0 iff a < b (same truth for both < and <=) */
    emit_inst(c, H10_W_KNA); /* skip next if AC != 0 */
    uint16_t b_lo = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, H10_W_LCAR);
    emit_inst(c, h10_z0(H10_OP_X,  false, ZP_C_1));
    uint16_t b_ret = (uint16_t)c->pc; emit_inst(c, 0);

    /* High words equal -> compare unsigned low words */
    c->mem[b_lo] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    if (!is_le) {
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
        emit_inst(c, h10_z0(H10_OP_S,  false, ZP_RES_LO));
        emit_inst(c, H10_W_LCAR);
        emit_inst(c, h10_z0(H10_OP_X,  false, ZP_C_1));
    } else {
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_LO));
        emit_inst(c, h10_z0(H10_OP_S,  false, ZP_OP_LO));
        emit_inst(c, H10_W_LCAR);
    }

    c->mem[b_ret] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_LO));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));
}

/* Step 4a-4-4-1e: byte-granular memory copy runtime (__rt_memcpy)
 * Input:  ZP_OP_LO = dst byte addr, ZP_RES_LO = src byte addr, ZP_T2 = byte count n
 * Output: ZP_RES_LO = original dst byte addr (and AC)
 * Clobbers: ZP_EA, ZP_WA, ZP_T0..ZP_T5 (ZP_SP/ZP_FP/ZP_OP_LO preserved)
 */
static void emit_rt_memcpy(h10_ctx_t *c) {
    ensure_same_page(c, 36);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, "__rt_memcpy", rt, true);
    c->mem[ZP_VEC_MEMCPY] = rt;
    emit_data(c, 0x0000u);

    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T3)); /* working dst */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T4)); /* working src */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T2)); /* count n */
    emit_inst(c, H10_W_KNA); /* skip next if n != 0 */
    uint16_t b_done = (uint16_t)c->pc; emit_inst(c, 0);

    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T5)); /* ZP_T5 = -n */

    uint16_t lbl_loop = (uint16_t)c->pc;
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T4));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD8U));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T2)); /* temp byte */
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T3));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_ST8));
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T4));
    emit_inst(c, H10_W_NE);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T3));
    emit_inst(c, H10_W_NE);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T5));
    emit_inst(c, h10_cur(H10_OP_B,  false, lbl_loop));

    c->mem[b_done] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));
}

static bool user_defines_func(const h10_ctx_t *c, const char *name) {
    if (!c || !c->unit || !name) return false;
    for (const sgcc_obj_t *g = c->unit->globals; g; g = g->next)
        if (g->is_func && g->is_defined && g->name && strcmp(g->name, name) == 0) return true;
    return false;
}
static bool is_builtin_name(const char *name) {
    return name && (strcmp(name,"exit")==0 || strcmp(name,"_exit")==0 || strcmp(name,"abort")==0 ||
                    strcmp(name,"putchar")==0 || strcmp(name,"getchar")==0 || strcmp(name,"puts")==0 ||
                    strcmp(name,"putint")==0 ||
                    strcmp(name,"memset")==0 || strcmp(name,"memcpy")==0 ||
                    strcmp(name,"strlen")==0 || strcmp(name,"strcmp")==0 ||
                    strcmp(name,"strcpy")==0 || strcmp(name,"strncpy")==0 ||
                    strcmp(name,"memcmp")==0);
}
static void mark_builtin(h10_ctx_t *c, const char *name) {
    if (!name || user_defines_func(c, name)) return;
    if (strcmp(name,"exit")==0) c->need_bi_exit=true;
    else if (strcmp(name,"_exit")==0) c->need_bi_uexit=true;
    else if (strcmp(name,"abort")==0) c->need_bi_abort=true;
    else if (strcmp(name,"putchar")==0) c->need_bi_putchar=true;
    else if (strcmp(name,"getchar")==0) c->need_bi_getchar=true;
    else if (strcmp(name,"puts")==0) c->need_bi_puts=true;
    else if (strcmp(name,"putint")==0) { c->need_bi_putint=true; c->need_udiv16=true; }
    else if (strcmp(name,"memset")==0) c->need_bi_memset=true;
    else if (strcmp(name,"memcpy")==0) { c->need_bi_memcpy=true; c->need_memcpy=true; }
    else if (strcmp(name,"strlen")==0) c->need_bi_strlen=true;
    else if (strcmp(name,"strcmp")==0) c->need_bi_strcmp=true;
    else if (strcmp(name,"strcpy")==0) c->need_bi_strcpy=true;
    else if (strcmp(name,"strncpy")==0) c->need_bi_strncpy=true;
    else if (strcmp(name,"memcmp")==0) c->need_bi_memcmp=true;
}
static void mark_builtins_from_fixups(h10_ctx_t *c) {
    for (const h10_fixup_t *f = c->fixups; f; f = f->next)
        if (!sym_find(c, f->sym) && is_builtin_name(f->sym)) mark_builtin(c, f->sym);
}
static void emit_bi_exit(h10_ctx_t *c, const char *name, bool has_code) {
    if (user_defines_func(c, name)) return;
    ensure_same_page(c, 12);
    uint16_t rt=(uint16_t)c->pc; sym_define(c, name, rt, true); emit_data(c, 0);
    if (has_code) {
        emit_inst(c, h10_z0(H10_OP_L,false,ZP_SP)); emit_inst(c, h10_z0(H10_OP_ST,false,ZP_EA));
        emit_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_LD16)); emit_inst(c, h10_z0(H10_OP_ST,false,ZP_RES_LO));
    } else {
        emit_inst(c, h10_z0(H10_OP_L,false,ZP_C_1)); emit_inst(c, h10_z0(H10_OP_ST,false,ZP_RES_LO));
    }
    emit_inst(c, H10_W_HLT);
}
static void emit_bi_putchar(h10_ctx_t *c) {
    if (user_defines_func(c, "putchar")) return;
    ensure_same_page(c, 16);
    uint16_t rt=(uint16_t)c->pc; sym_define(c, "putchar", rt, true); emit_data(c, 0);
    emit_inst(c, h10_z0(H10_OP_L,false,ZP_SP)); emit_inst(c, h10_z0(H10_OP_ST,false,ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_LD16)); emit_inst(c, h10_z0(H10_OP_N,false,ZP_C_00FF));
    emit_inst(c, h10_z0(H10_OP_ST,false,ZP_RES_LO));
    uint16_t w=(uint16_t)c->pc; emit_inst(c, H10_W_KTO); emit_inst(c, h10_cur(H10_OP_B,false,w));
    emit_inst(c, H10_W_WTO); emit_inst(c, h10_cur(H10_OP_B,true,rt));
}
static void emit_bi_getchar(h10_ctx_t *c) {
    if (user_defines_func(c, "getchar")) return;
    ensure_same_page(c, 12);
    uint16_t rt=(uint16_t)c->pc; sym_define(c, "getchar", rt, true); emit_data(c, 0);
    emit_inst(c, H10_W_STI);
    uint16_t w=(uint16_t)c->pc; emit_inst(c, H10_W_KTI); emit_inst(c, h10_cur(H10_OP_B,false,w));
    emit_inst(c, H10_W_RTI_C); emit_inst(c, h10_z0(H10_OP_ST,false,ZP_RES_LO)); emit_inst(c, h10_cur(H10_OP_B,true,rt));
}
static void emit_bi_puts(h10_ctx_t *c) {
    if (user_defines_func(c, "puts")) return;
    ensure_same_page(c, 24);
    uint16_t rt=(uint16_t)c->pc; sym_define(c, "puts", rt, true); emit_data(c, 0);
    emit_inst(c, h10_z0(H10_OP_L,false,ZP_SP)); emit_inst(c, h10_z0(H10_OP_ST,false,ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_LD16)); emit_inst(c, h10_z0(H10_OP_ST,false,ZP_EA));
    uint16_t loop=(uint16_t)c->pc;
    emit_inst(c, h10_z0(H10_OP_BAL,true,ZP_VEC_LD8U)); emit_inst(c, H10_W_KNA);
    uint16_t bd=(uint16_t)c->pc; emit_inst(c, 0);
    uint16_t w1=(uint16_t)c->pc; emit_inst(c, H10_W_KTO); emit_inst(c, h10_cur(H10_OP_B,false,w1)); emit_inst(c, H10_W_WTO);
    emit_inst(c, h10_z0(H10_OP_KCT,false,ZP_EA)); emit_inst(c, H10_W_NE); emit_inst(c, h10_cur(H10_OP_B,false,loop));
    c->mem[bd]=h10_cur(H10_OP_B,false,(uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,false,ZP_C_10));
    uint16_t w2=(uint16_t)c->pc; emit_inst(c, H10_W_KTO); emit_inst(c, h10_cur(H10_OP_B,false,w2)); emit_inst(c, H10_W_WTO);
    emit_inst(c, h10_z0(H10_OP_L,false,ZP_C_0)); emit_inst(c, h10_z0(H10_OP_ST,false,ZP_RES_LO));
    emit_inst(c, h10_cur(H10_OP_B,true,rt));
}
/* Step 4a-4-3: putint(int v) full signed 16-bit (-32768..32767) decimal output */
static void emit_bi_putint(h10_ctx_t *c) {
    if (user_defines_func(c, "putint")) return;
    ensure_same_page(c, 84);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, "putint", rt, true);
    emit_data(c, 0x0000u); /* BAL link word */

    /* Load 16-bit argument v from [SP] -> ZP_OP_LO (SP/FP preserved) */
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_SP));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_OP_LO));

    /* Negative check: KMA skips next if AC < 0 (bit 15 == 1) */
    emit_inst(c, H10_W_KMA);
    uint16_t b_pos = (uint16_t)c->pc; emit_inst(c, 0);

    /* Negative path: emit '-', then negate ZP_OP_LO (0 - 0x8000 == 0x8000u = 32768u) */
    uint16_t l_minus = (uint16_t)c->pc; emit_inst(c, 0);
    uint16_t wait_m = (uint16_t)c->pc;
    emit_inst(c, H10_W_KTO);
    emit_inst(c, h10_cur(H10_OP_B, false, wait_m));
    emit_inst(c, H10_W_WTO);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_OP_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_OP_LO));

    uint16_t lbl_pos = (uint16_t)c->pc;
    c->mem[b_pos] = h10_cur(H10_OP_B, false, lbl_pos);

    /* Zero fast path: KZA skips next if AC == 0 */
    emit_inst(c, H10_W_KZA);
    uint16_t b_nz = (uint16_t)c->pc; emit_inst(c, 0);

    /* v == 0 path: load trailing '0' constant, emit via TTY OUT, jump to return */
    uint16_t l_ch0 = (uint16_t)c->pc; emit_inst(c, 0);
    uint16_t wait_z = (uint16_t)c->pc;
    emit_inst(c, H10_W_KTO);
    emit_inst(c, h10_cur(H10_OP_B, false, wait_z));
    emit_inst(c, H10_W_WTO);
    uint16_t b_ret_z = (uint16_t)c->pc; emit_inst(c, 0);

    /* Non-zero path: init ZP_T4 = &dig_buf[0], ZP_T5 = 0 (both preserved across __rt_udiv16) */
    uint16_t lbl_nz = (uint16_t)c->pc;
    c->mem[b_nz] = h10_cur(H10_OP_B, false, lbl_nz);
    uint16_t l_bufp = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T4));
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T5));

    /* Digit extraction loop: ZP_OP_LO / 10 -> ZP_T0=quot, ZP_T1=rem (unsigned 16-bit) */
    uint16_t lbl_div = (uint16_t)c->pc;
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_C_10));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_RES_LO));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_UDIV16));

    /* Store rem + '0' into [ZP_T4], ZP_T4++, ZP_T5++ */
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T1));
    uint16_t a_ch0 = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_ST,  true,  ZP_T4));
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T4));
    emit_inst(c, H10_W_NE);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T5));
    emit_inst(c, H10_W_NE);

    /* ZP_OP_LO = quot (ZP_T0); continue while quot != 0 */
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_OP_LO));
    emit_inst(c, H10_W_KNA); /* skip next if quot != 0 */
    uint16_t b_emit = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_cur(H10_OP_B,  false, lbl_div));

    /* Reverse-emit ZP_T5 digits from dig_buf using ZP_T5 = -digits and KCT */
    uint16_t lbl_out_prep = (uint16_t)c->pc;
    c->mem[b_emit] = h10_cur(H10_OP_B, false, lbl_out_prep);
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_S,   false, ZP_T5));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T5));

    uint16_t lbl_out = (uint16_t)c->pc;
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T4));
    emit_inst(c, h10_z0(H10_OP_S,   false, ZP_C_1));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T4));
    emit_inst(c, h10_z0(H10_OP_L,   true,  ZP_T4));
    uint16_t wait_d = (uint16_t)c->pc;
    emit_inst(c, H10_W_KTO);
    emit_inst(c, h10_cur(H10_OP_B,  false, wait_d));
    emit_inst(c, H10_W_WTO);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T5));
    emit_inst(c, h10_cur(H10_OP_B,  false, lbl_out));

    /* Common return */
    uint16_t lbl_ret = (uint16_t)c->pc;
    c->mem[b_ret_z] = h10_cur(H10_OP_B, false, lbl_ret);
    emit_inst(c, h10_cur(H10_OP_B, true, rt));

    /* Same-page trailing constants & 5-word digit buffer (all is_code=0 -> DC in -S) */
    uint16_t addr_c_ch0   = (uint16_t)c->pc; emit_data(c, 0x0030u); /* '0' */
    uint16_t addr_c_minus = (uint16_t)c->pc; emit_data(c, 0x002Du); /* '-' */
    uint16_t addr_buf_ptr = (uint16_t)c->pc; emit_data(c, 0x0000u); /* &dig_buf[0] */
    uint16_t addr_dig_buf = (uint16_t)c->pc;
    for (int i = 0; i < 5; ++i) emit_data(c, 0x0000u);

    c->mem[addr_buf_ptr] = addr_dig_buf;
    c->mem[l_minus] = h10_cur(H10_OP_L, false, addr_c_minus);
    c->mem[l_ch0]   = h10_cur(H10_OP_L, false, addr_c_ch0);
    c->mem[l_bufp]  = h10_cur(H10_OP_L, false, addr_buf_ptr);
    c->mem[a_ch0]   = h10_cur(H10_OP_A, false, addr_c_ch0);
}
/* Step 4a-4-4-1e: built-in void *memset(void *dst, int c, size_t n) */
static void emit_bi_memset(h10_ctx_t *c) {
    if (user_defines_func(c, "memset")) return;
    ensure_same_page(c, 40);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, "memset", rt, true);
    emit_data(c, 0x0000u);

    /* [SP+0] = dst -> ZP_OP_LO (return val) & ZP_T3 (cursor) */
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_SP));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_OP_LO));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T3));

    /* [SP+2] = fill byte -> ZP_T4 (low 8 bits) */
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_A,   false, ZP_C_2));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_N,   false, ZP_C_00FF));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T4));

    /* [SP+4] = count n -> ZP_T2 */
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_A,   false, ZP_C_2));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T2));
    emit_inst(c, H10_W_KNA); /* skip next if n != 0 */
    uint16_t b_done = (uint16_t)c->pc; emit_inst(c, 0);

    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T5)); /* ZP_T5 = -n */

    uint16_t lbl_loop = (uint16_t)c->pc;
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T3));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T4));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_ST8));
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T3));
    emit_inst(c, H10_W_NE);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T5));
    emit_inst(c, h10_cur(H10_OP_B,  false, lbl_loop));

    c->mem[b_done] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));
}
/* Step 4a-4-4-1e: built-in void *memcpy(void *dst, const void *src, size_t n) */
static void emit_bi_memcpy(h10_ctx_t *c) {
    if (user_defines_func(c, "memcpy")) return;
    ensure_same_page(c, 24);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, "memcpy", rt, true);
    emit_data(c, 0x0000u);

    /* [SP+0] = dst -> ZP_OP_LO */
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_SP));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_OP_LO));

    /* [SP+2] = src -> ZP_RES_LO */
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_A,   false, ZP_C_2));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_RES_LO));

    /* [SP+4] = count n -> ZP_T2 */
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_A,   false, ZP_C_2));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T2));

    /* Delegate to __rt_memcpy (returns original dst in ZP_RES_LO & AC) */
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_MEMCPY));
    emit_inst(c, h10_cur(H10_OP_B,  true,  rt));
}
/* Step 4b: built-in size_t strlen(const char *s) */
static void emit_bi_strlen(h10_ctx_t *c) {
    if (user_defines_func(c, "strlen")) return;
    ensure_same_page(c, 24);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, "strlen", rt, true);
    emit_data(c, 0x0000u);

    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_SP));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T3)); /* cursor s */
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T4)); /* len = 0 */

    uint16_t lbl_loop = (uint16_t)c->pc;
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T3));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD8U));
    emit_inst(c, H10_W_KNA); /* skip next if byte != 0 */
    uint16_t b_done = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T3));
    emit_inst(c, H10_W_NE);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T4));
    emit_inst(c, H10_W_NE);
    emit_inst(c, h10_cur(H10_OP_B,  false, lbl_loop));

    c->mem[b_done] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T4));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));
}

/* Step 4b: built-in int strcmp(const char *a, const char *b) (unsigned char compare) */
static void emit_bi_strcmp(h10_ctx_t *c) {
    if (user_defines_func(c, "strcmp")) return;
    ensure_same_page(c, 36);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, "strcmp", rt, true);
    emit_data(c, 0x0000u);

    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_SP));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T3)); /* a */
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_A,   false, ZP_C_2));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T4)); /* b */

    uint16_t lbl_loop = (uint16_t)c->pc;
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T3));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD8U));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T2)); /* ca = (u8)*a */
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T4));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD8U));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T5)); /* cb = (u8)*b */
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_S,   false, ZP_T5)); /* AC = ca - cb */
    emit_inst(c, H10_W_KZA); /* skip next if AC == 0 */
    uint16_t b_ret1 = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T2));
    emit_inst(c, H10_W_KNA); /* skip next if ca != 0 */
    uint16_t b_ret2 = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T3));
    emit_inst(c, H10_W_NE);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T4));
    emit_inst(c, H10_W_NE);
    emit_inst(c, h10_cur(H10_OP_B,  false, lbl_loop));

    uint16_t lbl_ret = (uint16_t)c->pc;
    c->mem[b_ret1] = h10_cur(H10_OP_B, false, lbl_ret);
    c->mem[b_ret2] = h10_cur(H10_OP_B, false, lbl_ret);
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));
}

/* Step 4b: built-in char *strcpy(char *dst, const char *src) */
static void emit_bi_strcpy(h10_ctx_t *c) {
    if (user_defines_func(c, "strcpy")) return;
    ensure_same_page(c, 32);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, "strcpy", rt, true);
    emit_data(c, 0x0000u);

    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_SP));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_OP_LO)); /* original dst */
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T3));    /* cursor dst */
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_A,   false, ZP_C_2));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T4));    /* cursor src */

    uint16_t lbl_loop = (uint16_t)c->pc;
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T4));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD8U));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T3));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_ST8)); /* AC = stored byte */
    emit_inst(c, H10_W_KNA); /* skip next if byte != 0 */
    uint16_t b_done = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T3));
    emit_inst(c, H10_W_NE);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T4));
    emit_inst(c, H10_W_NE);
    emit_inst(c, h10_cur(H10_OP_B,  false, lbl_loop));

    c->mem[b_done] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));
}

/* Step 4b: built-in char *strncpy(char *dst, const char *src, size_t n) */
static void emit_bi_strncpy(h10_ctx_t *c) {
    if (user_defines_func(c, "strncpy")) return;
    ensure_same_page(c, 56);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, "strncpy", rt, true);
    emit_data(c, 0x0000u);

    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_SP));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_OP_LO)); /* original dst */
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T3));    /* cursor dst */

    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_A,   false, ZP_C_2));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T4));    /* cursor src */

    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_A,   false, ZP_C_2));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T2));    /* n */
    emit_inst(c, H10_W_KNA); /* skip next if n != 0 */
    uint16_t b_done0 = (uint16_t)c->pc; emit_inst(c, 0);

    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T5));     /* ZP_T5 = -n */

    uint16_t lbl_copy = (uint16_t)c->pc;
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T4));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD8U));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T3));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_ST8));
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T3));
    emit_inst(c, H10_W_NE);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T4));
    emit_inst(c, H10_W_NE);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T5));
    uint16_t b_more = (uint16_t)c->pc; emit_inst(c, 0);
    uint16_t b_done1 = (uint16_t)c->pc; emit_inst(c, 0);

    c->mem[b_more] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T2));
    emit_inst(c, H10_W_KNA); /* skip next if ch != 0 */
    uint16_t b_zpad = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_cur(H10_OP_B,  false, lbl_copy));

    uint16_t lbl_zpad = (uint16_t)c->pc;
    c->mem[b_zpad] = h10_cur(H10_OP_B, false, lbl_zpad);
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T3));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_ST8));
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T3));
    emit_inst(c, H10_W_NE);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T5));
    emit_inst(c, h10_cur(H10_OP_B,  false, lbl_zpad));

    uint16_t lbl_done = (uint16_t)c->pc;
    c->mem[b_done0] = h10_cur(H10_OP_B, false, lbl_done);
    c->mem[b_done1] = h10_cur(H10_OP_B, false, lbl_done);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));
}

/* Step 4b: built-in int memcmp(const void *a, const void *b, size_t n) (unsigned char compare) */
static void emit_bi_memcmp(h10_ctx_t *c) {
    if (user_defines_func(c, "memcmp")) return;
    ensure_same_page(c, 44);
    uint16_t rt = (uint16_t)c->pc;
    sym_define(c, "memcmp", rt, true);
    emit_data(c, 0x0000u);

    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_SP));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T3)); /* a */

    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_A,   false, ZP_C_2));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T4)); /* b */

    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_A,   false, ZP_C_2));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T2)); /* n */
    emit_inst(c, H10_W_KNA); /* skip next if n != 0 */
    uint16_t b_eq = (uint16_t)c->pc; emit_inst(c, 0);

    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T5));  /* ZP_T5 = -n */

    uint16_t lbl_loop = (uint16_t)c->pc;
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T3));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD8U));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T2));    /* ca = (u8)*a */
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T4));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD8U));
    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_OP_LO)); /* cb = (u8)*b */
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_T2));
    emit_inst(c, h10_z0(H10_OP_S,   false, ZP_OP_LO)); /* AC = ca - cb */
    emit_inst(c, H10_W_KZA); /* skip next if AC == 0 */
    uint16_t b_ret = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T3));
    emit_inst(c, H10_W_NE);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T4));
    emit_inst(c, H10_W_NE);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T5));
    emit_inst(c, h10_cur(H10_OP_B,  false, lbl_loop));

    c->mem[b_eq] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    c->mem[b_ret] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    emit_inst(c, h10_cur(H10_OP_B, true,  rt));
}

static void emit_builtins(h10_ctx_t *c) {
    if (c->need_bi_exit)    emit_bi_exit(c, "exit", true);
    if (c->need_bi_uexit)   emit_bi_exit(c, "_exit", true);
    if (c->need_bi_abort)   emit_bi_exit(c, "abort", false);
    if (c->need_bi_putchar) emit_bi_putchar(c);
    if (c->need_bi_getchar) emit_bi_getchar(c);
    if (c->need_bi_puts)    emit_bi_puts(c);
    if (c->need_bi_putint)  emit_bi_putint(c);
    if (c->need_bi_memset)  emit_bi_memset(c);
    if (c->need_bi_memcpy)  emit_bi_memcpy(c);
    if (c->need_bi_strlen)  emit_bi_strlen(c);
    if (c->need_bi_strcmp)  emit_bi_strcmp(c);
    if (c->need_bi_strcpy)  emit_bi_strcpy(c);
    if (c->need_bi_strncpy) emit_bi_strncpy(c);
    if (c->need_bi_memcmp)  emit_bi_memcmp(c);
}

/* Step 4a-4-4-3: Type conversion, memory access helpers, full gen_addr & gen_call */
static const sgcc_type_t k_ty_int16 = { .kind = TY_INT, .size = 2, .align = 2, .is_unsigned = false };

static bool ty_is_mem(const sgcc_type_t *t) {
    return t && (t->kind == TY_STRUCT || t->kind == TY_UNION ||
                 t->kind == TY_LLONG  || t->kind == TY_FLOAT ||
                 t->kind == TY_DOUBLE || t->kind == TY_COMPLEX);
}

static int val_size(const sgcc_type_t *t) {
    if (!t) return 2;
    switch (t->kind) {
        case TY_VOID:   return 0;
        case TY_BOOL:
        case TY_CHAR:   return 1;
        case TY_LONG:
        case TY_LLONG:
        case TY_FLOAT:
        case TY_DOUBLE: return 4;
        default:        return 2;
    }
}

static int cmp_op_width(const sgcc_type_t *lt, const sgcc_type_t *rt) {
    return (val_size(lt) == 4 || val_size(rt) == 4) ? 4 : 2;
}

static void emit_load_imm16(h10_ctx_t *c, uint16_t val) {
    switch (val) {
        case 0x0000u: emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_0));    return;
        case 0x0001u: emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_1));    return;
        case 0x0002u: emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_2));    return;
        case 0x0004u: emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_4));    return;
        case 0x000Au: emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_10));   return;
        case 0x0010u: emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_16));   return;
        case 0x0020u: emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_32));   return;
        case 0x0080u: emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_0080)); return;
        case 0x00FFu: emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_00FF)); return;
        case 0x7FFFu: emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_7FFF)); return;
        case 0x8000u: emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_8000)); return;
        case 0xFF00u: emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_FF00)); return;
        case 0xFFE0u: emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_M32));  return;
        case 0xFFF0u: emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_M16));  return;
        case 0xFFFCu: emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_M4));   return;
        case 0xFFFEu: emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_M2));   return;
        case 0xFFFFu: emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_M1));   return;
        default:
            emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_IMM16));
            emit_data(c, val);
            return;
    }
}

static void emit_jmp(h10_ctx_t *c, const char *lbl) {
    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_JMP));
    add_fixup(c, (uint16_t)c->pc, lbl, 0, FIX_WORD);
    emit_data(c, 0);
}
static void emit_jz(h10_ctx_t *c, const char *lbl) {
    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_JZ));
    add_fixup(c, (uint16_t)c->pc, lbl, 0, FIX_WORD);
    emit_data(c, 0);
}
static void emit_jnz(h10_ctx_t *c, const char *lbl) {
    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_JNZ));
    add_fixup(c, (uint16_t)c->pc, lbl, 0, FIX_WORD);
    emit_data(c, 0);
}

static void emit_push8(h10_ctx_t *c)  { emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_PUSH8));  }
static void emit_push16(h10_ctx_t *c) { emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_PUSH16)); }
static void emit_pop16(h10_ctx_t *c)  { emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_POP16));  }

static void emit_push_res(h10_ctx_t *c, int sz) {
    if (sz == 4) {
        emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_PUSH32));
    } else {
        emit_inst(c, h10_z0(H10_OP_L, false, ZP_RES_LO));
        emit_push16(c);
    }
}

static void emit_pop_op(h10_ctx_t *c, int sz) {
    if (sz == 4) {
        emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_POP32));
    } else {
        emit_pop16(c);
        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_OP_LO));
    }
}

static void emit_sp_add(h10_ctx_t *c, uint16_t d) {
    if (!d) return;
    emit_load_imm16(c, d);
    emit_inst(c, h10_z0(H10_OP_A,  false, ZP_SP));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_SP));
}
static void emit_fp_addr_to_res(h10_ctx_t *c, uint16_t off) {
    if (off == 0u) {
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_FP));
        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
    } else {
        emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_FPA));
        emit_data(c, off);
    }
}
static void emit_fp_load(h10_ctx_t *c, uint16_t off, const sgcc_type_t *ty) {
    int sz = val_size(ty);
    uint16_t vec = (sz == 4) ? ZP_VEC_LDF32
                 : (sz == 1) ? ((ty && (ty->is_unsigned || ty->kind == TY_BOOL)) ? ZP_VEC_LDF8U : ZP_VEC_LDF8S)
                 : ZP_VEC_LDF16;
    emit_inst(c, h10_z0(H10_OP_BAL, true, vec));
    emit_data(c, off);
}
static void emit_fp_store(h10_ctx_t *c, uint16_t off, const sgcc_type_t *ty) {
    int sz = val_size(ty);
    uint16_t vec = (sz == 4) ? ZP_VEC_STF32 : (sz == 1) ? ZP_VEC_STF8 : ZP_VEC_STF16;
    emit_inst(c, h10_z0(H10_OP_BAL, true, vec));
    emit_data(c, off);
}
static bool local_static_offset(const sgcc_node_t *n, uint16_t *out_off) {
    if (!n) return false;
    if (n->kind == ND_VAR && n->var && n->var->is_local) {
        *out_off = (uint16_t)n->var->offset;
        return true;
    }
    if (n->kind == ND_MEMBER && n->member) {
        uint16_t base = 0;
        if (!local_static_offset(n->lhs, &base)) return false;
        *out_off = (uint16_t)(base + (uint16_t)n->member->offset);
        return true;
    }
    if (n->kind == ND_CPART) {
        uint16_t base = 0;
        if (!local_static_offset(n->lhs, &base)) return false;
        int esz = (n->ty && n->ty->size > 0) ? n->ty->size : 4;
        *out_off = (uint16_t)(base + (n->ival ? (uint16_t)esz : 0u));
        return true;
    }
    return false;
}
static void emit_sym_addr_to_res(h10_ctx_t *c, const char *name, int32_t addend) {
    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_IMM16));
    add_fixup(c, (uint16_t)c->pc, name, addend, FIX_AUTO);
    emit_data(c, 0);
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
}

static void emit_test_truth(h10_ctx_t *c, int sz) {
    if (sz == 4) {
        emit_inst(c, h10_z0(H10_OP_L, false, ZP_RES_HI));
        emit_inst(c, h10_z0(H10_OP_O, false, ZP_RES_LO));
    } else {
        emit_inst(c, h10_z0(H10_OP_L, false, ZP_RES_LO));
    }
}

static void emit_convert(h10_ctx_t *c, const sgcc_type_t *from_ty, const sgcc_type_t *to_ty) {
    if (!to_ty || to_ty->kind == TY_VOID || ty_is_mem(to_ty)) return;
    int fs = from_ty ? val_size(from_ty) : 2;
    int ts = val_size(to_ty);
    bool fu = from_ty ? (from_ty->is_unsigned || from_ty->kind == TY_BOOL || from_ty->kind == TY_PTR) : false;
    bool tu = (to_ty->is_unsigned || to_ty->kind == TY_BOOL || to_ty->kind == TY_PTR);

    if (to_ty->kind == TY_BOOL) {
        emit_test_truth(c, fs);
        emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_BOOL16));
        emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_RES_LO));
        return;
    }
    if (ts == 1) {
        emit_inst(c, h10_z0(H10_OP_L, false, ZP_RES_LO));
        if (tu) emit_inst(c, h10_z0(H10_OP_N,   false, ZP_C_00FF));
        else    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_SEXT8));
        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
        return;
    }
    if (ts == 2) {
        if (fs == 1) {
            emit_inst(c, h10_z0(H10_OP_L, false, ZP_RES_LO));
            if (fu) emit_inst(c, h10_z0(H10_OP_N,   false, ZP_C_00FF));
            else    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_SEXT8));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
        }
        return;
    }
    if (ts == 4) {
        if (fs == 4) return;
        if (fs == 1) {
            emit_inst(c, h10_z0(H10_OP_L, false, ZP_RES_LO));
            if (fu) emit_inst(c, h10_z0(H10_OP_N,   false, ZP_C_00FF));
            else    emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_SEXT8));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
        }
        if (fu) {
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
        } else {
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_LO));
            emit_inst(c, h10_shift(H10_OP_SRA, 0)); /* SRA 16 -> sign-extend into HI */
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
        }
    }
}

static void emit_load_from_ea(h10_ctx_t *c, const sgcc_type_t *ty) {
    if (!ty || ty->kind == TY_VOID) return;
    if (ty->kind == TY_ARRAY || ty->kind == TY_FUNC || ty_is_mem(ty)) {
        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_EA));
        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
        return;
    }
    int sz = val_size(ty);
    if (sz == 1) {
        bool uns = (ty->is_unsigned || ty->kind == TY_BOOL);
        emit_inst(c, h10_z0(H10_OP_BAL, true,  uns ? ZP_VEC_LD8U : ZP_VEC_LD8S));
        emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_RES_LO));
    } else if (sz == 4) {
        emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD32));
    } else {
        emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
        emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_RES_LO));
    }
}

static void emit_store_to_ea(h10_ctx_t *c, const sgcc_type_t *ty) {
    if (!ty || ty->kind == TY_VOID) return;
    int sz = val_size(ty);
    if (sz == 1) {
        emit_inst(c, h10_z0(H10_OP_L,   false, ZP_RES_LO));
        emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_ST8));
    } else if (sz == 4) {
        emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_ST32));
    } else {
        emit_inst(c, h10_z0(H10_OP_L,   false, ZP_RES_LO));
        emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_ST16));
    }
}

static const sgcc_type_t *call_func_type(const h10_ctx_t *c, const sgcc_node_t *n) {
    if (!n) return NULL;
    if (n->func_name && c && c->unit) {
        const sgcc_type_t *fb = NULL;
        for (const sgcc_obj_t *g = c->unit->globals; g; g = g->next) {
            if (!g->is_func || !g->name || !g->ty) continue;
            if (strcmp(g->name, n->func_name) != 0) continue;
            if (g->ty->has_proto) return g->ty;
            if (!fb) fb = g->ty;
        }
        return fb;
    }
    if (n->lhs && n->lhs->ty) {
        if (n->lhs->ty->kind == TY_PTR && n->lhs->ty->base && n->lhs->ty->base->kind == TY_FUNC)
            return n->lhs->ty->base;
        if (n->lhs->ty->kind == TY_FUNC)
            return n->lhs->ty;
    }
    return NULL;
}

static void gen_expr(h10_ctx_t *c, const sgcc_node_t *n);
static void gen_stmt(h10_ctx_t *c, const sgcc_node_t *n);
static void gen_call(h10_ctx_t *c, const sgcc_node_t *n);

static void gen_addr(h10_ctx_t *c, const sgcc_node_t *n) {
    if (!n || c->diag->has_error) return;
    switch (n->kind) {
        case ND_VAR:
        case ND_STR:
            if (n->var) {
                if (n->var->is_local) emit_fp_addr_to_res(c, (uint16_t)n->var->offset);
                else                  emit_sym_addr_to_res(c, n->var->name, 0);
                return;
            }
            break;
        case ND_DEREF:
            gen_expr(c, n->lhs);
            return;
        case ND_MEMBER:
            gen_addr(c, n->lhs);
            if (n->member && n->member->offset != 0) {
                emit_load_imm16(c, (uint16_t)n->member->offset);
                emit_inst(c, h10_z0(H10_OP_A,  false, ZP_RES_LO));
                emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
            }
            return;
        case ND_CPART:
            gen_addr(c, n->lhs);
            if (n->ival != 0) {
                int esz = (n->ty && n->ty->size > 0) ? n->ty->size : 4;
                emit_load_imm16(c, (uint16_t)esz);
                emit_inst(c, h10_z0(H10_OP_A,  false, ZP_RES_LO));
                emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
            }
            return;
        case ND_STMT_EXPR: // 複合リテラルのメンバー ((struct S){ 1, 2 }).x
            for (const sgcc_node_t *s = n->body; s; s = s->next) {
                if (!s->next && s->kind == ND_EXPR_STMT) gen_addr(c, s->lhs);
                else gen_stmt(c, s);
            }
            return;
        case ND_COMMA:
            gen_expr(c, n->lhs);
            gen_addr(c, n->rhs);
            return;
        case ND_CALL:
            if (n->ret_var || (n->ty && ty_is_mem(n->ty))) {
                gen_call(c, n);
                return;
            }
            break;
        case ND_ASSIGN:
            if (n->ty && ty_is_mem(n->ty)) {
                gen_expr(c, n);
                return;
            }
            break;
        default:
            break;
    }
    h10_err(c->diag, n->line, "hitac10: cannot take address of expr kind %d", (int)n->kind);
}

static void gen_call(h10_ctx_t *c, const sgcc_node_t *n) {
    if (!n || c->diag->has_error) return;

    /* Special intrinsic: char *__sgcc_va_start(void) -> returns FP + cur_va_off in ZP_RES_LO */
    if (n->func_name && strcmp(n->func_name, "__sgcc_va_start") == 0) {
        emit_fp_addr_to_res(c, c->cur_va_off);
        return;
    }

    const sgcc_type_t *fty = call_func_type(c, n);
    bool indirect = (n->func_name == NULL);
    const sgcc_node_t *argv[32];
    int argc = 0;
    for (const sgcc_node_t *a = n->args; a; a = a->next) {
        if (argc >= 32) {
            h10_err(c->diag, n->line, "hitac10: too many call arguments (>32)");
            return;
        }
        argv[argc++] = a;
    }

    /* Evaluate & save function pointer on stack before arguments (re-entrant across nested calls) */
    if (indirect) {
        gen_expr(c, n->lhs);
        emit_inst(c, h10_z0(H10_OP_L, false, ZP_RES_LO));
        emit_push16(c);
    }

    uint32_t total = 0;
    for (int i = argc - 1; i >= 0; --i) {
        const sgcc_node_t *arg = argv[i];
        const sgcc_type_t *aty = arg->ty;
        const sgcc_type_t *pty = NULL;
        if (fty && fty->has_proto && i < fty->n_params && fty->param_tys && fty->param_tys[i]) {
            pty = fty->param_tys[i];
        } else if (aty && !ty_is_mem(aty) && val_size(aty) < 2) {
            pty = &k_ty_int16; /* C99 default argument promotion */
        }

        if ((pty && ty_is_mem(pty)) || (!pty && aty && ty_is_mem(aty))) {
            /* Non-M33 sgcc_soft / va_arg ABI: by-value memory types pass 2-byte address */
            gen_expr(c, arg); /* byte addr in ZP_RES_LO */
            emit_inst(c, h10_z0(H10_OP_L, false, ZP_RES_LO));
            emit_push16(c);
            total += 2u;
        } else {
            gen_expr(c, arg);
            if (pty) emit_convert(c, aty, pty);
            const sgcc_type_t *eff = pty ? pty : aty;
            int sz = val_size(eff);
            if (sz == 1) {
                emit_inst(c, h10_z0(H10_OP_L, false, ZP_RES_LO));
                emit_push8(c);
                total += 1u;
            } else if (sz == 4) {
                emit_push_res(c, 4);
                total += 4u;
            } else {
                emit_push_res(c, 2);
                total += 2u;
            }
        }
    }

    /* Hidden struct/union return pointer as implicit first argument at [SP+0] */
    if (n->ret_var) {
        emit_fp_addr_to_res(c, (uint16_t)n->ret_var->offset);
        emit_inst(c, h10_z0(H10_OP_L, false, ZP_RES_LO));
        emit_push16(c);
        total += 2u;
    }

    if (indirect) {
        if (total == 0u) {
            emit_inst(c, h10_z0(H10_OP_L, false, ZP_SP));
        } else {
            emit_load_imm16(c, (uint16_t)total);
            emit_inst(c, h10_z0(H10_OP_A, false, ZP_SP));
        }
        emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_EA));
        emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LD16));
        emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_CALLT));
        emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_CALLT));
    } else {
        if (is_builtin_name(n->func_name)) mark_builtin(c, n->func_name);
        emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_CALL));
        add_fixup(c, (uint16_t)c->pc, n->func_name, 0, FIX_WORD);
        emit_data(c, 0);
    }

    uint32_t clean = total + (indirect ? 2u : 0u);
    if (clean) emit_sp_add(c, (uint16_t)clean);

    if (n->ret_var) {
        emit_fp_addr_to_res(c, (uint16_t)n->ret_var->offset);
    }
}

/* Step 4a-4-4-4: Full gen_expr() (16/32-bit ops, shifts, short-circuit logic, ternary, struct assign) */
static const sgcc_type_t k_ty_uint16 = { .kind = TY_INT,  .size = 2, .align = 2, .is_unsigned = true  };
static const sgcc_type_t k_ty_long32 = { .kind = TY_LONG, .size = 4, .align = 2, .is_unsigned = false };
static const sgcc_type_t k_ty_ulng32 = { .kind = TY_LONG, .size = 4, .align = 2, .is_unsigned = true  };

static void gen_expr(h10_ctx_t *c, const sgcc_node_t *n) {
    if (!n || c->diag->has_error) return;
    switch (n->kind) {
        case ND_NUM:
            if (n->ty && val_size(n->ty) == 4) {
                emit_load_imm16(c, (uint16_t)(((uint64_t)n->ival >> 16) & 0xFFFFu));
                emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
            }
            emit_load_imm16(c, (uint16_t)((uint64_t)n->ival & 0xFFFFu));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
            return;

        case ND_STR:
            gen_addr(c, n);
            return;

        case ND_VAR:
        case ND_MEMBER:
        case ND_CPART: {
            uint16_t loff = 0;
            if (local_static_offset(n, &loff)) {
                if (n->ty && (n->ty->kind == TY_ARRAY || n->ty->kind == TY_FUNC || ty_is_mem(n->ty))) {
                    emit_fp_addr_to_res(c, loff);
                    return;
                }
                emit_fp_load(c, loff, n->ty);
                return;
            }
            gen_addr(c, n);
            if (n->ty && (n->ty->kind == TY_ARRAY || n->ty->kind == TY_FUNC || ty_is_mem(n->ty))) return;
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_LO));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_EA));
            emit_load_from_ea(c, n->ty);
            return;
        }

        case ND_DEREF:
            gen_expr(c, n->lhs);
            if (n->ty && (n->ty->kind == TY_ARRAY || n->ty->kind == TY_FUNC || ty_is_mem(n->ty))) return;
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_LO));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_EA));
            emit_load_from_ea(c, n->ty);
            return;

        case ND_ADDR:
            gen_addr(c, n->lhs);
            return;

        case ND_STMT_EXPR:
            for (const sgcc_node_t *s = n->body; s; s = s->next) {
                gen_stmt(c, s);
            }
            return;

        case ND_COMMA:
            gen_expr(c, n->lhs);
            gen_expr(c, n->rhs);
            return;

        case ND_CAST:
            gen_expr(c, n->lhs);
            emit_convert(c, n->lhs ? n->lhs->ty : NULL, n->ty);
            return;

        case ND_CALL:
            gen_call(c, n);
            return;

        case ND_ASSIGN:
            if (n->ty && (ty_is_mem(n->ty) || n->ty->kind == TY_ARRAY)) {
                uint16_t sz = (uint16_t)((n->ty->size > 0) ? n->ty->size : 2);
                gen_addr(c, n->lhs);
                emit_inst(c, h10_z0(H10_OP_L, false, ZP_RES_LO));
                emit_push16(c);
                gen_expr(c, n->rhs); /* src byte addr in ZP_RES_LO */
                emit_pop16(c);
                emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_OP_LO));
                emit_load_imm16(c, sz);
                emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T2));
                emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_MEMCPY));
                c->need_memcpy = true;
                return;
            }
            {
                uint16_t loff = 0;
                if (local_static_offset(n->lhs, &loff)) {
                    gen_expr(c, n->rhs);
                    emit_convert(c, n->rhs ? n->rhs->ty : NULL, n->ty);
                    emit_fp_store(c, loff, n->ty);
                    return;
                }
            }
            gen_addr(c, n->lhs);
            emit_inst(c, h10_z0(H10_OP_L, false, ZP_RES_LO));
            emit_push16(c);
            gen_expr(c, n->rhs);
            emit_convert(c, n->rhs ? n->rhs->ty : NULL, n->ty);
            emit_pop16(c);
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_EA));
            emit_store_to_ea(c, n->ty);
            return;

        case ND_NEG:
            gen_expr(c, n->lhs);
            emit_convert(c, n->lhs ? n->lhs->ty : NULL, n->ty);
            if (n->ty && val_size(n->ty) == 4) {
                emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_NEG32));
                c->need_neg32 = true;
            } else {
                emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
                emit_inst(c, h10_z0(H10_OP_S,  false, ZP_RES_LO));
                emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
            }
            return;

        case ND_BITNOT:
            gen_expr(c, n->lhs);
            emit_convert(c, n->lhs ? n->lhs->ty : NULL, n->ty);
            if (n->ty && val_size(n->ty) == 4) {
                emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_HI));
                emit_inst(c, h10_z0(H10_OP_X,  false, ZP_C_M1));
                emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
            }
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_LO));
            emit_inst(c, h10_z0(H10_OP_X,  false, ZP_C_M1));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
            return;

        case ND_LOGNOT:
            gen_expr(c, n->lhs);
            emit_test_truth(c, val_size(n->lhs ? n->lhs->ty : NULL));
            emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LNOT16));
            emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_RES_LO));
            return;

        case ND_LOGAND: {
            char l_false[48], l_end[48];
            new_label(c, l_false, sizeof(l_false));
            new_label(c, l_end,   sizeof(l_end));
            gen_expr(c, n->lhs);
            emit_test_truth(c, val_size(n->lhs ? n->lhs->ty : NULL));
            emit_jz(c, l_false);
            gen_expr(c, n->rhs);
            emit_test_truth(c, val_size(n->rhs ? n->rhs->ty : NULL));
            emit_jz(c, l_false);
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_1));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
            emit_jmp(c, l_end);
            sym_define(c, l_false, (uint16_t)c->pc, true);
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
            sym_define(c, l_end, (uint16_t)c->pc, true);
            return;
        }

        case ND_LOGOR: {
            char l_true[48], l_end[48];
            new_label(c, l_true, sizeof(l_true));
            new_label(c, l_end,  sizeof(l_end));
            gen_expr(c, n->lhs);
            emit_test_truth(c, val_size(n->lhs ? n->lhs->ty : NULL));
            emit_jnz(c, l_true);
            gen_expr(c, n->rhs);
            emit_test_truth(c, val_size(n->rhs ? n->rhs->ty : NULL));
            emit_jnz(c, l_true);
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
            emit_jmp(c, l_end);
            sym_define(c, l_true, (uint16_t)c->pc, true);
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_1));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
            sym_define(c, l_end, (uint16_t)c->pc, true);
            return;
        }

        case ND_COND: {
            char l_else[48], l_end[48];
            new_label(c, l_else, sizeof(l_else));
            new_label(c, l_end,  sizeof(l_end));
            gen_expr(c, n->cond);
            emit_test_truth(c, val_size(n->cond ? n->cond->ty : NULL));
            emit_jz(c, l_else);
            gen_expr(c, n->then_br);
            if (n->ty && n->ty->kind != TY_VOID && !ty_is_mem(n->ty))
                emit_convert(c, n->then_br ? n->then_br->ty : NULL, n->ty);
            emit_jmp(c, l_end);
            sym_define(c, l_else, (uint16_t)c->pc, true);
            gen_expr(c, n->else_br);
            if (n->ty && n->ty->kind != TY_VOID && !ty_is_mem(n->ty))
                emit_convert(c, n->else_br ? n->else_br->ty : NULL, n->ty);
            sym_define(c, l_end, (uint16_t)c->pc, true);
            return;
        }

        case ND_SHL:
        case ND_SHR: {
            int w = (val_size(n->ty) == 4) ? 4 : 2;
            bool is_uns = (n->ty && n->ty->is_unsigned) ||
                          (!n->ty && n->lhs && n->lhs->ty && n->lhs->ty->is_unsigned);
            const sgcc_type_t *tgt_ty = n->ty ? n->ty : (w == 4 ? &k_ty_long32 : &k_ty_int16);

            /* Constant shift count fast path */
            if (n->rhs && n->rhs->kind == ND_NUM) {
                int64_t k = n->rhs->ival;
                gen_expr(c, n->lhs);
                emit_convert(c, n->lhs ? n->lhs->ty : NULL, tgt_ty);
                if (k == 0) return;
                if (w == 2) {
                    if (k < 0 || k >= 16) {
                        if (n->kind == ND_SHR && !is_uns) {
                            emit_inst(c, h10_z0(H10_OP_L, false, ZP_RES_LO));
                            emit_inst(c, h10_shift(H10_OP_SRA, 0));
                        } else {
                            emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_0));
                        }
                        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                        return;
                    }
                    uint16_t sop = (n->kind == ND_SHL) ? H10_OP_SLL : (is_uns ? H10_OP_SRL : H10_OP_SRA);
                    emit_inst(c, h10_z0(H10_OP_L, false, ZP_RES_LO));
                    emit_inst(c, h10_shift(sop, (unsigned)k));
                    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                    return;
                }
                /* w == 4 constant shift */
                if (k < 0 || k >= 32) {
                    if (n->kind == ND_SHR && !is_uns) {
                        emit_inst(c, h10_z0(H10_OP_L, false, ZP_RES_HI));
                        emit_inst(c, h10_shift(H10_OP_SRA, 0));
                    } else {
                        emit_inst(c, h10_z0(H10_OP_L, false, ZP_C_0));
                    }
                    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
                    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                    return;
                }
                if (k == 16) {
                    if (n->kind == ND_SHL) {
                        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_LO));
                        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
                        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
                        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                    } else if (is_uns) {
                        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_HI));
                        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
                        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
                    } else {
                        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_HI));
                        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                        emit_inst(c, h10_shift(H10_OP_SRA, 0));
                        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
                    }
                    return;
                }
                if (c->cpu_mode == H10_CPU_EXT) {
                    uint16_t dop = (n->kind == ND_SHL) ? H10_OP_SLDL : (is_uns ? H10_OP_SRDL : H10_OP_SRDA);
                    emit_inst(c, h10_z0(H10_OP_LD, false, ZP_RES_HI));
                    if (k <= 16) {
                        emit_inst(c, h10_shift(dop, (unsigned)(k & 15)));
                    } else {
                        emit_inst(c, h10_shift(dop, 0)); /* 16 bits */
                        emit_inst(c, h10_shift(dop, (unsigned)(k - 16)));
                    }
                    emit_inst(c, h10_z0(H10_OP_STD, false, ZP_RES_HI));
                    return;
                }
                /* Basic mode non-16 32-bit constant shift -> helper */
                emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_HI));
                emit_inst(c, h10_z0(H10_OP_ST, false, ZP_OP_HI));
                emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_LO));
                emit_inst(c, h10_z0(H10_OP_ST, false, ZP_OP_LO));
                emit_load_imm16(c, (uint16_t)k);
                emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                if (n->kind == ND_SHL) {
                    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_SHL32));  c->need_shl32 = true;
                } else if (is_uns) {
                    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_SHR32U)); c->need_shr32u = true;
                } else {
                    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_SHR32S)); c->need_shr32s = true;
                }
                return;
            }

            /* Dynamic shift count */
            gen_expr(c, n->lhs);
            emit_convert(c, n->lhs ? n->lhs->ty : NULL, tgt_ty);
            emit_push_res(c, w);
            gen_expr(c, n->rhs);
            emit_convert(c, n->rhs ? n->rhs->ty : NULL, &k_ty_int16);
            emit_pop_op(c, w);
            if (w == 2) {
                if (n->kind == ND_SHL) {
                    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_SHL16));  c->need_shl16 = true;
                } else if (is_uns) {
                    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_SHR16U)); c->need_shr16u = true;
                } else {
                    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_SHR16S)); c->need_shr16s = true;
                }
            } else {
                if (n->kind == ND_SHL) {
                    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_SHL32));  c->need_shl32 = true;
                } else if (is_uns) {
                    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_SHR32U)); c->need_shr32u = true;
                } else {
                    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_SHR32S)); c->need_shr32s = true;
                }
            }
            return;
        }

        case ND_ADD:
        case ND_SUB:
        case ND_MUL:
        case ND_DIV:
        case ND_MOD:
        case ND_BITAND:
        case ND_BITOR:
        case ND_BITXOR: {
            int w = (val_size(n->ty) == 4) ? 4 : 2;
            const sgcc_type_t *tgt_ty = n->ty ? n->ty : (w == 4 ? &k_ty_long32 : &k_ty_int16);
            bool is_uns = (tgt_ty->is_unsigned || tgt_ty->kind == TY_PTR);

            gen_expr(c, n->lhs);
            emit_convert(c, n->lhs ? n->lhs->ty : NULL, tgt_ty);
            emit_push_res(c, w);
            gen_expr(c, n->rhs);
            emit_convert(c, n->rhs ? n->rhs->ty : NULL, tgt_ty);
            emit_pop_op(c, w);

            if (w == 2) {
                switch (n->kind) {
                    case ND_ADD:
                        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
                        emit_inst(c, h10_z0(H10_OP_A,  false, ZP_RES_LO));
                        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                        return;
                    case ND_SUB:
                        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
                        emit_inst(c, h10_z0(H10_OP_S,  false, ZP_RES_LO));
                        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                        return;
                    case ND_BITAND:
                        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
                        emit_inst(c, h10_z0(H10_OP_N,  false, ZP_RES_LO));
                        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                        return;
                    case ND_BITOR:
                        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
                        emit_inst(c, h10_z0(H10_OP_O,  false, ZP_RES_LO));
                        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                        return;
                    case ND_BITXOR:
                        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
                        emit_inst(c, h10_z0(H10_OP_X,  false, ZP_RES_LO));
                        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                        return;
                    case ND_MUL:
                        emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_MUL16));
                        c->need_mul16 = true;
                        return;
                    case ND_DIV:
                    case ND_MOD:
                        if (is_uns) {
                            emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_UDIV16));
                            c->need_udiv16 = true;
                        } else {
                            emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_SDIV16));
                            c->need_sdiv16 = true;
                        }
                        emit_inst(c, h10_z0(H10_OP_L,  false, (n->kind == ND_DIV) ? ZP_T0 : ZP_T1));
                        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                        return;
                    default:
                        return;
                }
            } else {
                switch (n->kind) {
                    case ND_ADD:
                        emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_ADD32));
                        c->need_add32 = true;
                        return;
                    case ND_SUB:
                        emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_SUB32));
                        c->need_sub32 = true;
                        return;
                    case ND_BITAND:
                    case ND_BITOR:
                    case ND_BITXOR: {
                        uint16_t bop = (n->kind == ND_BITAND) ? H10_OP_N
                                     : (n->kind == ND_BITOR)  ? H10_OP_O : H10_OP_X;
                        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_HI));
                        emit_inst(c, h10_z0(bop,       false, ZP_RES_HI));
                        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
                        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
                        emit_inst(c, h10_z0(bop,       false, ZP_RES_LO));
                        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                        return;
                    }
                    case ND_MUL:
                        emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_MUL32));
                        c->need_mul32 = true;
                        return;
                    case ND_DIV:
                    case ND_MOD:
                        if (is_uns) {
                            emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_UDIV32));
                            c->need_udiv32 = true;
                        } else {
                            emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_SDIV32));
                            c->need_sdiv32 = true;
                        }
                        if (n->kind == ND_DIV) {
                            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T0));
                            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
                            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T1));
                            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                        } else {
                            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T2));
                            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
                            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_T3));
                            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                        }
                        return;
                    default:
                        return;
                }
            }
        }

        case ND_EQ:
        case ND_NE:
        case ND_LT:
        case ND_LE: {
            const sgcc_type_t *lt = n->lhs ? n->lhs->ty : NULL;
            const sgcc_type_t *rt = n->rhs ? n->rhs->ty : NULL;
            int w = cmp_op_width(lt, rt);
            bool is_uns = false;
            if (w == 4) {
                is_uns = (lt && val_size(lt) == 4 && lt->is_unsigned) ||
                         (rt && val_size(rt) == 4 && rt->is_unsigned);
            } else {
                is_uns = (lt && val_size(lt) == 2 && (lt->is_unsigned || lt->kind == TY_PTR)) ||
                         (rt && val_size(rt) == 2 && (rt->is_unsigned || rt->kind == TY_PTR));
            }
            const sgcc_type_t *cmp_ty = (w == 4) ? (is_uns ? &k_ty_ulng32 : &k_ty_long32)
                                                 : (is_uns ? &k_ty_uint16 : &k_ty_int16);

            gen_expr(c, n->lhs);
            emit_convert(c, lt, cmp_ty);
            emit_push_res(c, w);
            gen_expr(c, n->rhs);
            emit_convert(c, rt, cmp_ty);
            emit_pop_op(c, w);

            if (w == 2) {
                if (n->kind == ND_EQ || n->kind == ND_NE) {
                    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_OP_LO));
                    emit_inst(c, h10_z0(H10_OP_X,   false, ZP_RES_LO));
                    emit_inst(c, h10_z0(H10_OP_BAL, true,  (n->kind == ND_EQ) ? ZP_VEC_LNOT16 : ZP_VEC_BOOL16));
                    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_RES_LO));
                } else if (n->kind == ND_LT) {
                    if (is_uns) {
                        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_OP_LO));
                        emit_inst(c, h10_z0(H10_OP_S,  false, ZP_RES_LO));
                        emit_inst(c, H10_W_LCAR);
                        emit_inst(c, h10_z0(H10_OP_X,  false, ZP_C_1));
                        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                    } else {
                        emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LT16S));
                        emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_RES_LO));
                    }
                } else { /* ND_LE */
                    if (is_uns) {
                        emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_LO));
                        emit_inst(c, h10_z0(H10_OP_S,  false, ZP_OP_LO));
                        emit_inst(c, H10_W_LCAR);
                        emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));
                    } else {
                        emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_LE16S));
                        emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_RES_LO));
                    }
                }
            } else {
                if (n->kind == ND_EQ || n->kind == ND_NE) {
                    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_OP_HI));
                    emit_inst(c, h10_z0(H10_OP_X,   false, ZP_RES_HI));
                    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T0));
                    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_OP_LO));
                    emit_inst(c, h10_z0(H10_OP_X,   false, ZP_RES_LO));
                    emit_inst(c, h10_z0(H10_OP_O,   false, ZP_T0));
                    emit_inst(c, h10_z0(H10_OP_BAL, true,  (n->kind == ND_EQ) ? ZP_VEC_LNOT16 : ZP_VEC_BOOL16));
                    emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_RES_LO));
                } else if (n->kind == ND_LT) {
                    if (is_uns) {
                        emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_LT32U)); c->need_lt32u = true;
                    } else {
                        emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_LT32S)); c->need_lt32s = true;
                    }
                } else { /* ND_LE */
                    if (is_uns) {
                        emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_LE32U)); c->need_le32u = true;
                    } else {
                        emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_LE32S)); c->need_le32s = true;
                    }
                }
            }
            return;
        }

        default:
            h10_err(c->diag, n->line, "hitac10: unsupported expr kind %d", (int)n->kind);
            return;
    }
}
/* Step 4a-4-4-5: Full gen_stmt() & emit_function() */
static void loop_push(h10_ctx_t *c, bool is_switch, const char *brk, const char *cont) {
    if (c->loop_depth >= 32) {
        h10_err(c->diag, 0, "hitac10: loop/switch nesting exceeds 32");
        return;
    }
    int d = c->loop_depth++;
    c->frame_switch[d] = is_switch;
    snprintf(c->break_name[d], sizeof(c->break_name[d]), "%s", brk ? brk : "");
    snprintf(c->cont_name[d],  sizeof(c->cont_name[d]),  "%s", cont ? cont : "");
}

static void loop_pop(h10_ctx_t *c) {
    if (c->loop_depth > 0) c->loop_depth--;
}

static const char *find_break_label(const h10_ctx_t *c) {
    if (c->loop_depth <= 0) return NULL;
    return c->break_name[c->loop_depth - 1];
}

static const char *find_cont_label(const h10_ctx_t *c) {
    for (int i = c->loop_depth - 1; i >= 0; --i) {
        if (!c->frame_switch[i] && c->cont_name[i][0] != '\0')
            return c->cont_name[i];
    }
    return NULL;
}

static void gen_stmt(h10_ctx_t *c, const sgcc_node_t *n) {
    if (!n || c->diag->has_error) return;
    switch (n->kind) {
        case ND_BLOCK:
            for (const sgcc_node_t *s = n->body; s; s = s->next)
                gen_stmt(c, s);
            return;

        case ND_EXPR_STMT:
            if (n->lhs) gen_expr(c, n->lhs);
            return;

        case ND_RETURN:
            if (n->lhs) {
                gen_expr(c, n->lhs);
                if (c->cur_ret_ty && c->cur_ret_ty->kind != TY_VOID && !ty_is_mem(c->cur_ret_ty))
                    emit_convert(c, n->lhs->ty, c->cur_ret_ty);
            }
            emit_jmp(c, c->epi_name);
            return;

        case ND_IF: {
            char l_else[48], l_end[48];
            new_label(c, l_else, sizeof(l_else));
            new_label(c, l_end,  sizeof(l_end));
            gen_expr(c, n->cond);
            emit_test_truth(c, val_size(n->cond ? n->cond->ty : NULL));
            emit_jz(c, n->else_br ? l_else : l_end);
            gen_stmt(c, n->then_br);
            if (n->else_br) {
                emit_jmp(c, l_end);
                sym_define(c, l_else, (uint16_t)c->pc, true);
                gen_stmt(c, n->else_br);
            }
            sym_define(c, l_end, (uint16_t)c->pc, true);
            return;
        }

        case ND_WHILE: {
            char l_cond[48], l_end[48];
            new_label(c, l_cond, sizeof(l_cond));
            new_label(c, l_end,  sizeof(l_end));
            loop_push(c, false, l_end, l_cond);
            sym_define(c, l_cond, (uint16_t)c->pc, true);
            if (n->cond) {
                gen_expr(c, n->cond);
                emit_test_truth(c, val_size(n->cond->ty));
                emit_jz(c, l_end);
            }
            gen_stmt(c, n->then_br ? n->then_br : n->body);
            emit_jmp(c, l_cond);
            sym_define(c, l_end, (uint16_t)c->pc, true);
            loop_pop(c);
            return;
        }

        case ND_DO: {
            char l_body[48], l_cond[48], l_end[48];
            new_label(c, l_body, sizeof(l_body));
            new_label(c, l_cond, sizeof(l_cond));
            new_label(c, l_end,  sizeof(l_end));
            loop_push(c, false, l_end, l_cond);
            sym_define(c, l_body, (uint16_t)c->pc, true);
            gen_stmt(c, n->then_br ? n->then_br : n->body);
            sym_define(c, l_cond, (uint16_t)c->pc, true);
            if (n->cond) {
                gen_expr(c, n->cond);
                emit_test_truth(c, val_size(n->cond->ty));
                emit_jnz(c, l_body);
            } else {
                emit_jmp(c, l_body);
            }
            sym_define(c, l_end, (uint16_t)c->pc, true);
            loop_pop(c);
            return;
        }

        case ND_FOR: {
            char l_cond[48], l_cont[48], l_end[48];
            new_label(c, l_cond, sizeof(l_cond));
            new_label(c, l_cont, sizeof(l_cont));
            new_label(c, l_end,  sizeof(l_end));
            if (n->init) gen_stmt(c, n->init);
            loop_push(c, false, l_end, l_cont);
            sym_define(c, l_cond, (uint16_t)c->pc, true);
            if (n->cond) {
                gen_expr(c, n->cond);
                emit_test_truth(c, val_size(n->cond->ty));
                emit_jz(c, l_end);
            }
            gen_stmt(c, n->then_br ? n->then_br : n->body);
            sym_define(c, l_cont, (uint16_t)c->pc, true);
            if (n->inc) gen_expr(c, n->inc);
            emit_jmp(c, l_cond);
            sym_define(c, l_end, (uint16_t)c->pc, true);
            loop_pop(c);
            return;
        }

        case ND_SWITCH: {
            char l_end[48];
            new_label(c, l_end, sizeof(l_end));
            int sw_base = c->n_sw;
            loop_push(c, true, l_end, NULL);

            int sw_w = (n->cond && val_size(n->cond->ty) == 4) ? 4 : 2;
            gen_expr(c, n->cond);
            if (sw_w == 4) {
                emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_HI));
                emit_inst(c, h10_z0(H10_OP_ST, false, ZP_SW_HI));
            }
            emit_inst(c, h10_z0(H10_OP_L,  false, ZP_RES_LO));
            emit_inst(c, h10_z0(H10_OP_ST, false, ZP_SW_LO));

            for (const sgcc_node_t *cs = n->case_next; cs; cs = cs->case_next) {
                char clbl[48];
                new_label(c, clbl, sizeof(clbl));
                sw_add(c, cs, clbl);
                if (sw_w == 4) {
                    emit_load_imm16(c, (uint16_t)(((uint64_t)cs->ival >> 16) & 0xFFFFu));
                    emit_inst(c, h10_z0(H10_OP_X,  false, ZP_SW_HI));
                    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
                    emit_load_imm16(c, (uint16_t)((uint64_t)cs->ival & 0xFFFFu));
                    emit_inst(c, h10_z0(H10_OP_X,  false, ZP_SW_LO));
                    emit_inst(c, h10_z0(H10_OP_O,  false, ZP_T0));
                    emit_jz(c, clbl);
                } else {
                    emit_load_imm16(c, (uint16_t)((uint64_t)cs->ival & 0xFFFFu));
                    emit_inst(c, h10_z0(H10_OP_X, false, ZP_SW_LO));
                    emit_jz(c, clbl);
                }
            }

            if (n->default_case) {
                char dlbl[48];
                new_label(c, dlbl, sizeof(dlbl));
                sw_add(c, n->default_case, dlbl);
                emit_jmp(c, dlbl);
            } else {
                emit_jmp(c, l_end);
            }

            gen_stmt(c, n->body ? n->body : n->then_br);
            sym_define(c, l_end, (uint16_t)c->pc, true);
            c->n_sw = sw_base;
            loop_pop(c);
            return;
        }

        case ND_CASE:
        case ND_DEFAULT: {
            const char *lbl = sw_find(c, n);
            if (!lbl) {
                h10_err(c->diag, n->line, "hitac10: stray case/default outside switch");
                return;
            }
            sym_define(c, lbl, (uint16_t)c->pc, true);
            if (n->lhs) gen_stmt(c, n->lhs);
            return;
        }

        case ND_BREAK: {
            const char *lbl = find_break_label(c);
            if (!lbl || !*lbl) {
                h10_err(c->diag, n->line, "hitac10: break outside loop/switch");
                return;
            }
            emit_jmp(c, lbl);
            return;
        }

        case ND_CONTINUE: {
            const char *lbl = find_cont_label(c);
            if (!lbl || !*lbl) {
                h10_err(c->diag, n->line, "hitac10: continue outside loop");
                return;
            }
            emit_jmp(c, lbl);
            return;
        }

        case ND_LABEL: {
            char lbl[64];
            fn_label(c, n->label_name ? n->label_name : "", lbl, sizeof(lbl));
            sym_define(c, lbl, (uint16_t)c->pc, true);
            if (n->lhs) gen_stmt(c, n->lhs);
            return;
        }

        case ND_GOTO: {
            char lbl[64];
            fn_label(c, n->label_name ? n->label_name : "", lbl, sizeof(lbl));
            emit_jmp(c, lbl);
            return;
        }

        case ND_ASM:
            h10_err(c->diag, n->line, "hitac10: inline assembly is not supported yet");
            return;

        default:
            gen_expr(c, n);
            return;
    }
}

static bool obj_in_list(const sgcc_obj_t *list, const sgcc_obj_t *target) {
    for (const sgcc_obj_t *x = list; x; x = x->next)
        if (x == target) return true;
    return false;
}

static void emit_function(h10_ctx_t *c, sgcc_obj_t *fn) {
    c->fn_seq++;
    c->cur_fn = fn;
    c->cur_ret_ty = (fn->ty && fn->ty->kind == TY_FUNC) ? fn->ty->ret_ty : NULL;
    c->loop_depth = 0;
    c->n_sw = 0;
    snprintf(c->epi_name, sizeof(c->epi_name), "__epi_%s_%d", fn->name, c->fn_seq);

    uint16_t fn_addr = (uint16_t)c->pc;
    sym_define(c, fn->name, fn_addr, true);
    emit_data(c, 0x0000u); /* BAL link word */

    /* Layout local variables with 2-byte alignment for >=2B objects */
    int local_size = 0;
    for (sgcc_obj_t *l = fn->locals; l; l = l->next) {
        int sz = (l->ty && l->ty->size > 0) ? l->ty->size : 2;
        int al = (l->ty && l->ty->align > 1) ? 2 : (sz >= 2 ? 2 : 1);
        if (al == 2) local_size = (local_size + 1) & ~1;
        l->offset = local_size;
        local_size += sz;
    }
    /* Ensure params also have offsets even if detached from fn->locals */
    sgcc_obj_t *plist[32];
    int np = 0;
    for (sgcc_obj_t *p = fn->params; p; p = p->next) {
        if (np >= 32) {
            h10_err(c->diag, 0, "hitac10: function '%s' exceeds 32 parameters", fn->name);
            return;
        }
        plist[np++] = p;
        if (!obj_in_list(fn->locals, p)) {
            int sz = (p->ty && p->ty->size > 0) ? p->ty->size : 2;
            int al = (p->ty && p->ty->align > 1) ? 2 : (sz >= 2 ? 2 : 1);
            if (al == 2) local_size = (local_size + 1) & ~1;
            p->offset = local_size;
            local_size += sz;
        }
    }
    local_size = (local_size + 1) & ~1;

    /* Compact prologue via Page-0 helper (2 words: BAL ,I ZP_VEC_PROL ; DC local_size) */
    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_PROL));
    emit_data(c, (uint16_t)local_size);

    /* Copy incoming arguments from [FP + local_size + 4 ..] into parameter locals
     * fn->params is linked in reverse declaration order -> iterate plist[np - 1 - i]. */
    int arg_off = local_size + 4;
    for (int i = 0; i < np; ++i) {
        sgcc_obj_t *p = plist[np - 1 - i];
        if (p->ty && ty_is_mem(p->ty)) {
            /* Non-M33 sgcc_soft ABI: arg slot holds 2-byte pointer to caller's object */
            uint16_t sz = (uint16_t)((p->ty->size > 0) ? p->ty->size : 2);
            emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_LDF16));
            emit_data(c, (uint16_t)arg_off); /* ZP_RES_LO = src = *arg_slot */
            emit_load_imm16(c, (uint16_t)p->offset);
            emit_inst(c, h10_z0(H10_OP_A,   false, ZP_FP));
            emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_OP_LO)); /* dst = FP + p->offset */
            emit_load_imm16(c, sz);
            emit_inst(c, h10_z0(H10_OP_ST,  false, ZP_T2));
            emit_inst(c, h10_z0(H10_OP_BAL, true,  ZP_VEC_MEMCPY));
            c->need_memcpy = true;
            arg_off += 2;
        } else {
            int sz = val_size(p->ty);
            emit_fp_load(c, (uint16_t)arg_off, p->ty);
            emit_fp_store(c, (uint16_t)p->offset, p->ty);
            arg_off += (sz == 1) ? 1 : (sz == 4 ? 4 : 2);
        }
    }
    c->cur_va_off = (uint16_t)arg_off;

    /* Default return value = 0 (clean C99 main fallthrough) */
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_HI));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_RES_LO));

    gen_stmt(c, fn->body);

    /* Compact epilogue via Page-0 helper (2 words: BAL ,I ZP_VEC_EPIL ; DC local_size) */
    sym_define(c, c->epi_name, (uint16_t)c->pc, true);
    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_EPIL));
    emit_data(c, (uint16_t)local_size);
}
static const char *h10_obj_data_sec(const sgcc_obj_t *g) {
    if (g && g->section && g->section[0]) return g->section;
    if (g && g->name && g->name[0] == '.') return ".rodata";
    return ".data";
}
static void emit_init_globals(h10_ctx_t *c) {
    for (sgcc_obj_t *g = c->unit->globals; g && !c->diag->has_error; g = g->next) {
        if (g->is_func || g->is_extern || (!g->has_init && g->init_len == 0)) continue;
        if (!h10_reach_has(&c->reach, g->name) || sym_find(c, g->name)) continue;
        uint32_t start_w = c->pc;
        int ch = c->object_mode ? h10_chunk_begin(c, h10_obj_data_sec(g), false, start_w) : -1;
        uint16_t bw = (uint16_t)c->pc; sym_define(c, g->name, bw, false);
        int sz = (g->ty && g->ty->size > 0) ? g->ty->size : g->init_len;
        if (g->init_len > sz) sz = g->init_len;
        int nw = (sz + 1) / 2; if (nw < 1) nw = 1;
        for (int w = 0; w < nw; ++w) {
            int bi = w * 2;
            uint8_t hi = (bi < g->init_len && g->init_data) ? g->init_data[bi] : 0u;
            uint8_t lo = (bi + 1 < g->init_len && g->init_data) ? g->init_data[bi + 1] : 0u;
            emit_data(c, (uint16_t)(((uint16_t)hi << 8) | lo));
        }
        for (const sgcc_greloc_t *gr = g->init_relocs; gr; gr = gr->next)
            add_fixup(c, (uint16_t)(bw + gr->offset / 2), gr->sym_name, (int32_t)gr->addend, FIX_AUTO);
        if (c->object_mode) h10_chunk_end(c, ch, c->pc - start_w);
    }
}
static void emit_bss(h10_ctx_t *c) {
    c->bss_start_word = (uint16_t)c->pc; uint32_t bpc = c->pc;
    for (sgcc_obj_t *g = c->unit->globals; g && !c->diag->has_error; g = g->next) {
        if (g->is_func || g->is_extern || g->has_init || g->init_len > 0) continue;
        if (!h10_reach_has(&c->reach, g->name) || sym_find(c, g->name)) continue;
        int sz = (g->ty && g->ty->size > 0) ? g->ty->size : 2;
        uint32_t nw = (uint32_t)((sz + 1) / 2); if (nw < 1u) nw = 1u;
        int ch = c->object_mode ? h10_chunk_begin(c, (g->section && g->section[0]) ? g->section : ".bss", true, bpc) : -1;
        sym_define(c, g->name, (uint16_t)bpc, false);
        bpc += nw;
        if (c->object_mode) h10_chunk_end(c, ch, nw);
    }
    for (int i = 0; i < 2; ++i) { // ヘッダは宣言だけの変数（16 個のシグナルの表と errno）
        static const char *const names[2] = {"errno", "_sgcc_sig_tbl"};
        const h10_fixup_t *f = c->fixups;
        while (f && strcmp(f->sym, names[i]) != 0) f = f->next;
        if (!f || sym_find(c, names[i])) continue;
        const uint32_t nw = i == 0 ? 1u : 16u;
        int ch = c->object_mode ? h10_chunk_begin(c, ".bss", true, bpc) : -1;
        sym_define(c, names[i], (uint16_t)bpc, false);
        bpc += nw;
        if (c->object_mode) h10_chunk_end(c, ch, nw);
    }
    if (c->object_mode) {
        c->bss_end_word = (uint16_t)bpc;
        return;
    }
    if (bpc + 64u > H10_MAX_WORDS) {
        h10_err(c->diag, 0, "hitac10: image + BSS (%u words) leaves < 64 words for stack", (unsigned)bpc);
        return;
    }
    c->bss_end_word = (uint16_t)bpc;
    sym_define(c, "__bss_start", c->bss_start_word, false);
    sym_define(c, "__bss_end", c->bss_end_word, false);
}
static bool resolve_fixups(h10_ctx_t *c) {
    for (const h10_fixup_t *f = c->fixups; f; f = f->next) {
        const h10_sym_t *s = sym_find(c, f->sym);
        if (!s) { h10_err(c->diag, 0, "hitac10: undefined symbol '%s'", f->sym); return false; }
        uint32_t base = (f->kind == FIX_WORD) ? s->word_addr
                      : (f->kind == FIX_BYTE) ? ((uint32_t)s->word_addr * 2u)
                      : (s->is_func ? (uint32_t)s->word_addr : ((uint32_t)s->word_addr * 2u));
        c->mem[f->at_word] = (uint16_t)((int32_t)base + f->addend);
    }
    return true;
}
static void emit_needed_runtimes(h10_ctx_t *c) {
    if (c->need_shl16)  emit_rt_shift16(c, ZP_VEC_SHL16,  "__rt_shl16",  H10_OP_SLL, false);
    if (c->need_shr16u) emit_rt_shift16(c, ZP_VEC_SHR16U, "__rt_shr16u", H10_OP_SRL, false);
    if (c->need_shr16s) emit_rt_shift16(c, ZP_VEC_SHR16S, "__rt_shr16s", H10_OP_SRA, true);
    if (c->need_mul16)  emit_rt_mul16(c);
    if (c->need_sdiv16 && c->cpu_mode == H10_CPU_BASIC) c->need_udiv16 = true;
    if (c->need_udiv16) emit_rt_udiv16(c);
    if (c->need_sdiv16) emit_rt_sdiv16(c);
    if (c->need_add32)  emit_rt_add32(c);
    if (c->need_sub32)  emit_rt_sub32(c);
    if (c->need_neg32)  emit_rt_neg32(c);
    if (c->need_shl32)  emit_rt_shift32(c, ZP_VEC_SHL32,  "__rt_shl32",  0);
    if (c->need_shr32u) emit_rt_shift32(c, ZP_VEC_SHR32U, "__rt_shr32u", 1);
    if (c->need_shr32s) emit_rt_shift32(c, ZP_VEC_SHR32S, "__rt_shr32s", 2);
    if (c->need_mul32)  emit_rt_mul32(c);
    if (c->need_sdiv32) c->need_udiv32 = true;
    if (c->need_udiv32) emit_rt_udiv32(c);
    if (c->need_sdiv32) emit_rt_sdiv32(c);
    if (c->need_lt32u)  emit_rt_cmp32(c, ZP_VEC_LT32U, "__rt_lt32u", false, false);
    if (c->need_le32u)  emit_rt_cmp32(c, ZP_VEC_LE32U, "__rt_le32u", false, true);
    if (c->need_lt32s)  emit_rt_cmp32(c, ZP_VEC_LT32S, "__rt_lt32s", true,  false);
    if (c->need_le32s)  emit_rt_cmp32(c, ZP_VEC_LE32S, "__rt_le32s", true,  true);
    if (c->need_bi_memcpy && !user_defines_func(c, "memcpy")) c->need_memcpy = true;
    if (c->need_memcpy) emit_rt_memcpy(c);
}
static bool h10_compile_unit(h10_ctx_t *c) {
    if (!h10_parse_cpu(c->opts, &c->cpu_mode, c->diag)) return false;
    c->cur_chunk = -1;
    h10_build_reach(c->unit, &c->reach, false);
    c->mem = (uint16_t *)calloc(H10_MAX_WORDS, sizeof(uint16_t));
    c->is_code = (uint8_t *)calloc(H10_MAX_WORDS, sizeof(uint8_t));
    c->pc = H10_CODE_START;
    emit_page0_core(c);
    c->entry_word = (uint16_t)c->pc; sym_define(c, "__start", c->entry_word, true);
    c->mem[ZP_BOOT_JMP] = h10_z0(H10_OP_B, true, ZP_BOOT_VEC); c->is_code[ZP_BOOT_JMP] = 1u;
    c->mem[ZP_BOOT_VEC] = c->entry_word;
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_SP_INIT));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_SP));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_FP));
    /* Startup .bss zero-clear loop: zero words [__bss_start .. __bss_end) */
    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_IMM16));
    add_fixup(c, (uint16_t)c->pc, "__bss_start", 0, FIX_WORD); emit_data(c, 0);
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_WA));
    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_IMM16));
    add_fixup(c, (uint16_t)c->pc, "__bss_end", 0, FIX_WORD); emit_data(c, 0);
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_WA));
    emit_inst(c, H10_W_KNA); /* skip next if bss_words != 0 */
    uint16_t b_bss_done = (uint16_t)c->pc; emit_inst(c, 0);
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_L,  false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_S,  false, ZP_T0));
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_T0));
    uint16_t lbl_bss = (uint16_t)c->pc;
    emit_inst(c, h10_z0(H10_OP_L,   false, ZP_C_0));
    emit_inst(c, h10_z0(H10_OP_ST,  true,  ZP_WA));
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_WA));
    emit_inst(c, H10_W_NE);
    emit_inst(c, h10_z0(H10_OP_KCT, false, ZP_T0));
    emit_inst(c, h10_cur(H10_OP_B,  false, lbl_bss));
    c->mem[b_bss_done] = h10_cur(H10_OP_B, false, (uint16_t)c->pc);
    /* Call main() and HLT with return value in AC / ZP_RES_LO */
    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_VEC_IMM16));
    add_fixup(c, (uint16_t)c->pc, "main", 0, FIX_WORD); emit_data(c, 0);
    emit_inst(c, h10_z0(H10_OP_ST, false, ZP_CALLT));
    emit_inst(c, h10_z0(H10_OP_BAL, true, ZP_CALLT));
    emit_inst(c, H10_W_HLT);
    for (sgcc_obj_t *g = c->unit->globals; g && !c->diag->has_error; g = g->next) {
        if (g->is_func && g->is_defined && h10_reach_has(&c->reach, g->name)) {
            emit_function(c, g); sgcc_fn_emitted(c->unit, g);
        }
    }
    emit_init_globals(c);
    mark_builtins_from_fixups(c);
    emit_builtins(c);
    emit_needed_runtimes(c);
    emit_bss(c);
    return !c->diag->has_error && resolve_fixups(c);
}
static void h10_ctx_free(h10_ctx_t *c) {
    for (h10_sym_t *s=c->syms; s; ) { h10_sym_t *nx=s->next; free(s->name); free(s); s=nx; }
    for (h10_fixup_t *f=c->fixups; f; ) { h10_fixup_t *nx=f->next; free(f->sym); free(f); f=nx; }
    free(c->reach.names); free(c->sw_tab); free(c->chunks); free(c->mem); free(c->is_code);
}
static bool h10_emit_file(const sgcc_unit_t *u, const sgcc_opts_t *o, const char *p, sgcc_diag_t *d) {
    h10_ctx_t c; memset(&c, 0, sizeof(c)); c.unit=u; c.opts=o; c.diag=d;
    if (!h10_compile_unit(&c)) { h10_ctx_free(&c); return false; }
    uint16_t cnt = (uint16_t)c.pc; size_t tot = 10u + (size_t)cnt * 2u;
    uint8_t *buf = (uint8_t *)malloc(tot);
    buf[0]='H'; buf[1]='1'; buf[2]='0'; buf[3]=1; buf[4]=0; buf[5]=0;
    buf[6]=(uint8_t)(c.entry_word>>8); buf[7]=(uint8_t)(c.entry_word&0xFFu);
    buf[8]=(uint8_t)(cnt>>8); buf[9]=(uint8_t)(cnt&0xFFu);
    for (uint32_t i=0; i<cnt; ++i) { buf[10u+i*2u]=(uint8_t)(c.mem[i]>>8); buf[10u+i*2u+1u]=(uint8_t)(c.mem[i]&0xFFu); }
    FILE *fp = fopen(p, "wb"); bool ok = (fp != NULL);
    if (ok) { ok = (fwrite(buf, 1, tot, fp) == tot); fclose(fp); }
    free(buf); h10_ctx_free(&c); return ok;
}

static void h10_disasm_word(uint16_t addr, uint16_t w, char *out, size_t cap) {
    uint16_t op = (w >> 11) & 0x1Fu;
    static const char *const mops[32] = {
        NULL, "L", "A", "S", "N", "X", "O", "ST",
        "B", "BAL", "KCT", NULL, "SE", NULL, NULL, NULL,
        NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
        "LE", "LD", "AD", "SD", "M", "D", "STE", "STD"
    };
    if (mops[op]) {
        bool ind = (w & 0x0400u) != 0;
        bool cur = (w & 0x0200u) != 0;
        uint16_t off = w & 0x01FFu;
        uint16_t tgt = cur ? (uint16_t)((addr & 0x7E00u) | off) : off;
        snprintf(out, cap, "%-5s %sX\"%04X\"", mops[op], ind ? ",I " : "", tgt);
        return;
    }
    static const char *const sops[8] = {"SRL", "SLL", "SRA", "SLA", "SRDL", "SLDL", "SRDA", "SLDA"};
    if (op >= 0x10u && op <= 0x17u && (w & 0x07F0u) == 0) {
        unsigned n = w & 0x0Fu; if (n == 0) n = 16u;
        snprintf(out, cap, "%-5s %u", sops[op - 0x10u], n);
        return;
    }
    switch (w) {
        case H10_W_NE:    snprintf(out, cap, "NE");     return;
        case H10_W_LCAR:  snprintf(out, cap, "LCAR");   return;
        case H10_W_HLT:   snprintf(out, cap, "HLT");    return;
        case H10_W_KNC:   snprintf(out, cap, "KNC");    return;
        case H10_W_KZC:   snprintf(out, cap, "KZC");    return;
        case H10_W_KZA:   snprintf(out, cap, "KZA");    return;
        case H10_W_KNA:   snprintf(out, cap, "KNA");    return;
        case H10_W_KMA:   snprintf(out, cap, "KMA");    return;
        case H10_W_KPA:   snprintf(out, cap, "KPA");    return;
        case H10_W_KTI:   snprintf(out, cap, "KTI");    return;
        case H10_W_STI:   snprintf(out, cap, "STI");    return;
        case H10_W_RTI_C: snprintf(out, cap, "RTI ,C"); return;
        case H10_W_KTO:   snprintf(out, cap, "KTO");    return;
        case H10_W_WTO:   snprintf(out, cap, "WTO");    return;
        default: break;
    }
    snprintf(out, cap, "DC    X\"%04X\"", w);
}
static bool h10_emit_asm(const sgcc_unit_t *u, const sgcc_opts_t *o, FILE *out, sgcc_diag_t *d) {
    h10_ctx_t c; memset(&c, 0, sizeof(c)); c.unit=u; c.opts=o; c.diag=d;
    if (!h10_compile_unit(&c)) { h10_ctx_free(&c); return false; }
    char line[64];
    fprintf(out, "; Generated by sgcc --target=hitac10 (--cpu=%s)\n", c.cpu_mode==H10_CPU_BASIC?"basic":"ext");
    fprintf(out, "        ORG   X\"0000\"\n");
    for (uint32_t a=0; a<c.zp_pc; ++a) {
        if (c.is_code[a]) h10_disasm_word((uint16_t)a, c.mem[a], line, sizeof(line));
        else              snprintf(line, sizeof(line), "DC    X\"%04X\"", c.mem[a]);
        fprintf(out, "        %-24s ; %04X: %04X\n", line, (unsigned)a, c.mem[a]);
    }
    fprintf(out, "\n        ORG   X\"%04X\"\n", (unsigned)H10_CODE_START);
    for (uint32_t a=H10_CODE_START; a<c.pc; ++a) {
        for (const h10_sym_t *s=c.syms; s; s=s->next) if (s->word_addr==(uint16_t)a) fprintf(out, "; <%s>\n", s->name);
        if (c.is_code[a]) h10_disasm_word((uint16_t)a, c.mem[a], line, sizeof(line));
        else              snprintf(line, sizeof(line), "DC    X\"%04X\"", c.mem[a]);
        fprintf(out, "        %-24s ; %04X: %04X\n", line, (unsigned)a, c.mem[a]);
    }
    fprintf(out, "        END   X\"%04X\"\n", (unsigned)c.entry_word);
    h10_ctx_free(&c); return true;
}
static const char *const k_hitac10_predefs[] = {
    "__SGCC_HITAC10__=1", "__HITAC10__=1", "__BIG_ENDIAN__=1",
    "__SIZEOF_SHORT__=2", "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4",
    "__SIZEOF_POINTER__=2", "__CHAR_UNSIGNED__=1", NULL
};
/* Step 6a: ELF32 relocatable object emission (-c) and linker support exports */
static bool h10_is_internal_label(const char *nm) {
    if (!nm || !*nm) return true;
    return nm[0] == '.' ||
           strncmp(nm, "__L", 3) == 0 ||
           strncmp(nm, "__UL", 4) == 0 ||
           strncmp(nm, "__epi_", 6) == 0;
}

static bool h10_build_object(const sgcc_unit_t *u, const sgcc_opts_t *o,
                             uint8_t **out_data, uint32_t *out_len, sgcc_diag_t *d) {
    if (!out_data || !out_len) return false;
    *out_data = NULL; *out_len = 0;

    h10_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.unit = u; c.opts = o; c.diag = d;
    c.object_mode = true;
    c.cur_chunk = -1;
    if (!h10_parse_cpu(o, &c.cpu_mode, d)) return false;

    h10_build_reach(u, &c.reach, true);
    c.mem = (uint16_t *)calloc(H10_MAX_WORDS, sizeof(uint16_t));
    c.is_code = (uint8_t *)calloc(H10_MAX_WORDS, sizeof(uint8_t));
    c.pc = 0u;

    /* Emit reachable defined functions into .text (or __attribute__((section(...)))) */
    for (sgcc_obj_t *g = u->globals; g && !d->has_error; g = g->next) {
        if (g->is_func && g->is_defined && h10_reach_has(&c.reach, g->name)) {
            uint32_t sw = c.pc;
            const char *sname = (g->section && g->section[0]) ? g->section : ".text";
            int ch = h10_chunk_begin(&c, sname, false, sw);
            emit_function(&c, g);
            h10_chunk_end(&c, ch, c.pc - sw);
            sgcc_fn_emitted(u, g);
        }
    }
    emit_init_globals(&c);
    emit_bss(&c);

    if (d->has_error) { h10_ctx_free(&c); return false; }

    uint32_t eflags = (c.cpu_mode == H10_CPU_BASIC) ? SGCC_ELF_H10_CPU_BASIC : 0u;
    sgcc_elf_module_t *m = sgcc_elf_module_new(SGCC_ELF_MACHINE_HITAC10, eflags, true, d);
    if (!m) { h10_ctx_free(&c); return false; }

    int nch = c.n_chunks;
    int *csec = (int *)calloc((size_t)(nch > 0 ? nch : 1), sizeof(int));
    uint32_t *coff = (uint32_t *)calloc((size_t)(nch > 0 ? nch : 1), sizeof(uint32_t));
    bool ok = true;

    for (int i = 0; i < nch && ok; ++i) {
        const h10_chunk_t *ck = &c.chunks[i];
        int sec = sgcc_elf_module_add_section(m, ck->sec_name, 2u, ck->is_bss, d);
        if (sec < 0) { ok = false; break; }
        uint32_t bsz = ck->nwords * 2u;
        uint8_t *tmp = NULL;
        if (!ck->is_bss && bsz > 0u) {
            tmp = (uint8_t *)malloc(bsz);
            for (uint32_t w = 0; w < ck->nwords; ++w) {
                uint16_t v = c.mem[ck->start_word + w];
                tmp[w * 2u]      = (uint8_t)(v >> 8);
                tmp[w * 2u + 1u] = (uint8_t)(v & 0xFFu);
            }
        }
        uint32_t off = sgcc_elf_module_reserve(m, sec, bsz, 2u, ck->is_bss ? NULL : tmp, d);
        free(tmp);
        if (d->has_error) { ok = false; break; }
        csec[i] = sec;
        coff[i] = off;
    }

    for (const h10_sym_t *s = c.syms; s && ok; s = s->next) {
        if (s->chunk < 0 || s->chunk >= nch || !s->name || !*s->name) continue;
        int sec = csec[s->chunk];
        uint32_t val = coff[s->chunk] + s->chunk_word_off * 2u;
        int bind = SGCC_ELFB_LOCAL;
        int type = SGCC_ELFT_NOTYPE;
        uint32_t sz = 0u;
        const sgcc_obj_t *g = h10_find_defined_obj(u, s->name);
        if (sgcc_is_shared_var(s->name) && g == NULL) {
            bind = SGCC_ELFB_WEAK;
            type = SGCC_ELFT_OBJECT;
        } else if (h10_is_internal_label(s->name)) {
            bind = SGCC_ELFB_LOCAL;
            type = s->is_func ? SGCC_ELFT_NOTYPE : SGCC_ELFT_OBJECT;
            if (!s->is_func && g && g->ty && g->ty->size > 0) sz = (uint32_t)g->ty->size;
        } else if (g && g->is_func && g->is_defined) {
            bind = g->is_static ? SGCC_ELFB_LOCAL : SGCC_ELFB_GLOBAL;
            type = SGCC_ELFT_FUNC;
            sz = c.chunks[s->chunk].nwords * 2u;
        } else if (g && !g->is_func && !g->is_extern) {
            bind = g->is_static ? SGCC_ELFB_LOCAL : SGCC_ELFB_GLOBAL;
            type = SGCC_ELFT_OBJECT;
            sz = (g->ty && g->ty->size > 0) ? (uint32_t)g->ty->size : (c.chunks[s->chunk].nwords * 2u);
        } else {
            bind = SGCC_ELFB_LOCAL;
            type = s->is_func ? SGCC_ELFT_FUNC : SGCC_ELFT_NOTYPE;
        }
        if (!sgcc_elf_module_add_symbol(m, s->name, sec, val, sz, bind, type, d)) ok = false;
    }

    for (const h10_fixup_t *f = c.fixups; f && ok; f = f->next) {
        if (f->chunk < 0 || f->chunk >= nch) {
            h10_err(d, 0, "hitac10: internal object relocation outside section");
            ok = false; break;
        }
        uint32_t rtype = (f->kind == FIX_WORD) ? SGCC_ELF_R_H10_WORD16
                       : (f->kind == FIX_BYTE) ? SGCC_ELF_R_H10_BYTE16
                       : SGCC_ELF_R_H10_AUTO16;
        uint32_t off = coff[f->chunk] + f->chunk_word_off * 2u;
        if (!sgcc_elf_module_add_reloc(m, csec[f->chunk], off, rtype, f->sym, f->addend, d)) ok = false;
    }

    uint8_t *buf = NULL;
    uint32_t blen = 0u;
    if (ok) ok = sgcc_elf_module_write(m, &buf, &blen, d);
    sgcc_elf_module_free(m);
    free(csec);
    free(coff);
    h10_ctx_free(&c);
    if (!ok) { free(buf); return false; }
    *out_data = buf;
    *out_len = blen;
    return true;
}

static bool h10_hook_is_builtin(const char *name) {
    return is_builtin_name(name);
}

static void h10_hook_disasm_word(uint16_t addr, uint16_t w, char *out, size_t cap) {
    h10_disasm_word(addr, w, out, cap);
}

static bool h10_hook_link_support(bool cpu_basic, uint32_t rt_vec_mask,
                           const char *const *builtins, int n_builtins,
                           uint16_t *mem32k, uint8_t *is_code32k,
                           uint32_t *pc_word_inout,
                           sgcc_h10_rt_sym_t *out_syms, int max_syms,
                           int *n_out_syms, sgcc_diag_t *diag) {
    if (!mem32k || !is_code32k || !pc_word_inout || !diag) return false;
    h10_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.diag = diag;
    c.cpu_mode = cpu_basic ? H10_CPU_BASIC : H10_CPU_EXT;
    c.mem = mem32k;
    c.is_code = is_code32k;
    c.pc = *pc_word_inout;
    c.cur_chunk = -1;

    emit_page0_core(&c);

    for (int i = 0; i < n_builtins; ++i) {
        if (builtins && builtins[i]) mark_builtin(&c, builtins[i]);
    }
    if (rt_vec_mask & (1u << (ZP_VEC_SHL16  - ZP_VEC_SHL16))) c.need_shl16  = true;
    if (rt_vec_mask & (1u << (ZP_VEC_SHR16U - ZP_VEC_SHL16))) c.need_shr16u = true;
    if (rt_vec_mask & (1u << (ZP_VEC_SHR16S - ZP_VEC_SHL16))) c.need_shr16s = true;
    if (rt_vec_mask & (1u << (ZP_VEC_MUL16  - ZP_VEC_SHL16))) c.need_mul16  = true;
    if (rt_vec_mask & (1u << (ZP_VEC_UDIV16 - ZP_VEC_SHL16))) c.need_udiv16 = true;
    if (rt_vec_mask & (1u << (ZP_VEC_SDIV16 - ZP_VEC_SHL16))) c.need_sdiv16 = true;
    if (rt_vec_mask & (1u << (ZP_VEC_ADD32  - ZP_VEC_SHL16))) c.need_add32  = true;
    if (rt_vec_mask & (1u << (ZP_VEC_SUB32  - ZP_VEC_SHL16))) c.need_sub32  = true;
    if (rt_vec_mask & (1u << (ZP_VEC_NEG32  - ZP_VEC_SHL16))) c.need_neg32  = true;
    if (rt_vec_mask & (1u << (ZP_VEC_SHL32  - ZP_VEC_SHL16))) c.need_shl32  = true;
    if (rt_vec_mask & (1u << (ZP_VEC_SHR32U - ZP_VEC_SHL16))) c.need_shr32u = true;
    if (rt_vec_mask & (1u << (ZP_VEC_SHR32S - ZP_VEC_SHL16))) c.need_shr32s = true;
    if (rt_vec_mask & (1u << (ZP_VEC_MUL32  - ZP_VEC_SHL16))) c.need_mul32  = true;
    if (rt_vec_mask & (1u << (ZP_VEC_UDIV32 - ZP_VEC_SHL16))) c.need_udiv32 = true;
    if (rt_vec_mask & (1u << (ZP_VEC_SDIV32 - ZP_VEC_SHL16))) c.need_sdiv32 = true;
    if (rt_vec_mask & (1u << (ZP_VEC_LT32U  - ZP_VEC_SHL16))) c.need_lt32u  = true;
    if (rt_vec_mask & (1u << (ZP_VEC_LE32U  - ZP_VEC_SHL16))) c.need_le32u  = true;
    if (rt_vec_mask & (1u << (ZP_VEC_LT32S  - ZP_VEC_SHL16))) c.need_lt32s  = true;
    if (rt_vec_mask & (1u << (ZP_VEC_LE32S  - ZP_VEC_SHL16))) c.need_le32s  = true;
    if (rt_vec_mask & (1u << (ZP_VEC_MEMCPY - ZP_VEC_SHL16))) c.need_memcpy = true;

    emit_builtins(&c);
    emit_needed_runtimes(&c);

    int nout = 0;
    for (int i = 0; i < n_builtins && !diag->has_error; ++i) {
        if (!builtins || !builtins[i]) continue;
        const h10_sym_t *s = sym_find(&c, builtins[i]);
        if (s && out_syms && nout < max_syms) {
            out_syms[nout].name = builtins[i];
            out_syms[nout].word_addr = s->word_addr;
            nout++;
        }
    }
    if (n_out_syms) *n_out_syms = nout;
    *pc_word_inout = c.pc;

    /* Detach caller-owned buffers before freeing ctx metadata */
    c.mem = NULL;
    c.is_code = NULL;
    bool ok = !diag->has_error;
    h10_ctx_free(&c);
    return ok;
}

const sgcc_h10_link_hooks_t g_sgcc_h10_link_hooks = {
    .is_builtin = h10_hook_is_builtin,
    .link_support = h10_hook_link_support,
    .disasm_word = h10_hook_disasm_word,
};

const sgcc_target_t g_sgcc_target_hitac10 = {
    .name = "hitac10",
    .desc = "Hitachi HITAC 10 (16-bit 32KW/64KB, big-endian H10X; --cpu=ext|basic)",
    .ptr_size = 2, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = false, .char_is_unsigned = true,
    .out_ext = ".bin", .predef_macros = k_hitac10_predefs,
    .emit_file = h10_emit_file, .emit_asm = h10_emit_asm, .build_object = h10_build_object,
};
