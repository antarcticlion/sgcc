// target_6809_gen.inc — 6809 のコード生成（式・文・関数・データ） (MIT License)
typedef sgcc_node_t node_t;
typedef sgcc_type_t type_t;

static void gen(m09_ctx_t *c, const node_t *n, int sz);
static void gen_x(m09_ctx_t *c, const node_t *n);
static void gen_void(m09_ctx_t *c, const node_t *n);
static void gen_stmt(m09_ctx_t *c, const node_t *n);
static void gen_branch(m09_ctx_t *c, const node_t *n, bool on, int lab);
static void gen_assign(m09_ctx_t *c, const node_t *n, int sz);

// ---- 型 ----
static bool ty_agg(const type_t *t) { // 番地で扱う型
    if (!t) return false;
    switch (t->kind) {
    case TY_STRUCT: case TY_UNION: case TY_ARRAY: case TY_FUNC: case TY_LLONG: case TY_FLOAT:
    case TY_DOUBLE: case TY_COMPLEX: return true;
    default: return false;
    }
}
static int vs(const type_t *t) { // 値の大きさ（void は 0、番地で扱う型は番地の 2）
    if (!t || ty_agg(t)) return 2;
    if (t->kind == TY_VOID) return 0;
    return (t->size <= 1) ? 1 : (t->size <= 2) ? 2 : 4;
}
static bool ty_uns(const type_t *t) {
    return t && (t->is_unsigned || t->kind == TY_PTR || t->kind == TY_BOOL || ty_agg(t));
}
static bool is_num(const node_t *n) { return n && n->kind == ND_NUM && !ty_agg(n->ty); }
static int32_t num_val(const node_t *n) { // 型の幅に合わせた値
    const int64_t v = n->ival;
    if (n->ty && n->ty->kind == TY_BOOL) return v != 0;
    switch (vs(n->ty)) {
    case 1: return ty_uns(n->ty) ? (int32_t)(uint8_t)v : (int32_t)(int8_t)v;
    case 2: return ty_uns(n->ty) ? (int32_t)(uint16_t)v : (int32_t)(int16_t)v;
    default: return (int32_t)(uint32_t)v;
    }
}
static bool is_bool(const type_t *t) { return t && t->kind == TY_BOOL; }
// 下位 sz バイトだけを使うとき、関係のない変換を外す
static const node_t *low_of(const node_t *n, int sz) {
    while (n && n->kind == ND_CAST && n->lhs && !is_bool(n->ty) && !ty_agg(n->ty) && !ty_agg(n->lhs->ty) &&
           vs(n->ty) >= sz && vs(n->lhs->ty) >= sz) n = n->lhs;
    return n;
}
static int reg_of(const sgcc_obj_t *v) { return v->reg == 1 ? XR_U : v->reg == 2 ? XR_Y : -1; }
static int var_reg(const node_t *n) { // レジスタに置いた変数なら XR_*
    return (n && n->kind == ND_VAR && n->var && n->var->is_local) ? reg_of(n->var) : -1;
}
static int tfr_of(int xr) { return xr == XR_U ? T_U : xr == XR_Y ? T_Y : xr == XR_X ? T_X : T_S; }

// ---- 番地の分解 ----
typedef struct {
    int kind; // 0 = 変数 var、1 = 数、2 = 式 e（16 ビットの値）
    const sgcc_obj_t *var;
    const node_t *e;
    int32_t off;
} split_t;
static split_t addr_split(const node_t *n, bool value) {
    split_t s = {2, NULL, n, 0};
    if (!n) return s;
    if (value) {
        switch (n->kind) {
        case ND_NUM: s.kind = 1; s.e = NULL; s.off = (int32_t)(uint16_t)n->ival; return s;
        case ND_ADDR: return addr_split(n->lhs, false);
        case ND_CAST:
            if (n->lhs && !is_bool(n->ty) && vs(n->ty) == 2 && !ty_agg(n->ty) && vs(n->lhs->ty) == 2 && !is_bool(n->lhs->ty))
                return addr_split(n->lhs, true);
            return s;
        case ND_ADD: case ND_SUB: {
            if (vs(n->ty) != 2) return s;
            const node_t *l = n->lhs, *r = n->rhs;
            if (n->kind == ND_ADD && is_num(l) && !is_num(r)) { const node_t *t = l; l = r; r = t; }
            if (!is_num(r) || vs(l->ty) != 2) return s;
            s = addr_split(l, true);
            s.off = (int32_t)(int16_t)(s.off + (n->kind == ND_ADD ? num_val(r) : -num_val(r)));
            return s;
        }
        case ND_VAR: case ND_MEMBER: case ND_DEREF: case ND_CPART:
            if (ty_agg(n->ty)) return addr_split(n, false);
            return s;
        default: return s;
        }
    }
    switch (n->kind) {
    case ND_VAR:
        if (!n->var) return s;
        s.kind = 0;
        s.var = n->var;
        s.e = NULL;
        return s;
    case ND_MEMBER:
        s = addr_split(n->lhs, false);
        s.off = (int32_t)(int16_t)(s.off + n->member->offset);
        return s;
    case ND_DEREF: return addr_split(n->lhs, true);
    case ND_CPART:
        s = addr_split(n->lhs, true);
        if (n->ival) s.off += (n->lhs->ty && n->lhs->ty->base) ? n->lhs->ty->base->size : 8;
        return s;
    default: return s; // 構造体を返す呼び出しなど: 値が番地
    }
}
static bool is_scalar_lv(const node_t *n) { // 記憶場所から読む 1・2・4 バイトの値
    return n && (n->kind == ND_VAR || n->kind == ND_DEREF || n->kind == ND_MEMBER || n->kind == ND_CPART) && !ty_agg(n->ty) &&
           vs(n->ty) > 0 && !(n->kind == ND_VAR && n->var && n->var->is_func);
}
// p++ / p-- の形（値は古い p）: 変数の節と増える分
static const node_t *post_step(const node_t *n, int32_t *k) {
    while (n && n->kind == ND_CAST && vs(n->ty) == 2 && !is_bool(n->ty) && !ty_agg(n->ty) && vs(n->lhs->ty) == 2) n = n->lhs;
    if (!n || (n->kind != ND_ADD && n->kind != ND_SUB) || vs(n->ty) != 2 || !is_num(n->rhs)) return NULL;
    const node_t *a = n->lhs;
    if (!a || a->kind != ND_ASSIGN || !a->lhs || a->lhs->kind != ND_VAR || vs(a->lhs->ty) != 2 || ty_agg(a->lhs->ty)) return NULL;
    const split_t s = addr_split(a->rhs, true);
    if (s.kind != 2 || !s.e || s.e->kind != ND_VAR || s.e->var != a->lhs->var) return NULL;
    const int32_t back = (int32_t)(int16_t)(n->kind == ND_ADD ? num_val(n->rhs) : -num_val(n->rhs));
    if ((int16_t)(back + s.off) != 0) return NULL;
    *k = (int32_t)(int16_t)s.off;
    return a->lhs;
}
// ++p / p += k の形（値は新しい p）
static const node_t *pre_step(const node_t *n, int32_t *k) {
    if (!n || n->kind != ND_ASSIGN || !n->lhs || n->lhs->kind != ND_VAR || vs(n->lhs->ty) != 2 || ty_agg(n->lhs->ty)) return NULL;
    const split_t s = addr_split(n->rhs, true);
    if (s.kind != 2 || !s.e || s.e->kind != ND_VAR || s.e->var != n->lhs->var) return NULL;
    *k = (int32_t)(int16_t)s.off;
    return n->lhs;
}

static m09_ea_t var_ea(m09_ctx_t *c, const sgcc_obj_t *v, int32_t off) {
    if (v->is_local) {
        m09_ea_t e = ea_new(EM_FRM, 0, v->offset + off, -1);
        e.priv = !v->cg_taken && !ty_agg(v->ty);
        return e;
    }
    return ea_new(EM_SYM, 0, off, m09_sym(c, v->name));
}

// ---- 番地の計算。flags: EA_ACC = D,X などを許す、EA_IND = [ea] を許す ----
enum { EA_ACC = 1, EA_IND = 2 };
static int ea_class(m09_ctx_t *c, const node_t *n, int flags);
static int ptr_class(m09_ctx_t *c, split_t s, int flags);
static int xv_class(m09_ctx_t *c, const node_t *e) { // 値を X に入れるのに、1 = X だけ、2 = D も壊す
    const int k = ptr_class(c, addr_split(e, true), 0);
    return k < 1 ? 1 : k;
}
// 足し算の添字の形: どちらを番地の側にするか
typedef struct { const node_t *p, *i; } pair_t;
static bool idx_pair(const node_t *b, pair_t *o) {
    if (!b || b->kind != ND_ADD || vs(b->ty) != 2 || ty_agg(b->ty)) return false;
    o->p = b->lhs;
    o->i = b->rhs;
    if (vs(o->p->ty) != 2 || vs(o->i->ty) > 2 || vs(o->i->ty) < 1) {
        o->p = b->rhs;
        o->i = b->lhs;
        if (vs(o->p->ty) != 2 || vs(o->i->ty) > 2 || vs(o->i->ty) < 1) return false;
    } else if (addr_split(o->i, true).kind == 0 && addr_split(o->p, true).kind != 0 && vs(o->i->ty) == 2) {
        const node_t *t = o->p;
        o->p = o->i;
        o->i = t;
    }
    return true;
}
static bool flat_sym_idx(m09_ctx_t *c, const node_t *p, split_t *sp) { // 記号,X が使える（フラットの大域の番地）
    if (c->os9) return false;
    *sp = addr_split(p, true);
    return (sp->kind == 0 && !sp->var->is_local) || sp->kind == 1;
}
static int ptr_class(m09_ctx_t *c, split_t s, int flags) {
    if (s.kind != 2) return 0;
    if (var_reg(s.e) >= 0) return 0;
    pair_t pr;
    if (idx_pair(s.e, &pr)) {
        split_t sp;
        if (flat_sym_idx(c, pr.p, &sp) && vs(pr.i->ty) == 2) {
            if (var_reg(low_of(pr.i, 2)) >= 0) return 0;
            return xv_class(c, pr.i) == 1 ? 1 : 2;
        }
        return 2;
    }
    if (is_scalar_lv(s.e) && vs(s.e->ty) == 2) {
        int32_t k;
        if (s.e->kind == ND_DEREF && post_step(s.e->lhs, &k)) return 1;
        const int q = ea_class(c, s.e, EA_ACC);
        if (q == 0 && (flags & EA_IND) && s.off == 0) return 0;
        return q < 1 ? 1 : q;
    }
    int32_t k;
    if (pre_step(s.e, &k) || post_step(s.e, &k)) return 1;
    return 2;
}
static int ea_class(m09_ctx_t *c, const node_t *n, int flags) { // 0 = 何も壊さない、1 = X、2 = D と X
    return ptr_class(c, addr_split(n, false), flags);
}

