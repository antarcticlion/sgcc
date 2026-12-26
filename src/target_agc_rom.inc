// target_agc_rom.inc — AGC バックエンドの ROM の割り付け（実機の 36 バンク x 1,024 語）
// 2026-12-26 (MIT License)
//
// target_agc.c から #include する。2,048 語までのプログラムは今までどおり
// 固定の領域（04000..07777）だけに置き、この層は 1 つの塊を 04000 に置くだけ。
// 収まらないときだけ、組み直して（c->banked）バンクに分ける:
//
//   - 塊（chunk）= 1 つのバンクに丸ごと置く単位。関数は 1 つ以上の塊、文字列は
//     1 本で 1 つの塊。塊ごとに自分の定数と、ほかの塊への飛び先を後ろに持つ
//   - 固定の領域には起動のコード・実行時の部品（farcall など）を置き、余りには
//     ふつうの塊も置く。残りはバンク 0, 1, 4..35（切り替えの窓 02000..03777）
//   - 番地は実機の FCADR と同じ 15 ビット（バンク << 10 | 位置）。0..01777 は
//     バンク 0 でなく RAM を指すので、データはバンク 0 に置かない。バンク
//     32..35（スーパーバンク）は 15 ビットで表せないので、直に呼ぶコードだけ
//   - 関数の呼び出しは `TC farcall / FCADR` の 2 語。同じバンクか固定の領域に
//     置けたときは `TC 関数 / TCF 次` に直す（語数は同じ）

/* 使えるバンクの数（実機は 36、64K 語の拡張は 64） */
static unsigned int rom_max_banks(const agc_cg_t *c) {
    return c->ext ? AGC_X_ROM_BANKS : AGC_ROM_BANKS;
}

/* 塊を閉じる: ほかの塊の番地への飛び先（stub）と、定数を後ろに置く */
static void rom_close_chunk(agc_cg_t *c) {
    if (c->err) return;
    if (c->banked && c->chunks[c->cur_chunk].kind == AGC_CHUNK_CODE) {
        int nf = c->n_fixups;
        for (int i = c->chunks[c->cur_chunk].fix0; i < nf && !c->err; i++) {
            if (c->fixups[i].base_op >= AGC_FIX_SPECIAL) continue;
            int l = c->fixups[i].lbl;
            if (c->lbls[l].fixed || c->lbls[l].is_const) continue;
            if (c->lbls[l].pos >= 0 && c->lbls[l].chunk == c->cur_chunk) continue;
            if (c->lbls[l].stub_chunk != c->cur_chunk) {
                int s = new_lbl(c);
                if (c->err) return;
                c->lbls[l].stub_chunk = c->cur_chunk;
                c->lbls[l].stub = s;
                bind_lbl(c, s);
                emit_pair(c, AGC_FIX_FARJMP, l);
            }
            c->fixups[i].lbl = c->lbls[l].stub;
        }
    }
    for (int i = 0; i < c->n_consts && !c->err; i++) {
        bind_lbl(c, c->consts[i].lbl);
        emit(c, c->consts[i].w15);
    }
    for (int i = 0; i < c->n_aconsts && !c->err; i++) {
        bind_lbl(c, c->aconsts[i].lbl);
        emit_fixup(c, c->aconsts[i].fix, c->aconsts[i].target_lbl);
    }
    c->n_consts = 0;
    c->n_aconsts = 0;
    c->chunks[c->cur_chunk].len = c->pc - c->chunks[c->cur_chunk].start;
}

static void rom_open_chunk(agc_cg_t *c, uint8_t kind) {
    if (c->err) return;
    if (c->n_chunks >= c->cap_chunks) {
        int nc = c->cap_chunks ? c->cap_chunks * 2 : 32;
        agc_chunk_t *na = (agc_chunk_t *)realloc(c->chunks, (size_t)nc * sizeof(agc_chunk_t));
        if (!na) { cg_err(c, 0, "out of memory"); return; }
        c->chunks = na;
        c->cap_chunks = nc;
    }
    c->cur_chunk = c->n_chunks++;
    c->chunks[c->cur_chunk] = (agc_chunk_t){
        .start = c->pc, .fix0 = c->n_fixups, .kind = kind, .bank = -1
    };
}

