// target_vax_asm.inc — VAX の命令の符号化・表示・アセンブラ・のぞき穴 (MIT License)

static const char *const k_vx_reg[16] = {"r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r11", "ap", "fp", "sp", "pc"};
static uint64_t vx_fp64(double d);
static uint32_t vx_fp32(double d);

static const vx_op_t *vx_info(const vctx_t *c, int op) {
    if (op >= 0xFE00) return NULL;
    const int k = c->opmap[(op & 0xFF) | (op > 0xFF ? 256 : 0)];
    return (k && op < O_LABEL) || (k && op >= 0xFD00) ? &k_vx_ops[k - 1] : NULL;
}
static bool vx_is_insn(int op) { return op < 0x100 || (op >= 0xFD00 && op <= 0xFDFF); }
static unsigned vx_tsize(char t) { return t == 'b' ? 1u : t == 'w' ? 2u : (t == 'l' || t == 'f') ? 4u : 8u; }
static vop_t vo_fp(double d) {
    vop_t o = vo(VM_FIMM, 0, 0, 0);
    memcpy(&o.u.fv, &d, 8);
    return o;
}
static uint64_t vx_g64(double d) { // G_floating: 指数の下駄が 2 大きいだけで、並びは D と同じく 16 ビットの組が逆順
    uint64_t b;
    memcpy(&b, &d, 8);
    const unsigned e = (unsigned)(b >> 52) & 0x7FFu;
    if (e == 0) return 0;
    b = e >= 0x7FEu ? (b & 0x8000000000000000ull) | 0x7FFFFFFFFFFFFFFFull : b + (2ull << 52);
    return (b << 48) | ((b & 0xFFFF0000u) << 16) | ((b >> 16) & 0xFFFF0000u) | (b >> 48);
}
static uint64_t vx_fbits(double d, char ty) { return ty == 'f' ? vx_fp32(d) : ty == 'g' ? vx_g64(d) : vx_fp64(d); }

// ---- 番地の形を並びにする ----
typedef struct { uint8_t b[12]; unsigned n; int rtype; int32_t rsym, radd; unsigned roff; } vspec_t;
static void sp_le(vspec_t *s, uint64_t v, unsigned n) { for (unsigned i = 0; i < n; i++) s->b[s->n++] = (uint8_t)(v >> (8u * i)); }
static void sp_rel(vspec_t *s, int type, int32_t sym, int32_t add) {
    s->rtype = type;
    s->rsym = sym;
    s->radd = add;
    s->roff = s->n;
}
static bool vx_spec(vctx_t *c, const vop_t *o, char acc, char ty, vspec_t *s) {
    memset(s, 0, sizeof *s);
    if (o->idx) s->b[s->n++] = (uint8_t)(0x40 | (o->idx - 1));
    const int32_t off = o->u.a.off, sym = o->u.a.sym;
    const uint8_t r = o->reg & 15u;
    switch (o->mode) {
    case VM_REG:
        if (o->idx || acc == 'a') return false;
        s->b[s->n++] = (uint8_t)(0x50 | r);
        return true;
    case VM_IMM:
        if (o->idx || acc != 'r' || ty == 'f' || ty == 'd' || ty == 'g') return false;
        if (sym < 0 && off >= 0 && off < 64) { s->b[s->n++] = (uint8_t)off; return true; }
        s->b[s->n++] = 0x8F;
        if (sym >= 0) {
            if (ty != 'l') return false;
            sp_rel(s, SGCC_ELF_R_VAX_32, sym, off);
            sp_le(s, 0, 4);
        } else sp_le(s, (uint64_t)(int64_t)off, vx_tsize(ty));
        return true;
    case VM_FIMM: {
        if (o->idx || acc != 'r' || (ty != 'f' && ty != 'd' && ty != 'g')) return false;
        double d;
        memcpy(&d, &o->u.fv, 8);
        for (unsigned k = 0; k < 64; k++) // 0.5〜120 の短い形
            if (d == (double)(8u + (k & 7u)) * (double)(1u << (k >> 3)) / 16.0) { s->b[s->n++] = (uint8_t)k; return true; }
        s->b[s->n++] = 0x8F;
        sp_le(s, vx_fbits(d, ty), vx_tsize(ty));
        return true;
    }
    case VM_DISP: case VM_IND: {
        const unsigned i = o->mode == VM_IND ? 0x10u : 0u;
        if (r == R_PC) return false;
        if (sym >= 0) {
            s->b[s->n++] = (uint8_t)(0xE0u | i | r);
            sp_rel(s, SGCC_ELF_R_VAX_32, sym, off);
            sp_le(s, 0, 4);
        } else if (off == 0 && !i) s->b[s->n++] = (uint8_t)(0x60 | r);
        else if (off >= -128 && off <= 127) { s->b[s->n++] = (uint8_t)(0xA0u | i | r); sp_le(s, (uint32_t)off, 1); }
        else if (off >= -32768 && off <= 32767) { s->b[s->n++] = (uint8_t)(0xC0u | i | r); sp_le(s, (uint32_t)off, 2); }
        else { s->b[s->n++] = (uint8_t)(0xE0u | i | r); sp_le(s, (uint32_t)off, 4); }
        return true;
    }
    case VM_INC: case VM_DEC: case VM_INCI:
        if (r == R_PC) return false;
        s->b[s->n++] = (uint8_t)((o->mode == VM_INC ? 0x80 : o->mode == VM_DEC ? 0x70 : 0x90) | r);
        return true;
    case VM_SYM: case VM_SYMI: {
        const unsigned i = o->mode == VM_SYMI ? 0x10u : 0u, w = c->near_pc ? 2u : 4u;
        s->b[s->n++] = (uint8_t)((w == 2u ? 0xCFu : 0xEFu) | i);
        sp_rel(s, w == 2u ? SGCC_ELF_R_VAX_PC16 : SGCC_ELF_R_VAX_PC32, sym, off - (int32_t)w);
        sp_le(s, 0, w);
        return true;
    }
    case VM_ABS:
        s->b[s->n++] = 0x9F;
        if (sym >= 0) sp_rel(s, SGCC_ELF_R_VAX_32, sym, off);
        sp_le(s, sym >= 0 ? 0u : (uint32_t)off, 4);
        return true;
    case VM_LAB: // 分岐以外で使うラベルの番地。距離はあとで入れる
        s->b[s->n++] = 0xEF;
        sp_le(s, 0, 4);
        return true;
    default: return false;
    }
}

