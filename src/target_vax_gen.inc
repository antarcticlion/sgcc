// target_vax_gen.inc — VAX のコード生成（式・文・関数・データ） (MIT License)
typedef sgcc_node_t node_t;
typedef sgcc_type_t type_t;

// 値は番地の形（vop_t）で受け渡す。gen の d は書く先で、VM_NONE なら値のある場所をそのまま返すか、
// 一時レジスタを取って返す。書く先には最後の 1 命令だけが書く（途中では壊さない）。
enum { G_ONCE = 1 }; // 返した番地を 1 命令で 1 回だけ読む・書く（(r)+ を返してよい）
static void gen(vctx_t *c, const node_t *n, vop_t *d, int fl);
static void gen_conv(vctx_t *c, const node_t *n, const type_t *to, vop_t *d, int fl);
static void gen_void(vctx_t *c, const node_t *n);
static void gen_stmt(vctx_t *c, const node_t *n);
static void gen_branch(vctx_t *c, const node_t *n, bool on, int lab);
static void gen_assign(vctx_t *c, const node_t *n, vop_t *d);
static void gen_call(vctx_t *c, const node_t *n, vop_t *d);

// ---- 型 ----
static bool ty_agg(const type_t *t) { // 番地で扱う型
    if (!t) return false;
    switch (t->kind) {
    case TY_STRUCT: case TY_UNION: case TY_ARRAY: case TY_FUNC: case TY_LLONG: case TY_COMPLEX: return true;
    default: return false;
    }
}
static char tl(const type_t *t) { // 値の種類。void は 0、番地で扱う型は番地の 'l'
    if (!t || ty_agg(t)) return 'l';
    if (t->kind == TY_VOID) return 0;
    if (t->kind == TY_FLOAT) return 'f';
    if (t->kind == TY_DOUBLE) return 'd';
    return (t->size <= 1) ? 'b' : (t->size <= 2) ? 'w' : 'l';
}
static bool ty_fp(const type_t *t) { return t && (t->kind == TY_FLOAT || t->kind == TY_DOUBLE); }
static bool ty_int(const type_t *t) { return t && t->kind != TY_VOID && !ty_fp(t) && !ty_agg(t); }
static int isz(const type_t *t) { const char k = tl(t); return k == 'b' ? 1 : k == 'w' ? 2 : k == 'd' ? 8 : k ? 4 : 0; }
static bool ty_uns(const type_t *t) { return t && (t->is_unsigned || t->kind == TY_PTR || t->kind == TY_BOOL || ty_agg(t)); }
static bool is_bool(const type_t *t) { return t && t->kind == TY_BOOL; }
static bool is_num(const node_t *n) { return n && n->kind == ND_NUM && ty_int(n->ty); }
static int32_t fit(int64_t v, const type_t *t) { // 型の幅に合わせた値
    if (is_bool(t)) return v != 0;
    switch (isz(t)) {
    case 1: return ty_uns(t) ? (int32_t)(uint8_t)v : (int32_t)(int8_t)v;
    case 2: return ty_uns(t) ? (int32_t)(uint16_t)v : (int32_t)(int16_t)v;
    default: return (int32_t)(uint32_t)v;
    }
}
static int32_t num_val(const node_t *n) { return fit(n->ival, n->ty); }
// 下位 sz バイトだけを使うとき、関係のない変換を外す
static const node_t *low_of(const node_t *n, int sz) {
    while (n && n->kind == ND_CAST && n->lhs && !is_bool(n->ty) && ty_int(n->ty) && ty_int(n->lhs->ty) &&
           isz(n->ty) >= sz && isz(n->lhs->ty) >= sz) n = n->lhs;
    return n;
}
static int var_reg(const node_t *n) { // レジスタに置いた変数なら、その番号
    return (n && n->kind == ND_VAR && n->var && n->var->is_local && n->var->reg) ? n->var->reg : -1;
}
static int vx_log2(int32_t v) {
    if (v <= 0 || (v & (v - 1))) return -1;
    int k = 0;
    while ((v >> k) != 1) k++;
    return k;
}

// ---- 一時レジスタと控え ----
static int n_free(const vctx_t *c) {
    int n = 0;
    for (int r = 0; r < 6; r++) n += !(c->busy & (1u << r));
    return n;
}
static vop_t treg_from(vctx_t *c, char ty, int lo) { // なければ VM_NONE
    const unsigned w = ty == 'd' || ty == 'q' ? 3u : 1u;
    for (int r = lo; r + (w == 3u) < 6; r++) {
        if (c->busy & (w << r)) continue;
        vop_t o = vo_reg(r);
        o.own = (uint8_t)(w << r);
        c->busy |= o.own;
        c->used |= o.own & ~3u;
        return o;
    }
    return vo(VM_NONE, 0, 0, -1);
}
static vop_t treg(vctx_t *c, char ty) {
    const vop_t o = treg_from(c, ty, 0);
    if (o.mode == VM_NONE) { vx_err(c, 0, "internal: out of temporary registers"); return vo_reg(0); }
    return o;
}
static vop_t vslot(vctx_t *c) { // フレームに 8 バイトの控えを取る
    int i = 0;
    while (i < c->nslot && c->slot_used[i]) i++;
    if (i == c->nslot) {
        if (i >= 250) { vx_err(c, 0, "internal: expression is too complex"); i = 0; c->nslot = 0; }
        const int cap = c->cap_slot;
        VX_GROW(c->slots, c->nslot, c->cap_slot, 8);
        if (c->cap_slot != cap) c->slot_used = (bool *)realloc(c->slot_used, (size_t)c->cap_slot * sizeof *c->slot_used);
        c->frame = (c->frame + 11) & ~3;
        c->slots[c->nslot++] = -c->frame;
    }
    c->slot_used[i] = true;
    vop_t o = vo_disp(R_FP, c->slots[i]);
    o.slot = (uint8_t)(i + 1);
    return o;
}
static void rel(vctx_t *c, const vop_t *o) {
    c->busy &= ~(unsigned)o->own;
    if (o->slot) c->slot_used[o->slot - 1] = false;
}
static void want(vctx_t *c, vop_t *d, char ty) { if (d->mode == VM_NONE) *d = treg(c, ty); }

// ---- 命令の選び方 ----
static int ot(int op, char ty) { // 大きさに合う命令
    if (ty == 'b') return op;
    if (ty == 'w') return op + 0x20;
    if (ty == 'l') return op + 0x40;
    const int b = ty == 'f' ? 0x40 : 0x60;
    switch (op) {
    case O_MOV: return b + 0x10;
    case O_CMP: return b + 0x11;
    case O_MNEG: return b + 0x12;
    case O_TST: return b + 0x13;
    case O_CLR: return ty == 'f' ? O_CLR + 0x40 : O_CLRQ;
    default: return b + (op - O_ADD2);
    }
}
static int mova_op(int size) { return size == 2 ? O_MOVAW : size == 4 ? O_MOVAL : size == 8 ? O_MOVAQ : O_MOVAB; }
static bool is_push(const vop_t *d) { return d->mode == VM_DEC && d->reg == R_SP && !d->idx; }
static bool is_const(const vop_t *o) { return o->mode == VM_IMM || o->mode == VM_FIMM; }
static void mova(vctx_t *c, int size, vop_t e, vop_t d) {
    if (is_push(&d)) op1(c, size == 2 ? O_PUSHAW : size == 4 ? O_PUSHAL : size == 8 ? O_PUSHAQ : O_PUSHAB, e);
    else op2(c, mova_op(size), e, d);
}
static void mov(vctx_t *c, char ty, vop_t s, vop_t d) {
    if (vo_same(&s, &d) && !vo_steps(&s)) return;
    if (s.mode == VM_FIMM) {
        double v;
        memcpy(&v, &s.u.fv, 8);
        if (vx_fbits(v, ty) == 0) op1(c, ot(O_CLR, ty), d);
        else op2(c, ot(O_MOV, ty), s, d);
        return;
    }
    if (ty == 'f') ty = 'l'; // 中身を見ずに写す（使われない値で例外にならない）
    if (ty == 'd' || ty == 'q') { op2(c, O_MOVQ, s, d); return; }
    if (s.mode == VM_IMM && s.u.a.sym >= 0) { mova(c, 1, vo(VM_SYM, 0, s.u.a.off, s.u.a.sym), d); return; }
    if (s.mode == VM_IMM) {
        const int32_t v = ty == 'b' ? (int32_t)(int8_t)s.u.a.off : ty == 'w' ? (int32_t)(int16_t)s.u.a.off : s.u.a.off;
        s.u.a.off = v;
        if (v == 0) { op1(c, ot(O_CLR, ty), d); return; }
        if (v < 0 && v >= -64) { s.u.a.off = ~v; op2(c, ot(O_MCOM, ty), s, d); return; }
        if (v >= 64 || v < 0) {
            const bool u8 = v >= 0 && v <= 255, s8 = v >= -128 && v <= 127, u16 = v >= 0 && v <= 65535, s16 = v >= -32768 && v <= 32767;
            if (ty == 'w' && (u8 || s8)) { op2(c, u8 ? O_MOVZBW : O_CVTBW, s, d); return; }
            if (ty == 'l' && (u8 || s8)) { op2(c, u8 ? O_MOVZBL : O_CVTBL, s, d); return; }
            if (ty == 'l' && (u16 || s16)) { op2(c, u16 ? O_MOVZWL : O_CVTWL, s, d); return; }
        }
    }
    if (ty == 'l' && is_push(&d)) op1(c, O_PUSHL, s);
    else op2(c, ot(O_MOV, ty), s, d);
}
// d = a op b（op は 2 オペランドの方の番号）
static void alu(vctx_t *c, int op, char ty, vop_t a, vop_t b, vop_t d) {
    const bool in = ty == 'b' || ty == 'w' || ty == 'l';
    const bool com = op == O_ADD2 || op == O_MUL2 || op == O_BIS2 || op == O_XOR2;
    if (com && (is_const(&a) || vo_same(&b, &d)) && !vo_steps(&a) && !vo_steps(&b)) { const vop_t t = a; a = b; b = t; }
    if (in && (op == O_ADD2 || op == O_SUB2) && b.mode == VM_IMM && b.u.a.sym < 0) {
        int32_t v = b.u.a.off;
        if (v == 0) { mov(c, ty, a, d); return; }
        if (v < 0 && v >= -63) { v = -v; op = op == O_ADD2 ? O_SUB2 : O_ADD2; b.u.a.off = v; }
        if (v == 1 && vo_same(&a, &d) && !vo_steps(&d)) { op1(c, ot(op == O_ADD2 ? O_INC : O_DEC, ty), d); return; }
        if (ty == 'l' && (v > 63 || v < 0) && a.mode == VM_REG && v != INT32_MIN) {
            mova(c, 1, vo_disp(a.reg, op == O_ADD2 ? v : -v), d);
            return;
        }
    }
    if (vo_same(&a, &d) && !vo_steps(&d)) op2(c, ot(op, ty), b, d);
    else op3(c, ot(op, ty) + 1, b, a, d);
}
// 整数の幅を変える
static void widen(vctx_t *c, char from, bool uns, char to, vop_t s, vop_t d) {
    if (s.mode == VM_IMM) { mov(c, to, s, d); return; }
    const int op = from == 'b' ? (to == 'w' ? (uns ? O_MOVZBW : O_CVTBW) : (uns ? O_MOVZBL : O_CVTBL)) : (uns ? O_MOVZWL : O_CVTWL);
    op2(c, op, s, d);
}
// d が決まっていれば値 v を写し、なければ v をそのまま返す
static void deliver(vctx_t *c, char ty, vop_t v, vop_t *d) {
    if (d->mode == VM_NONE) { *d = v; return; }
    mov(c, ty, v, *d);
    rel(c, &v);
}
static void load(vctx_t *c, char ty, vop_t *v) { // 自分の一時レジスタに入れる
    if (v->mode == VM_REG && v->own) return;
    rel(c, v);
    const vop_t t = treg(c, ty);
    mov(c, ty, *v, t);
    *v = t;
}

