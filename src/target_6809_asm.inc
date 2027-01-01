// target_6809_asm.inc — 6809 の命令の並びの整理・符号化・一覧と、テキストのアセンブラ (MIT License)

static bool op_is_br(int op) { return op >= O_BRA && op <= O_BSR; }
static bool op_is_cond(int op) { return op > O_BRN && op < O_BSR; }
static int br_not(int op) { return ((op - O_BRA) ^ 1) + O_BRA; }

// ---- 読むもの・書くもの ----
static unsigned ea_rd(const m09_ctx_t *c, const m09_ea_t *e) {
    static const uint16_t r[4] = {RX, RY, RU, RS};
    unsigned m = 0;
    switch (e->mode) {
    case EM_IX:
        m = r[e->reg];
        if (e->acc == AC_A) m |= RA;
        else if (e->acc == AC_B) m |= RB;
        else if (e->acc == AC_D) m |= RD;
        break;
    case EM_FRM: m = c->ufp ? RU : RS; break;
    case EM_SYM: m = c->os9 ? RY : 0u; break;
    case EM_DIR: m = RDP; break;
    default: break;
    }
    return m;
}
static unsigned psh_regs(int mask) {
    unsigned m = 0;
    if (mask & PM_CC) m |= RF;
    if (mask & PM_A) m |= RA;
    if (mask & PM_B) m |= RB;
    if (mask & PM_DP) m |= RDP;
    if (mask & PM_X) m |= RX;
    if (mask & PM_Y) m |= RY;
    if (mask & PM_U) m |= RU;
    return m;
}
static unsigned tfr_reg(int r) {
    switch (r) {
    case T_D: return RD; case T_X: return RX; case T_Y: return RY; case T_U: return RU; case T_S: return RS;
    case T_A: return RA; case T_B: return RB; case T_CC: return RF; case T_DP: return RDP;
    default: return 0;
    }
}
#define M09_ALL 0xFFFFu
static void ins_rw(const m09_ctx_t *c, const m09_ins_t *i, unsigned *rd, unsigned *wr) {
    static const uint16_t xr[4] = {RX, RY, RU, RS};
    *rd = *wr = 0;
    if (i->op < M09_NOPS) {
        const m09_op_t *o = &k_m09_ops[i->op];
        *rd = o->rd | ea_rd(c, &i->ea);
        *wr = o->wr;
        if (i->ea.mode != EM_NONE && i->ea.mode != EM_IMM && (i->op < O_LEAX || i->op > O_LEAU) &&
            !(o->wr & RMEM)) *rd |= RMEM;
        if (i->ea.ind) *rd |= RMEM;
        if (i->ea.mode == EM_IX && i->ea.inc) *wr |= xr[i->ea.reg];
        switch (i->op) {
        case O_JMP: case O_JSR: case O_RTS: case O_RTI: case O_SWI: case O_SWI2: case O_SWI3: case O_CWAI: case O_SYNC:
            *rd = *wr = M09_ALL;
            break;
        default: break;
        }
        return;
    }
    switch (i->op) {
    case O_PSHS: *rd = psh_regs(i->ea.off) | RS; *wr = RS | RMEM; break;
    case O_PULS: *rd = RS | RMEM; *wr = psh_regs(i->ea.off) | RS; break;
    case O_TFR: *rd = tfr_reg(i->ea.off >> 4); *wr = tfr_reg(i->ea.off & 15); break;
    case O_EXG: *rd = *wr = tfr_reg(i->ea.off >> 4) | tfr_reg(i->ea.off & 15); break;
    case O_ADJ: *rd = RS; *wr = RS; break;
    case O_LABEL: case O_DEL: case O_GLOB: break;
    default: *rd = *wr = M09_ALL; break;
    }
}

// ---- のぞき穴 ----
typedef struct { m09_ctx_t *c; int *at; } m09_po_t; // at: ラベル → 命令の位置

// i の次から見て、regs がもう読まれないか。ret は関数の戻り値に使うレジスタ
static bool m09_dead(const m09_po_t *p, int i, unsigned regs, int fuel) {
    const m09_ctx_t *c = p->c;
    for (i++; i < c->nins; i++) {
        const m09_ins_t *x = &c->ins[i];
        if (x->op == O_LABEL || x->op == O_DEL) continue;
        if (--fuel < 0) return false;
        if (op_is_br(x->op)) {
            if (x->op == O_BSR) { // 呼ぶ先は D・X・CC を読まない。補助（__m09_*）には D・X で渡す
                const bool help = x->lab >= 0 || strncmp(c->syms[x->ea.sym].name, "__m09_", 6) == 0;
                return !(regs & ~(unsigned)(help ? RF : (RD | RX | RF)));
            }
            if (x->lab < 0) return false;
            if (op_is_cond(x->op)) {
                if (regs & RF) return false;
                if (!m09_dead(p, p->at[x->lab], regs, fuel / 2)) return false;
                continue;
            }
            if (x->op == O_BRN) continue;
            i = p->at[x->lab];
            continue;
        }
        if (x->op == O_RTS || (x->op == O_PULS && (x->ea.off & PM_PC))) {
            if (x->op == O_PULS) regs &= ~psh_regs(x->ea.off);
            unsigned live = RY | RU | RS | RDP;
            const int n = c->ret_ty ? (c->ret_ty->kind == TY_VOID ? 0 : c->ret_ty->size == 1 ? 1 : c->ret_ty->size == 4 && c->ret_ty->kind != TY_FLOAT ? 4 : 2) : 4;
            if (n >= 1) live |= RB;
            if (n >= 2) live |= RA;
            if (n == 4) live |= RX;
            return !(regs & live);
        }
        unsigned r, w;
        ins_rw(c, x, &r, &w);
        if (r & regs) return false;
        regs &= ~w;
        if (!regs) return true;
    }
    return false;
}
static bool ea_same(const m09_ea_t *a, const m09_ea_t *b) {
    return a->mode == b->mode && a->reg == b->reg && a->acc == b->acc && a->inc == b->inc && a->ind == b->ind &&
           a->off == b->off && a->sym == b->sym;
}
static void m09_kill(m09_ins_t *i) { i->op = O_DEL; }
static int m09_next(const m09_ctx_t *c, int i) {
    for (i++; i < c->nins && c->ins[i].op == O_DEL; i++) {}
    return i;
}
static bool m09_index_labels(m09_po_t *p, int *uses) {
    m09_ctx_t *c = p->c;
    for (int i = 0; i < c->nlab; i++) { p->at[i] = c->nins; uses[i] = 0; }
    for (int i = 0; i < c->nins; i++) {
        const m09_ins_t *x = &c->ins[i];
        if (x->op == O_LABEL) p->at[x->lab] = i;
        else if (x->lab >= 0 && x->op != O_DEL) uses[x->lab]++;
    }
    for (int i = 0; i < c->nins; i++) // 表の基準も使っている
        if (c->ins[i].op == O_FDB && c->ins[i].lab >= 0) uses[c->ins[i].val]++;
    return true;
}

