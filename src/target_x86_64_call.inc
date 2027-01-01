// target_x86_64_call.inc — 呼び出し規約（System V / Win64）と組み込み関数 (MIT License)

// ---- 引数・戻り値の置き場 ----
typedef enum { LOC_REG, LOC_STACK, LOC_REF } x64_lock_t;
typedef struct {
    x64_lock_t k;
    int n;         // LOC_REG: 8 バイトいくつ分か
    bool sse[2];
    int reg[2];
    int stk;       // スタックの引数の先頭からの位置
    int size;
} x64_loc_t;

static const int k_x64_sysv_gp[6] = {RDI, RSI, RDX, RCX, R8, R9};
static const int k_x64_win_gp[4] = {RCX, RDX, R8, R9};

// 8 バイトごとに、整数が 1 つでも入れば整数、そうでなければ SSE。整列していなければ false
static bool x64_class_rec(const sgcc_type_t *t, int off, uint8_t cls[2]) {
    if (t->kind == TY_STRUCT || t->kind == TY_UNION) {
        for (const sgcc_member_t *m = t->members; m; m = m->next) {
            if (!m->ty) continue;
            if (m->bit_width > 0) {
                const int o = off + m->offset + m->bit_offset / 8;
                if (o < 16) cls[o / 8] |= 1;
                const int e = off + m->offset + (m->bit_offset + m->bit_width - 1) / 8;
                if (e < 16) cls[e / 8] |= 1;
                continue;
            }
            if (!x64_class_rec(m->ty, off + m->offset, cls)) return false;
        }
        return true;
    }
    if (t->kind == TY_ARRAY || t->kind == TY_COMPLEX) {
        const int es = t->base ? t->base->size : 0;
        const int n = (t->kind == TY_COMPLEX) ? 2 : (es > 0 ? t->size / es : 0);
        for (int i = 0; i < n && off + i * es < 16; i++)
            if (!x64_class_rec(t->base, off + i * es, cls)) return false;
        return true;
    }
    if (t->size <= 0) return true;
    if (off % t->size != 0) return false;
    if (off < 16) cls[off / 8] |= x64_is_fp(t) ? 2 : 1;
    return true;
}
// レジスタで渡せるなら 8 バイトの数、メモリなら 0
static int x64_classify(const sgcc_type_t *t, bool sse[2]) {
    sse[0] = sse[1] = false;
    if (!x64_is_mem(t) || t->kind == TY_ARRAY) {
        sse[0] = x64_is_fp(t);
        return 1;
    }
    uint8_t cls[2] = {0, 0};
    if (t->size > 16 || t->size <= 0 || !x64_class_rec(t, 0, cls)) return 0;
    sse[0] = (cls[0] == 2);
    sse[1] = (cls[1] == 2);
    return (t->size + 7) / 8;
}
static bool x64_win_by_value(const sgcc_type_t *t) {
    return !x64_is_mem(t) || t->kind == TY_ARRAY || t->size == 1 || t->size == 2 || t->size == 4 ||
           t->size == 8;
}
// 戻り値を、呼ぶ側の用意した場所に書くか
static bool x64_ret_in_mem(const x64_ctx_t *c, const sgcc_type_t *t) {
    if (!x64_is_mem(t)) return false;
    bool sse[2];
    return (c->fmt == X64_FMT_PE) ? !x64_win_by_value(t) : (x64_classify(t, sse) == 0);
}

typedef struct { int gp, fp, stack; } x64_acc_t;
// 引数 1 つの置き場を決める
static x64_loc_t x64_place(const x64_ctx_t *c, const sgcc_type_t *t, x64_acc_t *a) {
    x64_loc_t l;
    memset(&l, 0, sizeof l);
    l.size = (t && t->size > 0 && t->kind != TY_ARRAY) ? t->size : 8;
    if (c->fmt == X64_FMT_PE) { // 位置で決まる。gp と fp は同じ数を進める
        const bool val = x64_win_by_value(t);
        l.k = val ? LOC_REG : LOC_REF;
        l.n = 1;
        l.sse[0] = val && x64_is_fp(t);
        l.stk = a->gp * 8;
        l.reg[0] = (a->gp < 4) ? (l.sse[0] ? a->gp : k_x64_win_gp[a->gp]) : -1;
        a->gp++;
        a->stack = a->gp * 8;
        return l;
    }
    l.n = x64_classify(t, l.sse);
    int ng = 0, nf = 0;
    for (int i = 0; i < l.n; i++) { if (l.sse[i]) nf++; else ng++; }
    if (l.n > 0 && a->gp + ng <= 6 && a->fp + nf <= 8) {
        l.k = LOC_REG;
        for (int i = 0; i < l.n; i++) l.reg[i] = l.sse[i] ? a->fp++ : k_x64_sysv_gp[a->gp++];
        return l;
    }
    l.k = LOC_STACK;
    if (x64_is_mem(t) && t->size <= 0) l.size = 0;
    l.stk = a->stack;
    a->stack += (l.size + 7) & ~7;
    return l;
}

// メモリの n バイト（1〜8）を r へ。端の先は読まない。R10 を使う
static void x64_load_bytes(x64_ctx_t *c, int r, x64_mem_t m, int n) {
    int at[3], sz[3], k = 0, off = 0;
    for (int s = 8; s > 0; s >>= 1)
        if (n - off >= s) { at[k] = off; sz[k++] = s; off += s; }
    if (k == 0) return;
    x64_load_int(c, r, (x64_ity_t){sz[k - 1], true, false}, x64_mo(m, at[k - 1]));
    for (int i = k - 2; i >= 0; i--) {
        x64_shift_imm(c, 4, r, (unsigned)sz[i] * 8u, 8);
        x64_load_int(c, R10, (x64_ity_t){sz[i], true, false}, x64_mo(m, at[i]));
        x64_rr(c, 0, F_W, 0x0B, r, R10);
    }
}
static void x64_store_bytes(x64_ctx_t *c, x64_mem_t m, int r, int n) {
    int off = 0;
    for (int s = 8; s > 0; s >>= 1) {
        if (n - off < s) continue;
        x64_store_int(c, s, x64_mo(m, off), r);
        off += s;
        if (n - off > 0) x64_shift_imm(c, 5, r, (unsigned)s * 8u, 8);
    }
}
// 構造体をレジスタへ / レジスタから
static void x64_load_parts(x64_ctx_t *c, const x64_loc_t *l, x64_mem_t m) {
    for (int i = 0; i < l->n; i++) {
        const int n = (l->size - i * 8 > 8) ? 8 : (l->size - i * 8);
        if (l->sse[i]) x64_load_fp(c, l->reg[i], n == 4, x64_mo(m, i * 8));
        else x64_load_bytes(c, l->reg[i], x64_mo(m, i * 8), n);
    }
}
static void x64_store_parts(x64_ctx_t *c, const x64_loc_t *l, x64_mem_t m) {
    for (int i = 0; i < l->n; i++) {
        const int n = (l->size - i * 8 > 8) ? 8 : (l->size - i * 8);
        if (l->sse[i]) x64_store_fp(c, n == 4, x64_mo(m, i * 8), l->reg[i]);
        else x64_store_bytes(c, x64_mo(m, i * 8), l->reg[i], n);
    }
}
static x64_loc_t x64_ret_loc(const x64_ctx_t *c, const sgcc_type_t *t) {
    x64_loc_t l;
    memset(&l, 0, sizeof l);
    l.k = LOC_REG;
    l.size = t->size;
    if (c->fmt == X64_FMT_PE) { l.n = 1; l.reg[0] = RAX; return l; }
    l.n = x64_classify(t, l.sse);
    int g = 0, f = 0;
    for (int i = 0; i < l.n; i++) l.reg[i] = l.sse[i] ? f++ : ((g++ == 0) ? RAX : RDX);
    return l;
}

// ---- 組み込み関数 ----
static bool x64_streq(const char *a, const char *b) { return strcmp(a, b) == 0; }

static void x64_alloca(x64_ctx_t *c, const sgcc_node_t *n) {
    x64_expr(c, n->args);
    x64_conv_int(c, RAX, x64_ity(n->args->ty), IT_U64);
    x64_alu_imm(c, 0, RAX, 15, 8);
    x64_alu_imm(c, 4, RAX, -16, 8);
    if (c->fmt == X64_FMT_PE) { // 番兵のページを飛び越さないように、4096 バイトずつ触る
        const uint32_t top = x64_here(c);
        x64_rr(c, 0, F_W, 0x81, 7, RAX); // CMP RAX, 4096
        e32(c, 4096);
        const uint32_t end = x64_jcc(c, CC_B);
        x64_alu_imm(c, 5, RSP, 4096, 8);
        x64_rm(c, 0, F_W, 0x83, 1, x64_m(RSP, 0), 1); // OR QWORD [RSP], 0
        e8(c, 0);
        x64_alu_imm(c, 5, RAX, 4096, 8);
        x64_patch(c, x64_jmp(c), top);
        x64_patch_here(c, end);
    }
    x64_rr(c, 0, F_W, 0x2B, RSP, RAX);
    x64_mov_rr(c, RAX, RSP);
}