/* いま閉じたら何語になるか（まだ置いていない飛び先はすべて stub と数える） */
static uint32_t rom_chunk_need(agc_cg_t *c) {
    const agc_chunk_t *ch = &c->chunks[c->cur_chunk];
    uint32_t need = (c->pc - ch->start) + (uint32_t)c->n_consts + (uint32_t)c->n_aconsts;
    int mark = ++c->scan_mark;
    for (int i = ch->fix0; i < c->n_fixups; i++) {
        if (c->fixups[i].base_op >= AGC_FIX_SPECIAL) continue;
        agc_lbl_t *l = &c->lbls[c->fixups[i].lbl];
        if (l->fixed || l->is_const || l->mark == mark) continue;
        if (l->pos >= 0 && l->chunk == c->cur_chunk) continue;
        l->mark = mark;
        need += 2u;
    }
    return need;
}

/* 文の頭で呼ぶ: このバンクの残りが少なければ、続きを次の塊へ移す（A は使っていない） */
static void rom_split_if_full(agc_cg_t *c) {
    if (!c->banked || c->err || c->chunks[c->cur_chunk].kind != AGC_CHUNK_CODE) return;
    uint32_t used = c->pc - c->chunks[c->cur_chunk].start;
    if (used < AGC_SPLIT_MIN) return;
    if (rom_chunk_need(c) + c->reserve + 2u <= AGC_BANK_WORDS) return;
    int l = new_lbl(c);
    emit_pair(c, AGC_FIX_FARJMP, l);
    rom_close_chunk(c);
    rom_open_chunk(c, AGC_CHUNK_CODE);
    bind_lbl(c, l);
}

/* A の番地から 1 語を A に読む。ram が偽なら ROM（どのバンクでも）かもしれない */
static void emit_load_a(agc_cg_t *c, bool ram) {
    if (c->banked && !ram) {
        c->need_far_ld = true;
        emit_fixup(c, 000000u, c->lbl_far_ld);
        return;
    }
    emit_ts(c, R_PTR);
    emit(c, OP_INDEX(R_PTR));
    emit(c, OP_CA(0000u));
}

/* 実行時の部品の中で、reg の指す 1 語を A に読む（バンクのときは Q を壊す） */
static void emit_load_reg(agc_cg_t *c, uint16_t reg) {
    if (c->banked) {
        c->need_far_ld = true;
        emit(c, OP_CA(reg));
        emit_fixup(c, 000000u, c->lbl_far_ld);
        return;
    }
    emit(c, OP_INDEX(reg));
    emit(c, OP_CA(0000u));
}

/* ROM を読む葉の部品の入口と戻り（バンクのときだけ Q を控える） */
static void emit_leaf_enter(agc_cg_t *c) {
    if (!c->banked) return;
    emit(c, OP_CA(AGC_REG_Q));
    emit_ts(c, R_LEAFQ);
}

static void emit_leaf_return(agc_cg_t *c) {
    if (c->banked) {
        emit(c, OP_XCH(R_LEAFQ));
        emit_ts(c, AGC_REG_Q);
        emit(c, OP_CA(R_LEAFQ));
    }
    emit(c, OP_RETURN);
}

/* FB（とスーパーバンクの印）を 1 語にして A へ。戻すときは FB と CH 7 の両方へ書く */
static void emit_get_bank(agc_cg_t *c) {
    if (c->use_super) {
        emit(c, OP_EXTEND);
        emit(c, EXT_READ(AGC_CH_SUPERBNK));
        emit_fixup(c, 070000u, const_lbl_w15(c, c->ext ? 0160u : AGC_SUPER_BIT));
        emit(c, OP_AD(AGC_REG_FB));
    } else {
        emit(c, OP_CA(AGC_REG_FB));
    }
}