static bool m09_peep_flow(m09_po_t *p, int *uses) {
    m09_ctx_t *c = p->c;
    bool ch = false;
    (void)m09_index_labels(p, uses);
    for (int i = 0; i < c->nins; i++) {
        m09_ins_t *x = &c->ins[i];
        if (x->op == O_LABEL) {
            if (uses[x->lab] == 0) { m09_kill(x); ch = true; }
            continue;
        }
        const bool stop = x->op == O_BRA || x->op == O_RTS || (x->op == O_PULS && (x->ea.off & PM_PC)) ||
                          (x->op == O_JMP && x->lab < 0);
        if (op_is_br(x->op) && x->op != O_BSR && x->lab >= 0) {
            // 飛び先が別の BRA なら、その先へ直に
            for (int k = 0; k < 8; k++) {
                int t = p->at[x->lab];
                while (t < c->nins && (c->ins[t].op == O_LABEL || c->ins[t].op == O_DEL)) t++;
                if (t >= c->nins || c->ins[t].op != O_BRA || c->ins[t].lab < 0 || c->ins[t].lab == x->lab || t == i) break;
                uses[x->lab]--;
                x->lab = c->ins[t].lab;
                uses[x->lab]++;
                ch = true;
            }
            // すぐ次へ飛ぶ
            int t = i + 1;
            while (t < c->nins && (c->ins[t].op == O_DEL || (c->ins[t].op == O_LABEL && c->ins[t].lab != x->lab))) t++;
            if (t < c->nins && c->ins[t].op == O_LABEL) {
                uses[x->lab]--;
                m09_kill(x);
                ch = true;
                continue;
            }
            // Bcc L1; BRA L2; L1: → B!cc L2; L1:
            if (op_is_cond(x->op)) {
                const int b = m09_next(c, i);
                if (b < c->nins && c->ins[b].op == O_BRA && c->ins[b].lab >= 0) {
                    int l = b + 1;
                    while (l < c->nins && (c->ins[l].op == O_DEL || (c->ins[l].op == O_LABEL && c->ins[l].lab != x->lab))) l++;
                    if (l < c->nins && c->ins[l].op == O_LABEL) {
                        uses[x->lab]--;
                        x->op = (uint16_t)br_not(x->op);
                        x->lab = c->ins[b].lab;
                        m09_kill(&c->ins[b]);
                        ch = true;
                    }
                }
            }
        }
        if (stop) {
            for (int k = i + 1; k < c->nins && c->ins[k].op != O_LABEL && c->ins[k].op != O_GLOB; k++) {
                if (c->ins[k].op == O_DEL) continue;
                if (c->ins[k].op == O_FDB || c->ins[k].op == O_FCB) break;
                if (c->ins[k].lab >= 0) uses[c->ins[k].lab]--;
                m09_kill(&c->ins[k]);
                ch = true;
            }
        }
    }
    return ch;
}

// 中身のわかっているもの: レジスタ r には場所 e の値がある
enum { V_NONE = 0, V_MEM, V_IMM };
typedef struct { int k; m09_ea_t e; } m09_val_t;
static bool ea_trackable(const m09_ea_t *e) {
    return !e->inc && !e->acc && !e->ind && (e->mode == EM_FRM || e->mode == EM_SYM || (e->mode == EM_IX && e->reg != XR_S));
}
static int ld_size(int op) {
    switch (op) {
    case O_LDA: case O_LDB: case O_STA: case O_STB: return 1;
    default: return 2;
    }
}
static bool m09_peep_vals(m09_po_t *p) {
    m09_ctx_t *c = p->c;
    bool ch = false;
    m09_val_t v[5]; // D X U B A
    enum { VD, VX, VU, VB, VA };
    static const unsigned vr[5] = {RD, RX, RU, RB, RA};
    memset(v, 0, sizeof v);
    for (int i = 0; i < c->nins; i++) {
        m09_ins_t *x = &c->ins[i];
        if (x->op == O_DEL) continue;
        if (x->op == O_LABEL || x->op == O_GLOB) { memset(v, 0, sizeof v); continue; }
        int vi = -1;
        bool st = false;
        switch (x->op) {
        case O_LDD: vi = VD; break;
        case O_LDX: vi = VX; break;
        case O_LDU: vi = VU; break;
        case O_LDB: vi = VB; break;
        case O_LDA: vi = VA; break;
        case O_STD: vi = VD; st = true; break;
        case O_STX: vi = VX; st = true; break;
        case O_STU: vi = VU; st = true; break;
        case O_STB: vi = VB; st = true; break;
        case O_STA: vi = VA; st = true; break;
        default: break;
        }
        const bool track = vi >= 0 && ea_trackable(&x->ea);
        const bool imm = vi >= 0 && !st && x->ea.mode == EM_IMM;
        if (vi >= 0 && !st && (track || imm)) {
            const int kind = imm ? V_IMM : V_MEM;
            bool have = v[vi].k == kind && ea_same(&v[vi].e, &x->ea);
            if (!have && vi == VB && v[VD].k == kind) { // D の下位バイト
                m09_ea_t t = v[VD].e;
                if (kind == V_MEM) { t.off++; have = ea_same(&t, &x->ea); }
                else have = t.sym < 0 && x->ea.sym < 0 && ((t.off ^ x->ea.off) & 0xFF) == 0;
            }
            if (have && m09_dead(p, i, RF, 12)) { m09_kill(x); ch = true; continue; }
            // ほかのレジスタにあるなら移す（LDX m のあとの LDD m など）
            if (!have && vi == VD && v[VX].k == kind && !imm && ea_same(&v[VX].e, &x->ea) && x->ea.mode == EM_SYM &&
                m09_dead(p, i, RF, 12)) {
                x->op = O_TFR; x->ea = ea_new(EM_NONE, 0, (T_X << 4) | T_D, -1);
                v[VD] = v[VX]; v[VB].k = V_NONE; v[VA].k = V_NONE;
                ch = true;
                continue;
            }
        }
        unsigned r, w;
        ins_rw(c, x, &r, &w);
        if (x->op == O_BSR) { // 呼び出し。U（と番地を取られていない局所変数）は残る
            v[VD].k = v[VB].k = v[VA].k = v[VX].k = V_NONE;
            if (v[VU].k == V_MEM && !v[VU].e.priv) v[VU].k = V_NONE;
            continue;
        }
        if (op_is_br(x->op)) continue;
        if (w == M09_ALL) { memset(v, 0, sizeof v); continue; }
        static const uint16_t xr[4] = {RX, RY, RU, RS};
        for (int k = 0; k < 5; k++) {
            if (v[k].k == V_NONE) continue;
            if (w & vr[k]) { v[k].k = V_NONE; continue; }
            if (v[k].k != V_MEM) continue;
            if (v[k].e.mode == EM_IX && (w & xr[v[k].e.reg])) { v[k].k = V_NONE; continue; }
            if ((w & RMEM) && x->op != O_PSHS && x->op < M09_NOPS) { // 書き込みで変わるかもしれない
                const m09_ea_t *a = &v[k].e, *b = &x->ea;
                const int as = (k == VB || k == VA) ? 1 : 2, bs = (st ? ld_size(x->op) : 1);
                bool clash = true;
                if (a->mode == EM_FRM && b->mode == EM_FRM && !b->ind) clash = a->off < b->off + bs && b->off < a->off + as;
                else if (a->mode == EM_FRM && a->priv) clash = false;
                else if (b->mode == EM_FRM && b->priv && !b->ind) clash = false;
                else if (a->mode == EM_SYM && b->mode == EM_SYM && !b->ind) clash = a->sym != b->sym || (a->off < b->off + bs && b->off < a->off + as);
                else if (b->mode == EM_IX && b->reg == XR_S && a->mode == EM_SYM) clash = false;
                if (a->mode == EM_SYM && b->mode == EM_SYM && !b->ind && a->sym != b->sym) clash = false;
                if (clash) v[k].k = V_NONE;
            }
        }
        if (vi >= 0) {
            if (track || imm) {
                const bool self = x->ea.mode == EM_IX && !st && (vr[vi] & xr[x->ea.reg]); // LDX n,X
                v[vi].k = self ? V_NONE : (imm ? V_IMM : V_MEM);
                v[vi].e = x->ea;
                if (!st) {
                    if (vi == VD) { v[VB].k = V_NONE; v[VA].k = V_NONE; }
                    if (vi == VB || vi == VA) v[VD].k = V_NONE;
                }
            }
        } else if (x->op == O_TFR && x->ea.off == ((T_D << 4) | T_X)) v[VX] = v[VD];
        else if (x->op == O_TFR && x->ea.off == ((T_X << 4) | T_D)) v[VD] = v[VX];
        else if (x->op == O_TFR && x->ea.off == ((T_D << 4) | T_U)) v[VU] = v[VD];
        else if (x->op == O_TFR && x->ea.off == ((T_U << 4) | T_D)) v[VD] = v[VU];
    }
    return ch;
}