// 式の値を 2 つ、a を RAX、b を RCX に（どちらも整数・番地）
static void x64_two(x64_ctx_t *c, const sgcc_node_t *a, const sgcc_node_t *b) {
    if (x64_leaf(b)) {
        x64_expr(c, a);
        x64_leaf_load(c, b, RCX, false);
        return;
    }
    x64_expr(c, a);
    x64_push(c);
    x64_expr(c, b);
    x64_mov_rr(c, RCX, RAX);
    x64_pop(c, RAX);
}
static void x64_conv_reg(x64_ctx_t *c, int r, const sgcc_node_t *n, x64_ity_t to) {
    x64_conv_int(c, r, x64_ity(n->ty), to);
}

static bool x64_atomic(x64_ctx_t *c, const sgcc_node_t *n, const char *fn) {
    if (x64_streq(fn, "synchronize")) { x64_raw(c, 3, 0x0F, 0xAE, 0xF0, 0); return true; }
    const sgcc_node_t *p = n->args, *a = p ? p->next : NULL;
    if (!a || !p->ty || !p->ty->base) return false;
    const x64_ity_t t = x64_ity(p->ty->base);
    const unsigned pf = (t.sz == 2) ? 0x66u : 0u, fl = x64_w(t.sz) | ((t.sz == 1) ? F_B : 0u);
    const unsigned d = (t.sz == 1) ? 0u : 1u;
    const x64_mem_t at = x64_m(RCX, 0);
    if (x64_streq(fn, "fetch_and_add") || x64_streq(fn, "lock_test_and_set")) {
        x64_two(c, a, p);
        x64_conv_reg(c, RAX, a, t);
        if (fn[0] == 'f') { e8(c, 0xF0); x64_rm(c, pf, fl, 0x0FC0u + d, RAX, at, 0); } // LOCK XADD
        else x64_rm(c, pf, fl, 0x86u + d, RAX, at, 0);                                  // XCHG
        if (t.sz < 4) x64_conv_int(c, RAX, IT_INT, t);
        return true;
    }
    const bool is_bool = x64_streq(fn, "bool_compare_and_swap");
    if (!is_bool && !x64_streq(fn, "val_compare_and_swap")) return false;
    const sgcc_node_t *nw = a->next;
    if (!nw) return false;
    x64_expr(c, p);
    x64_push(c);
    x64_two(c, a, nw);
    x64_conv_reg(c, RAX, a, t);
    x64_conv_reg(c, RCX, nw, t);
    x64_mov_rr(c, RDX, RCX);
    x64_pop(c, RCX);
    e8(c, 0xF0);
    x64_rm(c, pf, fl, 0x0FB0u + d, RDX, at, 0); // LOCK CMPXCHG
    if (is_bool) x64_setcc_eax(c, CC_E);
    else if (t.sz < 4) x64_conv_int(c, RAX, IT_INT, t);
    return true;
}

static bool x64_need(x64_ctx_t *c, const sgcc_node_t *n, unsigned feat) {
    static const struct { unsigned f; const char *what; } k[] = {
        {SGCC_X64_3DNOW, "3DNow! (--target=athlon64, k10)"},
        {SGCC_X64_SSE3, "SSE3 (--target=k10, nocona, core2, ... or --cpu=athlon64-sse3)"},
        {SGCC_X64_SSSE3, "SSSE3 (--target=core2, nehalem, bobcat, ...)"},
        {SGCC_X64_SSE4A, "SSE4a (--target=k10, bobcat, bdver1)"},
        {SGCC_X64_SSE41, "SSE4.1 (--target=penryn, nehalem, x86-64-v2, ...)"},
        {SGCC_X64_SSE42, "SSE4.2 (--target=nehalem, x86-64-v2, ...)"},
        {SGCC_X64_POPCNT, "POPCNT (--target=k10, nehalem, x86-64-v2, ...)"},
        {SGCC_X64_LZCNT, "LZCNT (--target=k10, bobcat, bdver1)"},
        {SGCC_X64_CX16, "CMPXCHG16B (--target=k10, nocona, core2, x86-64-v2, ...)"},
        {SGCC_X64_AES, "AES / PCLMULQDQ (--target=westmere, bdver1)"},
    };
    if ((c->feat & feat) == feat) return true;
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        if (!(k[i].f & feat & ~c->feat)) continue;
        sgcc_error(c->diag, NULL, n->line, "'%s' requires %s", n->func_name, k[i].what);
        break;
    }
    return false;
}

// __builtin_popcount 系・ビット探し・バイト順
static bool x64_bits(x64_ctx_t *c, const sgcc_node_t *n, const char *fn) {
    static const struct { const char *name; char k; uint8_t sz; } tab[] = {
        {"bswap16", 's', 2}, {"bswap32", 's', 4}, {"bswap64", 's', 8},
        {"popcount", 'p', 4}, {"popcountl", 'p', 0}, {"popcountll", 'p', 8},
        {"clz", 'z', 4}, {"clzl", 'z', 0}, {"clzll", 'z', 8},
        {"ctz", 't', 4}, {"ctzl", 't', 0}, {"ctzll", 't', 8},
    };
    for (size_t i = 0; i < sizeof tab / sizeof tab[0]; i++) {
        if (!x64_streq(fn, tab[i].name) || !n->args || n->args->next) continue;
        const int sz = tab[i].sz ? tab[i].sz : c->unit->target->long_size;
        const x64_ity_t t = {sz, true, false};
        x64_expr(c, n->args);
        if (x64_is_fp(n->args->ty)) x64_fp_to_int(c, x64_f32(n->args->ty), t);
        else x64_conv_reg(c, RAX, n->args, t);
        switch (tab[i].k) {
        case 's':
            if (sz == 2) {
                x64_raw(c, 4, 0x66, 0xC1, 0xC8, 8); // ROR AX, 8
                x64_rr(c, 0, 0, 0x0FB7, RAX, RAX);
            } else {
                if (sz == 8) e8(c, 0x48);
                x64_raw(c, 2, 0x0F, 0xC8, 0, 0);
            }
            break;
        case 'p':
            if (c->feat & SGCC_X64_POPCNT) {
                x64_rr(c, 0xF3, x64_w(sz), 0x0FB8, RAX, RAX);
            } else {
                // SWAR。2・4・8 ビットごとの和にしてから、掛け算で全部を足す
                x64_conv_int(c, RAX, t, IT_U64);
                x64_mov_rr(c, RCX, RAX);
                x64_shift_imm(c, 5, RCX, 1, 8);
                x64_mov_imm(c, RDX, 0x5555555555555555ll, false);
                x64_rr(c, 0, F_W, 0x23, RCX, RDX);
                x64_rr(c, 0, F_W, 0x2B, RAX, RCX);
                x64_mov_imm(c, RDX, 0x3333333333333333ll, false);
                x64_mov_rr(c, RCX, RAX);
                x64_shift_imm(c, 5, RCX, 2, 8);
                x64_rr(c, 0, F_W, 0x23, RAX, RDX);
                x64_rr(c, 0, F_W, 0x23, RCX, RDX);
                x64_rr(c, 0, F_W, 0x03, RAX, RCX);
                x64_mov_rr(c, RCX, RAX);
                x64_shift_imm(c, 5, RCX, 4, 8);
                x64_rr(c, 0, F_W, 0x03, RAX, RCX);
                x64_mov_imm(c, RDX, 0x0F0F0F0F0F0F0F0Fll, false);
                x64_rr(c, 0, F_W, 0x23, RAX, RDX);
                x64_mov_imm(c, RDX, 0x0101010101010101ll, false);
                x64_rr(c, 0, F_W, 0x0FAF, RAX, RDX);
                x64_shift_imm(c, 5, RAX, 56, 8);
            }
            break;
        case 'z':
            x64_rr(c, 0, x64_w(sz), 0x0FBD, RAX, RAX); // BSR
            x64_alu_imm(c, 6, RAX, sz * 8 - 1, 4);
            break;
        default:
            x64_rr(c, 0, x64_w(sz), 0x0FBC, RAX, RAX); // BSF
            break;
        }
        return true;
    }
    return false;
}

#include "x86_simd.inc"