static void emit_set_bank(agc_cg_t *c) {
    emit_ts(c, AGC_REG_FB);
    if (c->use_super) {
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_SUPERBNK));
    }
}

/* R_FADR（FCADR）の下 10 ビット = 窓の中の位置を A に */
static void emit_fadr_offset(agc_cg_t *c) {
    emit(c, OP_CA(R_FADR));
    emit_fixup(c, 070000u, const_lbl_w15(c, AGC_OFFSET_BITS));
}

/* バンクをまたぐための部品（固定の領域に置く） */
static void emit_far_helpers(agc_cg_t *c) {
    if (c->need_far_ld) {
        /* far_ld: A = 番地 -> A = その語。使うのは R_FPTR と R_FSV と Q だけ */
        int l_near = new_lbl(c);
        bind_lbl(c, c->lbl_far_ld);
        emit_ts(c, R_FPTR);
        emit_fixup(c, 070000u, const_lbl_w15(c, AGC_BANK_BITS));
        emit(c, OP_EXTEND);
        emit_fixup(c, 010000u, l_near);
        emit(c, OP_XCH(AGC_REG_FB));
        emit_ts(c, R_FSV);
        emit(c, OP_CA(R_FPTR));
        emit_fixup(c, 070000u, const_lbl_w15(c, AGC_OFFSET_BITS));
        emit(c, OP_INDEX(AGC_REG_A));
        emit(c, OP_CA(AGC_BANK_WINDOW));
        emit(c, OP_XCH(R_FSV));
        emit_ts(c, AGC_REG_FB);
        emit(c, OP_CA(R_FSV));
        emit(c, OP_RETURN);
        bind_lbl(c, l_near);
        emit(c, OP_INDEX(R_FPTR));
        emit(c, OP_CA(0000u));
        emit(c, OP_RETURN);
    }

    /* farcall: 呼び手の次の語が FCADR。戻り先とバンクをスタックに控えて呼ぶ。
     * farcall_ind は R_FADR に FCADR を入れて呼ぶ形（関数へのポインタ） */
    int l_set = new_lbl(c);
    const int n_feb = c->use_super ? (c->ext ? 4 : 1) : 0;
    for (int k = 0; k < n_feb; k++) {
        bind_lbl(c, c->lbl_farcall_s[k]);
        emit(c, OP_INDEX(AGC_REG_Q));
        emit(c, OP_CA(0000u));
        emit_ts(c, R_FADR);
        emit(c, OP_INCR(AGC_REG_Q));
        emit_fixup(c, 030000u, const_lbl_w15(c, (uint16_t)(AGC_SUPER_BIT + ((unsigned)k << 4))));
        emit_fixup(c, 010000u, l_set);
    }
    bind_lbl(c, c->lbl_farcall);
    emit(c, OP_INDEX(AGC_REG_Q));
    emit(c, OP_CA(0000u));
    emit_ts(c, R_FADR);
    emit(c, OP_INCR(AGC_REG_Q));
    bind_lbl(c, c->lbl_farcall_ind);
    if (c->use_super) emit(c, OP_CA(AGC_REG_ZERO));
    bind_lbl(c, l_set);
    if (c->use_super) emit_ts(c, R_FSW);
    emit(c, OP_CA(R_SP));
    emit_fixup(c, 060000u, const_lbl(c, -2));
    emit_ts(c, R_SP);
    emit(c, OP_CA(AGC_REG_Q));
    emit(c, OP_INDEX(R_SP));
    emit(c, OP_TS(2u));
    emit_get_bank(c);
    emit(c, OP_INDEX(R_SP));
    emit(c, OP_TS(1u));
    if (c->use_super) {
        emit(c, OP_CA(R_FSW));
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_SUPERBNK));
    }
    emit(c, OP_CA(R_FADR));
    emit_ts(c, AGC_REG_FB);
    emit_fadr_offset(c);
    emit(c, OP_INDEX(AGC_REG_A));
    emit(c, OP_TC(AGC_BANK_WINDOW));
    emit_ts(c, R_FSV); /* 戻り値 */
    emit(c, OP_INDEX(R_SP));
    emit(c, OP_CA(1u));
    emit_set_bank(c);
    emit(c, OP_INDEX(R_SP));
    emit(c, OP_CA(2u));
    emit_ts(c, AGC_REG_Q);
    emit(c, OP_CA(R_SP));
    emit_fixup(c, 060000u, const_lbl(c, 2));
    emit_ts(c, R_SP);
    emit(c, OP_CA(R_FSV));
    emit(c, OP_RETURN);

    /* farjmp: 呼び手の次の語が飛び先の FCADR。A は保つ（戻り値を持って飛ぶ）。
     * FCADR は呼び手のバンクにあるので、CH 7 を替える前に読む */
    int l_jset = new_lbl(c);
    for (int k = 0; k < n_feb; k++) {
        bind_lbl(c, c->lbl_farjmp_s[k]);
        emit(c, OP_XCH(R_FSV));
        emit_fixup(c, 030000u, const_lbl_w15(c, (uint16_t)(AGC_SUPER_BIT + ((unsigned)k << 4))));
        emit_fixup(c, 010000u, l_jset);
    }
    bind_lbl(c, c->lbl_farjmp);
    emit(c, OP_XCH(R_FSV));
    if (c->use_super) {
        emit(c, OP_CA(AGC_REG_ZERO));
        bind_lbl(c, l_jset);
        emit_ts(c, R_FSW);
    }
    emit(c, OP_INDEX(AGC_REG_Q));
    emit(c, OP_CA(0000u));
    emit_ts(c, R_FADR);
    if (c->use_super) {
        emit(c, OP_CA(R_FSW));
        emit(c, OP_EXTEND);
        emit(c, EXT_WRITE(AGC_CH_SUPERBNK));
        emit(c, OP_CA(R_FADR));
    }
    emit_ts(c, AGC_REG_FB);
    emit_fadr_offset(c);
    emit_ts(c, R_FADR);
    emit(c, OP_CA(R_FSV));
    emit(c, OP_INDEX(R_FADR));
    emit(c, OP_TCF(AGC_BANK_WINDOW));
}