static void lea_ea(m09_ctx_t *c, m09_ea_t e) { // ea の番地を X へ
    if (e.mode == EM_IX && e.reg == XR_X && !e.acc && !e.inc && !e.ind && e.off == 0 && e.sym < 0) return;
    if (e.ind) { e.ind = false; ope(c, O_LDX, e); return; }
    if (e.mode == EM_ABS) { opi(c, O_LDX, e.off); return; }
    if (e.mode == EM_SYM && !c->os9) { e.mode = EM_IMM; ope(c, O_LDX, e); return; }
    if (e.mode == EM_IX && !e.acc && e.off == 0 && e.sym < 0) { m09_tfr(c, tfr_of(e.reg), T_X); return; }
    ope(c, O_LEAX, e);
}
// 1 バイトで足りる添字か。*uns にその符号
static const node_t *idx8(const node_t *i, bool *uns) {
    while (i->kind == ND_CAST && !is_bool(i->ty) && !ty_agg(i->ty) && !ty_agg(i->lhs->ty) && vs(i->lhs->ty) > 0 &&
           (vs(i->lhs->ty) < vs(i->ty) || (vs(i->lhs->ty) == vs(i->ty) && vs(i->ty) > 1))) i = i->lhs;
    if (vs(i->ty) != 1 || ty_agg(i->ty)) return NULL;
    *uns = ty_uns(i->ty);
    return i;
}
static void step_var(m09_ctx_t *c, const node_t *v, int32_t k, bool post) { // X = 変数、変数 += k（post なら古い値）
    const int r = var_reg(v);
    if (r >= 0) {
        if (post) m09_tfr(c, tfr_of(r), T_X);
        if (k) ope(c, r == XR_U ? O_LEAU : O_LEAY, ea_ix(r, k));
        if (!post) m09_tfr(c, tfr_of(r), T_X);
        return;
    }
    const m09_ea_t m = var_ea(c, v->var, 0);
    ope(c, O_LDX, m);
    ope(c, O_LEAX, ea_ix(XR_X, k));
    ope(c, O_STX, m);
    if (post) ope(c, O_LEAX, ea_ix(XR_X, -k));
}
static m09_ea_t ptr_ea(m09_ctx_t *c, split_t s, int flags);
static m09_ea_t gen_ea(m09_ctx_t *c, const node_t *n, int flags) { return ptr_ea(c, addr_split(n, false), flags); }
static m09_ea_t ptr_ea(m09_ctx_t *c, split_t s, int flags) {
    if (s.kind == 0) {
        if (s.var->is_local && reg_of(s.var) >= 0) { m09_err(c, 0, "internal: address of a register variable"); return ea_imm(0); }
        return var_ea(c, s.var, s.off);
    }
    if (s.kind == 1) return ea_new(EM_ABS, 0, s.off, -1);
    const node_t *b = s.e;
    const int r = var_reg(b);
    if (r >= 0) return ea_ix(r, s.off);
    pair_t pr;
    if (idx_pair(b, &pr)) {
        split_t sp;
        bool u8 = false;
        const node_t *const i8 = idx8(pr.i, &u8);
        if (flat_sym_idx(c, pr.p, &sp) && vs(pr.i->ty) == 2) {
            m09_ea_t e = (sp.kind == 1) ? ea_ix(XR_X, sp.off + s.off) : ea_new(EM_IX, XR_X, sp.off + s.off, m09_sym(c, sp.var->name));
            const int ri = var_reg(low_of(pr.i, 2));
            if (ri >= 0) { e.reg = (uint8_t)ri; return e; }
            if (sp.kind == 1) { // 数 + 添字
                gen_x(c, pr.i);
                return e;
            }
            if (!i8 && (!(flags & EA_ACC) || xv_class(c, pr.i) == 1)) { gen_x(c, pr.i); return e; }
        }
        const int pc = xv_class(c, pr.p), pr_r = var_reg(low_of(pr.p, 2));
        sp = addr_split(pr.p, true);
        if (i8 && (pr_r >= 0 || pc == 1)) {
            gen(c, i8, 1);
            if (!u8) { // B,R は符号つき
                if (pr_r < 0) gen_x(c, pr.p);
                const int q = pr_r >= 0 ? pr_r : XR_X;
                if (s.off == 0 && (flags & EA_ACC)) return ea_acc(AC_B, q);
                ope(c, O_LEAX, ea_acc(AC_B, q));
                return ea_ix(XR_X, s.off);
            }
            gen_x(c, pr.p);
            op0(c, O_ABX);
            return ea_ix(XR_X, s.off);
        }
        if (pr_r >= 0 || (sp.kind == 2 && var_reg(sp.e) >= 0)) { // ポインタが U / Y
            const int q = pr_r >= 0 ? pr_r : var_reg(sp.e);
            const int32_t k = (int32_t)(int16_t)(s.off + (pr_r >= 0 ? 0 : sp.off));
            gen(c, pr.i, 2);
            if (k == 0 && (flags & EA_ACC)) return ea_acc(AC_D, q);
            ope(c, O_LEAX, ea_acc(AC_D, q));
            return ea_ix(XR_X, k);
        }
        if (sp.kind == 0 && sp.var->is_local) { // 局所の配列
            gen(c, pr.i, 2);
            if (c->ufp) {
                ope(c, O_LEAX, ea_acc(AC_D, XR_U));
                return ea_ix(XR_X, sp.var->offset + sp.off + s.off);
            }
            ope(c, O_LEAX, ea_acc(AC_D, XR_S));
            return ea_ix(XR_X, sp.var->offset + sp.off + s.off + c->depth);
        }
        if (pc == 1) {
            gen(c, pr.i, 2);
            gen_x(c, pr.p);
        } else if (xv_class(c, pr.i) == 1 && vs(pr.i->ty) == 2) {
            gen(c, pr.p, 2);
            gen_x(c, pr.i);
        } else {
            gen(c, pr.i, 2);
            m09_push(c, PM_D);
            gen_x(c, pr.p);
            m09_pull(c, PM_D);
        }
        if (s.off == 0 && (flags & EA_ACC)) return ea_acc(AC_D, XR_X);
        ope(c, O_LEAX, ea_acc(AC_D, XR_X));
        return ea_ix(XR_X, s.off);
    }
    int32_t k;
    const node_t *v;
    if (is_scalar_lv(b) && vs(b->ty) == 2) {
        if (b->kind == ND_DEREF && (v = post_step(b->lhs, &k)) != NULL) { // **p++ など
            step_var(c, v, k, true);
            ope(c, O_LDX, ea_ix(XR_X, 0));
            return ea_ix(XR_X, s.off);
        }
        const bool leaf = ea_class(c, b, 0) == 0;
        m09_ea_t e = gen_ea(c, b, EA_ACC);
        if (leaf && (flags & EA_IND) && s.off == 0 && !e.acc) { e.ind = true; return e; }
        ope(c, O_LDX, e);
        return ea_ix(XR_X, s.off);
    }
    if ((v = pre_step(b, &k)) != NULL) {
        step_var(c, v, k, false);
        return var_reg(v) >= 0 ? (ope(c, O_LEAX, ea_ix(XR_X, 0)), c->nins--, ea_ix(XR_X, s.off)) : ea_ix(XR_X, s.off);
    }
    if ((v = post_step(b, &k)) != NULL) {
        step_var(c, v, k, true);
        return ea_ix(XR_X, s.off);
    }
    if (ty_agg(b->ty)) gen_x(c, b);
    else {
        gen(c, b, 2);
        m09_tfr(c, T_D, T_X);
    }
    return ea_ix(XR_X, s.off);
}
static void gen_call(m09_ctx_t *c, const node_t *n);
static void gen_cond_x(m09_ctx_t *c, const node_t *n) {
    const int l1 = m09_newlab(c), l2 = m09_newlab(c);
    gen_branch(c, n->cond, false, l1);
    gen_x(c, n->then_br);
    m09_br(c, O_BRA, l2);
    m09_label(c, l1);
    gen_x(c, n->else_br);
    m09_label(c, l2);
}
// 16 ビットの値（番地で扱う型は番地）を X へ
static void gen_x(m09_ctx_t *c, const node_t *n) {
    if (c->diag->has_error) return;
    if (ty_agg(n->ty)) {
        switch (n->kind) {
        case ND_CALL: gen_call(c, n); return; // X に番地
        case ND_COND: gen_cond_x(c, n); return;
        case ND_COMMA: gen_void(c, n->lhs); gen_x(c, n->rhs); return;
        case ND_ASSIGN: gen_assign(c, n, 2); return;
        case ND_CAST: gen_x(c, n->lhs); return;
        case ND_STMT_EXPR:
            for (const node_t *s = n->body; s; s = s->next) {
                if (!s->next && s->kind == ND_EXPR_STMT) gen_x(c, s->lhs);
                else gen_stmt(c, s);
            }
            return;
        case ND_VAR: case ND_MEMBER: case ND_DEREF: case ND_CPART: case ND_ADDR: break;
        default: m09_err(c, n->line, "unsupported aggregate expression %d", (int)n->kind); return;
        }
    }
    if (vs(n->ty) == 2) {
        const split_t s = addr_split(n, true);
        if (!(s.kind == 2 && s.off == 0 && s.e == n && !is_scalar_lv(n) && var_reg(n) < 0)) { // そのままなら下の一般形へ
            lea_ea(c, ptr_ea(c, s, EA_ACC));
            return;
        }
        pair_t pr;
        int32_t k;
        if (idx_pair(n, &pr) || pre_step(n, &k) || post_step(n, &k)) { lea_ea(c, ptr_ea(c, s, EA_ACC)); return; }
    }
    gen(c, n, 2);
    m09_tfr(c, T_D, T_X);
}

// ---- 幅の変換 ----
static void ext_sz(m09_ctx_t *c, int from, int to, bool uns) {
    if (from >= to) return;
    if (from == 1) op0(c, uns ? O_CLRA : O_SEX);
    if (to == 4) {
        if (uns) opi(c, O_LDX, 0);
        else m09_call(c, "__m09_sext");
    }
}
static void gen_imm(m09_ctx_t *c, int32_t v, int sz) {
    if (sz == 1) { if ((v & 0xFF) == 0) op0(c, O_CLRB); else opi(c, O_LDB, v & 0xFF); return; }
    if (sz == 4) opi(c, O_LDX, (int32_t)((uint32_t)v >> 16));
    opi(c, O_LDD, v & 0xFFFF);
}
static void load_ea(m09_ctx_t *c, m09_ea_t e, int s, int sz, bool uns) { // 大きさ s の場所から sz だけ要る
    if (sz <= s) {
        if (sz == 1) ope(c, O_LDB, ea_at(e, s - 1));
        else if (sz == 2) ope(c, O_LDD, ea_at(e, s - 2));
        else { ope(c, O_LDD, ea_at(e, 2)); ope(c, O_LDX, e); }
        return;
    }
    ope(c, s == 1 ? O_LDB : O_LDD, e);
    ext_sz(c, s, sz, uns);
}
static void gen_load(m09_ctx_t *c, const node_t *n, int sz) {
    const int s = vs(n->ty);
    const bool u = ty_uns(n->ty);
    const int r = var_reg(n);
    if (r >= 0) {
        m09_tfr(c, tfr_of(r), T_D);
        ext_sz(c, 2, sz, u);
        return;
    }
    int32_t k;
    const node_t *const v = (n->kind == ND_DEREF && s <= 2) ? post_step(n->lhs, &k) : NULL;
    if (v) { // *p++
        int q = var_reg(v);
        const m09_ea_t m = (q < 0) ? var_ea(c, v->var, 0) : ea_imm(0);
        const bool mem = (q < 0), aut = (k == 1 || k == 2);
        if (mem) { ope(c, O_LDX, m); q = XR_X; }
        ope(c, s == 1 ? O_LDB : O_LDD, aut ? ea_inc(q, k) : ea_ix(q, 0));
        if (!aut) ope(c, q == XR_X ? O_LEAX : q == XR_U ? O_LEAU : O_LEAY, ea_ix(q, k));
        if (mem) ope(c, O_STX, m);
        ext_sz(c, s, sz, u);
        return;
    }
    const bool whole = (sz >= s) && s <= 2;
    load_ea(c, gen_ea(c, n, whole ? (EA_ACC | EA_IND) : 0), s, sz, u);
}

// ---- 直にオペランドにできるもの ----
// 0 = できない、1 = 何も壊さず、2 = X だけ壊して。sz は演算の幅、*w は場所の幅（符号なしの 1 なら上位は 0）
static int opnd_kind(m09_ctx_t *c, const node_t *n, int sz, int *w) {
    *w = sz;
    if (is_num(n)) return 1;
    n = low_of(n, sz);
    if (sz == 2 && vs(n->ty) == 2 && !c->os9) { // 大域変数の番地
        const split_t s = addr_split(n, true);
        if (s.kind == 0 && !s.var->is_local) return 1;
        if (s.kind == 1) return 1;
    }
    if (!is_scalar_lv(n)) {
        // (int)(unsigned char の場所)
        if (sz == 2 && n->kind == ND_CAST && vs(n->ty) == 2 && !ty_agg(n->ty) && is_scalar_lv(n->lhs) && vs(n->lhs->ty) == 1 && ty_uns(n->lhs->ty)) n = n->lhs;
        else return 0;
    }
    if (var_reg(n) >= 0) return 0;
    int32_t k;
    if (n->kind == ND_DEREF && post_step(n->lhs, &k)) return 0;
    const int s = vs(n->ty);
    if (s < sz) {
        if (!(s == 1 && sz == 2 && ty_uns(n->ty))) return 0;
        *w = 1;
    }
    const int q = ea_class(c, n, (s <= 2 && *w == s && !c->noind) ? EA_IND : 0);
    return q == 0 ? 1 : (q == 1 && sz <= 2) ? 2 : 0;
}
static m09_ea_t opnd_ea(m09_ctx_t *c, const node_t *n, int sz) { // opnd_kind が 0 でないもの
    if (is_num(n)) return ea_imm(num_val(n));
    n = low_of(n, sz);
    if (sz == 2 && vs(n->ty) == 2 && !c->os9) {
        const split_t s = addr_split(n, true);
        if (s.kind == 0 && !s.var->is_local) return ea_new(EM_IMM, 0, s.off, m09_sym(c, s.var->name));
        if (s.kind == 1) return ea_imm(s.off);
    }
    if (n->kind == ND_CAST) n = n->lhs;
    const int s = vs(n->ty), w = s < sz ? s : sz;
    const m09_ea_t e = gen_ea(c, n, (s <= 2 && w == s && !c->noind) ? EA_IND : 0);
    return (w < s) ? ea_at(e, s - w) : e;
}
static m09_ea_t ea_hi16(m09_ea_t e) { // 32 ビットの上位
    if (e.mode == EM_IMM) e.off = (int32_t)((uint32_t)e.off >> 16);
    return e;
}
static m09_ea_t ea_lo16(m09_ea_t e) {
    if (e.mode == EM_IMM) e.off = (int32_t)((uint32_t)e.off & 0xFFFFu);
    else e.off += 2;
    return e;
}
static m09_ea_t ea_b(m09_ea_t e, int k) { // 16 ビットの上位（0）・下位（1）のバイト
    if (e.mode == EM_IMM) e.off = (k ? e.off : e.off >> 8) & 0xFF;
    else if (e.inc) e.inc = 1; // ,S++ を ,S+ の 2 回に
    else e.off += k;
    return e;
}

