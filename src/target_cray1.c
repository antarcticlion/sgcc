// target_cray1.c — Native Cray-1 (64-bit LP64 big-endian) backend & stdlib runtime for sgcc
// 2026-12-26 (MIT License)
//
// Translates sgcc's C99 AST (sgcc_unit_t) directly into Cray-1 assembly, links
// crt0 + cray1_rt.asm + on-demand cray1_libc.inc, and assembles via cray1_asm.c
// into a runnable .cry binary (or emits assembly with -S).
#define SGCC_PLAIN_ALLOC
#include "sgcc.h"
#include "cray1_defs.h"
#include "cray1/cray1_rt.inc"
#include "cray1/cray1_libc.inc"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * Cray-1 64-bit Floating-Point Bit Encoder (matches cray1_cpu.c bit-for-bit)
 * Exported because cray1_asm.c (.DOUBLE) also calls double_to_cray1_fp().
 * ============================================================================ */

uint64_t double_to_cray1_fp(double d) {
    uint64_t b = 0;
    memcpy(&b, &d, sizeof(b));
    uint64_t sign = b & (1ULL << 63);
    int e_raw = (int)((b >> 52) & 0x7FFu);
    uint64_t frac = b & 0x000FFFFFFFFFFFFFULL;
    if (e_raw == 0x7FF) {
        if (frac != 0) return 0x7FFF800000000001ULL;
        return sign | 0x7FFFFFFFFFFFFFFFULL;
    }
    if (e_raw == 0 && frac == 0) return sign;
    int exp;
    uint64_t mant53;
    if (e_raw == 0) {
        exp = -1021;
        mant53 = frac;
        while ((mant53 & (1ULL << 52)) == 0) {
            mant53 <<= 1;
            exp--;
        }
    } else {
        exp = e_raw - 1022;
        mant53 = (1ULL << 52) | frac;
    }
    uint64_t mant = (mant53 + 16ULL) >> 5;
    if (mant >= (1ULL << 48)) {
        mant >>= 1;
        exp += 1;
    }
    int cexp = exp + 040000;
    if (cexp <= 0) return sign;
    if (cexp >= 0x7FFF) return sign | 0x7FFFFFFFFFFFFFFFULL;
    return sign | ((uint64_t)cexp << 48) | (mant & 0x0000FFFFFFFFFFFFULL);
}

/* ============================================================================
 * On-Demand Cray-1 Standard Library Injection (sgcc_cray1_prepare)
 * ============================================================================ */

static bool c1_name_has(const sgcc_names_t *ns, const char *s) {
    for (int i = 0; i < ns->n; i++) {
        if (strcmp(ns->names[i], s) == 0) return true;
    }
    return false;
}

static void c1_name_add(sgcc_names_t *ns, const char *s) {
    if (!s || !s[0] || c1_name_has(ns, s)) return;
    if (ns->n >= ns->cap) {
        int nc = ns->cap ? ns->cap * 2 : 32;
        const char **na = (const char **)realloc(ns->names, (size_t)nc * sizeof(*na));
        if (!na) return;
        ns->names = na;
        ns->cap = nc;
    }
    ns->names[ns->n++] = s;
}

static const sgcc_obj_t *c1_find_def_fn(const sgcc_unit_t *u, const char *name) {
    if (!name) return NULL;
    for (const sgcc_obj_t *g = u->globals; g; g = g->next) {
        if (g->is_func && g->is_defined && g->name && strcmp(g->name, name) == 0)
            return g;
    }
    return NULL;
}

static void c1_walk_refs(const sgcc_unit_t *u, const sgcc_node_t *n,
                         sgcc_names_t *reach, sgcc_names_t *need) {
    for (; n; n = n->next) {
        if (n->kind == ND_CALL && n->func_name) {
            if (c1_find_def_fn(u, n->func_name)) c1_name_add(reach, n->func_name);
            else c1_name_add(need, n->func_name);
        }
        if (n->kind == ND_VAR && n->var && !n->var->is_local && n->var->name) {
            if (n->var->is_func) {
                if (c1_find_def_fn(u, n->var->name)) c1_name_add(reach, n->var->name);
                else c1_name_add(need, n->var->name);
            }
        }
        c1_walk_refs(u, n->lhs, reach, need);
        c1_walk_refs(u, n->rhs, reach, need);
        c1_walk_refs(u, n->cond, reach, need);
        c1_walk_refs(u, n->then_br, reach, need);
        c1_walk_refs(u, n->else_br, reach, need);
        c1_walk_refs(u, n->init, reach, need);
        c1_walk_refs(u, n->inc, reach, need);
        c1_walk_refs(u, n->body, reach, need);
        c1_walk_refs(u, n->args, reach, need);
    }
}

/* 足りない関数を libc の写しから読む。足した関数の数が増えなくなったら偽 */
static bool c1_add_libc(sgcc_unit_t *u, const sgcc_opts_t *opts, sgcc_diag_t *diag) {
    sgcc_names_t reach = {0};
    sgcc_names_t need = {0};
    int before = 0, after = 0;
    /* -O0 では、呼ばれない static の関数もそのまま出す */
    const bool all = !opts || opts->opt_level == SGCC_O0;

    if (c1_find_def_fn(u, "main")) c1_name_add(&reach, "main");
    for (const sgcc_obj_t *g = u->globals; g; g = g->next) {
        if (g->is_func && g->is_defined) before++;
        if (g->is_func && g->is_defined && (all || !g->is_static) && g->name) {
            c1_name_add(&reach, g->name);
        }
        if (!g->is_func) {
            for (const sgcc_greloc_t *gr = g->init_relocs; gr; gr = gr->next) {
                if (c1_find_def_fn(u, gr->sym_name)) c1_name_add(&reach, gr->sym_name);
                else c1_name_add(&need, gr->sym_name);
            }
        }
    }

    for (int i = 0; i < reach.n; i++) {
        const sgcc_obj_t *fn = c1_find_def_fn(u, reach.names[i]);
        if (fn && fn->body) c1_walk_refs(u, fn->body, &reach, &need);
    }

    if (need.n > 0) {
        size_t len = strlen(sgcc_cray1_libc_src);
        char *copy = (char *)malloc(len + 1u);
        if (!copy) {
            sgcc_error(diag, NULL, 0, "cray1: out of memory");
        } else {
            memcpy(copy, sgcc_cray1_libc_src, len + 1u);
            /* Use isolated opts so user -I/-D never interfere with runtime libc */
            sgcc_opts_t ropts = {0};
            if (opts) ropts.opt_level = opts->opt_level;
            sgcc_parse_add_source(u, copy, "<cray1-libc>", &need, &ropts, diag);
        }
        for (const sgcc_obj_t *g = u->globals; g; g = g->next) {
            if (g->is_func && g->is_defined) after++;
        }
    }

    free(reach.names);
    free(need.names);
    return after > before;
}

void sgcc_cray1_prepare(sgcc_unit_t *u, const sgcc_opts_t *opts, sgcc_diag_t *diag) {
    if (!u || !u->target || u->target != &g_sgcc_target_cray1) return;
    /* 読んだ libc の中にも、構文解析が足す memset の呼び出し（配列の初期値）がある。
     * -O0 では使わない関数も残るので、呼び先が揃うまで読む */
    while (c1_add_libc(u, opts, diag) && !diag->has_error &&
           (!opts || opts->opt_level == SGCC_O0)) {
    }
}

/* ============================================================================
 * Dynamic String Builder & Codegen State
 * ============================================================================ */

/* 中間のアセンブリは数百 KB になる。1 本の文字列を倍々に伸ばすと、その 2 倍の連続領域が要るので、
 * 小さな塊の列で持ち、アセンブラにもそのまま渡す */
#define C1_CHUNK 16384u
typedef struct {
    cray1_span_t *spans;
    int n, cap;
    size_t tail_cap; /* 最後の塊に書ける大きさ（0 = 書き足せない） */
    bool oom;
} c1_sb_t;

static cray1_span_t *sb_add_span(c1_sb_t *sb, const char *p, size_t n, char *own) {
    if (sb->n >= sb->cap) {
        int nc = sb->cap ? sb->cap * 2 : 16;
        cray1_span_t *ns = (cray1_span_t *)realloc(sb->spans, (size_t)nc * sizeof(*ns));
        if (!ns) { sb->oom = true; return NULL; }
        sb->spans = ns;
        sb->cap = nc;
    }
    cray1_span_t *s = &sb->spans[sb->n++];
    s->p = p; s->n = n; s->own = own;
    sb->tail_cap = 0;
    return s;
}