static void x64_movups(x64_ctx_t *c, int x, x64_mem_t m) { x64_rm(c, 0, 0, 0x0F10, x, m, 0); }
static void x64_mm_get(x64_ctx_t *c, int mm, int r) { x64_rr(c, 0, F_W, 0x0F6E, mm, r); }
static void x64_mm_put(x64_ctx_t *c, int r, int mm) { x64_rr(c, 0, F_W, 0x0F7E, mm, r); }
// XMM0 を作業域に置き、その番地を値にする
static void x64_xmm_result(x64_ctx_t *c) {
    const x64_mem_t m = x64_m(RBP, x64_frame_alloc(c, 16, 16));
    x64_rm(c, 0, 0, 0x0F11, 0, m, 0);
    x64_lea(c, RAX, m);
}
// a を XMM0、b を XMM1 に
static void x64_xmm_two(x64_ctx_t *c, const sgcc_node_t *a, const sgcc_node_t *b) {
    x64_mem_t m;
    if (x64_direct(c, b, &m)) {
        x64_mem_t ma;
        x64_lv(c, a, &ma);
        x64_movups(c, 0, ma);
        x64_movups(c, 1, m);
        return;
    }
    x64_two(c, a, b);
    x64_movups(c, 0, x64_m(RAX, 0));
    x64_movups(c, 1, x64_m(RCX, 0));
}
static void x64_xmm_one(x64_ctx_t *c, const sgcc_node_t *a) {
    x64_mem_t m;
    x64_lv(c, a, &m);
    x64_movups(c, 0, m);
}
static unsigned x64_immarg(x64_ctx_t *c, const sgcc_node_t *n, const sgcc_node_t *a) {
    return simd_imm8(c->diag, n, a);
}

static void x64_simd_misc(x64_ctx_t *c, const sgcc_node_t *n, int what) {
    const sgcc_node_t *a = n->args, *b = a ? a->next : NULL, *d = b ? b->next : NULL;
    const sgcc_node_t *e = d ? d->next : NULL;
    if (!a || (!b && what > MI_PMOVMSKB)) goto bad;
    switch (what) {
    case MI_MOVD_TO:
        x64_expr(c, a);
        x64_mov32_rr(c, RAX, RAX);
        return;
    case MI_MOVD_FROM:
        x64_expr(c, a);
        return;
    case MI_PMOVMSKB:
        x64_expr(c, a);
        x64_mm_get(c, 0, RAX);
        x64_raw(c, 3, 0x0F, 0xD7, 0xC0, 0);
        return;
    case MI_PSHUFW: {
        const unsigned i = x64_immarg(c, n, b);
        x64_expr(c, a);
        x64_mm_get(c, 0, RAX);
        x64_raw(c, 4, 0x0F, 0x70, 0xC0, i);
        x64_mm_put(c, RAX, 0);
        return;
    }
    case MI_PEXTRW: {
        const unsigned i = x64_immarg(c, n, b);
        x64_expr(c, a);
        x64_mm_get(c, 0, RAX);
        x64_raw(c, 4, 0x0F, 0xC5, 0xC0, i & 3u);
        return;
    }
    case MI_PINSRW: {
        const unsigned i = x64_immarg(c, n, d);
        x64_two(c, a, b);
        x64_mm_get(c, 0, RAX);
        x64_raw(c, 4, 0x0F, 0xC4, 0xC1, i & 3u);
        x64_mm_put(c, RAX, 0);
        return;
    }
    case MI_MOVNTQ:
        x64_two(c, a, b);
        x64_mm_get(c, 0, RCX);
        x64_rm(c, 0, 0, 0x0FE7, 0, x64_m(RAX, 0), 0);
        return;
    case MI_MASKMOVQ:
    case MI_MASKMOVDQU:
        if (!d) goto bad;
        x64_expr(c, d);
        x64_push(c);
        if (what == MI_MASKMOVQ) {
            x64_two(c, a, b);
            x64_mm_get(c, 0, RAX);
            x64_mm_get(c, 1, RCX);
        } else {
            x64_xmm_two(c, a, b);
        }
        x64_pop(c, RAX);
        x64_mov_rr(c, R11, RDI); // RDI は Win64 では呼ばれた側が守る
        x64_mov_rr(c, RDI, RAX);
        if (what == MI_MASKMOVDQU) e8(c, 0x66);
        x64_raw(c, 3, 0x0F, 0xF7, 0xC1, 0);
        x64_mov_rr(c, RDI, R11);
        return;
    case MI_PREFETCH: {
        const unsigned h = x64_immarg(c, n, b) & 3u;
        x64_expr(c, a);
        x64_rm(c, 0, 0, 0x0F18, (int)h, x64_m(RAX, 0), 0);
        return;
    }
    case MI_PEXTRW128: {
        const unsigned i = x64_immarg(c, n, b);
        x64_xmm_one(c, a);
        e8(c, 0x66);
        x64_raw(c, 4, 0x0F, 0xC5, 0xC0, i & 7u);
        return;
    }
    case MI_PINSRW128: {
        const unsigned i = x64_immarg(c, n, d);
        x64_two(c, a, b);
        x64_movups(c, 0, x64_m(RAX, 0));
        e8(c, 0x66);
        x64_raw(c, 4, 0x0F, 0xC4, 0xC1, i & 7u);
        x64_xmm_result(c);
        return;
    }
    case MI_EXTRQI: {
        const unsigned len = x64_immarg(c, n, b), idx = x64_immarg(c, n, d);
        x64_xmm_one(c, a);
        x64_raw(c, 4, 0x66, 0x0F, 0x78, 0xC0);
        x64_raw(c, 2, len & 63u, idx & 63u, 0, 0);
        x64_xmm_result(c);
        return;
    }
    case MI_INSERTQI: {
        const unsigned len = x64_immarg(c, n, d), idx = x64_immarg(c, n, e);
        x64_xmm_two(c, a, b);
        x64_raw(c, 4, 0xF2, 0x0F, 0x78, 0xC1);
        x64_raw(c, 2, len & 63u, idx & 63u, 0, 0);
        x64_xmm_result(c);
        return;
    }
    case MI_PALIGNR: {
        const unsigned i = x64_immarg(c, n, d);
        x64_two(c, a, b);
        x64_mm_get(c, 0, RAX);
        x64_mm_get(c, 1, RCX);
        x64_rr(c, 0, 0, 0x3A0F, 0, 1);
        e8(c, i);
        x64_mm_put(c, RAX, 0);
        return;
    }
    case MI_CX16: // （16 バイト境界の番地, 上 64 ビット, 下 64 ビット, 比べる値。今の値が書き戻る）
        if (!e) goto bad;
        x64_expr(c, a);
        x64_push(c);
        x64_expr(c, b);
        x64_conv_reg(c, RAX, b, (x64_ity_t){8, false, false});
        x64_push(c);
        x64_expr(c, d);
        x64_conv_reg(c, RAX, d, (x64_ity_t){8, false, false});
        x64_push(c);
        x64_expr(c, e);
        x64_mov_rr(c, R9, RAX);
        x64_mov_rr(c, R11, RBX);
        x64_pop(c, RBX);
        x64_pop(c, RCX);
        x64_pop(c, R8);
        x64_ld64(c, RAX, x64_m(R9, 0));
        x64_ld64(c, RDX, x64_m(R9, 8));
        e8(c, 0xF0);
        x64_rm(c, 0, F_W, 0x0FC7, 1, x64_m(R8, 0), 0);
        x64_st64(c, x64_m(R9, 0), RAX);
        x64_st64(c, x64_m(R9, 8), RDX);
        x64_mov_rr(c, RBX, R11);
        x64_setcc_eax(c, CC_E);
        return;
    case MI_MONITOR: // RAX = 番地、ECX・EDX
        if (!d) goto bad;
        x64_expr(c, d);
        x64_push(c);
        x64_two(c, a, b);
        x64_pop(c, RDX);
        x64_raw(c, 3, 0x0F, 0x01, 0xC8, 0);
        return;
    default: // MI_MWAIT: 引数は（拡張 = ECX, 待ち方 = EAX）
        x64_two(c, b, a);
        x64_raw(c, 3, 0x0F, 0x01, 0xC9, 0);
        return;
    }
bad:
    sgcc_error(c->diag, NULL, n->line, "'%s': wrong number of arguments", n->func_name);
}