static bool m09_peep_local(m09_po_t *p) {
    m09_ctx_t *c = p->c;
    bool ch = false;
    for (int i = 0; i < c->nins; i++) {
        m09_ins_t *x = &c->ins[i];
        if (x->op >= O_LABEL || op_is_br(x->op)) continue;
        // 結果を使わない計算・読み出し（ポインタ越しの読み出しは volatile かもしれないので残す）
        unsigned r, w;
        ins_rw(c, x, &r, &w);
        const bool quiet = (x->ea.mode == EM_NONE || x->ea.mode == EM_IMM || (x->ea.mode == EM_FRM && !x->ea.ind) ||
                            (x->op >= O_LEAX && x->op <= O_LEAU)) && x->ea.inc == 0;
        if (!(w & (RMEM | RS)) && w != M09_ALL && w != 0 && quiet && m09_dead(p, i, w, 24)) {
            m09_kill(x);
            ch = true;
            continue;
        }
        const int j = m09_next(c, i);
        if (j >= c->nins) break;
        m09_ins_t *y = &c->ins[j];
        // LDD m; TFR D,X → LDX m / LDD m; TFR D,U → LDU m
        if (x->op == O_LDD && y->op == O_TFR && (y->ea.off == ((T_D << 4) | T_X) || y->ea.off == ((T_D << 4) | T_U)) &&
            m09_dead(p, j, RD, 24)) {
            x->op = (y->ea.off & 15) == T_X ? O_LDX : O_LDU;
            m09_kill(y);
            ch = true;
            continue;
        }
        if (x->op == O_PSHS && y->op == O_PULS && !(y->ea.off & PM_PC)) {
            const int a = x->ea.off, b = y->ea.off;
            int t = -1;
            if (a == b) t = -2;
            else if (a == PM_D && b == PM_X) t = (T_D << 4) | T_X;
            else if (a == PM_X && b == PM_D) t = (T_X << 4) | T_D;
            else if (a == PM_U && b == PM_D) t = (T_U << 4) | T_D;
            else if (a == PM_U && b == PM_X) t = (T_U << 4) | T_X;
            if (t != -1) {
                if (t == -2) m09_kill(x);
                else { x->op = O_TFR; x->ea.off = t; }
                m09_kill(y);
                ch = true;
                continue;
            }
        }
        // LEAS の併合と、片づけてすぐ積むものの置き換え（LEAS 2,S; LDD m; PSHS D → LDD m; STD ,S）
        if (x->op == O_LEAS && x->ea.mode == EM_IX && x->ea.reg == XR_S && !x->ea.acc && !x->ea.ind && x->ea.off > 0) {
            int k = j;
            bool ok = true;
            for (int n = 0; ok && n < 6 && k < c->nins; n++, k = m09_next(c, k)) {
                const m09_ins_t *z = &c->ins[k];
                if (z->op == O_PSHS || z->op == O_LEAS) break;
                unsigned zr, zw;
                ins_rw(c, z, &zr, &zw);
                if (z->op >= O_PSHS && z->op != O_TFR && z->op != O_EXG) ok = false;
                else if (op_is_br(z->op) || zr == M09_ALL || (z->ea.mode == EM_IX && z->ea.reg == XR_S) || (zw & RS)) ok = false;
            }
            if (ok && k < c->nins) {
                m09_ins_t *z = &c->ins[k];
                if (z->op == O_LEAS && z->ea.mode == EM_IX && z->ea.reg == XR_S && !z->ea.acc && !z->ea.ind) {
                    z->ea.off += x->ea.off;
                    m09_kill(x);
                    if (z->ea.off == 0) m09_kill(z);
                    ch = true;
                    continue;
                }
                const int m = z->ea.off;
                const int sz = z->op == O_PSHS ? m09_mask_size(m) : 0;
                int st = -1;
                if (m == PM_D) st = O_STD;
                else if (m == PM_X) st = O_STX;
                else if (m == PM_B) st = O_STB;
                else if (m == PM_U) st = O_STU;
                if (z->op == O_PSHS && st >= 0 && x->ea.off >= sz && m09_dead(p, k, RF, 12)) {
                    z->op = (uint16_t)st;
                    z->ea = ea_ix(XR_S, 0);
                    x->ea.off -= sz;
                    if (x->ea.off == 0) m09_kill(x);
                    ch = true;
                    continue;
                }
            }
        }
        // STD m; …  次の比較のための SUBD #0 / TSTB は、直前がフラグを立てていれば要らない
        if ((y->op == O_TSTB || (y->op == O_SUBD && y->ea.mode == EM_IMM && y->ea.off == 0 && y->ea.sym < 0)) &&
            ((y->op == O_TSTB) ? (x->op == O_LDB || x->op == O_STB || x->op == O_ANDB || x->op == O_ORB || x->op == O_EORB)
                               : (x->op == O_LDD || x->op == O_STD))) {
            const int q = m09_next(c, j); // C も使わない分岐だけ
            if (q < c->nins && op_is_cond(c->ins[q].op) && c->ins[q].op != O_BHI && c->ins[q].op != O_BLS &&
                c->ins[q].op != O_BHS && c->ins[q].op != O_BLO) {
                m09_kill(y);
                ch = true;
                continue;
            }
        }
    }
    return ch;
}
// 読まれない局所変数への書き込みを捨てる
static bool m09_peep_dead_store(m09_ctx_t *c) {
    bool ch = false;
    for (int i = 0; i < c->nins; i++) {
        m09_ins_t *x = &c->ins[i];
        if ((x->op != O_STD && x->op != O_STX && x->op != O_STB && x->op != O_STU && x->op != O_CLR) ||
            x->ea.mode != EM_FRM || !x->ea.priv || x->ea.ind) continue;
        const int lo = x->ea.off, hi = lo + ((x->op == O_STB || x->op == O_CLR) ? 1 : 2);
        bool used = false;
        for (int k = 0; k < c->nins && !used; k++) {
            const m09_ins_t *y = &c->ins[k];
            if (y->op == O_DEL || y->ea.mode != EM_FRM) continue;
            if (!y->ea.ind && (y->op == O_STD || y->op == O_STX || y->op == O_STB || y->op == O_STU || y->op == O_CLR)) continue;
            // 番地を取るものは、そこから先のどこまで触るかわからない
            const int ylo = y->ea.off, yhi = (y->op >= O_LEAX && y->op <= O_LEAU) ? ylo + 1 : ylo + 2;
            if (y->op >= O_LEAX && y->op <= O_LEAU && !y->ea.ind && !y->ea.priv) continue;
            if (ylo < hi && lo < yhi) used = true;
        }
        if (!used) { m09_kill(x); ch = true; }
    }
    return ch;
}
static void m09_peephole(m09_ctx_t *c) {
    m09_po_t p = {c, (int *)malloc((size_t)(c->nlab + 1) * sizeof(int))};
    int *uses = (int *)malloc((size_t)(c->nlab + 1) * sizeof(int));
    for (int n = 0; n < 8; n++) {
        bool ch = m09_peep_flow(&p, uses);
        (void)m09_index_labels(&p, uses);
        ch |= m09_peep_vals(&p);
        ch |= m09_peep_local(&p);
        ch |= m09_peep_dead_store(c);
        int k = 0;
        for (int i = 0; i < c->nins; i++)
            if (c->ins[i].op != O_DEL) c->ins[k++] = c->ins[i];
        c->nins = k;
        if (!ch) break;
    }
    free(p.at);
    free(uses);
}