// D に対する 16 ビットの論理演算。op は ND_BITAND / OR / XOR
static void logic16(m09_ctx_t *c, int op, m09_ea_t e) {
    const int a = (op == ND_BITAND) ? O_ANDA : (op == ND_BITOR) ? O_ORA : O_EORA;
    const int b = (op == ND_BITAND) ? O_ANDB : (op == ND_BITOR) ? O_ORB : O_EORB;
    for (int k = 0; k < 2; k++) {
        const m09_ea_t h = ea_b(e, k);
        if (e.mode == EM_IMM) {
            const int v = h.off;
            if (op == ND_BITAND) {
                if (v == 0xFF) continue;
                if (v == 0) { op0(c, k ? O_CLRB : O_CLRA); continue; }
            } else if (v == 0) continue;
            else if (op == ND_BITXOR && v == 0xFF) { op0(c, k ? O_COMB : O_COMA); continue; }
        }
        ope(c, k ? b : a, h);
        if (h.inc) c->depth--;
    }
}
// 値 <op>= オペランド（ADD SUB AND OR XOR）。w はオペランドの幅
static void apply(m09_ctx_t *c, int op, m09_ea_t e, int sz, int w) {
    const bool logic = (op == ND_BITAND || op == ND_BITOR || op == ND_BITXOR);
    if (sz == 1) {
        if (e.mode == EM_IMM && !logic) {
            const int v = (op == ND_ADD ? e.off : -e.off) & 0xFF;
            if (v == 1) { op0(c, O_INCB); return; }
            if (v == 0xFF) { op0(c, O_DECB); return; }
        }
        if (e.mode == EM_IMM) e.off &= 0xFF;
        ope(c, op == ND_ADD ? O_ADDB : op == ND_SUB ? O_SUBB : op == ND_BITAND ? O_ANDB : op == ND_BITOR ? O_ORB : O_EORB, e);
        if (e.inc) c->depth -= e.inc;
        return;
    }
    if (sz == 2) {
        if (w == 1) { // 上位は 0
            switch (op) {
            case ND_ADD: ope(c, O_ADDB, e); opi(c, O_ADCA, 0); return;
            case ND_SUB: ope(c, O_SUBB, e); opi(c, O_SBCA, 0); return;
            case ND_BITAND: ope(c, O_ANDB, e); op0(c, O_CLRA); return;
            case ND_BITOR: ope(c, O_ORB, e); return;
            default: ope(c, O_EORB, e); return;
            }
        }
        if (logic) { logic16(c, op, e); return; }
        if (e.mode == EM_IMM) e.off = (e.sym >= 0) ? e.off : e.off & 0xFFFF;
        ope(c, op == ND_ADD ? O_ADDD : O_SUBD, e);
        if (e.inc) c->depth -= e.inc;
        return;
    }
    const m09_ea_t lo = ea_lo16(e), hi = ea_hi16(e);
    if (logic) {
        const int same = (op == ND_BITAND) ? 0xFFFF : 0;
        logic16(c, op, lo);
        if (e.mode == EM_IMM && hi.off == same) return;
        if (e.mode == EM_IMM && op == ND_BITAND && hi.off == 0) { opi(c, O_LDX, 0); return; }
        m09_exg_dx(c);
        logic16(c, op, hi);
        m09_exg_dx(c);
        return;
    }
    if (e.mode == EM_IMM) {
        const int32_t v = (op == ND_ADD) ? e.off : (int32_t)(0u - (uint32_t)e.off);
        const int vh = (int)(((uint32_t)v >> 16) & 0xFFFFu), vl = (int)((uint32_t)v & 0xFFFFu);
        if (vl == 0) { ope(c, O_LEAX, ea_ix(XR_X, (int16_t)vh)); return; }
        opi(c, O_ADDD, vl);
        const int l = m09_newlab(c);
        if (vh != 0xFFFF) { // 桁上がりで +1
            m09_br(c, O_BHS, l);
            ope(c, O_LEAX, ea_ix(XR_X, 1));
            m09_label(c, l);
            if (vh) ope(c, O_LEAX, ea_ix(XR_X, (int16_t)vh));
        } else {
            m09_br(c, O_BLO, l);
            ope(c, O_LEAX, ea_ix(XR_X, -1));
            m09_label(c, l);
        }
        return;
    }
    ope(c, op == ND_ADD ? O_ADDD : O_SUBD, lo);
    m09_exg_dx(c);
    ope(c, op == ND_ADD ? O_ADCB : O_SBCB, ea_b(hi, 1));
    ope(c, op == ND_ADD ? O_ADCA : O_SBCA, hi);
    m09_exg_dx(c);
}
static void push_sz(m09_ctx_t *c, int sz) {
    if (sz == 1) m09_push(c, PM_B);
    else {
        m09_push(c, PM_D);
        if (sz == 4) m09_push(c, PM_X);
    }
}
// 軽い式か（読むだけで、ほかの値を壊さずに済む）
static bool is_simple(m09_ctx_t *c, const node_t *n, int sz) {
    int w;
    return opnd_kind(c, n, sz, &w) == 1;
}
static void gen_bin(m09_ctx_t *c, int op, const node_t *l, const node_t *r, int sz) {
    int w = sz;
    const bool comm = (op != ND_SUB);
    // 2 バイトの論理演算は 1 バイトずつ読むので、[ ] では指せない
    c->noind = sz == 2 && (op == ND_BITAND || op == ND_BITOR || op == ND_BITXOR);
    const bool noind = c->noind;
    int kr = opnd_kind(c, r, sz, &w);
    if (comm && kr == 0) {
        int wl;
        const int kl = opnd_kind(c, l, sz, &wl);
        if (kl) { const node_t *t = l; l = r; r = t; kr = kl; w = wl; }
    } else if (comm && is_num(l) && !is_num(r)) {
        const node_t *t = l;
        l = r;
        r = t;
        kr = 1;
        w = sz;
    }
    c->noind = false;
    if (kr) {
        gen(c, l, sz);
        c->noind = noind;
        const m09_ea_t e = opnd_ea(c, r, sz);
        c->noind = false;
        apply(c, op, e, sz, w);
        return;
    }
    gen(c, r, sz);
    push_sz(c, sz);
    gen(c, l, sz);
    if (sz <= 2) apply(c, op, ea_inc(XR_S, sz), sz, sz);
    else { apply(c, op, ea_ix(XR_S, 0), 4, 4); m09_drop(c, 4); }
}

// ---- シフト・乗除算 ----
static void shl_const(m09_ctx_t *c, int k, int sz) {
    if (sz == 1) {
        if (k >= 8) { op0(c, O_CLRB); return; }
        for (; k; k--) op0(c, O_ASLB);
        return;
    }
    if (sz == 2) {
        if (k >= 16) { opi(c, O_LDD, 0); return; }
        if (k >= 8) {
            m09_tfr(c, T_B, T_A);
            op0(c, O_CLRB);
            for (k -= 8; k; k--) op0(c, O_ASLA);
            return;
        }
        if (k > ((c->opt == SGCC_OS) ? 1 : 3)) {
            char nm[16];
            snprintf(nm, sizeof nm, "__m09_shl%d", k);
            m09_call(c, nm);
            return;
        }
        for (; k; k--) { op0(c, O_ASLB); op0(c, O_ROLA); }
        return;
    }
    if (k >= 32) { opi(c, O_LDD, 0); opi(c, O_LDX, 0); return; }
    if (k >= 16) {
        shl_const(c, k - 16, 2);
        m09_tfr(c, T_D, T_X);
        opi(c, O_LDD, 0);
        return;
    }
    if (k == 0) return;
    if (k == 1) {
        op0(c, O_ASLB); op0(c, O_ROLA);
        m09_exg_dx(c);
        op0(c, O_ROLB); op0(c, O_ROLA);
        m09_exg_dx(c);
        return;
    }
    push_sz(c, 4);
    opi(c, O_LDB, k);
    m09_callp(c, "__m09_shll", 4);
}
static void shr_const(m09_ctx_t *c, int k, int sz, bool uns) { // sz は 2 か 4
    if (sz == 2) {
        if (k >= 16) { if (uns) opi(c, O_LDD, 0); else { m09_tfr(c, T_A, T_B); op0(c, O_SEX); m09_tfr(c, T_A, T_B); } return; }
        if (k >= 8) {
            m09_tfr(c, T_A, T_B);
            op0(c, uns ? O_CLRA : O_SEX);
            for (k -= 8; k; k--) op0(c, uns ? O_LSRB : O_ASRB);
            return;
        }
        if (k > ((c->opt == SGCC_OS) ? 1 : 3)) {
            char nm[16];
            snprintf(nm, sizeof nm, uns ? "__m09_shr%d" : "__m09_sar%d", k);
            m09_call(c, nm);
            return;
        }
        for (; k; k--) { op0(c, uns ? O_LSRA : O_ASRA); op0(c, O_RORB); }
        return;
    }
    if (k == 0) return;
    if (k >= 16) {
        if (k >= 32) k = uns ? 32 : 31;
        m09_tfr(c, T_X, T_D);
        shr_const(c, k - 16, 2, uns);
        ext_sz(c, 2, 4, uns);
        return;
    }
    push_sz(c, 4);
    opi(c, O_LDB, k);
    m09_callp(c, uns ? "__m09_shrl" : "__m09_sarl", 4);
}
static int log2u(uint32_t v) {
    if (v == 0 || (v & (v - 1))) return -1;
    int k = 0;
    while (!((v >> k) & 1u)) k++;
    return k;
}
static bool is_u8(const node_t *n) { // 値が 0..255 に収まる（式の幅は問わない）
    bool u;
    if (is_num(n)) { const int32_t v = num_val(n); return v >= 0 && v <= 255; }
    const node_t *const e = idx8(n, &u);
    return e && u;
}
static void gen8(m09_ctx_t *c, const node_t *n) { // is_u8 の値を B へ
    bool u;
    if (is_num(n)) { gen_imm(c, num_val(n), 1); return; }
    gen(c, idx8(n, &u), 1);
}
static void gen_mul(m09_ctx_t *c, const node_t *l, const node_t *r, int sz) {
    if (is_num(l)) { const node_t *t = l; l = r; r = t; }
    if (is_num(r)) {
        const uint32_t mask = sz == 1 ? 0xFFu : sz == 2 ? 0xFFFFu : 0xFFFFFFFFu;
        const uint32_t k = (uint32_t)num_val(r) & mask;
        const int lg = log2u(k);
        if (k == 0) { gen_void(c, l); gen_imm(c, 0, sz); return; }
        if (lg >= 0) { gen(c, l, sz); shl_const(c, lg, sz); return; }
        if (sz == 2 && !(k < 256 && is_u8(l))) { // (2^a + 1) * 2^b
            int b = 0;
            while (!((k >> b) & 1u)) b++;
            const int a = log2u((k >> b) - 1u);
            if (a > 0 && 4 + 2 * (a + b) <= (c->opt == SGCC_OS ? 8 : 12)) {
                gen(c, l, 2);
                m09_push(c, PM_D);
                for (int i = 0; i < a; i++) { op0(c, O_ASLB); op0(c, O_ROLA); }
                m09_popop(c, O_ADDD, 2);
                for (int i = 0; i < b; i++) { op0(c, O_ASLB); op0(c, O_ROLA); }
                return;
            }
        }
    }
    if (sz == 1 || (sz == 2 && is_u8(l) && is_u8(r))) { // 8 × 8
        int w;
        if (!is_num(r) && is_num(l)) { const node_t *t = l; l = r; r = t; }
        const node_t *rr = r;
        bool u;
        if (sz == 2 && !is_num(r)) rr = idx8(r, &u);
        const int k = opnd_kind(c, rr, 1, &w);
        if (sz == 1) gen(c, l, 1); else gen8(c, l);
        if (k) ope(c, O_LDA, opnd_ea(c, rr, 1));
        else {
            m09_push(c, PM_B);
            gen(c, rr, 1);
            m09_popop(c, O_LDA, 1);
        }
        op0(c, O_MUL);
        return;
    }
    if (sz == 2) {
        int w;
        int k = opnd_kind(c, r, 2, &w);
        if (!(k && w == 2)) {
            int w2;
            const int k2 = opnd_kind(c, l, 2, &w2);
            if (k2 && w2 == 2) { const node_t *t = l; l = r; r = t; k = k2; w = w2; }
        }
        if (k && w == 2) { gen(c, l, 2); ope(c, O_LDX, opnd_ea(c, r, 2)); }
        else if (xv_class(c, r) == 1 && vs(r->ty) == 2) { gen(c, l, 2); gen_x(c, r); }
        else {
            gen(c, r, 2);
            m09_push(c, PM_D);
            gen(c, l, 2);
            m09_pull(c, PM_X);
        }
        m09_call(c, "__m09_mul");
        return;
    }
    gen(c, r, 4);
    push_sz(c, 4);
    gen(c, l, 4);
    m09_callp(c, "__m09_mull", 4);
}
static void gen_div(m09_ctx_t *c, const node_t *n, int sz) { // sz = 2 か 4（型の幅）
    const bool mod = n->kind == ND_MOD, uns = ty_uns(n->ty);
    const node_t *l = n->lhs, *r = n->rhs;
    if (is_num(r)) {
        const int lg = log2u((uint32_t)num_val(r) & (sz == 2 ? 0xFFFFu : 0xFFFFFFFFu));
        if (lg == 0) { gen(c, l, sz); if (mod) { gen_imm(c, 0, sz); } return; }
        if (lg > 0 && uns) {
            gen(c, l, sz);
            if (mod) apply(c, ND_BITAND, ea_imm((int32_t)((1u << lg) - 1u)), sz, sz);
            else shr_const(c, lg, sz, true);
            return;
        }
        if (lg > 0 && lg < 15 && sz == 2 && !mod) { // 負なら切り上げてから右へ
            gen(c, l, 2);
            const int l1 = m09_newlab(c);
            op0(c, O_TSTA);
            m09_br(c, O_BPL, l1);
            opi(c, O_ADDD, (1 << lg) - 1);
            m09_label(c, l1);
            shr_const(c, lg, 2, false);
            return;
        }
    }
    if (sz == 2) {
        int w;
        const int k = opnd_kind(c, r, 2, &w);
        if (k && w == 2) { gen(c, l, 2); ope(c, O_LDX, opnd_ea(c, r, 2)); }
        else if (vs(r->ty) == 2 && xv_class(c, r) == 1) { gen(c, l, 2); gen_x(c, r); }
        else {
            gen(c, r, 2);
            m09_push(c, PM_D);
            gen(c, l, 2);
            m09_pull(c, PM_X);
        }
        m09_call(c, uns ? "__m09_udiv" : "__m09_sdiv");
        if (mod) m09_tfr(c, T_X, T_D);
        return;
    }
    gen(c, r, 4);
    push_sz(c, 4);
    gen(c, l, 4);
    m09_callp(c, mod ? (uns ? "__m09_umodl" : "__m09_smodl") : (uns ? "__m09_udivl" : "__m09_sdivl"), 4);
}
static void gen_shift(m09_ctx_t *c, const node_t *n, int s, int sz) { // s = 型の幅、sz = 要る幅
    const bool uns = ty_uns(n->ty), left = n->kind == ND_SHL;
    if (is_num(n->rhs)) {
        const int k = (int)(num_val(n->rhs) & 0xFF);
        if (left) { gen(c, n->lhs, sz); shl_const(c, k, sz); return; }
        // 場所から読むなら、要るバイトだけを読む
        const node_t *l = n->lhs;
        if (is_scalar_lv(l) && var_reg(l) < 0 && vs(l->ty) == s && (k & 7) == 0 && k / 8 + sz <= s && k > 0 && ea_class(c, l, 0) < 2) {
            const m09_ea_t e = ea_at(gen_ea(c, l, 0), s - k / 8 - sz);
            if (sz == 1) ope(c, O_LDB, e);
            else if (sz == 2) ope(c, O_LDD, e);
            else load_ea(c, e, 4, 4, uns);
            return;
        }
        if (sz == 1 && k < 8 && uns && vs(l->ty) == 2 && idx8(l, &(bool){false}) == NULL) { /* 下の一般形 */ }
        bool u8 = false;
        const node_t *const e8 = idx8(l, &u8);
        if (e8 && u8 && k < 8) { // unsigned char は 8 ビットのまま
            gen(c, e8, 1);
            for (int i = 0; i < k; i++) op0(c, O_LSRB);
            ext_sz(c, 1, sz, true);
            return;
        }
        gen(c, l, s);
        shr_const(c, k, s, uns);
        return;
    }
    if (left && s == 2) sz = 2;
    if (s == 2) {
        gen(c, n->lhs, 2);
        m09_push(c, PM_D);
        gen(c, n->rhs, 1);
        m09_callp(c, left ? "__m09_shl" : uns ? "__m09_shr" : "__m09_sar", 2);
        return;
    }
    gen(c, n->lhs, 4);
    push_sz(c, 4);
    gen(c, n->rhs, 1);
    m09_callp(c, left ? "__m09_shll" : uns ? "__m09_shrl" : "__m09_sarl", 4);
}

