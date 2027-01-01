// target_x86_dynrt.inc — Dynamic 8086 runtime generator for multi-model DOS MZ .EXE
// (medium / compact / large / huge; tiny & small keep static k_x86_rt from target_x86_rt.inc)
// MIT License

typedef struct x86_dyn_rt_sym {
    const char *name;
    uint32_t off; // offset within CSEG[0]
} x86_dyn_rt_sym_t;

static void x86_dyn_rt_add(x86_ctx_t *c, const char *name, uint32_t off) {
    if (c->n_dyn_rt >= c->cap_dyn_rt) {
        int nc = c->cap_dyn_rt ? c->cap_dyn_rt * 2 : 64;
        x86_dyn_rt_sym_t *na = (x86_dyn_rt_sym_t *)realloc(
            c->dyn_rt, (size_t)nc * sizeof(x86_dyn_rt_sym_t));
        if (!na) return;
        c->dyn_rt = na;
        c->cap_dyn_rt = nc;
    }
    x86_dyn_rt_sym_t *arr = (x86_dyn_rt_sym_t *)c->dyn_rt;
    arr[c->n_dyn_rt].name = name;
    arr[c->n_dyn_rt].off = off;
    c->n_dyn_rt++;
}

static bool x86_lookup_dyn_rt(const x86_ctx_t *c, const char *name, uint32_t *off) {
    const x86_dyn_rt_sym_t *arr = (const x86_dyn_rt_sym_t *)c->dyn_rt;
    for (int i = 0; i < c->n_dyn_rt; i++) {
        if (strcmp(arr[i].name, name) == 0) {
            *off = arr[i].off;
            return true;
        }
    }
    return false;
}

// ---- Small 8086 emitter helpers for dynrt ----
static void dr_ret(xbuf_t *b, bool far_code) { xb8(b, far_code ? 0xCBu : 0xC3u); }
static void dr_enter(xbuf_t *b) {
    xb8(b, 0x55u); xb8(b, 0x89u); xb8(b, 0xE5u); // PUSH BP; MOV BP,SP
}
static void dr_leave_ret(xbuf_t *b, bool far_code) {
    xb8(b, 0x5Du); dr_ret(b, far_code); // POP BP; RET/RETF
}
static void dr_mov_r_bp8(xbuf_t *b, int r, int8_t d) {
    xb8(b, 0x8Bu); xb8(b, (uint8_t)(0x46u | ((uint8_t)r << 3))); xb8(b, (uint8_t)d);
}
static void dr_mov_bp8_r(xbuf_t *b, int8_t d, int r) {
    xb8(b, 0x89u); xb8(b, (uint8_t)(0x46u | ((uint8_t)r << 3))); xb8(b, (uint8_t)d);
}
static void dr_lea_r_bp8(xbuf_t *b, int r, int8_t d) {
    xb8(b, 0x8Du); xb8(b, (uint8_t)(0x46u | ((uint8_t)r << 3))); xb8(b, (uint8_t)d);
}
static void dr_les_r_bp8(xbuf_t *b, int r, int8_t d) {
    xb8(b, 0xC4u); xb8(b, (uint8_t)(0x46u | ((uint8_t)r << 3))); xb8(b, (uint8_t)d);
}
static void dr_lds_r_bp8(xbuf_t *b, int r, int8_t d) {
    xb8(b, 0xC5u); xb8(b, (uint8_t)(0x46u | ((uint8_t)r << 3))); xb8(b, (uint8_t)d);
}
static void dr_call_near(xbuf_t *b, uint32_t target) {
    uint32_t off = xb_call_placeholder(b);
    xb_patch_rel16(b, off, target);
}
// Increment reg (SI/DI/BX); in DOS real mode, wrap 0xFFFF->0x0000 adds 0x1000 to ES/DS.
// In Win16 NE protected mode, segments are <=64KB and selector arithmetic is illegal -> plain INC.
static void dr_inc_far(xbuf_t *b, int r, bool use_ds, bool ne_mode) {
    xb8(b, (uint8_t)(0x40u + (uint8_t)r)); // INC r
    if (ne_mode) return;
    xb8(b, 0x75u); xb8(b, 0x09u);          // JNZ +9
    xb8(b, 0x50u);                         // PUSH AX
    xb8(b, 0x8Cu); xb8(b, use_ds ? 0xD8u : 0xC0u); // MOV AX, DS/ES
    xb8(b, 0x05u); xb16(b, 0x1000u);       // ADD AX, 0x1000
    xb8(b, 0x8Eu); xb8(b, use_ds ? 0xD8u : 0xC0u); // MOV DS/ES, AX
    xb8(b, 0x58u);                         // POP AX
}