// ---- 符号化 ----
static int ix_extra(int off, bool ind) { // ポストバイトのあとのバイト数
    if (off == 0) return 0;
    if (!ind && off >= -16 && off <= 15) return 0;
    return (off >= -128 && off <= 127) ? 1 : 2;
}
static int16_t m09_opcode(const m09_op_t *o, int mode) {
    switch (mode) {
    case EM_NONE: return o->inh;
    case EM_IMM: return o->imm;
    case EM_DIR: return o->dir;
    case EM_SYM: case EM_ABS: return o->ext;
    default: return o->idx;
    }
}
// 積んだ深さを数え直して、フレームの番地を S（U）からの位置に直す
static void m09_resolve_frame(m09_ctx_t *c) {
    int d = 0;
    for (int i = 0; i < c->nins; i++) {
        m09_ins_t *x = &c->ins[i];
        if (x->ea.mode == EM_FRM) {
            x->ea.mode = EM_IX;
            x->ea.reg = c->ufp ? XR_U : XR_S;
            if (!c->ufp) x->ea.off += d;
        }
        if (x->op == O_LABEL) d = x->val;
        else if (x->op == O_BSR) d -= x->val;
        else if ((x->op == O_PSHS || x->op == O_LEAS) && x->val) continue; // 入口
        else if (x->op == O_PSHS) d += m09_mask_size(x->ea.off);
        else if (x->op == O_PULS) d -= m09_mask_size(x->ea.off & ~PM_PC);
        else if (x->op == O_LEAS && x->ea.mode == EM_IX && x->ea.reg == XR_S && !x->ea.acc && !x->ea.ind) d -= x->ea.off;
        else if (x->op == O_ADJ) {
            const int t = c->ldepth[x->lab];
            x->lab = -1;
            if (t >= 0 && t != x->val) { x->op = O_LEAS; x->ea = ea_ix(XR_S, x->val - t); }
            else x->op = O_DEL;
        } else if (x->op < M09_NOPS && x->ea.mode == EM_IX && x->ea.reg == XR_S && x->ea.inc) d -= x->ea.inc;
    }
}
static int m09_ins_len(const m09_ctx_t *c, const m09_ins_t *x) {
    if (op_is_br(x->op)) {
        if (!x->wide) return 2;
        return (x->op == O_BRA || x->op == O_BSR) ? 3 : 4;
    }
    if (x->op < M09_NOPS) {
        const m09_op_t *o = &k_m09_ops[x->op];
        const int n = 1 + (o->pre != 0);
        switch (x->ea.mode) {
        case EM_NONE: return n;
        case EM_IMM: return n + o->isz;
        case EM_DIR: return n + 1;
        case EM_ABS: return x->ea.ind ? n + 3 : n + 2;
        case EM_SYM: return (c->os9 || x->ea.ind) ? n + 3 : n + 2;
        case EM_PCR: return n + 1 + (x->wide ? 2 : 1);
        default:
            if (x->ea.sym >= 0) return n + 3;
            return n + 1 + ((x->ea.inc || x->ea.acc) ? 0 : ix_extra(x->ea.off, x->ea.ind));
        }
    }
    switch (x->op) {
    case O_PSHS: case O_PULS: case O_PSHU: case O_PULU: case O_TFR: case O_EXG: case O_FDB: return 2;
    case O_FCB: return 1;
    default: return 0;
    }
}
static void m09_put_ix(m09_ctx_t *c, const m09_ins_t *x, m09_buf_t *b) {
    const m09_ea_t *e = &x->ea;
    const unsigned r = (unsigned)e->reg << 5, ind = e->ind ? 0x10u : 0u;
    if (e->inc) {
        if (ind && (e->inc == 1 || e->inc == -1)) m09_err(c, 0, "illegal indirect auto increment by 1");
        m09_b8(b, 0x80u | r | ind | (e->inc == 1 ? 0u : e->inc == 2 ? 1u : e->inc == -1 ? 2u : 3u));
        return;
    }
    if (e->acc) { m09_b8(b, 0x80u | r | ind | (e->acc == AC_A ? 6u : e->acc == AC_B ? 5u : 11u)); return; }
    if (e->sym >= 0) {
        m09_b8(b, 0x89u | r | ind);
        m09_reloc(c, c->cur_sec, b->len, SGCC_ELF_R_M09_16, e->sym, e->off);
        m09_b16(b, 0);
        return;
    }
    switch (ix_extra(e->off, e->ind)) {
    case 0:
        if (e->off == 0) m09_b8(b, 0x84u | r | ind);
        else m09_b8(b, r | ((unsigned)e->off & 31u));
        return;
    case 1: m09_b8(b, 0x88u | r | ind); m09_b8(b, (unsigned)e->off); return;
    default: m09_b8(b, 0x89u | r | ind); m09_b16(b, (unsigned)e->off); return;
    }
}
static void m09_print(m09_ctx_t *c, const m09_ins_t *x);