// ---- 表示（-S）----
static void vx_show_op(const vctx_t *c, const vop_t *o, char ty, bool addr, char *t, size_t cap) {
    char v[160], ix[8] = "";
    const int32_t off = o->u.a.off, sym = o->u.a.sym;
    if (o->idx) snprintf(ix, sizeof ix, "[%s]", k_vx_reg[(o->idx - 1) & 15]);
    if (o->mode == VM_FIMM) {
        double d;
        memcpy(&d, &o->u.fv, 8);
        snprintf(t, cap, "$0%c%.17g", ty == 'f' ? 'f' : ty == 'g' ? 'g' : 'd', d);
        return;
    }
    if (sym >= 0 && o->mode != VM_LAB && o->mode != VM_REG) {
        if (off) snprintf(v, sizeof v, "%.140s%+d", c->syms[sym].name, (int)off);
        else snprintf(v, sizeof v, "%.150s", c->syms[sym].name);
    } else snprintf(v, sizeof v, "%d", (int)off);
    const char *const r = k_vx_reg[o->reg & 15];
    switch (o->mode) {
    case VM_REG: snprintf(t, cap, "%s", r); return;
    case VM_IMM: snprintf(t, cap, "$%s", v); return;
    case VM_DISP: snprintf(t, cap, "%s(%s)%s", (off || sym >= 0) ? v : "", r, ix); return;
    case VM_IND: snprintf(t, cap, "*%s(%s)%s", v, r, ix); return;
    case VM_INC: snprintf(t, cap, "(%s)+%s", r, ix); return;
    case VM_DEC: snprintf(t, cap, "-(%s)%s", r, ix); return;
    case VM_INCI: snprintf(t, cap, "*(%s)+%s", r, ix); return;
    case VM_SYM: snprintf(t, cap, "%s%s", v, ix); return;
    case VM_SYMI: snprintf(t, cap, "*%s%s", v, ix); return;
    case VM_ABS: snprintf(t, cap, "*$%s%s", v, ix); return;
    case VM_LAB: snprintf(t, cap, "L%d%s", (int)off, addr ? ix : ""); return;
    default: snprintf(t, cap, "?"); return;
    }
}
static void vx_show(vctx_t *c, const vins_t *i) {
    FILE *const f = c->list;
    char t[200];
    if (!f) return;
    switch (i->op) {
    case O_DEL: return;
    case O_LABEL: fprintf(f, "L%d:\n", (int)i->lab); return;
    case O_GLOB:
        if (i->val) fprintf(f, "\t.globl\t%s\n", c->syms[i->o[0].u.a.sym].name);
        fprintf(f, "%s:\n", c->syms[i->o[0].u.a.sym].name);
        return;
    case O_MASK: fprintf(f, "\t.word\t0x%x\n", (unsigned)i->val); return;
    case O_BYTE: case O_WORD: case O_LONG:
        vx_show_op(c, &i->o[0], 'l', false, t, sizeof t);
        fprintf(f, "\t%s\t%s\n", i->op == O_BYTE ? ".byte" : i->op == O_WORD ? ".word" : ".long", t + (t[0] == '$'));
        return;
    case O_CASEW: fprintf(f, "\t.word\tL%d-L%d\n", (int)i->lab, (int)i->val); return;
    case O_ALIGN: fprintf(f, "\t.align\t%d\n", i->val == 2 ? 1 : 2); return;
    case O_SPACE: fprintf(f, "\t.space\t%d\n", (int)i->val); return;
    default: break;
    }
    const vx_op_t *const e = vx_info(c, i->op);
    if (!e) return;
    // 距離の決まっていない分岐は、as が長さを選ぶ j〜 の形で書く
    const bool br = i->op >= O_BNEQ && i->op <= O_BLSSU && i->op != O_JSB && i->op != O_JMP;
    const bool jb = (i->op >= 0xE0 && i->op <= 0xE5) || i->op == O_BLBS || i->op == O_BLBC;
    if (i->op == O_BRB) fprintf(f, "\tjbr");
    else if (i->op == O_BSBB) fprintf(f, "\tjsb");
    else if (br || jb) fprintf(f, "\tj%s", e->nm + 1);
    else fprintf(f, "\t%s", e->nm);
    for (int k = 0; k < i->n; k++) {
        vx_show_op(c, &i->o[k], e->opr[2 * k + 1], true, t, sizeof t);
        fprintf(f, "%s%s", k ? "," : "\t", t);
    }
    fprintf(f, "\n");
}