// ---- 比較と分岐 ----
// 比較して、成り立つときに飛ぶ分岐の種類を返す
static const node_t *strip_wide(const node_t *n) { // 値を変えない拡張を外す
    while (n->kind == ND_CAST && !is_bool(n->ty) && !ty_agg(n->ty) && !ty_agg(n->lhs->ty) && vs(n->lhs->ty) > 0 &&
           vs(n->lhs->ty) < vs(n->ty) && (ty_uns(n->lhs->ty) || !ty_uns(n->ty))) n = n->lhs;
    return n;
}
// 直前の命令が D（B）の値でフラグを立てたか。V も 0
static bool flags_ok(const m09_ctx_t *c, int sz) {
    if (c->nins == 0) return false;
    const m09_ins_t *i = &c->ins[c->nins - 1];
    if (sz == 2) return i->op == O_LDD || (i->op == O_STD && !i->ea.inc);
    return i->op == O_LDB || i->op == O_STB || i->op == O_ANDB || i->op == O_ORB || i->op == O_EORB || i->op == O_CLRB;
}
static int rel_swap(int op) {
    switch (op) { case O_BLT: return O_BGT; case O_BGT: return O_BLT; case O_BLE: return O_BGE; case O_BGE: return O_BLE; default: return op; }
}
static int rel_uns(int op) {
    switch (op) { case O_BLT: return O_BLO; case O_BGT: return O_BHI; case O_BLE: return O_BLS; case O_BGE: return O_BHS; default: return op; }
}
static int gen_cmp(m09_ctx_t *c, const node_t *n) {
    const node_t *l = n->lhs, *r = n->rhs;
    int op = n->kind == ND_EQ ? O_BEQ : n->kind == ND_NE ? O_BNE : n->kind == ND_LT ? O_BLT : O_BLE;
    int sl = vs(l->ty), sr = vs(r->ty);
    const bool ul = sl >= 2 && ty_uns(l->ty), ur = sr >= 2 && ty_uns(r->ty);
    if (sl < 2) sl = 2;
    if (sr < 2) sr = 2;
    int sz = sl > sr ? sl : sr;
    bool uns = (sl == sr) ? (ul || ur) : (sl > sr ? ul : ur);
    if (is_num(l) && !is_num(r)) { const node_t *t = l; l = r; r = t; op = rel_swap(op); }
    const node_t *l8 = strip_wide(l), *r8 = strip_wide(r);
    // 8 ビットで足りるか
    if (vs(l8->ty) == 1 && !ty_agg(l8->ty)) {
        const bool u = ty_uns(l8->ty);
        bool ok = false;
        int32_t k = 0;
        if (is_num(r)) {
            const int64_t v = (sz == 4 && uns) ? (int64_t)(uint32_t)num_val(r) : (sz == 2 && uns) ? (int64_t)(uint16_t)num_val(r) : (int64_t)num_val(r);
            k = (int32_t)v;
            ok = u ? (v >= 0 && v <= 255) : (!uns && v >= -128 && v <= 127) || (uns && v >= 0 && v <= 127 && (op == O_BEQ || op == O_BNE));
        } else ok = vs(r8->ty) == 1 && !ty_agg(r8->ty) && ty_uns(r8->ty) == u && (u || !uns || op == O_BEQ || op == O_BNE);
        if (ok) {
            if (is_num(r) && k == 0 && (op == O_BEQ || op == O_BNE || !u)) {
                gen(c, l8, 1);
                if (!flags_ok(c, 1)) op0(c, O_TSTB);
                return op;
            }
            int w;
            const int kr = is_num(r) ? 1 : opnd_kind(c, r8, 1, &w);
            if (kr) {
                gen(c, l8, 1);
                ope(c, O_CMPB, is_num(r) ? ea_imm(k & 0xFF) : opnd_ea(c, r8, 1));
            } else {
                gen(c, r8, 1);
                m09_push(c, PM_B);
                gen(c, l8, 1);
                m09_popop(c, O_CMPB, 1);
            }
            return u ? rel_uns(op) : op;
        }
    }
    const bool eq = (op == O_BEQ || op == O_BNE);
    if (sz == 2) {
        int rl = var_reg(low_of(l, 2));
        const int rr = var_reg(low_of(r, 2));
        if (rl < 0 && rr >= 0 && !is_num(r)) { const node_t *t = l; l = r; r = t; op = rel_swap(op); rl = rr; }
        if (is_num(r) && num_val(r) == 0) {
            if (rl >= 0 && eq) { ope(c, rl == XR_U ? O_LEAX : O_LEAX, ea_ix(rl, 0)); return op; } // Z だけ立つ
            if (!uns && (op == O_BLT || op == O_BGE)) { // 符号だけ
                const node_t *const q = low_of(l, 2);
                if (is_scalar_lv(q) && vs(q->ty) == 2 && var_reg(q) < 0 && ea_class(c, q, 0) < 2) ope(c, O_TST, gen_ea(c, q, 0));
                else { gen(c, l, 2); if (!flags_ok(c, 2)) op0(c, O_TSTA); }
                return op == O_BLT ? O_BMI : O_BPL;
            }
            gen(c, l, 2);
            if (!flags_ok(c, 2)) opi(c, O_SUBD, 0);
            if (uns) {
                if (op == O_BLE) return O_BEQ;
                if (op == O_BGT) return O_BNE;
                if (!eq) { opi(c, O_SUBD, 0); return rel_uns(op); }
            }
            return op;
        }
        int w;
        const int kr = opnd_kind(c, r, 2, &w);
        if (rl >= 0) {
            const int cp = rl == XR_U ? O_CMPU : O_CMPY;
            if (kr && w == 2) { m09_ea_t e = opnd_ea(c, r, 2); if (e.mode == EM_IMM && e.sym < 0) e.off &= 0xFFFF; ope(c, cp, e); }
            else {
                gen(c, r, 2);
                m09_push(c, PM_D);
                m09_popop(c, cp, 2);
            }
            return uns ? rel_uns(op) : op;
        }
        if (kr && w == 2) {
            gen(c, l, 2);
            m09_ea_t e = opnd_ea(c, r, 2);
            if (e.mode == EM_IMM && e.sym < 0) e.off &= 0xFFFF;
            ope(c, O_SUBD, e);
        } else {
            int w2;
            const int kl = opnd_kind(c, l, 2, &w2);
            if (kl && w2 == 2 && !is_num(l)) {
                gen(c, r, 2);
                ope(c, O_SUBD, opnd_ea(c, l, 2));
                op = rel_swap(op);
            } else {
                gen(c, r, 2);
                m09_push(c, PM_D);
                gen(c, l, 2);
                m09_popop(c, O_SUBD, 2);
            }
        }
        return uns ? rel_uns(op) : op;
    }
    // 32 ビット
    if (is_num(r)) {
        const int32_t v = num_val(r);
        const int lo = (int)((uint32_t)v & 0xFFFFu), hi = (int)((uint32_t)v >> 16);
        if (eq) {
            const int t = m09_newlab(c);
            gen(c, l, 4);
            opi(c, O_SUBD, lo);
            m09_br(c, O_BNE, t);
            if (hi) opi(c, O_CMPX, hi);
            else ope(c, O_LEAX, ea_ix(XR_X, 0));
            m09_label(c, t);
            return op;
        }
        if (v == 0 && !uns && (op == O_BLT || op == O_BGE)) {
            const node_t *const q = low_of(l, 4);
            if (is_scalar_lv(q) && vs(q->ty) == 4 && ea_class(c, q, 0) < 2) ope(c, O_TST, gen_ea(c, q, 0));
            else { gen(c, l, 4); opi(c, O_CMPX, 0); }
            return op == O_BLT ? O_BMI : O_BPL;
        }
        int32_t k = v;
        bool direct = (op == O_BLT || op == O_BGE);
        if (!direct && (uns ? (uint32_t)v != 0xFFFFFFFFu : v != INT32_MAX)) { // <= k は < k + 1
            k = (int32_t)((uint32_t)v + 1u);
            op = (op == O_BLE) ? O_BLT : O_BGE;
            direct = true;
        }
        if (direct) {
            gen(c, l, 4);
            opi(c, O_SUBD, (int)((uint32_t)k & 0xFFFFu));
            m09_tfr(c, T_X, T_D);
            opi(c, O_SBCB, (int)(((uint32_t)k >> 16) & 0xFFu));
            opi(c, O_SBCA, (int)((uint32_t)k >> 24));
            return uns ? rel_uns(op) : op;
        }
    }
    int w;
    if (!eq && (op == O_BLE || op == O_BGT)) { const node_t *t = l; l = r; r = t; op = rel_swap(op); }
    const bool dir = opnd_kind(c, r, 4, &w) == 1 && !is_num(r);
    if (!dir) { gen(c, r, 4); push_sz(c, 4); }
    gen(c, l, 4);
    const m09_ea_t e = dir ? opnd_ea(c, r, 4) : ea_ix(XR_S, 0);
    ope(c, O_SUBD, ea_at(e, 2));
    if (eq) {
        const int t = m09_newlab(c);
        m09_br(c, O_BNE, t);
        ope(c, O_CMPX, e);
        m09_label(c, t);
    } else {
        m09_tfr(c, T_X, T_D);
        ope(c, O_SBCB, ea_at(e, 1));
        ope(c, O_SBCA, e);
    }
    if (!dir) m09_drop(c, 4); // LEAS はフラグを変えない
    return uns ? rel_uns(op) : op;
}
static bool is_cmp(const node_t *n) { return n->kind == ND_EQ || n->kind == ND_NE || n->kind == ND_LT || n->kind == ND_LE; }
static void gen_branch(m09_ctx_t *c, const node_t *n, bool on, int lab) { // 真偽が on なら lab へ
    if (c->diag->has_error) return;
    while (n->kind == ND_CAST && !ty_agg(n->ty) && !ty_agg(n->lhs->ty) && vs(n->lhs->ty) > 0 &&
           (is_bool(n->ty) || vs(n->ty) >= vs(n->lhs->ty))) n = n->lhs;
    switch (n->kind) {
    case ND_NUM:
        if ((num_val(n) != 0) == on) m09_br(c, O_BRA, lab);
        return;
    case ND_LOGNOT: gen_branch(c, n->lhs, !on, lab); return;
    case ND_COMMA: gen_void(c, n->lhs); gen_branch(c, n->rhs, on, lab); return;
    case ND_LOGAND: case ND_LOGOR:
        if ((n->kind == ND_LOGOR) == on) {
            gen_branch(c, n->lhs, on, lab);
            gen_branch(c, n->rhs, on, lab);
        } else {
            const int l = m09_newlab(c);
            gen_branch(c, n->lhs, !on, l);
            gen_branch(c, n->rhs, on, lab);
            m09_label(c, l);
        }
        return;
    case ND_EQ: case ND_NE: case ND_LT: case ND_LE: {
        const int op = gen_cmp(c, n);
        m09_br(c, on ? op : br_not(op), lab);
        return;
    }
    case ND_BITAND: { // x & 定数: 1 バイトで足りるとき
        const node_t *l = n->lhs, *r = n->rhs;
        if (is_num(l)) { const node_t *t = l; l = r; r = t; }
        if (!is_num(r)) break;
        const int s = vs(n->ty);
        const uint32_t k = (uint32_t)num_val(r) & (s == 2 ? 0xFFFFu : 0xFFFFFFFFu);
        int b = 0;
        while (b < s && (k & ~(0xFFu << (b * 8)))) b++;
        if (b >= s) break;
        const node_t *const q = low_of(l, s);
        if (b == 0) gen(c, l, 1);
        else if (is_scalar_lv(q) && vs(q->ty) == s && var_reg(q) < 0 && ea_class(c, q, 0) < 2) ope(c, O_LDB, ea_at(gen_ea(c, q, 0), s - 1 - b));
        else if (b == 1 && s == 2) {
            gen(c, l, 2);
            opi(c, O_BITA, (int)(k >> 8));
            m09_br(c, on ? O_BNE : O_BEQ, lab);
            return;
        } else break;
        opi(c, O_BITB, (int)(k >> (b * 8)));
        m09_br(c, on ? O_BNE : O_BEQ, lab);
        return;
    }
    default: break;
    }
    if (ty_agg(n->ty)) { gen_x(c, n); ope(c, O_LEAX, ea_ix(XR_X, 0)); m09_br(c, on ? O_BNE : O_BEQ, lab); return; }
    const int s = vs(n->ty);
    const int r = var_reg(n);
    if (r >= 0) ope(c, O_LEAX, ea_ix(r, 0));
    else if (s == 2 && is_scalar_lv(n) && ea_class(c, n, EA_IND) < 2) {
        gen(c, n, 2);
        if (!flags_ok(c, 2)) opi(c, O_SUBD, 0);
    } else if (s == 4) {
        const int t = m09_newlab(c);
        gen(c, n, 4);
        opi(c, O_SUBD, 0);
        m09_br(c, O_BNE, t);
        ope(c, O_LEAX, ea_ix(XR_X, 0));
        m09_label(c, t);
    } else {
        gen(c, n, s);
        if (!flags_ok(c, s)) { if (s == 1) op0(c, O_TSTB); else opi(c, O_SUBD, 0); }
    }
    m09_br(c, on ? O_BNE : O_BEQ, lab);
}
static void gen_truth(m09_ctx_t *c, const node_t *n, int sz) { // 真偽の値 0 / 1 を B・D・X:D へ
    if (c->opt > SGCC_O0) {
        int op = -1;
        bool neg = false;
        while (n->kind == ND_LOGNOT) { neg = !neg; n = n->lhs; }
        if (is_cmp(n)) {
            op = gen_cmp(c, n);
            if (neg) op = br_not(op);
        }
        if (op == O_BLO || op == O_BHS) { // 桁借りをそのまま値に
            opi(c, O_LDB, 0);
            op0(c, O_ROLB);
            if (op == O_BHS) opi(c, O_EORB, 1);
            if (sz > 1) ext_sz(c, 1, sz, true);
            return;
        }
        if (op >= 0) {
            const int l1 = m09_newlab(c), l2 = m09_newlab(c);
            m09_br(c, op, l1);
            op0(c, O_CLRB);
            m09_br(c, O_BRA, l2);
            m09_label(c, l1);
            opi(c, O_LDB, 1);
            m09_label(c, l2);
            if (sz > 1) ext_sz(c, 1, sz, true);
            return;
        }
        if (neg) {
            const int l1 = m09_newlab(c), l2 = m09_newlab(c);
            gen_branch(c, n, false, l1);
            op0(c, O_CLRB);
            m09_br(c, O_BRA, l2);
            m09_label(c, l1);
            opi(c, O_LDB, 1);
            m09_label(c, l2);
            if (sz > 1) ext_sz(c, 1, sz, true);
            return;
        }
    }
    const int l1 = m09_newlab(c), l2 = m09_newlab(c);
    gen_branch(c, n, true, l1);
    op0(c, O_CLRB);
    m09_br(c, O_BRA, l2);
    m09_label(c, l1);
    opi(c, O_LDB, 1);
    m09_label(c, l2);
    if (sz > 1) ext_sz(c, 1, sz, true);
}