static bool x64_simd(x64_ctx_t *c, const sgcc_node_t *n, const char *fn) {
    const x64_simd_t *s = NULL;
    for (size_t i = 0; i < sizeof k_x64_simd / sizeof k_x64_simd[0]; i++)
        if (x64_streq(k_x64_simd[i].name, fn)) { s = &k_x64_simd[i]; break; }
    if (!s) return false;
    if (!x64_need(c, n, s->feat)) return true;
    const sgcc_node_t *a = n->args, *b = a ? a->next : NULL, *d = b ? b->next : NULL;
    const unsigned w = s->w ? F_W : 0u;
    static const uint8_t nargs[] = {2, 3, 1, 2, 2, 2, 1, 2, 2, 2, 2, 1, 2, 2, 2, 1, 0, 1,
                                     1, 3, 2, 2, 3, 2, 3, 5, 0};
    int have = 0;
    for (const sgcc_node_t *x = a; x; x = x->next) have++;
    if (have < nargs[s->kind]) {
        sgcc_error(c->diag, NULL, n->line, "'%s': wrong number of arguments", n->func_name);
        return true;
    }
    x64_mem_t m;
    switch ((x64_simd_kind_t)s->kind) {
    case K_XX:
        x64_xmm_two(c, a, b);
        x64_rr(c, s->pfx, 0, s->op, 0, 1);
        x64_xmm_result(c);
        return true;
    case K_XXI: {
        const unsigned i = x64_immarg(c, n, d);
        x64_xmm_two(c, a, b);
        x64_rr(c, s->pfx, 0, s->op, 0, 1);
        e8(c, i);
        x64_xmm_result(c);
        return true;
    }
    case K_X:
        if (s->sub) { // LDDQU はメモリだけ
            x64_expr(c, a); // MOVNTDQA（sub = 2）は値の番地がそのまま読む番地
            x64_rm(c, s->pfx, 0, s->op, 0, x64_m(RAX, 0), 0);
        } else {
            x64_xmm_one(c, a);
            x64_rr(c, s->pfx, 0, s->op, 0, 0);
        }
        x64_xmm_result(c);
        return true;
    case K_XI: {
        const unsigned i = x64_immarg(c, n, b);
        x64_xmm_one(c, a);
        x64_rr(c, s->pfx, 0, s->op, 0, 0);
        e8(c, i);
        x64_xmm_result(c);
        return true;
    }
    case K_XSH:
        x64_two(c, a, b);
        x64_movups(c, 0, x64_m(RAX, 0));
        x64_rr(c, 0x66, 0, 0x0F6E, 1, RCX); // MOVD XMM1, ECX
        x64_rr(c, s->pfx, 0, s->op, 0, 1);
        x64_xmm_result(c);
        return true;
    case K_XSB: {
        const unsigned i = x64_immarg(c, n, b);
        x64_xmm_one(c, a);
        x64_rr(c, s->pfx, 0, s->op, s->sub, 0);
        e8(c, i);
        x64_xmm_result(c);
        return true;
    }
    case K_IX:
        x64_xmm_one(c, a);
        x64_rr(c, s->pfx, w, s->op, RAX, 0);
        return true;
    case K_XXR:
        x64_two(c, a, b);
        x64_movups(c, 0, x64_m(RAX, 0));
        if (w) x64_conv_reg(c, RCX, b, (x64_ity_t){8, false, false});
        x64_rr(c, s->pfx, w, s->op, 0, RCX);
        x64_xmm_result(c);
        return true;
    case K_COMI:
        x64_xmm_two(c, a, b);
        x64_rr(c, s->pfx, 0, s->op, 0, 1);
        x64_setcc(c, s->sub, RAX);
        x64_setcc(c, (s->sub == CC_NE) ? CC_P : CC_NP, RCX);
        x64_rr(c, 0, F_B, (s->sub == CC_NE) ? 0x0A : 0x22, RAX, RCX);
        x64_rr(c, 0, F_B, 0x0FB6, RAX, RAX);
        return true;
    case K_ST:
        if (x64_direct(c, b, &m)) {
            x64_expr(c, a);
            x64_movups(c, 0, m);
        } else {
            x64_two(c, a, b);
            x64_movups(c, 0, x64_m(RCX, 0));
        }
        x64_rm(c, s->pfx, 0, s->op, 0, x64_m(RAX, 0), 0);
        return true;
    case K_STI:
        x64_two(c, a, b);
        if (w) x64_conv_reg(c, RCX, b, (x64_ity_t){8, false, false});
        x64_rm(c, 0, w, s->op, RCX, x64_m(RAX, 0), 0);
        return true;
    case K_P:
        x64_expr(c, a);
        x64_rm(c, 0, 0, s->op, s->sub, x64_m(RAX, 0), 0);
        return true;
    case K_MM:
    case K_MSH:
    case K_3D2:
        x64_two(c, a, b);
        x64_mm_get(c, 0, RAX);
        if (s->kind == K_MSH) x64_rr(c, 0, 0, 0x0F6E, 1, RCX);
        else x64_mm_get(c, 1, RCX);
        if (s->kind == K_3D2) x64_raw(c, 4, 0x0F, 0x0F, 0xC1, s->op);
        else x64_rr(c, 0, 0, s->op, 0, 1);
        x64_mm_put(c, RAX, 0);
        return true;
    case K_3D1:
        x64_expr(c, a);
        x64_mm_get(c, 0, RAX);
        x64_raw(c, 4, 0x0F, 0x0F, 0xC0, s->op);
        x64_mm_put(c, RAX, 0);
        return true;
    case K_ZERO:
        x64_opc(c, s->op);
        if (s->sub) e8(c, s->sub);
        return true;
    case K_R:
        x64_expr(c, a);
        if (s->sub == 2) { // 16 ビット
            x64_raw(c, 3, 0x66, 0xF3, 0x0F, 0);
            x64_raw(c, 2, s->op & 0xFFu, 0xC0, 0, 0);
            x64_rr(c, 0, 0, 0x0FB7, RAX, RAX);
            return true;
        }
        if (w) x64_conv_reg(c, RAX, a, IT_U64);
        x64_rr(c, s->pfx, w, s->op, RAX, RAX);
        return true;
    case K_M1:
        x64_expr(c, a);
        x64_mm_get(c, 0, RAX);
        x64_rr(c, 0, 0, s->op, 0, 0);
        x64_mm_put(c, RAX, 0);
        return true;
    case K_BLND:
        x64_expr(c, d);
        x64_push(c);
        x64_two(c, a, b);
        x64_movups(c, 2, x64_m(RAX, 0));
        x64_movups(c, 1, x64_m(RCX, 0));
        x64_pop(c, RDX);
        x64_movups(c, 0, x64_m(RDX, 0));
        x64_rr(c, s->pfx, 0, s->op, 2, 1);
        x64_rr(c, 0, 0, 0x0F28, 0, 2);
        x64_xmm_result(c);
        return true;
    case K_TEST:
        x64_xmm_two(c, a, b);
        x64_rr(c, s->pfx, 0, s->op, 0, 1);
        x64_setcc_eax(c, s->sub);
        return true;
    case K_PXR: {
        const unsigned i = x64_immarg(c, n, b);
        x64_xmm_one(c, a);
        x64_rr(c, s->pfx, w, s->op, 0, RAX);
        e8(c, i);
        return true;
    }
    case K_PIN: {
        const unsigned i = x64_immarg(c, n, d);
        x64_two(c, a, b);
        x64_movups(c, 0, x64_m(RAX, 0));
        if (w) x64_conv_reg(c, RCX, b, (x64_ity_t){8, false, false});
        x64_rr(c, s->pfx, w, s->op, 0, RCX);
        e8(c, i);
        x64_xmm_result(c);
        return true;
    }
    case K_CRC:
        x64_two(c, a, b);
        if (w) x64_conv_reg(c, RCX, b, IT_U64);
        if (s->sub == 2) e8(c, 0x66);
        x64_rr(c, s->pfx, w, s->op, RAX, RCX);
        return true;
    case K_STR:
    case K_STRL: {
        const bool len = (s->kind == K_STRL);
        const sgcc_node_t *const rhs = len ? d : b;
        const unsigned i = x64_immarg(c, n, len ? d->next->next : d);
        if (len) { // EAX = 左の長さ、EDX = 右の長さ
            x64_expr(c, b);
            x64_push(c);
            x64_expr(c, d->next);
            x64_push(c);
        }
        x64_xmm_two(c, a, rhs);
        if (len) {
            x64_pop(c, RDX);
            x64_pop(c, RAX);
        }
        x64_rr(c, s->pfx, 0, s->op, 0, 1);
        e8(c, i);
        if (s->sub == 0xFFu) x64_xmm_result(c);
        else if (s->sub == 0xFEu) x64_mov32_rr(c, RAX, RCX);
        else x64_setcc_eax(c, s->sub);
        return true;
    }
    default:
        x64_simd_misc(c, n, s->sub);
        return true;
    }
}