static void sb_putn(c1_sb_t *sb, const char *s, size_t n) {
    while (s && n > 0 && !sb->oom) {
        cray1_span_t *t = sb->n ? &sb->spans[sb->n - 1] : NULL;
        if (!t || t->n >= sb->tail_cap) {
            char *nb = (char *)malloc(C1_CHUNK);
            if (!nb) { sb->oom = true; return; }
            t = sb_add_span(sb, nb, 0, nb);
            if (!t) { free(nb); return; }
            sb->tail_cap = C1_CHUNK;
        }
        size_t room = sb->tail_cap - t->n, k = n < room ? n : room;
        memcpy(t->own + t->n, s, k);
        t->n += k; s += k; n -= k;
    }
}

/* 消えない文字列（ランタイムの原文）は、写さずに参照だけを足す */
static void sb_ref(c1_sb_t *sb, const char *s) {
    if (!sb->oom) (void)sb_add_span(sb, s, strlen(s), NULL);
}

static void sb_free(c1_sb_t *sb) {
    for (int i = 0; i < sb->n; i++) free(sb->spans[i].own);
    free(sb->spans);
    memset(sb, 0, sizeof *sb);
}

/* src の塊を dst の後ろへ移す（写さない） */
static void sb_move(c1_sb_t *dst, c1_sb_t *src) {
    for (int i = 0; i < src->n && !dst->oom; i++) {
        if (sb_add_span(dst, src->spans[i].p, src->spans[i].n, src->spans[i].own))
            src->spans[i].own = NULL;
    }
    sb_free(src);
}

static void sb_puts(c1_sb_t *sb, const char *s) {
    if (s) sb_putn(sb, s, strlen(s));
}

static void sb_printf(c1_sb_t *sb, const char *fmt, ...) SGCC_PRINTF_ATTR(2, 3);
static void sb_printf(c1_sb_t *sb, const char *fmt, ...) {
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n > 0) sb_putn(sb, tmp, (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1u);
}

typedef struct {
    int id;
    uint64_t bits;
} c1_const_t;

typedef struct {
    const sgcc_node_t *node;
    int lbl;
} c1_swcase_t;

typedef struct {
    const sgcc_unit_t *unit;
    sgcc_diag_t *diag;
    c1_sb_t text;
    c1_sb_t data;

    c1_const_t *consts;
    int nconsts;
    int cap_consts;

    int lbl_id;
    const sgcc_obj_t *cur_fn;
    char cur_fn_lbl[128];
    char ret_label[160];
    int va_start_off;
    bool cur_ret_aggr;

    int break_lbls[64];
    int break_depth;
    int cont_lbls[64];
    int cont_depth;

    c1_swcase_t *sw_cases;
    int n_sw_cases;
    int cap_sw_cases;

    c1_swcase_t *sret_slots;
    int n_sret_slots;
    int cap_sret_slots;

    bool ref_errno;
    bool ref_sig_tbl;
} c1_cg_t;

static int next_lbl(c1_cg_t *cg) { return ++cg->lbl_id; }

static int add_const64(c1_cg_t *cg, uint64_t bits) {
    for (int i = 0; i < cg->nconsts; i++) {
        if (cg->consts[i].bits == bits) return cg->consts[i].id;
    }
    if (cg->nconsts >= cg->cap_consts) {
        int nc = cg->cap_consts ? cg->cap_consts * 2 : 64;
        c1_const_t *na = (c1_const_t *)realloc(cg->consts, (size_t)nc * sizeof(*na));
        if (!na) return 0;
        cg->consts = na;
        cg->cap_consts = nc;
    }
    int id = cg->nconsts;
    cg->consts[id].id = id;
    cg->consts[id].bits = bits;
    cg->nconsts++;
    return id;
}

static void add_sw_case(c1_cg_t *cg, const sgcc_node_t *node, int lbl) {
    if (cg->n_sw_cases >= cg->cap_sw_cases) {
        int nc = cg->cap_sw_cases ? cg->cap_sw_cases * 2 : 32;
        c1_swcase_t *na = (c1_swcase_t *)realloc(cg->sw_cases, (size_t)nc * sizeof(*na));
        if (!na) return;
        cg->sw_cases = na;
        cg->cap_sw_cases = nc;
    }
    cg->sw_cases[cg->n_sw_cases].node = node;
    cg->sw_cases[cg->n_sw_cases].lbl = lbl;
    cg->n_sw_cases++;
}

static int find_sw_case(const c1_cg_t *cg, const sgcc_node_t *node) {
    for (int i = cg->n_sw_cases - 1; i >= 0; i--) {
        if (cg->sw_cases[i].node == node) return cg->sw_cases[i].lbl;
    }
    return -1;
}

static void add_sret_slot(c1_cg_t *cg, const sgcc_node_t *node, int off) {
    if (cg->n_sret_slots >= cg->cap_sret_slots) {
        int nc = cg->cap_sret_slots ? cg->cap_sret_slots * 2 : 16;
        c1_swcase_t *na = (c1_swcase_t *)realloc(cg->sret_slots, (size_t)nc * sizeof(*na));
        if (!na) return;
        cg->sret_slots = na;
        cg->cap_sret_slots = nc;
    }
    cg->sret_slots[cg->n_sret_slots].node = node;
    cg->sret_slots[cg->n_sret_slots].lbl = off;
    cg->n_sret_slots++;
}

static int find_sret_slot(const c1_cg_t *cg, const sgcc_node_t *node) {
    for (int i = 0; i < cg->n_sret_slots; i++) {
        if (cg->sret_slots[i].node == node) return cg->sret_slots[i].lbl;
    }
    return 0;
}

static void collect_sret_calls(c1_cg_t *cg, const sgcc_node_t *n, int *frame_sz) {
    for (; n; n = n->next) {
        if (n->kind == ND_CALL && n->ty &&
            (n->ty->kind == TY_STRUCT || n->ty->kind == TY_UNION || n->ty->kind == TY_COMPLEX) &&
            !n->ret_var) {
            int sz = (n->ty->size > 0) ? ((n->ty->size + 7) & ~7) : 8;
            *frame_sz += sz;
            add_sret_slot(cg, n, -(*frame_sz));
        }
        collect_sret_calls(cg, n->lhs, frame_sz);
        collect_sret_calls(cg, n->rhs, frame_sz);
        collect_sret_calls(cg, n->cond, frame_sz);
        collect_sret_calls(cg, n->then_br, frame_sz);
        collect_sret_calls(cg, n->else_br, frame_sz);
        collect_sret_calls(cg, n->init, frame_sz);
        collect_sret_calls(cg, n->inc, frame_sz);
        collect_sret_calls(cg, n->body, frame_sz);
        collect_sret_calls(cg, n->args, frame_sz);
    }
}

static int align_up8(int v) { return (v + 7) & ~7; }

/* Sanitize sgcc symbol names (e.g. .Lstr_0 -> __sg_Lstr_0) so cray1_asm.c
 * never interprets a leading '.' as an assembler directive. */
static void fmt_sym(const char *name, char *out, size_t cap) {
    if (!name || !name[0]) {
        snprintf(out, cap, "__sg_anon");
        return;
    }
    size_t pos = 0;
    if (name[0] == '.') {
        const char *pfx = "__sg_";
        while (*pfx && pos + 1u < cap) out[pos++] = *pfx++;
        name++;
    }
    for (; *name && pos + 1u < cap; name++) {
        char c = *name;
        if (c == '.' || c == '$' || c == '@') c = '_';
        out[pos++] = c;
    }
    out[pos] = '\0';
}

static bool ty_is_byval_aggr(const sgcc_type_t *t) {
    return t && (t->kind == TY_STRUCT || t->kind == TY_UNION || t->kind == TY_COMPLEX);
}

static bool ty_is_addr_val(const sgcc_type_t *t) {
    return t && (t->kind == TY_ARRAY || t->kind == TY_FUNC ||
                 t->kind == TY_STRUCT || t->kind == TY_UNION || t->kind == TY_COMPLEX);
}

static bool is_sym_func(const sgcc_unit_t *u, const char *name) {
    if (!name) return false;
    if (strcmp(name, "__cray1_syscall") == 0 ||
        strcmp(name, "setjmp") == 0 || strcmp(name, "longjmp") == 0)
        return true;
    for (const sgcc_obj_t *g = u->globals; g; g = g->next) {
        if (g->name && strcmp(g->name, name) == 0) return g->is_func;
    }
    return false;
}

static bool is_sym_defined_data(const sgcc_unit_t *u, const char *name) {
    if (!name) return false;
    for (const sgcc_obj_t *g = u->globals; g; g = g->next) {
        if (!g->is_func && (!g->is_extern || g->is_defined || g->has_init) &&
            g->name && strcmp(g->name, name) == 0)
            return true;
    }
    return false;
}

/* ============================================================================
 * Low-Level Cray-1 Instruction Emission Helpers
 * ============================================================================ */