// ---- 分岐の長さを決めて、セクションへ出す ----
static bool br_cond(int op) { return op >= O_BNEQ && op <= O_BLSSU && op != O_JSB && op != O_JMP; }
static bool br_plain(int op) { return op == O_BRB || op == O_BSBB; }
static bool br_invertible(int op) { return br_cond(op) || (op >= 0xE0 && op <= 0xE5) || op == O_BLBS || op == O_BLBC; }
static bool br_byte(const vctx_t *c, const vins_t *i) { // 最後のオペランドが 1 バイトの距離
    const vx_op_t *const e = vx_is_insn(i->op) ? vx_info(c, i->op) : NULL;
    const size_t n = e ? strlen(e->opr) : 0;
    return n >= 2 && e->opr[n - 2] == 'b' && e->opr[n - 1] == 'b';
}
static unsigned vx_len(vctx_t *c, const vins_t *i, uint32_t at) {
    switch (i->op) {
    case O_DEL: case O_LABEL: case O_GLOB: return 0;
    case O_MASK: case O_WORD: case O_CASEW: return 2;
    case O_BYTE: return 1;
    case O_LONG: return 4;
    case O_ALIGN: return (unsigned)(-(int32_t)at) & (unsigned)(i->val - 1);
    case O_SPACE: return (unsigned)i->val;
    default: break;
    }
    const vx_op_t *const e = vx_info(c, i->op);
    if (!e) return 0;
    unsigned n = i->op > 0xFF ? 2u : 1u;
    for (int k = 0; k < i->n; k++) {
        const char acc = e->opr[2 * k], ty = e->opr[2 * k + 1];
        if (acc == 'b') { n += ty == 'b' ? 1u : 2u; continue; }
        vspec_t s;
        if (!vx_spec(c, &i->o[k], acc, ty, &s)) { vx_err(c, i->val, "bad operand %d for %s", k + 1, e->nm); return n; }
        n += s.n;
    }
    if (i->wide) {
        const unsigned j = i->wide == 1 ? 3u : 6u; // brw / jmp
        n = br_plain(i->op) ? j : n + j + (br_invertible(i->op) ? 0u : 2u);
    }
    return n;
}
static void vx_flush(vctx_t *c) {
    vsec_t *const sec = &c->secs[c->cur_sec];
    const uint32_t base = sec->b.len;
    int32_t *const lpos = (int32_t *)malloc((size_t)(c->nlab + 1) * sizeof *lpos);
    for (int i = 0; i < c->nlab; i++) lpos[i] = -1;
    for (int i = 0; i < c->nins; i++) c->ins[i].wide = 0;
    for (bool again = true; again && !c->diag->has_error;) { // 広げるだけなので必ず止まる
        again = false;
        uint32_t at = base;
        for (int i = 0; i < c->nins; i++) {
            c->ins[i].pos = (int32_t)at;
            if (c->ins[i].op == O_LABEL) lpos[c->ins[i].lab] = (int32_t)at;
            at += vx_len(c, &c->ins[i], at);
        }
        for (int i = 0; i < c->nins; i++) {
            vins_t *const p = &c->ins[i];
            if (p->lab < 0 || p->wide == 2 || !br_byte(c, p)) continue;
            if (lpos[p->lab] < 0) { vx_err(c, p->val, "undefined label"); break; }
            const int32_t d = lpos[p->lab] - (p->pos + (int32_t)vx_len(c, p, 0));
            if (p->wide == 0 ? (d < -128 || d > 127) : (d < -32768 || d > 32767)) { p->wide++; again = true; }
        }
    }
    for (int i = 0; i < c->nins && !c->diag->has_error; i++) {
        vins_t *const p = &c->ins[i];
        vbuf_t *const b = &sec->b;
        vx_show(c, p);
        switch (p->op) {
        case O_DEL: case O_LABEL: continue;
        case O_GLOB: // 入口マスクが続くなら関数（jsb で呼ぶ補助ルーチンは違う）
            vx_def(c, p->o[0].u.a.sym, c->cur_sec, b->len, 0, p->val != 0, i + 1 < c->nins && (c->ins[i + 1].op == O_MASK || c->ins[i + 1].op == O_WORD));
            continue;
        case O_MASK: vx_le(b, (uint32_t)p->val, 2); continue;
        case O_BYTE: case O_WORD: case O_LONG: {
            const unsigned w = p->op == O_BYTE ? 1u : p->op == O_WORD ? 2u : 4u;
            if (p->o[0].u.a.sym >= 0) {
                if (w != 4u) { vx_err(c, p->val, "a symbol needs .long"); continue; }
                vx_reloc(c, c->cur_sec, b->len, SGCC_ELF_R_VAX_32, p->o[0].u.a.sym, p->o[0].u.a.off);
                vx_le(b, 0, 4);
            } else vx_le(b, (uint32_t)p->o[0].u.a.off, w);
            continue;
        }
        case O_CASEW: {
            const int32_t d = lpos[p->lab] - lpos[p->val];
            if (d < -32768 || d > 32767) vx_err(c, 0, "a switch statement is too large");
            vx_le(b, (uint32_t)d, 2);
            continue;
        }
        case O_ALIGN: vx_bytes(b, NULL, vx_len(c, p, b->len)); continue;
        case O_SPACE: vx_bytes(b, NULL, (uint32_t)p->val); continue;
        default: break;
        }
        const vx_op_t *const e = vx_info(c, p->op);
        const uint32_t end = b->len + vx_len(c, p, 0);
        int op = p->op;
        if (br_plain(op) && p->wide) {
            if (p->wide == 1) { vx_le(b, op == O_BRB ? O_BRW : O_BSBW, 1); vx_le(b, (uint32_t)(lpos[p->lab] - (int32_t)end), 2); }
            else { vx_le(b, op == O_BRB ? O_JMP : O_JSB, 1); vx_le(b, 0xEF, 1); vx_le(b, (uint32_t)(lpos[p->lab] - (int32_t)end), 4); }
            continue;
        }
        const bool inv = p->wide && br_invertible(op);
        if (inv) op ^= 1; // 逆の条件で、すぐあとの長い分岐を飛び越す
        if (op > 0xFF) vx_le(b, 0xFD, 1);
        vx_le(b, (uint32_t)op & 0xFFu, 1);
        for (int k = 0; k < p->n; k++) {
            const char acc = e->opr[2 * k], ty = e->opr[2 * k + 1];
            if (acc == 'b') {
                const unsigned w = ty == 'b' ? 1u : 2u;
                const int32_t d = p->wide ? (inv ? (p->wide == 1 ? 3 : 6) : 2) : lpos[p->o[k].u.a.off] - (int32_t)(b->len + w);
                if (w == 2u && (d < -32768 || d > 32767)) vx_err(c, p->val, "branch out of range");
                vx_le(b, (uint32_t)d, w);
                continue;
            }
            vspec_t s;
            (void)vx_spec(c, &p->o[k], acc, ty, &s);
            if (s.rtype) vx_reloc(c, c->cur_sec, b->len + s.roff, s.rtype, s.rsym, s.radd);
            if (p->o[k].mode == VM_LAB) {
                const int32_t lab = p->o[k].u.a.off;
                if (lpos[lab] < 0) { vx_err(c, p->val, "undefined label"); break; }
                const uint32_t d = (uint32_t)lpos[lab] - (b->len + s.n);
                for (unsigned z = 0; z < 4u; z++) s.b[s.n - 4u + z] = (uint8_t)(d >> (8u * z));
            }
            vx_bytes(b, s.b, s.n);
        }
        if (p->wide) {
            if (!inv) { vx_le(b, O_BRB, 1); vx_le(b, p->wide == 1 ? 3u : 6u, 1); }
            if (p->wide == 1) { vx_le(b, O_BRW, 1); vx_le(b, (uint32_t)(lpos[p->lab] - (int32_t)end), 2); }
            else { vx_le(b, O_JMP, 1); vx_le(b, 0xEF, 1); vx_le(b, (uint32_t)(lpos[p->lab] - (int32_t)end), 4); }
        }
    }
    free(lpos);
    c->nins = 0;
    c->nlab = 0;
}