// 可変長引数。ELF は 24 バイトの札（System V）、PE は 8 バイトずつ進む番地
static void x64_va_start(x64_ctx_t *c, const sgcc_node_t *n) {
    if (c->fmt == X64_FMT_PE) {
        x64_lea(c, RAX, x64_m(RBP, 16 + c->va_stack));
        return;
    }
    if (!n->args) return;
    x64_expr(c, n->args);
    x64_rm(c, 0, 0, 0xC7, 0, x64_m(RAX, 0), 4);
    e32(c, (uint32_t)c->va_gp * 8u);
    x64_rm(c, 0, 0, 0xC7, 0, x64_m(RAX, 4), 4);
    e32(c, 48u + (uint32_t)c->va_fp * 16u);
    x64_lea(c, RCX, x64_m(RBP, 16 + c->va_stack));
    x64_st64(c, x64_m(RAX, 8), RCX);
    x64_lea(c, RCX, x64_m(RBP, c->va_save));
    x64_st64(c, x64_m(RAX, 16), RCX);
}
// 引数は ELF では札の番地、PE では va_list の変数の番地。値は、取り出す引数の番地
static void x64_va_arg(x64_ctx_t *c, const sgcc_node_t *n) {
    const sgcc_type_t *t = n->ty ? n->ty->base : NULL;
    if (!n->args || !t) return;
    x64_expr(c, n->args);
    x64_mov_rr(c, RCX, RAX);
    if (c->fmt == X64_FMT_PE) {
        x64_ld64(c, RAX, x64_m(RCX, 0));
        x64_rm(c, 0, F_W, 0x83, 0, x64_m(RCX, 0), 1); // ADD QWORD [RCX], 8
        e8(c, 8);
        if (!x64_win_by_value(t)) x64_ld64(c, RAX, x64_m(RAX, 0));
        return;
    }
    x64_loc_t l;
    memset(&l, 0, sizeof l);
    l.size = t->size;
    l.n = x64_classify(t, l.sse);
    int ng = 0, nf = 0;
    for (int i = 0; i < l.n; i++) { if (l.sse[i]) nf++; else ng++; }
    x64_plist_t stk = {0};
    uint32_t done = 0;
    if (l.n > 0) {
        if (ng) {
            x64_rm(c, 0, 0, 0x8B, RDX, x64_m(RCX, 0), 0);
            x64_alu_imm(c, 7, RDX, 48 - ng * 8, 4);
            pl_add(&stk, x64_jcc(c, CC_A));
        }
        if (nf) {
            x64_rm(c, 0, 0, 0x8B, R8, x64_m(RCX, 4), 0);
            x64_alu_imm(c, 7, R8, 176 - nf * 16, 4);
            pl_add(&stk, x64_jcc(c, CC_A));
        }
        x64_ld64(c, RAX, x64_m(RCX, 16));
        if (nf == 0 || l.n == 1) { // 置き場は続いている
            x64_rr(c, 0, F_W, 0x03, RAX, nf ? R8 : RDX);
        } else {
            const int tmp = x64_frame_alloc(c, 16, 8);
            if (ng) x64_rr(c, 0, F_W, 0x03, RDX, RAX);
            x64_rr(c, 0, F_W, 0x03, R8, RAX);
            int g = 0, f = 0;
            for (int i = 0; i < l.n; i++) {
                x64_ld64(c, R9, l.sse[i] ? x64_m(R8, 16 * f++) : x64_m(RDX, 8 * g++));
                x64_st64(c, x64_m(RBP, tmp + i * 8), R9);
            }
            x64_lea(c, RAX, x64_m(RBP, tmp));
        }
        if (ng) { x64_rm(c, 0, 0, 0x83, 0, x64_m(RCX, 0), 1); e8(c, (unsigned)ng * 8u); }
        if (nf) { x64_rm(c, 0, 0, 0x83, 0, x64_m(RCX, 4), 1); e8(c, (unsigned)nf * 16u); }
        done = x64_jmp(c);
        pl_patch_here(c, &stk);
    }
    x64_ld64(c, RAX, x64_m(RCX, 8));
    x64_lea(c, RDX, x64_m(RAX, (l.size + 7) & ~7));
    x64_st64(c, x64_m(RCX, 8), RDX);
    if (l.n > 0) x64_patch_here(c, done);
}

static const sgcc_obj_t *x64_global(const x64_ctx_t *c, const char *name) {
    for (const sgcc_obj_t *g = c->unit->globals; g; g = g->next)
        if (g->name && strcmp(g->name, name) == 0) return g;
    return NULL;
}

// 組み込み関数なら出して true
static bool x64_builtin(x64_ctx_t *c, const sgcc_node_t *n) {
    const char *fn = n->func_name;
    if (strncmp(fn, "__", 2) != 0) {
        if (x64_streq(fn, "alloca") && n->args && !n->args->next) { x64_alloca(c, n); return true; }
    } else {
        if (strncmp(fn, "__builtin_ia32_", 15) == 0) {
            if (x64_streq(fn + 15, "rdtsc")) goto rdtsc;
            if (x64_simd(c, n, fn + 15)) return true;
        }
        if (strncmp(fn, "__sync_", 7) == 0 && x64_atomic(c, n, fn + 7)) return true;
        if (strncmp(fn, "__builtin_", 10) == 0 && x64_bits(c, n, fn + 10)) return true;
        if (x64_streq(fn, "__sgcc_va_start")) { x64_va_start(c, n); return true; }
        if (x64_streq(fn, "__sgcc_va_arg")) { x64_va_arg(c, n); return true; }
        if ((x64_streq(fn, "__sgcc_alloca") || x64_streq(fn, "__builtin_alloca")) && n->args) {
            x64_alloca(c, n);
            return true;
        }
        if (x64_streq(fn, "__rdtsc")) {
rdtsc:
            x64_raw(c, 2, 0x0F, 0x31, 0, 0);
            x64_shift_imm(c, 4, RDX, 32, 8);
            x64_rr(c, 0, F_W, 0x0B, RAX, RDX);
            return true;
        }
        if (x64_streq(fn, "__sgcc_cpuid") && n->args && n->args->next) {
            x64_two(c, n->args, n->args->next);
            x64_mov_rr(c, R8, RCX);
            x64_mov_rr(c, R9, RBX);
            x64_rr(c, 0, 0, 0x33, RCX, RCX);
            x64_raw(c, 2, 0x0F, 0xA2, 0, 0);
            x64_store_int(c, 4, x64_m(R8, 0), RAX);
            x64_store_int(c, 4, x64_m(R8, 4), RBX);
            x64_store_int(c, 4, x64_m(R8, 8), RCX);
            x64_store_int(c, 4, x64_m(R8, 12), RDX);
            x64_mov_rr(c, RBX, R9);
            return true;
        }
    }
    const char *base = (strncmp(fn, "__sgcc_std_", 11) == 0) ? (fn + 11) : fn;
    if ((c->feat & SGCC_X64_SSE41) && n->args && !n->args->next && x64_is_fp(n->ty)) { // ROUNDSD / ROUNDSS
        static const struct { const char *name; uint8_t mode; } rd[] = {{"floor", 9}, {"ceil", 10}, {"trunc", 11}};
        for (size_t i = 0; i < sizeof rd / sizeof rd[0]; i++) {
            const size_t l = strlen(rd[i].name);
            if (strncmp(base, rd[i].name, l) != 0 || (base[l] && (base[l] != 'f' || base[l + 1]))) continue;
            const sgcc_obj_t *u = x64_global(c, fn);
            if (u && u->is_defined && !u->is_soft_rt) return false;
            x64_expr(c, n->args);
            x64_conv(c, n->args->ty, n->ty);
            x64_rr(c, 0x66, 0, x64_f32(n->ty) ? 0x3A0A : 0x3A0B, 0, 0);
            e8(c, rd[i].mode);
            return true;
        }
    }
    const bool is_sqrt = x64_streq(base, "sqrt") || x64_streq(base, "sqrtf");
    if ((is_sqrt || x64_streq(base, "fabs") || x64_streq(base, "fabsf")) && n->args &&
        !n->args->next && x64_is_fp(n->ty)) {
        const sgcc_obj_t *u = x64_global(c, fn);
        if (u && u->is_defined && !u->is_soft_rt) return false;
        const bool f32 = x64_f32(n->ty);
        x64_expr(c, n->args);
        x64_conv(c, n->args->ty, n->ty);
        if (is_sqrt) {
            x64_rr(c, x64_fpfx(f32), 0, 0x0F51, 0, 0);
        } else {
            x64_rr(c, 0x66, 0, 0x0F76, 1, 1);
            x64_rr(c, 0x66, 0, f32 ? 0x0F72 : 0x0F73, 2, 1); // 符号を除いた残りの面
            e8(c, 1);
            x64_rr(c, 0, 0, 0x0F54, 0, 1);
        }
        return true;
    }
    return false;
}

// ---- 呼び出し ----
typedef struct {
    const sgcc_node_t *n;
    const sgcc_type_t *t; // 渡すときの型
    x64_loc_t loc;
    int tmp;              // 途中の値の番号（-1 = 葉）
    int ref;              // LOC_REF: 写しの置き場
} x64_arg_t;