static void emit_load_s_imm(c1_cg_t *cg, int sreg, uint64_t val) {
    if (val <= 0x3FFFFFULL) {
        sb_printf(&cg->text, "    SMOV S%d, %llu\n", sreg, (unsigned long long)val);
    } else if ((~val) <= 0x3FFFFFULL) {
        sb_printf(&cg->text, "    SNEG S%d, %llu\n", sreg, (unsigned long long)(~val));
    } else {
        int cid = add_const64(cg, val);
        sb_printf(&cg->text, "    SLD  S%d, W(__Lc_%d)\n", sreg, cid);
    }
}

static void emit_load_a_imm(c1_cg_t *cg, int areg, uint32_t val) {
    val &= 0x3FFFFFu;
    if (val <= 63u) {
        sb_printf(&cg->text, "    AIMM A%d, %u\n", areg, val);
    } else {
        sb_printf(&cg->text, "    AMOV A%d, %u\n", areg, val);
    }
}

static void emit_sp_add(c1_cg_t *cg, uint32_t bytes) {
    if (bytes == 0) return;
    emit_load_a_imm(cg, 1, bytes);
    sb_puts(&cg->text, "    AADD A7, A7, A1\n");
}

static void emit_sp_sub(c1_cg_t *cg, uint32_t bytes) {
    if (bytes == 0) return;
    emit_load_a_imm(cg, 1, bytes);
    sb_puts(&cg->text, "    ASUB A7, A7, A1\n");
}

static void emit_mov_s(c1_cg_t *cg, int dst, int src) {
    if (dst == src) return;
    sb_printf(&cg->text, "    SMOV S%d, 0\n    SOR  S%d, S%d, S%d\n", dst, dst, dst, src);
}

static void emit_fp_addr(c1_cg_t *cg, int off) {
    if (off == 0) {
        sb_puts(&cg->text, "    S2A  S0, A6\n");
    } else if (off > 0) {
        emit_load_a_imm(cg, 1, (uint32_t)off);
        sb_puts(&cg->text, "    AADD A2, A6, A1\n");
        sb_puts(&cg->text, "    S2A  S0, A2\n");
    } else {
        emit_load_a_imm(cg, 1, (uint32_t)(-off));
        sb_puts(&cg->text, "    ASUB A2, A6, A1\n");
        sb_puts(&cg->text, "    S2A  S0, A2\n");
    }
}

static void emit_bool_norm_s0(c1_cg_t *cg, const sgcc_type_t *from) {
    int ltrue = next_lbl(cg);
    int lend = next_lbl(cg);
    if (from && sgcc_ty_is_float(from)) {
        sb_puts(&cg->text, "    SMASKR S2, 63\n");
        sb_puts(&cg->text, "    SAND S0, S0, S2\n");
    }
    sb_printf(&cg->text, "    JSN  __L%d\n", ltrue);
    sb_puts(&cg->text, "    SMOV S0, 0\n");
    sb_printf(&cg->text, "    J    __L%d\n", lend);
    sb_printf(&cg->text, "__L%d:\n", ltrue);
    sb_puts(&cg->text, "    SMOV S0, 1\n");
    sb_printf(&cg->text, "__L%d:\n", lend);
}

static void emit_jump_if_zero(c1_cg_t *cg, const sgcc_type_t *ty, int target_lbl) {
    if (ty && sgcc_ty_is_float(ty)) {
        sb_puts(&cg->text, "    SMASKR S2, 63\n");
        sb_puts(&cg->text, "    SAND S0, S0, S2\n");
    }
    sb_printf(&cg->text, "    JSZ  __L%d\n", target_lbl);
}

static void emit_jump_if_nonzero(c1_cg_t *cg, const sgcc_type_t *ty, int target_lbl) {
    if (ty && sgcc_ty_is_float(ty)) {
        sb_puts(&cg->text, "    SMASKR S2, 63\n");
        sb_puts(&cg->text, "    SAND S0, S0, S2\n");
    }
    sb_printf(&cg->text, "    JSN  __L%d\n", target_lbl);
}

static void emit_int_trunc_s0(c1_cg_t *cg, const sgcc_type_t *to) {
    if (!to) return;
    if (to->kind == TY_BOOL) {
        emit_bool_norm_s0(cg, NULL);
        return;
    }
    if (!sgcc_ty_is_int(to)) return;
    if (to->size == 1) {
        sb_puts(&cg->text, "    SMASKR S1, 8\n    SAND S0, S0, S1\n");
        if (!to->is_unsigned) {
            sb_puts(&cg->text, "    SMOV S1, 0x80\n    SXOR S0, S0, S1\n    SSUB S0, S0, S1\n");
        }
    } else if (to->size == 2) {
        sb_puts(&cg->text, "    SMASKR S1, 16\n    SAND S0, S0, S1\n");
        if (!to->is_unsigned) {
            sb_puts(&cg->text, "    SMOV S1, 0x8000\n    SXOR S0, S0, S1\n    SSUB S0, S0, S1\n");
        }
    } else if (to->size == 4) {
        sb_puts(&cg->text, "    SMASKR S1, 32\n    SAND S0, S0, S1\n");
        if (!to->is_unsigned) {
            sb_puts(&cg->text, "    SMOV S1, 1\n    SSHL S1, 31\n    SXOR S0, S0, S1\n    SSUB S0, S0, S1\n");
        }
    }
}

static void emit_cast(c1_cg_t *cg, const sgcc_type_t *from, const sgcc_type_t *to) {
    if (!to || to->kind == TY_VOID || ty_is_byval_aggr(to)) return;
    if (to->kind == TY_BOOL) {
        emit_bool_norm_s0(cg, from);
        return;
    }
    if (sgcc_ty_is_float(to)) {
        if (from && sgcc_ty_is_float(from)) return;
        if (from && (sgcc_ty_is_int(from) || sgcc_ty_is_ptr_like(from))) {
            emit_mov_s(cg, 1, 0);
            sb_puts(&cg->text, from->is_unsigned ? "    R    __u64_to_f64\n"
                                                 : "    R    __i64_to_f64\n");
        }
        return;
    }
    if (sgcc_ty_is_int(to) || sgcc_ty_is_ptr_like(to)) {
        if (from && sgcc_ty_is_float(from)) {
            emit_mov_s(cg, 1, 0);
            sb_puts(&cg->text, to->is_unsigned ? "    R    __f64_to_u64\n"
                                               : "    R    __f64_to_i64\n");
        }
        emit_int_trunc_s0(cg, to);
    }
}

static void emit_load_from_s0(c1_cg_t *cg, const sgcc_type_t *ty) {
    if (!ty || ty_is_addr_val(ty) || ty->kind == TY_VOID) return;
    emit_mov_s(cg, 1, 0);
    if (ty->size == 1) {
        sb_puts(&cg->text, (ty->is_unsigned || ty->kind == TY_BOOL)
                               ? "    R    __load_u8\n" : "    R    __load_s8\n");
    } else if (ty->size == 2) {
        sb_puts(&cg->text, ty->is_unsigned ? "    R    __load_u16\n" : "    R    __load_s16\n");
    } else if (ty->size == 4) {
        sb_puts(&cg->text, ty->is_unsigned ? "    R    __load_u32\n" : "    R    __load_s32\n");
    } else {
        sb_puts(&cg->text, "    R    __load_u64\n");
    }
}

static void emit_store_pop(c1_cg_t *cg, const sgcc_type_t *ty) {
    if (!ty || ty->kind == TY_VOID) {
        sb_puts(&cg->text, "    R    __pop_s1\n");
        return;
    }
    if (ty_is_byval_aggr(ty)) {
        emit_mov_s(cg, 2, 0);
        sb_puts(&cg->text, "    R    __pop_s1\n");
        emit_load_s_imm(cg, 3, (uint64_t)(ty->size > 0 ? ty->size : 8));
        sb_puts(&cg->text, "    R    __memcpy\n");
        return;
    }
    if (ty->kind == TY_BOOL) emit_bool_norm_s0(cg, NULL);
    sb_puts(&cg->text, "    T2S  T02, S0\n");
    emit_mov_s(cg, 2, 0);
    sb_puts(&cg->text, "    R    __pop_s1\n");
    if (ty->size == 1)      sb_puts(&cg->text, "    R    __store_8\n");
    else if (ty->size == 2) sb_puts(&cg->text, "    R    __store_16\n");
    else if (ty->size == 4) sb_puts(&cg->text, "    R    __store_32\n");
    else                    sb_puts(&cg->text, "    R    __store_64\n");
    sb_puts(&cg->text, "    S2T  S0, T02\n");
    emit_int_trunc_s0(cg, ty);
}

/* ============================================================================
 * Expression & Statement Code Generation
 * ============================================================================ */

static void gen_expr(c1_cg_t *cg, const sgcc_node_t *n);
static void gen_stmt(c1_cg_t *cg, const sgcc_node_t *n);