/* 大きい塊から順に、入る最初のバンクへ置く。置けなければ偽 */
static bool rom_place(agc_cg_t *c, uint32_t fixed_words) {
    c->low_full = false;
    static const uint8_t k_order[4] = { 2u, 3u, 0u, 1u };
    uint16_t used[AGC_X_ROM_BANKS] = { 0 };
    int n_banks = c->use_super ? (int)rom_max_banks(c) : 32;
    used[0] = 1u; /* FCADR 0 は NULL と同じになるので空けておく */
    used[2] = (uint16_t)(fixed_words < AGC_BANK_WORDS ? fixed_words : AGC_BANK_WORDS);
    used[3] = (uint16_t)(fixed_words > AGC_BANK_WORDS ? fixed_words - AGC_BANK_WORDS : 0u);

    for (int i = 0; i < c->n_lbls; i++) {
        if (c->lbls[i].addr_taken && c->lbls[i].pos >= 0)
            c->chunks[c->lbls[i].chunk].no_super = true;
    }
    int *ord = (int *)malloc((size_t)(c->n_chunks > 0 ? c->n_chunks : 1) * sizeof(int));
    if (!ord) { cg_err(c, 0, "out of memory"); return false; }
    int n = 0;
    for (int i = 0; i < c->n_chunks; i++) {
        if (c->chunks[i].kind != AGC_CHUNK_FIXED) ord[n++] = i;
    }
    /* 置き場の限られるもの（データ・番地を取る関数）を先に、その中で大きい順 */
    for (int gap = n / 2; gap > 0; gap /= 2) {
        for (int i = gap; i < n; i++) {
            int t = ord[i], j = i;
            const agc_chunk_t *a = &c->chunks[t];
            uint32_t ka = (a->no_super ? 4096u : 0u) + (a->kind == AGC_CHUNK_DATA ? 8192u : 0u) + a->len;
            for (; j >= gap; j -= gap) {
                const agc_chunk_t *b = &c->chunks[ord[j - gap]];
                uint32_t kb = (b->no_super ? 4096u : 0u) + (b->kind == AGC_CHUNK_DATA ? 8192u : 0u) + b->len;
                if (kb > ka || (kb == ka && ord[j - gap] < t)) break;
                ord[j] = ord[j - gap];
            }
            ord[j] = t;
        }
    }
    bool ok = true;
    for (int i = 0; i < n && ok; i++) {
        agc_chunk_t *ch = &c->chunks[ord[i]];
        ch->bank = -1;
        for (int k = 0; k < n_banks && ch->bank < 0; k++) {
            int b = k < 4 ? k_order[k] : k;
            uint32_t cap = AGC_BANK_WORDS;
            if (ch->kind == AGC_CHUNK_DATA) {
                if (b == 0 || b >= 32) continue;
                /* FEB で読み替わるバンクは、いつでも読めるとは限らない */
                if (c->use_super && b >= 030 && b <= (c->ext ? 037 : 033)) continue;
                /* 終わりの次を指すポインタが 040000・0 をまたがないように 1 語空ける */
                if (b == 017 || b == 037) cap--;
            } else if (ch->no_super && b >= 32) {
                continue;
            }
            if (used[b] + ch->len > cap) continue;
            ch->bank = (int16_t)b;
            ch->off = used[b];
            used[b] = (uint16_t)(used[b] + ch->len);
        }
        if (ch->bank < 0) {
            ok = false;
            c->low_full = ch->kind == AGC_CHUNK_DATA || ch->no_super;
        }
    }
    free(ord);
    return ok;
}