static const sgcc_type_t *x64_promoted(x64_ctx_t *c, const sgcc_type_t *t) {
    sgcc_unit_t *u = (sgcc_unit_t *)c->unit;
    if (!t) return sgcc_ty_int(u, false);
    if (t->kind == TY_FLOAT) return sgcc_ty_double(u);
    if (sgcc_ty_is_int(t) && t->size < 4) return sgcc_ty_int(u, false);
    return t;
}
// 途中の値にしなくても、あとでレジスタへ直に読めるか
static bool x64_arg_leaf(const x64_arg_t *a) {
    if (a->loc.k == LOC_REF) return true; // 写しはもう済んでいる
    if (x64_is_mem(a->t) && a->t->kind != TY_ARRAY) {
        const sgcc_obj_t *v = NULL;
        int off = 0;
        return a->n->kind != ND_CPART && !x64_bitfield(a->n) &&
               (a->n->kind == ND_VAR || a->n->kind == ND_MEMBER || a->n->kind == ND_DEREF) &&
               sgcc_addr_const(a->n, &v, &off);
    }
    if (x64_is_fp(a->t)) return x64_fleaf(a->n);
    return x64_leaf(a->n);
}
static void x64_pass(x64_ctx_t *c, const x64_arg_t *a, bool in_order) {
    const x64_loc_t *l = &a->loc;
    const bool mem = x64_is_mem(a->t) && a->t->kind != TY_ARRAY;
    const bool on_stack = (l->k == LOC_STACK || l->reg[0] < 0);
    const x64_mem_t dst = x64_m(RSP, l->stk);
    if (l->k == LOC_REF) {
        const int r = on_stack ? RAX : l->reg[0];
        x64_lea(c, r, x64_m(RBP, a->ref));
        if (on_stack) x64_st64(c, dst, r);
        return;
    }
    if (mem) {
        x64_mem_t s;
        if (a->tmp < 0) {
            (void)x64_direct(c, a->n, &s);
        } else {
            if (in_order) x64_pop(c, R11);
            else x64_ld64(c, R11, x64_tmp(c, a->tmp));
            s = x64_m(R11, 0);
        }
        if (l->k == LOC_STACK) {
            x64_copy(c, dst, s, l->size);
        } else if (on_stack) { // Win64: 1・2・4・8 バイトの値
            x64_load_bytes(c, RAX, s, l->size);
            x64_st64(c, dst, RAX);
        } else {
            x64_load_parts(c, l, s);
        }
        return;
    }
    if (x64_is_fp(a->t)) {
        const bool f32 = x64_f32(a->t);
        const int x = on_stack ? 0 : l->reg[0];
        if (a->tmp < 0) {
            x64_fleaf_load(c, a->n, x);
            if (x64_f32(a->n->ty) != f32) x64_rr(c, x64_fpfx(!f32), 0, 0x0F5A, x, x);
        } else if (in_order) {
            x64_pop_x(c, x);
        } else {
            x64_load_fp(c, x, false, x64_tmp(c, a->tmp));
        }
        if (on_stack) x64_store_fp(c, false, dst, x);
        return;
    }
    const int r = on_stack ? RAX : l->reg[0];
    if (a->tmp < 0) {
        x64_leaf_load(c, a->n, r, false);
        x64_conv_int(c, r, x64_ity(a->n->ty), x64_ity(a->t));
    } else if (in_order) {
        x64_pop(c, r);
    } else {
        x64_ld64(c, r, x64_tmp(c, a->tmp));
    }
    if (on_stack) x64_st64(c, dst, r);
}

static void x64_call(x64_ctx_t *c, const sgcc_node_t *n) {
    if (n->func_name && !(n->lhs && n->lhs->kind != ND_VAR) && x64_builtin(c, n)) return;
    const bool pe = (c->fmt == X64_FMT_PE);
    const sgcc_obj_t *callee = n->func_name ? x64_global(c, n->func_name) : NULL;
    const sgcc_type_t *ft = NULL;
    if (n->lhs && n->lhs->ty) ft = (n->lhs->ty->kind == TY_PTR) ? n->lhs->ty->base : n->lhs->ty;
    else if (callee && callee->ty) ft = (callee->ty->kind == TY_PTR) ? callee->ty->base : callee->ty;
    if (ft && ft->kind != TY_FUNC) ft = NULL;
    const bool direct = n->func_name && (!n->lhs || (n->lhs->kind == ND_VAR && n->lhs->var && n->lhs->var->is_func));
    const sgcc_node_t *fp = direct ? NULL : n->lhs;
    while (fp && fp->kind == ND_DEREF && fp->lhs && fp->ty && fp->ty->kind == TY_FUNC) fp = fp->lhs;
    if (!direct && !fp) {
        sgcc_error(c->diag, NULL, n->line, "x86-64: cannot call this expression");
        return;
    }

    int argc = 0;
    for (const sgcc_node_t *a = n->args; a; a = a->next) argc++;
    x64_arg_t *av = (x64_arg_t *)calloc((size_t)argc + 1, sizeof *av);
    x64_acc_t acc = {0, 0, 0};
    const sgcc_type_t *rt = n->ty;
    const bool sret = x64_ret_in_mem(c, rt);
    int rtmp = 0;
    if (x64_is_mem(rt)) rtmp = x64_frame_alloc(c, (rt->size + 7) & ~7, 16);
    if (sret) acc.gp = 1;
    int i = 0;
    for (const sgcc_node_t *a = n->args; a; a = a->next, i++) {
        const sgcc_type_t *pt = (ft && ft->has_proto && i < ft->n_params && ft->param_tys)
                                ? ft->param_tys[i] : NULL;
        av[i].n = a;
        av[i].t = pt ? pt : x64_promoted(c, a->ty);
        av[i].loc = x64_place(c, av[i].t, &acc);
        av[i].tmp = -1;
    }
    const bool varargs = !ft || !ft->has_proto || ft->is_variadic;
    int stack = pe ? (acc.stack < 32 ? 32 : acc.stack) : acc.stack;

    // 1. 葉でないものを先に計算して、途中の値にする
    const int depth0 = c->depth;
    int fp_tmp = -1;
    if (fp && !x64_leaf(fp)) {
        x64_expr(c, fp);
        fp_tmp = c->depth;
        x64_push(c);
    }
    int last = -1;
    for (i = 0; i < argc; i++) {
        x64_arg_t *a = &av[i];
        if (a->loc.k == LOC_REF) {
            x64_mem_t s;
            a->ref = x64_frame_alloc(c, a->loc.size, 16);
            x64_lv(c, a->n, &s);
            x64_copy(c, x64_m(RBP, a->ref), s, a->loc.size);
        }
        if (!x64_arg_leaf(a)) last = i;
    }
    bool in_reg = false; // 最後に計算した値は、積まずにそのままレジスタへ移す
    for (i = 0; i <= last; i++) {
        x64_arg_t *a = &av[i];
        if (x64_arg_leaf(a)) continue;
        const bool mem = x64_is_mem(a->t) && a->t->kind != TY_ARRAY;
        x64_expr(c, a->n);
        if (!mem) x64_conv(c, a->n->ty, a->t);
        if (i == last && !mem && a->loc.k == LOC_REG && a->loc.reg[0] >= 0) {
            if (x64_is_fp(a->t)) {
                if (a->loc.reg[0] != 0) x64_rr(c, 0, 0, 0x0F28, a->loc.reg[0], 0);
            } else {
                x64_mov_rr(c, a->loc.reg[0], RAX);
            }
            in_reg = true;
            break;
        }
        a->tmp = c->depth;
        if (!mem && x64_is_fp(a->t)) x64_push_x(c);
        else x64_push(c);
    }
    // 2. スタックの引数とレジスタの引数
    const int temps = c->depth - depth0;
    const bool simple = (stack == 0);
    int down = 0;
    if (!simple) {
        down = stack;
        if (!c->slots && ((c->depth * 8 + down) & 15)) down += 8;
        if (c->slots) down = (down + 15) & ~15;
        x64_rsp_sub(c, down);
        // スタックの引数を書くときは RAX・RDX・R8〜R11・XMM0 も使うので、レジスタの引数より先に。
        // もうレジスタに入れた値は、その間だけ避けておく
        bool any = false;
        for (i = 0; i < argc; i++)
            if (!(in_reg && i == last) && (av[i].loc.k == LOC_STACK || av[i].loc.reg[0] < 0)) any = true;
        const x64_loc_t *k = in_reg ? &av[last].loc : NULL;
        const int keep = (any && in_reg) ? x64_frame_alloc(c, 8, 8) : 0;
        if (keep && k->sse[0]) x64_store_fp(c, false, x64_m(RBP, keep), k->reg[0]);
        else if (keep) x64_st64(c, x64_m(RBP, keep), k->reg[0]);
        for (i = 0; any && i < argc; i++)
            if (!(in_reg && i == last) && (av[i].loc.k == LOC_STACK || av[i].loc.reg[0] < 0))
                x64_pass(c, &av[i], false);
        if (keep && k->sse[0]) x64_load_fp(c, k->reg[0], false, x64_m(RBP, keep));
        else if (keep) x64_ld64(c, k->reg[0], x64_m(RBP, keep));
    }
    for (i = argc - 1; i >= 0; i--) {
        const x64_arg_t *a = &av[i];
        if (in_reg && i == last) continue;
        if (a->loc.k == LOC_STACK || a->loc.reg[0] < 0) continue;
        x64_pass(c, a, simple);
    }
    if (fp) {
        if (fp_tmp < 0) {
            x64_leaf_load(c, fp, R11, false);
        } else if (simple) {
            x64_pop(c, R11);
        } else {
            x64_ld64(c, R11, x64_tmp(c, fp_tmp));
        }
    }
    if (simple && !c->slots && (c->depth & 1)) { down = 8; x64_rsp_sub(c, 8); }
    if (sret) x64_lea(c, pe ? RCX : RDI, x64_m(RBP, rtmp));
    if (varargs) {
        if (pe) {
            for (i = 0; i < argc && i < 4; i++)
                if (av[i].loc.k == LOC_REG && av[i].loc.sse[0] && av[i].loc.reg[0] >= 0)
                    x64_rr(c, 0x66, F_W, 0x0F7E, av[i].loc.reg[0], k_x64_win_gp[av[i].loc.reg[0]]);
        } else {
            x64_mov_imm(c, RAX, acc.fp, false);
        }
    }
    // 3. 呼び出しと後始末
    if (fp) {
        x64_raw(c, 3, 0x41, 0xFF, 0xD3, 0); // CALL R11
    } else if (x64_is_import(c, callee)) {
        x64_iat(c, 0x15, callee->import_mod, callee->import_sym);
    } else {
        x64_call_sym(c, n->func_name);
    }
    c->adj -= down / 8;
    if (!simple) c->depth -= temps;
    const int up = down + ((!simple && !c->slots) ? temps * 8 : 0);
    if (up > 0) x64_alu_imm(c, 0, RSP, up, 8);
    free(av);
    if (x64_is_mem(rt)) {
        if (!sret) {
            const x64_loc_t l = x64_ret_loc(c, rt);
            x64_store_parts(c, &l, x64_m(RBP, rtmp));
        }
        x64_lea(c, RAX, x64_m(RBP, rtmp));
    } else if (rt && rt->kind != TY_VOID && !x64_is_fp(rt) && x64_ity(rt).sz < 4) {
        // 4 バイト未満の戻り値の上の桁は、規約では決まっていない
        const x64_ity_t t = x64_ity(rt);
        x64_conv_int(c, RAX, IT_INT, (x64_ity_t){t.sz, t.uns, false});
    }
}