static const sgcc_type_t *call_func_type(const sgcc_node_t *n) {
    if (n->var && n->var->ty && n->var->ty->kind == TY_FUNC) return n->var->ty;
    if (n->lhs && n->lhs->ty) {
        if (n->lhs->ty->kind == TY_FUNC) return n->lhs->ty;
        if (n->lhs->ty->kind == TY_PTR && n->lhs->ty->base && n->lhs->ty->base->kind == TY_FUNC)
            return n->lhs->ty->base;
    }
    return NULL;
}

static void gen_addr(c1_cg_t *cg, const sgcc_node_t *n) {
    if (!n) return;
    switch (n->kind) {
    case ND_VAR:
    case ND_STR: {
        const sgcc_obj_t *v = n->var;
        if (!v) {
            sgcc_error(cg->diag, NULL, n->line, "cray1: null variable in gen_addr");
            return;
        }
        if (v->is_local) {
            emit_fp_addr(cg, v->offset);
        } else {
            if (v->name && strcmp(v->name, "errno") == 0) cg->ref_errno = true;
            if (v->name && strcmp(v->name, "_sgcc_sig_tbl") == 0) cg->ref_sig_tbl = true;
            char lbl[128];
            fmt_sym(v->name, lbl, sizeof(lbl));
            if (v->is_func) {
                sb_printf(&cg->text, "    AMOV A1, P(%s)\n    S2A  S0, A1\n", lbl);
            } else {
                sb_printf(&cg->text, "    AMOV A1, B(%s)\n    S2A  S0, A1\n", lbl);
            }
        }
        return;
    }
    case ND_DEREF:
        gen_expr(cg, n->lhs);
        return;
    case ND_MEMBER:
        gen_addr(cg, n->lhs);
        if (n->member && n->member->offset > 0) {
            emit_load_s_imm(cg, 1, (uint64_t)n->member->offset);
            sb_puts(&cg->text, "    SADD S0, S0, S1\n");
        }
        return;
    case ND_CPART:
        gen_expr(cg, n->lhs);
        if (n->ival != 0) {
            int esz = (n->lhs && n->lhs->ty && n->lhs->ty->base && n->lhs->ty->base->size > 0)
                          ? n->lhs->ty->base->size : 8;
            emit_load_s_imm(cg, 1, (uint64_t)esz);
            sb_puts(&cg->text, "    SADD S0, S0, S1\n");
        }
        return;
    case ND_COMMA:
        gen_expr(cg, n->lhs);
        gen_addr(cg, n->rhs);
        return;
    case ND_CALL:
    case ND_COND:
    case ND_STMT_EXPR:
        if (n->ty && ty_is_byval_aggr(n->ty)) {
            gen_expr(cg, n);
            return;
        }
        break;
    default:
        break;
    }
    sgcc_error(cg->diag, NULL, n->line, "cray1: not an lvalue");
}

static void emit_cmp_result(c1_cg_t *cg, sgcc_node_kind_t op, bool is_fp, bool is_uns) {
    if (is_fp) {
        /* Handle Cray-1 NaN (exp == 0x7FFF && mant != 0xFFFFFFFFFFFF):
         * all ordered comparisons with NaN are false, != is true. */
        int lnan = next_lbl(cg);
        int lchk = next_lbl(cg);
        int ltrue = next_lbl(cg);
        int lend = next_lbl(cg);
        /* Check S1 for NaN, then S2 for NaN using S3/S4/S5 */
        emit_load_s_imm(cg, 4, 0x7FFF000000000000ULL);
        emit_load_s_imm(cg, 5, 0x0000FFFFFFFFFFFFULL);
        /* S1 NaN? */
        sb_puts(&cg->text, "    SAND S3, S1, S4\n    SSUB S0, S3, S4\n");
        int lchk2 = next_lbl(cg);
        sb_printf(&cg->text, "    JSN  __L%d\n", lchk2);
        sb_puts(&cg->text, "    SAND S3, S1, S5\n    SSUB S0, S3, S5\n");
        sb_printf(&cg->text, "    JSN  __L%d\n", lnan);
        /* S2 NaN? */
        sb_printf(&cg->text, "__L%d:\n", lchk2);
        sb_puts(&cg->text, "    SAND S3, S2, S4\n    SSUB S0, S3, S4\n");
        sb_printf(&cg->text, "    JSN  __L%d\n", lchk);
        sb_puts(&cg->text, "    SAND S3, S2, S5\n    SSUB S0, S3, S5\n");
        sb_printf(&cg->text, "    JSZ  __L%d\n", lchk);
        sb_printf(&cg->text, "__L%d:\n", lnan);
        sb_puts(&cg->text, (op == ND_NE) ? "    SMOV S0, 1\n" : "    SMOV S0, 0\n");
        sb_printf(&cg->text, "    J    __L%d\n", lend);

        sb_printf(&cg->text, "__L%d:\n", lchk);
        sb_puts(&cg->text, "    R    __f64_cmp\n");
        if (op == ND_EQ)      sb_printf(&cg->text, "    JSZ  __L%d\n", ltrue);
        else if (op == ND_NE) sb_printf(&cg->text, "    JSN  __L%d\n", ltrue);
        else if (op == ND_LT) sb_printf(&cg->text, "    JSM  __L%d\n", ltrue);
        else { /* ND_LE: S0 <= 0 -> JSM or JSZ */
            sb_printf(&cg->text, "    JSM  __L%d\n    JSZ  __L%d\n", ltrue, ltrue);
        }
        sb_puts(&cg->text, "    SMOV S0, 0\n");
        sb_printf(&cg->text, "    J    __L%d\n", lend);
        sb_printf(&cg->text, "__L%d:\n", ltrue);
        sb_puts(&cg->text, "    SMOV S0, 1\n");
        sb_printf(&cg->text, "__L%d:\n", lend);
        return;
    }

    int ltrue = next_lbl(cg);
    int lend = next_lbl(cg);
    if (op == ND_EQ || op == ND_NE) {
        sb_puts(&cg->text, "    SSUB S0, S1, S2\n");
        sb_printf(&cg->text, (op == ND_EQ) ? "    JSZ  __L%d\n" : "    JSN  __L%d\n", ltrue);
    } else {
        sb_puts(&cg->text, is_uns ? "    R    __ucmp64\n" : "    R    __scmp64\n");
        if (op == ND_LT) {
            sb_printf(&cg->text, "    JSM  __L%d\n", ltrue);
        } else { /* ND_LE */
            sb_printf(&cg->text, "    JSM  __L%d\n    JSZ  __L%d\n", ltrue, ltrue);
        }
    }
    sb_puts(&cg->text, "    SMOV S0, 0\n");
    sb_printf(&cg->text, "    J    __L%d\n", lend);
    sb_printf(&cg->text, "__L%d:\n", ltrue);
    sb_puts(&cg->text, "    SMOV S0, 1\n");
    sb_printf(&cg->text, "__L%d:\n", lend);
}