/* 固定の領域の塊（起動のコードと部品）を 04000 から並べる。語数を返す */
static uint32_t rom_place_fixed(agc_cg_t *c) {
    uint32_t at = 0;
    for (int i = 0; i < c->n_chunks; i++) {
        agc_chunk_t *ch = &c->chunks[i];
        if (ch->kind != AGC_CHUNK_FIXED) continue;
        ch->bank = (int16_t)(2u + at / AGC_BANK_WORDS);
        ch->off = (uint16_t)(at % AGC_BANK_WORDS);
        at += ch->len;
    }
    return at;
}

/* rom[] の中の位置 -> バンクと位置（固定の塊は 2 と 3 をまたいでよい） */
static uint32_t rom_flat_pos(const agc_cg_t *c, int chunk, uint32_t pos) {
    const agc_chunk_t *ch = &c->chunks[chunk];
    return (uint32_t)ch->bank * AGC_BANK_WORDS + ch->off + (pos - ch->start);
}

/* 命令に書く 12 ビットの番地 */
static uint16_t rom_addr12(uint32_t flat) {
    uint32_t bank = flat / AGC_BANK_WORDS, off = flat % AGC_BANK_WORDS;
    return (uint16_t)((bank == 2u || bank == 3u) ? flat : AGC_BANK_WINDOW + off);
}

static bool rom_is_fixed(uint32_t flat) {
    return flat >= 2u * AGC_BANK_WORDS && flat < 4u * AGC_BANK_WORDS;
}