// ---- アセンブラ（インラインの asm と実行時のソース）----
typedef struct { vctx_t *c; const char *p; int line; bool defs; int num[10]; } vasm_t;
static void as_ws(vasm_t *a) { while (*a->p == ' ' || *a->p == '\t' || *a->p == '\r') a->p++; }
static bool as_eat(vasm_t *a, char ch) {
    as_ws(a);
    if (*a->p != ch) return false;
    a->p++;
    return true;
}
static bool as_idch(char ch) { return isalnum((unsigned char)ch) || ch == '_' || ch == '.' || ch == '$'; }
static size_t as_word(vasm_t *a, char *t, size_t cap) { // 名前を 1 つ
    as_ws(a);
    size_t n = 0;
    while (as_idch(a->p[n])) n++;
    if (n >= cap) { vx_err(a->c, a->line, "name too long in asm"); n = 0; }
    memcpy(t, a->p, n);
    t[n] = '\0';
    a->p += n;
    return n;
}
static int as_label(vctx_t *c, const char *name) { // その場限りのラベル
    for (int i = 0; i < c->nlbl; i++)
        if (strcmp(c->lbls[i].name, name) == 0) return c->lbls[i].lab;
    VX_GROW(c->lbls, c->nlbl, c->cap_lbl, 32);
    c->lbls[c->nlbl].name = vx_dup(name, strlen(name));
    c->lbls[c->nlbl].lab = vx_newlab(c);
    return c->lbls[c->nlbl++].lab;
}
static bool as_is_local(const char *s) { return s[0] == '.' || (s[0] == 'L' && isdigit((unsigned char)s[1])); }
static bool as_ci(const char *a, const char *b) {
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != *b) return false;
    return *a == *b;
}
static int as_reg(const char *t) {
    for (int i = 0; i < 16; i++) if (as_ci(t, k_vx_reg[i])) return i;
    return as_ci(t, "r12") ? R_AP : as_ci(t, "r13") ? R_FP : as_ci(t, "r14") ? R_SP : as_ci(t, "r15") ? R_PC : -1;
}
// 数・文字・名前の足し引き。名前は 1 つまで。レジスタの名前なら *reg に返す
static bool as_expr(vasm_t *a, int32_t *off, int32_t *sym, int *lab, int *reg) {
    *off = 0;
    *sym = *lab = -1;
    if (reg) *reg = -1;
    bool any = false;
    for (;;) {
        as_ws(a);
        bool neg = false, sign = false;
        while (*a->p == '+' || *a->p == '-') {
            if (*a->p == '-' && a->p[1] == '(') break; // -(rn)
            neg ^= *a->p == '-';
            sign = true;
            a->p++;
            as_ws(a);
        }
        if (any && !sign) return true;
        if (isdigit((unsigned char)*a->p)) {
            char *e = NULL;
            const unsigned long v = strtoul(a->p, &e, 0);
            if (e == a->p + 1 && (*e == 'f' || *e == 'b') && !as_idch(e[1]) && !neg) { // 1f / 1b
                char t[24];
                const int d = a->p[0] - '0';
                snprintf(t, sizeof t, "%d@%d", d, a->num[d] + (*e == 'f' ? 1 : 0));
                a->p = e + 1;
                *lab = as_label(a->c, t);
            } else {
                a->p = e;
                *off = (int32_t)((uint32_t)*off + (neg ? 0u - (uint32_t)v : (uint32_t)v));
            }
        } else if (*a->p == '\'' && a->p[1]) {
            int v = (unsigned char)a->p[1];
            a->p += 2;
            if (v == '\\' && *a->p) { v = *a->p == 'n' ? 10 : *a->p == 't' ? 9 : *a->p == 'r' ? 13 : *a->p == '0' ? 0 : (unsigned char)*a->p; a->p++; }
            if (*a->p == '\'') a->p++;
            *off += neg ? -v : v;
        } else if (as_idch(*a->p) && *a->p != '$') {
            char t[128];
            if (as_word(a, t, sizeof t) == 0) return false;
            const int r = reg ? as_reg(t) : -1;
            if (r >= 0 && !any) { *reg = r; return true; }
            if (neg || *sym >= 0 || *lab >= 0) { vx_err(a->c, a->line, "bad expression in asm"); return false; }
            if (as_is_local(t)) *lab = as_label(a->c, t);
            else *sym = vx_sym(a->c, t);
        } else return any && !sign;
        any = true;
    }
}
static bool as_operand(vasm_t *a, vop_t *o) {
    as_ws(a);
    int32_t off, sym;
    int lab, reg;
    if (*a->p == '$') {
        a->p++;
        const char f = (char)tolower((unsigned char)a->p[0] == '0' ? a->p[1] : ' ');
        const bool pre = f == 'f' || f == 'd' || f == 'g';
        const char *q = a->p + (pre ? 2 : 0);
        char *e = NULL;
        const double d = (pre || (strncmp(a->p, "0x", 2) != 0 && strncmp(a->p, "0X", 2) != 0)) ? strtod(q, &e) : 0.0;
        bool fl = pre && e != q;
        for (const char *z = q; !pre && e && z < e; z++) if (*z == '.' || *z == 'e' || *z == 'E') fl = true;
        if (fl) { *o = vo_fp(d); a->p = e; return true; }
        if (!as_expr(a, &off, &sym, &lab, NULL) || lab >= 0) return false;
        *o = vo(VM_IMM, 0, off, sym);
        return true;
    }
    const bool ind = as_eat(a, '*');
    as_ws(a);
    if (ind && *a->p == '$') {
        a->p++;
        if (!as_expr(a, &off, &sym, &lab, NULL) || lab >= 0) return false;
        *o = vo(VM_ABS, 0, off, sym);
    } else {
        bool dec = false, have = false;
        off = 0;
        sym = lab = reg = -1;
        if (*a->p == '-' && a->p[1] == '(') { dec = true; a->p++; }
        else if (*a->p != '(') {
            if (!as_expr(a, &off, &sym, &lab, &reg)) return false;
            have = true;
        }
        if (reg >= 0) {
            if (ind) return false;
            *o = vo_reg(reg);
            return true;
        }
        if (as_eat(a, '(')) {
            char t[8];
            if (as_word(a, t, sizeof t) == 0 || (reg = as_reg(t)) < 0 || !as_eat(a, ')') || lab >= 0) return false;
            if (!have && !dec && *a->p == '+') { a->p++; *o = vo(ind ? VM_INCI : VM_INC, reg, 0, -1); }
            else if (dec) { if (ind) return false; *o = vo(VM_DEC, reg, 0, -1); }
            else *o = vo(ind ? VM_IND : VM_DISP, reg, off, sym);
        } else if (lab >= 0) {
            if (ind || off) return false;
            *o = vo_lab(lab);
        } else if (sym >= 0) *o = vo(ind ? VM_SYMI : VM_SYM, 0, off, sym);
        else { if (ind) return false; *o = vo(VM_ABS, 0, off, -1); } // ただの数は絶対番地
    }
    if (as_eat(a, '[')) {
        char t[8];
        const int r = as_word(a, t, sizeof t) ? as_reg(t) : -1;
        if (r < 0 || r == R_PC || !as_eat(a, ']')) return false;
        o->idx = (uint8_t)(r + 1);
    }
    return true;
}
static void as_string(vasm_t *a, bool zero) {
    if (!as_eat(a, '"')) { vx_err(a->c, a->line, "a string is expected in asm"); return; }
    while (*a->p && *a->p != '"') {
        int v = (unsigned char)*a->p++;
        if (v == '\\' && *a->p) { const char e = *a->p++; v = e == 'n' ? 10 : e == 't' ? 9 : e == 'r' ? 13 : e == '0' ? 0 : (unsigned char)e; }
        op1(a->c, O_BYTE, vo_imm(v));
    }
    if (*a->p == '"') a->p++;
    if (zero) op1(a->c, O_BYTE, vo_imm(0));
}
static void as_directive(vasm_t *a, const char *t) {
    vctx_t *const c = a->c;
    int32_t off, sym;
    int lab;
    if (as_ci(t, ".text") || as_ci(t, ".globl") || as_ci(t, ".global")) {
        while (*a->p && *a->p != '\n' && *a->p != ';') a->p++;
        return;
    }
    if (as_ci(t, ".ascii") || as_ci(t, ".asciz")) { as_string(a, as_ci(t, ".asciz")); return; }
    const int op = as_ci(t, ".byte") ? O_BYTE : as_ci(t, ".word") ? O_WORD : (as_ci(t, ".long") || as_ci(t, ".int")) ? O_LONG
                   : as_ci(t, ".space") ? O_SPACE : as_ci(t, ".align") ? O_ALIGN : 0;
    if (!op) { vx_err(c, a->line, "unknown directive '%s'", t); return; }
    do {
        if (!as_expr(a, &off, &sym, &lab, NULL) || lab >= 0) { vx_err(c, a->line, "bad value for %s", t); return; }
        if (op == O_SPACE || op == O_ALIGN) { // .align は 2 のべき（as と同じ）
            if (sym >= 0 || off < 0 || (op == O_ALIGN && off > 2)) { vx_err(c, a->line, "bad value for %s", t); return; }
            vx_add(c, op)->val = op == O_ALIGN ? 1 << off : off;
            return;
        }
        op1(c, op, vo(VM_IMM, 0, off, sym));
    } while (as_eat(a, ','));
}
// defs = true なら、行頭の名前を記号として定義する（実行時のソース）。そうでなければその場限りのラベル
static void vx_assemble(vctx_t *c, const char *text, int line, bool defs) {
    vasm_t a;
    memset(&a, 0, sizeof a);
    a.c = c;
    a.p = text;
    a.line = line;
    while (*a.p && !c->diag->has_error) {
        as_ws(&a);
        if (*a.p == '\n') { a.p++; if (line) a.line++; continue; }
        if (*a.p == ';') { a.p++; continue; }
        if (*a.p == '#') { while (*a.p && *a.p != '\n') a.p++; continue; }
        char t[128];
        if (as_word(&a, t, sizeof t) == 0) { vx_err(c, a.line, "bad character '%c' in asm", *a.p); return; }
        if (*a.p == ':') {
            a.p++;
            if (isdigit((unsigned char)t[0]) && !t[1]) {
                char u[24];
                const int d = t[0] - '0';
                snprintf(u, sizeof u, "%d@%d", d, ++a.num[d]);
                vx_label(c, as_label(c, u));
            } else if (!defs || as_is_local(t)) vx_label(c, as_label(c, t));
            else {
                vins_t *const g = vx_add(c, O_GLOB);
                g->o[0] = vo(VM_SYM, 0, 0, vx_sym(c, t));
                g->val = 1;
            }
            continue;
        }
        if (t[0] == '.') { as_directive(&a, t); continue; }
        const vx_op_t *e = NULL;
        static const char *const k_alias[][2] = {{"cs", "lssu"}, {"cc", "gequ"}, {"nequ", "neq"}, {"eqlu", "eql"}};
        for (size_t i = 0; i < sizeof k_alias / sizeof k_alias[0]; i++) // 分岐の別名
            if ((tolower((unsigned char)t[0]) == 'b' || tolower((unsigned char)t[0]) == 'j') && as_ci(t + 1, k_alias[i][0])) strcpy(t + 1, k_alias[i][1]);
        for (int i = 0; i < VX_NOPS && !e; i++) if (as_ci(t, k_vx_ops[i].nm)) e = &k_vx_ops[i];
        if (!e && (t[0] == 'j' || t[0] == 'J')) { // jbr・jeql など: 長さは自動
            if (as_ci(t, "jbr")) e = vx_info(c, O_BRB);
            else {
                char u[16];
                snprintf(u, sizeof u, "b%.14s", t + 1);
                for (int i = 0; i < VX_NOPS && !e; i++) if (as_ci(u, k_vx_ops[i].nm)) e = &k_vx_ops[i];
            }
        }
        if (!e) { vx_err(c, a.line, "unknown instruction '%s'", t); return; }
        int op = e->op;
        if (op == O_BRW) op = O_BRB;
        if (op == O_BSBW) op = O_BSBB;
        const int want = (int)strlen(e->opr) / 2;
        vop_t o[6];
        int n = 0;
        for (; n < want; n++) {
            if ((n && !as_eat(&a, ',')) || !as_operand(&a, &o[n])) { vx_err(c, a.line, "bad operand %d for %s", n + 1, e->nm); return; }
        }
        as_ws(&a);
        if (*a.p && *a.p != '\n' && *a.p != ';' && *a.p != '#') { vx_err(c, a.line, "too many operands for %s", e->nm); return; }
        // 関数への分岐（記号）は長い形にする
        if ((op == O_BRB || op == O_BSBB) && o[0].mode == VM_SYM) op = op == O_BRB ? O_JMP : O_JSB;
        vins_t *const i = vx_add(c, op);
        i->n = (uint8_t)n;
        i->val = a.line;
        memcpy(i->o, o, (size_t)n * sizeof o[0]);
        for (int k = 0; k < n; k++) {
            if (e->opr[2 * k] != 'b' || op == O_JMP || op == O_JSB) continue;
            if (o[k].mode != VM_LAB) { vx_err(c, a.line, "%s needs a label", e->nm); return; }
            i->lab = o[k].u.a.off;
        }
    }
}

