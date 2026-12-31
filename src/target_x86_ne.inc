// target_x86_ne.inc — 16-bit Windows 3.x NE (New Executable) .EXE / .DLL writer
// MIT License

typedef struct {
    uint8_t src_type; // 2=SELECTOR16, 3=POINTER32, 5=OFFSET16
    uint8_t flags;    // 0=INTERNALREF, 1=IMPORTORDINAL, 2=IMPORTNAME (|4 ADDITIVE)
    uint16_t src_off;
    uint16_t target1; // internal: 1-based seg; import: 1-based mod index
    uint16_t target2; // internal: offset; import ordinal: ord; import name: name_off
} x86_ne_reloc_t;

typedef struct {
    x86_ne_reloc_t *items;
    int n, cap;
} x86_ne_relvec_t;

static void ne_relvec_push(x86_ne_relvec_t *v, uint8_t src_type, uint8_t flags,
                           uint16_t src_off, uint16_t t1, uint16_t t2) {
    if (v->n >= v->cap) {
        int nc = v->cap ? v->cap * 2 : 32;
        x86_ne_reloc_t *na = (x86_ne_reloc_t *)realloc(v->items, (size_t)nc * sizeof(*na));
        if (!na) return;
        v->items = na;
        v->cap = nc;
    }
    v->items[v->n].src_type = src_type;
    v->items[v->n].flags = flags;
    v->items[v->n].src_off = src_off;
    v->items[v->n].target1 = t1;
    v->items[v->n].target2 = t2;
    v->n++;
}

static uint16_t ne_intern_mod(const char ***mods, int *n_mods, int *cap_mods, const char *name) {
    for (int i = 0; i < *n_mods; i++) {
        if (eq_ci((*mods)[i], name)) return (uint16_t)(i + 1); // 1-based
    }
    if (*n_mods >= *cap_mods) {
        int nc = *cap_mods ? *cap_mods * 2 : 8;
        const char **na = (const char **)realloc(*mods, (size_t)nc * sizeof(char *));
        if (!na) return 0;
        *mods = na;
        *cap_mods = nc;
    }
    (*mods)[*n_mods] = name;
    (*n_mods)++;
    return (uint16_t)(*n_mods);
}

static void ne_extract_modname(const char *path, char out[9]) {
    const char *base = path ? path : "APP";
    for (const char *p = base; *p; p++)
        if (*p == '/' || *p == '\\' || *p == ':') base = p + 1;
    int n = 0;
    for (const char *p = base; *p && *p != '.' && n < 8; p++) {
        char ch = *p;
        if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
        if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_')
            out[n++] = ch;
    }
    if (n == 0) { memcpy(out, "APP", 4); return; }
    out[n] = '\0';
}

