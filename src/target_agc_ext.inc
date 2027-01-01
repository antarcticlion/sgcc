// target_agc_ext.inc — AGC バックエンドの 64K 語の拡張（--target=agc-64k）
// 2026-12-26 (MIT License)
//
// target_agc.c から #include する。実機には無い、エミュレータ（comrun）だけの拡張:
//
//   - ROM 64 バンク x 1,024 語: チャンネル 7 のビット 5..7（FEB）で、バンク
//     030..037 を 040..047・050..057・060..067・070..077 に読み替える
//   - RAM 256 バンク x 256 語: EB = (番地 & 037400) + (番地 >> 14)。窓は 01400..01777
//
// 番地は 1 語（15 ビット）に入らないので、データへのポインタは 2 語にする:
//   lo = 下 14 ビット、hi = ページ（0..3 = RAM、4..5 = ROM のバンク 0..31）
// 式の値は A = lo、R_PHI = hi。関数へのポインタは今までどおり FCADR 1 語。
// 配列・構造体の値は、その番地（2 語）。
//
// 局所変数とスタックは 01377 までの直に届く RAM に置き（hi = 0）、分かる所は
// 1 語の番地か `INDEX FP` で読み書きする。大域変数は、小さいものを 0130..0377 に、
// 残りを 01400 から先に置く。2 語の値がバンクをまたがないよう、偶数番地にそろえる

/* 部品の番号（lbl_x / need_x の添字） */
enum {
    XH_PUSH2, XH_POP2, XH_W0, XH_ENTER, XH_LEAVE,
    XH_LD, XH_LDR, XH_LD2, XH_ST, XH_ST2, XH_ST_POP, XH_ST2_POP,
    XH_PADD, XH_PADD_I, XH_PIDX, XH_PIDXL, XH_PCMP, XH_PDIFF, XH_PTST,
    XH_CPY, XH_CPY_POP, XH_INIT,
    XH_MEMCPY, XH_MEMSET, XH_STRLEN, XH_STRCPY, XH_STRCMP,
    XH_PUTSTR, XH_PUTS, XH_PRINTF, XH_SETJMP, XH_LONGJMP
};

/* 組み込みの関数の引数などに使う型（大きさは見ない） */
static sgcc_type_t g_x_void = { .kind = TY_VOID };
static sgcc_type_t g_x_ptr = { .kind = TY_PTR, .size = 2, .base = &g_x_void };
static sgcc_type_t g_x_int = { .kind = TY_INT, .size = 2 };

static bool wide_ty(const agc_cg_t *c, const sgcc_type_t *ty) {
    if (!c->ext || !ty) return false;
    switch (ty->kind) {
    case TY_PTR:    return !(ty->base && ty->base->kind == TY_FUNC);
    case TY_ARRAY:
    case TY_STRUCT:
    case TY_UNION:  return true;
    default:        return false;
    }
}

static bool is_struct_ty(const sgcc_type_t *ty) {
    return ty && (ty->kind == TY_STRUCT || ty->kind == TY_UNION);
}

/* 部品を呼ぶ（値は A と R_PHI で受け渡す） */
static void x_tc(agc_cg_t *c, int id) {
    c->need_x[id] = true;
    emit_fixup(c, 000000u, c->lbl_x[id]);
}

/* INDEX FP で、FP + delta の語に op を掛ける（delta は 0 以下のことが多い） */
static void x_fp_op(agc_cg_t *c, uint16_t op, int delta) {
    emit(c, OP_INDEX(R_FP));
    emit(c, (uint16_t)((int)op + delta));
}

/* 線形の RAM の番地を A・R_PHI に */
static void x_load_linear(agc_cg_t *c, uint32_t addr) {
    emit_load_const(c, (int32_t)(addr >> 14));
    emit_ts(c, R_PHI);
    emit_load_const(c, (int32_t)(addr & 037777u));
}

static uint16_t x_eb_word(uint32_t addr) {
    return (uint16_t)((addr & 037400u) + (addr >> 14));
}

/* 窓（01400..01777）をその番地のバンクに合わせ、窓の中の番地を返す（A を壊す） */
static uint16_t x_select_bank(agc_cg_t *c, uint32_t addr) {
    emit_fixup(c, 030000u, const_lbl_w15(c, x_eb_word(addr)));
    emit_ts(c, AGC_REG_EB);
    return (uint16_t)(01400u + (addr & 0377u));
}

/* ---- 組むときに番地の決まる所 ---- */

typedef enum { XL_NONE = 0, XL_FP, XL_ABS } x_lv_t; /* FP から / 線形の番地 */

/* 整数の定数の式か */
static bool x_const(const sgcc_node_t *n, int32_t *v) {
    int32_t a, b;
    if (!n) return false;
    switch (n->kind) {
    case ND_NUM:
        *v = (int32_t)n->ival;
        return true;
    case ND_CAST:
        if (!n->ty || !sgcc_ty_is_int(n->ty) || n->ty->kind == TY_BOOL ||
            n->ty->kind == TY_CHAR) return false;
        return x_const(n->lhs, v);
    case ND_NEG:
        if (!x_const(n->lhs, &a)) return false;
        *v = -a;
        return true;
    case ND_ADD:
    case ND_SUB:
    case ND_MUL: {
        if (!x_const(n->lhs, &a) || !x_const(n->rhs, &b)) return false;
        int64_t r = n->kind == ND_ADD ? (int64_t)a + b
                  : n->kind == ND_SUB ? (int64_t)a - b : (int64_t)a * b;
        if (r < -0x1FFFF || r > 0x1FFFF) return false;
        *v = (int32_t)r;
        return true;
    }
    default:
        return false;
    }
}

static x_lv_t x_static_lv(agc_cg_t *c, const sgcc_node_t *n, int32_t *off);

/* 番地の決まったものを指すポインタの式か */
static x_lv_t x_static_ptr(agc_cg_t *c, const sgcc_node_t *n, int32_t *off) {
    int32_t k;
    x_lv_t r;
    if (!n) return XL_NONE;
    switch (n->kind) {
    case ND_ADDR:
        return x_static_lv(c, n->lhs, off);
    case ND_VAR:
    case ND_MEMBER:
    case ND_DEREF:
        return (n->ty && n->ty->kind == TY_ARRAY) ? x_static_lv(c, n, off) : XL_NONE;
    case ND_CAST:
        return (n->lhs && wide_ty(c, n->ty) && wide_ty(c, n->lhs->ty))
                   ? x_static_ptr(c, n->lhs, off) : XL_NONE;
    case ND_ADD:
    case ND_SUB:
        if (!x_const(n->rhs, &k)) return XL_NONE;
        r = x_static_ptr(c, n->lhs, off);
        *off += n->kind == ND_ADD ? k : -k;
        return r;
    default:
        return XL_NONE;
    }
}

static x_lv_t x_static_lv(agc_cg_t *c, const sgcc_node_t *n, int32_t *off) {
    x_lv_t r = XL_NONE;
    if (!n) return XL_NONE;
    if (n->kind == ND_VAR && n->var) {
        if (n->var->is_local) {
            *off = -(n->var->offset - 1);
            return XL_FP;
        }
        *off = (int32_t)get_ram_global_addr(c, n->var);
        return *off != 0 ? XL_ABS : XL_NONE;
    }
    if (n->kind == ND_MEMBER) {
        r = x_static_lv(c, n->lhs, off);
        if (n->member) *off += n->member->offset;
    } else if (n->kind == ND_DEREF) {
        r = x_static_ptr(c, n->lhs, off);
    }
    if (r == XL_ABS && (*off < 0 || *off > 0177776)) return XL_NONE;
    if (r == XL_FP && (*off < -511 || *off > 0)) return XL_NONE;
    return r;
}

static bool x_near_lv(agc_cg_t *c, const sgcc_node_t *n);

/* 01377 までの RAM（局所変数など）を指すと分かるポインタの式か */
static bool x_near_ptr(agc_cg_t *c, const sgcc_node_t *n) {
    if (!n) return false;
    switch (n->kind) {
    case ND_ADDR:
        return x_near_lv(c, n->lhs);
    case ND_VAR:
    case ND_MEMBER:
    case ND_DEREF:
        return n->ty && n->ty->kind == TY_ARRAY && x_near_lv(c, n);
    case ND_CAST:
        return n->lhs && wide_ty(c, n->ty) && wide_ty(c, n->lhs->ty) && x_near_ptr(c, n->lhs);
    case ND_ADD:
    case ND_SUB:
        return n->rhs && !wide_ty(c, n->rhs->ty) && x_near_ptr(c, n->lhs);
    default:
        return false;
    }
}

static bool x_near_lv(agc_cg_t *c, const sgcc_node_t *n) {
    if (!n) return false;
    switch (n->kind) {
    case ND_VAR: {
        uint32_t a;
        if (!n->var) return false;
        if (n->var->is_local) return true;
        a = get_ram_global_addr(c, n->var);
        return a != 0u && a < 01400u;
    }
    case ND_MEMBER: return x_near_lv(c, n->lhs);
    case ND_DEREF:  return x_near_ptr(c, n->lhs);
    default:        return false;
    }
}

/* A と EB と（2 語の値なら）R_PHI しか使わずに値を作れる式か */
static bool x_leaf(agc_cg_t *c, const sgcc_node_t *n) {
    int32_t off = 0;
    if (!n) return false;
    switch (n->kind) {
    case ND_NUM:
    case ND_STR:
        return true;
    case ND_VAR:
        if (n->var && n->var->is_func) return true;
        return x_static_lv(c, n, &off) != XL_NONE;
    case ND_MEMBER:
    case ND_DEREF:
        return x_static_lv(c, n, &off) != XL_NONE;
    case ND_ADDR:
        return x_static_lv(c, n->lhs, &off) != XL_NONE;
    case ND_CAST:
        if (!n->ty || n->ty->kind == TY_BOOL || !n->lhs) return false;
        if (x_const(n->lhs, &off)) return true;
        return wide_ty(c, n->ty) == wide_ty(c, n->lhs->ty) && x_leaf(c, n->lhs);
    default:
        return false;
    }
}