static void gen_expr(c1_cg_t *cg, const sgcc_node_t *n) {
    if (!n) return;
    switch (n->kind) {
    case ND_NUM:
        if (n->ty && sgcc_ty_is_float(n->ty)) {
            emit_load_s_imm(cg, 0, double_to_cray1_fp(n->fval));
        } else {
            emit_load_s_imm(cg, 0, (uint64_t)n->ival);
        }
        return;

    case ND_STR:
        gen_addr(cg, n);
        return;

    case ND_VAR:
        gen_addr(cg, n);
        emit_load_from_s0(cg, n->ty);
        return;

    case ND_ADDR:
        gen_addr(cg, n->lhs);
        return;

    case ND_DEREF:
        gen_expr(cg, n->lhs);
        emit_load_from_s0(cg, n->ty);
        return;

    case ND_MEMBER:
    case ND_CPART:
        gen_addr(cg, n);
        emit_load_from_s0(cg, n->ty);
        return;

    case ND_ASSIGN:
        if (n->lhs && n->lhs->kind == ND_VAR && n->lhs->ty && !ty_is_byval_aggr(n->lhs->ty)) {
            /* Evaluate RHS first so `vla = __sgcc_alloca(sz)` never shifts SP under a pushed LHS */
            gen_expr(cg, n->rhs);
            emit_cast(cg, n->rhs ? n->rhs->ty : NULL, n->lhs->ty);
            if (n->lhs->ty->kind == TY_BOOL) emit_bool_norm_s0(cg, NULL);
            sb_puts(&cg->text, "    T2S  T02, S0\n");
            gen_addr(cg, n->lhs);
            emit_mov_s(cg, 1, 0);
            sb_puts(&cg->text, "    S2T  S2, T02\n");
            if (n->lhs->ty->size == 1)      sb_puts(&cg->text, "    R    __store_8\n");
            else if (n->lhs->ty->size == 2) sb_puts(&cg->text, "    R    __store_16\n");
            else if (n->lhs->ty->size == 4) sb_puts(&cg->text, "    R    __store_32\n");
            else                            sb_puts(&cg->text, "    R    __store_64\n");
            sb_puts(&cg->text, "    S2T  S0, T02\n");
            emit_int_trunc_s0(cg, n->lhs->ty);
            return;
        }
        gen_addr(cg, n->lhs);
        sb_puts(&cg->text, "    R    __push_s0\n");
        gen_expr(cg, n->rhs);
        if (n->lhs && n->lhs->ty && !ty_is_byval_aggr(n->lhs->ty)) {
            emit_cast(cg, n->rhs ? n->rhs->ty : NULL, n->lhs->ty);
        }
        emit_store_pop(cg, n->lhs ? n->lhs->ty : n->ty);
        return;

    case ND_CAST:
        gen_expr(cg, n->lhs);
        emit_cast(cg, n->lhs ? n->lhs->ty : NULL, n->ty);
        return;

    case ND_NEG:
        gen_expr(cg, n->lhs);
        if (n->ty && sgcc_ty_is_float(n->ty)) {
            emit_load_s_imm(cg, 1, 1ULL << 63);
            sb_puts(&cg->text, "    SXOR S0, S0, S1\n");
        } else {
            sb_puts(&cg->text, "    SMOV S1, 0\n    SSUB S0, S1, S0\n");
            emit_int_trunc_s0(cg, n->ty);
        }
        return;

    case ND_BITNOT:
        gen_expr(cg, n->lhs);
        sb_puts(&cg->text, "    SNEG S1, 0\n    SXOR S0, S0, S1\n");
        emit_int_trunc_s0(cg, n->ty);
        return;

    case ND_LOGNOT: {
        int lzero = next_lbl(cg);
        int lend = next_lbl(cg);
        gen_expr(cg, n->lhs);
        emit_jump_if_zero(cg, n->lhs ? n->lhs->ty : NULL, lzero);
        sb_puts(&cg->text, "    SMOV S0, 0\n");
        sb_printf(&cg->text, "    J    __L%d\n", lend);
        sb_printf(&cg->text, "__L%d:\n", lzero);
        sb_puts(&cg->text, "    SMOV S0, 1\n");
        sb_printf(&cg->text, "__L%d:\n", lend);
        return;
    }

    case ND_LOGAND: {
        int lfalse = next_lbl(cg);
        int lend = next_lbl(cg);
        gen_expr(cg, n->lhs);
        emit_jump_if_zero(cg, n->lhs ? n->lhs->ty : NULL, lfalse);
        gen_expr(cg, n->rhs);
        emit_jump_if_zero(cg, n->rhs ? n->rhs->ty : NULL, lfalse);
        sb_puts(&cg->text, "    SMOV S0, 1\n");
        sb_printf(&cg->text, "    J    __L%d\n", lend);
        sb_printf(&cg->text, "__L%d:\n", lfalse);
        sb_puts(&cg->text, "    SMOV S0, 0\n");
        sb_printf(&cg->text, "__L%d:\n", lend);
        return;
    }

    case ND_LOGOR: {
        int ltrue = next_lbl(cg);
        int lend = next_lbl(cg);
        gen_expr(cg, n->lhs);
        emit_jump_if_nonzero(cg, n->lhs ? n->lhs->ty : NULL, ltrue);
        gen_expr(cg, n->rhs);
        emit_jump_if_nonzero(cg, n->rhs ? n->rhs->ty : NULL, ltrue);
        sb_puts(&cg->text, "    SMOV S0, 0\n");
        sb_printf(&cg->text, "    J    __L%d\n", lend);
        sb_printf(&cg->text, "__L%d:\n", ltrue);
        sb_puts(&cg->text, "    SMOV S0, 1\n");
        sb_printf(&cg->text, "__L%d:\n", lend);
        return;
    }

    case ND_COMMA:
        gen_expr(cg, n->lhs);
        gen_expr(cg, n->rhs);
        return;

    case ND_COND: {
        int lelse = next_lbl(cg);
        int lend = next_lbl(cg);
        gen_expr(cg, n->cond);
        emit_jump_if_zero(cg, n->cond ? n->cond->ty : NULL, lelse);
        gen_expr(cg, n->then_br);
        if (n->ty && n->ty->kind != TY_VOID && !ty_is_byval_aggr(n->ty)) {
            emit_cast(cg, n->then_br ? n->then_br->ty : NULL, n->ty);
        }
        sb_printf(&cg->text, "    J    __L%d\n", lend);
        sb_printf(&cg->text, "__L%d:\n", lelse);
        gen_expr(cg, n->else_br);
        if (n->ty && n->ty->kind != TY_VOID && !ty_is_byval_aggr(n->ty)) {
            emit_cast(cg, n->else_br ? n->else_br->ty : NULL, n->ty);
        }
        sb_printf(&cg->text, "__L%d:\n", lend);
        return;
    }

    case ND_STMT_EXPR:
        for (const sgcc_node_t *s = n->body; s; s = s->next) {
            gen_stmt(cg, s);
        }
        return;

    case ND_ADD:
    case ND_SUB:
    case ND_MUL:
    case ND_DIV:
    case ND_MOD:
    case ND_BITAND:
    case ND_BITOR:
    case ND_BITXOR:
    case ND_SHL:
    case ND_SHR: {
        const sgcc_type_t *ty = n->ty;
        bool is_fp = ty && sgcc_ty_is_float(ty);
        bool is_uns = ty && (ty->is_unsigned || sgcc_ty_is_ptr_like(ty));

        gen_expr(cg, n->lhs);
        if (n->kind != ND_SHL && n->kind != ND_SHR) {
            if (is_fp) emit_cast(cg, n->lhs ? n->lhs->ty : NULL, ty);
            else if (ty && !sgcc_ty_is_ptr_like(ty)) emit_cast(cg, n->lhs ? n->lhs->ty : NULL, ty);
        } else {
            emit_cast(cg, n->lhs ? n->lhs->ty : NULL, ty);
        }
        sb_puts(&cg->text, "    R    __push_s0\n");

        gen_expr(cg, n->rhs);
        if (n->kind != ND_SHL && n->kind != ND_SHR) {
            if (is_fp) emit_cast(cg, n->rhs ? n->rhs->ty : NULL, ty);
            else if (ty && !sgcc_ty_is_ptr_like(ty)) emit_cast(cg, n->rhs ? n->rhs->ty : NULL, ty);
        }
        emit_mov_s(cg, 2, 0);
        sb_puts(&cg->text, "    R    __pop_s1\n");

        if (is_fp) {
            if (n->kind == ND_ADD)      sb_puts(&cg->text, "    SFADD  S0, S1, S2\n");
            else if (n->kind == ND_SUB) sb_puts(&cg->text, "    SFSUB  S0, S1, S2\n");
            else if (n->kind == ND_MUL) sb_puts(&cg->text, "    SFMULR S0, S1, S2\n");
            else if (n->kind == ND_DIV) sb_puts(&cg->text, "    R    __f64_div\n");
            return;
        }

        switch (n->kind) {
        case ND_ADD:
            sb_puts(&cg->text, "    SADD S0, S1, S2\n");
            emit_int_trunc_s0(cg, ty);
            return;
        case ND_SUB:
            sb_puts(&cg->text, "    SSUB S0, S1, S2\n");
            emit_int_trunc_s0(cg, ty);
            return;
        case ND_MUL:
            sb_puts(&cg->text, "    R    __mul64\n");
            emit_int_trunc_s0(cg, ty);
            return;
        case ND_DIV:
            if (is_uns) sb_puts(&cg->text, "    R    __udivmod64\n");
            else        sb_puts(&cg->text, "    R    __sdiv64\n");
            emit_int_trunc_s0(cg, ty);
            return;
        case ND_MOD:
            if (is_uns) {
                sb_puts(&cg->text, "    R    __udivmod64\n");
                emit_mov_s(cg, 0, 1);
            } else {
                sb_puts(&cg->text, "    R    __smod64\n");
            }
            emit_int_trunc_s0(cg, ty);
            return;
        case ND_BITAND:
            sb_puts(&cg->text, "    SAND S0, S1, S2\n");
            emit_int_trunc_s0(cg, ty);
            return;
        case ND_BITOR:
            sb_puts(&cg->text, "    SOR  S0, S1, S2\n");
            emit_int_trunc_s0(cg, ty);
            return;
        case ND_BITXOR:
            sb_puts(&cg->text, "    SXOR S0, S1, S2\n");
            emit_int_trunc_s0(cg, ty);
            return;
        case ND_SHL:
            sb_puts(&cg->text, "    A2S  A2, S2\n    SVSHL S0, S1, A2\n");
            emit_int_trunc_s0(cg, ty);
            return;
        case ND_SHR:
            if (is_uns) {
                sb_puts(&cg->text, "    A2S  A2, S2\n    SVSHR S0, S1, A2\n");
            } else {
                sb_puts(&cg->text, "    R    __ashr64\n");
            }
            emit_int_trunc_s0(cg, ty);
            return;
        default:
            return;
        }
    }

    case ND_EQ:
    case ND_NE:
    case ND_LT:
    case ND_LE: {
        const sgcc_type_t *lt = n->lhs ? n->lhs->ty : NULL;
        const sgcc_type_t *rt = n->rhs ? n->rhs->ty : NULL;
        bool is_fp = (lt && sgcc_ty_is_float(lt)) || (rt && sgcc_ty_is_float(rt));
        bool is_ptr = (lt && sgcc_ty_is_ptr_like(lt)) || (rt && sgcc_ty_is_ptr_like(rt));
        bool is_uns = false;
        const sgcc_type_t *cty = NULL;
        if (is_fp) {
            cty = (lt && sgcc_ty_is_float(lt)) ? lt : rt;
        } else if (is_ptr) {
            is_uns = true;
        } else {
            int lsz = (lt && lt->size >= 4) ? lt->size : 4;
            int rsz = (rt && rt->size >= 4) ? rt->size : 4;
            if (lsz != rsz) {
                cty = (lsz > rsz) ? lt : rt;
                is_uns = cty && cty->is_unsigned;
            } else {
                is_uns = (lt && lt->size >= 4 && lt->is_unsigned) ||
                         (rt && rt->size >= 4 && rt->is_unsigned);
            }
        }

        gen_expr(cg, n->lhs);
        if (is_fp) {
            emit_cast(cg, lt, cty);
        } else if (is_ptr) {
            if (lt && !sgcc_ty_is_ptr_like(lt) && lt->size < 8 && lt->is_unsigned) {
                /* already zero-extended */
            }
        } else if (cty) {
            emit_cast(cg, lt, cty);
        } else if (is_uns && lt && lt->size == 4 && !lt->is_unsigned) {
            sb_puts(&cg->text, "    SMASKR S3, 32\n    SAND S0, S0, S3\n");
        }
        sb_puts(&cg->text, "    R    __push_s0\n");

        gen_expr(cg, n->rhs);
        if (is_fp) {
            emit_cast(cg, rt, cty);
        } else if (!is_ptr && cty) {
            emit_cast(cg, rt, cty);
        } else if (!is_ptr && is_uns && rt && rt->size == 4 && !rt->is_unsigned) {
            sb_puts(&cg->text, "    SMASKR S3, 32\n    SAND S0, S0, S3\n");
        }
        emit_mov_s(cg, 2, 0);
        sb_puts(&cg->text, "    R    __pop_s1\n");

        emit_cmp_result(cg, n->kind, is_fp, is_uns);
        return;
    }

    case ND_CALL: {
        bool indirect = (n->func_name == NULL);
        if (!indirect && strcmp(n->func_name, "__sgcc_va_start") == 0) {
            emit_fp_addr(cg, cg->va_start_off);
            return;
        }
        if (!indirect && strcmp(n->func_name, "__sgcc_alloca") == 0) {
            gen_expr(cg, n->args);
            sb_puts(&cg->text, "    SMOV S1, 7\n    SADD S0, S0, S1\n"
                               "    SNEG S1, 7\n    SAND S0, S0, S1\n"
                               "    A2S  A1, S0\n    ASUB A7, A7, A1\n"
                               "    S2A  S0, A7\n");
            return;
        }

        const sgcc_type_t *fty = call_func_type(n);
        bool ret_aggr = ty_is_byval_aggr(n->ty);
        int sret_off = 0;
        if (ret_aggr) {
            sret_off = n->ret_var ? n->ret_var->offset : find_sret_slot(cg, n);
            if (sret_off == 0) {
                sgcc_error(cg->diag, NULL, n->line, "cray1: missing hidden return storage");
                return;
            }
        }

        if (indirect) {
            gen_expr(cg, n->lhs);
            sb_puts(&cg->text, "    R    __push_s0\n");
        }

        const sgcc_node_t *argv[32];
        int argc = 0;
        for (const sgcc_node_t *a = n->args; a && argc < 32; a = a->next) {
            argv[argc++] = a;
        }

        uint32_t arg_bytes = 0;
        for (int i = argc - 1; i >= 0; i--) {
            const sgcc_node_t *a = argv[i];
            gen_expr(cg, a);
            const sgcc_type_t *dst_ty = NULL;
            if (fty && i < fty->n_params && fty->param_tys[i]) {
                dst_ty = fty->param_tys[i];
            }
            if (dst_ty && !ty_is_byval_aggr(dst_ty) && dst_ty->kind != TY_ARRAY) {
                emit_cast(cg, a->ty, dst_ty);
            }
            sb_puts(&cg->text, "    R    __push_s0\n");
            arg_bytes += 8u;
        }

        if (ret_aggr) {
            emit_fp_addr(cg, sret_off);
            sb_puts(&cg->text, "    R    __push_s0\n");
            arg_bytes += 8u;
        }

        if (!indirect) {
            char flbl[128];
            fmt_sym(n->func_name, flbl, sizeof(flbl));
            sb_printf(&cg->text, "    R    %s\n", flbl);
        } else {
            sb_puts(&cg->text, "    S2A  S1, A7\n");
            if (arg_bytes > 0) {
                emit_load_s_imm(cg, 2, (uint64_t)arg_bytes);
                sb_puts(&cg->text, "    SADD S1, S1, S2\n");
            }
            sb_puts(&cg->text, "    R    __load_u64\n");
            sb_puts(&cg->text, "    R    __call_indirect\n");
        }

        emit_sp_add(cg, arg_bytes + (indirect ? 8u : 0u));
        if (ret_aggr) emit_fp_addr(cg, sret_off);
        return;
    }

    default:
        sgcc_error(cg->diag, NULL, n->line, "cray1: unsupported expression node %d", (int)n->kind);
        return;
    }
}