// ---- 式 ----
// n の値を、幅 sz（1 = B、2 = D、4 = X:D）で作る。型より広ければ型の符号で広げ、狭ければ下位だけ
static void gen(m09_ctx_t *c, const node_t *n, int sz) {
    if (!n || c->diag->has_error) return;
    const int s = vs(n->ty);
    const bool uns = ty_uns(n->ty);
    if (ty_agg(n->ty)) { // 番地
        gen_x(c, n);
        m09_tfr(c, T_X, T_D);
        if (sz == 4) opi(c, O_LDX, 0);
        return;
    }
    const int m = sz < s ? sz : s; // 計算する幅
    switch (n->kind) {
    case ND_NUM: gen_imm(c, num_val(n), sz); return;
    case ND_VAR: case ND_DEREF: case ND_MEMBER: case ND_CPART: gen_load(c, n, sz); return;
    case ND_ADDR: {
        const split_t a = addr_split(n, true);
        if (!c->os9 && a.kind == 0 && !a.var->is_local) ope(c, O_LDD, ea_new(EM_IMM, 0, a.off, m09_sym(c, a.var->name)));
        else if (a.kind == 1) opi(c, O_LDD, a.off & 0xFFFF);
        else { gen_x(c, n); m09_tfr(c, T_X, T_D); }
        ext_sz(c, 2, sz, true);
        return;
    }
    case ND_CAST: {
        const node_t *const l = n->lhs;
        if (is_bool(n->ty)) { gen_truth(c, l, sz); return; }
        if (s == 0) { gen_void(c, l); return; }
        if (vs(l->ty) == 0) { gen_void(c, l); return; }
        if (sz <= s) { gen(c, l, sz); return; } // 下位だけ
        gen(c, l, s);
        ext_sz(c, s, sz, uns);
        return;
    }
    case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_LOGAND: case ND_LOGOR: case ND_LOGNOT:
        gen_truth(c, n, sz);
        return;
    case ND_COMMA:
        gen_void(c, n->lhs);
        gen(c, n->rhs, m);
        break;
    case ND_COND: {
        const int l1 = m09_newlab(c), l2 = m09_newlab(c);
        gen_branch(c, n->cond, false, l1);
        if (vs(n->then_br->ty) == 0) gen_void(c, n->then_br); else gen(c, n->then_br, m);
        m09_br(c, O_BRA, l2);
        m09_label(c, l1);
        if (vs(n->else_br->ty) == 0) gen_void(c, n->else_br); else gen(c, n->else_br, m);
        m09_label(c, l2);
        break;
    }
    case ND_STMT_EXPR:
        for (const node_t *t = n->body; t; t = t->next) {
            if (!t->next && t->kind == ND_EXPR_STMT && s) gen(c, t->lhs, m);
            else gen_stmt(c, t);
        }
        break;
    case ND_ASSIGN: gen_assign(c, n, sz); return;
    case ND_CALL: gen_call(c, n); break;
    case ND_NEG:
        gen(c, n->lhs, m);
        if (m == 1) op0(c, O_NEGB);
        else if (m == 2) { op0(c, O_NEGA); op0(c, O_NEGB); opi(c, O_SBCA, 0); }
        else m09_call(c, "__m09_negl");
        break;
    case ND_BITNOT:
        gen(c, n->lhs, m);
        if (m == 1) { op0(c, O_COMB); break; }
        op0(c, O_COMA); op0(c, O_COMB);
        if (m == 4) { m09_exg_dx(c); op0(c, O_COMA); op0(c, O_COMB); m09_exg_dx(c); }
        break;
    case ND_ADD: case ND_SUB: {
        int32_t k;
        const node_t *v;
        if (m == 2 && (v = post_step(n, &k)) != NULL) { // 値は古いまま
            const int r = var_reg(v);
            if (r >= 0) { m09_tfr(c, tfr_of(r), T_D); ope(c, r == XR_U ? O_LEAU : O_LEAY, ea_ix(r, k)); }
            else {
                const m09_ea_t e = var_ea(c, v->var, 0);
                ope(c, O_LDX, e);
                m09_tfr(c, T_X, T_D);
                ope(c, O_LEAX, ea_ix(XR_X, k));
                ope(c, O_STX, e);
            }
            break;
        }
        if (m == 2) { // 変数の番地 + 定数など
            const split_t a = addr_split(n, true);
            if (a.kind == 0 || a.kind == 1) {
                if (a.kind == 1) opi(c, O_LDD, a.off & 0xFFFF);
                else if (!c->os9 && !a.var->is_local) ope(c, O_LDD, ea_new(EM_IMM, 0, a.off, m09_sym(c, a.var->name)));
                else { lea_ea(c, ptr_ea(c, a, 0)); m09_tfr(c, T_X, T_D); }
                break;
            }
        }
        gen_bin(c, n->kind, n->lhs, n->rhs, m);
        break;
    }
    case ND_BITAND: case ND_BITOR: case ND_BITXOR: gen_bin(c, n->kind, n->lhs, n->rhs, m); break;
    case ND_MUL: gen_mul(c, n->lhs, n->rhs, m); break;
    case ND_DIV: case ND_MOD: {
        // 符号なしの 8 ビットどうしでも、割り算は型の幅で行う
        gen_div(c, n, s < 2 ? 2 : s);
        break;
    }
    case ND_SHL: gen_shift(c, n, s < 2 ? 2 : s, m); break;
    case ND_SHR: gen_shift(c, n, s < 2 ? 2 : s, m); break;
    default: m09_err(c, n->line, "unsupported expression %d", (int)n->kind); return;
    }
    ext_sz(c, s, sz, uns);
}