/* 式の値を ty の形（1 語か 2 語）で作る */
static void gen_as(agc_cg_t *c, const sgcc_node_t *n, const sgcc_type_t *ty) {
    if (c->ext && n && wide_ty(c, ty) && !wide_ty(c, n->ty)) {
        int32_t k;
        if (x_const(n, &k) && k >= 0) {
            x_load_linear(c, (uint32_t)k);
            return;
        }
        gen_expr(c, n);
        x_tc(c, XH_W0);
        return;
    }
    gen_expr(c, n);
    if (n && ty && ty->kind == TY_BOOL && wide_ty(c, n->ty)) x_tc(c, XH_PTST);
    else emit_conv(c, n, ty);
}

/* 真偽を見る値を A に（2 語のポインタは、和が 0 なら NULL） */
static void gen_cond_value(agc_cg_t *c, const sgcc_node_t *n) {
    gen_expr(c, n);
    if (n && wide_ty(c, n->ty)) emit(c, OP_AD(R_PHI));
}

/* ---- 番地 ---- */

/* 近い所の番地を 1 語で A に */
static void x_near_addr(agc_cg_t *c, const sgcc_node_t *n, bool is_ptr) {
    int32_t off = 0;
    x_lv_t k = is_ptr ? x_static_ptr(c, n, &off) : x_static_lv(c, n, &off);
    if (k == XL_FP) {
        emit(c, OP_CA(R_FP));
        if (off != 0) emit_fixup(c, 060000u, const_lbl(c, off));
        return;
    }
    if (k == XL_ABS) {
        emit_load_const(c, off);
        return;
    }
    if (is_ptr && (n->kind == ND_ADD || n->kind == ND_SUB)) {
        int32_t v = 0;
        x_near_addr(c, n->lhs, true);
        if (x_const(n->rhs, &v)) {
            if (n->kind == ND_SUB) v = -v;
            if (v != 0) emit_fixup(c, 060000u, const_lbl(c, v));
            return;
        }
        if (x_leaf(c, n->rhs)) {
            emit_ts(c, R_LHS);
            gen_expr(c, n->rhs);
            emit_ts(c, R_RHS);
        } else {
            emit_push(c);
            gen_expr(c, n->rhs);
            emit_ts(c, R_RHS);
            emit_pop(c);
            emit_ts(c, R_LHS);
        }
        emit(c, n->kind == ND_ADD ? OP_CA(R_RHS) : OP_CS(R_RHS));
        emit(c, OP_AD(R_LHS));
        return;
    }
    if (is_ptr && n->kind == ND_CAST) { x_near_addr(c, n->lhs, true); return; }
    if (is_ptr && n->kind == ND_ADDR) { x_near_addr(c, n->lhs, false); return; }
    /* ここからは左辺値（配列の名前は、配列の番地） */
    if (n->kind == ND_DEREF) { x_near_addr(c, n->lhs, true); return; }
    if (n->kind == ND_MEMBER) {
        x_near_addr(c, n->lhs, false);
        if (n->member && n->member->offset != 0)
            emit_fixup(c, 060000u, const_lbl(c, n->member->offset));
        return;
    }
    cg_err(c, n->line, "internal: not a near address (kind=%d)", (int)n->kind);
}

/* (A, R_PHI) に k を足す */
static void x_add_const(agc_cg_t *c, int32_t k) {
    while (k != 0) {
        int32_t s = k > 037777 ? 037777 : (k < -037777 ? -037777 : k);
        x_tc(c, XH_PADD_I);
        emit(c, agc_i15(s));
        k -= s;
    }
}

/* 左辺値の番地を A・R_PHI に */
static void xgen_addr(agc_cg_t *c, const sgcc_node_t *n) {
    int32_t off = 0;
    if (!n || c->err) return;
    switch (x_static_lv(c, n, &off)) {
    case XL_FP:
        emit(c, OP_CA(AGC_REG_ZERO));
        emit_ts(c, R_PHI);
        emit(c, OP_CA(R_FP));
        if (off != 0) emit_fixup(c, 060000u, const_lbl(c, off));
        return;
    case XL_ABS:
        x_load_linear(c, (uint32_t)off);
        return;
    default:
        break;
    }
    if (x_near_lv(c, n)) {
        x_near_addr(c, n, false);
        x_tc(c, XH_W0);
        return;
    }
    switch (n->kind) {
    case ND_STR:
    case ND_VAR: {
        agc_sym_t *s = n->var ? find_sym_by_obj(c, n->var) : NULL;
        if (!s && n->var && n->var->name) s = find_sym_by_name(c, n->var->name, false);
        if (!s) {
            cg_err(c, n->line, "undefined symbol '%s'", n->var && n->var->name ? n->var->name : "?");
            return;
        }
        emit_fixup(c, 030000u, addr_const_part(c, s->lbl, AGC_FIX_XHI));
        emit_ts(c, R_PHI);
        emit_fixup(c, 030000u, addr_const_part(c, s->lbl, AGC_FIX_XLO));
        return;
    }
    case ND_DEREF:
        gen_as(c, n->lhs, &g_x_ptr);
        return;
    case ND_MEMBER:
        xgen_addr(c, n->lhs);
        if (n->member) x_add_const(c, n->member->offset);
        return;
    case ND_COMMA:
        gen_expr(c, n->lhs);
        xgen_addr(c, n->rhs);
        return;
    default:
        if (wide_ty(c, n->ty) && n->ty->kind != TY_PTR) { gen_expr(c, n); return; }
        cg_err(c, n->line, "not an lvalue (kind=%d)", (int)n->kind);
        return;
    }
}

/* ---- 読む・書く ---- */

/* 左辺値 n の値を読む（配列・構造体なら番地） */
static void x_load_lv(agc_cg_t *c, const sgcc_node_t *n) {
    int32_t off = 0;
    const bool wide = wide_ty(c, n->ty);
    if (!is_scalar_ty(n->ty)) {
        xgen_addr(c, n);
        return;
    }
    switch (x_static_lv(c, n, &off)) {
    case XL_FP:
        if (wide) {
            x_fp_op(c, OP_CA(0u), off + 1);
            emit_ts(c, R_PHI);
        }
        x_fp_op(c, OP_CA(0u), off);
        return;
    case XL_ABS: {
        uint16_t w = off < 01400 ? (uint16_t)off : x_select_bank(c, (uint32_t)off);
        if (wide) {
            emit(c, OP_CA(w + 1u));
            emit_ts(c, R_PHI);
        }
        emit(c, OP_CA(w));
        return;
    }
    default:
        break;
    }
    if (x_near_lv(c, n)) {
        x_near_addr(c, n, false);
        emit_ts(c, R_PTR);
        if (wide) {
            emit(c, OP_INDEX(R_PTR));
            emit(c, OP_CA(1u));
            emit_ts(c, R_PHI);
        }
        emit(c, OP_INDEX(R_PTR));
        emit(c, OP_CA(0u));
        return;
    }
    xgen_addr(c, n);
    x_tc(c, wide ? XH_LD2 : (lvalue_in_ram(c, n) ? XH_LDR : XH_LD));
}

/* 番地の決まった所へ A（と R_PHI）を書く。want なら値を A に残す */
static void x_store_static(agc_cg_t *c, x_lv_t k, int32_t off, bool wide, bool want) {
    if (k == XL_FP) {
        x_fp_op(c, OP_TS(0u), off);
        if (wide) {
            emit(c, OP_CA(R_PHI));
            x_fp_op(c, OP_TS(0u), off + 1);
            if (want) x_fp_op(c, OP_CA(0u), off);
        }
        return;
    }
    uint16_t w = (uint16_t)off;
    if (off >= 01400) {
        emit_ts(c, R_XV);
        w = x_select_bank(c, (uint32_t)off);
        emit(c, OP_CA(R_XV));
    }
    emit_ts(c, w);
    if (wide) {
        emit(c, OP_CA(R_PHI));
        emit_ts(c, (uint16_t)(w + 1u));
        if (want) emit(c, OP_CA(w));
    }
}

static void x_set_dst(agc_cg_t *c) {
    emit_ts(c, R_DLO);
    emit(c, OP_CA(R_PHI));
    emit_ts(c, R_DHI);
}

static void x_assign(agc_cg_t *c, const sgcc_node_t *n, bool want) {
    const sgcc_node_t *dst = n->lhs;
    const sgcc_type_t *ty = n->ty ? n->ty : dst->ty;
    const bool wide = wide_ty(c, ty);
    int32_t off = 0;

    if (is_struct_ty(ty)) {
        int words = ty->size > 0 ? ty->size : 1;
        xgen_addr(c, dst);
        if (x_leaf(c, n->rhs)) {
            x_set_dst(c);
            gen_expr(c, n->rhs);
            x_tc(c, XH_CPY);
        } else {
            x_tc(c, XH_PUSH2);
            gen_expr(c, n->rhs);
            x_tc(c, XH_CPY_POP);
        }
        emit(c, agc_i15(words));
        return;
    }
    x_lv_t k = x_static_lv(c, dst, &off);
    if (k != XL_NONE) {
        gen_as(c, n->rhs, ty);
        x_store_static(c, k, off, wide, want);
        return;
    }
    const bool leaf = x_leaf(c, n->rhs);
    if (x_near_lv(c, dst)) {
        x_near_addr(c, dst, false);
        if (leaf) {
            emit_ts(c, R_PTR);
            gen_as(c, n->rhs, ty);
        } else {
            emit_push(c);
            gen_as(c, n->rhs, ty);
            emit_ts(c, R_XV);
            emit_pop(c);
            emit_ts(c, R_PTR);
            emit(c, OP_CA(R_XV));
        }
        emit(c, OP_INDEX(R_PTR));
        emit(c, OP_TS(0u));
        if (wide) {
            emit(c, OP_CA(R_PHI));
            emit(c, OP_INDEX(R_PTR));
            emit(c, OP_TS(1u));
            if (want) {
                emit(c, OP_INDEX(R_PTR));
                emit(c, OP_CA(0u));
            }
        }
        return;
    }
    xgen_addr(c, dst);
    if (leaf) {
        x_set_dst(c);
        gen_as(c, n->rhs, ty);
        x_tc(c, wide ? XH_ST2 : XH_ST);
    } else {
        x_tc(c, XH_PUSH2);
        gen_as(c, n->rhs, ty);
        x_tc(c, wide ? XH_ST2_POP : XH_ST_POP);
    }
}