static void gen_stmt(c1_cg_t *cg, const sgcc_node_t *n) {
    if (!n) return;
    switch (n->kind) {
    case ND_EXPR_STMT:
        gen_expr(cg, n->lhs);
        return;

    case ND_BLOCK:
        for (const sgcc_node_t *s = n->body; s; s = s->next) {
            gen_stmt(cg, s);
        }
        return;

    case ND_IF: {
        int lelse = next_lbl(cg);
        int lend = next_lbl(cg);
        gen_expr(cg, n->cond);
        emit_jump_if_zero(cg, n->cond ? n->cond->ty : NULL, n->else_br ? lelse : lend);
        gen_stmt(cg, n->then_br);
        if (n->else_br) {
            sb_printf(&cg->text, "    J    __L%d\n", lend);
            sb_printf(&cg->text, "__L%d:\n", lelse);
            gen_stmt(cg, n->else_br);
        }
        sb_printf(&cg->text, "__L%d:\n", lend);
        return;
    }

    case ND_WHILE: {
        int lcond = next_lbl(cg);
        int lend = next_lbl(cg);
        cg->cont_lbls[cg->cont_depth++] = lcond;
        cg->break_lbls[cg->break_depth++] = lend;
        sb_printf(&cg->text, "__L%d:\n", lcond);
        gen_expr(cg, n->cond);
        emit_jump_if_zero(cg, n->cond ? n->cond->ty : NULL, lend);
        gen_stmt(cg, n->then_br);
        sb_printf(&cg->text, "    J    __L%d\n", lcond);
        sb_printf(&cg->text, "__L%d:\n", lend);
        cg->cont_depth--;
        cg->break_depth--;
        return;
    }

    case ND_DO: {
        int ltop = next_lbl(cg);
        int lcond = next_lbl(cg);
        int lend = next_lbl(cg);
        cg->cont_lbls[cg->cont_depth++] = lcond;
        cg->break_lbls[cg->break_depth++] = lend;
        sb_printf(&cg->text, "__L%d:\n", ltop);
        gen_stmt(cg, n->then_br);
        sb_printf(&cg->text, "__L%d:\n", lcond);
        gen_expr(cg, n->cond);
        emit_jump_if_nonzero(cg, n->cond ? n->cond->ty : NULL, ltop);
        sb_printf(&cg->text, "__L%d:\n", lend);
        cg->cont_depth--;
        cg->break_depth--;
        return;
    }

    case ND_FOR: {
        int lcond = next_lbl(cg);
        int linc = next_lbl(cg);
        int lend = next_lbl(cg);
        if (n->init) gen_stmt(cg, n->init);
        cg->cont_lbls[cg->cont_depth++] = linc;
        cg->break_lbls[cg->break_depth++] = lend;
        sb_printf(&cg->text, "__L%d:\n", lcond);
        if (n->cond) {
            gen_expr(cg, n->cond);
            emit_jump_if_zero(cg, n->cond ? n->cond->ty : NULL, lend);
        }
        gen_stmt(cg, n->then_br);
        sb_printf(&cg->text, "__L%d:\n", linc);
        if (n->inc) gen_expr(cg, n->inc);
        sb_printf(&cg->text, "    J    __L%d\n", lcond);
        sb_printf(&cg->text, "__L%d:\n", lend);
        cg->cont_depth--;
        cg->break_depth--;
        return;
    }

    case ND_SWITCH: {
        int lend = next_lbl(cg);
        int saved_sw = cg->n_sw_cases;
        gen_expr(cg, n->cond);
        sb_puts(&cg->text, "    T2S  T05, S0\n");

        for (const sgcc_node_t *cs = n->case_next; cs; cs = cs->case_next) {
            int cl = next_lbl(cg);
            add_sw_case(cg, cs, cl);
            emit_load_s_imm(cg, 2, (uint64_t)cs->ival);
            sb_puts(&cg->text, "    S2T  S1, T05\n    SSUB S0, S1, S2\n");
            sb_printf(&cg->text, "    JSZ  __L%d\n", cl);
        }
        int def_lbl = n->default_case ? next_lbl(cg) : lend;
        if (n->default_case) add_sw_case(cg, n->default_case, def_lbl);
        sb_printf(&cg->text, "    J    __L%d\n", def_lbl);

        cg->break_lbls[cg->break_depth++] = lend;
        gen_stmt(cg, n->then_br);
        cg->break_depth--;
        sb_printf(&cg->text, "__L%d:\n", lend);
        cg->n_sw_cases = saved_sw;
        return;
    }

    case ND_CASE:
    case ND_DEFAULT: {
        int cl = find_sw_case(cg, n);
        if (cl > 0) sb_printf(&cg->text, "__L%d:\n", cl);
        gen_stmt(cg, n->lhs);
        return;
    }

    case ND_BREAK:
        if (cg->break_depth > 0) {
            sb_printf(&cg->text, "    J    __L%d\n", cg->break_lbls[cg->break_depth - 1]);
        }
        return;

    case ND_CONTINUE:
        if (cg->cont_depth > 0) {
            sb_printf(&cg->text, "    J    __L%d\n", cg->cont_lbls[cg->cont_depth - 1]);
        }
        return;

    case ND_GOTO:
        if (n->label_name) {
            char gl[128];
            fmt_sym(n->label_name, gl, sizeof(gl));
            sb_printf(&cg->text, "    J    __Lg_%s_%s\n", cg->cur_fn_lbl, gl);
        }
        return;

    case ND_LABEL:
        if (n->label_name) {
            char gl[128];
            fmt_sym(n->label_name, gl, sizeof(gl));
            sb_printf(&cg->text, "__Lg_%s_%s:\n", cg->cur_fn_lbl, gl);
        }
        gen_stmt(cg, n->lhs);
        return;

    case ND_RETURN:
        if (n->lhs) {
            const sgcc_type_t *rty = (cg->cur_fn && cg->cur_fn->ty) ? cg->cur_fn->ty->ret_ty : NULL;
            if (cg->cur_ret_aggr && rty) {
                gen_expr(cg, n->lhs);
                sb_puts(&cg->text, "    R    __push_s0\n");
                emit_fp_addr(cg, 16);
                emit_mov_s(cg, 1, 0);
                sb_puts(&cg->text, "    R    __load_u64\n");
                emit_mov_s(cg, 1, 0);
                sb_puts(&cg->text, "    R    __pop_s2\n");
                emit_load_s_imm(cg, 3, (uint64_t)(rty->size > 0 ? rty->size : 8));
                sb_puts(&cg->text, "    R    __memcpy\n");
            } else {
                gen_expr(cg, n->lhs);
                emit_cast(cg, n->lhs->ty, rty);
            }
        } else {
            sb_puts(&cg->text, "    SMOV S0, 0\n");
        }
        sb_printf(&cg->text, "    J    %s\n", cg->ret_label);
        return;

    case ND_ASM:
        if (n->asm_text) {
            sb_puts(&cg->text, n->asm_text);
            sb_puts(&cg->text, "\n");
        }
        return;

    default:
        gen_expr(cg, n);
        return;
    }
}