static bool x86_emit_ne_exe(x86_ctx_t *c, const sgcc_unit_t *unit, const char *out_path) {
    sgcc_diag_t *diag = c->diag;

    uint32_t cseg_limit = 0xD000u;
    uint32_t dseg_limit = 0xE000u;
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

    // Detect entry point: WinMain > main > LibMain (DLL)
    sgcc_obj_t *fn_winmain = x86_find_defined_func(unit, "WinMain");
    sgcc_obj_t *fn_main    = x86_find_defined_func(unit, "main");
    sgcc_obj_t *fn_libmain = x86_find_defined_func(unit, "LibMain");
    sgcc_obj_t *fn_wep     = x86_find_defined_func(unit, "WEP");
    bool is_dll = (!fn_winmain && !fn_main && fn_libmain != NULL);
    if (!fn_winmain && !fn_main && !fn_libmain) {
        sgcc_error(diag, NULL, 0, "x86-ne: none of WinMain(), main(), or LibMain() is defined");
        return false;
    }

    // ---- 1. CSEG[0]: Win16 NE startup + dynamic runtime ----
    if (x86_cseg_new(c) < 0) { sgcc_error(diag, NULL, 0, "x86-ne: out of memory"); return false; }

    if (is_dll) {
        // DLL LibEntry: DI=hModule, DS=wDataSeg, CX=cbHeap, ES:SI=lpszCmdLine
        // Call LibMain(hModule, wDataSeg, cbHeap, lpszCmdLine) -> AX (1=ok)
        bool lm_pas = (fn_libmain->win16_flags & SGCC_W16_PASCAL) ||
                      (fn_libmain->ty && fn_libmain->ty->is_pascal);
        bool lm_far = c->far_code || lm_pas;
        if (lm_pas) {
            xb_push_reg(&c->code, R_DI); // hModule
            xb8(&c->code, 0x1Eu);        // PUSH DS (wDataSeg)
            xb_push_reg(&c->code, R_CX); // cbHeap
            if (c->far_data) xb8(&c->code, 0x06u); // PUSH ES
            xb_push_reg(&c->code, R_SI); // off(lpszCmdLine)
        } else {
            if (c->far_data) xb8(&c->code, 0x06u);
            xb_push_reg(&c->code, R_SI);
            xb_push_reg(&c->code, R_CX);
            xb8(&c->code, 0x1Eu);
            xb_push_reg(&c->code, R_DI);
        }
        if (lm_far) {
            uint32_t co = c->code.len;
            xb8(&c->code, 0x9Au); xb16(&c->code, 0xFFFFu); xb16(&c->code, 0);
            add_fix(c, co, X86_FIX_FAR_CALL, false, "LibMain", 0);
        } else {
            uint32_t co = xb_call_placeholder(&c->code);
            add_fix(c, co, X86_FIX_REL16, false, "LibMain", 0);
        }
        if (!lm_pas) xb_add_sp_imm16(&c->code, c->far_data ? 10u : 8u);
        xb8(&c->code, 0xCBu); // RETF
    } else {
        // Win16 EXE startup: DS=SS=DGROUP on entry from Windows loader
        // 1. InitTask() -> KERNEL.91 (returns AX!=0, DI=hInst, SI=hPrev, ES:BX=cmdLine, DX=nCmdShow, CX=stackTop)
        ne_emit_import_call(c, "KERNEL", 91);
        xb_alu_rr(&c->code, 0x09u, R_AX, R_AX);
        uint32_t jz_fail1 = xb_jcc_placeholder(&c->code, 4);
        // Save hInst, hPrev, ES:BX (cmdLine), nCmdShow
        xb_push_reg(&c->code, R_DI); // [BP+8] hInstance
        xb_push_reg(&c->code, R_SI); // [BP+6] hPrevInstance
        xb8(&c->code, 0x06u);        // [BP+4] seg(lpszCmdLine)
        xb_push_reg(&c->code, R_BX); // [BP+2] off(lpszCmdLine)
        xb_push_reg(&c->code, R_DX); // [BP+0] nCmdShow
        // 2. WaitEvent(0) -> KERNEL.30
        xb_alu_rr(&c->code, 0x31u, R_AX, R_AX);
        xb_push_reg(&c->code, R_AX);
        ne_emit_import_call(c, "KERNEL", 30);
        // 3. InitApp(hInstance) -> USER.5
        xb_mov_rr(&c->code, R_BP, R_SP);
        xb8(&c->code, 0xFFu); xb8(&c->code, 0x76u); xb8(&c->code, 8); // PUSH word [BP+8] (hInstance)
        ne_emit_import_call(c, "USER", 5);
        xb_alu_rr(&c->code, 0x09u, R_AX, R_AX);
        uint32_t jz_fail2 = xb_jcc_placeholder(&c->code, 4);
        if (x86_fpu_on(c)) {
            xb8(&c->code, 0xDBu); xb8(&c->code, 0xE3u); // FNINIT
        }

        if (fn_winmain) {
            bool wm_pas = (fn_winmain->win16_flags & SGCC_W16_PASCAL) ||
                          (fn_winmain->ty && fn_winmain->ty->is_pascal);
            bool wm_far = c->far_code || wm_pas;
            xb_mov_rr(&c->code, R_BP, R_SP);
            if (wm_pas) {
                // Push left-to-right: hInst, hPrev, lpCmdLine (2B or 4B), nCmdShow
                xb8(&c->code, 0xFFu); xb8(&c->code, 0x76u); xb8(&c->code, 8); // hInst
                xb8(&c->code, 0xFFu); xb8(&c->code, 0x76u); xb8(&c->code, 6); // hPrev
                if (c->far_data) {
                    xb8(&c->code, 0xFFu); xb8(&c->code, 0x76u); xb8(&c->code, 4); // seg(cmd)
                }
                xb8(&c->code, 0xFFu); xb8(&c->code, 0x76u); xb8(&c->code, 2); // off(cmd)
                xb8(&c->code, 0xFFu); xb8(&c->code, 0x76u); xb8(&c->code, 0); // nCmdShow
            } else {
                // Push right-to-left: nCmdShow, lpCmdLine, hPrev, hInst
                xb8(&c->code, 0xFFu); xb8(&c->code, 0x76u); xb8(&c->code, 0);
                if (c->far_data) {
                    xb8(&c->code, 0xFFu); xb8(&c->code, 0x76u); xb8(&c->code, 4);
                }
                xb8(&c->code, 0xFFu); xb8(&c->code, 0x76u); xb8(&c->code, 2);
                xb8(&c->code, 0xFFu); xb8(&c->code, 0x76u); xb8(&c->code, 6);
                xb8(&c->code, 0xFFu); xb8(&c->code, 0x76u); xb8(&c->code, 8);
            }
            if (wm_far) {
                uint32_t co = c->code.len;
                xb8(&c->code, 0x9Au); xb16(&c->code, 0xFFFFu); xb16(&c->code, 0);
                add_fix(c, co, X86_FIX_FAR_CALL, false, "WinMain", 0);
            } else {
                uint32_t co = xb_call_placeholder(&c->code);
                add_fix(c, co, X86_FIX_REL16, false, "WinMain", 0);
            }
            if (!wm_pas) xb_add_sp_imm16(&c->code, c->far_data ? 10u : 8u);
            xb_add_sp_imm16(&c->code, 10u); // discard saved regs
        } else {
            // Call main(argc=0, argv=NULL)
            xb_add_sp_imm16(&c->code, 10u);
            uint32_t mab = x86_main_arg_bytes(c, unit);
            if (mab > 0) {
                xb_alu_rr(&c->code, 0x31u, R_AX, R_AX);
                for (uint32_t w = 0; w < mab / 2u; w++) xb_push_reg(&c->code, R_AX);
            }
            emit_call_sym(c, "main");
            if (mab > 0) xb_add_sp_imm16(&c->code, (uint16_t)mab);
        }
        // Exit with AL = return value
        xb8(&c->code, 0xB4u); xb8(&c->code, 0x4Cu); // MOV AH, 4Ch
        xb8(&c->code, 0xCDu); xb8(&c->code, 0x21u); // INT 21h
        uint32_t lbl_fail = c->code.len;
        xb_patch_jcc16(&c->code, jz_fail1, lbl_fail);
        xb_patch_jcc16(&c->code, jz_fail2, lbl_fail);
        xb_mov_reg_imm16(&c->code, R_AX, 0x4C01u);
        xb8(&c->code, 0xCDu); xb8(&c->code, 0x21u);
    }

    // Dynamic runtime in CSEG[0] (NE-aware: protected-mode safe pointers & GlobalAlloc/LocalAlloc heap)
    x86_emit_dyn_runtime(c);

    // Default WEP stub for DLL if user did not define one
    uint32_t auto_wep_off = 0;
    if (is_dll && !fn_wep) {
        auto_wep_off = c->code.len;
        xb_mov_reg_imm16(&c->code, R_AX, 1u); // return 1
        xb8(&c->code, 0xCAu); xb16(&c->code, 2u); // RETF 2
    }

    // ---- 2. Emit reachable user functions ----
    x86_reach_t reach;
    x86_build_reach(unit, &reach, false);
    for (sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (!g->is_func || !g->is_defined) continue;
        if (!x86_reach_has(&reach, g->name)) continue;
        if (c->far_code && c->code.len >= cseg_limit) {
            if (x86_cseg_new(c) < 0) {
                free(reach.names);
                sgcc_error(diag, NULL, 0, "x86-ne: out of memory");
                return false;
            }
        }
        uint32_t foff = c->code.len;
        int fseg = c->cur_cseg;
        x86_emit_function(c, g);
        if (c->code.len > 0xFFFFu) {
            free(reach.names);
            sgcc_error(diag, NULL, 0, "x86-ne: code segment %d overflows 64KB", fseg);
            return false;
        }
        x86_msym_add(c, g->name, fseg, (uint16_t)(fseg + 1), (uint16_t)foff, true);
        sgcc_fn_emitted(unit, g);
    }
    free(reach.names);
    if (diag->has_error) return false;

    // Medium model thunks in CSEG[0]
    if (c->model == X86_MODEL_MEDIUM) {
        x86_cseg_switch(c, 0);
        for (int i = 0; i < c->n_msyms; i++) {
            if (!c->msyms[i].is_func) continue;
            if (c->msyms[i].seg_idx == 0) {
                c->msyms[i].thunk_off = c->msyms[i].off;
            } else {
                uint32_t toff = c->code.len;
                c->msyms[i].thunk_off = (uint16_t)toff;
                xb8(&c->code, 0xEAu); // JMP FAR off16:seg16
                xb16(&c->code, 0xFFFFu);
                xb16(&c->code, 0x0000u);
                add_fix_seg(c, toff, X86_FIX_FAR_CALL, false, 0, c->msyms[i].name, 0);
            }
        }
    }
    c->csegs[c->cur_cseg].buf = c->code;

    // ---- 3. Build DGROUP (dsegs[0]) and additional data segments ----
    // Segment numbering in NE (1-based):
    //   1 .. n_csegs               : CODE segments
    //   n_csegs + 1                : DGROUP (dsegs[0], autodata)
    //   n_csegs + 2 .. total_segs  : additional DATA segments (far_data only)
    const uint16_t dgroup_segno = (uint16_t)(c->n_csegs + 1);
    if (x86_dseg_new(c) < 0) { sgcc_error(diag, NULL, 0, "x86-ne: out of memory"); return false; }
    // First 16 bytes of DGROUP reserved by Windows 3.x (LocalHeap/Task header area + NULL guard)
    for (uint32_t k = 0; k < 16u; k++) xb8(&c->dsegs[0].buf, 0);

    // fpdata in DGROUP
    xb_align2(&c->dsegs[0].buf);
    c->fp_base_addr = c->dsegs[0].buf.len;
    for (uint32_t k = 0; k < c->fpdata.len; k++) xb8(&c->dsegs[0].buf, c->fpdata.data[k]);

    // Built-in zero-initialized runtime vars in DGROUP
    xb_align2(&c->dsegs[0].buf);
    int pbytes = c->far_data ? 4 : 2;
    c->addr_stdin   = c->dsegs[0].buf.len; for (int k = 0; k < pbytes; k++) xb8(&c->dsegs[0].buf, 0);
    c->addr_stdout  = c->dsegs[0].buf.len; for (int k = 0; k < pbytes; k++) xb8(&c->dsegs[0].buf, 0);
    c->addr_stderr  = c->dsegs[0].buf.len; for (int k = 0; k < pbytes; k++) xb8(&c->dsegs[0].buf, 0);
    c->addr_errno   = c->dsegs[0].buf.len; for (int k = 0; k < 2; k++) xb8(&c->dsegs[0].buf, 0);
    c->addr_sig_tbl = c->dsegs[0].buf.len; for (int k = 0; k < 16 * pbytes; k++) xb8(&c->dsegs[0].buf, 0);

    int cur_dseg = 0;
    for (sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (g->is_func || !g->has_init || g->is_extern) continue;
        uint32_t al = (g->ty->align > 0) ? (uint32_t)g->ty->align : 1u;
        if (al > 2u) al = 2u;
        uint32_t gsz = (uint32_t)(g->init_len > 0 ? g->init_len : 1);
        if (gsz > 0xFFF0u) {
            sgcc_error(diag, NULL, 0, "x86-ne: object '%s' (%lu bytes) exceeds 64KB NE segment limit",
                       g->name, (unsigned long)gsz);
            return false;
        }
        if (c->far_data) {
            uint32_t next_off = align_up(c->dsegs[cur_dseg].buf.len, al);
            if ((c->dsegs[cur_dseg].buf.len > 0 && next_off >= dseg_limit) ||
                next_off + gsz > 0xFFF0u) {
                cur_dseg = x86_dseg_new(c);
                if (cur_dseg < 0) { sgcc_error(diag, NULL, 0, "x86-ne: out of memory"); return false; }
            }
        }
        xbuf_t *db = &c->dsegs[cur_dseg].buf;
        uint32_t doff = align_up(db->len, al);
        while (db->len < doff) xb8(db, 0);
        xb_reserve(db, gsz);
        if (g->init_data && gsz > 0) {
            memcpy(db->data + db->len, g->init_data, (size_t)gsz);
            db->len += gsz;
        } else {
            for (uint32_t k = 0; k < gsz; k++) xb8(db, 0);
        }
        uint16_t segno = (uint16_t)(dgroup_segno + cur_dseg);
        x86_msym_add(c, g->name, cur_dseg, segno, (uint16_t)doff, false);
        for (const sgcc_greloc_t *gr = g->init_relocs; gr; gr = gr->next) {
            x86_fix_kind_t fk = c->far_data ? X86_FIX_FAR_PTR : X86_FIX_ABS16;
            add_fix_seg(c, doff + (uint32_t)gr->offset, fk, true,
                        cur_dseg, gr->sym_name, (int32_t)gr->addend);
        }
    }

    // Track alloc size per data segment (file size + BSS zero-filled by Windows NE loader!)
    uint32_t *dseg_alloc = (uint32_t *)calloc((size_t)(c->n_dsegs + 32), sizeof(uint32_t));
    int dseg_alloc_cap = c->n_dsegs + 32;
    for (int i = 0; i < c->n_dsegs; i++) dseg_alloc[i] = c->dsegs[i].buf.len;

    // Place BSS variables: in NE, any byte between cb_file and cb_alloc is zeroed by Windows loader!
    int cur_bseg = c->far_data ? (c->n_dsegs - 1) : 0;
    for (sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (g->is_func || g->has_init || g->is_extern) continue;
        uint32_t al = (g->ty->align > 0) ? (uint32_t)g->ty->align : 1u;
        if (al > 2u) al = 2u;
        uint32_t sz = (g->ty->size > 0) ? (uint32_t)g->ty->size : 1u;
        if (sz > 0xFFF0u) {
            free(dseg_alloc);
            sgcc_error(diag, NULL, 0, "x86-ne: BSS object '%s' (%lu bytes) exceeds 64KB NE segment limit",
                       g->name, (unsigned long)sz);
            return false;
        }
        uint32_t boff = align_up(dseg_alloc[cur_bseg], al);
        // Keep DGROUP under 48KB so heap + stack fit comfortably
        uint32_t lim = (cur_bseg == 0) ? 0xB000u : 0xFFF0u;
        if (c->far_data && ((boff >= dseg_limit && dseg_alloc[cur_bseg] > 0) || boff + sz > lim)) {
            cur_bseg = x86_dseg_new(c);
            if (cur_bseg < 0) { free(dseg_alloc); sgcc_error(diag, NULL, 0, "x86-ne: out of memory"); return false; }
            if (cur_bseg >= dseg_alloc_cap) {
                int nc = dseg_alloc_cap * 2;
                uint32_t *na = (uint32_t *)realloc(dseg_alloc, (size_t)nc * sizeof(uint32_t));
                if (!na) { free(dseg_alloc); sgcc_error(diag, NULL, 0, "x86-ne: out of memory"); return false; }
                memset(na + dseg_alloc_cap, 0, (size_t)(nc - dseg_alloc_cap) * sizeof(uint32_t));
                dseg_alloc = na;
                dseg_alloc_cap = nc;
            }
            dseg_alloc[cur_bseg] = 0;
            boff = 0;
        }
        if (!c->far_data && boff + sz > 0xC000u) {
            free(dseg_alloc);
            sgcc_error(diag, NULL, 0, "x86-ne: DGROUP data+BSS exceeds 48KB limit (use --model=large)");
            return false;
        }
        uint16_t segno = (uint16_t)(dgroup_segno + cur_bseg);
        x86_msym_add(c, g->name, cur_bseg, segno, (uint16_t)boff, false);
        dseg_alloc[cur_bseg] = boff + sz;
    }
    for (int i = 0; i < c->n_dsegs; i++) {
        c->dsegs[i].para = (uint16_t)(dgroup_segno + i);
        dseg_alloc[i] = align_up(dseg_alloc[i], 2u);
    }
    c->addr_image_end = dseg_alloc[0];

    const int total_segs = c->n_csegs + c->n_dsegs;
    x86_ne_relvec_t *seg_rels = (x86_ne_relvec_t *)calloc((size_t)total_segs, sizeof(x86_ne_relvec_t));
    const char **imp_mods = NULL;
    int n_imp_mods = 0, cap_imp_mods = 0;

    // ---- 4. Resolve all fixups into NE per-segment relocations ----
    bool ok = true;
    for (x86_fixup_t *f = c->fixups; f && ok; f = f->next) {
        xbuf_t *tb = f->in_data ? &c->dsegs[f->seg_idx].buf : &c->csegs[f->seg_idx].buf;
        int rel_seg_idx = f->in_data ? (c->n_csegs + f->seg_idx) : f->seg_idx;

        if (f->kind == X86_FIX_FPCONST) {
            uint32_t addr = c->fp_base_addr + (uint32_t)f->addend;
            xb_patch16(tb, f->off, (uint16_t)(addr & 0xFFFFu));
            continue;
        }
        if (f->kind == X86_FIX_NE_IMPORT) {
            // f->sym format: "MODULE:ordinal"
            const char *col = strchr(f->sym, ':');
            if (!col || col == f->sym) {
                sgcc_error(diag, NULL, 0, "x86-ne: malformed import '%s'", f->sym);
                ok = false; break;
            }
            size_t ml = (size_t)(col - f->sym);
            char mname[64];
            if (ml >= sizeof mname) ml = sizeof(mname) - 1;
            memcpy(mname, f->sym, ml);
            mname[ml] = '\0';
            uint16_t ord = (uint16_t)strtoul(col + 1, NULL, 10);
            // Persist module string via sgcc_intern-like strdup? We store copy in imp_mods via strdup or static
            // Find or add module name (store permanent pointer in f->sym? Better: match against existing or strdup)
            uint16_t midx = 0;
            for (int mi = 0; mi < n_imp_mods; mi++) {
                if (eq_ci(imp_mods[mi], mname)) { midx = (uint16_t)(mi + 1); break; }
            }
            if (midx == 0) {
                char *dup = (char *)malloc(ml + 1);
                memcpy(dup, mname, ml + 1);
                for (size_t k = 0; k < ml; k++)
                    if (dup[k] >= 'a' && dup[k] <= 'z') dup[k] = (char)(dup[k] - 32);
                midx = ne_intern_mod(&imp_mods, &n_imp_mods, &cap_imp_mods, dup);
            }
            // CALL FAR (9A) at f->off -> patch POINTER32 at f->off + 1 (chain end = 0xFFFF)
            xb_patch16(tb, f->off + 1u, 0xFFFFu);
            xb_patch16(tb, f->off + 3u, 0x0000u);
            ne_relvec_push(&seg_rels[rel_seg_idx], 3u /*POINTER32*/, 1u /*IMPORTORDINAL*/,
                           (uint16_t)(f->off + 1u), midx, ord);
            continue;
        }
        if (f->kind == X86_FIX_SEG16) {
            uint16_t tseg = dgroup_segno;
            if (strcmp(f->sym, "__x86_cseg0") == 0) tseg = 1u;
            else if (strcmp(f->sym, "__x86_dgroup") == 0) tseg = dgroup_segno;
            else {
                uint16_t sp = 0, so = 0;
                if (!x86_mresolve(c, f->sym, &sp, &so, NULL, NULL)) {
                    sgcc_error(diag, NULL, 0, "x86-ne: undefined symbol '%s'", f->sym);
                    ok = false; break;
                }
                tseg = sp;
            }
            xb_patch16(tb, f->off, 0xFFFFu);
            ne_relvec_push(&seg_rels[rel_seg_idx], 2u /*SELECTOR16*/, 0u /*INTERNALREF*/,
                           (uint16_t)f->off, tseg, 0u);
            continue;
        }

        // Check if symbol is a Win16 imported function declared via win16_import
        const sgcc_obj_t *imp_obj = x86_find_global2(unit, f->sym);
        if (imp_obj && (imp_obj->win16_flags & SGCC_W16_IMPORT) && imp_obj->import_mod) {
            uint16_t midx = 0;
            for (int mi = 0; mi < n_imp_mods; mi++) {
                if (eq_ci(imp_mods[mi], imp_obj->import_mod)) { midx = (uint16_t)(mi + 1); break; }
            }
            if (midx == 0) {
                size_t ml = strlen(imp_obj->import_mod);
                char *dup = (char *)malloc(ml + 1);
                memcpy(dup, imp_obj->import_mod, ml + 1);
                for (size_t k = 0; k < ml; k++)
                    if (dup[k] >= 'a' && dup[k] <= 'z') dup[k] = (char)(dup[k] - 32);
                midx = ne_intern_mod(&imp_mods, &n_imp_mods, &cap_imp_mods, dup);
            }
            if (f->kind == X86_FIX_FAR_CALL) {
                xb_patch16(tb, f->off + 1u, 0xFFFFu);
                xb_patch16(tb, f->off + 3u, 0x0000u);
                ne_relvec_push(&seg_rels[rel_seg_idx], 3u, 1u, (uint16_t)(f->off + 1u),
                               midx, imp_obj->import_ord);
            } else if (f->kind == X86_FIX_FAR_PTR) {
                xb_patch16(tb, f->off, 0xFFFFu);
                xb_patch16(tb, f->off + 2u, 0x0000u);
                ne_relvec_push(&seg_rels[rel_seg_idx], 3u, 1u, (uint16_t)f->off,
                               midx, imp_obj->import_ord);
            } else if (f->kind == X86_FIX_LOAD_FAR_PTR) {
                // MOV AX, off16 (+1); MOV DX, seg16 (+4) -> OFFSET16 + SELECTOR16 import relocs
                xb_patch16(tb, f->off + 1u, 0xFFFFu);
                xb_patch16(tb, f->off + 4u, 0xFFFFu);
                ne_relvec_push(&seg_rels[rel_seg_idx], 5u /*OFFSET16*/, 1u,
                               (uint16_t)(f->off + 1u), midx, imp_obj->import_ord);
                ne_relvec_push(&seg_rels[rel_seg_idx], 2u /*SELECTOR16*/, 1u,
                               (uint16_t)(f->off + 4u), midx, imp_obj->import_ord);
            } else {
                sgcc_error(diag, NULL, 0, "x86-ne: cannot take near address of Win16 import '%s'", f->sym);
                ok = false; break;
            }
            continue;
        }

        // Internal symbol resolution (spara is 1-based NE segment number!)
        uint16_t spara = 0, soff = 0, sthunk = 0;
        bool sis_func = false;
        if (!x86_mresolve(c, f->sym, &spara, &soff, &sis_func, &sthunk)) {
            sgcc_error(diag, NULL, 0, "x86-ne: undefined reference to '%s'", f->sym);
            ok = false; break;
        }
        // In NE, CSEG[0] runtime symbols have para=0 from x86_mresolve -> map to 1-based segment 1
        if (spara == 0) spara = 1u;
        uint16_t eff_off = (uint16_t)(soff + (uint16_t)f->addend);

        if (f->kind == X86_FIX_FAR_CALL) {
            xb_patch16(tb, f->off + 1u, 0xFFFFu);
            xb_patch16(tb, f->off + 3u, 0x0000u);
            ne_relvec_push(&seg_rels[rel_seg_idx], 3u /*POINTER32*/, 0u /*INTERNALREF*/,
                           (uint16_t)(f->off + 1u), spara, eff_off);
        } else if (f->kind == X86_FIX_LOAD_FAR_PTR) {
            // MOV AX, off16 (+1); MOV DX, seg16 (+4, NE SELECTOR16 reloc)
            xb_patch16(tb, f->off + 1u, eff_off);
            xb_patch16(tb, f->off + 4u, 0xFFFFu);
            ne_relvec_push(&seg_rels[rel_seg_idx], 2u /*SELECTOR16*/, 0u /*INTERNALREF*/,
                           (uint16_t)(f->off + 4u), spara, 0u);
        } else if (f->kind == X86_FIX_FAR_PTR) {
            // 4-byte far pointer in data: POINTER32 INTERNALREF
            xb_patch16(tb, f->off, 0xFFFFu);
            xb_patch16(tb, f->off + 2u, 0x0000u);
            ne_relvec_push(&seg_rels[rel_seg_idx], 3u /*POINTER32*/, 0u /*INTERNALREF*/,
                           (uint16_t)f->off, spara, eff_off);
        } else if (f->kind == X86_FIX_MED_THUNK) {
            xb_patch16(tb, f->off, sthunk);
        } else if (f->kind == X86_FIX_ABS16) {
            if (c->model == X86_MODEL_MEDIUM && sis_func)
                xb_patch16(tb, f->off, (uint16_t)(sthunk + (uint16_t)f->addend));
            else
                xb_patch16(tb, f->off, eff_off);
        } else { // X86_FIX_REL16
            xb_patch_rel16(tb, f->off, (uint32_t)eff_off);
        }
    }

    if (!ok) {
        for (int i = 0; i < total_segs; i++) free(seg_rels[i].items);
        free(seg_rels);
        for (int i = 0; i < n_imp_mods; i++) free((void *)imp_mods[i]);
        free(imp_mods);
        free(dseg_alloc);
        return false;
    }

    // ---- 5. Collect exported functions for Resident Name Table & Entry Table ----
    typedef struct { const char *name; uint8_t seg1; uint16_t off; uint16_t ord; } ne_exp_t;
    ne_exp_t *exps = NULL;
    int n_exps = 0, cap_exps = 0;
    for (int i = 0; i < c->n_msyms; i++) {
        if (!c->msyms[i].is_func) continue;
        const sgcc_obj_t *fo = x86_find_global2(unit, c->msyms[i].name);
        bool want_exp = fo && (fo->win16_flags & (SGCC_W16_CALLBACK | SGCC_W16_EXPORT));
        if (is_dll && strcmp(c->msyms[i].name, "WEP") == 0) want_exp = true;
        if (!want_exp) continue;
        if (n_exps >= cap_exps) {
            int nc = cap_exps ? cap_exps * 2 : 16;
            exps = (ne_exp_t *)realloc(exps, (size_t)nc * sizeof(*exps));
            cap_exps = nc;
        }
        exps[n_exps].name = c->msyms[i].name;
        exps[n_exps].seg1 = (uint8_t)c->msyms[i].para;
        exps[n_exps].off  = c->msyms[i].off;
        exps[n_exps].ord  = (uint16_t)(n_exps + 1);
        n_exps++;
    }
    if (is_dll && !fn_wep) {
        if (n_exps >= cap_exps) {
            int nc = cap_exps ? cap_exps * 2 : 16;
            exps = (ne_exp_t *)realloc(exps, (size_t)nc * sizeof(*exps));
            cap_exps = nc;
        }
        exps[n_exps].name = "WEP";
        exps[n_exps].seg1 = 1u;
        exps[n_exps].off  = (uint16_t)auto_wep_off;
        exps[n_exps].ord  = (uint16_t)(n_exps + 1);
        n_exps++;
    }

    // ---- 6. Build NE header tables ----
    // 6a. DOS MZ stub (128 bytes = 0x80)
    static const uint8_t k_dos_stub_code[] = {
        0x0Eu,             // PUSH CS
        0x1Fu,             // POP DS
        0xBAu, 0x0Eu, 0x00u, // MOV DX, 000Eh
        0xB4u, 0x09u,      // MOV AH, 09h
        0xCDu, 0x21u,      // INT 21h
        0xB8u, 0x01u, 0x4Cu, // MOV AX, 4C01h
        0xCDu, 0x21u,      // INT 21h
        'T','h','i','s',' ','p','r','o','g','r','a','m',' ',
        'r','e','q','u','i','r','e','s',' ','M','i','c','r','o','s','o','f','t',' ',
        'W','i','n','d','o','w','s','.','\r','\n','$'
    };
    uint8_t stub[128];
    memset(stub, 0, sizeof stub);
    stub[0] = 'M'; stub[1] = 'Z';
    stub[2] = 0x80u; stub[3] = 0x00u; // e_cblp = 128
    stub[4] = 0x01u; stub[5] = 0x00u; // e_cp = 1
    stub[8] = 0x04u; stub[9] = 0x00u; // e_cparhdr = 4 (64B)
    stub[10] = 0x10u;                 // e_minalloc
    stub[12] = 0xFFu; stub[13] = 0xFFu; // e_maxalloc
    stub[16] = 0xB8u;                 // e_sp
    stub[24] = 0x40u; stub[25] = 0x00u; // e_lfarlc = 0x40 (>= 0x40 marks NE/PE!)
    stub[60] = 0x80u; stub[61] = 0x00u; stub[62] = 0x00u; stub[63] = 0x00u; // e_lfanew = 0x80
    memcpy(stub + 64, k_dos_stub_code, sizeof k_dos_stub_code);

    // 6b. Build NE sub-tables (offsets relative to NE header at 0x80)
    const uint16_t off_segtab = 0x40u;
    const uint16_t sz_segtab  = (uint16_t)(total_segs * 8);
    const uint16_t off_rsrctab = (uint16_t)(off_segtab + sz_segtab);
    const uint16_t sz_rsrctab  = 2u; // empty resource table (0x0000)

    xbuf_t restab = {0};
    {
        char modnm[9];
        ne_extract_modname(out_path, modnm);
        uint8_t ml = (uint8_t)strlen(modnm);
        xb8(&restab, ml);
        for (uint8_t k = 0; k < ml; k++) xb8(&restab, (uint8_t)modnm[k]);
        xb16(&restab, 0u); // ordinal 0 = module name
        for (int i = 0; i < n_exps; i++) {
            size_t nl = strlen(exps[i].name);
            if (nl > 127) nl = 127;
            xb8(&restab, (uint8_t)nl);
            for (size_t k = 0; k < nl; k++) {
                char ch = exps[i].name[k];
                if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
                xb8(&restab, (uint8_t)ch);
            }
            xb16(&restab, exps[i].ord);
        }
        xb8(&restab, 0u); // terminator
    }

    xbuf_t imptab = {0};
    xbuf_t modtab = {0};
    xb8(&imptab, 0u); // offset 0 is empty string
    for (int i = 0; i < n_imp_mods; i++) {
        xb16(&modtab, (uint16_t)imptab.len);
        size_t ml = strlen(imp_mods[i]);
        if (ml > 127) ml = 127;
        xb8(&imptab, (uint8_t)ml);
        for (size_t k = 0; k < ml; k++) xb8(&imptab, (uint8_t)imp_mods[i][k]);
    }

    xbuf_t enttab = {0};
    for (int i = 0; i < n_exps; i++) {
        // Fixed-segment bundle of 1 entry: count=1, seg=exps[i].seg1, flags=0x03 (exported+shared), off16
        xb8(&enttab, 1u);
        xb8(&enttab, exps[i].seg1);
        xb8(&enttab, 0x03u);
        xb16(&enttab, exps[i].off);
    }
    xb8(&enttab, 0u); // terminator

    xbuf_t nrestab = {0};
    {
        const char *desc = is_dll ? "sgcc Win16 NE DLL" : "sgcc Win16 NE Application";
        uint8_t dl = (uint8_t)strlen(desc);
        xb8(&nrestab, dl);
        for (uint8_t k = 0; k < dl; k++) xb8(&nrestab, (uint8_t)desc[k]);
        xb16(&nrestab, 0u);
        xb8(&nrestab, 0u);
    }

    const uint16_t off_restab = (uint16_t)(off_rsrctab + sz_rsrctab);
    const uint16_t off_modtab = (uint16_t)(off_restab + restab.len);
    const uint16_t off_imptab = (uint16_t)(off_modtab + modtab.len);
    const uint16_t off_enttab = (uint16_t)(off_imptab + imptab.len);
    const uint32_t abs_nrestab = 0x80u + (uint32_t)off_enttab + enttab.len;
    const uint32_t segs_start = align_up(abs_nrestab + nrestab.len, 16u); // ne_align = 4 (16B)

    // ---- 7. Compute file offsets for all segments & their relocation tables ----
    uint32_t *seg_foff = (uint32_t *)calloc((size_t)total_segs, sizeof(uint32_t));
    uint16_t *seg_fsize = (uint16_t *)calloc((size_t)total_segs, sizeof(uint16_t));
    uint16_t *seg_asize = (uint16_t *)calloc((size_t)total_segs, sizeof(uint16_t));
    uint16_t *seg_flags = (uint16_t *)calloc((size_t)total_segs, sizeof(uint16_t));
    uint32_t fcur = segs_start;

    for (int i = 0; i < total_segs; i++) {
        const bool is_data = (i >= c->n_csegs);
        const xbuf_t *sb = is_data ? &c->dsegs[i - c->n_csegs].buf : &c->csegs[i].buf;
        uint32_t fsz = sb->len;
        uint32_t asz = is_data ? dseg_alloc[i - c->n_csegs] : fsz;
        if (asz < fsz) asz = fsz;
        if (asz == 0) asz = 2u;
        uint16_t fl = (uint16_t)((is_data ? 0x0001u : 0x0000u) | 0x0010u /*MOVEABLE*/ | 0x0040u /*PRELOAD*/);
        if (seg_rels[i].n > 0) fl |= 0x0100u; /*RELOCINFO*/
        seg_flags[i] = fl;
        seg_fsize[i] = (uint16_t)(fsz & 0xFFFFu);
        seg_asize[i] = (uint16_t)(asz & 0xFFFFu);
        if (fsz > 0) {
            fcur = align_up(fcur, 16u);
            seg_foff[i] = fcur;
            fcur += fsz;
            if (seg_rels[i].n > 0) fcur += 2u + (uint32_t)seg_rels[i].n * 8u;
        } else {
            seg_foff[i] = 0; // pure-BSS segment (no file data, Windows allocates seg_asize zeroed)
        }
    }

    // ---- 8. Populate 64-byte NE header ----
    uint8_t neh[64];
    memset(neh, 0, sizeof neh);
    neh[0] = 'N'; neh[1] = 'E';
    neh[2] = 5u; neh[3] = 10u; // Linker version 5.10
#define NPUT16(o, v) do { neh[o] = (uint8_t)((v) & 0xFFu); neh[(o)+1] = (uint8_t)(((v) >> 8) & 0xFFu); } while (0)
#define NPUT32(o, v) do { NPUT16(o, (v) & 0xFFFFu); NPUT16((o)+2, ((v) >> 16) & 0xFFFFu); } while (0)
    NPUT16(0x04, off_enttab);
    NPUT16(0x06, enttab.len);
    NPUT16(0x0C, is_dll ? 0x8301u : 0x0302u); // DLL: LIBRARY|WINAPI|SINGLEDATA; EXE: WINAPI|MULTIPLEDATA
    NPUT16(0x0E, dgroup_segno);               // ne_autodata (DGROUP)
    NPUT16(0x10, 4096u);                      // ne_heap (4KB local heap)
    NPUT16(0x12, is_dll ? 0u : 8192u);        // ne_stack (8KB stack in DGROUP)
    NPUT16(0x14, 0x0000u);                    // initial IP = 0
    NPUT16(0x16, 0x0001u);                    // initial CS = segment 1 (CSEG[0])
    NPUT16(0x18, 0x0000u);                    // initial SP = 0 (auto top of stack in DGROUP)
    NPUT16(0x1A, is_dll ? 0u : dgroup_segno); // initial SS = DGROUP
    NPUT16(0x1C, total_segs);                 // ne_cseg
    NPUT16(0x1E, n_imp_mods);                 // ne_cmod
    NPUT16(0x20, nrestab.len);                // ne_cbnrestab
    NPUT16(0x22, off_segtab);                 // ne_segtab
    NPUT16(0x24, off_rsrctab);                // ne_rsrctab
    NPUT16(0x26, off_restab);                 // ne_restab
    NPUT16(0x28, off_modtab);                 // ne_modtab
    NPUT16(0x2A, off_imptab);                 // ne_imptab
    NPUT32(0x2C, abs_nrestab);                // ne_nrestab (absolute file offset!)
    NPUT16(0x30, 0u);                         // ne_cmovent
    NPUT16(0x32, 4u);                         // ne_align = 4 (16-byte sectors)
    NPUT16(0x34, 0u);                         // ne_cres
    neh[0x36] = 2u;                           // ne_exetyp = 2 (Windows)
    neh[0x37] = 0x08u;                        // ne_flagsothers = WIN30 proportional/fast
    NPUT16(0x3E, 0x0300u);                    // ne_expver = Windows 3.00
#undef NPUT16
#undef NPUT32

    // ---- 9. Write complete NE executable to disk ----
    FILE *fp = fopen(out_path, "wb");
    if (!fp) {
        sgcc_error(diag, out_path, 0, "cannot open output file for writing");
        ok = false;
    } else {
        uint8_t zero16[16] = {0};
        uint8_t rsrc_empty[2] = {0, 0};
        ok = (fwrite(stub, 1, sizeof stub, fp) == sizeof stub);
        ok = ok && (fwrite(neh, 1, sizeof neh, fp) == sizeof neh);
        for (int i = 0; ok && i < total_segs; i++) {
            uint8_t se[8];
            uint16_t sec = (uint16_t)(seg_foff[i] >> 4);
            se[0] = (uint8_t)(sec & 0xFFu);        se[1] = (uint8_t)(sec >> 8);
            se[2] = (uint8_t)(seg_fsize[i] & 0xFFu); se[3] = (uint8_t)(seg_fsize[i] >> 8);
            se[4] = (uint8_t)(seg_flags[i] & 0xFFu); se[5] = (uint8_t)(seg_flags[i] >> 8);
            se[6] = (uint8_t)(seg_asize[i] & 0xFFu); se[7] = (uint8_t)(seg_asize[i] >> 8);
            ok = (fwrite(se, 1, 8, fp) == 8);
        }
        ok = ok && (fwrite(rsrc_empty, 1, 2, fp) == 2);
        if (ok && restab.len > 0)  ok = (fwrite(restab.data, 1, restab.len, fp) == restab.len);
        if (ok && modtab.len > 0)  ok = (fwrite(modtab.data, 1, modtab.len, fp) == modtab.len);
        if (ok && imptab.len > 0)  ok = (fwrite(imptab.data, 1, imptab.len, fp) == imptab.len);
        if (ok && enttab.len > 0)  ok = (fwrite(enttab.data, 1, enttab.len, fp) == enttab.len);
        if (ok && nrestab.len > 0) ok = (fwrite(nrestab.data, 1, nrestab.len, fp) == nrestab.len);

        uint32_t pos = abs_nrestab + nrestab.len;
        for (int i = 0; ok && i < total_segs; i++) {
            const bool is_data = (i >= c->n_csegs);
            const xbuf_t *sb = is_data ? &c->dsegs[i - c->n_csegs].buf : &c->csegs[i].buf;
            if (sb->len == 0) continue;
            while (ok && pos < seg_foff[i]) {
                uint32_t pad = seg_foff[i] - pos;
                if (pad > 16u) pad = 16u;
                ok = (fwrite(zero16, 1, pad, fp) == pad);
                pos += pad;
            }
            if (ok) {
                ok = (fwrite(sb->data, 1, sb->len, fp) == sb->len);
                pos += sb->len;
            }
            if (ok && seg_rels[i].n > 0) {
                uint16_t nr = (uint16_t)seg_rels[i].n;
                uint8_t nrb[2] = { (uint8_t)(nr & 0xFFu), (uint8_t)(nr >> 8) };
                ok = (fwrite(nrb, 1, 2, fp) == 2);
                pos += 2;
                for (int r = 0; ok && r < seg_rels[i].n; r++) {
                    const x86_ne_reloc_t *re = &seg_rels[i].items[r];
                    uint8_t rb[8];
                    rb[0] = re->src_type;
                    rb[1] = re->flags;
                    rb[2] = (uint8_t)(re->src_off & 0xFFu); rb[3] = (uint8_t)(re->src_off >> 8);
                    rb[4] = (uint8_t)(re->target1 & 0xFFu); rb[5] = (uint8_t)(re->target1 >> 8);
                    rb[6] = (uint8_t)(re->target2 & 0xFFu); rb[7] = (uint8_t)(re->target2 >> 8);
                    ok = (fwrite(rb, 1, 8, fp) == 8);
                    pos += 8;
                }
            }
        }
        fclose(fp);
    }

    free(restab.data);
    free(modtab.data);
    free(imptab.data);
    free(enttab.data);
    free(nrestab.data);
    free(seg_foff);
    free(seg_fsize);
    free(seg_asize);
    free(seg_flags);
    free(exps);
    for (int i = 0; i < total_segs; i++) free(seg_rels[i].items);
    free(seg_rels);
    for (int i = 0; i < n_imp_mods; i++) free((void *)imp_mods[i]);
    free(imp_mods);
    free(dseg_alloc);
    return ok;
}