// ---- のぞき穴 ----
static bool vo_same(const vop_t *a, const vop_t *b) {
    if (a->mode != b->mode || a->reg != b->reg || a->idx != b->idx) return false;
    return a->mode == VM_FIMM ? a->u.fv == b->u.fv : a->u.a.off == b->u.a.off && a->u.a.sym == b->u.a.sym;
}
static bool vo_steps(const vop_t *a) { return a->mode == VM_INC || a->mode == VM_DEC || a->mode == VM_INCI; }
static int next_ins(const vctx_t *c, int i) { // 次の、消していないもの
    for (i++; i < c->nins && c->ins[i].op == O_DEL; i++) {}
    return i;
}
static bool ends_flow(int op) { return op == O_RET || op == O_RSB || op == O_BRB || op == O_JMP; }
// 結果に合わせて N と Z を立てる命令（書く先が最後のオペランド）。その大きさを返す
static char sets_nz(const vctx_t *c, const vins_t *i) {
    if (!vx_is_insn(i->op) || i->n == 0) return 0;
    const int op = i->op;
    const vx_op_t *const e = vx_info(c, op);
    const char acc = e->opr[2 * (i->n - 1)], ty = e->opr[2 * (i->n - 1) + 1];
    if (acc != 'w' && acc != 'm') return 0;
    if (op == O_EMUL || op == O_EDIV || op == O_MOVC3 || op == O_MOVC5 || op == 0x0A || op == O_INSV || op == 0xDC ||
        (op >= 0xEA && op <= 0xEB) || op == 0x0F || (op >= 0x5C && op <= 0x5F) || op == 0xDB) return 0;
    return ty;
}
static void vx_peephole(vctx_t *c) {
    int *const lref = (int *)malloc((size_t)(c->nlab + 1) * sizeof *lref);
    int *const lat = (int *)malloc((size_t)(c->nlab + 1) * sizeof *lat);
    for (bool again = true; again;) {
        again = false;
        for (int i = 0; i < c->nlab; i++) { lref[i] = 0; lat[i] = -1; }
        for (int i = 0; i < c->nins; i++) {
            const vins_t *const p = &c->ins[i];
            if (p->op == O_LABEL) lat[p->lab] = i;
            else if (p->op == O_CASEW) { lref[p->lab]++; lref[p->val]++; }
            else if (vx_is_insn(p->op))
                for (int k = 0; k < p->n; k++) if (p->o[k].mode == VM_LAB) lref[p->o[k].u.a.off]++;
        }
        for (int i = 0; i < c->nins; i++) {
            vins_t *const p = &c->ins[i];
            if (p->op == O_DEL) continue;
            int j = next_ins(c, i);
            vins_t *const q = j < c->nins ? &c->ins[j] : NULL;
            if (p->op == O_LABEL) {
                if (lref[p->lab] == 0) { p->op = O_DEL; again = true; }
                continue;
            }
            if (!vx_is_insn(p->op)) continue;
            // 届かない命令
            if (ends_flow(p->op) && q && vx_is_insn(q->op)) { q->op = O_DEL; again = true; i--; continue; }
            if (br_byte(c, p) && p->lab >= 0 && lat[p->lab] >= 0) {
                // 飛び先がすぐ次
                int t = j;
                while (t < c->nins && c->ins[t].op == O_LABEL && c->ins[t].lab != p->lab) t = next_ins(c, t);
                if ((br_cond(p->op) || p->op == O_BRB) && t < c->nins && c->ins[t].op == O_LABEL) { p->op = O_DEL; again = true; continue; }
                // 飛び先が無条件の分岐か RET
                t = lat[p->lab];
                while (t < c->nins && (c->ins[t].op == O_LABEL || c->ins[t].op == O_DEL)) t++;
                if (t < c->nins && c->ins[t].op == O_BRB && c->ins[t].lab != p->lab && t != i && p->op != O_BSBB) {
                    p->lab = c->ins[t].lab;
                    p->o[p->n - 1].u.a.off = p->lab;
                    again = true;
                    continue;
                }
                if (p->op == O_BRB && t < c->nins && c->ins[t].op == O_RET) { p->op = O_RET; p->n = 0; p->lab = -1; again = true; continue; }
                // 条件 L1; brb L2; L1: -> 逆の条件 L2
                if (br_invertible(p->op) && q && q->op == O_BRB) {
                    t = next_ins(c, j);
                    while (t < c->nins && c->ins[t].op == O_LABEL && c->ins[t].lab != p->lab) t = next_ins(c, t);
                    if (t < c->nins && c->ins[t].op == O_LABEL) {
                        p->op ^= 1;
                        p->lab = q->lab;
                        p->o[p->n - 1] = q->o[0];
                        q->op = O_DEL;
                        again = true;
                        continue;
                    }
                }
            }
            if (!q || !vx_is_insn(q->op)) continue;
            const char ty = sets_nz(c, p);
            vop_t *const d = p->n ? &p->o[p->n - 1] : NULL;
            // 直前の結果を 0 と比べる命令は要らない。符号なしの大小（C を見る）のときは残す
            const int z = next_ins(c, j);
            const bool nz_only = z < c->nins && br_cond(c->ins[z].op) && !(c->ins[z].op >= O_BGTRU && c->ins[z].op <= O_BLSSU);
            const char tt = q->op == O_TST ? 'b' : q->op == O_TST + 0x20 ? 'w' : q->op == O_TST + 0x40 ? 'l' : q->op == 0x53 ? 'f' : q->op == 0x73 ? 'd' : 0;
            if (ty && tt == ty && nz_only && vo_same(d, &q->o[0]) && !vo_steps(d)) { q->op = O_DEL; again = true; continue; }
            // 数えてから比べて飛ぶ: incl x; cmpl x,lim; blss L -> aoblss lim,x,L
            if (p->op == O_INC + 0x40 && q->op == O_CMP + 0x40 && vo_same(&p->o[0], &q->o[0]) && !vo_steps(d) && z < c->nins &&
                (c->ins[z].op == O_BLSS || c->ins[z].op == O_BLEQ) && !vo_same(&q->o[0], &q->o[1]) && !vo_steps(&q->o[1])) {
                vins_t *const b = &c->ins[z];
                const int lab = b->lab;
                p->op = b->op == O_BLSS ? O_AOBLSS : O_AOBLEQ;
                p->o[1] = p->o[0];
                p->o[0] = q->o[1];
                p->o[2] = vo_lab(lab);
                p->n = 3;
                p->lab = lab;
                q->op = b->op = O_DEL;
                again = true;
                continue;
            }
            if (p->op == O_DEC + 0x40 && (q->op == O_BGTR || q->op == O_BGEQ) && !vo_steps(d)) {
                p->op = q->op == O_BGTR ? O_SOBGTR : O_SOBGEQ;
                p->o[1] = vo_lab(q->lab);
                p->n = 2;
                p->lab = q->lab;
                q->op = O_DEL;
                again = true;
                continue;
            }
        }
    }
    free(lref);
    free(lat);
}