/* ============================================================================
 * Function & Global Emission
 * ============================================================================ */

static bool obj_in_list(const sgcc_obj_t *list, const sgcc_obj_t *target) {
    for (const sgcc_obj_t *p = list; p; p = p->next) {
        if (p == target) return true;
    }
    return false;
}

static void gen_function(c1_cg_t *cg, sgcc_obj_t *fn) {
    cg->cur_fn = fn;
    fmt_sym(fn->name, cg->cur_fn_lbl, sizeof(cg->cur_fn_lbl));
    snprintf(cg->ret_label, sizeof(cg->ret_label), "__Lret_%s", cg->cur_fn_lbl);
    cg->break_depth = 0;
    cg->cont_depth = 0;
    cg->n_sw_cases = 0;
    cg->n_sret_slots = 0;

    const sgcc_type_t *rty = fn->ty ? fn->ty->ret_ty : NULL;
    cg->cur_ret_aggr = ty_is_byval_aggr(rty);

    /* Collect params in declaration order (fn->params is stored in reverse) */
    sgcc_obj_t *params[64];
    int nparams = 0;
    for (sgcc_obj_t *p = fn->params; p && nparams < 64; p = p->next) {
        params[nparams++] = p;
    }
    for (int i = 0; i < nparams / 2; i++) {
        sgcc_obj_t *t = params[i];
        params[i] = params[nparams - 1 - i];
        params[nparams - 1 - i] = t;
    }

    int arg_off = 16 + (cg->cur_ret_aggr ? 8 : 0);
    int frame_sz = 0;

    /* Assign incoming parameter offsets; aggregate params get private local copies */
    int aggr_src_off[64];
    bool aggr_copy[64];
    for (int i = 0; i < nparams; i++) {
        sgcc_obj_t *p = params[i];
        aggr_copy[i] = false;
        aggr_src_off[i] = arg_off;
        if (p->ty && ty_is_byval_aggr(p->ty)) {
            int sz = align_up8(p->ty->size > 0 ? p->ty->size : 8);
            frame_sz += sz;
            p->offset = -frame_sz;
            aggr_copy[i] = true;
        } else if (p->ty && p->ty->kind == TY_ARRAY) {
            p->offset = arg_off;
        } else {
            int sz = (p->ty && p->ty->size > 0) ? p->ty->size : 8;
            p->offset = arg_off + ((sz < 8) ? (8 - sz) : 0);
        }
        arg_off += 8;
    }
    cg->va_start_off = arg_off;

    /* Assign local variable offsets (negative from FP, 8-byte aligned) */
    for (sgcc_obj_t *l = fn->locals; l; l = l->next) {
        if (obj_in_list(fn->params, l)) continue;
        int sz = (l->ty && l->ty->size > 0) ? l->ty->size : 8;
        frame_sz += align_up8(sz);
        l->offset = -frame_sz;
    }
    collect_sret_calls(cg, fn->body, &frame_sz);
    frame_sz = align_up8(frame_sz);

    sb_puts(&cg->text, ".ALIGN\n");
    sb_printf(&cg->text, "%s:\n", cg->cur_fn_lbl);

    /* Prologue: save B00, push old FP & B00, set FP = SP, allocate frame */
    sb_puts(&cg->text, "    A2B  A2, B00\n"
                       "    S2A  S2, A2\n"
                       "    T2S  T00, S2\n");
    emit_sp_sub(cg, 16u);
    sb_puts(&cg->text, "    S2A  S1, A7\n"
                       "    S2A  S2, A6\n"
                       "    R    __store_64\n"
                       "    S2A  S1, A7\n"
                       "    SMOV S3, 8\n"
                       "    SADD S1, S1, S3\n"
                       "    S2T  S2, T00\n"
                       "    R    __store_64\n"
                       "    AADD A6, A7, A0\n");

    if (frame_sz > 0) emit_sp_sub(cg, (uint32_t)frame_sz);

    /* Materialize private copies of by-value aggregate parameters */
    for (int i = 0; i < nparams; i++) {
        if (!aggr_copy[i]) continue;
        emit_fp_addr(cg, aggr_src_off[i]);
        emit_mov_s(cg, 1, 0);
        sb_puts(&cg->text, "    R    __load_u64\n");
        emit_mov_s(cg, 2, 0);
        emit_fp_addr(cg, params[i]->offset);
        emit_mov_s(cg, 1, 0);
        emit_load_s_imm(cg, 3, (uint64_t)(params[i]->ty->size > 0 ? params[i]->ty->size : 8));
        sb_puts(&cg->text, "    R    __memcpy\n");
    }

    gen_stmt(cg, fn->body);

    /* Fallthrough return 0 */
    sb_puts(&cg->text, "    SMOV S0, 0\n");

    /* Epilogue */
    sb_printf(&cg->text, "%s:\n", cg->ret_label);
    sb_puts(&cg->text, "    T2S  T00, S0\n"
                       "    AADD A7, A6, A0\n"
                       "    S2A  S1, A7\n"
                       "    R    __load_u64\n"
                       "    A2S  A6, S0\n"
                       "    S2A  S1, A7\n"
                       "    SMOV S2, 8\n"
                       "    SADD S1, S1, S2\n"
                       "    R    __load_u64\n"
                       "    A2S  A1, S0\n"
                       "    B2A  B00, A1\n");
    emit_sp_add(cg, 16u);
    sb_puts(&cg->text, "    S2T  S0, T00\n"
                       "    J    B00\n\n");

    cg->cur_fn = NULL;
}