// たまっている命令（関数 1 つ、または実行時の 1 かたまり）を、いまの節へ出す
static void m09_flush(m09_ctx_t *c) {
    if (c->diag->has_error) { c->nins = 0; return; }
    m09_resolve_frame(c);
    m09_buf_t *b = &c->secs[c->cur_sec].b;
    const int base = (int)b->len;
    int *at = (int *)malloc((size_t)(c->nlab + 1) * sizeof *at);
    for (int i = 0; i < c->nlab; i++) at[i] = -1;
    for (int i = 0; i < c->nins; i++) {
        m09_ins_t *x = &c->ins[i];
        if (x->op == O_BSR && x->lab < 0) { // 手前にある関数への短い呼び出し
            const m09_sym_t *s = &c->syms[x->ea.sym];
            x->wide = s->sec != c->cur_sec;
        }
        if (op_is_br(x->op) && x->op != O_BSR && x->lab < 0) x->wide = true;
        if (x->ea.mode == EM_PCR && x->lab < 0) x->wide = true;
        if (x->op == O_LABEL) at[x->lab] = 0;
    }
    for (bool again = true; again;) {
        again = false;
        int pos = base;
        for (int i = 0; i < c->nins; i++) {
            m09_ins_t *x = &c->ins[i];
            x->pos = pos;
            if (x->op == O_LABEL) at[x->lab] = pos;
            pos += m09_ins_len(c, x);
        }
        for (int i = 0; i < c->nins; i++) {
            m09_ins_t *x = &c->ins[i];
            if (x->wide || (!op_is_br(x->op) && x->ea.mode != EM_PCR)) continue;
            const int to = (x->lab >= 0) ? at[x->lab] : (int)c->syms[x->ea.sym].off;
            const int d = to - (x->pos + m09_ins_len(c, x));
            if (d < -128 || d > 127) { x->wide = true; again = true; }
        }
    }
    for (int i = 0; i < c->nins && !c->diag->has_error; i++) {
        const m09_ins_t *x = &c->ins[i];
        if (c->list) m09_print(c, x);
        if ((op_is_br(x->op) || x->ea.mode == EM_PCR) && x->lab >= 0 && at[x->lab] < 0) {
            m09_err(c, 0, "undefined label");
            break;
        }
        const int end = x->pos + m09_ins_len(c, x);
        if (op_is_br(x->op)) {
            const int k = x->op - O_BRA;
            if (!x->wide) {
                const int to = (x->lab >= 0) ? at[x->lab] : (int)c->syms[x->ea.sym].off;
                m09_b8(b, x->op == O_BSR ? 0x8Du : 0x20u | (unsigned)k);
                m09_b8(b, (unsigned)(to - end));
                continue;
            }
            if (x->op == O_BSR) m09_b8(b, 0x17);
            else if (x->op == O_BRA) m09_b8(b, 0x16);
            else { m09_b8(b, 0x10); m09_b8(b, 0x20u | (unsigned)k); }
            if (x->lab >= 0) { m09_b16(b, (unsigned)(at[x->lab] - end)); continue; }
            const m09_sym_t *s = &c->syms[x->ea.sym];
            if (s->sec == c->cur_sec) { m09_b16(b, (unsigned)((int)s->off + x->ea.off - end)); continue; }
            m09_reloc(c, c->cur_sec, b->len, SGCC_ELF_R_M09_PC16, x->ea.sym, x->ea.off);
            m09_b16(b, 0);
            continue;
        }
        if (x->op < M09_NOPS) {
            const m09_op_t *o = &k_m09_ops[x->op];
            const bool as_ix = x->ea.ind || (c->os9 && x->ea.mode == EM_SYM);
            const int16_t k = as_ix ? o->idx : m09_opcode(o, x->ea.mode);
            if (k < 0) { m09_err(c, 0, "illegal addressing mode for %s", o->name); break; }
            if (o->pre) m09_b8(b, o->pre);
            m09_b8(b, (unsigned)k);
            switch (x->ea.mode) {
            case EM_NONE: break;
            case EM_IMM:
                if (x->ea.sym >= 0) {
                    if (o->isz != 2) { m09_err(c, 0, "symbol does not fit in 8 bits"); break; }
                    if (c->os9) { m09_err(c, 0, "absolute address of '%s' is not allowed in an OS-9 module (use LEAX %s)", c->syms[x->ea.sym].name, c->syms[x->ea.sym].name); break; }
                    m09_reloc(c, c->cur_sec, b->len, SGCC_ELF_R_M09_16, x->ea.sym, x->ea.off);
                    m09_b16(b, 0);
                } else if (o->isz == 2) m09_b16(b, (unsigned)x->ea.off);
                else m09_b8(b, (unsigned)x->ea.off);
                break;
            case EM_DIR: m09_b8(b, (unsigned)x->ea.off); break;
            case EM_ABS:
                if (x->ea.ind) m09_b8(b, 0x9F);
                m09_b16(b, (unsigned)x->ea.off);
                break;
            case EM_SYM:
                if (c->os9) { // リンカが ,Y か ,PCR を選ぶ
                    m09_reloc(c, c->cur_sec, b->len, SGCC_ELF_R_M09_OSREF, x->ea.sym, x->ea.off);
                    m09_b8(b, x->ea.ind ? 0xB9 : 0xA9);
                } else {
                    if (x->ea.ind) m09_b8(b, 0x9F);
                    m09_reloc(c, c->cur_sec, b->len, SGCC_ELF_R_M09_16, x->ea.sym, x->ea.off);
                }
                m09_b16(b, 0);
                break;
            case EM_PCR:
                m09_b8(b, (x->wide ? 0x8Du : 0x8Cu) | (x->ea.ind ? 0x10u : 0u));
                if (x->lab >= 0) {
                    if (x->wide) m09_b16(b, (unsigned)(at[x->lab] + x->ea.off - end));
                    else m09_b8(b, (unsigned)(at[x->lab] + x->ea.off - end));
                } else {
                    m09_reloc(c, c->cur_sec, b->len, SGCC_ELF_R_M09_PC16, x->ea.sym, x->ea.off);
                    m09_b16(b, 0);
                }
                break;
            default: m09_put_ix(c, x, b); break;
            }
            continue;
        }
        switch (x->op) {
        case O_PSHS: m09_b8(b, 0x34); m09_b8(b, (unsigned)x->ea.off); break;
        case O_PULS: m09_b8(b, 0x35); m09_b8(b, (unsigned)x->ea.off); break;
        case O_PSHU: m09_b8(b, 0x36); m09_b8(b, (unsigned)x->ea.off); break;
        case O_PULU: m09_b8(b, 0x37); m09_b8(b, (unsigned)x->ea.off); break;
        case O_TFR: m09_b8(b, 0x1F); m09_b8(b, (unsigned)x->ea.off); break;
        case O_EXG: m09_b8(b, 0x1E); m09_b8(b, (unsigned)x->ea.off); break;
        case O_FCB: m09_b8(b, (unsigned)x->val); break;
        case O_FDB:
            if (x->lab >= 0) { m09_b16(b, (unsigned)(at[x->lab] - at[x->val])); break; }
            if (x->ea.sym >= 0) m09_reloc(c, c->cur_sec, b->len, SGCC_ELF_R_M09_16, x->ea.sym, x->val);
            m09_b16(b, x->ea.sym >= 0 ? 0u : (unsigned)x->val);
            break;
        case O_GLOB: m09_def(c, x->ea.sym, c->cur_sec, b->len, 0, x->val != 0, true); break;
        default: break;
        }
    }
    free(at);
    c->nins = 0;
    c->nlab = 0;
    c->depth = 0;
    c->ufp = false;
}