// ---- 代入 ----
static void store_sz(m09_ctx_t *c, m09_ea_t e, int s) { // 壊さずに使える番地へ（32 ビットは X を使う番地では駄目）
    if (s == 1) ope(c, O_STB, e);
    else if (s == 2) ope(c, O_STD, e);
    else { ope(c, O_STX, e); ope(c, O_STD, ea_at(e, 2)); }
}
static void gen_val(m09_ctx_t *c, const node_t *r, const type_t *t, int s) { // r を型 t へ変えた値
    if (is_bool(t) && !(r->ty && is_bool(r->ty))) gen_truth(c, r, s);
    else gen(c, r, s);
}
static void copy_agg(m09_ctx_t *c, const node_t *n) { // 構造体など。終わると X = 左辺の番地
    const int size = n->lhs->ty->size;
    if (size <= 0) { gen_void(c, n->rhs); gen_x(c, n->lhs); return; }
    int wl = ea_class(c, n->lhs, 0);
    const bool rl = (n->rhs->kind == ND_VAR || n->rhs->kind == ND_DEREF || n->rhs->kind == ND_MEMBER);
    if (size <= 8 && wl == 0) { // D で少しずつ
        m09_ea_t s, d = gen_ea(c, n->lhs, 0);
        if (rl && ea_class(c, n->rhs, 0) < 2) s = gen_ea(c, n->rhs, 0);
        else { gen_x(c, n->rhs); s = ea_ix(XR_X, 0); }
        int k = 0;
        for (; k + 2 <= size; k += 2) { ope(c, O_LDD, ea_at(s, k)); ope(c, O_STD, ea_at(d, k)); }
        if (k < size) { ope(c, O_LDB, ea_at(s, k)); ope(c, O_STB, ea_at(d, k)); }
        lea_ea(c, d);
        return;
    }
    gen_x(c, n->rhs);
    m09_push(c, PM_X);
    gen_x(c, n->lhs);
    opi(c, O_LDD, size & 0xFFFF);
    m09_callp(c, "__m09_copy", 2); // X = 先、D = 長さ、積んだ元の番地は呼ばれた側が片づける
}
// sz = 0 なら値は要らない
static void gen_assign(m09_ctx_t *c, const node_t *n, int sz) {
    const node_t *const lh = n->lhs;
    const node_t *rh = n->rhs;
    const type_t *const t = lh->ty;
    if (ty_agg(t)) { copy_agg(c, n); return; }
    const int s = vs(t);
    const bool uns = ty_uns(t);
    const int rv = var_reg(lh);
    if (rv >= 0) { // U / Y の変数
        const int lea = rv == XR_U ? O_LEAU : O_LEAY, ld = rv == XR_U ? O_LDU : O_LDY;
        const split_t a = addr_split(rh, true);
        int w = 2;
        if (vs(rh->ty) == 2 && a.kind == 2 && var_reg(a.e) >= 0) {
            if (var_reg(a.e) != rv || a.off) ope(c, lea, ea_ix(var_reg(a.e), a.off));
        } else if (vs(rh->ty) == 2 && a.kind == 0 && (a.var->is_local || c->os9)) ope(c, lea, ptr_ea(c, a, 0));
        else if (!is_bool(t) && vs(rh->ty) >= 2 && opnd_kind(c, rh, 2, &w) && w == 2) {
            m09_ea_t e = opnd_ea(c, rh, 2);
            if (e.mode == EM_IMM && e.sym < 0) e.off &= 0xFFFF;
            ope(c, ld, e);
        } else {
            pair_t pr;
            if (vs(rh->ty) == 2 && a.kind == 2 && idx_pair(a.e, &pr) && !(var_reg(low_of(pr.p, 2)) == rv && is_simple(c, pr.i, 2))) {
                m09_ea_t e = ptr_ea(c, a, EA_ACC);
                ope(c, lea, e);
            } else {
                gen_val(c, rh, t, 2);
                m09_tfr(c, T_D, tfr_of(rv));
                if (sz) ext_sz(c, 2, sz, uns);
                return;
            }
        }
        if (sz) { m09_tfr(c, tfr_of(rv), T_D); ext_sz(c, 2, sz, uns); }
        return;
    }
    const split_t ls = addr_split(lh, false);
    const bool is_var = ls.kind == 0; // 名前のある変数の中（2 回触ってよい）
    if (is_var && sz == 0 && !is_bool(t)) {
        const m09_ea_t e = var_ea(c, ls.var, ls.off);
        // ++ / --
        const node_t *const q = low_of(rh, s);
        if ((q->kind == ND_ADD || q->kind == ND_SUB) && is_num(q->rhs)) {
            const node_t *const b = low_of(q->lhs, s);
            const int32_t k = q->kind == ND_ADD ? num_val(q->rhs) : -num_val(q->rhs);
            if (sgcc_same(b, lh) && (k == 1 || (k == -1 && s == 1))) {
                if (k == -1) { ope(c, O_DEC, e); return; }
                const int l = m09_newlab(c);
                for (int i = s - 1; i >= 0; i--) {
                    ope(c, O_INC, ea_at(e, i));
                    if (i) m09_br(c, O_BNE, l);
                }
                m09_label(c, l);
                return;
            }
        }
        if (is_num(rh)) {
            const int32_t v = num_val(rh);
            if (v == 0 && s == 1) { ope(c, O_CLR, e); return; }
            if (v == 0 && s == 2 && e.mode == EM_FRM) { ope(c, O_CLR, e); ope(c, O_CLR, ea_at(e, 1)); return; }
            if (s == 4) {
                const int hi = (int)((uint32_t)v >> 16), lo = (int)((uint32_t)v & 0xFFFFu);
                opi(c, O_LDD, hi);
                ope(c, O_STD, e);
                if (lo != hi) opi(c, O_LDD, lo);
                ope(c, O_STD, ea_at(e, 2));
                return;
            }
        }
    }
    // *p++ = v
    int32_t k;
    const node_t *const v = (lh->kind == ND_DEREF && s <= 2) ? post_step(lh->lhs, &k) : NULL;
    if (v) {
        gen_val(c, rh, t, s);
        int q = var_reg(v);
        const bool mem = (q < 0), aut = (k == 1 || k == 2);
        const m09_ea_t m = mem ? var_ea(c, v->var, 0) : ea_imm(0);
        if (mem) { ope(c, O_LDX, m); q = XR_X; }
        ope(c, s == 1 ? O_STB : O_STD, aut ? ea_inc(q, k) : ea_ix(q, 0));
        if (!aut) ope(c, q == XR_X ? O_LEAX : q == XR_U ? O_LEAU : O_LEAY, ea_ix(q, k));
        if (mem) ope(c, O_STX, m);
        if (sz) ext_sz(c, s, sz, uns);
        return;
    }
    const int fl = s <= 2 ? EA_IND : 0;
    const int cl = ea_class(c, lh, fl);
    if (cl == 0) {
        gen_val(c, rh, t, s);
        store_sz(c, gen_ea(c, lh, fl), s);
    } else if (cl == 1 && s <= 2) {
        int w;
        if (s == 2 && sz == 0 && vs(rh->ty) == 2 && !is_bool(t) && opnd_kind(c, rh, 2, &w) == 1 && w == 2) { /* LDD; LDX; STD でよい */ }
        gen_val(c, rh, t, s);
        store_sz(c, gen_ea(c, lh, 0), s);
    } else if (cl == 1) { // 32 ビット
        if (is_num(rh) || (opnd_kind(c, rh, 4, &(int){0}) == 1 && sz == 0 && !is_bool(t))) { // X を番地に使ったまま、D で 2 回
            const m09_ea_t d = gen_ea(c, lh, 0);
            const m09_ea_t r = opnd_ea(c, rh, 4);
            ope(c, O_LDD, ea_hi16(r));
            ope(c, O_STD, d);
            if (!(r.mode == EM_IMM && ea_hi16(r).off == ea_lo16(r).off)) ope(c, O_LDD, ea_lo16(r));
            ope(c, O_STD, ea_at(d, 2));
            if (sz) ope(c, O_LDX, d);
            return;
        }
        gen_val(c, rh, t, 4);
        m09_push(c, PM_X);
        const m09_ea_t e = gen_ea(c, lh, 0);
        ope(c, O_STD, ea_at(e, 2));
        m09_pull(c, PM_D);
        ope(c, O_STD, e);
        if (sz) load_ea(c, e, 4, 4, uns);
    } else {
        const int kr = s <= 2 && !is_bool(t) ? opnd_kind(c, rh, s, &(int){0}) : 0;
        int w = 0;
        if (kr == 1 && (is_num(rh) || (opnd_kind(c, rh, s, &w) && w == s))) { // 右辺は X を壊さずに読める
            const m09_ea_t d = gen_ea(c, lh, 0);
            m09_ea_t r = opnd_ea(c, rh, s);
            if (r.mode == EM_IMM && r.sym < 0) r.off &= (s == 1) ? 0xFF : 0xFFFF;
            ope(c, s == 1 ? O_LDB : O_LDD, r);
            store_sz(c, d, s);
        } else {
            lea_ea(c, gen_ea(c, lh, 0));
            m09_push(c, PM_X);
            gen_val(c, rh, t, s);
            if (s <= 2) {
                m09_ea_t e = ea_inc(XR_S, 2);
                e.ind = true;
                ope(c, s == 1 ? O_STB : O_STD, e);
                c->depth -= 2;
            } else {
                m09_push(c, PM_X);
                ope(c, O_LDX, ea_ix(XR_S, 2));
                ope(c, O_STD, ea_ix(XR_X, 2));
                m09_pull(c, PM_D);
                ope(c, O_STD, ea_ix(XR_X, 0));
                if (sz) load_ea(c, ea_ix(XR_X, 0), 4, 4, uns);
                m09_drop(c, 2);
            }
        }
    }
    if (sz) ext_sz(c, s, sz, uns);
}

// 値を使わない式
static void gen_void(m09_ctx_t *c, const node_t *n) {
    if (!n || c->diag->has_error) return;
    switch (n->kind) {
    case ND_NUM: case ND_STR: case ND_VAR: return;
    case ND_ASSIGN: gen_assign(c, n, 0); return;
    case ND_COMMA: gen_void(c, n->lhs); gen_void(c, n->rhs); return;
    case ND_CAST: case ND_NEG: case ND_BITNOT: case ND_LOGNOT: gen_void(c, n->lhs); return;
    case ND_ADDR: if (!sgcc_no_side(n->lhs)) gen_x(c, n); return;
    case ND_ADD: case ND_SUB: case ND_MUL: case ND_BITAND: case ND_BITOR: case ND_BITXOR: case ND_SHL: case ND_SHR:
    case ND_EQ: case ND_NE: case ND_LT: case ND_LE:
        gen_void(c, n->lhs);
        gen_void(c, n->rhs);
        return;
    case ND_COND: {
        const int l1 = m09_newlab(c), l2 = m09_newlab(c);
        gen_branch(c, n->cond, false, l1);
        gen_void(c, n->then_br);
        m09_br(c, O_BRA, l2);
        m09_label(c, l1);
        gen_void(c, n->else_br);
        m09_label(c, l2);
        return;
    }
    case ND_LOGAND: case ND_LOGOR: {
        const int l = m09_newlab(c);
        gen_branch(c, n->lhs, n->kind == ND_LOGOR, l);
        gen_void(c, n->rhs);
        m09_label(c, l);
        return;
    }
    case ND_STMT_EXPR:
        for (const node_t *t = n->body; t; t = t->next) gen_stmt(c, t);
        return;
    case ND_CALL: gen_call(c, n); return;
    default: break;
    }
    if (ty_agg(n->ty)) { if (!sgcc_no_side(n)) gen_x(c, n); return; }
    if (vs(n->ty)) gen(c, n, vs(n->ty));
}

// ---- 呼び出し ----
static const type_t *call_type(const node_t *n) {
    const type_t *t = NULL;
    if (n->func_name) { if (n->var) t = n->var->ty; }
    else if (n->lhs) t = n->lhs->ty;
    if (t && t->kind == TY_PTR) t = t->base;
    return (t && t->kind == TY_FUNC) ? t : NULL;
}
static void gen_alloca(m09_ctx_t *c, const node_t *a) {
    gen(c, a, 2); // S -= n。途中の値を積んでいたら、いっしょに下へ移す
    op0(c, O_COMA); op0(c, O_COMB); opi(c, O_ADDD, 1);
    if (c->depth == 0) {
        ope(c, O_LEAS, ea_acc(AC_D, XR_S));
        m09_tfr(c, T_S, T_D);
        m09_tfr(c, T_D, T_X);
        return;
    }
    m09_tfr(c, T_S, T_X);
    ope(c, O_LEAS, ea_acc(AC_D, XR_S));
    for (int i = 0; i < c->depth; i++) { ope(c, O_LDA, ea_inc(XR_X, 1)); ope(c, O_STA, ea_ix(XR_S, i)); }
    ope(c, O_LEAX, ea_ix(XR_S, c->depth));
    m09_tfr(c, T_X, T_D);
}
enum { M09_MAXARGS = 64 };
static void gen_call(m09_ctx_t *c, const node_t *n) {
    const char *const fn = n->func_name;
    if (fn && strcmp(fn, "__sgcc_va_start") == 0) {
        ope(c, O_LEAX, ea_new(EM_FRM, 0, c->va_off, -1));
        m09_tfr(c, T_X, T_D);
        return;
    }
    if (fn && strcmp(fn, "__sgcc_alloca") == 0 && n->args) { gen_alloca(c, n->args); return; }
    const type_t *const ft = call_type(n);
    const node_t *arg[M09_MAXARGS];
    const type_t *ty[M09_MAXARGS];
    int na = 0;
    for (const node_t *a = n->args; a; a = a->next) {
        if (na >= M09_MAXARGS) { m09_err(c, n->line, "too many arguments"); return; }
        arg[na] = a;
        ty[na] = a->ty;
        if (ft && ft->has_proto && na < ft->n_params && ft->param_tys && ft->param_tys[na]) ty[na] = ft->param_tys[na];
        else if (a->ty && !ty_agg(a->ty) && vs(a->ty) < 2) ty[na] = NULL; // int に広げる
        na++;
    }
    const int d0 = c->depth;
    const node_t *fp = fn ? NULL : n->lhs;
    if (fp && fp->kind == ND_DEREF && ty_agg(fp->ty) && fp->ty->kind == TY_FUNC) fp = fp->lhs;
    const bool late = fp && sgcc_no_side(fp) && xv_class(c, fp) == 1; // 関数の番地を最後に読んでよい
    const bool agg = ty_agg(n->ty);
    if (fp && !late) { gen_x(c, fp); m09_push(c, PM_X); }
    const int dfp = c->depth;
    for (int i = na - 1; i >= 0; i--) {
        const int s = ty[i] ? vs(ty[i]) : 2;
        if (ty[i] && is_bool(ty[i]) && !is_bool(arg[i]->ty)) { gen_truth(c, arg[i], 1); m09_push(c, PM_B); continue; }
        if (ty_agg(arg[i]->ty) || s == 0) { gen_x(c, arg[i]); m09_push(c, PM_X); continue; }
        const int r = s == 2 ? var_reg(low_of(arg[i], 2)) : -1;
        if (r >= 0) { m09_push(c, r == XR_U ? PM_U : PM_Y); continue; }
        if (s == 2 && vs(arg[i]->ty) == 2) {
            const bool x1 = xv_class(c, arg[i]) == 1;
            // 2 つ続けて X と D に入るなら 1 回で積む
            if (c->opt > SGCC_O0 && x1 && i > 0 && !(ty[i - 1] && is_bool(ty[i - 1])) && !ty_agg(arg[i - 1]->ty) && (ty[i - 1] ? vs(ty[i - 1]) : 2) == 2) {
                int w;
                const node_t *const q = arg[i - 1];
                if (opnd_kind(c, q, 2, &w) == 1 && w == 2) {
                    gen_x(c, arg[i]);
                    m09_ea_t e = opnd_ea(c, q, 2);
                    if (e.mode == EM_IMM && e.sym < 0) e.off &= 0xFFFF;
                    ope(c, O_LDD, e);
                    m09_push(c, PM_D | PM_X);
                    i--;
                    continue;
                }
            }
            const split_t a = addr_split(arg[i], true);
            if (x1 && (a.kind == 0 || (a.kind == 2 && a.off != 0))) { gen_x(c, arg[i]); m09_push(c, PM_X); continue; }
        }
        gen(c, arg[i], s);
        push_sz(c, s);
    }
    if (agg) {
        if (!n->ret_var) { m09_err(c, n->line, "missing return storage"); return; }
        ope(c, O_LEAX, var_ea(c, n->ret_var, 0));
        m09_push(c, PM_X);
    }
    if (fn) m09_call(c, fn);
    else if (late) {
        const int r = var_reg(low_of(fp, 2));
        if (r >= 0) ope(c, O_JSR, ea_ix(r, 0));
        else {
            gen_x(c, fp);
            ope(c, O_JSR, ea_ix(XR_X, 0));
        }
    } else {
        m09_ea_t e = ea_ix(XR_S, c->depth - dfp);
        e.ind = true;
        ope(c, O_JSR, e);
    }
    m09_drop(c, c->depth - d0);
    if (agg) ope(c, O_LEAX, var_ea(c, n->ret_var, 0));
}