static const sgcc_greloc_t *find_greloc(const sgcc_obj_t *g, int off) {
    for (const sgcc_greloc_t *r = g->init_relocs; r; r = r->next) {
        if (r->offset == off) return r;
    }
    return NULL;
}

static void emit_global_var(c1_cg_t *cg, const sgcc_obj_t *g) {
    if (!g || g->is_func || (g->is_extern && !g->is_defined && !g->has_init)) return;
    int sz = (g->ty && g->ty->size > 0) ? g->ty->size : (g->init_len > 0 ? g->init_len : 8);
    if (g->init_len > sz) sz = g->init_len;
    int padded = align_up8(sz);

    char lbl[128];
    fmt_sym(g->name, lbl, sizeof(lbl));
    sb_puts(&cg->data, ".ALIGN0\n");
    sb_printf(&cg->data, "%s:\n", lbl);

    if (!g->has_init || (!g->init_data && !g->init_relocs)) {
        sb_printf(&cg->data, "    .SPACE %d\n", padded);
        return;
    }

    for (int off = 0; off < padded; off += 8) {
        const sgcc_greloc_t *rel = find_greloc(g, off);
        if (rel && rel->sym_name) {
            if (strcmp(rel->sym_name, "errno") == 0) cg->ref_errno = true;
            if (strcmp(rel->sym_name, "_sgcc_sig_tbl") == 0) cg->ref_sig_tbl = true;
            char rlbl[128];
            fmt_sym(rel->sym_name, rlbl, sizeof(rlbl));
            const char *kind = is_sym_func(cg->unit, rel->sym_name) ? "P" : "B";
            if (rel->addend > 0) {
                sb_printf(&cg->data, "    .WORD %s(%s)+%lld\n", kind, rlbl, (long long)rel->addend);
            } else if (rel->addend < 0) {
                sb_printf(&cg->data, "    .WORD %s(%s)-%lld\n", kind, rlbl, (long long)(-rel->addend));
            } else {
                sb_printf(&cg->data, "    .WORD %s(%s)\n", kind, rlbl);
            }
        } else {
            uint64_t w = 0;
            for (int k = 0; k < 8; k++) {
                uint8_t b = (g->init_data && (off + k) < g->init_len) ? g->init_data[off + k] : 0u;
                w = (w << 8) | (uint64_t)b;
            }
            sb_printf(&cg->data, "    .WORD 0x%016llX\n", (unsigned long long)w);
        }
    }
}

static bool build_cray1_asm(const sgcc_unit_t *unit, bool include_rt,
                            c1_sb_t *out, sgcc_diag_t *diag) {
    c1_cg_t cg;
    memset(&cg, 0, sizeof(cg));
    cg.unit = unit;
    cg.diag = diag;

    sb_puts(&cg.text, "; Generated by sgcc (--target=cray1)\n\n");

    /* Emit functions (skip unreachable static functions when emitting executable) */
    for (sgcc_obj_t *g = unit->globals; g && !diag->has_error; g = g->next) {
        if (g->is_func && g->is_defined && g->body) {
            gen_function(&cg, g);
        }
    }

    /* Emit global variables, strings, constant pool, and implicit runtime globals */
    sb_puts(&cg.data, "\n; --- Data & Constants ---\n");
    for (const sgcc_obj_t *g = unit->globals; g && !diag->has_error; g = g->next) {
        if (!g->is_func && (!g->is_extern || g->is_defined || g->has_init)) {
            emit_global_var(&cg, g);
        }
    }
    if (cg.ref_errno && !is_sym_defined_data(unit, "errno")) {
        sb_puts(&cg.data, ".ALIGN0\nerrno:\n    .SPACE 8\n");
    }
    if (cg.ref_sig_tbl && !is_sym_defined_data(unit, "_sgcc_sig_tbl")) {
        sb_puts(&cg.data, ".ALIGN0\n_sgcc_sig_tbl:\n    .SPACE 128\n");
    }
    for (int i = 0; i < cg.nconsts; i++) {
        sb_printf(&cg.data, ".ALIGN0\n__Lc_%d:\n    .WORD 0x%016llX\n",
                  cg.consts[i].id, (unsigned long long)cg.consts[i].bits);
    }

    if (cg.text.oom || cg.data.oom) {
        sgcc_error(diag, NULL, 0, "cray1: out of memory");
    }

    bool ok = !diag->has_error;
    if (ok) {
        if (include_rt) {
            sb_ref(out, kCray1Crt0Asm);
            sb_puts(out, "\n");
        }
        sb_move(out, &cg.text);
        sb_move(out, &cg.data);
        if (include_rt) {
            sb_puts(out, "\n");
            sb_ref(out, kCray1RtAsm);
            sb_puts(out, "\n.ALIGN0\n__heap_start:\n    .WORD 0\n");
        }
        if (out->oom) {
            sgcc_error(diag, NULL, 0, "cray1: out of memory");
            ok = false;
        }
    }

    sb_free(&cg.text);
    sb_free(&cg.data);
    free(cg.consts);
    free(cg.sw_cases);
    free(cg.sret_slots);
    return ok;
}

static bool tcray1_emit_asm(const sgcc_unit_t *unit, const sgcc_opts_t *opts,
                            FILE *out, sgcc_diag_t *diag) {
    (void)opts;
    c1_sb_t asm_buf = {0};
    bool ok = build_cray1_asm(unit, false, &asm_buf, diag);
    for (int i = 0; ok && out && i < asm_buf.n; i++) {
        const cray1_span_t *s = &asm_buf.spans[i];
        if (fwrite(s->p, 1, s->n, out) != s->n) {
            sgcc_error(diag, NULL, 0, "cray1: write error");
            ok = false;
        }
    }
    sb_free(&asm_buf);
    return ok;
}

static bool tcray1_emit_file(const sgcc_unit_t *unit, const sgcc_opts_t *opts,
                             const char *out_path, sgcc_diag_t *diag) {
    (void)opts;
    c1_sb_t full_asm = {0};
    if (!build_cray1_asm(unit, true, &full_asm, diag)) {
        sb_free(&full_asm);
        return false;
    }

    uint8_t *bin = NULL;
    size_t bin_sz = 0;
    char aerr[256] = {0};
    int np = cray1_assemble_spans(full_asm.spans, full_asm.n, &bin, &bin_sz, aerr, sizeof(aerr));
    sb_free(&full_asm);
    if (np < 0 || !bin) {
        sgcc_error(diag, NULL, 0, "cray1 assemble error: %s", aerr);
        free(bin);
        return false;
    }

    FILE *fp = fopen(out_path, "wb");
    if (!fp) {
        sgcc_error(diag, NULL, 0, "cray1: cannot open '%s' for writing", out_path);
        free(bin);
        return false;
    }
    bool ok = (bin_sz == 0 || fwrite(bin, 1, bin_sz, fp) == bin_sz);
    fclose(fp);
    free(bin);
    if (!ok) sgcc_error(diag, NULL, 0, "cray1: cannot write '%s'", out_path);
    return ok;
}

static const char *const k_cray1_predef[] = {
    "__CRAY1__=1",
    "__SGCC_CRAY1__=1",
    "__LP64__=1",
    "__SIZEOF_INT__=4",
    "__SIZEOF_LONG__=8",
    "__SIZEOF_POINTER__=8",
    "__SIZEOF_FLOAT__=8",
    "__SIZEOF_DOUBLE__=8",
    "__BYTE_ORDER__=4321",
    "__ORDER_BIG_ENDIAN__=4321",
    NULL
};

const sgcc_target_t g_sgcc_target_cray1 = {
    .name = "cray1",
    .desc = "Cray-1 64-bit supercomputer (LP64 big-endian) -> .cry",
    .ptr_size = 8,
    .ptr_align = 8,
    .long_size = 8,
    .long_align = 8,
    .int_size = 4,
    .int_align = 4,
    .float_size = 8,
    .float_align = 8,
    .double_align = 8,
    .is_little_endian = false,
    .char_is_unsigned = false,
    .encode_fp64 = double_to_cray1_fp,
    .out_ext = ".cry",
    .predef_macros = k_cray1_predef,
    .emit_file = tcray1_emit_file,
    .emit_asm = tcray1_emit_asm,
    .build_object = NULL,
};