// ---- 一覧（-S）----
static void m09_regs_text(int m, int u_or_s, char *t) {
    static const char *const n[8] = {"CC", "A", "B", "DP", "X", "Y", "U", "PC"};
    *t = '\0';
    for (int b = 0; b < 8; b++)
        if (m & (1 << b)) {
            if (*t) strcat(t, ",");
            strcat(t, (b == 6 && u_or_s) ? "S" : n[b]);
        }
}
static void m09_print(m09_ctx_t *c, const m09_ins_t *x) {
    static const char xr[4] = {'X', 'Y', 'U', 'S'};
    static const char *const tr[16] = {"D", "X", "Y", "U", "S", "PC", "?", "?", "A", "B", "CC", "DP", "?", "?", "?", "?"};
    FILE *f = c->list;
    char s[200] = "";
    const char *const sn = x->ea.sym >= 0 ? c->syms[x->ea.sym].name : "";
    char so[176] = "";
    if (x->ea.sym >= 0) {
        if (x->ea.off) snprintf(so, sizeof so, "%.150s%+d", sn, (int)x->ea.off);
        else snprintf(so, sizeof so, "%.150s", sn);
    }
    if (x->op == O_LABEL) { fprintf(f, ".L%d:\n", x->lab); return; }
    if (x->op == O_GLOB) { fprintf(f, "%s:\n", sn); return; }
    if (x->op == O_DEL || x->op == O_ADJ) return;
    if (op_is_br(x->op)) {
        char nm[8];
        snprintf(nm, sizeof nm, "%s%s", x->wide ? "L" : "", k_m09_br[x->op - O_BRA]);
        if (x->lab >= 0) fprintf(f, "\t%s\t.L%d\n", nm, x->lab);
        else fprintf(f, "\t%s\t%s\n", nm, so);
        return;
    }
    if (x->op < M09_NOPS) {
        const m09_ea_t *e = &x->ea;
        const char *const o = e->ind ? "[" : "", *const z = e->ind ? "]" : "";
        switch (e->mode) {
        case EM_IMM:
            if (e->sym >= 0) snprintf(s, sizeof s, "#%s", so);
            else if (k_m09_ops[x->op].isz == 1) snprintf(s, sizeof s, "#$%02X", (unsigned)e->off & 0xFFu);
            else snprintf(s, sizeof s, "#$%04X", (unsigned)e->off & 0xFFFFu);
            break;
        case EM_SYM: snprintf(s, sizeof s, "%s%s%s", o, so, z); break;
        case EM_ABS: snprintf(s, sizeof s, "%s$%04X%s", o, (unsigned)e->off & 0xFFFFu, z); break;
        case EM_DIR: snprintf(s, sizeof s, "<$%02X", (unsigned)e->off & 0xFFu); break;
        case EM_PCR:
            if (x->lab >= 0) snprintf(s, sizeof s, "%s.L%d%s%s", o, x->lab, ",PCR", z);
            else snprintf(s, sizeof s, "%s%s,PCR%s", o, so, z);
            break;
        case EM_IX:
            if (e->inc > 0) snprintf(s, sizeof s, "%s,%c%s%s", o, xr[e->reg], e->inc == 1 ? "+" : "++", z);
            else if (e->inc < 0) snprintf(s, sizeof s, "%s,%s%c%s", o, e->inc == -1 ? "-" : "--", xr[e->reg], z);
            else if (e->acc) snprintf(s, sizeof s, "%s%c,%c%s", o, e->acc == AC_A ? 'A' : e->acc == AC_B ? 'B' : 'D', xr[e->reg], z);
            else if (e->sym >= 0) snprintf(s, sizeof s, "%s%s,%c%s", o, so, xr[e->reg], z);
            else if (e->off) snprintf(s, sizeof s, "%s%d,%c%s", o, (int)e->off, xr[e->reg], z);
            else snprintf(s, sizeof s, "%s,%c%s", o, xr[e->reg], z);
            break;
        default: break;
        }
        fprintf(f, s[0] ? "\t%s\t%s\n" : "\t%s%s\n", k_m09_ops[x->op].name, s);
        return;
    }
    switch (x->op) {
    case O_PSHS: case O_PULS: m09_regs_text(x->ea.off, 0, s); fprintf(f, "\t%s\t%s\n", x->op == O_PSHS ? "PSHS" : "PULS", s); break;
    case O_PSHU: case O_PULU: m09_regs_text(x->ea.off, 1, s); fprintf(f, "\t%s\t%s\n", x->op == O_PSHU ? "PSHU" : "PULU", s); break;
    case O_TFR: case O_EXG: fprintf(f, "\t%s\t%s,%s\n", x->op == O_TFR ? "TFR" : "EXG", tr[(x->ea.off >> 4) & 15], tr[x->ea.off & 15]); break;
    case O_FCB: fprintf(f, "\tFCB\t$%02X\n", (unsigned)x->val & 0xFFu); break;
    case O_FDB:
        if (x->lab >= 0) fprintf(f, "\tFDB\t.L%d-.L%d\n", x->lab, x->val);
        else if (x->ea.sym >= 0) fprintf(f, "\tFDB\t%s%+d\n", sn, x->val);
        else fprintf(f, "\tFDB\t$%04X\n", (unsigned)x->val & 0xFFFFu);
        break;
    default: break;
    }
}

// ---- テキストのアセンブラ（インラインの asm と、実行時のソース）----
// 1 行に 1 命令。「名前:」がラベル、; と行頭の * から先は注釈。オペランドは Motorola の書き方:
// #値  <直接  >拡張  記号  off,X  ,X+  ,--S  A,X  記号,PCR  [ ... ]。数は 10 進・$16・%2・0x16・'c'
typedef struct { m09_ctx_t *c; int line; bool global; const char *err; char errbuf[96]; } m09_as_t;