// ---- 文 ----
static int user_label(m09_ctx_t *c, const char *name) {
    for (int i = 0; i < c->nlbl; i++)
        if (strcmp(c->lbls[i].name, name) == 0) return c->lbls[i].lab;
    M09_GROW(c->lbls, c->nlbl, c->cap_lbl, 32);
    c->lbls[c->nlbl].name = m09_dup(name);
    c->lbls[c->nlbl].lab = m09_newlab(c);
    return c->lbls[c->nlbl++].lab;
}
static void loop_push(m09_ctx_t *c, int brk, int cont, int line) {
    if (c->nloop >= 128) { m09_err(c, line, "loops are nested too deeply"); return; }
    c->loops[c->nloop].brk = brk;
    c->loops[c->nloop].cont = cont;
    c->loops[c->nloop].depth = c->depth;
    c->nloop++;
}
static void loop_pop(m09_ctx_t *c) { if (c->nloop) c->nloop--; }
static void leave_to(m09_ctx_t *c, int depth, int lab) { // 積んだ深さを合わせて飛ぶ
    const int d = c->depth;
    if (d != depth) m09_drop(c, d - depth);
    m09_br(c, O_BRA, lab);
    c->depth = d;
}
static int case_cmp(const void *a, const void *b) {
    const int64_t x = (*(const node_t *const *)a)->ival, y = (*(const node_t *const *)b)->ival;
    return (x > y) - (x < y);
}
static int sw_label(m09_ctx_t *c, const node_t *n) {
    for (int i = c->nsw - 1; i >= 0; i--)
        if (c->sw[i].node == n) return c->sw[i].lab;
    M09_GROW(c->sw, c->nsw, c->cap_sw, 32);
    c->sw[c->nsw].node = n;
    c->sw[c->nsw].lab = m09_newlab(c);
    return c->sw[c->nsw++].lab;
}
// D（B）の値で、並べた case を二分して比べる
static void sw_tree(m09_ctx_t *c, const node_t **cs, int n, int w, bool uns, int def) {
    if (n <= 4) {
        for (int i = 0; i < n; i++) {
            opi(c, w == 1 ? O_CMPB : O_CMPD, (int)(cs[i]->ival & (w == 1 ? 0xFF : 0xFFFF)));
            m09_br(c, O_BEQ, sw_label(c, cs[i]));
        }
        m09_br(c, O_BRA, def);
        return;
    }
    const int m = n / 2, hi = m09_newlab(c);
    opi(c, w == 1 ? O_CMPB : O_CMPD, (int)(cs[m]->ival & (w == 1 ? 0xFF : 0xFFFF)));
    m09_br(c, O_BEQ, sw_label(c, cs[m]));
    m09_br(c, uns ? O_BHI : O_BGT, hi);
    sw_tree(c, cs, m, w, uns, def);
    m09_label(c, hi);
    sw_tree(c, cs + m + 1, n - m - 1, w, uns, def);
}
static void gen_switch(m09_ctx_t *c, const node_t *n) {
    const int end = m09_newlab(c), sw0 = c->nsw;
    const int def = n->default_case ? sw_label(c, n->default_case) : end;
    int nc = 0;
    for (const node_t *k = n->case_next; k; k = k->case_next) { nc++; (void)sw_label(c, k); }
    const int s = vs(n->cond->ty) == 4 ? 4 : 2;
    if (nc == 0) { gen_void(c, n->cond); m09_br(c, O_BRA, def); }
    else if (s == 4) {
        gen(c, n->cond, 4);
        for (const node_t *k = n->case_next; k; k = k->case_next) {
            const int nx = m09_newlab(c);
            opi(c, O_CMPD, (int)(k->ival & 0xFFFF));
            m09_br(c, O_BNE, nx);
            opi(c, O_CMPX, (int)((k->ival >> 16) & 0xFFFF));
            m09_br(c, O_BEQ, sw_label(c, k));
            m09_label(c, nx);
        }
        m09_br(c, O_BRA, def);
    } else {
        const node_t **cs = (const node_t **)malloc((size_t)nc * sizeof *cs);
        int i = 0;
        const bool uns = vs(n->cond->ty) == 2 && ty_uns(n->cond->ty);
        node_t *tmp = (node_t *)calloc((size_t)nc, sizeof *tmp); // 型の幅に直した写し
        for (const node_t *k = n->case_next; k; k = k->case_next, i++) {
            tmp[i].ival = uns ? (int64_t)(uint16_t)k->ival : (int64_t)(int16_t)k->ival;
            cs[i] = &tmp[i];
            M09_GROW(c->sw, c->nsw, c->cap_sw, 32);
            c->sw[c->nsw].node = &tmp[i];
            c->sw[c->nsw].lab = sw_label(c, k);
            c->nsw++;
        }
        qsort(cs, (size_t)nc, sizeof *cs, case_cmp);
        const int64_t lo = cs[0]->ival, hi = cs[nc - 1]->ival, span = hi - lo + 1;
        bool u8 = false;
        const node_t *const e8 = idx8(n->cond, &u8);
        const bool b8 = e8 && lo >= (u8 ? 0 : -128) && hi <= (u8 ? 255 : 127);
        if (c->opt > SGCC_O0 && nc >= 6 && span <= nc * 3 && span <= 1024) { // 表で飛ぶ
            const int tab = m09_newlab(c);
            gen(c, n->cond, 2);
            if (lo) opi(c, O_SUBD, (int)(lo & 0xFFFF));
            opi(c, O_CMPD, (int)span);
            m09_br(c, O_BHS, def);
            op0(c, O_ASLB);
            op0(c, O_ROLA);
            m09_ins_t *x = m09_add(c, O_LEAX);
            x->ea.mode = EM_PCR;
            x->lab = tab;
            ope(c, O_LDD, ea_acc(AC_D, XR_X));
            ope(c, O_JMP, ea_acc(AC_D, XR_X));
            m09_label(c, tab);
            int k = 0;
            for (int64_t v = lo; v <= hi; v++) {
                int to = def;
                if (k < nc && cs[k]->ival == v) { to = sw_label(c, cs[k]); k++; }
                m09_ins_t *const f = m09_add(c, O_FDB);
                f->lab = to;
                f->val = tab;
            }
        } else {
            gen(c, b8 ? e8 : n->cond, b8 ? 1 : 2);
            sw_tree(c, cs, nc, b8 ? 1 : 2, b8 ? u8 : uns, def);
        }
        free(cs);
        for (int q = sw0; q < c->nsw;) { // 写しの節は捨てる
            bool t = false;
            for (int z = 0; z < nc && !t; z++) t = c->sw[q].node == &tmp[z];
            if (t) c->sw[q] = c->sw[--c->nsw];
            else q++;
        }
        free(tmp);
    }
    loop_push(c, end, -1, n->line);
    gen_stmt(c, n->then_br);
    loop_pop(c);
    m09_label(c, end);
    c->nsw = sw0;
}
static void gen_loop(m09_ctx_t *c, const node_t *cond, const node_t *body, const node_t *inc, bool test_first, int line) {
    const int top = m09_newlab(c), cont = m09_newlab(c), end = m09_newlab(c);
    const bool always = !cond || (is_num(cond) && num_val(cond) != 0);
    if (test_first && !always) gen_branch(c, cond, false, end); // 最初の 1 回だけ先に調べ、あとは末尾で
    m09_label(c, top);
    loop_push(c, end, cont, line);
    gen_stmt(c, body);
    loop_pop(c);
    m09_label(c, cont);
    if (inc) gen_void(c, inc);
    if (always) m09_br(c, O_BRA, top);
    else gen_branch(c, cond, true, top);
    m09_label(c, end);
}
// インラインの asm。ラベルはその文の中だけのもの。S は元に戻して終わること
static void m09_asm_stmt(m09_ctx_t *c, const char *text, int line) {
    if (!text) return;
    m09_lbl_t *const lb = c->lbls;
    const int n = c->nlbl, cap = c->cap_lbl;
    c->lbls = NULL;
    c->nlbl = c->cap_lbl = 0;
    m09_assemble(c, text, line, false);
    for (int i = 0; i < c->nlbl; i++) free(c->lbls[i].name);
    free(c->lbls);
    c->lbls = lb;
    c->nlbl = n;
    c->cap_lbl = cap;
    m09_label(c, m09_newlab(c)); // 積んだ深さを数え直す印
}
static void gen_stmt(m09_ctx_t *c, const node_t *n) {
    if (!n || c->diag->has_error) return;
    switch (n->kind) {
    case ND_BLOCK:
        for (const node_t *s = n->body; s; s = s->next) gen_stmt(c, s);
        return;
    case ND_EXPR_STMT: gen_void(c, n->lhs); return;
    case ND_ASM: m09_asm_stmt(c, n->asm_text, n->line); return;
    case ND_IF: {
        const int l1 = m09_newlab(c);
        gen_branch(c, n->cond, false, l1);
        gen_stmt(c, n->then_br);
        if (n->else_br) {
            const int l2 = m09_newlab(c);
            m09_br(c, O_BRA, l2);
            m09_label(c, l1);
            gen_stmt(c, n->else_br);
            m09_label(c, l2);
        } else m09_label(c, l1);
        return;
    }
    case ND_WHILE: gen_loop(c, n->cond, n->then_br, NULL, true, n->line); return;
    case ND_DO: gen_loop(c, n->cond, n->then_br, NULL, false, n->line); return;
    case ND_FOR:
        if (n->init) gen_stmt(c, n->init);
        gen_loop(c, n->cond, n->then_br, n->inc, true, n->line);
        return;
    case ND_SWITCH: gen_switch(c, n); return;
    case ND_CASE: case ND_DEFAULT:
        m09_label(c, sw_label(c, n));
        gen_stmt(c, n->lhs);
        return;
    case ND_LABEL:
        m09_label(c, user_label(c, n->label_name));
        gen_stmt(c, n->lhs);
        return;
    case ND_GOTO: {
        const int l = user_label(c, n->label_name);
        m09_ins_t *i = m09_add(c, O_ADJ);
        i->lab = l;
        i->val = c->depth;
        m09_br(c, O_BRA, l);
        return;
    }
    case ND_BREAK:
        if (c->nloop == 0) { m09_err(c, n->line, "break outside a loop"); return; }
        leave_to(c, c->loops[c->nloop - 1].depth, c->loops[c->nloop - 1].brk);
        return;
    case ND_CONTINUE: {
        int i = c->nloop - 1;
        while (i >= 0 && c->loops[i].cont < 0) i--;
        if (i < 0) { m09_err(c, n->line, "continue outside a loop"); return; }
        leave_to(c, c->loops[i].depth, c->loops[i].cont);
        return;
    }
    case ND_RETURN:
        if (n->lhs) {
            if (!c->ret_ty || c->ret_ty->kind == TY_VOID) gen_void(c, n->lhs);
            else if (ty_agg(c->ret_ty)) { gen_x(c, n->lhs); m09_tfr(c, T_X, T_D); }
            else gen_val(c, n->lhs, c->ret_ty, vs(c->ret_ty));
        }
        leave_to(c, 0, c->epi);
        return;
    default: gen_void(c, n); return;
    }
}