/* ---- ポインタの計算 ---- */

/* 整数の式を「添字 x 定数」に分ける */
static const sgcc_node_t *x_split_scale(const sgcc_node_t *n, int32_t *size) {
    int32_t k;
    *size = 1;
    while (n->kind == ND_CAST && n->lhs && n->ty && sgcc_ty_is_int(n->ty) &&
           n->ty->kind != TY_CHAR && n->ty->kind != TY_BOOL &&
           (n->lhs->kind == ND_MUL || n->lhs->kind == ND_SHL)) n = n->lhs;
    if (n->kind == ND_MUL && x_const(n->rhs, &k) && k > 0) {
        *size = k;
        return n->lhs;
    }
    if (n->kind == ND_SHL && x_const(n->rhs, &k) && k > 0 && k < 14) { /* 最適化が直した形 */
        *size = 1 << k;
        return n->lhs;
    }
    return n;
}

static void x_ptr_add(agc_cg_t *c, const sgcc_node_t *n) {
    const sgcc_node_t *p = n->lhs, *i = n->rhs;
    int32_t k, size;
    if (n->kind == ND_ADD && !wide_ty(c, p->ty)) { p = n->rhs; i = n->lhs; }
    if (x_near_ptr(c, n)) {
        x_near_addr(c, n, true);
        x_tc(c, XH_W0);
        return;
    }
    if (x_const(i, &k)) {
        gen_expr(c, p);
        x_add_const(c, n->kind == ND_SUB ? -k : k);
        return;
    }
    i = x_split_scale(i, &size);
    if (size > 037777) {
        cg_err(c, n->line, "array element of %ld words is too large", (long)size);
        return;
    }
    gen_expr(c, p);
    if (x_leaf(c, i)) {
        emit_ts(c, R_LHS);
        gen_expr(c, i);
        x_tc(c, XH_PIDXL);
    } else {
        x_tc(c, XH_PUSH2);
        gen_expr(c, i);
        x_tc(c, XH_PIDX);
    }
    emit(c, agc_i15(n->kind == ND_SUB ? -size : size));
}

static void x_ptr_diff(agc_cg_t *c, const sgcc_node_t *sub, int32_t size) {
    gen_expr(c, sub->lhs);
    x_tc(c, XH_PUSH2);
    gen_expr(c, sub->rhs);
    x_tc(c, XH_PDIFF);
    emit(c, agc_i15(size));
}

static bool x_is_ptr_diff(const agc_cg_t *c, const sgcc_node_t *n) {
    return n && n->kind == ND_SUB && n->lhs && n->rhs &&
           wide_ty(c, n->lhs->ty) && wide_ty(c, n->rhs->ty);
}

/* 2 語の番地の大小（R_T0 に負・0・正） */
static void x_cmp_diff(agc_cg_t *c, const sgcc_node_t *lhs, const sgcc_node_t *rhs) {
    const sgcc_type_t *ty = wide_ty(c, lhs->ty) ? lhs->ty : rhs->ty;
    int32_t k;
    const sgcc_node_t *r = rhs;
    while (r->kind == ND_CAST && r->lhs) r = r->lhs;
    if (x_const(r, &k) && k == 0) { /* NULL と比べる */
        gen_expr(c, lhs);
        if (wide_ty(c, lhs->ty)) x_tc(c, XH_PTST);
        else emit_ts(c, R_T0);
        return;
    }
    gen_as(c, lhs, ty);
    x_tc(c, XH_PUSH2);
    gen_as(c, rhs, ty);
    x_tc(c, XH_PCMP);
}

/* ---- 呼び出し ---- */

static const sgcc_type_t *x_call_fty(agc_cg_t *c, const sgcc_node_t *n) {
    const sgcc_type_t *t = NULL;
    if (n->var && n->var->ty) t = n->var->ty;
    else if (n->lhs && n->lhs->ty) t = n->lhs->ty;
    else if (n->func_name) {
        const agc_sym_t *s = find_sym_by_name(c, n->func_name, true);
        if (s) t = s->obj->ty;
    }
    if (t && t->kind == TY_PTR) t = t->base;
    return t && t->kind == TY_FUNC ? t : NULL;
}

static void x_set_arg(agc_cg_t *c, int slot, bool wide) {
    emit_ts(c, (uint16_t)(R_ARG0 + slot));
    if (wide) {
        emit(c, OP_CA(R_PHI));
        emit_ts(c, (uint16_t)(R_ARG0 + slot + 1));
    }
}

/* 引数を R_ARG0.. に並べる。sig は組み込みの関数の形（'p' = 番地、'i' = 整数） */
static int x_eval_args(agc_cg_t *c, const sgcc_node_t *n, const sgcc_type_t *fty, const char *sig) {
    const sgcc_node_t *args[R_MAX_ARGS];
    const sgcc_type_t *tys[R_MAX_ARGS];
    uint8_t slot[R_MAX_ARGS];
    bool wide[R_MAX_ARGS];
    int na = 0, ns = 0, last = -1;
    size_t nsig = sig ? strlen(sig) : 0u;

    for (const sgcc_node_t *a = n->args; a; a = a->next, na++) {
        if (na >= R_MAX_ARGS) ns = R_MAX_ARGS + 1;
        else {
            args[na] = a;
            tys[na] = a->ty;
            if (sig && (size_t)na < nsig) {
                tys[na] = sig[na] == 'p' ? &g_x_ptr : &g_x_int;
            } else if (fty && fty->has_proto && na < fty->n_params && fty->param_tys[na]) {
                tys[na] = fty->param_tys[na];
            }
            wide[na] = wide_ty(c, tys[na]);
            slot[na] = (uint8_t)ns;
            ns += wide[na] ? 2 : 1;
        }
        if (ns > R_MAX_ARGS) {
            cg_err(c, n->line, "too many arguments in a call to '%s' (%d words; pointers take 2)",
                   n->func_name ? n->func_name : "?", R_MAX_ARGS);
            return 0;
        }
    }
    /* 値を作るのに仕事の要る引数を先に作る。最後の 1 つは積まずに置ける。
     * 変数や定数だけの引数は、ほかを置き終えてから */
    for (int i = 0; i < na; i++) {
        if (!x_leaf(c, args[i])) last = i;
    }
    for (int i = 0; i <= last; i++) {
        if (x_leaf(c, args[i])) continue;
        gen_as(c, args[i], tys[i]);
        if (i == last) x_set_arg(c, slot[i], wide[i]);
        else if (wide[i]) x_tc(c, XH_PUSH2);
        else emit_push(c);
    }
    for (int i = last - 1; i >= 0; i--) {
        if (x_leaf(c, args[i])) continue;
        if (wide[i]) x_tc(c, XH_POP2);
        else emit_pop(c);
        x_set_arg(c, slot[i], wide[i]);
    }
    for (int i = 0; i < na; i++) {
        if (!x_leaf(c, args[i])) continue;
        gen_as(c, args[i], tys[i]);
        x_set_arg(c, slot[i], wide[i]);
    }
    return ns;
}

/* 番地を扱う組み込みの関数（ほかは try_emit_builtin_call） */
static bool x_builtin_call(agc_cg_t *c, const sgcc_node_t *n, const char *fn) {
    static const struct { const char *name, *sig; uint8_t id, min_args; } k_fns[] = {
        { "puts",    "p",   XH_PUTS,    1 }, { "printf",  "p",   XH_PRINTF,  1 },
        { "memset",  "pii", XH_MEMSET,  3 }, { "memcpy",  "ppi", XH_MEMCPY,  3 },
        { "strlen",  "p",   XH_STRLEN,  1 }, { "strcpy",  "pp",  XH_STRCPY,  2 },
        { "strcmp",  "pp",  XH_STRCMP,  2 }, { "setjmp",  "p",   XH_SETJMP,  1 },
        { "longjmp", "pi",  XH_LONGJMP, 2 },
    };
    if (strcmp(fn, "__agc_heap_base") == 0) {
        x_load_linear(c, (c->ram_next + 1u) & ~1u);
        return true;
    }
    if (strcmp(fn, "__agc_heap_limit") == 0) {
        x_load_linear(c, 0200000u);
        return true;
    }
    if (strcmp(fn, "__sgcc_va_start") == 0) {
        emit(c, OP_CA(AGC_REG_ZERO));
        emit_ts(c, R_PHI);
        emit(c, OP_CA(R_FP));
        if (c->cur_va_delta != 0) emit_fixup(c, 060000u, const_lbl(c, c->cur_va_delta));
        return true;
    }
    for (size_t i = 0; i < sizeof k_fns / sizeof k_fns[0]; i++) {
        if (strcmp(fn, k_fns[i].name) != 0) continue;
        int na = 0;
        for (const sgcc_node_t *a = n->args; a; a = a->next) na++;
        if (na < k_fns[i].min_args) return false;
        sgcc_node_t t[3];
        (void)x_eval_args(c, memset_as_uchar(n, fn, t), NULL, k_fns[i].sig);
        x_tc(c, k_fns[i].id);
        return true;
    }
    return false;
}