static void x64_return(x64_ctx_t *c, const sgcc_node_t *n) {
    const sgcc_type_t *rt = (c->cur_fn && c->cur_fn->ty) ? c->cur_fn->ty->ret_ty : NULL;
    if (!n->lhs) return;
    if (!rt || rt->kind == TY_VOID) { x64_void(c, n->lhs); return; }
    if (!x64_is_mem(rt)) {
        x64_expr(c, n->lhs);
        x64_conv(c, n->lhs->ty, rt);
        return;
    }
    x64_mem_t s;
    x64_lv(c, n->lhs, &s);
    if (x64_ret_in_mem(c, rt)) {
        x64_ld64(c, RCX, x64_m(RBP, c->sret_off));
        x64_copy(c, x64_m(RCX, 0), s, rt->size);
        x64_mov_rr(c, RAX, RCX);
        return;
    }
    if (s.base == RAX) { x64_mov_rr(c, R11, RAX); s.base = R11; }
    const x64_loc_t l = x64_ret_loc(c, rt);
    x64_load_parts(c, &l, s);
}

// ---- インラインアセンブリ ----
static int x64_parse_reg64(const char *s, size_t n) {
    static const char *const nm[16] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
                                       "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"};
    if (n > 0 && *s == '%') { s++; n--; }
    if (n > 0 && *s == '%') { s++; n--; }
    for (int i = 0; i < 16; i++) {
        if (strlen(nm[i]) != n) continue;
        size_t k = 0;
        while (k < n && tolower((unsigned char)s[k]) == nm[i][k]) k++;
        if (k == n) return i;
    }
    return -1;
}
static void x64_asm(x64_ctx_t *c, const char *text) {
    static const struct { const char *name; uint8_t n, b[3]; } ops[] = {
        {"nop", 1, {0x90}}, {"ret", 1, {0xC3}}, {"leave", 1, {0xC9}}, {"hlt", 1, {0xF4}},
        {"cli", 1, {0xFA}}, {"sti", 1, {0xFB}}, {"cld", 1, {0xFC}}, {"std", 1, {0xFD}},
        {"int3", 1, {0xCC}}, {"cdq", 1, {0x99}}, {"cqo", 2, {0x48, 0x99}}, {"cdqe", 2, {0x48, 0x98}},
        {"pushfq", 1, {0x9C}}, {"popfq", 1, {0x9D}}, {"iretq", 2, {0x48, 0xCF}},
        {"syscall", 2, {0x0F, 0x05}}, {"sysretq", 3, {0x48, 0x0F, 0x07}}, {"sysret", 2, {0x0F, 0x07}},
        {"swapgs", 3, {0x0F, 0x01, 0xF8}}, {"invd", 2, {0x0F, 0x08}}, {"wbinvd", 2, {0x0F, 0x09}},
        {"ud2", 2, {0x0F, 0x0B}}, {"femms", 2, {0x0F, 0x0E}}, {"emms", 2, {0x0F, 0x77}},
        {"cpuid", 2, {0x0F, 0xA2}}, {"rdtsc", 2, {0x0F, 0x31}}, {"rdtscp", 3, {0x0F, 0x01, 0xF9}},
        {"rdpmc", 2, {0x0F, 0x33}}, {"rdmsr", 2, {0x0F, 0x32}}, {"wrmsr", 2, {0x0F, 0x30}},
        {"lfence", 3, {0x0F, 0xAE, 0xE8}}, {"mfence", 3, {0x0F, 0xAE, 0xF0}},
        {"sfence", 3, {0x0F, 0xAE, 0xF8}}, {"pause", 2, {0xF3, 0x90}}, {"fninit", 2, {0xDB, 0xE3}},
        {"monitor", 3, {0x0F, 0x01, 0xC8}}, {"mwait", 3, {0x0F, 0x01, 0xC9}},
        // SVM（AMD-V、K8 rev F 以降）
        {"vmrun", 3, {0x0F, 0x01, 0xD8}}, {"vmmcall", 3, {0x0F, 0x01, 0xD9}},
        {"vmload", 3, {0x0F, 0x01, 0xDA}}, {"vmsave", 3, {0x0F, 0x01, 0xDB}},
        {"stgi", 3, {0x0F, 0x01, 0xDC}}, {"clgi", 3, {0x0F, 0x01, 0xDD}},
        {"skinit", 3, {0x0F, 0x01, 0xDE}}, {"invlpga", 3, {0x0F, 0x01, 0xDF}},
    };
    const char *p = text ? text : "";
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ';') p++;
        if (!*p) break;
        const char *ls = p;
        while (*p && *p != '\n' && *p != ';') p++;
        const char *le = p;
        while (le > ls && isspace((unsigned char)le[-1])) le--;
        const char *ms = ls;
        while (ms < le && !isspace((unsigned char)*ms)) ms++;
        char mn[24];
        size_t ml = (size_t)(ms - ls);
        if (ml >= sizeof mn) ml = sizeof mn - 1;
        for (size_t i = 0; i < ml; i++) mn[i] = (char)tolower((unsigned char)ls[i]);
        mn[ml] = 0;
        const char *op = ms;
        while (op < le && isspace((unsigned char)*op)) op++;
        bool ok = false;
        for (size_t i = 0; i < sizeof ops / sizeof ops[0] && !ok; i++) {
            if (!x64_streq(mn, ops[i].name) || op != le) continue;
            bn(&c->code, ops[i].b, ops[i].n);
            ok = true;
        }
        if (ok) continue;
        const int r = x64_parse_reg64(op, (size_t)(le - op));
        const int w = (x64_streq(mn, ".byte") || x64_streq(mn, "db")) ? 1 :
                      (x64_streq(mn, ".long") || x64_streq(mn, "dd")) ? 4 :
                      (x64_streq(mn, ".quad") || x64_streq(mn, "dq")) ? 8 : 0;
        if (x64_streq(mn, "push") || x64_streq(mn, "pushq")) {
            if (r >= 0) { x64_push_r(c, r); ok = true; }
        } else if (x64_streq(mn, "pop") || x64_streq(mn, "popq")) {
            if (r >= 0) { x64_pop_r(c, r); ok = true; }
        } else if (x64_streq(mn, "bswap")) {
            if (r >= 0) { e8(c, (r >= 8) ? 0x49 : 0x48); e8(c, 0x0F); e8(c, 0xC8u | (unsigned)(r & 7)); ok = true; }
        } else if (x64_streq(mn, "int")) {
            if (op < le && *op == '$') op++;
            e8(c, 0xCD);
            e8(c, (unsigned)strtoul(op, NULL, 0));
            ok = true;
        } else if (w) {
            ok = true;
            for (const char *q = op; q < le;) {
                while (q < le && (isspace((unsigned char)*q) || *q == ',')) q++;
                if (q >= le) break;
                char *endp = NULL;
                const uint64_t v = strtoull(q, &endp, 0);
                if (endp == q) { ok = false; break; }
                for (int k = 0; k < w; k++) e8(c, (unsigned)(v >> (k * 8)));
                q = endp;
            }
        }
        if (!ok) {
            sgcc_error(c->diag, NULL, 0, "x86-64: unsupported instruction in asm: %.*s", (int)(le - ls), ls);
            return;
        }
    }
}