static int as_label(m09_as_t *a, const char *name) { // 名前 → 関数の中のラベル番号（なければ -1）
    for (int i = 0; i < a->c->nlbl; i++)
        if (strcmp(a->c->lbls[i].name, name) == 0) return a->c->lbls[i].lab;
    return -1;
}
static int as_new_label(m09_as_t *a, const char *name) {
    const int k = as_label(a, name);
    if (k >= 0) return k;
    M09_GROW(a->c->lbls, a->c->nlbl, a->c->cap_lbl, 32);
    a->c->lbls[a->c->nlbl].name = m09_dup(name);
    a->c->lbls[a->c->nlbl].lab = m09_newlab(a->c);
    return a->c->lbls[a->c->nlbl++].lab;
}
static bool as_idch(int ch) { return isalnum(ch) || ch == '_' || ch == '.' || ch == '@' || ch == '$' || ch == '?'; }
static bool as_ieq(const char *a, const char *b) {
    for (; *a && *b; a++, b++)
        if (toupper((unsigned char)*a) != toupper((unsigned char)*b)) return false;
    return *a == *b;
}
// 式: [記号] [+|-] 数 ...。記号は 1 つまで
static bool as_expr(m09_as_t *a, const char *s, const char *e, int32_t *val, char *sym, size_t cap) {
    *val = 0;
    sym[0] = '\0';
    while (e > s && isspace((unsigned char)e[-1])) e--;
    bool first = true;
    while (true) {
        while (s < e && isspace((unsigned char)*s)) s++;
        if (s >= e) { if (first) a->err = "missing operand"; return !first; }
        int sg = 1;
        if (*s == '+' || *s == '-') {
            sg = (*s == '-') ? -1 : 1;
            s++;
            while (s < e && isspace((unsigned char)*s)) s++;
        } else if (!first) { a->err = "bad expression"; return false; }
        bool inv = false;
        if (s < e && *s == '~') { inv = true; s++; }
        long v = 0;
        char *q = NULL;
        if (s < e && *s == '$' && isxdigit((unsigned char)s[1])) v = strtol(s + 1, &q, 16);
        else if (s < e && *s == '%') v = strtol(s + 1, &q, 2);
        else if (s + 1 < e && *s == '0' && (s[1] == 'x' || s[1] == 'X')) v = strtol(s + 2, &q, 16);
        else if (s + 1 < e && *s == '\'') { v = (unsigned char)s[1]; q = (char *)(uintptr_t)(s + 2); if (q < e && *q == '\'') q++; }
        else if (s < e && isdigit((unsigned char)*s)) {
            v = strtol(s, &q, 10);
            if (q < e && as_idch((unsigned char)*q)) q = NULL; // 1$ のようなラベル
        }
        if (q && q > s) { s = q; *val += (int32_t)(sg * (inv ? ~v : v)); first = false; continue; }
        const char *t = s;
        while (t < e && as_idch((unsigned char)*t)) t++;
        if (t == s || (size_t)(t - s) >= cap || sym[0] || sg < 0 || inv) { a->err = "bad expression"; return false; }
        memcpy(sym, s, (size_t)(t - s));
        sym[t - s] = '\0';
        s = t;
        first = false;
    }
}
static int as_reg(const char *s) { // TFR / PSHS のレジスタ。なければ -1
    static const struct { const char *n; int r; } k[] = {
        {"D", T_D}, {"X", T_X}, {"Y", T_Y}, {"U", T_U}, {"S", T_S}, {"PC", T_PC}, {"PCR", T_PC},
        {"A", T_A}, {"B", T_B}, {"CC", T_CC}, {"DP", T_DP}};
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++)
        if (as_ieq(s, k[i].n)) return k[i].r;
    return -1;
}
static void as_trim(char *s) {
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    size_t k = 0;
    while (isspace((unsigned char)s[k])) k++;
    if (k) memmove(s, s + k, n - k + 1);
}
static bool as_symref(m09_as_t *a, m09_ins_t *x, const char *sym, bool data_ok) { // sym を lab か記号に
    const int l = as_label(a, sym);
    if (l >= 0) { x->lab = l; return true; }
    if (sym[0] == '.' || isdigit((unsigned char)sym[0])) { x->lab = as_new_label(a, sym); return true; }
    (void)data_ok;
    x->ea.sym = m09_sym(a->c, sym);
    return true;
}
static bool as_range(m09_as_t *a, int32_t v, int bits) { // 符号つきでも符号なしでも入ればよい
    if (v >= -(1 << (bits - 1)) && v < (1 << bits)) return true;
    a->err = (bits == 8) ? "value does not fit in 8 bits" : "value does not fit in 16 bits";
    return false;
}
static bool as_operand(m09_as_t *a, m09_ins_t *x, char *t) {
    char sym[128];
    int32_t v = 0;
    as_trim(t);
    size_t n = strlen(t);
    if (*t == '#') {
        if (!as_expr(a, t + 1, t + n, &v, sym, sizeof sym)) return false;
        x->ea.mode = EM_IMM;
        x->ea.off = v;
        if (sym[0]) x->ea.sym = m09_sym(a->c, sym);
        return true;
    }
    if (*t == '[') {
        if (t[n - 1] != ']') { a->err = "missing ]"; return false; }
        t[--n] = '\0';
        t++;
        n--;
        x->ea.ind = true;
    }
    char *comma = strrchr(t, ',');
    if (!comma) {
        const int mode = (*t == '<') ? EM_DIR : EM_ABS;
        if (*t == '<' || *t == '>') t++;
        if (!as_expr(a, t, t + strlen(t), &v, sym, sizeof sym)) return false;
        x->ea.mode = (uint8_t)mode;
        x->ea.off = v;
        if (sym[0]) {
            if (mode == EM_DIR) { a->err = "direct page symbols are not supported"; return false; }
            (void)as_symref(a, x, sym, true);
            x->ea.mode = (x->lab >= 0) ? EM_PCR : EM_SYM;
        }
        return true;
    }
    *comma = '\0';
    char *r = comma + 1, *o = t;
    as_trim(r);
    as_trim(o);
    int inc = 0;
    while (*r == '-') { inc--; r++; }
    size_t rl = strlen(r);
    while (rl && r[rl - 1] == '+') { inc++; r[--rl] = '\0'; }
    as_trim(r);
    if (as_ieq(r, "PCR") || as_ieq(r, "PC")) {
        if (!as_expr(a, o, o + strlen(o), &v, sym, sizeof sym) || !sym[0]) { a->err = "PCR needs a label"; return false; }
        x->ea.mode = EM_PCR;
        x->ea.off = v;
        return as_symref(a, x, sym, true);
    }
    static const char *const xr[4] = {"X", "Y", "U", "S"};
    int k = 0;
    while (k < 4 && !as_ieq(r, xr[k])) k++;
    if (k == 4 || inc > 2 || inc < -2) { a->err = "bad index register"; return false; }
    x->ea.mode = EM_IX;
    x->ea.reg = (uint8_t)k;
    x->ea.inc = (int8_t)inc;
    if (*o == '\0') return true;
    if (inc) { a->err = "offset with auto increment"; return false; }
    if (as_ieq(o, "A")) x->ea.acc = AC_A;
    else if (as_ieq(o, "B")) x->ea.acc = AC_B;
    else if (as_ieq(o, "D")) x->ea.acc = AC_D;
    else {
        if (!as_expr(a, o, o + strlen(o), &v, sym, sizeof sym)) return false;
        x->ea.off = v;
        if (sym[0]) {
            if (a->c->os9 && k == XR_Y) { x->ea.mode = EM_SYM; x->ea.reg = 0; }
            else if (a->c->os9) { a->err = "indexed symbols are not position independent"; return false; }
            x->ea.sym = m09_sym(a->c, sym);
        }
    }
    return true;
}
static bool as_line(m09_as_t *a, char *s) {
    m09_ctx_t *c = a->c;
    as_trim(s);
    for (;;) { // ラベル
        if (*s == '\0' || *s == '*') return true;
        char *q = s;
        while (as_idch((unsigned char)*q)) q++;
        if (q == s || *q != ':') break;
        *q = '\0';
        if (a->global && *s != '.' && !isdigit((unsigned char)*s)) {
            m09_ins_t *g = m09_add(c, O_GLOB);
            g->val = 1;
            g->ea.sym = m09_sym(c, s);
        } else {
            const int l = as_new_label(a, s);
            if (c->ldepth[l] >= 0) { a->err = "duplicate label"; return false; }
            m09_label(c, l);
        }
        s = q + 1;
        as_trim(s);
    }
    char mn[12];
    size_t n = 0;
    while (as_idch((unsigned char)*s) && n + 1 < sizeof mn) mn[n++] = (char)toupper((unsigned char)*s++);
    mn[n] = '\0';
    if (*s && !isspace((unsigned char)*s)) { a->err = "bad mnemonic"; return false; }
    as_trim(s);
    // 別名
    static const char *const alias[][2] = {{"LSL", "ASL"}, {"LSLA", "ASLA"}, {"LSLB", "ASLB"}, {"BCC", "BHS"}, {"BCS", "BLO"},
                                           {"LBCC", "LBHS"}, {"LBCS", "LBLO"}, {"STAA", "STA"}, {"STAB", "STB"}, {"LDAA", "LDA"},
                                           {"LDAB", "LDB"}, {"ORAA", "ORA"}, {"ORAB", "ORB"}};
    for (size_t i = 0; i < sizeof alias / sizeof alias[0]; i++)
        if (strcmp(mn, alias[i][0]) == 0) { snprintf(mn, sizeof mn, "%s", alias[i][1]); break; }
    if (strcmp(mn, "OS9") == 0) { // SWI2 と番号
        int32_t v;
        char sym[64];
        const char *e = (*s == '#') ? s + 1 : s;
        if (!as_expr(a, e, e + strlen(e), &v, sym, sizeof sym) || sym[0]) { a->err = "bad OS9 service number"; return false; }
        if (!as_range(a, v, 8)) return false;
        op0(c, O_SWI2);
        m09_add(c, O_FCB)->val = v;
        return true;
    }
    if (strcmp(mn, "FCB") == 0 || strcmp(mn, "FDB") == 0) {
        for (char *p = s; p;) {
            char *q = strchr(p, ',');
            if (q) *q = '\0';
            char sym[128];
            int32_t v;
            if (!as_expr(a, p, p + strlen(p), &v, sym, sizeof sym)) return false;
            if (sym[0] && mn[1] == 'C') { a->err = "symbol in FCB"; return false; }
            if (!sym[0] && !as_range(a, v, mn[1] == 'C' ? 8 : 16)) return false;
            m09_ins_t *x = m09_add(c, mn[1] == 'C' ? O_FCB : O_FDB);
            x->val = v;
            if (sym[0]) x->ea.sym = m09_sym(c, sym);
            p = q ? q + 1 : NULL;
        }
        return true;
    }
    if (strcmp(mn, "FCC") == 0) {
        if (*s == '\0') { a->err = "bad string"; return false; }
        const char d = *s++;
        char *e = strchr(s, d);
        if (!e) { a->err = "bad string"; return false; }
        for (; s < e; s++) m09_add(c, O_FCB)->val = (unsigned char)*s;
        return true;
    }
    const bool psh = strncmp(mn, "PSH", 3) == 0, pul = strncmp(mn, "PUL", 3) == 0;
    if ((psh || pul) && (mn[3] == 'S' || mn[3] == 'U') && mn[4] == '\0') {
        int mask = 0;
        for (char *p = s; p;) {
            char *q = strchr(p, ',');
            if (q) *q = '\0';
            as_trim(p);
            const int r = as_reg(p);
            static const int bit[12] = {PM_D, PM_X, PM_Y, PM_U, PM_U, PM_PC, 0, 0, PM_A, PM_B, PM_CC, PM_DP};
            if (r < 0 || (r == T_U && mn[3] == 'U') || (r == T_S && mn[3] == 'S')) { a->err = "bad register list"; return false; }
            mask |= bit[r];
            p = q ? q + 1 : NULL;
        }
        m09_add(c, mn[3] == 'S' ? (psh ? O_PSHS : O_PULS) : (psh ? O_PSHU : O_PULU))->ea.off = mask;
        return true;
    }
    if (strcmp(mn, "TFR") == 0 || strcmp(mn, "EXG") == 0) {
        char *q = strchr(s, ',');
        if (q) *q = '\0';
        as_trim(s);
        if (q) as_trim(q + 1);
        const int r1 = as_reg(s), r2 = q ? as_reg(q + 1) : -1;
        if (r1 < 0 || r2 < 0 || ((r1 ^ r2) & 8)) { a->err = "bad register pair"; return false; }
        m09_add(c, mn[0] == 'T' ? O_TFR : O_EXG)->ea.off = (r1 << 4) | r2;
        return true;
    }
    const char *bn = (mn[0] == 'L' && mn[1] == 'B') ? mn + 1 : mn;
    for (int k = 0; k <= 16; k++) {
        if (strcmp(bn, k_m09_br[k]) != 0) continue;
        char sym[128];
        int32_t v;
        if (!as_expr(a, s, s + strlen(s), &v, sym, sizeof sym) || !sym[0]) { a->err = "bad branch target"; return false; }
        const int l = as_label(a, sym);
        const bool loc = l >= 0 || sym[0] == '.' || isdigit((unsigned char)sym[0]);
        if (!loc && bn == mn && k != 16 && !a->global) { // 短い分岐の先は、あとで出てくるラベル
            m09_br(c, O_BRA + k, as_new_label(a, sym));
            return true;
        }
        if (loc) m09_br(c, O_BRA + k, as_new_label(a, sym));
        else { m09_call(c, sym); c->ins[c->nins - 1].op = (uint16_t)(O_BRA + k); c->ins[c->nins - 1].ea.off = v; }
        return true;
    }
    for (int k = 0; k < M09_NOPS; k++) {
        if (strcmp(mn, k_m09_ops[k].name) != 0) continue;
        m09_ins_t *x = m09_add(c, k);
        if (k_m09_ops[k].inh >= 0) { if (*s && *s != '*') { a->err = "operand is not allowed"; return false; } return true; }
        if (*s == '\0') { a->err = "missing operand"; return false; }
        if (!as_operand(a, x, s)) return false;
        const int md = x->ea.mode;
        if (!x->ea.ind && m09_opcode(&k_m09_ops[k], md) < 0 && !(c->os9 && md == EM_SYM)) { a->err = "illegal addressing mode"; return false; }
        const bool byte = md == EM_DIR || (md == EM_IMM && k_m09_ops[k].isz == 1);
        if (x->ea.sym < 0 && x->lab < 0 && !as_range(a, x->ea.off, byte ? 8 : 16)) return false;
        if (byte && x->ea.sym >= 0) { a->err = "a symbol needs a 16-bit operand"; return false; }
        return true;
    }
    snprintf(a->errbuf, sizeof a->errbuf, "unknown instruction '%s'", mn);
    a->err = a->errbuf;
    return false;
}
static void m09_assemble(m09_ctx_t *c, const char *text, int line, bool global) {
    m09_as_t a = {c, line, global, NULL, ""};
    for (int i = 0; i < c->nlbl; i++) free(c->lbls[i].name);
    c->nlbl = 0;
    char buf[256];
    for (const char *p = text; *p;) {
        const char *e = p;
        while (*e && *e != '\n') e++;
        size_t n = (size_t)(e - p);
        char q = 0;
        for (size_t i = 0; i < n; i++) { // 注釈
            if (q) { if (p[i] == q) q = 0; }
            else if (p[i] == '"') q = p[i];
            else if (p[i] == '\'' && i + 1 < n) i++;
            else if (p[i] == ';') { n = i; break; }
        }
        if (n >= sizeof buf) { m09_err(c, line, "asm: line too long"); return; }
        memcpy(buf, p, n);
        buf[n] = '\0';
        if (!as_line(&a, buf)) { m09_err(c, line, "asm: %s: %.*s", a.err ? a.err : "syntax error", (int)(n > 60 ? 60 : n), p); return; }
        p = *e ? e + 1 : e;
    }
    for (int i = 0; i < c->nlbl; i++)
        if (c->ldepth[c->lbls[i].lab] < 0) { m09_err(c, line, "asm: undefined label '%s'", c->lbls[i].name); return; }
}