/* D = FP + delta */
static void x_dst_local(agc_cg_t *c, int delta) {
    emit(c, OP_CA(AGC_REG_ZERO));
    emit_ts(c, R_DHI);
    emit(c, OP_CA(R_FP));
    if (delta != 0) emit_fixup(c, 060000u, const_lbl(c, delta));
    emit_ts(c, R_DLO);
}

static void x_call(agc_cg_t *c, const sgcc_node_t *n) {
    const char *fn = n->func_name;
    if (!fn && n->lhs && n->lhs->kind == ND_VAR && n->lhs->var && n->lhs->var->is_func)
        fn = n->lhs->var->name;
    if (fn && (x_builtin_call(c, n, fn) || try_emit_builtin_call(c, n))) return;

    const sgcc_type_t *fty = x_call_fty(c, n);
    agc_sym_t *direct = NULL;
    if (n->func_name) {
        direct = find_sym_by_name(c, n->func_name, true);
    } else if (n->lhs && n->lhs->kind == ND_VAR && n->lhs->var && n->lhs->var->is_func) {
        direct = find_sym_by_obj(c, n->lhs->var);
        if (!direct && n->lhs->var->name) direct = find_sym_by_name(c, n->lhs->var->name, true);
    }
    if (direct) {
        (void)x_eval_args(c, n, fty, NULL);
        emit_pair(c, AGC_FIX_FARCALL, direct->lbl);
    } else if (n->lhs) {
        const bool leaf = x_leaf(c, n->lhs);
        if (!leaf) {
            gen_expr(c, n->lhs);
            emit_push(c);
        }
        (void)x_eval_args(c, n, fty, NULL);
        if (leaf) gen_expr(c, n->lhs);
        else emit_pop(c);
        emit_ts(c, R_FADR);
        emit_fixup(c, 000000u, c->lbl_farcall_ind);
    } else {
        cg_err(c, n->line, "undefined function '%s'", n->func_name ? n->func_name : "?");
        return;
    }
    if (is_struct_ty(n->ty)) {
        /* 戻り値は共通の置き場にあるので、あとで読むなら自分の場所へ写す */
        for (int i = 0; i < c->n_xtmps; i++) {
            if (c->xtmps[i].node != n) continue;
            x_dst_local(c, c->xtmps[i].delta);
            x_load_linear(c, c->xret_addr);
            x_tc(c, XH_CPY);
            emit(c, agc_i15(n->ty->size));
            return;
        }
    }
}

/* 構造体を返す呼び出しのうち、値をすぐ写さないものに、局所の場所を取る */
static void x_find_tmps(agc_cg_t *c, const sgcc_node_t *n, bool copied, int *frame) {
    for (; n && !c->err; n = n->next) {
        if (n->kind == ND_CALL && is_struct_ty(n->ty) && !copied) {
            if (c->n_xtmps >= c->cap_xtmps) {
                int nc = c->cap_xtmps ? c->cap_xtmps * 2 : 16;
                agc_xtmp_t *na = (agc_xtmp_t *)realloc(c->xtmps, (size_t)nc * sizeof *na);
                if (!na) { cg_err(c, 0, "out of memory"); return; }
                c->xtmps = na;
                c->cap_xtmps = nc;
            }
            *frame += n->ty->size;
            c->xtmps[c->n_xtmps++] = (agc_xtmp_t){ n, -(*frame - 1) };
        }
        const bool cp = n->kind == ND_ASSIGN || n->kind == ND_RETURN ||
                        n->kind == ND_EXPR_STMT || (n->kind == ND_MEMBER && is_scalar_ty(n->ty));
        /* 続き（next）を持つ兄弟は、それぞれの親の文脈で見る */
        x_find_tmps(c, n->lhs, cp && n->kind != ND_ASSIGN, frame);
        x_find_tmps(c, n->rhs, cp, frame);
        x_find_tmps(c, n->cond, false, frame);
        x_find_tmps(c, n->then_br, false, frame);
        x_find_tmps(c, n->else_br, false, frame);
        x_find_tmps(c, n->init, false, frame);
        x_find_tmps(c, n->inc, false, frame);
        x_find_tmps(c, n->body, false, frame);
        x_find_tmps(c, n->args, false, frame);
        copied = false;
    }
}

/* ---- 式（拡張で形の変わるものだけ。偽なら共通の道） ---- */
static bool xgen_expr(agc_cg_t *c, const sgcc_node_t *n) {
    int32_t k;
    switch (n->kind) {
    case ND_NUM:
        if (!wide_ty(c, n->ty)) return false;
        x_load_linear(c, (uint32_t)n->ival & 0377777u);
        return true;
    case ND_STR:
        xgen_addr(c, n);
        return true;
    case ND_VAR:
        if (!n->var || n->var->is_func) return false;
        x_load_lv(c, n);
        return true;
    case ND_DEREF:
        if (n->ty && n->ty->kind == TY_FUNC) gen_expr(c, n->lhs);
        else x_load_lv(c, n);
        return true;
    case ND_MEMBER:
        x_load_lv(c, n);
        return true;
    case ND_ADDR:
        if (n->lhs && n->lhs->ty && n->lhs->ty->kind == TY_FUNC) gen_expr(c, n->lhs);
        else xgen_addr(c, n->lhs);
        return true;
    case ND_ASSIGN:
        x_assign(c, n, true);
        return true;
    case ND_CAST:
        if (wide_ty(c, n->ty)) {
            gen_as(c, n->lhs, n->ty);
            return true;
        }
        return false;
    case ND_CALL:
        x_call(c, n);
        return true;
    case ND_ADD:
    case ND_SUB:
        if (x_is_ptr_diff(c, n)) {
            x_ptr_diff(c, n, 1);
            return true;
        }
        if (!n->lhs || !n->rhs || (!wide_ty(c, n->lhs->ty) && !wide_ty(c, n->rhs->ty))) return false;
        x_ptr_add(c, n);
        return true;
    case ND_DIV:
        if (!x_is_ptr_diff(c, n->lhs) || !x_const(n->rhs, &k) || k <= 0 || k > 037777) return false;
        x_ptr_diff(c, n->lhs, k);
        return true;
    default:
        return false;
    }
}

/* ---- 関数の入口と出口 ---- */

/* 引数（R_ARG0..）を局所変数へ写す。pobjs は宣言の逆順。使った語数を返す */
static int x_param_words(const agc_cg_t *c, const sgcc_type_t *ty) {
    return wide_ty(c, ty) ? 2 : 1;
}

static void x_store_params(agc_cg_t *c, const sgcc_obj_t *const *pobjs, int nparams) {
    int slot = 0;
    for (int k = 0; k < nparams; k++) {
        const sgcc_obj_t *po = pobjs[nparams - 1 - k];
        const int delta = -(po->offset - 1);
        const uint16_t reg = (uint16_t)(R_ARG0 + slot);
        slot += x_param_words(c, po->ty);
        if (is_struct_ty(po->ty)) {
            x_dst_local(c, delta);
            emit(c, OP_CA(reg + 1u));
            emit_ts(c, R_PHI);
            emit(c, OP_CA(reg));
            x_tc(c, XH_CPY);
            emit(c, agc_i15(po->ty->size));
            continue;
        }
        emit(c, OP_CA(reg));
        x_fp_op(c, OP_TS(0u), delta);
        if (wide_ty(c, po->ty)) {
            emit(c, OP_CA(reg + 1u));
            x_fp_op(c, OP_TS(0u), delta + 1);
        }
    }
}

static void x_return(agc_cg_t *c, const sgcc_node_t *val) {
    if (!val) {
        emit(c, OP_CA(AGC_REG_ZERO));
    } else if (is_struct_ty(c->cur_ret_ty)) {
        /* 構造体は共通の置き場へ写して、その番地を返す */
        x_load_linear(c, c->xret_addr);
        x_tc(c, XH_PUSH2);
        gen_expr(c, val);
        x_tc(c, XH_CPY_POP);
        emit(c, agc_i15(c->cur_ret_ty->size));
    } else {
        gen_as(c, val, c->cur_ret_ty);
    }
    c->need_x[XH_LEAVE] = true;
    emit_fixup(c, 010000u, c->lbl_x[XH_LEAVE]);
}

static void x_function_body(agc_cg_t *c, int sym, const sgcc_obj_t *const *pobjs, int nparams,
                            int va_count, int param_words, int frame_sz) {
    const sgcc_obj_t *fn = c->syms[sym].obj;
    c->n_xtmps = 0;
    c->cur_ret_ty = fn->ty ? fn->ty->ret_ty : NULL;
    x_find_tmps(c, fn->body, false, &frame_sz);
    if (frame_sz > AGC_X_FRAME_MAX) {
        cg_err(c, 0, "function '%s': local variables (%d words) do not fit in the stack "
               "(at most %d; make large arrays static)",
               fn->name ? fn->name : "?", frame_sz, AGC_X_FRAME_MAX);
        return;
    }
    bind_lbl(c, c->syms[sym].lbl);
    emit(c, OP_CA(AGC_REG_Q));
    x_tc(c, XH_ENTER);
    emit(c, agc_i15(-frame_sz));
    x_store_params(c, pobjs, nparams);
    for (int j = 0; j < va_count; j++) { /* 可変引数を続きの場所へ */
        emit(c, OP_CA((uint16_t)(R_ARG0 + param_words + j)));
        x_fp_op(c, OP_TS(0u), c->cur_va_delta + j);
    }
    gen_stmt(c, fn->body);
    x_return(c, NULL);
}

/* ---- 大域変数の置き場と初期値 ---- */

/* 初期値の像。lbl >= 0 の語は、番地が決まってから fix の形で書く */
typedef struct { uint16_t w; uint16_t fix; int lbl; } agc_iword_t;