/* ラベルをすべて番地に直す */
static bool rom_resolve(agc_cg_t *c) {
    for (int i = 0; i < c->n_fixups; i++) {
        const agc_fixup_t *f = &c->fixups[i];
        const agc_lbl_t *l = &c->lbls[f->lbl];
        if (l->pos < 0) {
            cg_err(c, 0, "unresolved internal label %d", f->lbl);
            return false;
        }
        uint32_t here = rom_flat_pos(c, f->chunk, f->rom_idx);
        uint32_t to = rom_flat_pos(c, l->chunk, (uint32_t)l->pos);
        bool super = to >= 32u * AGC_BANK_WORDS;
        const uint32_t feb = super ? (to / AGC_BANK_WORDS - 32u) / 8u : 0u;
        uint16_t fcadr = (uint16_t)(super ? to - 8u * (feb + 1u) * AGC_BANK_WORDS : to);
        bool reach = rom_is_fixed(to) || here / AGC_BANK_WORDS == to / AGC_BANK_WORDS;
        uint16_t *w = &c->rom[f->rom_idx];
        if (f->base_op == AGC_FIX_WORD || f->base_op == AGC_FIX_XLO || f->base_op == AGC_FIX_XHI) {
            if (super) { cg_err(c, 0, "internal: address of superbank label %d", f->lbl); return false; }
            if (f->base_op == AGC_FIX_WORD) w[0] = fcadr;
            else if (f->base_op == AGC_FIX_XLO) w[0] = (uint16_t)(w[0] + (fcadr & 037777u));
            else w[0] = (uint16_t)(4u + (fcadr >> 14));
        } else if (f->base_op == AGC_FIX_FARCALL) {
            if (reach && !l->split) {
                w[0] = OP_TC(rom_addr12(to));
                w[1] = OP_TCF(rom_addr12(here + 2u));
            } else {
                int h = super ? c->lbl_farcall_s[feb] : c->lbl_farcall;
                w[0] = OP_TC(rom_addr12(rom_flat_pos(c, c->lbls[h].chunk, (uint32_t)c->lbls[h].pos)));
                w[1] = fcadr;
            }
        } else if (f->base_op == AGC_FIX_FARJMP) {
            if (reach) {
                w[0] = OP_TCF(rom_addr12(to));
                w[1] = 0u;
            } else {
                int h = super ? c->lbl_farjmp_s[feb] : c->lbl_farjmp;
                w[0] = OP_TC(rom_addr12(rom_flat_pos(c, c->lbls[h].chunk, (uint32_t)c->lbls[h].pos)));
                w[1] = fcadr;
            }
        } else {
            if (!reach) {
                cg_err(c, 0, "internal: label %d is in another ROM bank", f->lbl);
                return false;
            }
            w[0] = (uint16_t)(f->base_op | rom_addr12(to));
        }
    }
    return true;
}

/* 書き出す順（2, 3, 0, 1, 4..35）の何番目か <-> バンク */
static uint32_t rom_slot_bank(uint32_t slot) {
    static const uint8_t k_first[4] = { 2u, 3u, 0u, 1u };
    return slot < 4u ? k_first[slot] : slot;
}

/* 塊を実機の並びの像にする。img は最後に使った語まで */
static bool rom_build_image(agc_cg_t *c) {
    c->img = (uint16_t *)calloc((size_t)rom_max_banks(c) * AGC_BANK_WORDS, sizeof(uint16_t));
    if (!c->img) { cg_err(c, 0, "out of memory"); return false; }
    c->img_words = 0;
    for (int i = 0; i < c->n_chunks; i++) {
        const agc_chunk_t *ch = &c->chunks[i];
        c->rom_used += ch->len;
        for (uint32_t k = 0; k < ch->len; k++) {
            uint32_t flat = rom_flat_pos(c, i, ch->start + k);
            uint32_t bank = flat / AGC_BANK_WORDS;
            uint32_t slot = bank < 4u ? (bank ^ 2u) : bank;
            uint32_t at = slot * AGC_BANK_WORDS + flat % AGC_BANK_WORDS;
            c->img[at] = c->rom[ch->start + k];
            if (at + 1u > c->img_words) c->img_words = at + 1u;
        }
    }
    return true;
}