// ---- ほかの式を計算する間、手元の値を守る ----
static bool has_kind(const node_t *n, bool (*f)(const node_t *)) {
    for (; n; n = n->next) {
        if (f(n) || has_kind(n->lhs, f) || has_kind(n->rhs, f) || has_kind(n->cond, f) || has_kind(n->then_br, f) ||
            has_kind(n->else_br, f) || has_kind(n->init, f) || has_kind(n->inc, f) || has_kind(n->body, f) || has_kind(n->args, f))
            return true;
    }
    return false;
}
static bool clobbers(const node_t *n) { // 兄弟（next）は見ない
    if (!n) return false;
    if (n->kind == ND_CALL || n->kind == ND_STMT_EXPR) return true;
    if (n->kind == ND_ASSIGN && ty_agg(n->ty)) return true;
    if (n->kind == ND_DIV || n->kind == ND_MOD) return true;
    if (clobbers(n->lhs) || clobbers(n->rhs) || clobbers(n->cond) || clobbers(n->then_br) || clobbers(n->else_br)) return true;
    return false;
}
static void hold(vctx_t *c, vop_t *a, char ty, const node_t *next) {
    if (is_const(a)) return;
    const bool call = clobbers(next);
    const bool loose = !(a->mode == VM_REG && a->own) && !a->slot; // 値が置き場にあるまま
    if (!(loose && !sgcc_no_side(next)) && !(call && (a->own & 3u)) && !(a->own && n_free(c) < 4)) return;
    const vop_t old = *a;
    rel(c, a);
    vop_t t = vo(VM_NONE, 0, 0, -1);
    if (n_free(c) - (ty == 'd' ? 2 : 1) >= 4) t = treg_from(c, ty, call ? 2 : 0);
    if (t.mode == VM_NONE) t = vslot(c);
    mov(c, ty, old, t);
    *a = t;
}
static void hold_ea(vctx_t *c, vop_t *e, int size, const node_t *next) { // 番地のほうを守る
    const bool regs = e->own || e->idx || (e->mode != VM_SYM && e->mode != VM_ABS && e->reg != R_FP && e->reg != R_AP) ||
                      e->mode == VM_IND || e->mode == VM_SYMI;
    if (!regs || e->mode == VM_REG) return;
    const bool call = clobbers(next);
    if (sgcc_no_side(next) && !(call && (e->own & 3u)) && !(e->own && n_free(c) < 4)) return;
    const vop_t old = *e;
    rel(c, e);
    vop_t t = vo(VM_NONE, 0, 0, -1);
    if (n_free(c) >= 5) t = treg_from(c, 'l', call ? 2 : 0);
    if (t.mode == VM_NONE) t = vslot(c);
    mova(c, size, old, t);
    t.mode = t.mode == VM_REG ? VM_DISP : VM_IND;
    *e = t;
}
// 呼び出しなどで壊れるレジスタ（clob）のうち、使っているものを控える
typedef struct { vop_t s[6]; int r[6]; int n; } vsave_t;
static void save_live(vctx_t *c, unsigned clob, vsave_t *sv) {
    sv->n = 0;
    for (int r = 0; r < 6; r++) {
        if (!(c->busy & clob & (1u << r))) continue;
        sv->s[sv->n] = vslot(c);
        sv->r[sv->n] = r;
        mov(c, 'l', vo_reg(r), sv->s[sv->n++]);
    }
}
static void restore_live(vctx_t *c, const vsave_t *sv) {
    for (int i = 0; i < sv->n; i++) {
        mov(c, 'l', sv->s[i], vo_reg(sv->r[i]));
        rel(c, &sv->s[i]);
    }
}
// r0（と r1）に出た結果を受け取る。控えを戻す前に呼ぶ
static void take_result(vctx_t *c, char ty, vop_t *d, const vsave_t *sv) {
    vop_t r = vo_reg(0);
    const unsigned m = ty == 'd' ? 3u : 1u;
    if (d->mode == VM_NONE && !(c->busy & m)) {
        r.own = (uint8_t)m;
        c->busy |= m;
        *d = r;
    } else {
        if (d->mode == VM_NONE) *d = treg_from(c, ty, 2);
        if (d->mode == VM_NONE) *d = vslot(c);
        bool uses = false; // d の番地に、壊れたレジスタを使っている
        for (int i = 0; i < sv->n; i++) uses = uses || (d->mode != VM_REG && (d->reg == sv->r[i] || d->idx == sv->r[i] + 1));
        if (uses) {
            const vop_t t = vslot(c);
            mov(c, ty, r, t);
            restore_live(c, sv);
            mov(c, ty, t, *d);
            rel(c, &t);
            return;
        }
        mov(c, ty, r, *d);
    }
    restore_live(c, sv);
}