static void x_iput(agc_iword_t *img, int off, uint16_t w) {
    img[off] = (agc_iword_t){ (uint16_t)(w & 077777u), 0u, -1 };
}

static void x_ginit_obj(agc_cg_t *c, const sgcc_obj_t *g, const sgcc_type_t *ty,
                        agc_iword_t *img, int off) {
    if (!ty || c->err) return;
    const sgcc_greloc_t *rel = is_scalar_ty(ty) ? find_greloc(g, off) : NULL;
    if (rel && rel->sym_name) {
        const agc_sym_t *s = find_sym_by_name(c, rel->sym_name, false);
        if (!s) s = find_sym_by_name(c, rel->sym_name, true);
        if (!s) {
            cg_err(c, 0, "undefined global initializer symbol '%s'", rel->sym_name);
        } else if (s->ram_addr) {
            uint32_t a = (uint32_t)((int64_t)s->ram_addr + rel->addend);
            x_iput(img, off, (uint16_t)(a & 037777u));
            x_iput(img, off + 1, (uint16_t)((a >> 14) & 7u));
        } else if (s->obj->is_func) {
            c->lbls[s->lbl].addr_taken = true;
            img[off] = (agc_iword_t){ 0u, AGC_FIX_WORD, s->lbl };
        } else {
            /* 文字列の途中を指すときは、下の語に足す（同じバンクの中なのであふれない） */
            c->lbls[s->lbl].addr_taken = true;
            img[off] = (agc_iword_t){ (uint16_t)rel->addend, AGC_FIX_XLO, s->lbl };
            img[off + 1] = (agc_iword_t){ 0u, AGC_FIX_XHI, s->lbl };
        }
        return;
    }
    switch (ty->kind) {
    case TY_ARRAY:
        if (ty->base && ty->base->size > 0) {
            int cnt = ty->array_len > 0 ? ty->array_len : ty->size / ty->base->size;
            for (int k = 0; k < cnt; k++) x_ginit_obj(c, g, ty->base, img, off + k * ty->base->size);
        }
        return;
    case TY_STRUCT:
        for (const sgcc_member_t *m = ty->members; m; m = m->next) {
            if (!m->anon_flat) x_ginit_obj(c, g, m->ty, img, off + m->offset);
        }
        return;
    case TY_UNION:
        if (ty->members) x_ginit_obj(c, g, ty->members->ty, img, off + ty->members->offset);
        return;
    case TY_CHAR:
    case TY_BOOL:
        if (g->init_data && off < g->init_len) {
            uint8_t b = g->init_data[off];
            x_iput(img, off, agc_i15(init_const(c, g, ty, ty->is_unsigned ? (int32_t)b : (int32_t)(int8_t)b)));
        }
        return;
    default:
        if (g->init_data && off + 1 < g->init_len) {
            int16_t v = (int16_t)(((uint16_t)g->init_data[off] << 8) | (uint16_t)g->init_data[off + 1]);
            x_iput(img, off, agc_i15(init_const(c, g, ty, v)));
        }
        return;
    }
}

static bool x_has_init(const sgcc_obj_t *g) {
    return g->has_init && (g->init_data || g->init_relocs || g->init_ival != 0);
}

/* 大域変数を置く: 1 つの値は近い所（0130..0377）、残りは 01400 から。
 * 初期値のあるものを先に並べて、像をまとめて写せるようにする */
static bool x_place_globals(agc_cg_t *c, int ret_words) {
    uint32_t near = AGC_X_NEAR_START, far = 01400u;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < c->n_syms; i++) {
            agc_sym_t *s = &c->syms[i];
            const sgcc_obj_t *g = s->obj;
            if (g->is_func || s->is_rom_str || s->ram_addr) continue;
            if (x_has_init(g) != (pass == 0)) continue;
            uint32_t sz = (g->ty && g->ty->size > 0) ? (uint32_t)g->ty->size : 2u;
            sz = (sz + 1u) & ~1u;
            if (is_scalar_ty(g->ty) && near + sz <= AGC_X_NEAR_LIMIT) {
                s->ram_addr = (uint16_t)near;
                near += sz;
            } else if (far + sz <= 0200000u) {
                s->ram_addr = (uint16_t)far;
                far += sz;
            } else {
                cg_err(c, 0, "global data does not fit in 64K words of erasable memory (at '%s')",
                       g->name ? g->name : "?");
                return false;
            }
        }
        if (pass == 0) {
            c->xnear_init = near;
            c->xfar_init = far;
        }
    }
    if (ret_words > 0) {
        c->xret_addr = far;
        far += ((uint32_t)ret_words + 1u) & ~1u;
        if (far > 0200000u) {
            cg_err(c, 0, "global data does not fit in 64K words of erasable memory");
            return false;
        }
    }
    c->ram_next = far;
    return true;
}

/* 像 [from, to) を ROM の塊にして、写す呼び出しを今の塊に書く */
static void x_emit_init_image(agc_cg_t *c, const agc_iword_t *img, uint32_t base,
                              uint32_t n, const int *lbls, int *n_lbls, bool emit_calls) {
    for (uint32_t at = 0; at < n && !c->err; at += AGC_X_INIT_PIECE) {
        uint32_t end = at + AGC_X_INIT_PIECE < n ? at + AGC_X_INIT_PIECE : n;
        uint32_t a = at;
        while (a < end && img[a].lbl < 0 && img[a].w == 0u) a++;
        while (end > a && img[end - 1u].lbl < 0 && img[end - 1u].w == 0u) end--;
        if (a == end) continue;
        int idx = (*n_lbls)++;
        if (emit_calls) {
            rom_split_if_full(c);
            x_tc(c, XH_INIT);
            emit(c, (uint16_t)((base + a) & 037777u));
            emit(c, (uint16_t)((base + a) >> 14));
            emit_fixup(c, AGC_FIX_WORD, lbls[idx]);
            emit(c, (uint16_t)(end - a));
        } else {
            rom_open_chunk(c, AGC_CHUNK_DATA);
            bind_lbl(c, lbls[idx]);
            for (uint32_t k = a; k < end; k++) {
                if (img[k].lbl < 0) {
                    emit(c, img[k].w);
                } else {
                    emit_fixup(c, img[k].fix, img[k].lbl);
                    if (!c->err) c->rom[c->pc - 1u] = img[k].w; /* 足す分 */
                }
            }
            rom_close_chunk(c);
        }
    }
}

/* 初期値を写すコード（l_entry から）と、その元になるデータ */
static void x_emit_ginit(agc_cg_t *c, int l_entry) {
    const uint32_t nn = c->xnear_init - AGC_X_NEAR_START, nf = c->xfar_init - 01400u;
    const uint32_t max = nn / AGC_X_INIT_PIECE + nf / AGC_X_INIT_PIECE + 2u;
    agc_iword_t *img = (agc_iword_t *)malloc((nn + nf + 1u) * sizeof *img);
    int *lbls = (int *)malloc(max * sizeof *lbls);
    if (!img || !lbls) {
        cg_err(c, 0, "out of memory");
        free(img);
        free(lbls);
        return;
    }
    for (uint32_t i = 0; i < nn + nf; i++) x_iput(img, (int)i, 0u);
    for (int i = 0; i < c->n_syms && !c->err; i++) {
        const agc_sym_t *s = &c->syms[i];
        if (!s->ram_addr || s->obj->is_func || !x_has_init(s->obj)) continue;
        uint32_t at = s->ram_addr < 01400u ? s->ram_addr - AGC_X_NEAR_START
                                           : nn + (s->ram_addr - 01400u);
        if (s->obj->init_data || s->obj->init_relocs) x_ginit_obj(c, s->obj, s->obj->ty, &img[at], 0);
        else x_iput(img, (int)at, agc_i15(init_const(c, s->obj, s->obj->ty, (int32_t)s->obj->init_ival)));
    }
    for (uint32_t i = 0; i < max; i++) {
        lbls[i] = new_lbl(c);
        if (!c->err) c->lbls[lbls[i]].addr_taken = true;
    }
    for (int pass = 0; pass < 2 && !c->err; pass++) {
        int used = 0, first = 0;
        if (pass == 0) {
            c->reserve = 32u;
            rom_open_chunk(c, AGC_CHUNK_CODE);
            first = c->n_chunks;
            bind_lbl(c, l_entry);
            emit(c, OP_CA(AGC_REG_Q));
            emit_push(c);
        }
        x_emit_init_image(c, img, AGC_X_NEAR_START, nn, lbls, &used, pass == 0);
        x_emit_init_image(c, img + nn, 01400u, nf, lbls, &used, pass == 0);
        if (pass == 0) {
            emit_pop(c);
            emit_ts(c, AGC_REG_Q);
            emit(c, OP_RETURN);
            rom_close_chunk(c);
            if (!c->err) c->lbls[l_entry].split = c->n_chunks > first;
        }
    }
    free(img);
    free(lbls);
}

/* ---- 実行時の部品（固定の領域） ---- */

/* INDEX reg で、op の番地に k を足した語を使う（k は負でもよい） */
static void x_ix(agc_cg_t *c, uint16_t reg, uint16_t op, int k) {
    emit(c, OP_INDEX(reg));
    emit(c, (uint16_t)((int)op + k));
}

static void x_bzf(agc_cg_t *c, int lbl) {
    emit(c, OP_EXTEND);
    emit_fixup(c, 010000u, lbl);
}

static void x_tcf(agc_cg_t *c, int lbl) { emit_fixup(c, 010000u, lbl); }
static void x_ad_k(agc_cg_t *c, int32_t k) { emit_fixup(c, 060000u, const_lbl(c, k)); }
static void x_mask(agc_cg_t *c, uint16_t w) { emit_fixup(c, 070000u, const_lbl_w15(c, w)); }