static void x86_emit_dyn_runtime(x86_ctx_t *c) {
    xbuf_t *b = &c->code;
    const bool fc = c->far_code;
    const bool fd = c->far_data;
    const bool ne = c->ne_mode;
    const int8_t ab = (int8_t)c->arg_base_off; // 4 (near code) or 6 (far code)

    xb_align2(b);

    // ---- Internal .Lputc: output DL via DOS INT 21h AH=02h (preserves all except AX) ----
    const uint32_t L_putc = b->len;
    xb8(b, 0xB4u); xb8(b, 0x02u); // MOV AH, 02h
    xb8(b, 0xCDu); xb8(b, 0x21u); // INT 21h
    xb8(b, 0xC3u);                // RET

    // ---- Internal .Lputs_es_bx: print NUL-terminated string at ES:BX (64KB-wrap safe) ----
    const uint32_t L_puts_es_bx = b->len;
    {
        xb8(b, 0x06u);            // PUSH ES
        xb_push_reg(b, R_BX);
        uint32_t lp = b->len;
        xb8(b, 0x26u); xb8(b, 0x8Au); xb8(b, 0x17u); // MOV DL, ES:[BX]
        xb8(b, 0x08u); xb8(b, 0xD2u);                // OR DL, DL
        uint32_t jz_done = xb_jcc_placeholder(b, 4); // JZ done
        dr_call_near(b, L_putc);
        if (fd) dr_inc_far(b, R_BX, false, ne);
        else    xb8(b, 0x43u); // INC BX
        uint32_t jlp = xb_jmp_placeholder(b);
        xb_patch_rel16(b, jlp, lp);
        xb_patch_jcc16(b, jz_done, b->len);
        xb_pop_reg(b, R_BX);
        xb8(b, 0x07u);            // POP ES
        xb8(b, 0xC3u);            // RET
    }

    // ---- Internal .Lput_u32: print unsigned DX:AX in base BX, upper flag CH ----
    const uint32_t L_put_u32 = b->len;
    {
        dr_enter(b);
        xb_push_reg(b, R_SI);
        xb_push_reg(b, R_DI);
        xb_push_reg(b, R_CX);
        xb_sub_sp_imm16(b, 4);
        dr_mov_bp8_r(b, -10, R_AX);
        dr_mov_bp8_r(b, -8, R_DX);
        xb_alu_rr(b, 0x31u, R_DI, R_DI); // XOR DI,DI
        uint32_t lp = b->len;
        xb_alu_rr(b, 0x31u, R_DX, R_DX); // XOR DX,DX
        dr_mov_r_bp8(b, R_AX, -8);
        xb8(b, 0xF7u); xb8(b, 0xF3u);    // DIV BX
        xb_mov_rr(b, R_SI, R_AX);
        dr_mov_r_bp8(b, R_AX, -10);
        xb8(b, 0xF7u); xb8(b, 0xF3u);    // DIV BX
        dr_mov_bp8_r(b, -10, R_AX);
        dr_mov_bp8_r(b, -8, R_SI);
        xb8(b, 0x80u); xb8(b, 0xFAu); xb8(b, 10); // CMP DL, 10
        uint32_t jb_dig = xb_jcc_placeholder(b, 2); // JB digit
        xb8(b, 0x80u); xb8(b, 0xC2u); xb8(b, 55); // ADD DL, 55
        xb8(b, 0x80u); xb8(b, 0xFDu); xb8(b, 0);  // CMP CH, 0
        uint32_t jne_push = xb_jcc_placeholder(b, 5); // JNE push
        xb8(b, 0x80u); xb8(b, 0xC2u); xb8(b, 32); // ADD DL, 32
        uint32_t j_push = xb_jmp_placeholder(b);
        xb_patch_jcc16(b, jb_dig, b->len);
        xb8(b, 0x80u); xb8(b, 0xC2u); xb8(b, 48); // ADD DL, 48
        uint32_t lbl_push = b->len;
        xb_patch_jcc16(b, jne_push, lbl_push);
        xb_patch_rel16(b, j_push, lbl_push);
        xb_push_reg(b, R_DX);
        xb8(b, 0x47u); // INC DI
        dr_mov_r_bp8(b, R_AX, -10);
        xb8(b, 0x0Bu); xb8(b, 0x46u); xb8(b, (uint8_t)-8); // OR AX, [BP-8]
        uint32_t jnz_lp = xb_jcc_placeholder(b, 5); // JNZ lp
        xb_patch_jcc16(b, jnz_lp, lp);
        uint32_t lp_out = b->len;
        xb_pop_reg(b, R_DX);
        dr_call_near(b, L_putc);
        xb8(b, 0x4Fu); // DEC DI
        uint32_t jnz_out = xb_jcc_placeholder(b, 5);
        xb_patch_jcc16(b, jnz_out, lp_out);
        xb_add_sp_imm16(b, 4);
        xb_pop_reg(b, R_CX);
        xb_pop_reg(b, R_DI);
        xb_pop_reg(b, R_SI);
        dr_leave_ret(b, false);
    }

    // ---- Internal .Lput_s32: print signed DX:AX decimal ----
    const uint32_t L_put_s32 = b->len;
    {
        dr_enter(b);
        xb_push_reg(b, R_AX);
        xb_push_reg(b, R_DX);
        xb8(b, 0x85u); xb8(b, 0xD2u); // TEST DX, DX
        uint32_t jns_pos = xb_jcc_placeholder(b, 9); // JNS pos
        xb8(b, 0xB2u); xb8(b, 45);    // MOV DL, '-'
        dr_call_near(b, L_putc);
        xb_pop_reg(b, R_DX);
        xb_pop_reg(b, R_AX);
        xb8(b, 0xF7u); xb8(b, 0xD0u); // NOT AX
        xb8(b, 0xF7u); xb8(b, 0xD2u); // NOT DX
        xb_alu_ax_imm16(b, 0x05u, 1); // ADD AX, 1
        xb8(b, 0x81u); xb8(b, 0xD2u); xb16(b, 0); // ADC DX, 0
        uint32_t j_go = xb_jmp_placeholder(b);
        xb_patch_jcc16(b, jns_pos, b->len);
        xb_pop_reg(b, R_DX);
        xb_pop_reg(b, R_AX);
        xb_patch_rel16(b, j_go, b->len);
        xb_mov_reg_imm16(b, R_BX, 10);
        xb8(b, 0x30u); xb8(b, 0xEDu); // XOR CH, CH
        dr_call_near(b, L_put_u32);
        dr_leave_ret(b, false);
    }

    // ---- Public: putchar(int c) ----
    x86_dyn_rt_add(c, "putchar", b->len);
    {
        dr_enter(b);
        dr_mov_r_bp8(b, R_DX, ab);
        dr_call_near(b, L_putc);
        dr_mov_r_bp8(b, R_AX, ab);
        dr_leave_ret(b, fc);
    }

    // ---- Public: puts(const char *s) ----
    x86_dyn_rt_add(c, "puts", b->len);
    {
        dr_enter(b);
        xb_push_reg(b, R_BX);
        xb8(b, 0x06u); // PUSH ES
        if (fd) {
            dr_les_r_bp8(b, R_BX, ab);
        } else {
            xb8(b, 0x1Eu); xb8(b, 0x07u); // PUSH DS; POP ES
            dr_mov_r_bp8(b, R_BX, ab);
        }
        dr_call_near(b, L_puts_es_bx);
        xb8(b, 0xB2u); xb8(b, 13); dr_call_near(b, L_putc);
        xb8(b, 0xB2u); xb8(b, 10); dr_call_near(b, L_putc);
        xb_alu_rr(b, 0x31u, R_AX, R_AX);
        xb8(b, 0x07u); // POP ES
        xb_pop_reg(b, R_BX);
        dr_leave_ret(b, fc);
    }

    // ---- Public: putint(int v) ----
    x86_dyn_rt_add(c, "putint", b->len);
    {
        dr_enter(b);
        dr_mov_r_bp8(b, R_AX, ab);
        xb_cwd(b);
        dr_call_near(b, L_put_s32);
        dr_leave_ret(b, fc);
    }

    // ---- Public: exit(int code) ----
    x86_dyn_rt_add(c, "exit", b->len);
    {
        dr_enter(b);
        dr_mov_r_bp8(b, R_AX, ab);
        xb8(b, 0xB4u); xb8(b, 0x4Cu);
        xb8(b, 0xCDu); xb8(b, 0x21u);
        dr_leave_ret(b, fc);
    }

    // ---- Public: abort(void) ----
    x86_dyn_rt_add(c, "abort", b->len);
    {
        xb_mov_reg_imm16(b, R_AX, 0x4C03u);
        xb8(b, 0xCDu); xb8(b, 0x21u);
        dr_ret(b, fc);
    }

    // ---- Public: rt_zero / rt_err / rt_noop ----
    x86_dyn_rt_add(c, "rt_zero", b->len);
    xb_alu_rr(b, 0x31u, R_AX, R_AX);
    xb_alu_rr(b, 0x31u, R_DX, R_DX);
    dr_ret(b, fc);

    x86_dyn_rt_add(c, "rt_err", b->len);
    xb_mov_reg_imm16(b, R_AX, 0xFFFFu);
    xb_mov_reg_imm16(b, R_DX, 0xFFFFu);
    dr_ret(b, fc);

    x86_dyn_rt_add(c, "rt_noop", b->len);
    dr_ret(b, fc);

    // ---- Far/Huge pointer helpers (far_data only) ----
    if (fd) {
        // __x86_huge_add: DX:AX (seg:off) + CX:BX (signed 32-bit disp) -> normalized DX:AX (off in 0..15)
        x86_dyn_rt_add(c, "__x86_huge_add", b->len);
        {
            xb_push_reg(b, R_SI);
            xb_push_reg(b, R_DI);
            xb_mov_rr(b, R_DI, R_DX);
            xb_mov_rr(b, R_SI, R_DX);
            xb_push_reg(b, R_CX);
            xb8(b, 0xB1u); xb8(b, 4);     // MOV CL, 4
            xb8(b, 0xD3u); xb8(b, 0xE7u); // SHL DI, CL
            xb8(b, 0xB1u); xb8(b, 12);    // MOV CL, 12
            xb8(b, 0xD3u); xb8(b, 0xEEu); // SHR SI, CL
            xb_pop_reg(b, R_CX);
            xb_alu_rr(b, 0x01u, R_DI, R_AX); // ADD DI, AX
            xb8(b, 0x83u); xb8(b, 0xD6u); xb8(b, 0); // ADC SI, 0
            xb_alu_rr(b, 0x01u, R_DI, R_BX); // ADD DI, BX
            xb_alu_rr(b, 0x11u, R_SI, R_CX); // ADC SI, CX
            xb_mov_rr(b, R_AX, R_DI);
            xb_alu_ax_imm16(b, 0x25u, 0x000Fu); // AND AX, 0x000F
            xb_mov_rr(b, R_DX, R_DI);
            xb8(b, 0xB1u); xb8(b, 4);     // MOV CL, 4
            xb8(b, 0xD3u); xb8(b, 0xEAu); // SHR DX, CL
            xb8(b, 0xB1u); xb8(b, 12);    // MOV CL, 12
            xb8(b, 0xD3u); xb8(b, 0xE6u); // SHL SI, CL
            xb_alu_rr(b, 0x09u, R_DX, R_SI); // OR DX, SI
            xb_pop_reg(b, R_DI);
            xb_pop_reg(b, R_SI);
            dr_ret(b, fc);
        }

        // __x86_ptr_diff: linear(DX:AX) - linear(CX:BX) -> signed 32-bit DX:AX
        // In Win16 NE protected mode: same-selector offset diff sign-extended (no selector shift!).
        x86_dyn_rt_add(c, "__x86_ptr_diff", b->len);
        if (ne) {
            xb_alu_rr(b, 0x29u, R_AX, R_BX); // SUB AX, BX
            xb_cwd(b);                        // CWD -> DX:AX
            dr_ret(b, fc);
        } else {
            xb_push_reg(b, R_SI);
            xb_push_reg(b, R_DI);
            xb_mov_rr(b, R_DI, R_DX);
            xb_mov_rr(b, R_SI, R_DX);
            xb_push_reg(b, R_CX);
            xb8(b, 0xB1u); xb8(b, 4);
            xb8(b, 0xD3u); xb8(b, 0xE7u); // SHL DI, CL
            xb8(b, 0xB1u); xb8(b, 12);
            xb8(b, 0xD3u); xb8(b, 0xEEu); // SHR SI, CL
            xb_alu_rr(b, 0x01u, R_DI, R_AX);
            xb8(b, 0x83u); xb8(b, 0xD6u); xb8(b, 0); // ADC SI, 0
            xb_pop_reg(b, R_AX); // AX = seg2
            xb_mov_rr(b, R_DX, R_AX);
            xb8(b, 0xB1u); xb8(b, 4);
            xb8(b, 0xD3u); xb8(b, 0xE0u); // SHL AX, CL
            xb8(b, 0xB1u); xb8(b, 12);
            xb8(b, 0xD3u); xb8(b, 0xEAu); // SHR DX, CL
            xb_alu_rr(b, 0x01u, R_AX, R_BX);
            xb8(b, 0x83u); xb8(b, 0xD2u); xb8(b, 0); // ADC DX, 0
            xb_alu_rr(b, 0x29u, R_DI, R_AX); // SUB DI, AX
            xb_alu_rr(b, 0x19u, R_SI, R_DX); // SBB SI, DX
            xb_mov_rr(b, R_AX, R_DI);
            xb_mov_rr(b, R_DX, R_SI);
            xb_pop_reg(b, R_DI);
            xb_pop_reg(b, R_SI);
            dr_ret(b, fc);
        }

        // __x86_ptr_cmp: compare DX:AX vs CX:BX -> AX = -1 / 0 / +1
        // In Win16 NE protected mode: compare selector DX vs CX, then offset AX vs BX directly!
        x86_dyn_rt_add(c, "__x86_ptr_cmp", b->len);
        if (ne) {
            xb_alu_rr(b, 0x39u, R_DX, R_CX); // CMP DX, CX
            uint32_t jb1 = xb_jcc_placeholder(b, 2);
            uint32_t ja1 = xb_jcc_placeholder(b, 7);
            xb_alu_rr(b, 0x39u, R_AX, R_BX); // CMP AX, BX
            uint32_t jb2 = xb_jcc_placeholder(b, 2);
            uint32_t ja2 = xb_jcc_placeholder(b, 7);
            xb_alu_rr(b, 0x31u, R_AX, R_AX);
            uint32_t j_e0 = xb_jmp_placeholder(b);
            uint32_t l_lt = b->len;
            xb_mov_reg_imm16(b, R_AX, 0xFFFFu);
            uint32_t j_e1 = xb_jmp_placeholder(b);
            uint32_t l_gt = b->len;
            xb_mov_reg_imm16(b, R_AX, 1u);
            uint32_t l_end = b->len;
            xb_patch_jcc16(b, jb1, l_lt); xb_patch_jcc16(b, jb2, l_lt);
            xb_patch_jcc16(b, ja1, l_gt); xb_patch_jcc16(b, ja2, l_gt);
            xb_patch_rel16(b, j_e0, l_end); xb_patch_rel16(b, j_e1, l_end);
            dr_ret(b, fc);
        } else {
            xb_push_reg(b, R_SI);
            xb_push_reg(b, R_DI);
            xb_mov_rr(b, R_DI, R_DX);
            xb_mov_rr(b, R_SI, R_DX);
            xb_push_reg(b, R_CX);
            xb8(b, 0xB1u); xb8(b, 4);
            xb8(b, 0xD3u); xb8(b, 0xE7u);
            xb8(b, 0xB1u); xb8(b, 12);
            xb8(b, 0xD3u); xb8(b, 0xEEu);
            xb_alu_rr(b, 0x01u, R_DI, R_AX);
            xb8(b, 0x83u); xb8(b, 0xD6u); xb8(b, 0);
            xb_pop_reg(b, R_AX);
            xb_mov_rr(b, R_DX, R_AX);
            xb8(b, 0xB1u); xb8(b, 4);
            xb8(b, 0xD3u); xb8(b, 0xE0u);
            xb8(b, 0xB1u); xb8(b, 12);
            xb8(b, 0xD3u); xb8(b, 0xEAu);
            xb_alu_rr(b, 0x01u, R_AX, R_BX);
            xb8(b, 0x83u); xb8(b, 0xD2u); xb8(b, 0);
            // Compare SI:DI vs DX:AX (unsigned)
            xb_alu_rr(b, 0x39u, R_SI, R_DX); // CMP SI, DX
            uint32_t jb1 = xb_jcc_placeholder(b, 2); // JB lt
            uint32_t ja1 = xb_jcc_placeholder(b, 7); // JA gt
            xb_alu_rr(b, 0x39u, R_DI, R_AX); // CMP DI, AX
            uint32_t jb2 = xb_jcc_placeholder(b, 2);
            uint32_t ja2 = xb_jcc_placeholder(b, 7);
            xb_alu_rr(b, 0x31u, R_AX, R_AX); // 0
            uint32_t j_end0 = xb_jmp_placeholder(b);
            uint32_t lbl_lt = b->len;
            xb_mov_reg_imm16(b, R_AX, 0xFFFFu); // -1
            uint32_t j_end1 = xb_jmp_placeholder(b);
            uint32_t lbl_gt = b->len;
            xb_mov_reg_imm16(b, R_AX, 1u); // +1
            uint32_t lbl_end = b->len;
            xb_patch_jcc16(b, jb1, lbl_lt);
            xb_patch_jcc16(b, jb2, lbl_lt);
            xb_patch_jcc16(b, ja1, lbl_gt);
            xb_patch_jcc16(b, ja2, lbl_gt);
            xb_patch_rel16(b, j_end0, lbl_end);
            xb_patch_rel16(b, j_end1, lbl_end);
            xb_pop_reg(b, R_DI);
            xb_pop_reg(b, R_SI);
            dr_ret(b, fc);
        }
    }

    // ---- Public: strlen ----
    x86_dyn_rt_add(c, "strlen", b->len);
    {
        dr_enter(b);
        xb_push_reg(b, R_SI);
        xb8(b, 0x06u); // PUSH ES
        if (fd) {
            dr_les_r_bp8(b, R_SI, ab);
            xb_alu_rr(b, 0x31u, R_AX, R_AX);
            xb_alu_rr(b, 0x31u, R_DX, R_DX);
            uint32_t lp = b->len;
            xb8(b, 0x26u); xb8(b, 0x80u); xb8(b, 0x3Cu); xb8(b, 0); // CMP byte ES:[SI], 0
            uint32_t je_d = xb_jcc_placeholder(b, 4);
            dr_inc_far(b, R_SI, false, ne);
            xb_alu_ax_imm16(b, 0x05u, 1);
            xb8(b, 0x81u); xb8(b, 0xD2u); xb16(b, 0); // ADC DX, 0
            uint32_t jlp = xb_jmp_placeholder(b);
            xb_patch_rel16(b, jlp, lp);
            xb_patch_jcc16(b, je_d, b->len);
        } else {
            dr_mov_r_bp8(b, R_SI, ab);
            xb_alu_rr(b, 0x31u, R_AX, R_AX);
            uint32_t lp = b->len;
            xb8(b, 0x80u); xb8(b, 0x3Cu); xb8(b, 0); // CMP byte [SI], 0
            uint32_t je_d = xb_jcc_placeholder(b, 4);
            xb8(b, 0x46u); // INC SI
            xb8(b, 0x40u); // INC AX
            uint32_t jlp = xb_jmp_placeholder(b);
            xb_patch_rel16(b, jlp, lp);
            xb_patch_jcc16(b, je_d, b->len);
        }
        xb8(b, 0x07u); // POP ES
        xb_pop_reg(b, R_SI);
        dr_leave_ret(b, fc);
    }

    // ---- Public: strcmp ----
    x86_dyn_rt_add(c, "strcmp", b->len);
    {
        dr_enter(b);
        xb_push_reg(b, R_SI);
        xb_push_reg(b, R_DI);
        xb_push_reg(b, R_BX);
        xb8(b, 0x1Eu); // PUSH DS
        xb8(b, 0x06u); // PUSH ES
        if (fd) {
            dr_lds_r_bp8(b, R_SI, ab);
            dr_les_r_bp8(b, R_DI, (int8_t)(ab + 4));
        } else {
            xb8(b, 0x1Eu); xb8(b, 0x07u); // PUSH DS; POP ES
            dr_mov_r_bp8(b, R_SI, ab);
            dr_mov_r_bp8(b, R_DI, (int8_t)(ab + 2));
        }
        uint32_t lp = b->len;
        xb8(b, 0x8Au); xb8(b, 0x04u);                // MOV AL, DS:[SI]
        xb8(b, 0x26u); xb8(b, 0x8Au); xb8(b, 0x1Du); // MOV BL, ES:[DI]
        xb8(b, 0x38u); xb8(b, 0xD8u);                // CMP AL, BL
        uint32_t jne_diff = xb_jcc_placeholder(b, 5);
        xb8(b, 0x08u); xb8(b, 0xC0u);                // OR AL, AL
        uint32_t je_eq = xb_jcc_placeholder(b, 4);
        if (fd) {
            dr_inc_far(b, R_SI, true, ne);
            dr_inc_far(b, R_DI, false, ne);
        } else {
            xb8(b, 0x46u); xb8(b, 0x47u);
        }
        uint32_t jlp = xb_jmp_placeholder(b);
        xb_patch_rel16(b, jlp, lp);
        xb_patch_jcc16(b, jne_diff, b->len);
        xb8(b, 0x30u); xb8(b, 0xE4u); // XOR AH, AH
        xb8(b, 0x30u); xb8(b, 0xFFu); // XOR BH, BH
        xb_alu_rr(b, 0x29u, R_AX, R_BX);
        uint32_t j_d = xb_jmp_placeholder(b);
        xb_patch_jcc16(b, je_eq, b->len);
        xb_alu_rr(b, 0x31u, R_AX, R_AX);
        xb_patch_rel16(b, j_d, b->len);
        xb8(b, 0x07u); // POP ES
        xb8(b, 0x1Fu); // POP DS
        xb_pop_reg(b, R_BX);
        xb_pop_reg(b, R_DI);
        xb_pop_reg(b, R_SI);
        dr_leave_ret(b, fc);
    }

    // ---- Public: strcpy ----
    x86_dyn_rt_add(c, "strcpy", b->len);
    {
        dr_enter(b);
        xb_push_reg(b, R_SI);
        xb_push_reg(b, R_DI);
        xb8(b, 0x1Eu); // PUSH DS
        xb8(b, 0x06u); // PUSH ES
        if (fd) {
            dr_les_r_bp8(b, R_DI, ab);
            dr_lds_r_bp8(b, R_SI, (int8_t)(ab + 4));
        } else {
            xb8(b, 0x1Eu); xb8(b, 0x07u);
            dr_mov_r_bp8(b, R_DI, ab);
            dr_mov_r_bp8(b, R_SI, (int8_t)(ab + 2));
        }
        uint32_t lp = b->len;
        xb8(b, 0x8Au); xb8(b, 0x04u);                // MOV AL, DS:[SI]
        xb8(b, 0x26u); xb8(b, 0x88u); xb8(b, 0x05u); // MOV ES:[DI], AL
        if (fd) {
            dr_inc_far(b, R_SI, true, ne);
            dr_inc_far(b, R_DI, false, ne);
        } else {
            xb8(b, 0x46u); xb8(b, 0x47u);
        }
        xb8(b, 0x08u); xb8(b, 0xC0u); // OR AL, AL
        uint32_t jnz_lp = xb_jcc_placeholder(b, 5);
        xb_patch_jcc16(b, jnz_lp, lp);
        xb8(b, 0x07u); // POP ES
        xb8(b, 0x1Fu); // POP DS
        dr_mov_r_bp8(b, R_AX, ab);
        if (fd) dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 2));
        xb_pop_reg(b, R_DI);
        xb_pop_reg(b, R_SI);
        dr_leave_ret(b, fc);
    }

    // ---- Public: strncpy(dst, src, size_t n) ----
    x86_dyn_rt_add(c, "strncpy", b->len);
    {
        dr_enter(b);
        xb_push_reg(b, R_SI);
        xb_push_reg(b, R_DI);
        xb_push_reg(b, R_CX);
        xb_push_reg(b, R_BX);
        xb8(b, 0x1Eu); // PUSH DS
        xb8(b, 0x06u); // PUSH ES
        if (fd) {
            dr_les_r_bp8(b, R_DI, ab);
            dr_lds_r_bp8(b, R_SI, (int8_t)(ab + 4));
            dr_mov_r_bp8(b, R_CX, (int8_t)(ab + 8));  // n_lo
            dr_mov_r_bp8(b, R_BX, (int8_t)(ab + 10)); // n_hi
        } else {
            xb8(b, 0x1Eu); xb8(b, 0x07u);
            dr_mov_r_bp8(b, R_DI, ab);
            dr_mov_r_bp8(b, R_SI, (int8_t)(ab + 2));
            dr_mov_r_bp8(b, R_CX, (int8_t)(ab + 4));
            xb_alu_rr(b, 0x31u, R_BX, R_BX);
        }
        // copy loop: while (BX:CX != 0)
        uint32_t lp_c = b->len;
        xb_mov_rr(b, R_AX, R_CX);
        xb_alu_rr(b, 0x09u, R_AX, R_BX);
        uint32_t jz_done1 = xb_jcc_placeholder(b, 4);
        xb8(b, 0x8Au); xb8(b, 0x04u);                // MOV AL, DS:[SI]
        xb8(b, 0x26u); xb8(b, 0x88u); xb8(b, 0x05u); // MOV ES:[DI], AL
        if (fd) {
            dr_inc_far(b, R_SI, true, ne);
            dr_inc_far(b, R_DI, false, ne);
        } else {
            xb8(b, 0x46u); xb8(b, 0x47u);
        }
        xb8(b, 0x83u); xb8(b, 0xE9u); xb8(b, 1); // SUB CX, 1
        xb8(b, 0x83u); xb8(b, 0xDBu); xb8(b, 0); // SBB BX, 0
        xb8(b, 0x08u); xb8(b, 0xC0u);            // OR AL, AL
        uint32_t jnz_c = xb_jcc_placeholder(b, 5);
        xb_patch_jcc16(b, jnz_c, lp_c);
        // pad loop
        uint32_t lp_p = b->len;
        xb_mov_rr(b, R_AX, R_CX);
        xb_alu_rr(b, 0x09u, R_AX, R_BX);
        uint32_t jz_done2 = xb_jcc_placeholder(b, 4);
        xb8(b, 0x26u); xb8(b, 0xC6u); xb8(b, 0x05u); xb8(b, 0); // MOV byte ES:[DI], 0
        if (fd) dr_inc_far(b, R_DI, false, ne);
        else    xb8(b, 0x47u);
        xb8(b, 0x83u); xb8(b, 0xE9u); xb8(b, 1);
        xb8(b, 0x83u); xb8(b, 0xDBu); xb8(b, 0);
        uint32_t j_p = xb_jmp_placeholder(b);
        xb_patch_rel16(b, j_p, lp_p);
        uint32_t lbl_done = b->len;
        xb_patch_jcc16(b, jz_done1, lbl_done);
        xb_patch_jcc16(b, jz_done2, lbl_done);
        xb8(b, 0x07u); // POP ES
        xb8(b, 0x1Fu); // POP DS
        dr_mov_r_bp8(b, R_AX, ab);
        if (fd) dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 2));
        xb_pop_reg(b, R_BX);
        xb_pop_reg(b, R_CX);
        xb_pop_reg(b, R_DI);
        xb_pop_reg(b, R_SI);
        dr_leave_ret(b, fc);
    }

    // ---- Public: memcpy (also __x86_far_memcpy). near のデータでは memmove も同じ入口 ----
    const uint32_t L_memcpy = b->len;
    x86_dyn_rt_add(c, "memcpy", L_memcpy);
    if (fd) x86_dyn_rt_add(c, "__x86_far_memcpy", L_memcpy);
    else    x86_dyn_rt_add(c, "memmove", L_memcpy);
    {
        dr_enter(b);
        xb_push_reg(b, R_SI);
        xb_push_reg(b, R_DI);
        xb_push_reg(b, R_CX);
        xb_push_reg(b, R_BX);
        xb8(b, 0x1Eu); // PUSH DS
        xb8(b, 0x06u); // PUSH ES
        if (fd) {
            dr_les_r_bp8(b, R_DI, ab);
            dr_lds_r_bp8(b, R_SI, (int8_t)(ab + 4));
            dr_mov_r_bp8(b, R_CX, (int8_t)(ab + 8));
            dr_mov_r_bp8(b, R_BX, (int8_t)(ab + 10));
            xb8(b, 0xFCu); // CLD
            // どちらのセグメントの終わりも越えない長さずつ REP MOVSW で写す
            const uint32_t lp = b->len;
            xb_mov_rr(b, R_AX, R_CX);
            xb_alu_rr(b, 0x09u, R_AX, R_BX);
            const uint32_t jz_d = xb_jcc_placeholder(b, 4);
            static const uint8_t k_chunk[] = {
                0x89u, 0xF0u,               // MOV AX, SI
                0x39u, 0xF8u,               // CMP AX, DI
                0x73u, 0x02u,               // JAE +2
                0x89u, 0xF8u,               // MOV AX, DI
                0xF7u, 0xD8u,               // NEG AX（セグメントの終わりまで。0 は 64 KB）
                0x75u, 0x03u,               // JNZ +3
                0xB8u, 0xFEu, 0xFFu,        // MOV AX, 0FFFEh
                0x09u, 0xDBu,               // OR BX, BX
                0x75u, 0x06u,               // JNZ +6
                0x39u, 0xC1u,               // CMP CX, AX
                0x73u, 0x02u,               // JAE +2
                0x89u, 0xC8u,               // MOV AX, CX
                0x29u, 0xC1u,               // SUB CX, AX
                0x83u, 0xDBu, 0x00u,        // SBB BX, 0
                0x91u,                      // XCHG AX, CX
                0xD1u, 0xE9u,               // SHR CX, 1
                0xF3u, 0xA5u,               // REP MOVSW
                0x11u, 0xC9u,               // ADC CX, CX
                0xF3u, 0xA4u,               // REP MOVSB
                0x91u,                      // XCHG AX, CX
            };
            for (size_t i = 0; i < sizeof k_chunk; i++) xb8(b, k_chunk[i]);
            if (!ne) { // 終わりに着いたら次の 64 KB へ（NE のセグメントは 64 KB まで）
                static const uint8_t k_next[] = {
                    0x09u, 0xF6u, 0x75u, 0x07u,               // OR SI, SI / JNZ +7
                    0x8Cu, 0xD8u, 0x05u, 0x00u, 0x10u,        // MOV AX, DS / ADD AX, 1000h
                    0x8Eu, 0xD8u,                             // MOV DS, AX
                    0x09u, 0xFFu, 0x75u, 0x07u,               // OR DI, DI / JNZ +7
                    0x8Cu, 0xC0u, 0x05u, 0x00u, 0x10u,        // MOV AX, ES / ADD AX, 1000h
                    0x8Eu, 0xC0u,                             // MOV ES, AX
                };
                for (size_t i = 0; i < sizeof k_next; i++) xb8(b, k_next[i]);
            }
            const uint32_t jlp = xb_jmp_placeholder(b);
            xb_patch_rel16(b, jlp, lp);
            xb_patch_jcc16(b, jz_d, b->len);
        } else {
            xb8(b, 0x1Eu); xb8(b, 0x07u); // PUSH DS / POP ES
            dr_mov_r_bp8(b, R_DI, ab);
            dr_mov_r_bp8(b, R_SI, (int8_t)(ab + 2));
            dr_mov_r_bp8(b, R_CX, (int8_t)(ab + 4));
            static const uint8_t k_near[] = {
                0x89u, 0xF8u,               // MOV AX, DI
                0x29u, 0xF0u,               // SUB AX, SI
                0x39u, 0xC8u,               // CMP AX, CX
                0x72u, 0x0Bu,               // JB 後ろから
                0xFCu,                      // CLD
                0xD1u, 0xE9u,               // SHR CX, 1
                0xF3u, 0xA5u,               // REP MOVSW
                0x11u, 0xC9u,               // ADC CX, CX
                0xF3u, 0xA4u,               // REP MOVSB
                0xEBu, 0x11u,               // JMP 終わり
                0xFDu,                      // 後ろから: STD
                0x01u, 0xCEu, 0x4Eu,        // ADD SI, CX / DEC SI
                0x01u, 0xCFu, 0x4Fu,        // ADD DI, CX / DEC DI
                0xD1u, 0xE9u,               // SHR CX, 1
                0x73u, 0x01u, 0xA4u,        // JNC +1 / MOVSB
                0x4Eu, 0x4Fu,               // DEC SI / DEC DI
                0xF3u, 0xA5u,               // REP MOVSW
                0xFCu,                      // CLD
            };
            for (size_t i = 0; i < sizeof k_near; i++) xb8(b, k_near[i]);
        }
        xb8(b, 0x07u); // POP ES
        xb8(b, 0x1Fu); // POP DS
        dr_mov_r_bp8(b, R_AX, ab);
        if (fd) dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 2));
        xb_pop_reg(b, R_BX);
        xb_pop_reg(b, R_CX);
        xb_pop_reg(b, R_DI);
        xb_pop_reg(b, R_SI);
        dr_leave_ret(b, fc);
    }

    // ---- Public: memset(dst, int ch, size_t n) ----
    x86_dyn_rt_add(c, "memset", b->len);
    {
        dr_enter(b);
        xb_push_reg(b, R_DI);
        xb_push_reg(b, R_CX);
        xb_push_reg(b, R_BX);
        xb_push_reg(b, R_SI);
        xb8(b, 0x06u); // PUSH ES
        if (fd) {
            dr_les_r_bp8(b, R_DI, ab);
            dr_mov_r_bp8(b, R_SI, (int8_t)(ab + 4)); // ch in SI_lo
            dr_mov_r_bp8(b, R_CX, (int8_t)(ab + 6));
            dr_mov_r_bp8(b, R_BX, (int8_t)(ab + 8));
        } else {
            xb8(b, 0x1Eu); xb8(b, 0x07u);
            dr_mov_r_bp8(b, R_DI, ab);
            dr_mov_r_bp8(b, R_SI, (int8_t)(ab + 2));
            dr_mov_r_bp8(b, R_CX, (int8_t)(ab + 4));
            xb_alu_rr(b, 0x31u, R_BX, R_BX);
        }
        uint32_t lp = b->len;
        xb_mov_rr(b, R_AX, R_CX);
        xb_alu_rr(b, 0x09u, R_AX, R_BX);
        uint32_t jz_d = xb_jcc_placeholder(b, 4);
        xb_mov_rr(b, R_AX, R_SI);
        xb8(b, 0x26u); xb8(b, 0x88u); xb8(b, 0x05u); // MOV ES:[DI], AL
        if (fd) dr_inc_far(b, R_DI, false, ne);
        else    xb8(b, 0x47u);
        xb8(b, 0x83u); xb8(b, 0xE9u); xb8(b, 1);
        xb8(b, 0x83u); xb8(b, 0xDBu); xb8(b, 0);
        uint32_t jlp = xb_jmp_placeholder(b);
        xb_patch_rel16(b, jlp, lp);
        xb_patch_jcc16(b, jz_d, b->len);
        xb8(b, 0x07u); // POP ES
        dr_mov_r_bp8(b, R_AX, ab);
        if (fd) dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 2));
        xb_pop_reg(b, R_SI);
        xb_pop_reg(b, R_BX);
        xb_pop_reg(b, R_CX);
        xb_pop_reg(b, R_DI);
        dr_leave_ret(b, fc);
    }

    // ---- Public: memcmp(a, b, size_t n) ----
    x86_dyn_rt_add(c, "memcmp", b->len);
    {
        dr_enter(b);
        xb_push_reg(b, R_SI);
        xb_push_reg(b, R_DI);
        xb_push_reg(b, R_CX);
        xb_push_reg(b, R_BX);
        xb8(b, 0x1Eu); // PUSH DS
        xb8(b, 0x06u); // PUSH ES
        if (fd) {
            dr_lds_r_bp8(b, R_SI, ab);
            dr_les_r_bp8(b, R_DI, (int8_t)(ab + 4));
            dr_mov_r_bp8(b, R_CX, (int8_t)(ab + 8));
            dr_mov_r_bp8(b, R_BX, (int8_t)(ab + 10));
        } else {
            xb8(b, 0x1Eu); xb8(b, 0x07u);
            dr_mov_r_bp8(b, R_SI, ab);
            dr_mov_r_bp8(b, R_DI, (int8_t)(ab + 2));
            dr_mov_r_bp8(b, R_CX, (int8_t)(ab + 4));
            xb_alu_rr(b, 0x31u, R_BX, R_BX);
        }
        uint32_t lp = b->len;
        xb_mov_rr(b, R_AX, R_CX);
        xb_alu_rr(b, 0x09u, R_AX, R_BX);
        uint32_t jz_eq = xb_jcc_placeholder(b, 4);
        xb8(b, 0x8Au); xb8(b, 0x04u);                // MOV AL, DS:[SI]
        xb8(b, 0x26u); xb8(b, 0x8Au); xb8(b, 0x15u); // MOV DL, ES:[DI]
        xb8(b, 0x38u); xb8(b, 0xD0u);                // CMP AL, DL
        uint32_t jne_diff = xb_jcc_placeholder(b, 5);
        if (fd) {
            dr_inc_far(b, R_SI, true, ne);
            dr_inc_far(b, R_DI, false, ne);
        } else {
            xb8(b, 0x46u); xb8(b, 0x47u);
        }
        xb8(b, 0x83u); xb8(b, 0xE9u); xb8(b, 1);
        xb8(b, 0x83u); xb8(b, 0xDBu); xb8(b, 0);
        uint32_t jlp = xb_jmp_placeholder(b);
        xb_patch_rel16(b, jlp, lp);
        xb_patch_jcc16(b, jne_diff, b->len);
        xb8(b, 0x30u); xb8(b, 0xE4u); // XOR AH, AH
        xb8(b, 0x30u); xb8(b, 0xF6u); // XOR DH, DH
        xb_alu_rr(b, 0x29u, R_AX, R_DX);
        uint32_t j_d = xb_jmp_placeholder(b);
        xb_patch_jcc16(b, jz_eq, b->len);
        xb_alu_rr(b, 0x31u, R_AX, R_AX);
        xb_patch_rel16(b, j_d, b->len);
        xb8(b, 0x07u); // POP ES
        xb8(b, 0x1Fu); // POP DS
        xb_pop_reg(b, R_BX);
        xb_pop_reg(b, R_CX);
        xb_pop_reg(b, R_DI);
        xb_pop_reg(b, R_SI);
        dr_leave_ret(b, fc);
    }

    // ---- Public: printf(const char *fmt, ...) ----
    x86_dyn_rt_add(c, "printf", b->len);
    x86_dyn_rt_add(c, "__sgcc_rt_printf", b->len);
    {
        dr_enter(b);
        xb_push_reg(b, R_SI);
        xb_push_reg(b, R_DI);
        xb_push_reg(b, R_BX);
        xb_push_reg(b, R_CX);
        xb_push_reg(b, R_DX);
        xb8(b, 0x06u); // PUSH ES
        if (fd) {
            dr_les_r_bp8(b, R_SI, ab);
            dr_lea_r_bp8(b, R_DI, (int8_t)(ab + 4));
        } else {
            xb8(b, 0x1Eu); xb8(b, 0x07u); // PUSH DS; POP ES
            dr_mov_r_bp8(b, R_SI, ab);
            dr_lea_r_bp8(b, R_DI, (int8_t)(ab + 2));
        }
        uint32_t lp = b->len;
        xb8(b, 0x26u); xb8(b, 0x8Au); xb8(b, 0x04u); // MOV AL, ES:[SI]
        if (fd) dr_inc_far(b, R_SI, false, ne);
        else    xb8(b, 0x46u);
        xb8(b, 0x08u); xb8(b, 0xC0u); // OR AL, AL
        uint32_t jz_done = xb_jcc_placeholder(b, 4);
        xb8(b, 0x3Cu); xb8(b, 37);    // CMP AL, '%'
        uint32_t jne_lit = xb_jcc_placeholder(b, 5);
        // skip flags / width
        uint32_t lp_fl = b->len;
        xb8(b, 0x26u); xb8(b, 0x8Au); xb8(b, 0x04u); // MOV AL, ES:[SI]
        uint32_t js1 = 0, js2 = 0, js3 = 0, js4 = 0, js5 = 0, jcv1 = 0, jcv2 = 0;
        xb8(b, 0x3Cu); xb8(b, '-'); js1 = xb_jcc_placeholder(b, 4);
        xb8(b, 0x3Cu); xb8(b, '+'); js2 = xb_jcc_placeholder(b, 4);
        xb8(b, 0x3Cu); xb8(b, ' '); js3 = xb_jcc_placeholder(b, 4);
        xb8(b, 0x3Cu); xb8(b, '#'); js4 = xb_jcc_placeholder(b, 4);
        xb8(b, 0x3Cu); xb8(b, '0'); js5 = xb_jcc_placeholder(b, 4);
        xb8(b, 0x3Cu); xb8(b, '0'); jcv1 = xb_jcc_placeholder(b, 2); // JB conv
        xb8(b, 0x3Cu); xb8(b, '9'); jcv2 = xb_jcc_placeholder(b, 7); // JA conv
        uint32_t lbl_skip1 = b->len;
        xb_patch_jcc16(b, js1, lbl_skip1);
        xb_patch_jcc16(b, js2, lbl_skip1);
        xb_patch_jcc16(b, js3, lbl_skip1);
        xb_patch_jcc16(b, js4, lbl_skip1);
        xb_patch_jcc16(b, js5, lbl_skip1);
        if (fd) dr_inc_far(b, R_SI, false, ne);
        else    xb8(b, 0x46u);
        uint32_t j_fl = xb_jmp_placeholder(b);
        xb_patch_rel16(b, j_fl, lp_fl);

        uint32_t lbl_conv = b->len;
        xb_patch_jcc16(b, jcv1, lbl_conv);
        xb_patch_jcc16(b, jcv2, lbl_conv);
        xb8(b, 0x30u); xb8(b, 0xDBu); // XOR BL, BL (bl=1 -> 32-bit)
        xb8(b, 0x26u); xb8(b, 0x8Au); xb8(b, 0x04u); // MOV AL, ES:[SI]
        if (fd) dr_inc_far(b, R_SI, false, ne);
        else    xb8(b, 0x46u);
        xb8(b, 0x3Cu); xb8(b, 'l');
        uint32_t jne_z = xb_jcc_placeholder(b, 5);
        xb8(b, 0xB3u); xb8(b, 1); // MOV BL, 1
        xb8(b, 0x26u); xb8(b, 0x8Au); xb8(b, 0x04u);
        if (fd) dr_inc_far(b, R_SI, false, ne);
        else    xb8(b, 0x46u);
        xb8(b, 0x3Cu); xb8(b, 'l');
        uint32_t jne_have1 = xb_jcc_placeholder(b, 5);
        xb8(b, 0x26u); xb8(b, 0x8Au); xb8(b, 0x04u);
        if (fd) dr_inc_far(b, R_SI, false, ne);
        else    xb8(b, 0x46u);
        uint32_t j_have1 = xb_jmp_placeholder(b);

        xb_patch_jcc16(b, jne_z, b->len);
        uint32_t jne_have2 = 0;
        xb8(b, 0x3Cu); xb8(b, 'z');
        jne_have2 = xb_jcc_placeholder(b, 5);
        if (fd) { xb8(b, 0xB3u); xb8(b, 1); } // size_t is 32-bit on far_data
        xb8(b, 0x26u); xb8(b, 0x8Au); xb8(b, 0x04u);
        if (fd) dr_inc_far(b, R_SI, false, ne);
        else    xb8(b, 0x46u);

        uint32_t lbl_have = b->len;
        xb_patch_jcc16(b, jne_have1, lbl_have);
        xb_patch_rel16(b, j_have1, lbl_have);
        xb_patch_jcc16(b, jne_have2, lbl_have);

        xb8(b, 0x3Cu); xb8(b, '%'); uint32_t j_pct = xb_jcc_placeholder(b, 4);
        xb8(b, 0x3Cu); xb8(b, 'c'); uint32_t j_c   = xb_jcc_placeholder(b, 4);
        xb8(b, 0x3Cu); xb8(b, 's'); uint32_t j_s   = xb_jcc_placeholder(b, 4);
        xb8(b, 0x3Cu); xb8(b, 'd'); uint32_t j_d1  = xb_jcc_placeholder(b, 4);
        xb8(b, 0x3Cu); xb8(b, 'i'); uint32_t j_d2  = xb_jcc_placeholder(b, 4);
        xb8(b, 0x3Cu); xb8(b, 'u'); uint32_t j_u   = xb_jcc_placeholder(b, 4);
        xb8(b, 0x3Cu); xb8(b, 'x'); uint32_t j_x   = xb_jcc_placeholder(b, 4);
        xb8(b, 0x3Cu); xb8(b, 'X'); uint32_t j_xu  = xb_jcc_placeholder(b, 4);
        xb8(b, 0x3Cu); xb8(b, 'o'); uint32_t j_o   = xb_jcc_placeholder(b, 4);
        xb8(b, 0x3Cu); xb8(b, 'p'); uint32_t j_p   = xb_jcc_placeholder(b, 4);
        // unknown / literal
        xb_patch_jcc16(b, jne_lit, b->len);
        xb_patch_jcc16(b, j_pct, b->len);
        xb8(b, 0x88u); xb8(b, 0xC2u); // MOV DL, AL
        dr_call_near(b, L_putc);
        uint32_t j1 = xb_jmp_placeholder(b); xb_patch_rel16(b, j1, lp);

        // %c
        xb_patch_jcc16(b, j_c, b->len);
        xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x05u); // MOV AX, SS:[DI]
        xb8(b, 0x83u); xb8(b, 0xC7u); xb8(b, 2);     // ADD DI, 2
        xb8(b, 0x88u); xb8(b, 0xC2u);                // MOV DL, AL
        dr_call_near(b, L_putc);
        uint32_t j2 = xb_jmp_placeholder(b); xb_patch_rel16(b, j2, lp);

        // %s
        xb_patch_jcc16(b, j_s, b->len);
        if (fd) {
            xb8(b, 0x06u); // PUSH ES (save fmt seg)
            xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x1Du);                // MOV BX, SS:[DI]
            xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x45u); xb8(b, 2);     // MOV AX, SS:[DI+2]
            xb8(b, 0x83u); xb8(b, 0xC7u); xb8(b, 4);                    // ADD DI, 4
            xb8(b, 0x8Eu); xb8(b, 0xC0u);                               // MOV ES, AX
            dr_call_near(b, L_puts_es_bx);
            xb8(b, 0x07u); // POP ES
        } else {
            xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x1Du); // MOV BX, SS:[DI]
            xb8(b, 0x83u); xb8(b, 0xC7u); xb8(b, 2);
            dr_call_near(b, L_puts_es_bx);
        }
        uint32_t j3 = xb_jmp_placeholder(b); xb_patch_rel16(b, j3, lp);

        // %d / %i
        xb_patch_jcc16(b, j_d1, b->len);
        xb_patch_jcc16(b, j_d2, b->len);
        xb8(b, 0x84u); xb8(b, 0xDBu); // TEST BL, BL
        uint32_t jnz_ld = xb_jcc_placeholder(b, 5);
        xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x05u); // MOV AX, SS:[DI]
        xb8(b, 0x83u); xb8(b, 0xC7u); xb8(b, 2);
        xb_cwd(b);
        uint32_t j_ds = xb_jmp_placeholder(b);
        xb_patch_jcc16(b, jnz_ld, b->len);
        xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x05u);
        xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x55u); xb8(b, 2); // MOV DX, SS:[DI+2]
        xb8(b, 0x83u); xb8(b, 0xC7u); xb8(b, 4);
        xb_patch_rel16(b, j_ds, b->len);
        dr_call_near(b, L_put_s32);
        uint32_t j4 = xb_jmp_placeholder(b); xb_patch_rel16(b, j4, lp);

        // Helper block for unsigned formats (%u, %x, %X, %o)
        // %u
        xb_patch_jcc16(b, j_u, b->len);
        xb8(b, 0x84u); xb8(b, 0xDBu);
        uint32_t jnz_lu = xb_jcc_placeholder(b, 5);
        xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x05u);
        xb8(b, 0x83u); xb8(b, 0xC7u); xb8(b, 2);
        xb_alu_rr(b, 0x31u, R_DX, R_DX);
        uint32_t j_u1 = xb_jmp_placeholder(b);
        xb_patch_jcc16(b, jnz_lu, b->len);
        xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x05u);
        xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x55u); xb8(b, 2);
        xb8(b, 0x83u); xb8(b, 0xC7u); xb8(b, 4);
        xb_patch_rel16(b, j_u1, b->len);
        xb_mov_reg_imm16(b, R_BX, 10);
        xb8(b, 0x30u); xb8(b, 0xEDu);
        dr_call_near(b, L_put_u32);
        uint32_t j5 = xb_jmp_placeholder(b); xb_patch_rel16(b, j5, lp);

        // %x
        xb_patch_jcc16(b, j_x, b->len);
        xb8(b, 0x84u); xb8(b, 0xDBu);
        uint32_t jnz_lx = xb_jcc_placeholder(b, 5);
        xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x05u);
        xb8(b, 0x83u); xb8(b, 0xC7u); xb8(b, 2);
        xb_alu_rr(b, 0x31u, R_DX, R_DX);
        uint32_t j_x1 = xb_jmp_placeholder(b);
        xb_patch_jcc16(b, jnz_lx, b->len);
        xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x05u);
        xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x55u); xb8(b, 2);
        xb8(b, 0x83u); xb8(b, 0xC7u); xb8(b, 4);
        xb_patch_rel16(b, j_x1, b->len);
        xb_mov_reg_imm16(b, R_BX, 16);
        xb8(b, 0x30u); xb8(b, 0xEDu);
        dr_call_near(b, L_put_u32);
        uint32_t j6 = xb_jmp_placeholder(b); xb_patch_rel16(b, j6, lp);

        // %X
        xb_patch_jcc16(b, j_xu, b->len);
        xb8(b, 0x84u); xb8(b, 0xDBu);
        uint32_t jnz_lxu = xb_jcc_placeholder(b, 5);
        xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x05u);
        xb8(b, 0x83u); xb8(b, 0xC7u); xb8(b, 2);
        xb_alu_rr(b, 0x31u, R_DX, R_DX);
        uint32_t j_xu1 = xb_jmp_placeholder(b);
        xb_patch_jcc16(b, jnz_lxu, b->len);
        xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x05u);
        xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x55u); xb8(b, 2);
        xb8(b, 0x83u); xb8(b, 0xC7u); xb8(b, 4);
        xb_patch_rel16(b, j_xu1, b->len);
        xb_mov_reg_imm16(b, R_BX, 16);
        xb8(b, 0xB5u); xb8(b, 1); // MOV CH, 1
        dr_call_near(b, L_put_u32);
        uint32_t j7 = xb_jmp_placeholder(b); xb_patch_rel16(b, j7, lp);

        // %o
        xb_patch_jcc16(b, j_o, b->len);
        xb8(b, 0x84u); xb8(b, 0xDBu);
        uint32_t jnz_lo = xb_jcc_placeholder(b, 5);
        xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x05u);
        xb8(b, 0x83u); xb8(b, 0xC7u); xb8(b, 2);
        xb_alu_rr(b, 0x31u, R_DX, R_DX);
        uint32_t j_o1 = xb_jmp_placeholder(b);
        xb_patch_jcc16(b, jnz_lo, b->len);
        xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x05u);
        xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x55u); xb8(b, 2);
        xb8(b, 0x83u); xb8(b, 0xC7u); xb8(b, 4);
        xb_patch_rel16(b, j_o1, b->len);
        xb_mov_reg_imm16(b, R_BX, 8);
        xb8(b, 0x30u); xb8(b, 0xEDu);
        dr_call_near(b, L_put_u32);
        uint32_t j8 = xb_jmp_placeholder(b); xb_patch_rel16(b, j8, lp);

        // %p
        xb_patch_jcc16(b, j_p, b->len);
        xb8(b, 0xB2u); xb8(b, '0'); dr_call_near(b, L_putc);
        xb8(b, 0xB2u); xb8(b, 'x'); dr_call_near(b, L_putc);
        xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x05u);
        if (fd) {
            xb8(b, 0x36u); xb8(b, 0x8Bu); xb8(b, 0x55u); xb8(b, 2);
            xb8(b, 0x83u); xb8(b, 0xC7u); xb8(b, 4);
        } else {
            xb_alu_rr(b, 0x31u, R_DX, R_DX);
            xb8(b, 0x83u); xb8(b, 0xC7u); xb8(b, 2);
        }
        xb_mov_reg_imm16(b, R_BX, 16);
        xb8(b, 0x30u); xb8(b, 0xEDu);
        dr_call_near(b, L_put_u32);
        uint32_t j9 = xb_jmp_placeholder(b); xb_patch_rel16(b, j9, lp);

        xb_patch_jcc16(b, jz_done, b->len);
        xb_alu_rr(b, 0x31u, R_AX, R_AX);
        xb8(b, 0x07u); // POP ES
        xb_pop_reg(b, R_DX);
        xb_pop_reg(b, R_CX);
        xb_pop_reg(b, R_BX);
        xb_pop_reg(b, R_DI);
        xb_pop_reg(b, R_SI);
        dr_leave_ret(b, fc);
    }

    // ---- Public: udiv32 / sdiv32 ----
    const uint32_t L_udiv32 = b->len;
    x86_dyn_rt_add(c, "udiv32", L_udiv32);
    {
        dr_enter(b);
        xb_sub_sp_imm16(b, 12);
        xb8(b, 0xC7u); xb8(b, 0x46u); xb8(b, (uint8_t)-12); xb16(b, 0);
        xb8(b, 0xC7u); xb8(b, 0x46u); xb8(b, (uint8_t)-10); xb16(b, 0);
        xb8(b, 0xC7u); xb8(b, 0x46u); xb8(b, (uint8_t)-8);  xb16(b, 0);
        xb8(b, 0xC7u); xb8(b, 0x46u); xb8(b, (uint8_t)-6);  xb16(b, 0);
        xb8(b, 0xC7u); xb8(b, 0x46u); xb8(b, (uint8_t)-2);  xb16(b, 32);
        dr_mov_r_bp8(b, R_AX, ab);
        dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 2));
        uint32_t lp = b->len;
        xb8(b, 0xD1u); xb8(b, 0xE0u); // SHL AX, 1
        xb8(b, 0xD1u); xb8(b, 0xD2u); // RCL DX, 1
        xb8(b, 0xC7u); xb8(b, 0x46u); xb8(b, (uint8_t)-4); xb16(b, 0);
        xb8(b, 0xD1u); xb8(b, 0x56u); xb8(b, (uint8_t)-8); // RCL word [bp-8], 1
        xb8(b, 0xD1u); xb8(b, 0x56u); xb8(b, (uint8_t)-6); // RCL word [bp-6], 1
        xb8(b, 0x83u); xb8(b, 0x56u); xb8(b, (uint8_t)-4); xb8(b, 0); // ADC [bp-4], 0
        xb8(b, 0xD1u); xb8(b, 0x66u); xb8(b, (uint8_t)-12); // SHL [bp-12], 1
        xb8(b, 0xD1u); xb8(b, 0x56u); xb8(b, (uint8_t)-10); // RCL [bp-10], 1
        xb8(b, 0x83u); xb8(b, 0x7Eu); xb8(b, (uint8_t)-4); xb8(b, 0); // CMP [bp-4], 0
        uint32_t jne_take = xb_jcc_placeholder(b, 5);
        dr_mov_r_bp8(b, R_SI, -6);
        xb8(b, 0x3Bu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 6)); // CMP SI, [bp+ab+6]
        uint32_t jb_skip1 = xb_jcc_placeholder(b, 2);
        uint32_t ja_take  = xb_jcc_placeholder(b, 7);
        dr_mov_r_bp8(b, R_SI, -8);
        xb8(b, 0x3Bu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 4)); // CMP SI, [bp+ab+4]
        uint32_t jb_skip2 = xb_jcc_placeholder(b, 2);
        uint32_t lbl_take = b->len;
        xb_patch_jcc16(b, jne_take, lbl_take);
        xb_patch_jcc16(b, ja_take, lbl_take);
        dr_mov_r_bp8(b, R_SI, -8);
        xb8(b, 0x2Bu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 4)); // SUB SI, [bp+ab+4]
        dr_mov_r_bp8(b, R_DI, -6);
        xb8(b, 0x1Bu); xb8(b, 0x7Eu); xb8(b, (uint8_t)(ab + 6)); // SBB DI, [bp+ab+6]
        dr_mov_bp8_r(b, -8, R_SI);
        dr_mov_bp8_r(b, -6, R_DI);
        xb8(b, 0x83u); xb8(b, 0x4Eu); xb8(b, (uint8_t)-12); xb8(b, 1); // OR [bp-12], 1
        uint32_t lbl_skip = b->len;
        xb_patch_jcc16(b, jb_skip1, lbl_skip);
        xb_patch_jcc16(b, jb_skip2, lbl_skip);
        xb8(b, 0xFFu); xb8(b, 0x4Eu); xb8(b, (uint8_t)-2); // DEC word [bp-2]
        uint32_t jnz_lp = xb_jcc_placeholder(b, 5);
        xb_patch_jcc16(b, jnz_lp, lp);
        dr_mov_r_bp8(b, R_AX, -12);
        dr_mov_r_bp8(b, R_DX, -10);
        dr_mov_r_bp8(b, R_BX, -8);
        dr_mov_r_bp8(b, R_CX, -6);
        xb_add_sp_imm16(b, 12);
        dr_leave_ret(b, fc);
    }

    x86_dyn_rt_add(c, "sdiv32", b->len);
    {
        dr_enter(b);
        xb_sub_sp_imm16(b, 4);
        dr_mov_r_bp8(b, R_AX, (int8_t)(ab + 2));
        xb_alu_ax_imm16(b, 0x25u, 0x8000u);
        dr_mov_bp8_r(b, -4, R_AX);
        dr_mov_r_bp8(b, R_AX, (int8_t)(ab + 6));
        xb_alu_ax_imm16(b, 0x25u, 0x8000u);
        dr_mov_bp8_r(b, -2, R_AX);
        xb8(b, 0x83u); xb8(b, 0x7Eu); xb8(b, (uint8_t)-4); xb8(b, 0);
        uint32_t je_n = xb_jcc_placeholder(b, 4);
        xb8(b, 0xF7u); xb8(b, 0x56u); xb8(b, (uint8_t)ab);
        xb8(b, 0xF7u); xb8(b, 0x56u); xb8(b, (uint8_t)(ab + 2));
        xb8(b, 0x83u); xb8(b, 0x46u); xb8(b, (uint8_t)ab); xb8(b, 1);
        xb8(b, 0x83u); xb8(b, 0x56u); xb8(b, (uint8_t)(ab + 2)); xb8(b, 0);
        xb_patch_jcc16(b, je_n, b->len);
        xb8(b, 0x83u); xb8(b, 0x7Eu); xb8(b, (uint8_t)-2); xb8(b, 0);
        uint32_t je_d = xb_jcc_placeholder(b, 4);
        xb8(b, 0xF7u); xb8(b, 0x56u); xb8(b, (uint8_t)(ab + 4));
        xb8(b, 0xF7u); xb8(b, 0x56u); xb8(b, (uint8_t)(ab + 6));
        xb8(b, 0x83u); xb8(b, 0x46u); xb8(b, (uint8_t)(ab + 4)); xb8(b, 1);
        xb8(b, 0x83u); xb8(b, 0x56u); xb8(b, (uint8_t)(ab + 6)); xb8(b, 0);
        xb_patch_jcc16(b, je_d, b->len);
        xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 6));
        xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 4));
        xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 2));
        xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)ab);
        if (fc) xb8(b, 0x0Eu); // PUSH CS (so udiv32's RETF returns right here!)
        dr_call_near(b, L_udiv32);
        xb_add_sp_imm16(b, 8);
        dr_mov_r_bp8(b, R_SI, -4);
        xb8(b, 0x33u); xb8(b, 0x76u); xb8(b, (uint8_t)-2); // XOR SI, [bp-2]
        uint32_t jz_q = xb_jcc_placeholder(b, 4);
        xb8(b, 0xF7u); xb8(b, 0xD0u);
        xb8(b, 0xF7u); xb8(b, 0xD2u);
        xb_alu_ax_imm16(b, 0x05u, 1);
        xb8(b, 0x81u); xb8(b, 0xD2u); xb16(b, 0);
        xb_patch_jcc16(b, jz_q, b->len);
        xb8(b, 0x83u); xb8(b, 0x7Eu); xb8(b, (uint8_t)-4); xb8(b, 0);
        uint32_t je_r = xb_jcc_placeholder(b, 4);
        xb8(b, 0xF7u); xb8(b, 0xD3u); // NOT BX
        xb8(b, 0xF7u); xb8(b, 0xD1u); // NOT CX
        xb8(b, 0x83u); xb8(b, 0xC3u); xb8(b, 1); // ADD BX, 1
        xb8(b, 0x83u); xb8(b, 0xD1u); xb8(b, 0); // ADC CX, 0
        xb_patch_jcc16(b, je_r, b->len);
        xb_add_sp_imm16(b, 4);
        dr_leave_ret(b, fc);
    }

    // ---- Public: shl32 / lsr32 / asr32 ----
    x86_dyn_rt_add(c, "shl32", b->len);
    {
        dr_enter(b);
        dr_mov_r_bp8(b, R_CX, ab);
        dr_mov_r_bp8(b, R_AX, (int8_t)(ab + 2));
        dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 4));
        xb8(b, 0x83u); xb8(b, 0xF9u); xb8(b, 32);
        uint32_t jae_z = xb_jcc_placeholder(b, 3);
        uint32_t lp = b->len;
        xb_alu_rr(b, 0x09u, R_CX, R_CX);
        uint32_t jz_d = xb_jcc_placeholder(b, 4);
        xb8(b, 0xD1u); xb8(b, 0xE0u); // SHL AX, 1
        xb8(b, 0xD1u); xb8(b, 0xD2u); // RCL DX, 1
        xb8(b, 0x49u); // DEC CX
        uint32_t jlp = xb_jmp_placeholder(b); xb_patch_rel16(b, jlp, lp);
        xb_patch_jcc16(b, jae_z, b->len);
        xb_alu_rr(b, 0x31u, R_AX, R_AX);
        xb_alu_rr(b, 0x31u, R_DX, R_DX);
        xb_patch_jcc16(b, jz_d, b->len);
        dr_leave_ret(b, fc);
    }

    x86_dyn_rt_add(c, "lsr32", b->len);
    {
        dr_enter(b);
        dr_mov_r_bp8(b, R_CX, ab);
        dr_mov_r_bp8(b, R_AX, (int8_t)(ab + 2));
        dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 4));
        xb8(b, 0x83u); xb8(b, 0xF9u); xb8(b, 32);
        uint32_t jae_z = xb_jcc_placeholder(b, 3);
        uint32_t lp = b->len;
        xb_alu_rr(b, 0x09u, R_CX, R_CX);
        uint32_t jz_d = xb_jcc_placeholder(b, 4);
        xb8(b, 0xD1u); xb8(b, 0xEAu); // SHR DX, 1
        xb8(b, 0xD1u); xb8(b, 0xD8u); // RCR AX, 1
        xb8(b, 0x49u);
        uint32_t jlp = xb_jmp_placeholder(b); xb_patch_rel16(b, jlp, lp);
        xb_patch_jcc16(b, jae_z, b->len);
        xb_alu_rr(b, 0x31u, R_AX, R_AX);
        xb_alu_rr(b, 0x31u, R_DX, R_DX);
        xb_patch_jcc16(b, jz_d, b->len);
        dr_leave_ret(b, fc);
    }

    x86_dyn_rt_add(c, "asr32", b->len);
    {
        dr_enter(b);
        dr_mov_r_bp8(b, R_CX, ab);
        dr_mov_r_bp8(b, R_AX, (int8_t)(ab + 2));
        dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 4));
        xb8(b, 0x83u); xb8(b, 0xF9u); xb8(b, 32);
        uint32_t jae_sat = xb_jcc_placeholder(b, 3);
        uint32_t lp = b->len;
        xb_alu_rr(b, 0x09u, R_CX, R_CX);
        uint32_t jz_d = xb_jcc_placeholder(b, 4);
        xb8(b, 0xD1u); xb8(b, 0xFAu); // SAR DX, 1
        xb8(b, 0xD1u); xb8(b, 0xD8u); // RCR AX, 1
        xb8(b, 0x49u);
        uint32_t jlp = xb_jmp_placeholder(b); xb_patch_rel16(b, jlp, lp);
        xb_patch_jcc16(b, jae_sat, b->len);
        dr_mov_r_bp8(b, R_AX, (int8_t)(ab + 4));
        xb_mov_reg_imm16(b, R_CX, 15);
        xb8(b, 0xD3u); xb8(b, 0xF8u); // SAR AX, CL
        xb_mov_rr(b, R_DX, R_AX);
        xb_patch_jcc16(b, jz_d, b->len);
        dr_leave_ret(b, fc);
    }

    // ---- Heap: Win16 NE uses KERNEL GlobalAlloc/LocalAlloc; DOS MZ far_data uses paragraph heap ----
    if (ne && fd) {
        // Win16 FAR heap via KERNEL GlobalAlloc(GPTR=0x0040) / GlobalLock / GlobalReAlloc / GlobalFree
        const uint32_t L_malloc = b->len;
        x86_dyn_rt_add(c, "malloc", L_malloc);
        {
            dr_enter(b);
            dr_mov_r_bp8(b, R_AX, ab);
            dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 2));
            xb_mov_rr(b, R_CX, R_AX);
            xb_alu_rr(b, 0x09u, R_CX, R_DX);
            uint32_t jnz = xb_jcc_placeholder(b, 5);
            xb_mov_reg_imm16(b, R_AX, 1);
            xb_patch_jcc16(b, jnz, b->len);
            // GlobalAlloc(GPTR=0x0040, dwBytes) [PASCAL: flags, hi, lo]
            xb_mov_reg_imm16(b, R_CX, 0x0040u);
            xb_push_reg(b, R_CX);
            xb_push_reg(b, R_DX);
            xb_push_reg(b, R_AX);
            ne_emit_import_call(c, "KERNEL", 15);
            xb_alu_rr(b, 0x09u, R_AX, R_AX);
            uint32_t jz_fail = xb_jcc_placeholder(b, 4);
            xb_push_reg(b, R_AX);
            ne_emit_import_call(c, "KERNEL", 18); // GlobalLock(h) -> DX:AX
            uint32_t j_done = xb_jmp_placeholder(b);
            xb_patch_jcc16(b, jz_fail, b->len);
            xb_alu_rr(b, 0x31u, R_AX, R_AX);
            xb_alu_rr(b, 0x31u, R_DX, R_DX);
            xb_patch_rel16(b, j_done, b->len);
            dr_leave_ret(b, fc);
        }

        const uint32_t L_free = b->len;
        x86_dyn_rt_add(c, "free", L_free);
        {
            dr_enter(b);
            xb_push_reg(b, R_SI);
            dr_mov_r_bp8(b, R_AX, ab);
            dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 2));
            xb_alu_rr(b, 0x09u, R_AX, R_DX);
            uint32_t jz_d = xb_jcc_placeholder(b, 4);
            xb_push_reg(b, R_DX);
            ne_emit_import_call(c, "KERNEL", 21); // GlobalHandle(seg) -> AX
            xb_alu_rr(b, 0x09u, R_AX, R_AX);
            uint32_t jz_d2 = xb_jcc_placeholder(b, 4);
            xb_mov_rr(b, R_SI, R_AX);
            xb_push_reg(b, R_SI);
            ne_emit_import_call(c, "KERNEL", 19); // GlobalUnlock(h)
            xb_push_reg(b, R_SI);
            ne_emit_import_call(c, "KERNEL", 17); // GlobalFree(h)
            uint32_t ld = b->len;
            xb_patch_jcc16(b, jz_d, ld);
            xb_patch_jcc16(b, jz_d2, ld);
            xb_pop_reg(b, R_SI);
            dr_leave_ret(b, fc);
        }

        x86_dyn_rt_add(c, "calloc", b->len);
        {
            dr_enter(b);
            xb_push_reg(b, R_BX);
            xb_push_reg(b, R_CX);
            dr_mov_r_bp8(b, R_AX, ab);
            xb8(b, 0xF7u); xb8(b, 0x66u); xb8(b, (uint8_t)(ab + 4)); // MUL word [bp+ab+4]
            xb_mov_rr(b, R_BX, R_AX);
            xb_mov_rr(b, R_CX, R_DX);
            dr_mov_r_bp8(b, R_AX, ab);
            xb8(b, 0xF7u); xb8(b, 0x66u); xb8(b, (uint8_t)(ab + 6));
            xb_alu_rr(b, 0x01u, R_CX, R_AX);
            dr_mov_r_bp8(b, R_AX, (int8_t)(ab + 2));
            xb8(b, 0xF7u); xb8(b, 0x66u); xb8(b, (uint8_t)(ab + 4));
            xb_alu_rr(b, 0x01u, R_CX, R_AX);
            xb_push_reg(b, R_CX);
            xb_push_reg(b, R_BX);
            if (fc) xb8(b, 0x0Eu);
            dr_call_near(b, L_malloc); // GlobalAlloc(GPTR) already zeroes!
            xb_add_sp_imm16(b, 4);
            xb_pop_reg(b, R_CX);
            xb_pop_reg(b, R_BX);
            dr_leave_ret(b, fc);
        }

        x86_dyn_rt_add(c, "realloc", b->len);
        {
            dr_enter(b);
            xb_push_reg(b, R_SI);
            dr_mov_r_bp8(b, R_AX, ab);
            dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 2));
            xb_alu_rr(b, 0x09u, R_AX, R_DX);
            uint32_t jnz_p = xb_jcc_placeholder(b, 5);
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 6));
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 4));
            if (fc) xb8(b, 0x0Eu);
            dr_call_near(b, L_malloc);
            xb_add_sp_imm16(b, 4);
            uint32_t j_r1 = xb_jmp_placeholder(b);
            xb_patch_jcc16(b, jnz_p, b->len);
            dr_mov_r_bp8(b, R_AX, (int8_t)(ab + 4));
            dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 6));
            xb_alu_rr(b, 0x09u, R_AX, R_DX);
            uint32_t jnz_n = xb_jcc_placeholder(b, 5);
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 2));
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)ab);
            if (fc) xb8(b, 0x0Eu);
            dr_call_near(b, L_free);
            xb_add_sp_imm16(b, 4);
            xb_alu_rr(b, 0x31u, R_AX, R_AX);
            xb_alu_rr(b, 0x31u, R_DX, R_DX);
            uint32_t j_r2 = xb_jmp_placeholder(b);
            xb_patch_jcc16(b, jnz_n, b->len);
            dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 2));
            xb_push_reg(b, R_DX);
            ne_emit_import_call(c, "KERNEL", 21); // GlobalHandle(seg)
            xb_alu_rr(b, 0x09u, R_AX, R_AX);
            uint32_t jz_fail1 = xb_jcc_placeholder(b, 4);
            xb_mov_rr(b, R_SI, R_AX);
            xb_push_reg(b, R_SI);
            ne_emit_import_call(c, "KERNEL", 19); // GlobalUnlock(h)
            // GlobalReAlloc(h, dwBytes, GMEM_MOVEABLE|GMEM_ZEROINIT=0x0042) [PASCAL]
            xb_push_reg(b, R_SI);
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 6));
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 4));
            xb_mov_reg_imm16(b, R_AX, 0x0042u);
            xb_push_reg(b, R_AX);
            ne_emit_import_call(c, "KERNEL", 16);
            xb_alu_rr(b, 0x09u, R_AX, R_AX);
            uint32_t jz_fail2 = xb_jcc_placeholder(b, 4);
            xb_push_reg(b, R_AX);
            ne_emit_import_call(c, "KERNEL", 18); // GlobalLock(h)
            uint32_t j_r3 = xb_jmp_placeholder(b);
            uint32_t l_fail = b->len;
            xb_patch_jcc16(b, jz_fail1, l_fail);
            xb_patch_jcc16(b, jz_fail2, l_fail);
            xb_alu_rr(b, 0x31u, R_AX, R_AX);
            xb_alu_rr(b, 0x31u, R_DX, R_DX);
            uint32_t l_ret = b->len;
            xb_patch_rel16(b, j_r1, l_ret);
            xb_patch_rel16(b, j_r2, l_ret);
            xb_patch_rel16(b, j_r3, l_ret);
            xb_pop_reg(b, R_SI);
            dr_leave_ret(b, fc);
        }
    } else if (ne && !fd) {
        // Win16 NEAR heap (small/medium) via KERNEL LocalAlloc(0x0040) / LocalReAlloc / LocalFree
        x86_dyn_rt_add(c, "malloc", b->len);
        {
            dr_enter(b);
            dr_mov_r_bp8(b, R_AX, ab);
            xb_alu_rr(b, 0x09u, R_AX, R_AX);
            uint32_t jnz = xb_jcc_placeholder(b, 5);
            xb_mov_reg_imm16(b, R_AX, 1);
            xb_patch_jcc16(b, jnz, b->len);
            xb_mov_reg_imm16(b, R_DX, 0x0040u); // LMEM_FIXED | LMEM_ZEROINIT
            xb_push_reg(b, R_DX);
            xb_push_reg(b, R_AX);
            ne_emit_import_call(c, "KERNEL", 6); // LocalAlloc
            dr_leave_ret(b, fc);
        }
        x86_dyn_rt_add(c, "free", b->len);
        {
            dr_enter(b);
            dr_mov_r_bp8(b, R_AX, ab);
            xb_alu_rr(b, 0x09u, R_AX, R_AX);
            uint32_t jz = xb_jcc_placeholder(b, 4);
            xb_push_reg(b, R_AX);
            ne_emit_import_call(c, "KERNEL", 11); // LocalFree
            xb_patch_jcc16(b, jz, b->len);
            dr_leave_ret(b, fc);
        }
        x86_dyn_rt_add(c, "calloc", b->len);
        {
            dr_enter(b);
            dr_mov_r_bp8(b, R_AX, ab);
            xb8(b, 0xF7u); xb8(b, 0x66u); xb8(b, (uint8_t)(ab + 2));
            xb_alu_rr(b, 0x09u, R_AX, R_AX);
            uint32_t jnz = xb_jcc_placeholder(b, 5);
            xb_mov_reg_imm16(b, R_AX, 1);
            xb_patch_jcc16(b, jnz, b->len);
            xb_mov_reg_imm16(b, R_DX, 0x0040u);
            xb_push_reg(b, R_DX);
            xb_push_reg(b, R_AX);
            ne_emit_import_call(c, "KERNEL", 6);
            dr_leave_ret(b, fc);
        }
        x86_dyn_rt_add(c, "realloc", b->len);
        {
            dr_enter(b);
            dr_mov_r_bp8(b, R_AX, ab);
            xb_alu_rr(b, 0x09u, R_AX, R_AX);
            uint32_t jnz = xb_jcc_placeholder(b, 5);
            xb_mov_reg_imm16(b, R_DX, 0x0040u);
            xb_push_reg(b, R_DX);
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 2));
            ne_emit_import_call(c, "KERNEL", 6);
            uint32_t jr = xb_jmp_placeholder(b);
            xb_patch_jcc16(b, jnz, b->len);
            xb_push_reg(b, R_AX);
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 2));
            xb_mov_reg_imm16(b, R_DX, 0x0042u);
            xb_push_reg(b, R_DX);
            ne_emit_import_call(c, "KERNEL", 7); // LocalReAlloc
            xb_patch_rel16(b, jr, b->len);
            dr_leave_ret(b, fc);
        }
    } else if (fd) {
        // Heap block header at paragraph P (16 bytes):
        //   P:0000 = total_paras (header + data, >= 2)
        //   P:0002 = used (0 = free, 1 = used)
        //   P:0004 = req_lo (original byte count low)
        //   P:0006 = req_hi (original byte count high)
        // Returned pointer: (P + 1) : 0x0000
        // DGROUP variables: __x86_heap_cur (start para), __x86_heap_end (end para)

        const uint32_t L_malloc = b->len;
        x86_dyn_rt_add(c, "malloc", L_malloc);
        {
            dr_enter(b);
            xb_push_reg(b, R_BX);
            xb_push_reg(b, R_CX);
            xb_push_reg(b, R_SI);
            xb_push_reg(b, R_DI);
            xb8(b, 0x06u); // PUSH ES
            // AX = n_lo, DX = n_hi
            dr_mov_r_bp8(b, R_AX, ab);
            dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 2));
            // if n == 0, treat as 1 byte
            xb_mov_rr(b, R_CX, R_AX);
            xb_alu_rr(b, 0x09u, R_CX, R_DX);
            uint32_t jnz_nz = xb_jcc_placeholder(b, 5);
            xb_mov_reg_imm16(b, R_AX, 1);
            xb_patch_jcc16(b, jnz_nz, b->len);
            // reject n >= 0xF0000 (hi >= 0x000F)
            xb8(b, 0x83u); xb8(b, 0xFAu); xb8(b, 0x0Fu); // CMP DX, 0x0F
            uint32_t jae_fail1 = xb_jcc_placeholder(b, 3);
            // need_paras = ((n + 15) >> 4) + 1 -> BX
            xb_alu_ax_imm16(b, 0x05u, 15u);
            xb8(b, 0x83u); xb8(b, 0xD2u); xb8(b, 0); // ADC DX, 0
            xb8(b, 0xB1u); xb8(b, 4);
            xb8(b, 0xD3u); xb8(b, 0xE8u); // SHR AX, CL
            xb8(b, 0xB1u); xb8(b, 12);
            xb8(b, 0xD3u); xb8(b, 0xE2u); // SHL DX, CL
            xb_alu_rr(b, 0x09u, R_AX, R_DX);
            xb8(b, 0x40u);                // INC AX (+1 header para)
            xb_mov_rr(b, R_BX, R_AX);     // BX = need_paras
            // SI = [__x86_heap_cur], DI = [__x86_heap_end]
            xb8(b, 0xA1u); add_fix(c, b->len, X86_FIX_ABS16, false, "__x86_heap_cur", 0); xb16(b, 0);
            xb_mov_rr(b, R_SI, R_AX);
            xb8(b, 0xA1u); add_fix(c, b->len, X86_FIX_ABS16, false, "__x86_heap_end", 0); xb16(b, 0);
            xb_mov_rr(b, R_DI, R_AX);

            uint32_t lp_scan = b->len;
            xb_alu_rr(b, 0x39u, R_SI, R_DI); // CMP SI, DI
            uint32_t jae_fail2 = xb_jcc_placeholder(b, 3);
            xb8(b, 0x8Eu); xb8(b, 0xC6u); // MOV ES, SI
            xb8(b, 0x26u); xb8(b, 0x8Bu); xb8(b, 0x0Eu); xb16(b, 0); // MOV CX, ES:[0] (block_paras)
            xb_alu_rr(b, 0x09u, R_CX, R_CX);
            uint32_t jz_fail3 = xb_jcc_placeholder(b, 4);
            xb8(b, 0x26u); xb8(b, 0x83u); xb8(b, 0x3Eu); xb16(b, 2); xb8(b, 0); // CMP word ES:[2], 0
            uint32_t jne_next = xb_jcc_placeholder(b, 5);
            // Coalesce adjacent free blocks
            uint32_t lp_coal = b->len;
            xb_mov_rr(b, R_AX, R_SI);
            xb_alu_rr(b, 0x01u, R_AX, R_CX); // AX = next_para = SI + CX
            xb_alu_rr(b, 0x39u, R_AX, R_DI);
            uint32_t jae_coal_done = xb_jcc_placeholder(b, 3);
            xb8(b, 0x8Eu); xb8(b, 0xC0u); // MOV ES, AX
            xb8(b, 0x26u); xb8(b, 0x83u); xb8(b, 0x3Eu); xb16(b, 2); xb8(b, 0); // CMP word ES:[2], 0
            uint32_t jne_coal_done = xb_jcc_placeholder(b, 5);
            xb8(b, 0x26u); xb8(b, 0x8Bu); xb8(b, 0x16u); xb16(b, 0); // MOV DX, ES:[0]
            xb_alu_rr(b, 0x09u, R_DX, R_DX);
            uint32_t jz_coal_done = xb_jcc_placeholder(b, 4);
            xb_alu_rr(b, 0x01u, R_CX, R_DX); // CX += DX
            xb8(b, 0x8Eu); xb8(b, 0xC6u); // MOV ES, SI
            xb8(b, 0x26u); xb8(b, 0x89u); xb8(b, 0x0Eu); xb16(b, 0); // MOV ES:[0], CX
            uint32_t j_coal = xb_jmp_placeholder(b); xb_patch_rel16(b, j_coal, lp_coal);

            uint32_t lbl_coal_done = b->len;
            xb_patch_jcc16(b, jae_coal_done, lbl_coal_done);
            xb_patch_jcc16(b, jne_coal_done, lbl_coal_done);
            xb_patch_jcc16(b, jz_coal_done, lbl_coal_done);
            xb8(b, 0x8Eu); xb8(b, 0xC6u); // MOV ES, SI
            // Does CX >= BX?
            xb_alu_rr(b, 0x39u, R_CX, R_BX);
            uint32_t jb_next = xb_jcc_placeholder(b, 2);
            // Split if CX - BX >= 2
            xb_mov_rr(b, R_AX, R_CX);
            xb_alu_rr(b, 0x29u, R_AX, R_BX); // AX = rem_paras
            xb8(b, 0x83u); xb8(b, 0xF8u); xb8(b, 2);
            uint32_t jb_nosplit = xb_jcc_placeholder(b, 2);
            // Set current block size = BX
            xb8(b, 0x26u); xb8(b, 0x89u); xb8(b, 0x1Eu); xb16(b, 0); // MOV ES:[0], BX
            // Initialize remainder block at SI + BX
            xb_mov_rr(b, R_DX, R_SI);
            xb_alu_rr(b, 0x01u, R_DX, R_BX);
            xb8(b, 0x8Eu); xb8(b, 0xC2u); // MOV ES, DX
            xb8(b, 0x26u); xb8(b, 0xA3u); xb16(b, 0); // MOV ES:[0], AX
            xb8(b, 0x26u); xb8(b, 0xC7u); xb8(b, 0x06u); xb16(b, 2); xb16(b, 0); // MOV word ES:[2], 0
            xb8(b, 0x8Eu); xb8(b, 0xC6u); // MOV ES, SI
            xb_patch_jcc16(b, jb_nosplit, b->len);
            // Mark used & record requested byte size
            xb8(b, 0x26u); xb8(b, 0xC7u); xb8(b, 0x06u); xb16(b, 2); xb16(b, 1); // MOV word ES:[2], 1
            dr_mov_r_bp8(b, R_AX, ab);
            xb8(b, 0x26u); xb8(b, 0xA3u); xb16(b, 4); // MOV ES:[4], AX
            dr_mov_r_bp8(b, R_AX, (int8_t)(ab + 2));
            xb8(b, 0x26u); xb8(b, 0xA3u); xb16(b, 6); // MOV ES:[6], AX
            // Return DX = SI + 1, AX = 0
            xb_mov_rr(b, R_DX, R_SI);
            xb8(b, 0x42u); // INC DX
            xb_alu_rr(b, 0x31u, R_AX, R_AX);
            uint32_t j_ret = xb_jmp_placeholder(b);

            uint32_t lbl_next = b->len;
            xb_patch_jcc16(b, jne_next, lbl_next);
            xb_patch_jcc16(b, jb_next, lbl_next);
            xb_alu_rr(b, 0x01u, R_SI, R_CX); // SI += CX
            uint32_t j_scan = xb_jmp_placeholder(b); xb_patch_rel16(b, j_scan, lp_scan);

            uint32_t lbl_fail = b->len;
            xb_patch_jcc16(b, jae_fail1, lbl_fail);
            xb_patch_jcc16(b, jae_fail2, lbl_fail);
            xb_patch_jcc16(b, jz_fail3, lbl_fail);
            xb_alu_rr(b, 0x31u, R_AX, R_AX);
            xb_alu_rr(b, 0x31u, R_DX, R_DX);

            xb_patch_rel16(b, j_ret, b->len);
            xb8(b, 0x07u); // POP ES
            xb_pop_reg(b, R_DI);
            xb_pop_reg(b, R_SI);
            xb_pop_reg(b, R_CX);
            xb_pop_reg(b, R_BX);
            dr_leave_ret(b, fc);
        }

        const uint32_t L_free = b->len;
        x86_dyn_rt_add(c, "free", L_free);
        {
            dr_enter(b);
            xb_push_reg(b, R_BX);
            xb8(b, 0x06u); // PUSH ES
            dr_mov_r_bp8(b, R_AX, ab);
            dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 2));
            xb_alu_rr(b, 0x09u, R_AX, R_DX);
            uint32_t jz_d = xb_jcc_placeholder(b, 4);
            xb8(b, 0x4Au); // DEC DX (hdr_para = seg - 1)
            xb8(b, 0xA1u); add_fix(c, b->len, X86_FIX_ABS16, false, "__x86_heap_cur", 0); xb16(b, 0);
            xb_alu_rr(b, 0x39u, R_DX, R_AX);
            uint32_t jb_d = xb_jcc_placeholder(b, 2);
            xb8(b, 0xA1u); add_fix(c, b->len, X86_FIX_ABS16, false, "__x86_heap_end", 0); xb16(b, 0);
            xb_alu_rr(b, 0x39u, R_DX, R_AX);
            uint32_t jae_d = xb_jcc_placeholder(b, 3);
            xb8(b, 0x8Eu); xb8(b, 0xC2u); // MOV ES, DX
            xb8(b, 0x26u); xb8(b, 0xC7u); xb8(b, 0x06u); xb16(b, 2); xb16(b, 0); // MOV word ES:[2], 0
            uint32_t lbl_d = b->len;
            xb_patch_jcc16(b, jz_d, lbl_d);
            xb_patch_jcc16(b, jb_d, lbl_d);
            xb_patch_jcc16(b, jae_d, lbl_d);
            xb8(b, 0x07u);
            xb_pop_reg(b, R_BX);
            dr_leave_ret(b, fc);
        }

        // calloc(size_t nm, size_t sz)
        x86_dyn_rt_add(c, "calloc", b->len);
        {
            dr_enter(b);
            xb_push_reg(b, R_BX);
            xb_push_reg(b, R_CX);
            xb_push_reg(b, R_SI);
            xb_push_reg(b, R_DI);
            xb8(b, 0x06u); // PUSH ES
            // 32-bit multiply nm * sz -> DX:AX (low 32 bits; if both hi != 0 -> NULL)
            dr_mov_r_bp8(b, R_AX, (int8_t)(ab + 2)); // nm_hi
            xb_alu_rr(b, 0x09u, R_AX, R_AX);
            uint32_t jz_ok1 = xb_jcc_placeholder(b, 4);
            dr_mov_r_bp8(b, R_AX, (int8_t)(ab + 6)); // sz_hi
            xb_alu_rr(b, 0x09u, R_AX, R_AX);
            uint32_t jnz_null1 = xb_jcc_placeholder(b, 5);
            xb_patch_jcc16(b, jz_ok1, b->len);
            // prod = nm_lo * sz_lo + ((nm_lo * sz_hi + nm_hi * sz_lo) << 16)
            dr_mov_r_bp8(b, R_AX, ab);               // nm_lo
            xb8(b, 0xF7u); xb8(b, 0x66u); xb8(b, (uint8_t)(ab + 4)); // MUL word [bp+ab+4]
            xb_mov_rr(b, R_BX, R_AX);
            xb_mov_rr(b, R_CX, R_DX);
            dr_mov_r_bp8(b, R_AX, ab);
            xb8(b, 0xF7u); xb8(b, 0x66u); xb8(b, (uint8_t)(ab + 6));
            xb_alu_rr(b, 0x01u, R_CX, R_AX);
            dr_mov_r_bp8(b, R_AX, (int8_t)(ab + 2));
            xb8(b, 0xF7u); xb8(b, 0x66u); xb8(b, (uint8_t)(ab + 4));
            xb_alu_rr(b, 0x01u, R_CX, R_AX);
            // Call malloc(CX:BX)
            xb_push_reg(b, R_CX);
            xb_push_reg(b, R_BX);
            if (fc) xb8(b, 0x0Eu);
            dr_call_near(b, L_malloc);
            xb_add_sp_imm16(b, 4);
            xb_mov_rr(b, R_CX, R_AX);
            xb_alu_rr(b, 0x09u, R_CX, R_DX);
            uint32_t jz_null2 = xb_jcc_placeholder(b, 4);
            // Zero all allocated paragraphs (DX-1 header has total_paras at [0])
            xb_mov_rr(b, R_SI, R_DX); // SI = first data para (save for return)
            xb_mov_rr(b, R_BX, R_DX);
            xb8(b, 0x4Bu); // DEC BX
            xb8(b, 0x8Eu); xb8(b, 0xC3u); // MOV ES, BX
            xb8(b, 0x26u); xb8(b, 0x8Bu); xb8(b, 0x1Eu); xb16(b, 0); // MOV BX, ES:[0]
            xb8(b, 0x4Bu); // DEC BX (data_paras)
            xb_mov_rr(b, R_DX, R_SI); // DX = cur para
            xb8(b, 0xFCu); // CLD
            uint32_t lp_z = b->len;
            xb_alu_rr(b, 0x09u, R_BX, R_BX);
            uint32_t jz_zdone = xb_jcc_placeholder(b, 4);
            xb8(b, 0x8Eu); xb8(b, 0xC2u); // MOV ES, DX
            xb_alu_rr(b, 0x31u, R_DI, R_DI);
            xb_alu_rr(b, 0x31u, R_AX, R_AX);
            xb_mov_reg_imm16(b, R_CX, 8); // 8 words = 16 bytes = 1 paragraph
            xb8(b, 0xF3u); xb8(b, 0xABu); // REP STOSW
            xb8(b, 0x42u); // INC DX
            xb8(b, 0x4Bu); // DEC BX
            uint32_t jz_lp = xb_jmp_placeholder(b); xb_patch_rel16(b, jz_lp, lp_z);
            xb_patch_jcc16(b, jz_zdone, b->len);
            xb_mov_rr(b, R_DX, R_SI);
            xb_alu_rr(b, 0x31u, R_AX, R_AX);
            uint32_t j_done = xb_jmp_placeholder(b);
            uint32_t lbl_null = b->len;
            xb_patch_jcc16(b, jnz_null1, lbl_null);
            xb_patch_jcc16(b, jz_null2, lbl_null);
            xb_alu_rr(b, 0x31u, R_AX, R_AX);
            xb_alu_rr(b, 0x31u, R_DX, R_DX);
            xb_patch_rel16(b, j_done, b->len);
            xb8(b, 0x07u);
            xb_pop_reg(b, R_DI);
            xb_pop_reg(b, R_SI);
            xb_pop_reg(b, R_CX);
            xb_pop_reg(b, R_BX);
            dr_leave_ret(b, fc);
        }

        // realloc(void *p, size_t n)
        x86_dyn_rt_add(c, "realloc", b->len);
        {
            dr_enter(b);
            xb_push_reg(b, R_BX);
            xb_push_reg(b, R_CX);
            xb_push_reg(b, R_SI);
            xb_push_reg(b, R_DI);
            xb8(b, 0x06u); // PUSH ES
            // if p == NULL -> return malloc(n)
            dr_mov_r_bp8(b, R_AX, ab);
            dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 2));
            xb_alu_rr(b, 0x09u, R_AX, R_DX);
            uint32_t jnz_hasp = xb_jcc_placeholder(b, 5);
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 6));
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 4));
            if (fc) xb8(b, 0x0Eu);
            dr_call_near(b, L_malloc);
            xb_add_sp_imm16(b, 4);
            uint32_t j_ret1 = xb_jmp_placeholder(b);

            xb_patch_jcc16(b, jnz_hasp, b->len);
            // if n == 0 -> free(p); return NULL
            dr_mov_r_bp8(b, R_AX, (int8_t)(ab + 4));
            dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 6));
            xb_alu_rr(b, 0x09u, R_AX, R_DX);
            uint32_t jnz_hasn = xb_jcc_placeholder(b, 5);
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 2));
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)ab);
            if (fc) xb8(b, 0x0Eu);
            dr_call_near(b, L_free);
            xb_add_sp_imm16(b, 4);
            xb_alu_rr(b, 0x31u, R_AX, R_AX);
            xb_alu_rr(b, 0x31u, R_DX, R_DX);
            uint32_t j_ret2 = xb_jmp_placeholder(b);

            xb_patch_jcc16(b, jnz_hasn, b->len);
            // Allocate new block malloc(n)
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 6));
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 4));
            if (fc) xb8(b, 0x0Eu);
            dr_call_near(b, L_malloc);
            xb_add_sp_imm16(b, 4);
            xb_mov_rr(b, R_CX, R_AX);
            xb_alu_rr(b, 0x09u, R_CX, R_DX);
            uint32_t jz_ret3 = xb_jcc_placeholder(b, 4);
            // Save new ptr DX:AX in SI:DI
            xb_mov_rr(b, R_SI, R_DX);
            xb_mov_rr(b, R_DI, R_AX);
            // Read old_n from old block header (p_seg - 1)
            dr_mov_r_bp8(b, R_BX, (int8_t)(ab + 2));
            xb8(b, 0x4Bu); // DEC BX
            xb8(b, 0x8Eu); xb8(b, 0xC3u); // MOV ES, BX
            xb8(b, 0x26u); xb8(b, 0x8Bu); xb8(b, 0x06u); xb16(b, 4); // MOV AX, ES:[4] (old_lo)
            xb8(b, 0x26u); xb8(b, 0x8Bu); xb8(b, 0x16u); xb16(b, 6); // MOV DX, ES:[6] (old_hi)
            // copy_n = min(old_n, n) -> DX:AX
            dr_mov_r_bp8(b, R_BX, (int8_t)(ab + 4)); // n_lo
            dr_mov_r_bp8(b, R_CX, (int8_t)(ab + 6)); // n_hi
            xb_alu_rr(b, 0x39u, R_DX, R_CX);
            uint32_t jb_use_old = xb_jcc_placeholder(b, 2);
            uint32_t ja_use_new = xb_jcc_placeholder(b, 7);
            xb_alu_rr(b, 0x39u, R_AX, R_BX);
            uint32_t jbe_use_old = xb_jcc_placeholder(b, 6);
            xb_patch_jcc16(b, ja_use_new, b->len);
            xb_mov_rr(b, R_AX, R_BX);
            xb_mov_rr(b, R_DX, R_CX);
            uint32_t lbl_copy = b->len;
            xb_patch_jcc16(b, jb_use_old, lbl_copy);
            xb_patch_jcc16(b, jbe_use_old, lbl_copy);
            // memcpy(SI:DI, p, DX:AX)
            xb_push_reg(b, R_DX);
            xb_push_reg(b, R_AX);
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 2));
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)ab);
            xb_push_reg(b, R_SI);
            xb_push_reg(b, R_DI);
            if (fc) xb8(b, 0x0Eu);
            dr_call_near(b, L_memcpy);
            xb_add_sp_imm16(b, 12);
            // free(p)
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)(ab + 2));
            xb8(b, 0xFFu); xb8(b, 0x76u); xb8(b, (uint8_t)ab);
            if (fc) xb8(b, 0x0Eu);
            dr_call_near(b, L_free);
            xb_add_sp_imm16(b, 4);
            xb_mov_rr(b, R_DX, R_SI);
            xb_mov_rr(b, R_AX, R_DI);

            uint32_t lbl_ret = b->len;
            xb_patch_rel16(b, j_ret1, lbl_ret);
            xb_patch_rel16(b, j_ret2, lbl_ret);
            xb_patch_jcc16(b, jz_ret3, lbl_ret);
            xb8(b, 0x07u);
            xb_pop_reg(b, R_DI);
            xb_pop_reg(b, R_SI);
            xb_pop_reg(b, R_CX);
            xb_pop_reg(b, R_BX);
            dr_leave_ret(b, fc);
        }
    }

    // ---- Public: setjmp / longjmp ----
    x86_dyn_rt_add(c, "setjmp", b->len);
    {
        dr_enter(b);
        xb_push_reg(b, R_BX);
        xb_push_reg(b, R_SI);
        xb_push_reg(b, R_DI);
        xb8(b, 0x06u); // PUSH ES
        if (fd) {
            dr_les_r_bp8(b, R_BX, ab);
        } else {
            xb8(b, 0x1Eu); xb8(b, 0x07u);
            dr_mov_r_bp8(b, R_BX, ab);
        }
        // [ES:BX+0] = caller SP (= BP + 2)
        xb_mov_rr(b, R_AX, R_BP);
        xb_alu_ax_imm16(b, 0x05u, 2);
        xb8(b, 0x26u); xb8(b, 0x89u); xb8(b, 0x07u);                   // ES:[BX+0] = sp
        dr_mov_r_bp8(b, R_AX, 0);
        xb8(b, 0x26u); xb8(b, 0x89u); xb8(b, 0x47u); xb8(b, 2);        // ES:[BX+2] = saved BP
        dr_mov_r_bp8(b, R_AX, 2);
        xb8(b, 0x26u); xb8(b, 0x89u); xb8(b, 0x47u); xb8(b, 4);        // ES:[BX+4] = ret IP
        if (fc) {
            dr_mov_r_bp8(b, R_AX, 4);
            xb8(b, 0x26u); xb8(b, 0x89u); xb8(b, 0x47u); xb8(b, 12);   // ES:[BX+12] = ret CS
        }
        dr_mov_r_bp8(b, R_AX, -2);
        xb8(b, 0x26u); xb8(b, 0x89u); xb8(b, 0x47u); xb8(b, 6);        // ES:[BX+6] = BX
        dr_mov_r_bp8(b, R_AX, -4);
        xb8(b, 0x26u); xb8(b, 0x89u); xb8(b, 0x47u); xb8(b, 8);        // ES:[BX+8] = SI
        dr_mov_r_bp8(b, R_AX, -6);
        xb8(b, 0x26u); xb8(b, 0x89u); xb8(b, 0x47u); xb8(b, 10);       // ES:[BX+10] = DI
        xb8(b, 0x07u);
        xb_pop_reg(b, R_DI);
        xb_pop_reg(b, R_SI);
        xb_pop_reg(b, R_BX);
        xb_alu_rr(b, 0x31u, R_AX, R_AX);
        dr_leave_ret(b, fc);
    }

    x86_dyn_rt_add(c, "longjmp", b->len);
    {
        dr_enter(b);
        if (fd) {
            dr_les_r_bp8(b, R_BX, ab);
            dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 4));
        } else {
            xb8(b, 0x1Eu); xb8(b, 0x07u);
            dr_mov_r_bp8(b, R_BX, ab);
            dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 2));
        }
        xb8(b, 0x85u); xb8(b, 0xD2u); // TEST DX, DX
        uint32_t jnz_v = xb_jcc_placeholder(b, 5);
        xb_mov_reg_imm16(b, R_DX, 1);
        xb_patch_jcc16(b, jnz_v, b->len);
        xb8(b, 0x26u); xb8(b, 0x8Bu); xb8(b, 0x3Fu);                   // MOV DI, ES:[BX+0]
        xb8(b, 0x26u); xb8(b, 0x8Bu); xb8(b, 0x47u); xb8(b, 4);        // MOV AX, ES:[BX+4] (IP)
        xb8(b, 0x36u); xb8(b, 0x89u); xb8(b, 0x05u);                   // MOV SS:[DI], AX
        if (fc) {
            xb8(b, 0x26u); xb8(b, 0x8Bu); xb8(b, 0x47u); xb8(b, 12);   // MOV AX, ES:[BX+12] (CS)
            xb8(b, 0x36u); xb8(b, 0x89u); xb8(b, 0x45u); xb8(b, 2);    // MOV SS:[DI+2], AX
        }
        xb8(b, 0x26u); xb8(b, 0x8Bu); xb8(b, 0x6Fu); xb8(b, 2);        // MOV BP, ES:[BX+2]
        xb8(b, 0x26u); xb8(b, 0x8Bu); xb8(b, 0x4Fu); xb8(b, 6);        // MOV CX, ES:[BX+6]
        xb8(b, 0x26u); xb8(b, 0x8Bu); xb8(b, 0x77u); xb8(b, 8);        // MOV SI, ES:[BX+8]
        xb8(b, 0x26u); xb8(b, 0x8Bu); xb8(b, 0x47u); xb8(b, 10);       // MOV AX, ES:[BX+10]
        xb_mov_rr(b, R_SP, R_DI);
        xb_mov_rr(b, R_DI, R_AX);
        xb_mov_rr(b, R_BX, R_CX);
        xb_mov_rr(b, R_AX, R_DX);
        dr_ret(b, fc);
    }

    // ---- Public: DOS file I/O low-level (__sgcc_f_*) ----
    const uint32_t L_f_err_tail = b->len;
    uint32_t j_skip_tail = xb_jmp_placeholder(b);
    const uint32_t L_f_err = b->len;
    xb_mov_reg_imm16(b, R_AX, 0xFFFFu);
    const uint32_t L_f_ret = b->len;
    dr_leave_ret(b, fc);
    xb_patch_rel16(b, j_skip_tail, b->len);
    (void)L_f_err_tail;

    x86_dyn_rt_add(c, "__sgcc_f_open", b->len);
    {
        dr_enter(b);
        xb8(b, 0x1Eu); // PUSH DS
        if (fd) {
            dr_lds_r_bp8(b, R_DX, ab);
            xb_alu_rr(b, 0x31u, R_CX, R_CX);
            xb_mov_reg_imm16(b, R_AX, 0x3D00u);
            xb8(b, 0x83u); xb8(b, 0x7Eu); xb8(b, (uint8_t)(ab + 4)); xb8(b, 0);
        } else {
            dr_mov_r_bp8(b, R_DX, ab);
            xb_alu_rr(b, 0x31u, R_CX, R_CX);
            xb_mov_reg_imm16(b, R_AX, 0x3D00u);
            xb8(b, 0x83u); xb8(b, 0x7Eu); xb8(b, (uint8_t)(ab + 2)); xb8(b, 0);
        }
        uint32_t je_call = xb_jcc_placeholder(b, 4);
        xb_mov_reg_imm16(b, R_AX, 0x3C00u);
        xb_patch_jcc16(b, je_call, b->len);
        xb8(b, 0xCDu); xb8(b, 0x21u);
        xb8(b, 0x1Fu); // POP DS (flags unaffected)
        uint32_t jnc_ok = xb_jcc_placeholder(b, 3);
        xb_patch_jcc16(b, jnc_ok, L_f_ret);
        uint32_t je = xb_jmp_placeholder(b); xb_patch_rel16(b, je, L_f_err);
    }

    const uint32_t L_f_read = b->len;
    x86_dyn_rt_add(c, "__sgcc_f_read", L_f_read);
    xb8(b, 0xB4u); xb8(b, 0x3Fu);
    uint32_t j_rw = xb_jmp_placeholder(b);
    x86_dyn_rt_add(c, "__sgcc_f_write", b->len);
    xb8(b, 0xB4u); xb8(b, 0x40u);
    xb_patch_rel16(b, j_rw, b->len);
    {
        dr_enter(b);
        xb_push_reg(b, R_BX);
        xb8(b, 0x1Eu); // PUSH DS
        dr_mov_r_bp8(b, R_BX, ab);
        if (fd) {
            dr_lds_r_bp8(b, R_DX, (int8_t)(ab + 2));
            dr_mov_r_bp8(b, R_CX, (int8_t)(ab + 6));
        } else {
            dr_mov_r_bp8(b, R_DX, (int8_t)(ab + 2));
            dr_mov_r_bp8(b, R_CX, (int8_t)(ab + 4));
        }
        xb8(b, 0xCDu); xb8(b, 0x21u);
        xb8(b, 0x1Fu); // POP DS
        xb_pop_reg(b, R_BX);
        uint32_t jnc_ok = xb_jcc_placeholder(b, 3);
        xb_patch_jcc16(b, jnc_ok, L_f_ret);
        uint32_t je = xb_jmp_placeholder(b); xb_patch_rel16(b, je, L_f_err);
    }

    x86_dyn_rt_add(c, "__sgcc_f_close", b->len);
    {
        dr_enter(b);
        xb_push_reg(b, R_BX);
        dr_mov_r_bp8(b, R_BX, ab);
        xb8(b, 0xB4u); xb8(b, 0x3Eu);
        xb8(b, 0xCDu); xb8(b, 0x21u);
        xb_pop_reg(b, R_BX);
        uint32_t jc_e = xb_jcc_placeholder(b, 2);
        xb_patch_jcc16(b, jc_e, L_f_err);
        xb_alu_rr(b, 0x31u, R_AX, R_AX);
        uint32_t jr = xb_jmp_placeholder(b); xb_patch_rel16(b, jr, L_f_ret);
    }

    x86_dyn_rt_add(c, "__sgcc_f_remove", b->len);
    {
        dr_enter(b);
        xb8(b, 0x1Eu);
        if (fd) dr_lds_r_bp8(b, R_DX, ab);
        else    dr_mov_r_bp8(b, R_DX, ab);
        xb8(b, 0xB4u); xb8(b, 0x41u);
        xb8(b, 0xCDu); xb8(b, 0x21u);
        xb8(b, 0x1Fu);
        uint32_t jc_e = xb_jcc_placeholder(b, 2);
        xb_patch_jcc16(b, jc_e, L_f_err);
        xb_alu_rr(b, 0x31u, R_AX, R_AX);
        uint32_t jr = xb_jmp_placeholder(b); xb_patch_rel16(b, jr, L_f_ret);
    }

    x86_dyn_rt_add(c, "__sgcc_f_rename", b->len);
    {
        dr_enter(b);
        xb_push_reg(b, R_DI);
        xb8(b, 0x1Eu);
        xb8(b, 0x06u);
        if (fd) {
            dr_lds_r_bp8(b, R_DX, ab);
            dr_les_r_bp8(b, R_DI, (int8_t)(ab + 4));
        } else {
            xb8(b, 0x1Eu); xb8(b, 0x07u);
            dr_mov_r_bp8(b, R_DX, ab);
            dr_mov_r_bp8(b, R_DI, (int8_t)(ab + 2));
        }
        xb8(b, 0xB4u); xb8(b, 0x56u);
        xb8(b, 0xCDu); xb8(b, 0x21u);
        xb8(b, 0x07u);
        xb8(b, 0x1Fu);
        xb_pop_reg(b, R_DI);
        uint32_t jc_e = xb_jcc_placeholder(b, 2);
        xb_patch_jcc16(b, jc_e, L_f_err);
        xb_alu_rr(b, 0x31u, R_AX, R_AX);
        uint32_t jr = xb_jmp_placeholder(b); xb_patch_rel16(b, jr, L_f_ret);
    }

    // ---- Public: graphics bridge (gfx_*) ----
    static const struct { const char *name; uint8_t ah; uint8_t ah2; } k_gfx[] = {
        {"gfx_open",      0x61, 0},
        {"gfx_clear",     0x62, 0},
        {"gfx_pixel",     0x63, 0},
        {"gfx_line",      0x64, 0},
        {"gfx_fill_rect", 0x65, 0},
        {"gfx_palette",   0x66, 0},
        {"gfx_present",   0x67, 0},
        {"gfx_ms",        0x68, 0x69},
        {"gfx_key",       0x6A, 0},
        {"gfx_checksum",  0x6B, 0x6C},
    };
    for (size_t i = 0; i < sizeof(k_gfx) / sizeof(k_gfx[0]); i++) {
        x86_dyn_rt_add(c, k_gfx[i].name, b->len);
        dr_enter(b);
        dr_lea_r_bp8(b, R_BX, ab);
        xb_mov_reg_imm16(b, R_AX, (uint16_t)((uint16_t)k_gfx[i].ah << 8));
        xb8(b, 0xCDu); xb8(b, 0x21u);
        if (k_gfx[i].ah2) {
            xb_mov_rr(b, R_DI, R_AX);
            xb_mov_reg_imm16(b, R_AX, (uint16_t)((uint16_t)k_gfx[i].ah2 << 8));
            xb8(b, 0xCDu); xb8(b, 0x21u);
            xb_mov_rr(b, R_DX, R_AX);
            xb_mov_rr(b, R_AX, R_DI);
        }
        dr_leave_ret(b, fc);
    }
}