// ---- 番地の分解 ----
typedef struct {
    int kind; // 0 = 変数 var、1 = 数、2 = 式 e（ポインタの値）
    const sgcc_obj_t *var;
    const node_t *e;
    int32_t off;
} split_t;
static split_t addr_split(const node_t *n, bool value) {
    split_t s = {2, NULL, n, 0};
    if (!n) return s;
    if (value) {
        switch (n->kind) {
        case ND_NUM: s.kind = 1; s.e = NULL; s.off = (int32_t)(uint32_t)n->ival; return s;
        case ND_ADDR: return addr_split(n->lhs, false);
        case ND_CAST:
            if (!n->lhs || is_bool(n->ty) || !ty_int(n->ty) || isz(n->ty) != 4) return s;
            if (ty_agg(n->lhs->ty)) return n->ty->kind == TY_PTR ? addr_split(n->lhs, true) : s;
            if (ty_int(n->lhs->ty) && isz(n->lhs->ty) == 4) return addr_split(n->lhs, true);
            return s;
        case ND_ADD: case ND_SUB: {
            if (!ty_int(n->ty) || isz(n->ty) != 4) return s;
            const node_t *l = n->lhs, *r = n->rhs;
            if (n->kind == ND_ADD && is_num(l) && !is_num(r)) { const node_t *t = l; l = r; r = t; }
            if (!is_num(r) || isz(l->ty) != 4 || ty_fp(l->ty)) return s;
            s = addr_split(l, true);
            s.off = (int32_t)((uint32_t)s.off + (n->kind == ND_ADD ? (uint32_t)num_val(r) : 0u - (uint32_t)num_val(r)));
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
        s.off += n->member->offset;
        return s;
    case ND_DEREF: return addr_split(n->lhs, true);
    case ND_CPART:
        s = addr_split(n->lhs, true);
        if (n->ival) s.off += (n->lhs->ty && n->lhs->ty->base) ? n->lhs->ty->base->size : 8;
        return s;
    default: return s; // 構造体を返す呼び出しなど: 値が番地
    }
}
static bool is_lval(const node_t *n) {
    return n && (n->kind == ND_VAR || n->kind == ND_DEREF || n->kind == ND_MEMBER || n->kind == ND_CPART);
}
static bool is_scalar_lv(const node_t *n) { return is_lval(n) && !ty_agg(n->ty) && tl(n->ty); }
// (p = p + k) の形なら変数の節と k
static const node_t *pre_step(const node_t *n, int32_t *k) {
    if (!n || n->kind != ND_ASSIGN || !n->lhs || var_reg(n->lhs) < 0 || tl(n->lhs->ty) != 'l') return NULL;
    const split_t s = addr_split(n->rhs, true);
    if (s.kind != 2 || !s.e || s.e->kind != ND_VAR || s.e->var != n->lhs->var) return NULL;
    *k = s.off;
    return n->lhs;
}
// (p = p + k) - k の形（値は古い p）
static const node_t *post_step(const split_t *s, int32_t *k) {
    if (s->kind != 2 || !s->e) return NULL;
    const node_t *const v = pre_step(s->e, k);
    return (v && *k == -s->off) ? v : NULL;
}

static vop_t var_ea(vctx_t *c, const sgcc_obj_t *v, int32_t off) {
    if (!v->is_local) return vo(VM_SYM, 0, off, vx_sym(c, v->name));
    if (v->reg) return vo_reg(v->reg); // off は 0 のはず（番地を取られていない）
    return vo_disp(v->cg_skip ? R_AP : R_FP, v->offset + off); // cg_skip: 引数
}
static vop_t ea_at(vop_t e, int k) { e.u.a.off += k; return e; }
static void plain_ea(vctx_t *c, vop_t *e, int size) { // ずらしながら使える形にする
    if (!e->idx && (e->mode == VM_DISP || e->mode == VM_SYM || e->mode == VM_ABS)) return;
    const vop_t old = *e;
    rel(c, e);
    const vop_t t = treg(c, 'l');
    mova(c, size, old, t);
    *e = t;
    e->mode = VM_DISP;
}
// i が x * 2^k（k は 1〜3）なら x と大きさ
static const node_t *scaled(const node_t *i, int *size) {
    i = low_of(i, 4);
    if ((i->kind != ND_MUL && i->kind != ND_SHL) || !is_num(i->rhs) || !ty_int(i->ty) || isz(i->ty) != 4) return NULL;
    const int k = i->kind == ND_SHL ? num_val(i->rhs) : vx_log2(num_val(i->rhs));
    if (k < 1 || k > 3) return NULL;
    *size = 1 << k;
    return i->lhs;
}
// ポインタ s の指す先の番地の形。size は読み書きの大きさ（添字の倍率になる）。size = 0 なら何でもよく、
// 添字を使ったときの倍率を *sc に返す
static vop_t ptr_ea(vctx_t *c, split_t s, int size, int *sc, int fl) {
    if (sc) *sc = 1;
    if (s.kind == 0) return var_ea(c, s.var, s.off);
    if (s.kind == 1) return vo(VM_ABS, 0, s.off, -1);
    const node_t *const e = low_of(s.e, 4);
    int32_t k;
    const node_t *const pv = post_step(&s, &k), *const qv = pv ? NULL : pre_step(e, &k);
    if ((fl & G_ONCE) && pv && k == size) return vo(VM_INC, pv->var->reg, 0, -1);
    if ((fl & G_ONCE) && qv && s.off == 0 && k == -size) return vo(VM_DEC, qv->var->reg, 0, -1);
    if (pv) {
        const vop_t t = treg(c, 'l'), v = vo_reg(pv->var->reg);
        mov(c, 'l', v, t);
        alu(c, O_ADD2, 'l', v, vo_imm(k), v);
        vop_t o = vo_disp(t.reg, 0);
        o.own = t.own;
        return o;
    }
    if (var_reg(e) >= 0) return vo_disp(var_reg(e), s.off);
    if (e->kind == ND_ADD && ty_int(e->ty) && isz(e->ty) == 4) { // 土台 + 添字
        const node_t *p = e->lhs, *i = e->rhs, *x;
        int z = 0;
        if ((x = scaled(i, &z)) == NULL || (size && z != size)) {
            const node_t *y = scaled(p, &z);
            if (y && (!size || z == size)) { x = y; p = e->rhs; }
            else if (size <= 1) { // 倍率なし: 番地らしいほうを土台にする
                const split_t a = addr_split(i, true);
                if ((a.kind == 0 || i->ty->kind == TY_PTR) && p->ty->kind != TY_PTR) { const node_t *t = p; p = i; i = t; }
                x = i;
                z = 1;
            } else x = NULL;
        }
        if (x && isz(p->ty) == 4 && !ty_fp(p->ty)) {
            split_t b = addr_split(p, true);
            b.off = (int32_t)((uint32_t)b.off + (uint32_t)s.off);
            vop_t ix = vo(VM_NONE, 0, 0, -1);
            gen(c, x, &ix, 0);
            const char xt = tl(x->ty);
            if (xt != 'l') { // 添字は 32 ビットのレジスタ
                vop_t t = vo(VM_NONE, 0, 0, -1);
                rel(c, &ix);
                want(c, &t, 'l');
                widen(c, xt, ty_uns(x->ty), 'l', ix, t);
                ix = t;
            }
            hold(c, &ix, 'l', p);
            int bs = 1;
            vop_t o = ptr_ea(c, b, 0, &bs, 0);
            if (o.idx) plain_ea(c, &o, bs); // 土台にも添字があれば、番地を求めておく
            if (ix.mode != VM_REG) load(c, 'l', &ix);
            o.idx = (uint8_t)(ix.reg + 1);
            o.own |= ix.own;
            if (sc) *sc = z;
            return o;
        }
    }
    if (is_scalar_lv(e) && s.off == 0 && isz(e->ty) == 4) { // ポインタが置き場にある: *off(rn)
        vop_t o = vo(VM_NONE, 0, 0, -1);
        gen(c, e, &o, 0);
        if (o.mode == VM_DISP && !o.idx) { o.mode = VM_IND; return o; }
        if (o.mode == VM_SYM && !o.idx) { o.mode = VM_SYMI; return o; }
        load(c, 'l', &o);
        o.mode = VM_DISP;
        return o;
    }
    vop_t o = vo(VM_NONE, 0, 0, -1);
    gen(c, e, &o, 0);
    if (o.mode == VM_IMM) return vo(o.u.a.sym >= 0 ? VM_SYM : VM_ABS, 0, o.u.a.off + s.off, o.u.a.sym);
    if (o.mode != VM_REG) load(c, 'l', &o);
    o.mode = VM_DISP;
    o.u.a.off = s.off;
    return o;
}
static vop_t gen_ea(vctx_t *c, const node_t *n, int size, int fl) { return ptr_ea(c, addr_split(n, false), size, NULL, fl); }
static void gen_ptr(vctx_t *c, split_t s, vop_t *d) { // ポインタの値
    int sc = 1;
    vop_t e = ptr_ea(c, s, 0, &sc, 0);
    if (!e.idx) {
        if (e.mode == VM_SYM) { deliver(c, 'l', vo(VM_IMM, 0, e.u.a.off, e.u.a.sym), d); return; }
        if (e.mode == VM_ABS) { deliver(c, 'l', vo_imm(e.u.a.off), d); return; }
        if (e.mode == VM_IND) { e.mode = VM_DISP; deliver(c, 'l', e, d); return; }
        if (e.mode == VM_SYMI) { e.mode = VM_SYM; deliver(c, 'l', e, d); return; }
        if (e.mode == VM_DISP && e.u.a.off == 0) { e.mode = VM_REG; deliver(c, 'l', e, d); return; }
    }
    rel(c, &e);
    want(c, d, 'l');
    mova(c, sc, e, *d);
}
// 構造体などの置き場。size は 1 命令で写すときの大きさ（それ以外は 1）
static vop_t gen_obj(vctx_t *c, const node_t *n, int size) {
    if (is_lval(n)) return gen_ea(c, n, size, 0);
    vop_t o = vo(VM_NONE, 0, 0, -1);
    gen(c, n, &o, 0);
    if (o.mode == VM_IMM) return vo(o.u.a.sym >= 0 ? VM_SYM : VM_ABS, 0, o.u.a.off, o.u.a.sym);
    if (o.mode == VM_DISP && !o.idx) { o.mode = VM_IND; return o; }
    if (o.mode != VM_REG) load(c, 'l', &o);
    o.mode = VM_DISP;
    return o;
}
static void gen_copy(vctx_t *c, vop_t *d, vop_t *s, int n) {
    if (n <= 0) return;
    if (n == 1 || n == 2 || n == 4 || n == 8) { mov(c, n == 1 ? 'b' : n == 2 ? 'w' : n == 4 ? 'l' : 'q', *s, *d); return; }
    if (n <= 24 && (n & 3) == 0) {
        plain_ea(c, s, 1);
        plain_ea(c, d, 1);
        for (int k = 0; k < n; k += 8) {
            const int w = n - k >= 8 ? 8 : 4;
            mov(c, w == 8 ? 'q' : 'l', ea_at(*s, k), ea_at(*d, k));
        }
        return;
    }
    // movc3 は r0〜r5 を壊す。この 2 つの番地に使っている分は戻さなくてよい
    vsave_t sv;
    c->busy &= ~(unsigned)(s->own | d->own);
    c->used |= 0x3Cu;
    save_live(c, 0x3Fu, &sv);
    if (n <= 65535) op3(c, O_MOVC3, vo_imm(n), *s, *d);
    else {
        op1(c, O_PUSHL, vo_imm(n));
        // memcpy(d, s, n)。番地を求める間に r0・r1 は壊れない
        op1(c, O_PUSHAB, *s);
        op1(c, O_PUSHAB, *d);
        op2(c, O_CALLS, vo_imm(3), vo(VM_SYM, 0, 0, vx_sym(c, "memcpy")));
    }
    restore_live(c, &sv);
}

// ---- 変換 ----
static vop_t as_low(vctx_t *c, vop_t v, int from, int sz) { // 大きさ from の値の、下位 sz バイトの番地の形
    if (from != sz && (v.idx || vo_steps(&v))) load(c, from == 2 ? 'w' : 'l', &v);
    return v;
}
static vop_t gen_low(vctx_t *c, const node_t *n, int sz) { // 下位 sz バイトだけを使う値
    n = low_of(n, sz);
    if (is_num(n)) return vo_imm(num_val(n));
    vop_t v = vo(VM_NONE, 0, 0, -1);
    if (isz(n->ty) < sz) { // もっと小さい型は int に広げてから
        gen_conv(c, n, NULL, &v, 0);
        return as_low(c, v, 4, sz);
    }
    gen(c, n, &v, isz(n->ty) == sz ? G_ONCE : 0);
    return as_low(c, v, isz(n->ty), sz);
}
static char szl(int sz) { return sz == 1 ? 'b' : sz == 2 ? 'w' : 'l'; }
// 整数の式を下位 sz バイトだけ計算する（char c = a + b など）
static bool gen_narrow(vctx_t *c, const node_t *n, int sz, vop_t *d) {
    n = low_of(n, sz);
    const char ty = szl(sz);
    int op = 0;
    switch (n->kind) {
    case ND_ADD: op = O_ADD2; break;
    case ND_SUB: op = O_SUB2; break;
    case ND_MUL: op = O_MUL2; break;
    case ND_BITOR: op = O_BIS2; break;
    case ND_BITXOR: op = O_XOR2; break;
    case ND_BITNOT: case ND_NEG: {
        if (!ty_int(n->ty) || !ty_int(n->lhs->ty)) return false;
        const vop_t a = gen_low(c, n->lhs, sz);
        rel(c, &a);
        want(c, d, ty);
        op2(c, ot(n->kind == ND_NEG ? O_MNEG : O_MCOM, ty), a, *d);
        return true;
    }
    default: return false;
    }
    if (!ty_int(n->ty) || !ty_int(n->lhs->ty) || !ty_int(n->rhs->ty) || isz(n->lhs->ty) < sz || isz(n->rhs->ty) < sz) return false;
    vop_t a = gen_low(c, n->lhs, sz);
    hold(c, &a, ty, n->rhs);
    const vop_t b = gen_low(c, n->rhs, sz);
    rel(c, &a);
    rel(c, &b);
    want(c, d, ty);
    alu(c, op, ty, a, b, *d);
    return true;
}
static void gen_truth(vctx_t *c, const node_t *n, vop_t *d, char ty); // 0 / 1
static void gen_conv(vctx_t *c, const node_t *n, const type_t *to, vop_t *d, int fl) {
    const type_t *const from = n->ty;
    const char a = tl(from), b = tl(to);
    if (b == 0) { gen_void(c, n); return; }
    if (is_bool(to) && !is_bool(from)) { gen_truth(c, n, d, 'b'); return; }
    if (a == b) { gen(c, n, d, fl); return; }
    if (a == 0) { gen_void(c, n); if (d->mode == VM_NONE) *d = vo_imm(0); return; }
    const int as = isz(from), bs = isz(to);
    vop_t v = vo(VM_NONE, 0, 0, -1);
    if (ty_fp(from) && ty_fp(to)) {
        if (n->kind == ND_NUM) { deliver(c, b, vo_fp(b == 'f' ? sgcc_round_f32(n->fval) : n->fval), d); return; }
        gen(c, n, &v, G_ONCE);
        rel(c, &v);
        want(c, d, b);
        op2(c, b == 'd' ? O_CVTFD : O_CVTDF, v, *d);
        return;
    }
    if (ty_fp(from)) { // 実数 -> 整数。はみ出した上位は捨てられるので、符号なしも同じ命令でよい
        gen(c, n, &v, G_ONCE);
        rel(c, &v);
        const int cv = a == 'f' ? 0x4A : 0x6A;
        if (bs == 4) { want(c, d, 'l'); op2(c, cv, v, *d); return; }
        vop_t t = treg(c, 'l');
        op2(c, cv, v, t);
        deliver(c, b, t, d);
        return;
    }
    if (ty_fp(to)) { // 整数 -> 実数
        if (is_num(n)) {
            const double x = ty_uns(from) ? (double)(uint32_t)num_val(n) : (double)num_val(n);
            deliver(c, b, vo_fp(b == 'f' ? sgcc_round_f32(x) : x), d);
            return;
        }
        const int cv = b == 'f' ? 0x4C : 0x6C;
        // 符号つきの小さい型からの広げは、変換の命令に任せる
        while (n->kind == ND_CAST && ty_int(n->ty) && ty_int(n->lhs->ty) && !is_bool(n->ty) && !ty_uns(n->lhs->ty) && !ty_uns(n->ty) &&
               isz(n->lhs->ty) <= isz(n->ty)) n = n->lhs;
        const char nt = tl(n->ty);
        gen(c, n, &v, G_ONCE);
        if (!ty_uns(n->ty)) {
            rel(c, &v);
            want(c, d, b);
            op2(c, cv + (nt == 'b' ? 0 : nt == 'w' ? 1 : 2), v, *d);
            return;
        }
        if (nt != 'l') {
            rel(c, &v);
            const vop_t t = treg(c, 'l');
            widen(c, nt, true, 'l', v, t);
            rel(c, &t);
            want(c, d, b);
            op2(c, cv + 2, t, *d);
            return;
        }
        rel(c, &v);
        const vop_t t = treg(c, 'd');
        const int l = vx_newlab(c);
        op2(c, 0x6E, v, t); // cvtld
        vx_br(c, O_BGEQ, l);
        op2(c, 0x60, vo_fp(4294967296.0), t); // addd2
        vx_label(c, l);
        if (b == 'd') { deliver(c, 'd', t, d); return; }
        rel(c, &t);
        want(c, d, 'f');
        op2(c, O_CVTDF, t, *d);
        return;
    }
    if (is_num(n)) { deliver(c, b, vo_imm(fit(num_val(n), to)), d); return; }
    if (bs < as) {
        if (gen_narrow(c, n, bs, d)) return;
        vop_t t = gen_low(c, n, bs);
        if (!(fl & G_ONCE) && vo_steps(&t)) load(c, b, &t);
        deliver(c, b, t, d);
        return;
    }
    gen(c, n, &v, G_ONCE);
    rel(c, &v);
    want(c, d, b);
    widen(c, a, ty_uns(from), b, v, *d);
}

// ---- 比較と分岐 ----
// 比べる 2 つの値の型。広げる前の小さい型どうし（か、収まる定数）なら、その型で比べる
static const type_t *inner_ty(const node_t *n, const node_t **in) {
    while (n->kind == ND_CAST && ty_int(n->ty) && !is_bool(n->ty) && ty_int(n->lhs->ty) && isz(n->lhs->ty) <= isz(n->ty) &&
           (isz(n->lhs->ty) < isz(n->ty) ? true : isz(n->ty) == 4)) n = n->lhs;
    *in = n;
    return n->ty;
}
// 比較の命令を出す。符号なしで見るなら true
static bool gen_cmp(vctx_t *c, const node_t *l, const node_t *r) {
    const node_t *li = l, *ri = r;
    const type_t *const fp = tl(r->ty) == 'd' ? r->ty : ty_fp(l->ty) ? l->ty : ty_fp(r->ty) ? r->ty : NULL; // 実数なら、そろえる型
    char ty = fp ? tl(fp) : tl(l->ty);
    bool uns = (ty_uns(l->ty) && isz(l->ty) == 4) || (ty_uns(r->ty) && isz(r->ty) == 4); // 小さい型は int に広がる
    if (!fp) {
        const type_t *const lt = inner_ty(l, &li), *const rt = inner_ty(r, &ri);
        bool same = isz(lt) < 4 && isz(lt) == isz(rt) && ty_uns(lt) == ty_uns(rt) && !is_num(ri);
        if (isz(lt) < 4 && is_num(r)) {
            const int64_t v = uns ? (int64_t)(uint32_t)num_val(r) : (int64_t)num_val(r);
            same = v == (int64_t)fit(v, lt) || (ty_uns(lt) && v == (int64_t)(uint32_t)fit(v, lt));
            if (is_bool(lt) && v > 1) same = false;
            ri = r;
        }
        if (same) { ty = tl(lt); uns = ty_uns(lt); }
        else { li = l; ri = r; ty = 'l'; }
    }
    vop_t a = vo(VM_NONE, 0, 0, -1), b = a;
    if (ty == 'l' || fp) gen_conv(c, li, fp, &a, G_ONCE);
    else gen(c, li, &a, G_ONCE);
    const bool zero = fp ? (r->kind == ND_NUM && r->fval == 0.0) : (is_num(ri) && num_val(ri) == 0);
    if (zero) {
        if (a.mode == VM_IMM && a.u.a.sym >= 0) load(c, 'l', &a);
        op1(c, ot(O_TST, ty), a);
        rel(c, &a);
        return uns;
    }
    if (!sgcc_no_side(ri) && vo_steps(&a)) load(c, ty, &a);
    hold(c, &a, ty, ri);
    if (is_num(ri) && !fp) b = vo_imm(num_val(ri));
    else if (ty == 'l' || fp) gen_conv(c, ri, fp, &b, G_ONCE);
    else gen(c, ri, &b, G_ONCE);
    op2(c, ot(O_CMP, ty), a, b);
    rel(c, &a);
    rel(c, &b);
    return uns;
}
static bool bit_base(const vop_t *o) { return !o->idx && !is_const(o) && !vo_steps(o); }
// x & y が 0 でないかで分かれる
static void gen_bit_branch(vctx_t *c, const node_t *x, const node_t *y, bool on, int lab) {
    if (is_num(x) && !is_num(y)) { const node_t *t = x; x = y; y = t; }
    if (is_num(y)) {
        const uint32_t m = (uint32_t)num_val(y);
        const int sz = m <= 0xFFu ? 1 : m <= 0xFFFFu ? 2 : 4;
        int k = 0;
        const node_t *w = low_of(x, sz);
        if (m && (m & (m - 1u)) == 0) {
            while (!((m >> k) & 1u)) k++;
            if (w->kind == ND_SHR && is_num(w->rhs) && ty_int(w->ty) && isz(w->ty) == 4 && num_val(w->rhs) + k < 32 && num_val(w->rhs) >= 0) {
                k += num_val(w->rhs);
                w = w->lhs;
            }
            if (ty_int(w->ty) && isz(w->ty) * 8 > k) {
                vop_t v = vo(VM_NONE, 0, 0, -1);
                gen(c, w, &v, 0);
                if (!bit_base(&v)) load(c, tl(w->ty), &v);
                rel(c, &v);
                if (k == 0 && v.mode == VM_REG) { op2(c, on ? O_BLBS : O_BLBC, v, vo_lab(lab)); c->ins[c->nins - 1].lab = lab; }
                else { op3(c, on ? O_BBS : O_BBC, vo_imm(k), v, vo_lab(lab)); c->ins[c->nins - 1].lab = lab; }
                return;
            }
        }
        if (isz(low_of(x, sz)->ty) >= sz) {
            const vop_t v = gen_low(c, x, sz);
            op2(c, ot(O_BIT, szl(sz)), vo_imm((int32_t)m), v);
            rel(c, &v);
            vx_br(c, on ? O_BNEQ : O_BEQL, lab);
            return;
        }
    }
    vop_t a = vo(VM_NONE, 0, 0, -1), b = a;
    gen_conv(c, x, NULL, &a, 0);
    hold(c, &a, 'l', y);
    gen_conv(c, y, NULL, &b, 0);
    op2(c, ot(O_BIT, 'l'), a, b);
    rel(c, &a);
    rel(c, &b);
    vx_br(c, on ? O_BNEQ : O_BEQL, lab);
}
static void gen_branch(vctx_t *c, const node_t *n, bool on, int lab) { // n の真偽が on なら lab へ
    if (!n || c->diag->has_error) return;
    switch (n->kind) {
    case ND_NUM: {
        const bool v = ty_fp(n->ty) ? n->fval != 0.0 : num_val(n) != 0;
        if (v == on) vx_br(c, O_BRB, lab);
        return;
    }
    case ND_LOGNOT: gen_branch(c, n->lhs, !on, lab); return;
    case ND_COMMA: gen_void(c, n->lhs); gen_branch(c, n->rhs, on, lab); return;
    case ND_LOGAND: case ND_LOGOR:
        if ((n->kind == ND_LOGAND) == on) {
            const int skip = vx_newlab(c);
            gen_branch(c, n->lhs, !on, skip);
            gen_branch(c, n->rhs, on, lab);
            vx_label(c, skip);
        } else {
            gen_branch(c, n->lhs, on, lab);
            gen_branch(c, n->rhs, on, lab);
        }
        return;
    case ND_EQ: case ND_NE: case ND_LT: case ND_LE: {
        const node_t *l = n->lhs, *r = n->rhs;
        if (n->kind == ND_EQ || n->kind == ND_NE) {
            if (is_num(l) && !is_num(r)) { const node_t *t = l; l = r; r = t; }
            const bool sense = (n->kind == ND_NE) == on;
            if (is_num(r) && num_val(r) == 0) {
                if (l->kind == ND_EQ || l->kind == ND_NE || l->kind == ND_LT || l->kind == ND_LE || l->kind == ND_LOGAND ||
                    l->kind == ND_LOGOR || l->kind == ND_LOGNOT || (l->kind == ND_BITAND && ty_int(l->ty) && isz(l->ty) == 4)) {
                    gen_branch(c, l, sense, lab);
                    return;
                }
            }
            (void)gen_cmp(c, l, r);
            vx_br(c, sense ? O_BNEQ : O_BEQL, lab);
            return;
        }
        // 定数は右に置く（cmp の向きを変えると条件も変わる）
        bool flip = false;
        if (is_num(l) && !is_num(r)) { const node_t *t = l; l = r; r = t; flip = true; }
        const bool uns = gen_cmp(c, l, r);
        const bool lt = n->kind == ND_LT;
        int op = flip ? (lt ? (uns ? O_BGTRU : O_BGTR) : (uns ? O_BGEQU : O_BGEQ)) : (lt ? (uns ? O_BLSSU : O_BLSS) : (uns ? O_BLEQU : O_BLEQ));
        if (!on) op ^= 1;
        vx_br(c, op, lab);
        return;
    }
    case ND_BITAND:
        if (ty_int(n->ty) && isz(n->ty) == 4) { gen_bit_branch(c, n->lhs, n->rhs, on, lab); return; }
        break;
    case ND_CAST:
        if (ty_int(n->ty) && ty_int(n->lhs->ty) && (isz(n->ty) >= isz(n->lhs->ty) || is_bool(n->ty))) { gen_branch(c, n->lhs, on, lab); return; }
        if (is_bool(n->ty)) { gen_branch(c, n->lhs, on, lab); return; }
        break;
    default: break;
    }
    vop_t v = vo(VM_NONE, 0, 0, -1);
    gen(c, n, &v, G_ONCE);
    if (v.mode == VM_IMM && v.u.a.sym >= 0) load(c, 'l', &v);
    op1(c, ot(O_TST, tl(n->ty)), v);
    rel(c, &v);
    vx_br(c, on ? O_BNEQ : O_BEQL, lab);
}
// 値をまとめて置く場所（分かれ道の両側から書く）
static void want_join(vctx_t *c, vop_t *d, char ty, const node_t *x, const node_t *y) {
    if (d->mode != VM_NONE) return;
    if (n_free(c) - (ty == 'd' ? 2 : 1) >= 4) *d = treg_from(c, ty, (clobbers(x) || clobbers(y)) ? 2 : 0);
    if (d->mode == VM_NONE) *d = vslot(c);
}
static void gen_truth(vctx_t *c, const node_t *n, vop_t *d, char ty) {
    if (is_num(n)) { deliver(c, ty, vo_imm(num_val(n) != 0), d); return; }
    if (is_bool(n->ty) && ty == 'b') { gen(c, n, d, 0); return; }
    const int l1 = vx_newlab(c), l2 = vx_newlab(c);
    gen_branch(c, n, true, l1);
    want(c, d, ty);
    if (vo_steps(d)) { // 2 か所で書くので、両方の道で 1 回ずつ
        mov(c, ty, vo_imm(0), *d);
        vx_br(c, O_BRB, l2);
        vx_label(c, l1);
        mov(c, ty, vo_imm(1), *d);
        vx_label(c, l2);
        return;
    }
    mov(c, ty, vo_imm(0), *d);
    vx_br(c, O_BRB, l2);
    vx_label(c, l1);
    mov(c, ty, vo_imm(1), *d);
    vx_label(c, l2);
}

// ---- 演算 ----
static vop_t gen_val(vctx_t *c, const node_t *n) { // 32 ビットの整数（小さい型は広げる）
    vop_t v = vo(VM_NONE, 0, 0, -1);
    gen_conv(c, n, NULL, &v, G_ONCE);
    return v;
}
// to は実数の演算の型（NULL なら 32 ビットの整数）。混ざった型（float と整数など）はここでそろえる
static void gen_two(vctx_t *c, const node_t *l, const node_t *r, const type_t *to, vop_t *a, vop_t *b) {
    *a = *b = vo(VM_NONE, 0, 0, -1);
    gen_conv(c, l, to, a, 0);
    hold(c, a, to ? tl(to) : 'l', r);
    gen_conv(c, r, to, b, 0);
}
static void gen_div(vctx_t *c, const node_t *n, vop_t *d) {
    const bool mod = n->kind == ND_MOD, uns = ty_uns(n->ty);
    vop_t a, b;
    if (!uns) {
        gen_two(c, n->lhs, n->rhs, NULL, &a, &b);
        if (!mod) {
            rel(c, &a);
            rel(c, &b);
            want(c, d, 'l');
            alu(c, O_DIV2, 'l', a, b, *d);
            return;
        }
        // emul で 64 ビットへ符号を広げ、ediv で余りだけを取る
        rel(c, &a);
        vop_t q = treg_from(c, 'd', 0);
        if (q.mode == VM_NONE) { // 続いた 2 つが空くように、割る数を控えへ
            const vop_t s = vslot(c);
            mov(c, 'l', b, s);
            rel(c, &b);
            b = s;
            q = treg(c, 'd');
        }
        op4(c, O_EMUL, vo_imm(0), vo_imm(0), a, q);
        rel(c, &b);
        vop_t t = vo(VM_NONE, 0, 0, -1);
        if (d->mode == VM_NONE) { t = vo_reg(q.reg + 1); op4(c, O_EDIV, b, q, vo_reg(q.reg), t); c->busy &= ~(unsigned)q.own; t.own = (uint8_t)(1u << t.reg); c->busy |= t.own; *d = t; }
        else { op4(c, O_EDIV, b, q, vo_reg(q.reg), *d); rel(c, &q); }
        return;
    }
    if (is_num(n->rhs) && num_val(n->rhs) > 1) { // 割る数が 31 ビットまでの定数: 商は 31 ビットに収まる
        a = gen_val(c, n->lhs);
        rel(c, &a);
        const vop_t q = treg(c, 'd');
        mov(c, 'l', a, vo_reg(q.reg));
        op1(c, ot(O_CLR, 'l'), vo_reg(q.reg + 1));
        op4(c, O_EDIV, vo_imm(num_val(n->rhs)), q, vo_reg(q.reg), vo_reg(q.reg + 1));
        vop_t t = vo_reg(q.reg + (mod ? 1 : 0));
        c->busy &= ~(unsigned)q.own;
        t.own = (uint8_t)(1u << t.reg);
        c->busy |= t.own;
        deliver(c, 'l', t, d);
        return;
    }
    // __vax_udiv: r0 / r1 -> 商 r0、余り r1。ほかは壊さない
    gen_two(c, n->lhs, n->rhs, NULL, &a, &b);
    rel(c, &a);
    rel(c, &b);
    vsave_t sv;
    save_live(c, 3u, &sv);
    const bool b_r0 = (b.mode == VM_REG && b.reg == 0) || (b.mode != VM_REG && !is_const(&b) && ((b.reg == 0 && b.mode != VM_SYM && b.mode != VM_ABS && b.mode != VM_SYMI) || b.idx == 1));
    const bool a_r1 = (a.mode == VM_REG && a.reg == 1) || (a.mode != VM_REG && !is_const(&a) && ((a.reg == 1 && a.mode != VM_SYM && a.mode != VM_ABS && a.mode != VM_SYMI) || a.idx == 2));
    if (b_r0 && a_r1) {
        mov(c, 'l', b, vo_push());
        mov(c, 'l', a, vo_reg(0));
        mov(c, 'l', vo(VM_INC, R_SP, 0, -1), vo_reg(1));
    } else if (b_r0) { mov(c, 'l', b, vo_reg(1)); mov(c, 'l', a, vo_reg(0)); }
    else { mov(c, 'l', a, vo_reg(0)); mov(c, 'l', b, vo_reg(1)); }
    op1(c, O_JSB, vo(VM_SYM, 0, 0, vx_sym(c, "__vax_udiv")));
    if (mod) mov(c, 'l', vo_reg(1), vo_reg(0));
    take_result(c, 'l', d, &sv);
}
static void gen_shift(vctx_t *c, const node_t *n, vop_t *d) {
    const bool left = n->kind == ND_SHL, uns = ty_uns(n->lhs->ty) && isz(n->lhs->ty) == 4;
    if (is_num(n->rhs)) {
        const int k = num_val(n->rhs) & 31;
        vop_t a = vo(VM_NONE, 0, 0, -1);
        gen_conv(c, n->lhs, NULL, &a, 0);
        if (k == 0) { deliver(c, 'l', a, d); return; }
        if (!left && uns && is_const(&a)) load(c, 'l', &a);
        if (!left && uns && !bit_base(&a)) load(c, 'l', &a);
        rel(c, &a);
        want(c, d, 'l');
        if (!left && uns) {
            const bool mem = a.mode == VM_DISP || a.mode == VM_SYM || a.mode == VM_ABS;
            if (mem && k == 24) op2(c, O_MOVZBL, ea_at(a, 3), *d);
            else if (mem && k == 16) op2(c, O_MOVZWL, ea_at(a, 2), *d);
            else op4(c, O_EXTZV, vo_imm(k), vo_imm(32 - k), a, *d);
        } else if (left && k == 1 && !vo_steps(&a)) alu(c, O_ADD2, 'l', a, a, *d);
        else op3(c, O_ASHL, vo_imm(left ? k : -k), a, *d);
        return;
    }
    vop_t a, b;
    gen_two(c, n->lhs, n->rhs, NULL, &a, &b);
    if (left) {
        // 回数はバイトで読む
        b = as_low(c, b, 4, 1);
        rel(c, &a);
        rel(c, &b);
        want(c, d, 'l');
        op3(c, O_ASHL, b, a, *d);
        return;
    }
    if (!uns) {
        rel(c, &b);
        const vop_t t = treg(c, 'l');
        op2(c, ot(O_MNEG, 'l'), b, t);
        rel(c, &a);
        rel(c, &t);
        want(c, d, 'l');
        op3(c, O_ASHL, t, a, *d);
        return;
    }
    if (!bit_base(&a)) load(c, 'l', &a);
    const vop_t t = treg(c, 'l'); // 幅 = 32 - 回数
    op3(c, ot(O_SUB3, 'l'), b, vo_imm(32), t);
    rel(c, &a);
    rel(c, &b);
    rel(c, &t);
    want(c, d, 'l');
    op4(c, O_EXTZV, b, t, a, *d);
}
static void gen_and(vctx_t *c, const node_t *n, vop_t *d) {
    const node_t *l = n->lhs, *r = n->rhs;
    if (is_num(l)) { const node_t *t = l; l = r; r = t; }
    vop_t a = vo(VM_NONE, 0, 0, -1), b;
    if (is_num(r)) {
        const int32_t m = num_val(r);
        const int k = m == -1 ? 32 : vx_log2((int32_t)((uint32_t)m + 1u)); // 下から k ビットの並び
        if (m == 0xFF || m == 0xFFFF) {
            const int sz = m == 0xFF ? 1 : 2;
            const node_t *const w = low_of(l, sz);
            if (ty_int(w->ty) && isz(w->ty) >= sz) {
                const vop_t v = gen_low(c, w, sz);
                rel(c, &v);
                want(c, d, 'l');
                widen(c, szl(sz), true, 'l', v, *d);
                return;
            }
        }
        if (k > 0 && k < 32) {
            const node_t *w = low_of(l, 4);
            int p = 0;
            if (w->kind == ND_SHR && is_num(w->rhs) && num_val(w->rhs) > 0 && num_val(w->rhs) + k <= 32 && isz(w->ty) == 4) { p = num_val(w->rhs); w = w->lhs; }
            if (p || k > 6) {
                gen_conv(c, w, NULL, &a, 0);
                if (!bit_base(&a)) load(c, 'l', &a);
                rel(c, &a);
                want(c, d, 'l');
                op4(c, O_EXTZV, vo_imm(p), vo_imm(k), a, *d);
                return;
            }
        }
        gen_conv(c, l, NULL, &a, 0);
        rel(c, &a);
        want(c, d, 'l');
        alu(c, O_BIC2, 'l', a, vo_imm(~m), *d);
        return;
    }
    if (low_of(l, 4)->kind == ND_BITNOT && low_of(r, 4)->kind != ND_BITNOT) { const node_t *t = l; l = r; r = t; }
    const node_t *const inv = low_of(r, 4);
    if (inv->kind == ND_BITNOT) gen_two(c, l, inv->lhs, NULL, &a, &b);
    else {
        gen_two(c, l, r, NULL, &a, &b);
        rel(c, &b);
        const vop_t t = treg(c, 'l');
        op2(c, ot(O_MCOM, 'l'), b, t);
        b = t;
    }
    rel(c, &a);
    rel(c, &b);
    want(c, d, 'l');
    alu(c, O_BIC2, 'l', a, b, *d);
}
static void gen(vctx_t *c, const node_t *n, vop_t *d, int fl) {
    if (c->diag->has_error) { if (d->mode == VM_NONE) *d = vo_reg(0); return; }
    const char ty = tl(n->ty);
    if (d->mode != VM_NONE) fl |= G_ONCE;
    switch (n->kind) {
    case ND_NUM: deliver(c, ty, ty_fp(n->ty) ? vo_fp(n->fval) : vo_imm(num_val(n)), d); return;
    case ND_VAR: case ND_DEREF: case ND_MEMBER: case ND_CPART:
        if (ty_agg(n->ty)) { gen_ptr(c, addr_split(n, false), d); return; }
        if (!ty) { gen_void(c, n); return; }
        deliver(c, ty, gen_ea(c, n, isz(n->ty), fl), d);
        return;
    case ND_ADDR: gen_ptr(c, addr_split(n->lhs, false), d); return;
    case ND_CAST: gen_conv(c, n->lhs, n->ty, d, fl); return;
    case ND_COMMA: gen_void(c, n->lhs); gen(c, n->rhs, d, fl); return;
    case ND_STMT_EXPR: {
        const node_t *s = n->body;
        for (; s && s->next; s = s->next) gen_stmt(c, s);
        if (s && s->kind == ND_EXPR_STMT && ty) { gen_conv(c, s->lhs, ty_agg(n->ty) ? NULL : n->ty, d, fl); return; }
        if (s) gen_stmt(c, s);
        if (ty && d->mode == VM_NONE) *d = vo_imm(0);
        return;
    }
    case ND_COND: {
        const int l1 = vx_newlab(c), l2 = vx_newlab(c);
        if (!ty) { // 値なし
            gen_branch(c, n->cond, false, l1);
            gen_void(c, n->then_br);
            vx_br(c, O_BRB, l2);
            vx_label(c, l1);
            gen_void(c, n->else_br);
            vx_label(c, l2);
            return;
        }
        gen_branch(c, n->cond, false, l1);
        want_join(c, d, ty, n->then_br, n->else_br);
        const type_t *const t = ty_agg(n->ty) ? NULL : n->ty;
        gen_conv(c, n->then_br, t, d, 0);
        vx_br(c, O_BRB, l2);
        vx_label(c, l1);
        gen_conv(c, n->else_br, t, d, 0);
        vx_label(c, l2);
        return;
    }
    case ND_ASSIGN: gen_assign(c, n, d); return;
    case ND_CALL: gen_call(c, n, d); return;
    case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_LOGAND: case ND_LOGOR: case ND_LOGNOT:
        gen_truth(c, n, d, ty);
        return;
    default: break;
    }
    vop_t a = vo(VM_NONE, 0, 0, -1), b = a;
    if (ty_fp(n->ty)) {
        if (n->kind == ND_NEG) {
            gen(c, n->lhs, &a, G_ONCE);
            rel(c, &a);
            want(c, d, ty);
            op2(c, ot(O_MNEG, ty), a, *d);
            return;
        }
        const int op = n->kind == ND_ADD ? O_ADD2 : n->kind == ND_SUB ? O_SUB2 : n->kind == ND_MUL ? O_MUL2 : n->kind == ND_DIV ? O_DIV2 : 0;
        if (!op) { vx_err(c, n->line, "internal: bad floating-point node %d", (int)n->kind); return; }
        gen_two(c, n->lhs, n->rhs, n->ty, &a, &b);
        rel(c, &a);
        rel(c, &b);
        want(c, d, ty);
        alu(c, op, ty, a, b, *d);
        return;
    }
    switch (n->kind) {
    case ND_ADD: case ND_SUB: {
        const split_t s = addr_split(n, true);
        if (s.kind != 2) { gen_ptr(c, s, d); return; }
        const node_t *const e = low_of(s.e, 4);
        int32_t k;
        if (post_step(&s, &k) || var_reg(e) >= 0) {
            if (var_reg(e) >= 0) { // レジスタの変数 + 定数
                want(c, d, 'l');
                alu(c, O_ADD2, 'l', vo_reg(var_reg(e)), vo_imm(s.off), *d);
                return;
            }
            gen_ptr(c, s, d);
            return;
        }
        int z;
        if (n->kind == ND_ADD && e == low_of(n, 4) && isz(n->lhs->ty) == 4 && isz(n->rhs->ty) == 4 && (scaled(n->lhs, &z) || scaled(n->rhs, &z))) { gen_ptr(c, s, d); return; }
        if (s.off && e != n) { // 式 + 定数
            gen_conv(c, e, NULL, &a, 0);
            rel(c, &a);
            want(c, d, 'l');
            alu(c, O_ADD2, 'l', a, vo_imm(s.off), *d);
            return;
        }
        gen_two(c, n->lhs, n->rhs, NULL, &a, &b);
        rel(c, &a);
        rel(c, &b);
        want(c, d, 'l');
        alu(c, n->kind == ND_ADD ? O_ADD2 : O_SUB2, 'l', a, b, *d);
        return;
    }
    case ND_BITAND: gen_and(c, n, d); return;
    case ND_MUL: case ND_BITOR: case ND_BITXOR:
        gen_two(c, n->lhs, n->rhs, NULL, &a, &b);
        rel(c, &a);
        rel(c, &b);
        want(c, d, 'l');
        alu(c, n->kind == ND_MUL ? O_MUL2 : n->kind == ND_BITOR ? O_BIS2 : O_XOR2, 'l', a, b, *d);
        return;
    case ND_DIV: case ND_MOD: gen_div(c, n, d); return;
    case ND_SHL: case ND_SHR: gen_shift(c, n, d); return;
    case ND_NEG: case ND_BITNOT:
        a = gen_val(c, n->lhs);
        rel(c, &a);
        want(c, d, 'l');
        op2(c, ot(n->kind == ND_NEG ? O_MNEG : O_MCOM, 'l'), a, *d);
        return;
    default:
        vx_err(c, n->line, "internal: unsupported expression (kind %d)", (int)n->kind);
        if (d->mode == VM_NONE) *d = vo_reg(0);
        return;
    }
}

// ---- 代入 ----
// x = x op y の形で、2 オペランドの命令にできるか
static bool gen_update(vctx_t *c, const node_t *l, const node_t *rhs, vop_t *out) {
    const char ty = tl(l->ty);
    const int sz = isz(l->ty);
    if (is_bool(l->ty) || !sgcc_no_side(l)) return false;
    const bool fp = ty_fp(l->ty);
    const node_t *const r = fp ? rhs : low_of(rhs, sz);
    if (tl(rhs->ty) != ty && !(!fp && ty_int(rhs->ty) && isz(rhs->ty) > sz)) return false;
    if (fp ? tl(r->ty) != ty : !ty_int(r->ty)) return false;
    int op;
    switch (r->kind) {
    case ND_ADD: op = O_ADD2; break;
    case ND_SUB: op = O_SUB2; break;
    case ND_MUL: op = O_MUL2; break;
    case ND_DIV: op = O_DIV2; if (!fp && (sz != 4 || ty_uns(r->ty))) return false; break;
    case ND_BITOR: op = O_BIS2; break;
    case ND_BITXOR: op = O_XOR2; break;
    case ND_BITAND: op = O_BIC2; break;
    default: return false;
    }
    if (fp && op >= O_BIS2) return false;
    const node_t *x = fp ? r->lhs : low_of(r->lhs, sz), *y = r->rhs;
    const bool com = op != O_SUB2 && op != O_DIV2;
    if (!sgcc_same(x, l)) {
        if (!com || !sgcc_same(fp ? r->rhs : low_of(r->rhs, sz), l)) return false;
        y = r->lhs;
    }
    if (fp ? tl(y->ty) != ty : (!ty_int(y->ty) || isz(y->ty) < sz)) return false;
    vop_t b = vo(VM_NONE, 0, 0, -1);
    if (op == O_BIC2) {
        const node_t *const q = low_of(y, sz);
        if (is_num(q)) b = vo_imm(~num_val(q));
        else if (q->kind == ND_BITNOT) b = gen_low(c, q->lhs, sz);
        else {
            const vop_t t = gen_low(c, q, sz);
            rel(c, &t);
            b = treg(c, 'l');
            op2(c, ot(O_MCOM, ty), t, b);
        }
    } else if (fp) gen(c, y, &b, 0);
    else b = gen_low(c, y, sz);
    if (vo_steps(&b)) load(c, ty, &b);
    hold(c, &b, ty, l);
    const vop_t e = gen_ea(c, l, sz, 0);
    alu(c, op, ty, e, b, e);
    rel(c, &b);
    *out = e;
    return true;
}
static void gen_assign(vctx_t *c, const node_t *n, vop_t *d) { // d = NULL なら値は要らない
    const node_t *const l = n->lhs, *const r = n->rhs;
    const char ty = tl(l->ty);
    if (ty_agg(l->ty)) {
        const int sz = l->ty->size;
        const int w = (sz == 1 || sz == 2 || sz == 4 || sz == 8) ? sz : 1;
        vop_t s = gen_obj(c, r, w);
        hold_ea(c, &s, w, l);
        vop_t e = gen_obj(c, l, w);
        gen_copy(c, &e, &s, sz);
        rel(c, &s);
        rel(c, &e);
        if (d) gen_ptr(c, addr_split(l, false), d);
        return;
    }
    vop_t e;
    if (gen_update(c, l, r, &e)) {
        if (d) deliver(c, ty, e, d);
        else rel(c, &e);
        return;
    }
    const int once = d ? 0 : G_ONCE;
    if (!sgcc_no_side(r) || clobbers(r)) { // 右を先に
        vop_t v = vo(VM_NONE, 0, 0, -1);
        const int reg = var_reg(l);
        if (reg >= 0) { // 書く先がレジスタなら、じかに
            e = vo_reg(reg);
            gen_conv(c, r, l->ty, &e, G_ONCE);
        } else {
            gen_conv(c, r, l->ty, &v, 0);
            hold(c, &v, ty, l);
            e = gen_ea(c, l, isz(l->ty), once);
            mov(c, ty, v, e);
            rel(c, &v);
        }
    } else {
        e = gen_ea(c, l, isz(l->ty), once);
        if (e.own && n_free(c) < 4) hold_ea(c, &e, isz(l->ty), r);
        gen_conv(c, r, l->ty, &e, G_ONCE);
    }
    if (!d) { rel(c, &e); return; }
    if (is_num(r) && ty_int(l->ty)) { rel(c, &e); deliver(c, ty, vo_imm(fit(num_val(r), l->ty)), d); return; }
    deliver(c, ty, e, d);
}
static void gen_void(vctx_t *c, const node_t *n) { // 副作用だけ
    if (!n || c->diag->has_error) return;
    switch (n->kind) {
    case ND_NUM: case ND_STR: case ND_VAR: return;
    case ND_ASSIGN: gen_assign(c, n, NULL); return;
    case ND_COMMA: gen_void(c, n->lhs); gen_void(c, n->rhs); return;
    case ND_CAST: case ND_NEG: case ND_BITNOT: case ND_LOGNOT: case ND_ADDR: case ND_MEMBER: gen_void(c, n->lhs); return;
    case ND_ADD: case ND_SUB: case ND_MUL: case ND_BITAND: case ND_BITOR: case ND_BITXOR: case ND_SHL: case ND_SHR:
    case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_DIV: case ND_MOD:
        gen_void(c, n->lhs);
        gen_void(c, n->rhs);
        return;
    case ND_COND: {
        const int l1 = vx_newlab(c), l2 = vx_newlab(c);
        gen_branch(c, n->cond, false, l1);
        gen_void(c, n->then_br);
        vx_br(c, O_BRB, l2);
        vx_label(c, l1);
        gen_void(c, n->else_br);
        vx_label(c, l2);
        return;
    }
    case ND_LOGAND: case ND_LOGOR: {
        const int l1 = vx_newlab(c);
        gen_branch(c, n->lhs, n->kind == ND_LOGOR, l1);
        gen_void(c, n->rhs);
        vx_label(c, l1);
        return;
    }
    case ND_STMT_EXPR: for (const node_t *s = n->body; s; s = s->next) gen_stmt(c, s); return;
    case ND_CALL: gen_call(c, n, NULL); return;
    case ND_DEREF: if (sgcc_no_side(n->lhs)) return; break;
    default: break;
    }
    vop_t v = vo(VM_NONE, 0, 0, -1);
    gen(c, n, &v, 0);
    rel(c, &v);
}

// ---- 呼び出し ----
static const type_t *call_type(const node_t *n) {
    const type_t *t = NULL;
    if (n->func_name) { if (n->var) t = n->var->ty; }
    else if (n->lhs) t = n->lhs->ty;
    if (t && t->kind == TY_PTR) t = t->base;
    return (t && t->kind == TY_FUNC) ? t : NULL;
}
static bool is_alloca(const node_t *n) { return n->kind == ND_CALL && n->func_name && strcmp(n->func_name, "__sgcc_alloca") == 0; }
enum { VX_MAXARGS = 64 };
static void gen_call(vctx_t *c, const node_t *n, vop_t *d) { // d = NULL なら値は要らない
    const char *const fn = n->func_name;
    vop_t none = vo(VM_NONE, 0, 0, -1);
    if (fn && strcmp(fn, "__sgcc_va_start") == 0) {
        if (!d) return;
        want(c, d, 'l');
        mova(c, 1, vo_disp(R_AP, c->va_off), *d);
        return;
    }
    if (is_alloca(n) && n->args) {
        vop_t a = gen_val(c, n->args);
        rel(c, &a);
        const vop_t t = treg(c, 'l');
        alu(c, O_ADD2, 'l', a, vo_imm(3), t);
        op2(c, ot(O_BIC2, 'l'), vo_imm(3), t);
        op2(c, ot(O_SUB2, 'l'), t, vo_reg(R_SP));
        rel(c, &t);
        if (d) { want(c, d, 'l'); mov(c, 'l', vo_reg(R_SP), *d); }
        return;
    }
    const type_t *const ft = call_type(n);
    const node_t *arg[VX_MAXARGS];
    const type_t *ty[VX_MAXARGS];
    vop_t pre[VX_MAXARGS];
    int na = 0, words = 0;
    for (const node_t *a = n->args; a; a = a->next) {
        if (na >= VX_MAXARGS) { vx_err(c, n->line, "too many arguments"); return; }
        arg[na] = a;
        ty[na] = a->ty;
        if (ft && ft->has_proto && na < ft->n_params && ft->param_tys && ft->param_tys[na]) ty[na] = ft->param_tys[na];
        pre[na++] = none;
    }
    const bool agg = ty_agg(n->ty);
    if (agg && !n->ret_var) { vx_err(c, n->line, "missing return storage"); return; }
    vsave_t sv;
    save_live(c, 3u, &sv);
    const unsigned busy = c->busy;
    c->busy &= ~3u; // 控えたので、引数の計算に使ってよい
    const node_t *fp = fn ? NULL : n->lhs;
    if (fp && fp->kind == ND_DEREF && ty_agg(fp->ty) && fp->ty->kind == TY_FUNC) fp = fp->lhs;
    vop_t f = none;
    const bool early = fp && (!sgcc_no_side(fp) || clobbers(fp));
    if (early) { gen(c, fp, &f, 0); if (!is_const(&f)) { const vop_t s = vslot(c); mov(c, 'l', f, s); rel(c, &f); f = s; } }
    // sp を動かす引数（alloca）は、積みはじめる前に済ませる
    for (int i = na - 1; i >= 0; i--) {
        const node_t one = *arg[i];
        node_t probe = one;
        probe.next = NULL;
        if (!has_kind(&probe, is_alloca)) continue;
        const char k = tl(ty_agg(arg[i]->ty) ? NULL : ty[i]);
        pre[i] = vslot(c);
        if (k == 'b' || k == 'w') gen_conv(c, arg[i], NULL, &pre[i], 0);
        else gen_conv(c, arg[i], ty_agg(arg[i]->ty) ? NULL : ty[i], &pre[i], 0);
    }
    for (int i = na - 1; i >= 0; i--) {
        const type_t *const t = ty_agg(arg[i]->ty) ? NULL : ty[i];
        const char k = tl(t);
        vop_t p = vo_push();
        words += k == 'd' ? 2 : 1;
        if (pre[i].mode != VM_NONE) { mov(c, k == 'd' ? 'd' : 'l', pre[i], p); rel(c, &pre[i]); continue; }
        if (is_bool(t) && !is_bool(arg[i]->ty)) { gen_truth(c, arg[i], &p, 'l'); continue; }
        if (k == 'b' || k == 'w') { // 呼ばれた側は下だけを読む
            if (ty_fp(arg[i]->ty)) { vop_t v = none; gen_conv(c, arg[i], t, &v, 0); rel(c, &v); widen(c, k, ty_uns(t), 'l', v, p); continue; }
            const node_t *const w = low_of(arg[i], isz(t));
            if (isz(w->ty) == 4) gen(c, w, &p, 0);
            else gen_conv(c, w, NULL, &p, 0);
            continue;
        }
        gen_conv(c, arg[i], t, &p, 0);
    }
    if (agg) {
        mova(c, 1, var_ea(c, n->ret_var, 0), vo_push());
        words++;
    }
    vop_t to;
    if (fn) to = vo(VM_SYM, 0, 0, vx_sym(c, fn));
    else if (early) {
        to = f;
        if (f.mode == VM_IMM) to = vo(f.u.a.sym >= 0 ? VM_SYM : VM_ABS, 0, f.u.a.off, f.u.a.sym);
        else to.mode = VM_IND;
    } else to = ptr_ea(c, addr_split(fp, true), 1, NULL, 0);
    op2(c, O_CALLS, vo_imm(words), to);
    rel(c, &to);
    c->busy = busy;
    // 控えた r0・r1 は、値を受け取ってから戻す。busy はそのまま
    if (!d || agg || !tl(n->ty)) {
        restore_live(c, &sv);
        if (d && agg) { split_t s = {0, n->ret_var, NULL, 0}; gen_ptr(c, s, d); }
        return;
    }
    take_result(c, tl(n->ty), d, &sv);
}

// ---- 文 ----
static void loop_push(vctx_t *c, int brk, int cont, int line) {
    if (c->nloop >= 128) { vx_err(c, line, "loops are nested too deeply"); return; }
    c->loops[c->nloop].brk = brk;
    c->loops[c->nloop].cont = cont;
    c->nloop++;
}
static void loop_pop(vctx_t *c) { if (c->nloop) c->nloop--; }
static int sw_label(vctx_t *c, const node_t *n) {
    for (int i = c->nsw - 1; i >= 0; i--)
        if (c->sw[i].node == n) return c->sw[i].lab;
    VX_GROW(c->sw, c->nsw, c->cap_sw, 32);
    c->sw[c->nsw].node = n;
    c->sw[c->nsw].lab = vx_newlab(c);
    return c->sw[c->nsw++].lab;
}
typedef struct { int64_t v; int lab; } vcase_t;
static int case_cmp(const void *a, const void *b) {
    const int64_t x = ((const vcase_t *)a)->v, y = ((const vcase_t *)b)->v;
    return (x > y) - (x < y);
}
// 並べた case を二分して、詰まったところは CASE の表で飛ぶ
static void sw_tree(vctx_t *c, const vcase_t *cs, int n, vop_t x, bool uns, int def) {
    const int64_t span = cs[n - 1].v - cs[0].v + 1;
    if (c->opt > SGCC_O0 && n >= 4 && span <= (int64_t)n * 3 && span <= 4096) {
        const int tab = vx_newlab(c);
        op3(c, O_CASE + 0x40, x, vo_imm((int32_t)(uint32_t)cs[0].v), vo_imm((int32_t)span - 1));
        vx_label(c, tab);
        int k = 0;
        for (int64_t v = cs[0].v; v <= cs[n - 1].v; v++) {
            vins_t *const i = vx_add(c, O_CASEW);
            i->lab = cs[k].v == v ? cs[k++].lab : def;
            i->val = tab;
        }
        vx_br(c, O_BRB, def);
        return;
    }
    if (n <= 4) {
        for (int i = 0; i < n; i++) {
            const int32_t v = (int32_t)(uint32_t)cs[i].v;
            if (v == 0) op1(c, ot(O_TST, 'l'), x);
            else op2(c, ot(O_CMP, 'l'), x, vo_imm(v));
            vx_br(c, O_BEQL, cs[i].lab);
        }
        vx_br(c, O_BRB, def);
        return;
    }
    const int m = n / 2, hi = vx_newlab(c);
    op2(c, ot(O_CMP, 'l'), x, vo_imm((int32_t)(uint32_t)cs[m].v));
    vx_br(c, uns ? O_BGEQU : O_BGEQ, hi);
    sw_tree(c, cs, m, x, uns, def);
    vx_label(c, hi);
    sw_tree(c, cs + m, n - m, x, uns, def);
}
static void gen_switch(vctx_t *c, const node_t *n) {
    const int end = vx_newlab(c), sw0 = c->nsw;
    const int def = n->default_case ? sw_label(c, n->default_case) : end;
    int nc = 0;
    for (const node_t *k = n->case_next; k; k = k->case_next) { nc++; (void)sw_label(c, k); }
    if (nc == 0) { gen_void(c, n->cond); vx_br(c, O_BRB, def); }
    else {
        const bool uns = ty_uns(n->cond->ty) && isz(n->cond->ty) == 4;
        vcase_t *const cs = (vcase_t *)malloc((size_t)nc * sizeof *cs);
        int i = 0;
        for (const node_t *k = n->case_next; k; k = k->case_next, i++) {
            cs[i].v = uns ? (int64_t)(uint32_t)k->ival : (int64_t)(int32_t)(uint32_t)k->ival;
            cs[i].lab = sw_label(c, k);
        }
        qsort(cs, (size_t)nc, sizeof *cs, case_cmp);
        vop_t x = vo(VM_NONE, 0, 0, -1);
        gen_conv(c, n->cond, NULL, &x, 0);
        if (is_const(&x) || (nc > 1 && x.mode != VM_REG && !sgcc_no_side(n->cond))) load(c, 'l', &x);
        sw_tree(c, cs, nc, x, uns, def);
        rel(c, &x);
        free(cs);
    }
    loop_push(c, end, -1, n->line);
    gen_stmt(c, n->then_br);
    loop_pop(c);
    vx_label(c, end);
    c->nsw = sw0;
}
static void gen_loop(vctx_t *c, const node_t *cond, const node_t *body, const node_t *inc, bool test_first, int line) {
    const int top = vx_newlab(c), cont = vx_newlab(c), test = vx_newlab(c), end = vx_newlab(c);
    const bool always = !cond || (is_num(cond) && num_val(cond) != 0);
    if (test_first && !always) {
        if (c->opt == SGCC_O1) gen_branch(c, cond, false, end); // 最初の 1 回だけ先に調べ、あとは末尾で
        else vx_br(c, O_BRB, test);
    }
    vx_label(c, top);
    loop_push(c, end, cont, line);
    gen_stmt(c, body);
    loop_pop(c);
    vx_label(c, cont);
    if (inc) gen_void(c, inc);
    vx_label(c, test);
    if (always) vx_br(c, O_BRB, top);
    else gen_branch(c, cond, true, top);
    vx_label(c, end);
}
static void vx_asm_stmt(vctx_t *c, const char *text, int line) { // ラベルはその文の中だけのもの
    if (!text) return;
    vlbl_t *const lb = c->lbls;
    const int n = c->nlbl, cap = c->cap_lbl;
    c->lbls = NULL;
    c->nlbl = c->cap_lbl = 0;
    vx_assemble(c, text, line, false);
    vx_free_labels(c);
    free(c->lbls);
    c->lbls = lb;
    c->nlbl = n;
    c->cap_lbl = cap;
}
static void gen_stmt(vctx_t *c, const node_t *n) {
    if (!n || c->diag->has_error) return;
    switch (n->kind) {
    case ND_BLOCK: for (const node_t *s = n->body; s; s = s->next) gen_stmt(c, s); return;
    case ND_EXPR_STMT: gen_void(c, n->lhs); return;
    case ND_ASM: vx_asm_stmt(c, n->asm_text, n->line); return;
    case ND_IF: {
        const int l1 = vx_newlab(c);
        gen_branch(c, n->cond, false, l1);
        gen_stmt(c, n->then_br);
        if (n->else_br) {
            const int l2 = vx_newlab(c);
            vx_br(c, O_BRB, l2);
            vx_label(c, l1);
            gen_stmt(c, n->else_br);
            vx_label(c, l2);
        } else vx_label(c, l1);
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
        vx_label(c, sw_label(c, n));
        gen_stmt(c, n->lhs);
        return;
    case ND_LABEL:
        vx_label(c, as_label(c, n->label_name));
        gen_stmt(c, n->lhs);
        return;
    case ND_GOTO: vx_br(c, O_BRB, as_label(c, n->label_name)); return;
    case ND_BREAK:
        if (c->nloop == 0) { vx_err(c, n->line, "break outside a loop"); return; }
        vx_br(c, O_BRB, c->loops[c->nloop - 1].brk);
        return;
    case ND_CONTINUE: {
        int i = c->nloop - 1;
        while (i >= 0 && c->loops[i].cont < 0) i--;
        if (i < 0) { vx_err(c, n->line, "continue outside a loop"); return; }
        vx_br(c, O_BRB, c->loops[i].cont);
        return;
    }
    case ND_RETURN:
        if (n->lhs) {
            const char k = tl(c->ret_ty);
            if (!c->ret_ty || !k) gen_void(c, n->lhs);
            else {
                vop_t r = vo_reg(0);
                gen_conv(c, n->lhs, ty_agg(c->ret_ty) ? NULL : c->ret_ty, &r, 0);
            }
        }
        op0(c, O_RET);
        return;
    default: gen_void(c, n); return;
    }
}

// ---- 関数 ----
static int size_of(const type_t *t) {
    if (!t || t->kind == TY_FUNC) return 4;
    return t->size > 0 ? t->size : 4;
}
typedef struct { sgcc_obj_t *v; int w, size, at; } vslot_t; // at: もとの順（同点のときも、どの機械でも同じ並びにする）
static int slot_cmp(const void *a, const void *b) {
    const vslot_t *x = (const vslot_t *)a, *y = (const vslot_t *)b;
    const bool bx = x->size > 8, by = y->size > 8;
    if (bx != by) return bx ? 1 : -1;
    return x->w != y->w ? (x->w < y->w) - (x->w > y->w) : x->at - y->at;
}
static bool lives_clash(const sgcc_obj_t *a, const sgcc_obj_t *b) { return a->cg_lo <= b->cg_hi && b->cg_lo <= a->cg_hi; }
// よく使う変数を r6〜r11 に置く
static void pick_regs(vctx_t *c, vslot_t *sl, int n) {
    for (int i = 0; i < n; i++) {
        sgcc_obj_t *const v = sl[i].v;
        const char k = tl(v->ty);
        if (v->cg_taken || ty_agg(v->ty) || !k || sl[i].w < (v->cg_skip ? 4 : 3)) continue;
        const int w = k == 'd' ? 2 : 1;
        for (int r = 6; r + w <= 12 && !v->reg; r++) {
            bool clash = false;
            for (int j = 0; j < i && !clash; j++) {
                const sgcc_obj_t *const u = sl[j].v;
                const int uw = tl(u->ty) == 'd' ? 2 : 1;
                clash = u->reg && u->reg < r + w && r < u->reg + uw && lives_clash(u, v);
            }
            if (!clash) {
                v->reg = (uint8_t)r;
                c->used |= (w == 2 ? 3u : 1u) << r;
            }
        }
    }
}
static void vx_func(vctx_t *c, sgcc_obj_t *fn) {
    sgcc_scan_t sc;
    sgcc_scan_locals(fn, &sc);
    vx_free_labels(c);
    c->nins = c->nlab = c->nloop = c->nsw = c->nslot = c->frame = 0;
    c->busy = c->used = 0;
    c->ret_ty = fn->ty ? fn->ty->ret_ty : NULL;
    c->cur_sec = vx_section(c, (fn->section && *fn->section) ? fn->section : ".text", true, false);
    if (sc.has_asm) c->used = 0xFFCu;

    sgcc_obj_t *par[VX_MAXARGS];
    int np = 0, nv = 0;
    for (sgcc_obj_t *p = fn->params; p; p = p->next) {
        if (np >= VX_MAXARGS) { vx_err(c, 0, "'%s' has too many parameters", fn->name); return; }
        par[np++] = p;
    }
    int at = 4; // 引数は後ろから並んでいる
    for (int i = np - 1; i >= 0; i--) {
        par[i]->offset = at;
        par[i]->cg_skip = true; // ap から指す
        at += tl(par[i]->ty) == 'd' ? 8 : 4;
    }
    c->va_off = at;
    for (sgcc_obj_t *v = fn->locals; v; v = v->next) nv++;
    vslot_t *const sl = (vslot_t *)malloc((size_t)(nv + 1) * sizeof *sl);
    int ns = 0;
    for (sgcc_obj_t *v = fn->locals; v; v = v->next) {
        if (c->opt > SGCC_O0 && v->cg_uses == 0) continue;
        sl[ns].v = v;
        sl[ns].at = ns;
        sl[ns].w = v->cg_w;
        sl[ns++].size = size_of(v->ty);
    }
    const bool free_regs = c->opt > SGCC_O0 && !sc.has_asm && !sc.has_setjmp;
    if (c->opt > SGCC_O0) qsort(sl, (size_t)ns, sizeof *sl, slot_cmp);
    if (free_regs) pick_regs(c, sl, ns);
    int64_t frame = 0;
    for (int i = 0; i < ns; i++) {
        sgcc_obj_t *const v = sl[i].v;
        if (v->reg || v->cg_skip) { sl[i].size = 0; continue; }
        // 番地を取られていない小さな変数は、生きている間が重ならなければ同じ場所に置く
        bool placed = false;
        if (free_regs && !v->cg_taken && !ty_agg(v->ty)) {
            for (int j = 0; j < i && !placed; j++) {
                const sgcc_obj_t *const u = sl[j].v;
                if (!sl[j].size || u->cg_taken || ty_agg(u->ty) || sl[j].size != sl[i].size) continue;
                bool clash = false;
                for (int k = 0; k < i && !clash; k++)
                    clash = sl[k].size && sl[k].v->offset == u->offset && lives_clash(sl[k].v, v);
                if (!clash) { v->offset = u->offset; placed = true; }
            }
        }
        if (placed) continue;
        const int al = sl[i].size >= 4 ? 4 : sl[i].size == 3 ? 1 : sl[i].size;
        frame += sl[i].size;
        frame = (frame + al - 1) / al * al;
        if (frame > 0x10000000) { vx_err(c, 0, "frame of '%s' is too large", fn->name); free(sl); return; }
        v->offset = -(int)frame;
    }
    free(sl);
    c->frame = (int)((frame + 3) & ~(int64_t)3);

    if (c->list) fprintf(c->list, "\n");
    if (c->opt == SGCC_O1) vx_add(c, O_ALIGN)->val = 4;
    vins_t *g = vx_add(c, O_GLOB);
    g->o[0] = vo(VM_SYM, 0, 0, vx_sym(c, fn->name));
    g->val = !fn->is_static;
    const int i_mask = c->nins, i_sub = c->nins + 1;
    vx_add(c, O_MASK);
    vx_add(c, O_DEL); // フレームを取る命令（大きさはあとで決まる）
    for (int i = 0; i < np; i++)
        if (par[i]->reg) mov(c, tl(par[i]->ty), vo_disp(R_AP, par[i]->offset), vo_reg(par[i]->reg));
    gen_stmt(c, fn->body);
    if (c->diag->has_error) return;
    for (int i = 0; i < c->nslot; i++) if (c->slot_used[i]) c->busy |= 0x100u;
    if (c->busy) { vx_err(c, 0, "internal: temporary registers are still in use in '%s' (0x%x)", fn->name, c->busy); return; }
    op0(c, O_RET);
    c->ins[i_mask].val = (int32_t)(c->used & 0xFFCu);
    if (c->frame) {
        vins_t *const s = &c->ins[i_sub];
        const int n = c->nins;
        if (c->frame <= 63) op2(c, ot(O_SUB2, 'l'), vo_imm(c->frame), vo_reg(R_SP));
        else op2(c, O_MOVAB, vo_disp(R_SP, -c->frame), vo_reg(R_SP));
        c->ins[i_sub] = c->ins[n];
        (void)s;
        c->nins = n;
    }
    if (c->opt > SGCC_O0 && !sc.has_asm) vx_peephole(c);
    vx_flush(c);
    const int s = vx_find(c, fn->name);
    if (s >= 0 && c->syms[s].sec >= 0) c->syms[s].size = c->secs[c->cur_sec].b.len - c->syms[s].off;
}

// ---- データ ----
static void vx_globals(vctx_t *c, const sgcc_unit_t *u) {
    for (const sgcc_obj_t *g = u->globals; g && !c->diag->has_error; g = g->next) {
        if (g->is_func || g->is_extern) continue;
        const int tsz = (g->ty && g->ty->size > 0) ? g->ty->size : 0;
        int sz = g->init_len > tsz ? g->init_len : tsz;
        if (sz <= 0) sz = 1;
        const bool str = strncmp(g->name, ".Lstr", 5) == 0;
        const bool user = g->section && *g->section;
        const bool init = g->has_init || g->init_data || g->init_relocs;
        const int s = user ? vx_section(c, g->section, false, strncmp(g->section, ".bss", 4) == 0)
                    : str && !g->init_relocs ? vx_section(c, ".rodata", false, false)
                    : init ? vx_section(c, ".data", false, false) : vx_section(c, ".bss", false, true);
        vsec_t *const sec = &c->secs[s];
        const uint32_t al = (g->ty && g->ty->align >= 4) ? 4u : (g->ty && g->ty->align == 2) ? 2u : 1u;
        uint32_t off = sec->is_bss ? sec->bss : sec->b.len;
        const uint32_t pad = (0u - off) & (al - 1u);
        if (sec->is_bss) sec->bss += pad;
        else vx_bytes(&sec->b, NULL, pad);
        off += pad;
        vx_def(c, vx_sym(c, g->name), s, off, (uint32_t)sz, !str && !g->is_static, false);
        if (c->list) {
            fprintf(c->list, "\t%s\n", sec->is_bss ? "# .bss" : str ? "# .rodata" : ".data");
            if (!str && !g->is_static) fprintf(c->list, "\t.globl\t%s\n", g->name);
            fprintf(c->list, "%s:", g->name);
            const sgcc_greloc_t *r = g->init_relocs;
            for (int i = 0; i < sz && !sec->is_bss && (g->init_data || r);) {
                while (r && r->offset < i) r = r->next;
                if (r && r->offset == i) { fprintf(c->list, "\t.long\t%s%+d\n", r->sym_name, (int)r->addend); i += 4; continue; }
                fprintf(c->list, "\t.byte\t%d\n", (g->init_data && i < g->init_len) ? g->init_data[i] : 0);
                i++;
            }
            if (sec->is_bss || !(g->init_data || g->init_relocs)) fprintf(c->list, "\t.space\t%d\n", sz);
        }
        if (sec->is_bss) { sec->bss += (uint32_t)sz; continue; }
        const int n = g->init_data ? g->init_len : 0;
        if (n > 0) vx_bytes(&sec->b, g->init_data, (uint32_t)n);
        if (sz > n) vx_bytes(&sec->b, NULL, (uint32_t)(sz - n));
        for (const sgcc_greloc_t *r = g->init_relocs; r; r = r->next) {
            if (r->offset < 0 || r->offset + 4 > sz) { vx_err(c, 0, "bad relocation in '%s'", g->name); return; }
            memset(c->secs[s].b.data + off + (uint32_t)r->offset, 0, 4);
            vx_reloc(c, s, off + (uint32_t)r->offset, SGCC_ELF_R_VAX_32, vx_sym(c, r->sym_name), (int32_t)r->addend);
        }
    }
}
static void vx_unit(vctx_t *c, const sgcc_unit_t *u) {
    vx_globals(c, u);
    if (c->list) fprintf(c->list, "\t.text\n");
    for (sgcc_obj_t *g = u->globals; g && !c->diag->has_error; g = g->next) {
        if (!g->is_func || !g->is_defined) continue;
        vx_func(c, g);
        if (!c->near_pc) sgcc_fn_emitted(u, g); // near_pc のときは作り直すことがあるので、式を残す
    }
}