/* 部品の入口。使われないものは作らない */
static bool x_begin(agc_cg_t *c, int id) {
    if (!c->need_x[id]) return false;
    bind_lbl(c, c->lbl_x[id]);
    return true;
}

static void x_save_q(agc_cg_t *c, uint16_t reg) {
    emit(c, OP_CA(AGC_REG_Q));
    emit_ts(c, reg);
}

/* Q を戻して帰る（A は保つ） */
static void x_ret_q(agc_cg_t *c, uint16_t reg) {
    emit(c, OP_XCH(reg));
    emit_ts(c, AGC_REG_Q);
    emit(c, OP_CA(reg));
    emit(c, OP_RETURN);
}

/* 2 語の番地 (lo, hi) を 1 進める（A を壊す） */
static void x_inc_pair(agc_cg_t *c, uint16_t lo, uint16_t hi) {
    int l = new_lbl(c);
    emit(c, OP_CA(lo));
    x_ad_k(c, 1);
    emit_ts(c, lo); /* 040000 になったら 0 が入り、次の 1 語を飛ばす */
    x_tcf(c, l);
    emit(c, OP_INCR(hi));
    bind_lbl(c, l);
}

/* A・hi の番地に EB を合わせ、窓の中の位置を A に残す。lo は A の写し */
static void x_window(agc_cg_t *c, uint16_t lo, uint16_t hi) {
    x_mask(c, 037400u);
    emit(c, OP_AD(hi));
    emit_ts(c, AGC_REG_EB);
    emit(c, OP_CA(lo));
    x_mask(c, 000377u);
}

/* 残りの数 reg を 1 減らして続ける。0 以下なら l_done へ */
static void x_count(agc_cg_t *c, uint16_t reg, int l_done) {
    int l_step = new_lbl(c);
    emit(c, OP_CCS(reg));
    x_tcf(c, l_step);
    x_tcf(c, l_done);
    x_tcf(c, l_done);
    x_tcf(c, l_done);
    bind_lbl(c, l_step);
    emit_ts(c, reg);
}

static void x_get_pair(agc_cg_t *c, uint16_t lo, uint16_t hi) {
    emit(c, OP_CA(hi));
    emit_ts(c, R_PHI);
    emit(c, OP_CA(lo));
}

static void x_move(agc_cg_t *c, uint16_t dst, uint16_t src) {
    emit(c, OP_CA(src));
    emit_ts(c, dst);
}

static void x_putch(agc_cg_t *c) {
    emit(c, OP_EXTEND);
    emit(c, EXT_WRITE(AGC_CH_DNTM1));
}

static void emit_x_printf(agc_cg_t *c) {
    static const struct { char ch; uint8_t kind; } k_conv[] = {
        { 'd', 0 }, { 'i', 0 }, { 'u', 0 }, { 'o', 1 }, { 'x', 2 }, { 'X', 2 },
        { 'c', 3 }, { 's', 4 }, { 'p', 5 }
    };
    int l_lp = new_lbl(c), l_lit = new_lbl(c), l_fmt = new_lbl(c), l_done = new_lbl(c);
    int l_getf = new_lbl(c), l_ok = new_lbl(c), l_kind[6];
    for (int i = 0; i < 6; i++) l_kind[i] = new_lbl(c);
    c->need_putdec = c->need_putoct = c->need_puthex = true;

    emit(c, OP_CA(AGC_REG_Q));
    emit_push(c);
    x_move(c, R_FMTL, R_ARG0);
    x_move(c, R_FMTH, R_ARG0 + 1u);
    emit_load_const(c, (int32_t)(R_ARG0 + 2u));
    emit_ts(c, R_APTR);
    bind_lbl(c, l_lp);
    emit_fixup(c, 000000u, l_getf);
    x_bzf(c, l_done);
    emit_ts(c, R_XC);
    x_ad_k(c, -'%');
    x_bzf(c, l_fmt);
    bind_lbl(c, l_lit);
    emit(c, OP_CA(R_XC));
    x_putch(c);
    x_tcf(c, l_lp);

    bind_lbl(c, l_fmt);
    emit_fixup(c, 000000u, l_getf);
    x_bzf(c, l_done);
    emit_ts(c, R_XC);
    x_ad_k(c, -'%');
    x_bzf(c, l_lit);
    emit(c, OP_CA(R_XC)); /* %ld などの l は読み飛ばす（long も 1 語） */
    x_ad_k(c, -'l');
    x_bzf(c, l_fmt);
    x_ix(c, R_APTR, OP_CA(0u), 0);
    emit_ts(c, R_T1);
    emit(c, OP_INCR(R_APTR));
    for (size_t i = 0; i < sizeof k_conv / sizeof k_conv[0]; i++) {
        emit(c, OP_CA(R_XC));
        x_ad_k(c, -k_conv[i].ch);
        x_bzf(c, l_kind[k_conv[i].kind]);
    }
    x_tcf(c, l_lp);
    bind_lbl(c, l_kind[0]);
    emit_fixup(c, 000000u, c->lbl_putdec);
    x_tcf(c, l_lp);
    bind_lbl(c, l_kind[5]); /* ページ 1 桁と、下 14 ビットを 5 桁で */
    x_ix(c, R_APTR, OP_CA(0u), 0);
    emit(c, OP_INCR(R_APTR));
    x_ad_k(c, '0');
    x_putch(c);
    bind_lbl(c, l_kind[1]);
    emit_fixup(c, 000000u, c->lbl_putoct);
    x_tcf(c, l_lp);
    bind_lbl(c, l_kind[2]);
    emit_fixup(c, 000000u, c->lbl_puthex);
    x_tcf(c, l_lp);
    bind_lbl(c, l_kind[3]);
    emit(c, OP_CA(R_T1));
    x_putch(c);
    x_tcf(c, l_lp);
    bind_lbl(c, l_kind[4]);
    x_move(c, R_ARG0, R_T1);
    x_ix(c, R_APTR, OP_CA(0u), 0);
    emit_ts(c, R_ARG0 + 1u);
    emit(c, OP_INCR(R_APTR));
    x_tc(c, XH_PUTSTR);
    x_tcf(c, l_lp);

    bind_lbl(c, l_done);
    emit_pop(c);
    emit_ts(c, AGC_REG_Q);
    emit(c, OP_CA(AGC_REG_ZERO));
    emit(c, OP_RETURN);

    /* 書式の次の 1 字を A に */
    bind_lbl(c, l_getf);
    x_save_q(c, R_XQ2);
    x_get_pair(c, R_FMTL, R_FMTH);
    x_tc(c, XH_LD);
    emit_ts(c, R_XV);
    emit(c, OP_CA(R_FMTL));
    x_ad_k(c, 1);
    emit_ts(c, R_FMTL);
    x_tcf(c, l_ok);
    emit(c, OP_INCR(R_FMTH));
    bind_lbl(c, l_ok);
    x_move(c, AGC_REG_Q, R_XQ2);
    emit(c, OP_CA(R_XV));
    emit(c, OP_RETURN);
}