// ---- 関数 ----
static bool x64_func_try(x64_ctx_t *c, sgcc_obj_t *fn, bool probe) {
    const bool pe = (c->fmt == X64_FMT_PE);
    c->cur_fn = fn;
    c->depth = c->adj = c->nloop = c->nswp = 0;
    c->frame = 0;
    if (c->cap_spill) memset(c->spill, 0, (size_t)c->cap_spill * sizeof(int));
    for (int i = 0; i < c->nlbl; i++) { free(c->lbls[i].name); free(c->lbls[i].patches.p); }
    c->nlbl = 0;
    sgcc_scan_t sc;
    sgcc_scan_locals(fn, &sc);
    c->slots = sc.sp_moves || sc.jumps;

    // 仮引数（fn->params は宣言の逆順）
    int np = 0;
    for (sgcc_obj_t *p = fn->params; p; p = p->next) np++;
    sgcc_obj_t **pv = (sgcc_obj_t **)malloc(((size_t)np + 1) * sizeof *pv);
    x64_loc_t *pl = (x64_loc_t *)malloc(((size_t)np + 1) * sizeof *pl);
    int k = np;
    for (sgcc_obj_t *p = fn->params; p; p = p->next) pv[--k] = p;
    x64_acc_t acc = {0, 0, 0};
    const sgcc_type_t *rt = fn->ty ? fn->ty->ret_ty : NULL;
    const bool sret = x64_ret_in_mem(c, rt);
    if (sret) acc.gp = 1;
    c->sret_off = 0;
    for (int i = 0; i < np; i++) pl[i] = x64_place(c, pv[i]->ty, &acc);
    const bool variadic = fn->ty && fn->ty->is_variadic;
    c->va_gp = acc.gp;
    c->va_fp = acc.fp;
    c->va_stack = pe ? acc.gp * 8 : acc.stack;
    if (sret && !pe) c->sret_off = x64_frame_alloc(c, 8, 8);
    if (sret && pe) c->sret_off = 16;
    for (int i = 0; i < np; i++) {
        const int al = (pv[i]->ty && pv[i]->ty->align > 0) ? pv[i]->ty->align : 8;
        if (pe && pl[i].k == LOC_REG) pv[i]->offset = 16 + pl[i].stk; // ホームの領域をそのまま使う
        else if (pl[i].k == LOC_STACK) pv[i]->offset = 16 + pl[i].stk;
        else pv[i]->offset = x64_frame_alloc(c, pl[i].size, al > 16 ? 16 : al);
    }
    for (sgcc_obj_t *l = fn->locals; l; l = l->next) {
        bool is_p = false;
        for (int i = 0; i < np; i++) if (pv[i] == l) is_p = true;
        if (is_p) break; // 仮引数は locals の末尾
        const int sz = (l->ty && l->ty->size > 0) ? l->ty->size : 8;
        int al = (l->ty && l->ty->align > 0) ? l->ty->align : 8;
        if (sz >= 16) al = 16; // MOVAPS などのため
        l->offset = x64_frame_alloc(c, sz, al > 16 ? 16 : al);
    }
    c->va_save = (variadic && !pe) ? x64_frame_alloc(c, 176, 16) : 0;

    while (c->code.len & 15u) e8(c, 0xCC);
    x64_def_sym(c, fn->name, X64_SEC_TEXT, c->code.len, !fn->is_static);
    if (fn->win16_flags & SGCC_W16_EXPORT) x64_add_export(c, fn->name);

    x64_push_r(c, RBP);
    x64_rr(c, 0, F_W, 0x8B, RBP, RSP);
    // フレームの大きさは最後に決まる。PE の 4096 バイト以上は __chkstk と同じようにページに触る
    uint32_t sub_at, probe_at = 0;
    if (probe) {
        x64_mov_imm(c, RAX, 0x7FFFFFFF, false);
        probe_at = c->code.len - 4u;
        const uint32_t top = c->code.len;
        x64_rr(c, 0, F_W, 0x81, 5, RSP); e32(c, 4096);
        x64_rm(c, 0, F_W, 0x83, 1, x64_m(RSP, 0), 1); e8(c, 0);
        x64_rr(c, 0, 0, 0x83, 5, RAX); e8(c, 1);
        x64_patch(c, x64_jcc(c, CC_NE), top);
    }
    x64_rr(c, 0, F_W, 0x81, 5, RSP);
    e32(c, 0);
    sub_at = c->code.len - 4u;

    if (sret) x64_st64(c, x64_m(RBP, c->sret_off), pe ? RCX : RDI);
    for (int i = 0; i < np; i++) {
        const x64_loc_t *l = &pl[i];
        const x64_mem_t m = x64_m(RBP, pv[i]->offset);
        if (pe) {
            if (l->k == LOC_REF) { // 番地で受け取り、自分の写しを持つ
                if (l->reg[0] < 0) {
                    x64_ld64(c, RAX, x64_m(RBP, 16 + l->stk));
                    x64_copy(c, m, x64_m(RAX, 0), l->size);
                } else {
                    // 写しは RCX・RDX・R8・R9 を壊すことがあるので、先にホームへ置く
                    x64_st64(c, x64_m(RBP, 16 + l->stk), l->reg[0]);
                }
            } else if (l->reg[0] >= 0) {
                if (l->sse[0]) x64_store_fp(c, x64_f32(pv[i]->ty), m, l->reg[0]);
                else x64_st64(c, m, l->reg[0]);
            }
        } else if (l->k == LOC_REG) {
            if (x64_is_mem(pv[i]->ty) && pv[i]->ty->kind != TY_ARRAY) x64_store_parts(c, l, m);
            else if (l->sse[0]) x64_store_fp(c, x64_f32(pv[i]->ty), m, l->reg[0]);
            else x64_store_int(c, x64_ity(pv[i]->ty).sz, m, l->reg[0]);
        }
    }
    const uint32_t start = c->syms[x64_find_sym(c, fn->name)].off;
    if (variadic && pe) {
        for (int i = acc.gp; i < 4; i++) x64_st64(c, x64_m(RBP, 16 + i * 8), k_x64_win_gp[i]);
    } else if (variadic) {
        for (int i = acc.gp; i < 6; i++) x64_st64(c, x64_m(RBP, c->va_save + i * 8), k_x64_sysv_gp[i]);
        x64_rr(c, 0, 0, 0x84, RAX, RAX); // TEST AL, AL
        const uint32_t j = x64_jcc(c, CC_E);
        for (int i = acc.fp; i < 8; i++)
            x64_rm(c, 0, 0, 0x0F29, i, x64_m(RBP, c->va_save + 48 + i * 16), 0); // MOVAPS
        x64_patch_here(c, j);
    }
    if (pe) {
        for (int i = 0; i < np; i++) {
            if (pl[i].k != LOC_REF || pl[i].reg[0] < 0) continue;
            x64_ld64(c, RAX, x64_m(RBP, 16 + pl[i].stk));
            x64_copy(c, x64_m(RBP, pv[i]->offset), x64_m(RAX, 0), pl[i].size);
        }
    }
    free(pv);
    free(pl);

    x64_stmt(c, fn->body);
    if (!c->diag->has_error && c->depth != 0)
        sgcc_error(c->diag, NULL, 0, "x86-64: internal error: unbalanced temporaries in %s", fn->name);
    if (rt && rt->kind != TY_VOID && strcmp(fn->name, "main") == 0) x64_mov_imm(c, RAX, 0, false);

    // 最後の return の JMP は要らない
    if (c->rets.n > 0 && c->rets.p[c->rets.n - 1] == c->code.len - 4u && c->last_here != c->code.len) {
        c->code.len -= 5u;
        c->rets.n--;
    }
    pl_patch_here(c, &c->rets);
    c->rets.n = 0;
    e8(c, 0xC9); // LEAVE
    e8(c, 0xC3);

    int size = (c->frame + 15) & ~15;
    if (probe_at) {
        w32(c->code.data + probe_at, (uint32_t)size / 4096u + 1u);
        size %= 4096;
    } else if (pe && size >= 4096) {
        return false;
    }
    w32(c->code.data + sub_at, (uint32_t)size);
    for (int i = 0; i < c->nlbl; i++) {
        if (c->lbls[i].defined || c->diag->has_error) continue;
        sgcc_error(c->diag, NULL, 0, "undefined label '%s'", c->lbls[i].name);
    }
    pl_add(&c->fstart, start);
    pl_add(&c->fend, c->code.len);
    return true;
}
static void x64_func(x64_ctx_t *c, sgcc_obj_t *fn) {
    const uint32_t len = c->code.len;
    const int nfix = c->nfix;
    if (!x64_func_try(c, fn, false)) { // フレームが 1 ページ以上あった（PE）。入口を替えて作り直す
        c->code.len = len;
        while (c->nfix > nfix) free(c->fix[--c->nfix].sym);
        (void)x64_func_try(c, fn, true);
    }
    sgcc_fn_emitted(c->unit, fn);
    c->cur_fn = NULL;
}