// ---- 関数 ----
static bool has_alloca(const node_t *n) {
    for (; n; n = n->next) {
        if (n->kind == ND_CALL && n->func_name && strcmp(n->func_name, "__sgcc_alloca") == 0) return true;
        if (has_alloca(n->lhs) || has_alloca(n->rhs) || has_alloca(n->cond) || has_alloca(n->then_br) ||
            has_alloca(n->else_br) || has_alloca(n->init) || has_alloca(n->inc) || has_alloca(n->body) || has_alloca(n->args))
            return true;
    }
    return false;
}
static int size_of(const type_t *t) {
    if (!t) return 2;
    if (t->kind == TY_FUNC) return 2;
    return t->size > 0 ? t->size : (ty_agg(t) ? 1 : 2);
}
// 変数への足し引き・ポインタとしての使い方を数えて、レジスタに置く得を見積もる
typedef struct { sgcc_obj_t *v; int gain, at; } m09_cand_t; // at: もとの順（同点のときも、どの機械でも同じ並びにする）
static void count_ptr(const node_t *n, int w) { // cg_lo などは使い済みなので、得は stack_size に足す
    if (!n) return;
    if (n->kind == ND_DEREF || n->kind == ND_MEMBER) {
        const split_t s = addr_split(n, false);
        int32_t k;
        const node_t *v = NULL;
        if (s.kind == 2 && s.e) {
            if (s.e->kind == ND_VAR) v = s.e;
            else if ((v = post_step(s.e, &k)) == NULL) v = pre_step(s.e, &k);
            pair_t pr;
            if (!v && idx_pair(s.e, &pr)) {
                const node_t *const a = low_of(pr.p, 2), *const b = low_of(pr.i, 2);
                if (a->kind == ND_VAR && a->var && a->var->is_local) a->var->stack_size += w;
                if (b->kind == ND_VAR && b->var && b->var->is_local) b->var->stack_size += w / 2;
            }
        }
        if (v && v->var && v->var->is_local) v->var->stack_size += 2 * w;
    }
    int32_t k;
    const node_t *const st = pre_step(n, &k);
    if (st && st->var->is_local) st->var->stack_size += 2 * w;
    if ((n->kind == ND_EQ || n->kind == ND_NE || n->kind == ND_LT || n->kind == ND_LE) && n->lhs->kind == ND_VAR &&
        n->lhs->var && n->lhs->var->is_local && is_num(n->rhs)) n->lhs->var->stack_size += w / 2;
    if (n->kind == ND_CALL)
        for (const node_t *a = n->args; a; a = a->next)
            if (low_of(a, 2)->kind == ND_VAR && low_of(a, 2)->var && low_of(a, 2)->var->is_local) low_of(a, 2)->var->stack_size += w / 2;
    const bool loop = n->kind == ND_WHILE || n->kind == ND_DO || n->kind == ND_FOR;
    const int wi = (loop && w < 2000) ? w * 8 : w;
    count_ptr(n->lhs, w);
    count_ptr(n->rhs, w);
    count_ptr(n->cond, wi);
    count_ptr(n->then_br, wi);
    count_ptr(n->else_br, w);
    count_ptr(n->init, w);
    count_ptr(n->inc, wi);
    for (const node_t *s = n->body; s; s = s->next) count_ptr(s, w);
    for (const node_t *a = n->args; a; a = a->next) count_ptr(a, w);
}
static int cand_cmp(const void *a, const void *b) {
    const m09_cand_t *x = (const m09_cand_t *)a, *y = (const m09_cand_t *)b;
    return x->gain != y->gain ? (x->gain < y->gain) - (x->gain > y->gain) : x->at - y->at;
}
static bool is_param(const sgcc_obj_t *fn, const sgcc_obj_t *v) {
    for (const sgcc_obj_t *p = fn->params; p; p = p->next) if (p == v) return true;
    return false;
}
// U（フラットなら Y も）に置く変数を決める。使ったレジスタの組を返す
static int pick_regs(m09_ctx_t *c, sgcc_obj_t *fn) {
    int nv = 0, mask = 0;
    for (sgcc_obj_t *v = fn->locals; v; v = v->next) { v->stack_size = 0; nv++; }
    if (nv == 0) return 0;
    count_ptr(fn->body, 2);
    m09_cand_t *cv = (m09_cand_t *)malloc((size_t)nv * sizeof *cv);
    int n = 0;
    for (sgcc_obj_t *v = fn->locals; v; v = v->next) {
        if (v->cg_taken || ty_agg(v->ty) || vs(v->ty) != 2 || v->cg_uses < 2 || v->stack_size < 6) continue;
        cv[n].v = v;
        cv[n].at = n;
        cv[n++].gain = v->stack_size + (v->ty->kind == TY_PTR ? 1 : 0);
    }
    qsort(cv, (size_t)n, sizeof *cv, cand_cmp);
    for (int r = 1; r <= (c->os9 ? 1 : 2); r++) {
        bool first = true;
        for (int i = 0; i < n; i++) {
            sgcc_obj_t *const v = cv[i].v;
            if (v->reg) continue;
            if (r == 2 && v->ty->kind != TY_PTR) continue; // Y は命令が 1 バイト長い
            if (first && cv[i].gain < (r == 2 ? 12 : 6)) break;
            bool clash = false;
            for (int k = 0; k < n && !clash; k++)
                clash = cv[k].v->reg == r && cv[k].v->cg_lo <= v->cg_hi && v->cg_lo <= cv[k].v->cg_hi;
            if (clash) continue;
            v->reg = (uint8_t)r;
            first = false;
            mask |= r == 1 ? PM_U : PM_Y;
        }
    }
    free(cv);
    return mask;
}
typedef struct { sgcc_obj_t *v; int w, size, at; } m09_slot_t;
static int slot_cmp(const void *a, const void *b) {
    const m09_slot_t *x = (const m09_slot_t *)a, *y = (const m09_slot_t *)b;
    const bool bx = x->size > 8, by = y->size > 8;
    if (bx != by) return bx ? 1 : -1;
    return x->w != y->w ? (x->w < y->w) - (x->w > y->w) : x->at - y->at;
}
static void m09_func(m09_ctx_t *c, sgcc_obj_t *fn) {
    sgcc_scan_t sc;
    sgcc_scan_locals(fn, &sc);
    for (int i = 0; i < c->nlbl; i++) free(c->lbls[i].name);
    c->nins = c->nlab = c->depth = c->nloop = c->nsw = c->nlbl = 0;
    c->ret_ty = fn->ty ? fn->ty->ret_ty : NULL;
    bool uses_alloca = false;
    if (sc.sp_moves) uses_alloca = has_alloca(fn->body);
    c->ufp = uses_alloca;
    c->cur_sec = (fn->section && *fn->section) ? m09_section(c, fn->section, true, false) : m09_section(c, ".text", true, false);
    int save = 0;
    if (c->opt > SGCC_O0 && !sc.has_asm && !sc.has_setjmp && !c->ufp) save = pick_regs(c, fn);
    if (c->ufp) save |= PM_U;
    if (sc.has_asm) save |= PM_U | (c->os9 ? 0 : PM_Y);

    // フレーム。引数は呼んだ側が積んだ場所をそのまま使う
    sgcc_obj_t *par[M09_MAXARGS];
    int np = 0, nv = 0;
    for (sgcc_obj_t *p = fn->params; p; p = p->next) {
        if (np >= M09_MAXARGS) { m09_err(c, 0, "'%s' has too many parameters", fn->name); return; }
        par[np++] = p;
    }
    for (sgcc_obj_t *v = fn->locals; v; v = v->next) nv++;
    m09_slot_t *sl = (m09_slot_t *)malloc((size_t)(nv + 1) * sizeof *sl);
    int ns = 0;
    for (sgcc_obj_t *v = fn->locals; v; v = v->next) {
        if (v->reg || is_param(fn, v)) continue;
        if (c->opt > SGCC_O0 && v->cg_uses == 0) continue;
        sl[ns].v = v;
        sl[ns].at = ns;
        sl[ns].w = v->cg_w;
        sl[ns++].size = size_of(v->ty);
    }
    if (c->opt > SGCC_O0) qsort(sl, (size_t)ns, sizeof *sl, slot_cmp);
    int64_t frame = 0;
    const bool share = c->opt > SGCC_O0 && !sc.has_asm && !sc.has_setjmp;
    for (int i = 0; i < ns; i++) {
        sgcc_obj_t *const v = sl[i].v;
        int off = (int)frame;
        // 番地を取られていない小さな変数は、生きている間が重ならなければ同じ場所に置く
        if (share && !v->cg_taken && !ty_agg(v->ty)) {
            for (int j = 0; j < i; j++) {
                const sgcc_obj_t *const u = sl[j].v;
                if (u->cg_taken || ty_agg(u->ty) || sl[j].size != sl[i].size) continue;
                bool clash = false;
                for (int k = 0; k < i && !clash; k++)
                    clash = sl[k].v->offset < u->offset + sl[i].size && u->offset < sl[k].v->offset + sl[k].size &&
                            sl[k].v->cg_lo <= v->cg_hi && v->cg_lo <= sl[k].v->cg_hi;
                if (!clash) { off = u->offset; break; }
            }
        }
        v->offset = off;
        if (off == (int)frame) frame += sl[i].size;
    }
    free(sl);
    if (frame > 30000) { m09_err(c, 0, "frame of '%s' is too large", fn->name); return; }
    const int fr = (int)frame;
    int at = fr + m09_mask_size(save) + 2;
    for (int i = np - 1; i >= 0; i--) {
        par[i]->offset = at;
        at += ty_agg(par[i]->ty) ? 2 : vs(par[i]->ty);
    }
    c->va_off = at;
    fn->stack_size = fr;

    if (c->list) fprintf(c->list, "\n");
    m09_ins_t *g = m09_add(c, O_GLOB);
    g->ea.sym = m09_sym(c, fn->name);
    g->val = !fn->is_static;
    c->epi = m09_newlab(c);
    // 小さなフレームは、レジスタを余分に積んで取る
    int pad = 0;
    if (c->opt > SGCC_O0 && fr > 0 && fr <= 4) pad = fr == 1 ? PM_A : fr == 2 ? PM_X : fr == 3 ? (PM_A | PM_X) : (PM_D | PM_X);
    for (int k = 0; k < 2; k++) { // val = 1: 深さに数えない
        if (k == 0 ? !(save | pad) : !(fr && !pad)) continue;
        if (k == 0) m09_add(c, O_PSHS)->ea.off = save | pad;
        else ope(c, O_LEAS, ea_ix(XR_S, -fr));
        c->ins[c->nins - 1].val = 1;
    }
    if (c->ufp) m09_tfr(c, T_S, T_U);
    c->depth = 0;
    for (int i = 0; i < np; i++) {
        const int r = reg_of(par[i]);
        if (r >= 0) ope(c, r == XR_U ? O_LDU : O_LDY, ea_new(EM_FRM, 0, par[i]->offset, -1));
    }
    gen_stmt(c, fn->body);
    m09_label(c, c->epi);
    if (c->ufp) ope(c, O_LEAS, ea_ix(XR_U, fr));
    else if (fr) {
        // 戻り値に使わないレジスタで降ろせるなら、いっしょに降ろす
        ope(c, O_LEAS, ea_ix(XR_S, fr));
    }
    if (save) m09_add(c, O_PULS)->ea.off = save | PM_PC;
    else op0(c, O_RTS);
    if (c->diag->has_error) return;
    if (c->opt > SGCC_O0 && !sc.has_asm) m09_peephole(c);
    m09_flush(c);
    const int s = m09_find(c, fn->name);
    if (s >= 0 && c->syms[s].sec >= 0) c->syms[s].size = c->secs[c->cur_sec].b.len - c->syms[s].off;
}

// ---- データ ----
static void m09_globals(m09_ctx_t *c, const sgcc_unit_t *u) {
    for (const sgcc_obj_t *g = u->globals; g && !c->diag->has_error; g = g->next) {
        if (g->is_func || g->is_extern) continue;
        const int tsz = (g->ty && g->ty->size > 0) ? g->ty->size : 0;
        int sz = g->init_len > tsz ? g->init_len : tsz;
        if (sz <= 0) sz = 1;
        if (sz > 65000) { m09_err(c, 0, "'%s' is too large", g->name); return; }
        const bool str = strncmp(g->name, ".Lstr", 5) == 0;
        const bool user = g->section && *g->section;
        const bool init = g->has_init || g->init_data || g->init_relocs;
        const int s = user ? m09_section(c, g->section, false, strncmp(g->section, ".bss", 4) == 0)
                    : str && !g->init_relocs ? m09_section(c, ".rodata", false, false)
                    : init ? m09_section(c, ".data", false, false) : m09_section(c, ".bss", false, true);
        m09_sec_t *const sec = &c->secs[s];
        const uint32_t off = sec->is_bss ? sec->bss : sec->b.len;
        m09_def(c, m09_sym(c, g->name), s, off, (uint32_t)sz, !str && !g->is_static, false);
        if (c->list) fprintf(c->list, "%s\t%s: RMB %d\n", sec->is_bss ? "; bss" : "; data", g->name, sz);
        if (sec->is_bss) { sec->bss += (uint32_t)sz; continue; }
        const int n = g->init_data ? g->init_len : 0;
        if (n > 0) m09_bytes(&sec->b, g->init_data, (uint32_t)n);
        if (sz > n) m09_bytes(&sec->b, NULL, (uint32_t)(sz - n));
        for (const sgcc_greloc_t *r = g->init_relocs; r; r = r->next) {
            if (r->offset < 0 || r->offset + 2 > sz) { m09_err(c, 0, "bad relocation in '%s'", g->name); return; }
            c->secs[s].b.data[off + (uint32_t)r->offset] = 0;
            c->secs[s].b.data[off + (uint32_t)r->offset + 1u] = 0;
            m09_reloc(c, s, off + (uint32_t)r->offset, SGCC_ELF_R_M09_16, m09_sym(c, r->sym_name), (int32_t)r->addend);
        }
    }
}
static void m09_unit(m09_ctx_t *c, const sgcc_unit_t *u) {
    m09_globals(c, u);
    for (sgcc_obj_t *g = u->globals; g && !c->diag->has_error; g = g->next) {
        if (!g->is_func || !g->is_defined) continue;
        m09_func(c, g);
        sgcc_fn_emitted(u, g);
    }
}