/* 呼ぶ側を先、呼ばれる側を後に並べる（使うかどうかの印が先に決まるように） */
static void emit_x_helpers(agc_cg_t *c) {
    int l, l2, l3;

    if (x_begin(c, XH_PRINTF)) emit_x_printf(c);

    if (x_begin(c, XH_PUTS)) {
        emit(c, OP_CA(AGC_REG_Q));
        emit_push(c);
        x_tc(c, XH_PUTSTR);
        emit_load_const(c, '\n');
        x_putch(c);
        emit_pop(c);
        emit_ts(c, AGC_REG_Q);
        emit(c, OP_CA(AGC_REG_ZERO));
        emit(c, OP_RETURN);
    }

    if (x_begin(c, XH_PUTSTR)) { /* ARG0,1 の文字列を出す */
        l = new_lbl(c), l2 = new_lbl(c);
        x_save_q(c, R_XQ);
        bind_lbl(c, l);
        x_get_pair(c, R_ARG0, R_ARG0 + 1u);
        x_tc(c, XH_LD);
        x_bzf(c, l2);
        x_putch(c);
        x_inc_pair(c, R_ARG0, R_ARG0 + 1u);
        x_tcf(c, l);
        bind_lbl(c, l2);
        emit(c, OP_CA(AGC_REG_ZERO));
        x_ret_q(c, R_XQ);
    }

    if (x_begin(c, XH_STRLEN)) {
        l = new_lbl(c), l2 = new_lbl(c);
        x_save_q(c, R_XQ);
        emit(c, OP_CA(AGC_REG_ZERO));
        emit_ts(c, R_XN);
        bind_lbl(c, l);
        x_get_pair(c, R_ARG0, R_ARG0 + 1u);
        x_tc(c, XH_LD);
        x_bzf(c, l2);
        emit(c, OP_INCR(R_XN));
        x_inc_pair(c, R_ARG0, R_ARG0 + 1u);
        x_tcf(c, l);
        bind_lbl(c, l2);
        emit(c, OP_CA(R_XN));
        x_ret_q(c, R_XQ);
    }

    if (x_begin(c, XH_STRCMP)) {
        l = new_lbl(c), l2 = new_lbl(c), l3 = new_lbl(c);
        x_save_q(c, R_XQ);
        bind_lbl(c, l);
        x_get_pair(c, R_ARG0, R_ARG0 + 1u);
        x_tc(c, XH_LD);
        x_mask(c, 0377u);
        emit_ts(c, R_XC);
        x_get_pair(c, R_ARG0 + 2u, R_ARG0 + 3u);
        x_tc(c, XH_LD);
        x_mask(c, 0377u);
        emit_ts(c, R_XN);
        emit(c, OP_CS(R_XN));
        emit(c, OP_AD(R_XC));
        x_bzf(c, l2);
        x_ret_q(c, R_XQ);
        bind_lbl(c, l2);
        emit(c, OP_CA(R_XC));
        x_bzf(c, l3);
        x_inc_pair(c, R_ARG0, R_ARG0 + 1u);
        x_inc_pair(c, R_ARG0 + 2u, R_ARG0 + 3u);
        x_tcf(c, l);
        bind_lbl(c, l3);
        emit(c, OP_CA(AGC_REG_ZERO));
        x_ret_q(c, R_XQ);
    }

    if (x_begin(c, XH_STRCPY)) {
        l = new_lbl(c), l2 = new_lbl(c);
        x_save_q(c, R_XQ);
        x_move(c, R_DLO, R_ARG0);
        x_move(c, R_DHI, R_ARG0 + 1u);
        bind_lbl(c, l);
        x_get_pair(c, R_ARG0 + 2u, R_ARG0 + 3u);
        x_tc(c, XH_LD);
        x_tc(c, XH_ST);
        x_bzf(c, l2);
        x_inc_pair(c, R_ARG0 + 2u, R_ARG0 + 3u);
        x_inc_pair(c, R_DLO, R_DHI);
        x_tcf(c, l);
        bind_lbl(c, l2);
        x_get_pair(c, R_ARG0, R_ARG0 + 1u);
        x_ret_q(c, R_XQ);
    }

    if (x_begin(c, XH_MEMSET)) {
        l = new_lbl(c), l2 = new_lbl(c);
        x_save_q(c, R_XQ);
        x_move(c, R_DLO, R_ARG0);
        x_move(c, R_DHI, R_ARG0 + 1u);
        x_move(c, R_XN, R_ARG0 + 3u);
        bind_lbl(c, l);
        x_count(c, R_XN, l2);
        emit(c, OP_CA(R_ARG0 + 2u));
        x_tc(c, XH_ST);
        x_inc_pair(c, R_DLO, R_DHI);
        x_tcf(c, l);
        bind_lbl(c, l2);
        x_get_pair(c, R_ARG0, R_ARG0 + 1u);
        x_ret_q(c, R_XQ);
    }

    if (x_begin(c, XH_SETJMP)) { /* env = Q, FP, SP, バンク */
        x_save_q(c, R_XQ);
        x_move(c, R_DLO, R_ARG0);
        x_move(c, R_DHI, R_ARG0 + 1u);
        for (int k = 0; k < 4; k++) {
            if (k == 3) emit_get_bank(c);
            else emit(c, OP_CA(k == 0 ? R_XQ : (k == 1 ? R_FP : R_SP)));
            x_tc(c, XH_ST);
            if (k < 3) x_inc_pair(c, R_DLO, R_DHI);
        }
        emit(c, OP_CA(AGC_REG_ZERO));
        x_ret_q(c, R_XQ);
    }

    if (x_begin(c, XH_LONGJMP)) {
        l = new_lbl(c), l2 = new_lbl(c);
        emit(c, OP_CA(R_ARG0 + 2u));
        x_bzf(c, l);
        x_tcf(c, l2);
        bind_lbl(c, l);
        emit_load_const(c, 1);
        emit_ts(c, R_ARG0 + 2u);
        bind_lbl(c, l2);
        for (int k = 0; k < 4; k++) {
            x_get_pair(c, R_ARG0, R_ARG0 + 1u);
            x_tc(c, XH_LD);
            if (k == 3) emit_set_bank(c);
            else emit_ts(c, k == 0 ? R_XQ : (k == 1 ? R_FP : R_SP));
            if (k < 3) x_inc_pair(c, R_ARG0, R_ARG0 + 1u);
        }
        emit(c, OP_CA(R_ARG0 + 2u));
        x_ret_q(c, R_XQ);
    }

    if (x_begin(c, XH_INIT)) { /* 続く 4 語: 先の lo, hi・元の FCADR・語数 */
        static const uint16_t k_dst[4] = { R_DLO, R_DHI, R_SLO, R_XN };
        l = new_lbl(c), l2 = new_lbl(c);
        for (int k = 0; k < 4; k++) {
            x_ix(c, AGC_REG_Q, OP_CA(0u), 0);
            emit_ts(c, k_dst[k]);
            emit(c, OP_INCR(AGC_REG_Q));
        }
        x_save_q(c, R_XQ);
        bind_lbl(c, l);
        x_count(c, R_XN, l2);
        emit(c, OP_CA(R_SLO));
        c->need_far_ld = true;
        emit_fixup(c, 000000u, c->lbl_far_ld);
        x_tc(c, XH_ST);
        emit(c, OP_INCR(R_SLO));
        x_inc_pair(c, R_DLO, R_DHI);
        x_tcf(c, l);
        bind_lbl(c, l2);
        x_ret_q(c, R_XQ);
    }

    if (x_begin(c, XH_MEMCPY)) {
        l3 = new_lbl(c);
        x_save_q(c, R_XQ);
        x_move(c, R_DLO, R_ARG0);
        x_move(c, R_DHI, R_ARG0 + 1u);
        x_move(c, R_SLO, R_ARG0 + 2u);
        x_move(c, R_SHI, R_ARG0 + 3u);
        x_move(c, R_XN, R_ARG0 + 4u);
        c->need_x[XH_CPY] = true;
        c->l_cpy_loop = l3;
        x_tcf(c, l3);
    } else {
        c->l_cpy_loop = -1;
    }
    if (x_begin(c, XH_CPY_POP)) { /* 先の番地は積んである */
        emit_ts(c, R_SLO);
        x_move(c, R_SHI, R_PHI);
        emit(c, OP_INCR(R_SP));
        emit(c, OP_INCR(R_SP));
        x_ix(c, R_SP, OP_CA(0u), -1);
        emit_ts(c, R_DHI);
        x_ix(c, R_SP, OP_CA(0u), 0);
        emit_ts(c, R_DLO);
        x_move(c, R_PHI, R_SHI);
        emit(c, OP_CA(R_SLO));
        c->need_x[XH_CPY] = true;
    }
    if (x_begin(c, XH_CPY)) { /* (A, PHI) から D へ、続く 1 語の数だけ。先の番地を返す */
        l = c->l_cpy_loop >= 0 ? c->l_cpy_loop : new_lbl(c);
        l2 = new_lbl(c), l3 = new_lbl(c);
        emit_ts(c, R_SLO);
        x_move(c, R_SHI, R_PHI);
        x_ix(c, AGC_REG_Q, OP_CA(0u), 0);
        emit_ts(c, R_XN);
        emit(c, OP_INCR(AGC_REG_Q));
        x_save_q(c, R_XQ);
        bind_lbl(c, l);
        x_move(c, R_XRL, R_DLO);
        x_move(c, R_XRH, R_DHI);
        bind_lbl(c, l3);
        x_count(c, R_XN, l2);
        x_get_pair(c, R_SLO, R_SHI);
        x_tc(c, XH_LD);
        x_tc(c, XH_ST);
        x_inc_pair(c, R_SLO, R_SHI);
        x_inc_pair(c, R_DLO, R_DHI);
        x_tcf(c, l3);
        bind_lbl(c, l2);
        x_get_pair(c, R_XRL, R_XRH);
        x_ret_q(c, R_XQ);
    }

    if (x_begin(c, XH_PIDX)) { /* 積んだ番地 + A x 続く 1 語 */
        emit_ts(c, R_XV);
        emit(c, OP_INCR(R_SP));
        emit(c, OP_INCR(R_SP));
        x_ix(c, R_SP, OP_CA(0u), -1);
        emit_ts(c, R_PHI);
        x_ix(c, R_SP, OP_CA(0u), 0);
        emit_ts(c, R_LHS);
        emit(c, OP_CA(R_XV));
        c->need_x[XH_PIDXL] = true;
    }
    if (x_begin(c, XH_PIDXL)) { /* (R_LHS, PHI) + A x 続く 1 語 */
        l = new_lbl(c), l2 = new_lbl(c);
        emit_ts(c, R_XV);
        x_ix(c, AGC_REG_Q, OP_CA(0u), 0);
        emit(c, OP_INCR(AGC_REG_Q));
        emit(c, OP_EXTEND);
        emit(c, EXT_MP(R_XV));
        emit(c, OP_AD(R_PHI)); /* 上の 14 ビット。1 の補数の -0 は +0 に直す */
        x_bzf(c, l);
        x_tcf(c, l2);
        bind_lbl(c, l);
        emit(c, OP_CA(AGC_REG_ZERO));
        bind_lbl(c, l2);
        emit_ts(c, R_PHI);
        x_move(c, R_POFF, AGC_REG_L);
        emit(c, OP_CA(R_LHS));
        c->need_x[XH_PADD] = true;
        x_tcf(c, c->lbl_x[XH_PADD]);
    }
    if (x_begin(c, XH_PADD_I)) { /* (A, PHI) + 続く 1 語 */
        emit_ts(c, R_XLO);
        x_ix(c, AGC_REG_Q, OP_CA(0u), 0);
        emit_ts(c, R_POFF);
        emit(c, OP_INCR(AGC_REG_Q));
        emit(c, OP_CA(R_XLO));
        c->need_x[XH_PADD] = true;
    }
    if (x_begin(c, XH_PADD)) { /* (A, PHI) + R_POFF */
        int l_pos = new_lbl(c), l_neg = new_lbl(c), l_zero = new_lbl(c);
        l = new_lbl(c);
        emit(c, OP_AD(R_POFF));
        emit_ts(c, R_XLO); /* 14 ビットをあふれたら、残りが入って次を飛ばす */
        x_tcf(c, l);
        emit(c, OP_INCR(R_PHI));
        bind_lbl(c, l_pos);
        emit(c, OP_CA(R_XLO));
        emit(c, OP_RETURN);
        bind_lbl(c, l);
        emit(c, OP_CCS(R_XLO));
        x_tcf(c, l_pos);
        x_tcf(c, l_zero);
        x_tcf(c, l_neg);
        bind_lbl(c, l_zero);
        emit(c, OP_CA(AGC_REG_ZERO));
        emit(c, OP_RETURN);
        bind_lbl(c, l_neg); /* 前のページへ */
        emit(c, OP_CCS(R_PHI));
        emit_ts(c, R_PHI); /* 0 ページより前なら、そのまま */
        emit(c, OP_CA(R_XLO));
        x_mask(c, 037777u);
        x_ad_k(c, 1);
        emit(c, OP_RETURN);
    }

    if (x_begin(c, XH_PCMP)) { /* 積んだ番地 - (A, PHI) の符号を R_T0 に */
        l = new_lbl(c);
        emit_ts(c, R_XLO);
        emit(c, OP_INCR(R_SP));
        emit(c, OP_INCR(R_SP));
        emit(c, OP_CS(R_PHI));
        x_ix(c, R_SP, OP_AD(0u), -1);
        x_bzf(c, l);
        emit_ts(c, R_T0);
        emit(c, OP_RETURN);
        bind_lbl(c, l);
        emit(c, OP_CS(R_XLO));
        x_ix(c, R_SP, OP_AD(0u), 0);
        emit_ts(c, R_T0);
        emit(c, OP_RETURN);
    }

    if (x_begin(c, XH_PDIFF)) { /* (積んだ番地 - (A, PHI)) / 続く 1 語 */
        emit_ts(c, R_XLO);
        x_ix(c, AGC_REG_Q, OP_CA(0u), 0);
        emit_ts(c, R_XV);
        emit(c, OP_INCR(AGC_REG_Q));
        emit(c, OP_INCR(R_SP));
        emit(c, OP_INCR(R_SP));
        emit(c, OP_CS(R_XLO));
        x_ix(c, R_SP, OP_AD(0u), 0);
        emit_ts(c, AGC_REG_L);
        emit(c, OP_CS(R_PHI));
        x_ix(c, R_SP, OP_AD(0u), -1);
        emit(c, OP_EXTEND);
        emit(c, EXT_DV(R_XV));
        c->need_canon = true;
        emit_fixup(c, 010000u, c->lbl_canon);
    }

    if (x_begin(c, XH_PTST)) { /* NULL なら 0、ほかは 1（R_T0 にも） */
        l = new_lbl(c);
        emit(c, OP_AD(R_PHI));
        x_bzf(c, l);
        emit_load_const(c, 1);
        emit_ts(c, R_T0);
        emit(c, OP_RETURN);
        bind_lbl(c, l);
        emit(c, OP_CA(AGC_REG_ZERO));
        emit_ts(c, R_T0);
        emit(c, OP_RETURN);
    }

    if (x_begin(c, XH_ST_POP)) { /* A を、積んだ番地へ */
        emit_ts(c, R_XV);
        emit(c, OP_INCR(R_SP));
        emit(c, OP_INCR(R_SP));
        x_ix(c, R_SP, OP_CA(0u), -1);
        emit_ts(c, R_DHI);
        x_ix(c, R_SP, OP_CA(0u), 0);
        emit_ts(c, R_DLO);
        emit(c, OP_CA(R_XV));
        c->need_x[XH_ST] = true;
    }
    if (x_begin(c, XH_ST)) { /* A を D へ（A は保つ） */
        emit_ts(c, R_XV);
        emit(c, OP_CA(R_DLO));
        x_window(c, R_DLO, R_DHI);
        emit_ts(c, R_XT);
        emit(c, OP_CA(R_XV));
        x_ix(c, R_XT, OP_TS(01400u), 0);
        emit(c, OP_RETURN);
    }

    if (x_begin(c, XH_ST2_POP)) { /* (A, PHI) を、積んだ番地へ */
        emit_ts(c, R_XV);
        emit(c, OP_INCR(R_SP));
        emit(c, OP_INCR(R_SP));
        x_ix(c, R_SP, OP_CA(0u), -1);
        emit_ts(c, R_DHI);
        x_ix(c, R_SP, OP_CA(0u), 0);
        emit_ts(c, R_DLO);
        emit(c, OP_CA(R_XV));
        c->need_x[XH_ST2] = true;
    }
    if (x_begin(c, XH_ST2)) { /* (A, PHI) を D へ（どちらも保つ） */
        l = new_lbl(c);
        emit_ts(c, R_XV);
        emit(c, OP_CA(R_DLO));
        x_window(c, R_DLO, R_DHI);
        emit_ts(c, R_XT);
        emit(c, OP_CA(R_XV));
        x_ix(c, R_XT, OP_TS(01400u), 0);
        emit(c, OP_CA(R_XT));
        x_ad_k(c, -0377);
        x_bzf(c, l);
        emit(c, OP_CA(R_PHI));
        x_ix(c, R_XT, OP_TS(01401u), 0);
        emit(c, OP_CA(R_XV));
        emit(c, OP_RETURN);
        bind_lbl(c, l); /* 2 語目が次のバンク（奇数番地のときだけ） */
        emit(c, OP_INCR(R_DLO));
        emit(c, OP_CA(R_DLO));
        emit(c, OP_AD(R_DHI));
        emit_ts(c, AGC_REG_EB);
        emit(c, OP_CA(R_PHI));
        emit_ts(c, 01400u);
        emit(c, OP_CA(R_XV));
        emit(c, OP_RETURN);
    }

    if (x_begin(c, XH_LD2)) { /* (A, PHI) の RAM の 2 語を (A, PHI) に */
        l = new_lbl(c);
        emit_ts(c, R_XLO);
        x_window(c, R_XLO, R_PHI);
        emit_ts(c, R_XT);
        x_ad_k(c, -0377);
        x_bzf(c, l);
        x_ix(c, R_XT, OP_CA(01401u), 0);
        emit_ts(c, R_PHI);
        x_ix(c, R_XT, OP_CA(01400u), 0);
        emit(c, OP_RETURN);
        bind_lbl(c, l);
        emit(c, OP_CA(01777u));
        emit_ts(c, R_XV);
        emit(c, OP_INCR(R_XLO));
        emit(c, OP_CA(R_XLO));
        emit(c, OP_AD(R_PHI));
        emit_ts(c, AGC_REG_EB);
        emit(c, OP_CA(01400u));
        emit_ts(c, R_PHI);
        emit(c, OP_CA(R_XV));
        emit(c, OP_RETURN);
    }

    if (c->need_x[XH_LD] || c->need_x[XH_LDR]) {
        int l_ram = new_lbl(c), l_even = new_lbl(c);
        if (x_begin(c, XH_LD)) { /* (A, PHI) の 1 語を A に（RAM でも ROM でも） */
            emit_ts(c, R_XLO);
            emit(c, OP_CA(R_PHI));
            x_mask(c, 4u);
            x_bzf(c, l_ram);
            emit(c, OP_CA(R_PHI));
            x_mask(c, 1u);
            x_bzf(c, l_even);
            emit_fixup(c, 030000u, const_lbl_w15(c, 040000u));
            bind_lbl(c, l_even);
            emit(c, OP_AD(R_XLO)); /* FCADR にして、far_ld に任せる */
            c->need_far_ld = true;
            x_tcf(c, c->lbl_far_ld);
        }
        if (x_begin(c, XH_LDR)) emit_ts(c, R_XLO); /* RAM と分かっているとき */
        bind_lbl(c, l_ram);
        emit(c, OP_CA(R_XLO));
        x_window(c, R_XLO, R_PHI);
        emit(c, OP_INDEX(AGC_REG_A));
        emit(c, OP_CA(01400u));
        emit(c, OP_RETURN);
    }

    if (x_begin(c, XH_PUSH2)) {
        x_ix(c, R_SP, OP_TS(0u), 0);
        emit(c, OP_CA(R_PHI));
        x_ix(c, R_SP, OP_TS(0u), -1);
        emit(c, OP_CA(R_SP));
        x_ad_k(c, -2);
        emit_ts(c, R_SP);
        emit(c, OP_RETURN);
    }
    if (x_begin(c, XH_POP2)) {
        emit(c, OP_INCR(R_SP));
        emit(c, OP_INCR(R_SP));
        x_ix(c, R_SP, OP_CA(0u), -1);
        emit_ts(c, R_PHI);
        x_ix(c, R_SP, OP_CA(0u), 0);
        emit(c, OP_RETURN);
    }
    if (x_begin(c, XH_W0)) { /* 1 語の値を番地に */
        emit_ts(c, R_XLO);
        emit(c, OP_CA(AGC_REG_ZERO));
        emit_ts(c, R_PHI);
        emit(c, OP_CA(R_XLO));
        emit(c, OP_RETURN);
    }

    if (x_begin(c, XH_ENTER)) { /* A = 呼び手の Q、続く 1 語 = -(局所の語数) */
        x_ix(c, R_SP, OP_TS(0u), 0);
        emit(c, OP_CA(R_FP));
        x_ix(c, R_SP, OP_TS(0u), -1);
        emit(c, OP_CA(R_SP));
        x_ad_k(c, -2);
        emit_ts(c, R_FP);
        x_ix(c, AGC_REG_Q, OP_AD(0u), 0);
        emit_ts(c, R_SP);
        emit(c, OP_INCR(AGC_REG_Q));
        emit(c, OP_RETURN);
    }
    if (x_begin(c, XH_LEAVE)) { /* TCF で来る。A（と R_PHI）が戻り値 */
        emit_ts(c, R_RES);
        emit(c, OP_CA(R_FP));
        x_ad_k(c, 2);
        emit_ts(c, R_SP);
        x_ix(c, R_SP, OP_CA(0u), 0);
        emit_ts(c, AGC_REG_Q);
        x_ix(c, R_SP, OP_CA(0u), -1);
        emit_ts(c, R_FP);
        emit(c, OP_CA(R_RES));
        emit(c, OP_RETURN);
    }
}
