// target_i386_rt.inc — 32-bit IA-32 runtime library (Linux ELF32 / Win32 PE32 / DOS32 LE / flat)
// Included by target_i386.c (MIT License)

// Helper: emit a PE32 IAT call: CALL DWORD PTR [iat(dll, sym)]
static void i386_emit_iat_call(i386_ctx_t *c, const char *dll, const char *sym) {
    char key[160];
    snprintf(key, sizeof key, "__imp_%s", sym);
    i386_ensure_import(c, key, dll, sym);
    b_u8(&c->code, 0xFF);
    b_u8(&c->code, 0x15); // CALL [disp32]
    i386_add_fixup(c, c->code.len, key, I386_FX_IAT32, 0);
    b_u32(&c->code, 0);
}

// Helper: reserve a 4-byte zeroed BSS slot for runtime state, returns symbol name
static void i386_rt_bss(i386_ctx_t *c, const char *name, uint32_t size) {
    if (i386_find_sym(c, name) >= 0) return;
    c->bss_len = (c->bss_len + 3u) & ~3u;
    i386_def_sym(c, name, I386_SEC_BSS, c->bss_len, false);
    c->bss_len += (size + 3u) & ~3u;
}

// Helper: initialize 80387 FPU with 53-bit IEEE-754 double precision (CW = 0x027F)
static void i386_emit_fninit_53(i386_ctx_t *c) {
    if (!c->has_fpu) return;
    b_u8(&c->code, 0xDB); b_u8(&c->code, 0xE3);             // FNINIT
    b_u8(&c->code, 0x68); b_u32(&c->code, 0x027Fu);         // PUSH 0x027F
    b_u8(&c->code, 0xD9); b_u8(&c->code, 0x2C); b_u8(&c->code, 0x24); // FLDCW [ESP]
    i386_add_r_imm(&c->code, R32_ESP, 4);
}

// ---- _start (entry point per output format) ----
static void i386_emit_startup(i386_ctx_t *c, bool has_main, bool has_winmain,
                              bool has_dllmain, bool is_dll,
                              bool winmain_stdcall, bool dllmain_stdcall) {
    i386_def_sym(c, "_start", I386_SEC_TEXT, c->code.len, true);

    if (c->fmt == I386_FMT_PE32 && is_dll) {
        // BOOL WINAPI DllMainCRTStartup(HINSTANCE hinst, DWORD reason, LPVOID res)
        i386_emit_fninit_53(c);
        if (has_dllmain) {
            // Forward 3 stdcall args [ESP+12], [ESP+8], [ESP+4]
            // PUSH DWORD [ESP+12] -> FF 74 24 0C (3 times since ESP decreases by 4 each time!)
            for (int k = 0; k < 3; k++) {
                b_u8(&c->code, 0xFF); b_u8(&c->code, 0x74);
                b_u8(&c->code, 0x24); b_u8(&c->code, 0x0C);
            }
            i386_call_sym(c, "DllMain");
            if (!dllmain_stdcall) i386_add_r_imm(&c->code, R32_ESP, 12);
        } else {
            i386_mov_r_imm(&c->code, R32_EAX, 1);
        }
        b_u8(&c->code, 0xC2); b_u16(&c->code, 12); // RET 12
        return;
    }

    i386_emit_fninit_53(c);

    if (c->fmt == I386_FMT_ELF32) {
        // Linux i386 ABI: [ESP] = argc, [ESP+4] = argv[0]
        // MOV EAX, [ESP]
        i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 0);
        // LEA ECX, [ESP+4]
        i386_lea_r_disp(&c->code, R32_ECX, R32_ESP, 4);
        i386_push_r(&c->code, R32_ECX); // argv
        i386_push_r(&c->code, R32_EAX); // argc
        i386_call_sym(c, "main");
        i386_add_r_imm(&c->code, R32_ESP, 8);
        // sys_exit(EAX): MOV EBX, EAX; MOV EAX, 1; INT 0x80
        i386_mov_rr(&c->code, R32_EBX, R32_EAX);
        i386_mov_r_imm(&c->code, R32_EAX, 1);
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x80);
        b_u8(&c->code, 0xF4); // HLT
        return;
    }

    if (c->fmt == I386_FMT_PE32) {
        if (has_winmain && !has_main) {
            // hInst = GetModuleHandleA(NULL)
            b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
            i386_emit_iat_call(c, "KERNEL32.dll", "GetModuleHandleA");
            i386_mov_rr(&c->code, R32_EBX, R32_EAX);
            // cmd = GetCommandLineA()
            i386_emit_iat_call(c, "KERNEL32.dll", "GetCommandLineA");
            i386_mov_rr(&c->code, R32_ESI, R32_EAX);
            // WinMain(hInst, NULL, cmd, SW_SHOWNORMAL=1)
            b_u8(&c->code, 0x6A); b_u8(&c->code, 1); // nCmdShow
            i386_push_r(&c->code, R32_ESI);          // lpCmdLine
            b_u8(&c->code, 0x6A); b_u8(&c->code, 0); // hPrevInstance
            i386_push_r(&c->code, R32_EBX);          // hInstance
            i386_call_sym(c, "WinMain");
            if (!winmain_stdcall) i386_add_r_imm(&c->code, R32_ESP, 16);
        } else {
            b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
            b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
            i386_call_sym(c, "main");
            i386_add_r_imm(&c->code, R32_ESP, 8);
        }
        i386_push_r(&c->code, R32_EAX);
        i386_emit_iat_call(c, "KERNEL32.dll", "ExitProcess");
        b_u8(&c->code, 0xF4);
        return;
    }

    if (c->fmt == I386_FMT_DOS32) {
        b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
        b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
        i386_call_sym(c, "main");
        i386_add_r_imm(&c->code, R32_ESP, 8);
        // MOV AH, 0x4C; INT 0x21 (AL = exit code)
        b_u8(&c->code, 0xB4); b_u8(&c->code, 0x4C);
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x21);
        b_u8(&c->code, 0xF4);
        return;
    }

    // I386_FMT_FLAT
    b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
    b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
    i386_call_sym(c, "main");
    i386_add_r_imm(&c->code, R32_ESP, 8);
    b_u8(&c->code, 0xC3); // RET
}

// ---- putchar(int c) ----
static void i386_rt_putchar(i386_ctx_t *c) {
    i386_def_sym(c, "putchar", I386_SEC_TEXT, c->code.len, true);
    if (c->fmt == I386_FMT_ELF32) {
        // Save EBX (callee-saved!)
        i386_push_r(&c->code, R32_EBX);
        // Character is at [ESP+8] (after saved EBX + retaddr)
        // LEA ECX, [ESP+8]; MOV EAX, 4; MOV EBX, 1; MOV EDX, 1; INT 0x80
        i386_lea_r_disp(&c->code, R32_ECX, R32_ESP, 8);
        i386_mov_r_imm(&c->code, R32_EAX, 4);
        i386_mov_r_imm(&c->code, R32_EBX, 1);
        i386_mov_r_imm(&c->code, R32_EDX, 1);
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x80);
        // Return (unsigned char)ch
        b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); // MOVZX EAX, BYTE [ESP+8]
        b_u8(&c->code, 0x44); b_u8(&c->code, 0x24); b_u8(&c->code, 0x08);
        i386_pop_r(&c->code, R32_EBX);
        b_u8(&c->code, 0xC3);
    } else if (c->fmt == I386_FMT_PE32) {
        // EBP frame: [EBP+8] = ch, [EBP-4] = written
        i386_push_r(&c->code, R32_EBP);
        i386_mov_rr(&c->code, R32_EBP, R32_ESP);
        i386_sub_r_imm(&c->code, R32_ESP, 4);
        // GetStdHandle(STD_OUTPUT_HANDLE = -11)
        b_u8(&c->code, 0x6A); b_u8(&c->code, (uint8_t)-11);
        i386_emit_iat_call(c, "KERNEL32.dll", "GetStdHandle");
        // WriteFile(EAX, &ch, 1, &written, NULL)
        b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
        i386_lea_r_disp(&c->code, R32_ECX, R32_EBP, -4);
        i386_push_r(&c->code, R32_ECX);
        b_u8(&c->code, 0x6A); b_u8(&c->code, 1);
        i386_lea_r_disp(&c->code, R32_ECX, R32_EBP, 8);
        i386_push_r(&c->code, R32_ECX);
        i386_push_r(&c->code, R32_EAX);
        i386_emit_iat_call(c, "KERNEL32.dll", "WriteFile");
        b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); // MOVZX EAX, BYTE [EBP+8]
        b_u8(&c->code, 0x45); b_u8(&c->code, 0x08);
        i386_mov_rr(&c->code, R32_ESP, R32_EBP);
        i386_pop_r(&c->code, R32_EBP);
        b_u8(&c->code, 0xC3);
    } else if (c->fmt == I386_FMT_DOS32) {
        // MOV DL, [ESP+4]; MOV AH, 2; INT 0x21; MOVZX EAX, BYTE [ESP+4]; RET
        b_u8(&c->code, 0x8A); b_u8(&c->code, 0x54); b_u8(&c->code, 0x24); b_u8(&c->code, 0x04);
        b_u8(&c->code, 0xB4); b_u8(&c->code, 0x02);
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x21);
        b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6);
        b_u8(&c->code, 0x44); b_u8(&c->code, 0x24); b_u8(&c->code, 0x04);
        b_u8(&c->code, 0xC3);
    } else {
        b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6);
        b_u8(&c->code, 0x44); b_u8(&c->code, 0x24); b_u8(&c->code, 0x04);
        b_u8(&c->code, 0xC3);
    }
}

// ---- getchar(void) ----
static void i386_rt_getchar(i386_ctx_t *c) {
    i386_def_sym(c, "getchar", I386_SEC_TEXT, c->code.len, true);
    if (c->fmt == I386_FMT_ELF32) {
        i386_push_r(&c->code, R32_EBX);
        i386_sub_r_imm(&c->code, R32_ESP, 4);
        i386_mov_r_imm(&c->code, R32_EAX, 3); // sys_read
        i386_mov_r_imm(&c->code, R32_EBX, 0); // stdin
        i386_mov_rr(&c->code, R32_ECX, R32_ESP);
        i386_mov_r_imm(&c->code, R32_EDX, 1);
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x80);
        // CMP EAX, 1; JNE eof
        i386_cmp_r_imm(&c->code, R32_EAX, 1);
        uint32_t j_eof = i386_jcc_rel32(&c->code, CC_NE);
        b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); // MOVZX EAX, BYTE [ESP]
        b_u8(&c->code, 0x04); b_u8(&c->code, 0x24);
        uint32_t j_done = i386_jmp_rel32(&c->code);
        i386_patch_rel32(&c->code, j_eof, c->code.len);
        i386_mov_r_imm(&c->code, R32_EAX, (uint32_t)-1);
        i386_patch_rel32(&c->code, j_done, c->code.len);
        i386_add_r_imm(&c->code, R32_ESP, 4);
        i386_pop_r(&c->code, R32_EBX);
        b_u8(&c->code, 0xC3);
    } else if (c->fmt == I386_FMT_PE32) {
        i386_push_r(&c->code, R32_EBP);
        i386_mov_rr(&c->code, R32_EBP, R32_ESP);
        i386_sub_r_imm(&c->code, R32_ESP, 8); // [EBP-4]=ch, [EBP-8]=nread
        b_u8(&c->code, 0x6A); b_u8(&c->code, (uint8_t)-10);
        i386_emit_iat_call(c, "KERNEL32.dll", "GetStdHandle");
        b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
        i386_lea_r_disp(&c->code, R32_ECX, R32_EBP, -8);
        i386_push_r(&c->code, R32_ECX);
        b_u8(&c->code, 0x6A); b_u8(&c->code, 1);
        i386_lea_r_disp(&c->code, R32_ECX, R32_EBP, -4);
        i386_push_r(&c->code, R32_ECX);
        i386_push_r(&c->code, R32_EAX);
        i386_emit_iat_call(c, "KERNEL32.dll", "ReadFile");
        i386_mov_r_rm(&c->code, R32_ECX, R32_EBP, -8);
        i386_cmp_r_imm(&c->code, R32_ECX, 1);
        uint32_t j_eof = i386_jcc_rel32(&c->code, CC_NE);
        b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6);
        b_u8(&c->code, 0x45); b_u8(&c->code, 0xFC); // [EBP-4]
        uint32_t j_done = i386_jmp_rel32(&c->code);
        i386_patch_rel32(&c->code, j_eof, c->code.len);
        i386_mov_r_imm(&c->code, R32_EAX, (uint32_t)-1);
        i386_patch_rel32(&c->code, j_done, c->code.len);
        i386_mov_rr(&c->code, R32_ESP, R32_EBP);
        i386_pop_r(&c->code, R32_EBP);
        b_u8(&c->code, 0xC3);
    } else if (c->fmt == I386_FMT_DOS32) {
        b_u8(&c->code, 0xB4); b_u8(&c->code, 0x08);
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x21);
        b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); b_u8(&c->code, 0xC0); // MOVZX EAX, AL
        b_u8(&c->code, 0xC3);
    } else {
        i386_mov_r_imm(&c->code, R32_EAX, (uint32_t)-1);
        b_u8(&c->code, 0xC3);
    }
}

// ---- exit(int code) / abort(void) ----
static void i386_rt_exit(i386_ctx_t *c) {
    i386_def_sym(c, "exit", I386_SEC_TEXT, c->code.len, true);
    if (c->fmt == I386_FMT_ELF32) {
        i386_mov_r_rm(&c->code, R32_EBX, R32_ESP, 4);
        i386_mov_r_imm(&c->code, R32_EAX, 1);
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x80);
        b_u8(&c->code, 0xF4);
    } else if (c->fmt == I386_FMT_PE32) {
        i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 4);
        i386_push_r(&c->code, R32_EAX);
        i386_emit_iat_call(c, "KERNEL32.dll", "ExitProcess");
        b_u8(&c->code, 0xF4);
    } else if (c->fmt == I386_FMT_DOS32) {
        i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 4);
        b_u8(&c->code, 0xB4); b_u8(&c->code, 0x4C);
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x21);
        b_u8(&c->code, 0xF4);
    } else {
        b_u8(&c->code, 0xF4);
    }
}

static void i386_rt_abort(i386_ctx_t *c) {
    i386_def_sym(c, "abort", I386_SEC_TEXT, c->code.len, true);
    b_u8(&c->code, 0x68); b_u32(&c->code, 134);
    i386_call_sym(c, "exit");
    b_u8(&c->code, 0xF4);
}

// ---- puts(const char *s) ----
static void i386_rt_puts(i386_ctx_t *c) {
    i386_def_sym(c, "puts", I386_SEC_TEXT, c->code.len, true);
    i386_push_r(&c->code, R32_ESI);
    i386_mov_r_rm(&c->code, R32_ESI, R32_ESP, 8);
    uint32_t lp = c->code.len;
    b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); b_u8(&c->code, 0x06); // MOVZX EAX, BYTE [ESI]
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0); // TEST EAX, EAX
    uint32_t j_end = i386_jcc_rel32(&c->code, CC_E);
    i386_push_r(&c->code, R32_EAX);
    i386_call_sym(c, "putchar");
    i386_add_r_imm(&c->code, R32_ESP, 4);
    b_u8(&c->code, 0x46); // INC ESI
    uint32_t j_lp = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_lp, lp);
    i386_patch_rel32(&c->code, j_end, c->code.len);
    b_u8(&c->code, 0x6A); b_u8(&c->code, 10); // '\n'
    i386_call_sym(c, "putchar");
    i386_add_r_imm(&c->code, R32_ESP, 4);
    i386_mov_r_imm(&c->code, R32_EAX, 0);
    i386_pop_r(&c->code, R32_ESI);
    b_u8(&c->code, 0xC3);
}

// ---- Internal unsigned base print helper: __i386_putu(uint32_t val, uint32_t base, uint32_t upper) ----
static void i386_rt_putu(i386_ctx_t *c) {
    if (i386_find_sym(c, "__i386_putu") >= 0) return;
    i386_def_sym(c, "__i386_putu", I386_SEC_TEXT, c->code.len, false);
    // Stack buffer of 16 bytes on stack: [EBP-16 .. EBP-1]
    i386_push_r(&c->code, R32_EBP);
    i386_mov_rr(&c->code, R32_EBP, R32_ESP);
    i386_push_r(&c->code, R32_EBX);
    i386_push_r(&c->code, R32_ESI);
    i386_sub_r_imm(&c->code, R32_ESP, 20);
    // EAX = val ([EBP+8]), EBX = base ([EBP+12]), ESI = 0 (count)
    i386_mov_r_rm(&c->code, R32_EAX, R32_EBP, 8);
    i386_mov_r_rm(&c->code, R32_EBX, R32_EBP, 12);
    i386_xor_rr(&c->code, R32_ESI, R32_ESI);
    // do { EDX=0; DIV EBX; buf[ESI++] = digit; } while (EAX != 0)
    uint32_t lp = c->code.len;
    i386_xor_rr(&c->code, R32_EDX, R32_EDX);
    b_u8(&c->code, 0xF7); b_u8(&c->code, 0xF3); // DIV EBX -> EAX=q, EDX=r
    i386_cmp_r_imm(&c->code, R32_EDX, 10);
    uint32_t j_hex = i386_jcc_rel32(&c->code, CC_AE);
    i386_add_r_imm(&c->code, R32_EDX, '0');
    uint32_t j_st = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_hex, c->code.len);
    // Check upper ([EBP+16])
    i386_mov_r_rm(&c->code, R32_ECX, R32_EBP, 16);
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC9); // TEST ECX, ECX
    uint32_t j_lo = i386_jcc_rel32(&c->code, CC_E);
    i386_add_r_imm(&c->code, R32_EDX, 'A' - 10);
    uint32_t j_st2 = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_lo, c->code.len);
    i386_add_r_imm(&c->code, R32_EDX, 'a' - 10);
    i386_patch_rel32(&c->code, j_st, c->code.len);
    i386_patch_rel32(&c->code, j_st2, c->code.len);
    // MOV [ESP + ESI], DL -> 88 14 34
    b_u8(&c->code, 0x88); b_u8(&c->code, 0x14); b_u8(&c->code, 0x34);
    b_u8(&c->code, 0x46); // INC ESI
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0); // TEST EAX, EAX
    uint32_t j_lp = i386_jcc_rel32(&c->code, CC_NE);
    i386_patch_rel32(&c->code, j_lp, lp);
    // Print in reverse
    uint32_t pr = c->code.len;
    b_u8(&c->code, 0x4E); // DEC ESI
    b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); // MOVZX EAX, BYTE [ESP + ESI] -> 0F B6 04 34
    b_u8(&c->code, 0x04); b_u8(&c->code, 0x34);
    i386_push_r(&c->code, R32_EAX);
    i386_call_sym(c, "putchar");
    i386_add_r_imm(&c->code, R32_ESP, 4);
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xF6); // TEST ESI, ESI
    uint32_t j_pr = i386_jcc_rel32(&c->code, CC_NE);
    i386_patch_rel32(&c->code, j_pr, pr);
    i386_add_r_imm(&c->code, R32_ESP, 20);
    i386_pop_r(&c->code, R32_ESI);
    i386_pop_r(&c->code, R32_EBX);
    i386_pop_r(&c->code, R32_EBP);
    b_u8(&c->code, 0xC3);
}

// ---- putint(int n) ----
static void i386_rt_putint(i386_ctx_t *c) {
    i386_rt_putu(c);
    i386_def_sym(c, "putint", I386_SEC_TEXT, c->code.len, true);
    i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 4);
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
    uint32_t j_pos = i386_jcc_rel32(&c->code, CC_GE);
    i386_push_r(&c->code, R32_EAX);
    b_u8(&c->code, 0x6A); b_u8(&c->code, '-');
    i386_call_sym(c, "putchar");
    i386_add_r_imm(&c->code, R32_ESP, 4);
    i386_pop_r(&c->code, R32_EAX);
    b_u8(&c->code, 0xF7); b_u8(&c->code, 0xD8); // NEG EAX
    i386_patch_rel32(&c->code, j_pos, c->code.len);
    b_u8(&c->code, 0x6A); b_u8(&c->code, 0);  // upper=0
    b_u8(&c->code, 0x6A); b_u8(&c->code, 10); // base=10
    i386_push_r(&c->code, R32_EAX);
    i386_call_sym(c, "__i386_putu");
    i386_add_r_imm(&c->code, R32_ESP, 12);
    b_u8(&c->code, 0xC3);
}

// ---- Compact printf / __sgcc_rt_printf(const char *fmt, ...) ----
static void i386_rt_printf(i386_ctx_t *c, const char *sym_name) {
    i386_rt_putu(c);
    i386_def_sym(c, sym_name, I386_SEC_TEXT, c->code.len, true);
    i386_push_r(&c->code, R32_EBP);
    i386_mov_rr(&c->code, R32_EBP, R32_ESP);
    i386_push_r(&c->code, R32_EBX);
    i386_push_r(&c->code, R32_ESI);
    i386_push_r(&c->code, R32_EDI);
    // ESI = fmt ([EBP+8]), EDI = &arg0 ([EBP+12]), EBX = count (0)
    i386_mov_r_rm(&c->code, R32_ESI, R32_EBP, 8);
    i386_lea_r_disp(&c->code, R32_EDI, R32_EBP, 12);
    i386_xor_rr(&c->code, R32_EBX, R32_EBX);

    uint32_t lp = c->code.len;
    b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); b_u8(&c->code, 0x06); // MOVZX EAX, BYTE [ESI]
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
    uint32_t j_done = i386_jcc_rel32(&c->code, CC_E);
    b_u8(&c->code, 0x46); // INC ESI
    i386_cmp_r_imm(&c->code, R32_EAX, '%');
    uint32_t j_pct = i386_jcc_rel32(&c->code, CC_E);
    // Literal char
    uint32_t emit_ch = c->code.len;
    i386_push_r(&c->code, R32_EAX);
    i386_call_sym(c, "putchar");
    i386_add_r_imm(&c->code, R32_ESP, 4);
    b_u8(&c->code, 0x43); // INC EBX
    uint32_t j_lp1 = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_lp1, lp);

    i386_patch_rel32(&c->code, j_pct, c->code.len);
    // Skip length modifiers l / h / z
    uint32_t sk = c->code.len;
    b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); b_u8(&c->code, 0x06);
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
    uint32_t j_done2 = i386_jcc_rel32(&c->code, CC_E);
    b_u8(&c->code, 0x46); // INC ESI
    i386_cmp_r_imm(&c->code, R32_EAX, 'l');
    uint32_t j_sk1 = i386_jcc_rel32(&c->code, CC_E);
    i386_patch_rel32(&c->code, j_sk1, sk);
    i386_cmp_r_imm(&c->code, R32_EAX, 'h');
    uint32_t j_sk2 = i386_jcc_rel32(&c->code, CC_E);
    i386_patch_rel32(&c->code, j_sk2, sk);
    i386_cmp_r_imm(&c->code, R32_EAX, 'z');
    uint32_t j_sk3 = i386_jcc_rel32(&c->code, CC_E);
    i386_patch_rel32(&c->code, j_sk3, sk);

    // %%
    i386_cmp_r_imm(&c->code, R32_EAX, '%');
    uint32_t j_litpct = i386_jcc_rel32(&c->code, CC_E);
    i386_patch_rel32(&c->code, j_litpct, emit_ch);

    // Pop next 32-bit arg into ECX: MOV ECX, [EDI]; ADD EDI, 4
    i386_mov_r_rm(&c->code, R32_ECX, R32_EDI, 0);
    i386_add_r_imm(&c->code, R32_EDI, 4);

    // %c
    i386_cmp_r_imm(&c->code, R32_EAX, 'c');
    uint32_t j_notc = i386_jcc_rel32(&c->code, CC_NE);
    i386_mov_rr(&c->code, R32_EAX, R32_ECX);
    uint32_t j_ec = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_ec, emit_ch);
    i386_patch_rel32(&c->code, j_notc, c->code.len);

    // %s
    i386_cmp_r_imm(&c->code, R32_EAX, 's');
    uint32_t j_nots = i386_jcc_rel32(&c->code, CC_NE);
    // Print C string at ECX (if NULL, skip)
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC9);
    uint32_t j_snull = i386_jcc_rel32(&c->code, CC_E);
    i386_push_r(&c->code, R32_ESI);
    i386_mov_rr(&c->code, R32_ESI, R32_ECX);
    uint32_t slp = c->code.len;
    b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); b_u8(&c->code, 0x06);
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
    uint32_t j_send = i386_jcc_rel32(&c->code, CC_E);
    i386_push_r(&c->code, R32_EAX);
    i386_call_sym(c, "putchar");
    i386_add_r_imm(&c->code, R32_ESP, 4);
    b_u8(&c->code, 0x46);
    b_u8(&c->code, 0x43);
    uint32_t j_slp = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_slp, slp);
    i386_patch_rel32(&c->code, j_send, c->code.len);
    i386_pop_r(&c->code, R32_ESI);
    i386_patch_rel32(&c->code, j_snull, c->code.len);
    uint32_t j_lp2 = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_lp2, lp);
    i386_patch_rel32(&c->code, j_nots, c->code.len);

    // %d / %i
    i386_cmp_r_imm(&c->code, R32_EAX, 'd');
    uint32_t j_isd = i386_jcc_rel32(&c->code, CC_E);
    i386_cmp_r_imm(&c->code, R32_EAX, 'i');
    uint32_t j_notd = i386_jcc_rel32(&c->code, CC_NE);
    i386_patch_rel32(&c->code, j_isd, c->code.len);
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC9);
    uint32_t j_dpos = i386_jcc_rel32(&c->code, CC_GE);
    i386_push_r(&c->code, R32_ECX);
    b_u8(&c->code, 0x6A); b_u8(&c->code, '-');
    i386_call_sym(c, "putchar");
    i386_add_r_imm(&c->code, R32_ESP, 4);
    b_u8(&c->code, 0x43);
    i386_pop_r(&c->code, R32_ECX);
    b_u8(&c->code, 0xF7); b_u8(&c->code, 0xD9); // NEG ECX
    i386_patch_rel32(&c->code, j_dpos, c->code.len);
    b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
    b_u8(&c->code, 0x6A); b_u8(&c->code, 10);
    i386_push_r(&c->code, R32_ECX);
    i386_call_sym(c, "__i386_putu");
    i386_add_r_imm(&c->code, R32_ESP, 12);
    uint32_t j_lp3 = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_lp3, lp);
    i386_patch_rel32(&c->code, j_notd, c->code.len);

    // %u
    i386_cmp_r_imm(&c->code, R32_EAX, 'u');
    uint32_t j_notu = i386_jcc_rel32(&c->code, CC_NE);
    b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
    b_u8(&c->code, 0x6A); b_u8(&c->code, 10);
    i386_push_r(&c->code, R32_ECX);
    i386_call_sym(c, "__i386_putu");
    i386_add_r_imm(&c->code, R32_ESP, 12);
    uint32_t j_lp4 = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_lp4, lp);
    i386_patch_rel32(&c->code, j_notu, c->code.len);

    // %x / %p / %X / %o
    i386_cmp_r_imm(&c->code, R32_EAX, 'x');
    uint32_t j_isx = i386_jcc_rel32(&c->code, CC_E);
    i386_cmp_r_imm(&c->code, R32_EAX, 'p');
    uint32_t j_notx = i386_jcc_rel32(&c->code, CC_NE);
    i386_patch_rel32(&c->code, j_isx, c->code.len);
    b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
    b_u8(&c->code, 0x6A); b_u8(&c->code, 16);
    i386_push_r(&c->code, R32_ECX);
    i386_call_sym(c, "__i386_putu");
    i386_add_r_imm(&c->code, R32_ESP, 12);
    uint32_t j_lp5 = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_lp5, lp);
    i386_patch_rel32(&c->code, j_notx, c->code.len);

    i386_cmp_r_imm(&c->code, R32_EAX, 'X');
    uint32_t j_notX = i386_jcc_rel32(&c->code, CC_NE);
    b_u8(&c->code, 0x6A); b_u8(&c->code, 1);
    b_u8(&c->code, 0x6A); b_u8(&c->code, 16);
    i386_push_r(&c->code, R32_ECX);
    i386_call_sym(c, "__i386_putu");
    i386_add_r_imm(&c->code, R32_ESP, 12);
    uint32_t j_lp6 = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_lp6, lp);
    i386_patch_rel32(&c->code, j_notX, c->code.len);

    i386_cmp_r_imm(&c->code, R32_EAX, 'o');
    uint32_t j_noto = i386_jcc_rel32(&c->code, CC_NE);
    b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
    b_u8(&c->code, 0x6A); b_u8(&c->code, 8);
    i386_push_r(&c->code, R32_ECX);
    i386_call_sym(c, "__i386_putu");
    i386_add_r_imm(&c->code, R32_ESP, 12);
    i386_patch_rel32(&c->code, j_noto, c->code.len);
    uint32_t j_lp7 = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_lp7, lp);

    i386_patch_rel32(&c->code, j_done, c->code.len);
    i386_patch_rel32(&c->code, j_done2, c->code.len);
    i386_mov_rr(&c->code, R32_EAX, R32_EBX);
    i386_pop_r(&c->code, R32_EDI);
    i386_pop_r(&c->code, R32_ESI);
    i386_pop_r(&c->code, R32_EBX);
    i386_pop_r(&c->code, R32_EBP);
    b_u8(&c->code, 0xC3);
}

// ---- String & Memory functions ----
static void i386_rt_strlen(i386_ctx_t *c) {
    i386_def_sym(c, "strlen", I386_SEC_TEXT, c->code.len, true);
    i386_mov_r_rm(&c->code, R32_ECX, R32_ESP, 4);
    i386_xor_rr(&c->code, R32_EAX, R32_EAX);
    uint32_t lp = c->code.len;
    // CMP BYTE [ECX + EAX], 0 -> 80 3C 01 00
    b_u8(&c->code, 0x80); b_u8(&c->code, 0x3C); b_u8(&c->code, 0x01); b_u8(&c->code, 0x00);
    uint32_t j_end = i386_jcc_rel32(&c->code, CC_E);
    b_u8(&c->code, 0x40); // INC EAX
    uint32_t j_lp = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_lp, lp);
    i386_patch_rel32(&c->code, j_end, c->code.len);
    b_u8(&c->code, 0xC3);
}

static void i386_rt_strcmp(i386_ctx_t *c) {
    i386_def_sym(c, "strcmp", I386_SEC_TEXT, c->code.len, true);
    i386_push_r(&c->code, R32_ESI);
    i386_push_r(&c->code, R32_EDI);
    i386_mov_r_rm(&c->code, R32_ESI, R32_ESP, 12);
    i386_mov_r_rm(&c->code, R32_EDI, R32_ESP, 16);
    uint32_t lp = c->code.len;
    b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); b_u8(&c->code, 0x06); // MOVZX EAX, BYTE [ESI]
    b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); b_u8(&c->code, 0x0F); // MOVZX ECX, BYTE [EDI]
    i386_sub_rr(&c->code, R32_EAX, R32_ECX);
    uint32_t j_diff = i386_jcc_rel32(&c->code, CC_NE);
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC9); // TEST ECX, ECX
    uint32_t j_eq = i386_jcc_rel32(&c->code, CC_E);
    b_u8(&c->code, 0x46); // INC ESI
    b_u8(&c->code, 0x47); // INC EDI
    uint32_t j_lp = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_lp, lp);
    i386_patch_rel32(&c->code, j_diff, c->code.len);
    i386_patch_rel32(&c->code, j_eq, c->code.len);
    i386_pop_r(&c->code, R32_EDI);
    i386_pop_r(&c->code, R32_ESI);
    b_u8(&c->code, 0xC3);
}

static void i386_rt_strncmp(i386_ctx_t *c) {
    i386_def_sym(c, "strncmp", I386_SEC_TEXT, c->code.len, true);
    i386_push_r(&c->code, R32_ESI);
    i386_push_r(&c->code, R32_EDI);
    i386_mov_r_rm(&c->code, R32_ESI, R32_ESP, 12);
    i386_mov_r_rm(&c->code, R32_EDI, R32_ESP, 16);
    i386_mov_r_rm(&c->code, R32_EDX, R32_ESP, 20);
    i386_xor_rr(&c->code, R32_EAX, R32_EAX);
    uint32_t lp = c->code.len;
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xD2); // TEST EDX, EDX
    uint32_t j_done = i386_jcc_rel32(&c->code, CC_E);
    b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); b_u8(&c->code, 0x06);
    b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); b_u8(&c->code, 0x0F);
    i386_sub_rr(&c->code, R32_EAX, R32_ECX);
    uint32_t j_diff = i386_jcc_rel32(&c->code, CC_NE);
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC9);
    uint32_t j_nul = i386_jcc_rel32(&c->code, CC_E);
    b_u8(&c->code, 0x46);
    b_u8(&c->code, 0x47);
    b_u8(&c->code, 0x4A); // DEC EDX
    uint32_t j_lp = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_lp, lp);
    i386_patch_rel32(&c->code, j_done, c->code.len);
    i386_patch_rel32(&c->code, j_diff, c->code.len);
    i386_patch_rel32(&c->code, j_nul, c->code.len);
    i386_pop_r(&c->code, R32_EDI);
    i386_pop_r(&c->code, R32_ESI);
    b_u8(&c->code, 0xC3);
}

static void i386_rt_strcpy(i386_ctx_t *c) {
    i386_def_sym(c, "strcpy", I386_SEC_TEXT, c->code.len, true);
    i386_push_r(&c->code, R32_ESI);
    i386_push_r(&c->code, R32_EDI);
    i386_mov_r_rm(&c->code, R32_EDI, R32_ESP, 12);
    i386_mov_r_rm(&c->code, R32_ESI, R32_ESP, 16);
    i386_mov_rr(&c->code, R32_EAX, R32_EDI);
    uint32_t lp = c->code.len;
    b_u8(&c->code, 0x8A); b_u8(&c->code, 0x0E); // MOV CL, [ESI]
    b_u8(&c->code, 0x88); b_u8(&c->code, 0x0F); // MOV [EDI], CL
    b_u8(&c->code, 0x46);
    b_u8(&c->code, 0x47);
    b_u8(&c->code, 0x84); b_u8(&c->code, 0xC9); // TEST CL, CL
    uint32_t j_lp = i386_jcc_rel32(&c->code, CC_NE);
    i386_patch_rel32(&c->code, j_lp, lp);
    i386_pop_r(&c->code, R32_EDI);
    i386_pop_r(&c->code, R32_ESI);
    b_u8(&c->code, 0xC3);
}

static void i386_rt_strncpy(i386_ctx_t *c) {
    i386_def_sym(c, "strncpy", I386_SEC_TEXT, c->code.len, true);
    i386_push_r(&c->code, R32_ESI);
    i386_push_r(&c->code, R32_EDI);
    i386_mov_r_rm(&c->code, R32_EDI, R32_ESP, 12);
    i386_mov_r_rm(&c->code, R32_ESI, R32_ESP, 16);
    i386_mov_r_rm(&c->code, R32_EDX, R32_ESP, 20);
    i386_mov_rr(&c->code, R32_EAX, R32_EDI);
    uint32_t lp = c->code.len;
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xD2);
    uint32_t j_done = i386_jcc_rel32(&c->code, CC_E);
    b_u8(&c->code, 0x8A); b_u8(&c->code, 0x0E);
    b_u8(&c->code, 0x88); b_u8(&c->code, 0x0F);
    b_u8(&c->code, 0x47);
    b_u8(&c->code, 0x4A);
    b_u8(&c->code, 0x84); b_u8(&c->code, 0xC9);
    uint32_t j_pad = i386_jcc_rel32(&c->code, CC_E);
    b_u8(&c->code, 0x46);
    uint32_t j_lp = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_lp, lp);
    i386_patch_rel32(&c->code, j_pad, c->code.len);
    uint32_t plp = c->code.len;
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xD2);
    uint32_t j_done2 = i386_jcc_rel32(&c->code, CC_E);
    b_u8(&c->code, 0xC6); b_u8(&c->code, 0x07); b_u8(&c->code, 0x00); // MOV BYTE [EDI], 0
    b_u8(&c->code, 0x47);
    b_u8(&c->code, 0x4A);
    uint32_t j_plp = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_plp, plp);
    i386_patch_rel32(&c->code, j_done, c->code.len);
    i386_patch_rel32(&c->code, j_done2, c->code.len);
    i386_pop_r(&c->code, R32_EDI);
    i386_pop_r(&c->code, R32_ESI);
    b_u8(&c->code, 0xC3);
}

static void i386_rt_memcpy(i386_ctx_t *c) {
    i386_def_sym(c, "memcpy", I386_SEC_TEXT, c->code.len, true);
    i386_push_r(&c->code, R32_ESI);
    i386_push_r(&c->code, R32_EDI);
    i386_mov_r_rm(&c->code, R32_EDI, R32_ESP, 12);
    i386_mov_r_rm(&c->code, R32_ESI, R32_ESP, 16);
    i386_mov_r_rm(&c->code, R32_ECX, R32_ESP, 20);
    i386_mov_rr(&c->code, R32_EAX, R32_EDI);
    b_u8(&c->code, 0xFC); // CLD
    b_u8(&c->code, 0xF3); b_u8(&c->code, 0xA4); // REP MOVSB
    i386_pop_r(&c->code, R32_EDI);
    i386_pop_r(&c->code, R32_ESI);
    b_u8(&c->code, 0xC3);
}

static void i386_rt_memmove(i386_ctx_t *c) {
    i386_def_sym(c, "memmove", I386_SEC_TEXT, c->code.len, true);
    i386_push_r(&c->code, R32_ESI);
    i386_push_r(&c->code, R32_EDI);
    i386_mov_r_rm(&c->code, R32_EDI, R32_ESP, 12);
    i386_mov_r_rm(&c->code, R32_ESI, R32_ESP, 16);
    i386_mov_r_rm(&c->code, R32_ECX, R32_ESP, 20);
    i386_mov_rr(&c->code, R32_EAX, R32_EDI);
    b_u8(&c->code, 0xFC); // CLD
    // If EDI <= ESI, copy forward
    i386_cmp_rr(&c->code, R32_EDI, R32_ESI);
    uint32_t j_fwd = i386_jcc_rel32(&c->code, CC_BE);
    // Copy backward: ESI += ECX - 1; EDI += ECX - 1; STD; REP MOVSB; CLD
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC9);
    uint32_t j_done = i386_jcc_rel32(&c->code, CC_E);
    i386_add_rr(&c->code, R32_ESI, R32_ECX);
    b_u8(&c->code, 0x4E); // DEC ESI
    i386_add_rr(&c->code, R32_EDI, R32_ECX);
    b_u8(&c->code, 0x4F); // DEC EDI
    b_u8(&c->code, 0xFD); // STD
    b_u8(&c->code, 0xF3); b_u8(&c->code, 0xA4);
    b_u8(&c->code, 0xFC); // CLD
    uint32_t j_done2 = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_fwd, c->code.len);
    b_u8(&c->code, 0xF3); b_u8(&c->code, 0xA4);
    i386_patch_rel32(&c->code, j_done, c->code.len);
    i386_patch_rel32(&c->code, j_done2, c->code.len);
    i386_pop_r(&c->code, R32_EDI);
    i386_pop_r(&c->code, R32_ESI);
    b_u8(&c->code, 0xC3);
}

static void i386_rt_memset(i386_ctx_t *c) {
    i386_def_sym(c, "memset", I386_SEC_TEXT, c->code.len, true);
    i386_push_r(&c->code, R32_EDI);
    i386_mov_r_rm(&c->code, R32_EDI, R32_ESP, 8);
    i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 12);
    i386_mov_r_rm(&c->code, R32_ECX, R32_ESP, 16);
    i386_mov_rr(&c->code, R32_EDX, R32_EDI);
    b_u8(&c->code, 0xFC); // CLD
    b_u8(&c->code, 0xF3); b_u8(&c->code, 0xAA); // REP STOSB
    i386_mov_rr(&c->code, R32_EAX, R32_EDX);
    i386_pop_r(&c->code, R32_EDI);
    b_u8(&c->code, 0xC3);
}

static void i386_rt_memcmp(i386_ctx_t *c) {
    i386_def_sym(c, "memcmp", I386_SEC_TEXT, c->code.len, true);
    i386_push_r(&c->code, R32_ESI);
    i386_push_r(&c->code, R32_EDI);
    i386_mov_r_rm(&c->code, R32_ESI, R32_ESP, 12);
    i386_mov_r_rm(&c->code, R32_EDI, R32_ESP, 16);
    i386_mov_r_rm(&c->code, R32_EDX, R32_ESP, 20);
    i386_xor_rr(&c->code, R32_EAX, R32_EAX);
    uint32_t lp = c->code.len;
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xD2);
    uint32_t j_done = i386_jcc_rel32(&c->code, CC_E);
    b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); b_u8(&c->code, 0x06);
    b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); b_u8(&c->code, 0x0F);
    i386_sub_rr(&c->code, R32_EAX, R32_ECX);
    uint32_t j_diff = i386_jcc_rel32(&c->code, CC_NE);
    b_u8(&c->code, 0x46);
    b_u8(&c->code, 0x47);
    b_u8(&c->code, 0x4A);
    uint32_t j_lp = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_lp, lp);
    i386_patch_rel32(&c->code, j_done, c->code.len);
    i386_patch_rel32(&c->code, j_diff, c->code.len);
    i386_pop_r(&c->code, R32_EDI);
    i386_pop_r(&c->code, R32_ESI);
    b_u8(&c->code, 0xC3);
}

// ---- setjmp / longjmp ----
static void i386_rt_setjmp(i386_ctx_t *c) {
    i386_def_sym(c, "setjmp", I386_SEC_TEXT, c->code.len, true);
    i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 4);
    i386_mov_rm_r(&c->code, R32_EAX, 0, R32_EBX);
    i386_mov_rm_r(&c->code, R32_EAX, 4, R32_ESI);
    i386_mov_rm_r(&c->code, R32_EAX, 8, R32_EDI);
    i386_mov_rm_r(&c->code, R32_EAX, 12, R32_EBP);
    i386_lea_r_disp(&c->code, R32_ECX, R32_ESP, 4);
    i386_mov_rm_r(&c->code, R32_EAX, 16, R32_ECX);
    i386_mov_r_rm(&c->code, R32_ECX, R32_ESP, 0);
    i386_mov_rm_r(&c->code, R32_EAX, 20, R32_ECX);
    i386_xor_rr(&c->code, R32_EAX, R32_EAX);
    b_u8(&c->code, 0xC3);
}

static void i386_rt_longjmp(i386_ctx_t *c) {
    i386_def_sym(c, "longjmp", I386_SEC_TEXT, c->code.len, true);
    i386_mov_r_rm(&c->code, R32_ECX, R32_ESP, 4);
    i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 8);
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0); // TEST EAX, EAX
    uint32_t j_nz = i386_jcc_rel32(&c->code, CC_NE);
    b_u8(&c->code, 0x40); // INC EAX (return 1 if val==0)
    i386_patch_rel32(&c->code, j_nz, c->code.len);
    i386_mov_r_rm(&c->code, R32_EBX, R32_ECX, 0);
    i386_mov_r_rm(&c->code, R32_ESI, R32_ECX, 4);
    i386_mov_r_rm(&c->code, R32_EDI, R32_ECX, 8);
    i386_mov_r_rm(&c->code, R32_EBP, R32_ECX, 12);
    i386_mov_r_rm(&c->code, R32_ESP, R32_ECX, 16);
    // JMP DWORD PTR [ECX+20] -> FF 61 14
    b_u8(&c->code, 0xFF); b_u8(&c->code, 0x61); b_u8(&c->code, 20);
}

// ---- Native 32-bit Heap (malloc / calloc / realloc / free) ----
// ELF32 uses sys_brk (45); PE32 uses KERNEL32 HeapAlloc/HeapReAlloc/HeapFree;
// DOS32/FLAT uses a static 256KB BSS arena.
// Block layout (for ELF32/DOS32/FLAT): 8-byte header [size (total bytes incl. hdr), used (0/1)]
static void i386_rt_heap(i386_ctx_t *c) {
    if (i386_find_sym(c, "malloc") >= 0) return;

    if (c->fmt == I386_FMT_PE32) {
        // malloc(size) -> HeapAlloc(GetProcessHeap(), 0, size)
        i386_def_sym(c, "malloc", I386_SEC_TEXT, c->code.len, true);
        i386_emit_iat_call(c, "KERNEL32.dll", "GetProcessHeap");
        i386_mov_r_rm(&c->code, R32_ECX, R32_ESP, 4);
        i386_push_r(&c->code, R32_ECX);
        b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
        i386_push_r(&c->code, R32_EAX);
        i386_emit_iat_call(c, "KERNEL32.dll", "HeapAlloc");
        b_u8(&c->code, 0xC3);

        // calloc(nm, sz) -> HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY=8, nm*sz)
        i386_def_sym(c, "calloc", I386_SEC_TEXT, c->code.len, true);
        i386_emit_iat_call(c, "KERNEL32.dll", "GetProcessHeap");
        i386_mov_r_rm(&c->code, R32_ECX, R32_ESP, 4);
        b_u8(&c->code, 0x0F); b_u8(&c->code, 0xAF); // IMUL ECX, [ESP+8]
        b_u8(&c->code, 0x4C); b_u8(&c->code, 0x24); b_u8(&c->code, 0x08);
        i386_push_r(&c->code, R32_ECX);
        b_u8(&c->code, 0x6A); b_u8(&c->code, 8);
        i386_push_r(&c->code, R32_EAX);
        i386_emit_iat_call(c, "KERNEL32.dll", "HeapAlloc");
        b_u8(&c->code, 0xC3);

        // realloc(p, sz) -> if (!p) malloc(sz); else HeapReAlloc(GetProcessHeap(), 0, p, sz)
        i386_def_sym(c, "realloc", I386_SEC_TEXT, c->code.len, true);
        i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 4);
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
        uint32_t j_nonnull = i386_jcc_rel32(&c->code, CC_NE);
        i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 8);
        i386_push_r(&c->code, R32_EAX);
        i386_call_sym(c, "malloc");
        i386_add_r_imm(&c->code, R32_ESP, 4);
        b_u8(&c->code, 0xC3);
        i386_patch_rel32(&c->code, j_nonnull, c->code.len);
        i386_emit_iat_call(c, "KERNEL32.dll", "GetProcessHeap");
        i386_mov_r_rm(&c->code, R32_ECX, R32_ESP, 8); // sz
        i386_mov_r_rm(&c->code, R32_EDX, R32_ESP, 4); // p
        i386_push_r(&c->code, R32_ECX);
        i386_push_r(&c->code, R32_EDX);
        b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
        i386_push_r(&c->code, R32_EAX);
        i386_emit_iat_call(c, "KERNEL32.dll", "HeapReAlloc");
        b_u8(&c->code, 0xC3);

        // free(p) -> if (p) HeapFree(GetProcessHeap(), 0, p)
        i386_def_sym(c, "free", I386_SEC_TEXT, c->code.len, true);
        i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 4);
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
        uint32_t j_null = i386_jcc_rel32(&c->code, CC_E);
        i386_emit_iat_call(c, "KERNEL32.dll", "GetProcessHeap");
        i386_mov_r_rm(&c->code, R32_ECX, R32_ESP, 4);
        i386_push_r(&c->code, R32_ECX);
        b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
        i386_push_r(&c->code, R32_EAX);
        i386_emit_iat_call(c, "KERNEL32.dll", "HeapFree");
        i386_patch_rel32(&c->code, j_null, c->code.len);
        b_u8(&c->code, 0xC3);
        return;
    }

    // Free-list allocator for ELF32 (via sys_brk) and DOS32/FLAT (256KB BSS arena)
    i386_rt_bss(c, "__i386_heap_lo", 4);
    i386_rt_bss(c, "__i386_heap_hi", 4);
    if (c->fmt != I386_FMT_ELF32) {
        i386_rt_bss(c, "__i386_heap_pool", 262144u); // 256 KB
    }

    // malloc(unsigned int n)
    i386_def_sym(c, "malloc", I386_SEC_TEXT, c->code.len, true);
    i386_push_r(&c->code, R32_EBX);
    i386_push_r(&c->code, R32_ESI);
    i386_push_r(&c->code, R32_EDI);
    // ESI = need = ((n + 7) & ~7) + 8
    i386_mov_r_rm(&c->code, R32_ESI, R32_ESP, 16);
    i386_add_r_imm(&c->code, R32_ESI, 7);
    b_u8(&c->code, 0x83); b_u8(&c->code, 0xE6); b_u8(&c->code, 0xF8); // AND ESI, ~7
    i386_add_r_imm(&c->code, R32_ESI, 8);
    // Check if initialized: EAX = __i386_heap_lo
    i386_mov_r_sym(&c->code, R32_EAX, "__i386_heap_lo"); // EAX = &__i386_heap_lo
    i386_mov_r_rm(&c->code, R32_ECX, R32_EAX, 0);
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC9);
    uint32_t j_inited = i386_jcc_rel32(&c->code, CC_NE);
    if (c->fmt == I386_FMT_ELF32) {
        // lo = sys_brk(0)
        i386_mov_r_imm(&c->code, R32_EAX, 45);
        i386_xor_rr(&c->code, R32_EBX, R32_EBX);
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x80);
        // Align lo up to 8
        i386_add_r_imm(&c->code, R32_EAX, 7);
        b_u8(&c->code, 0x83); b_u8(&c->code, 0xE0); b_u8(&c->code, 0xF8);
        i386_mov_rr(&c->code, R32_EDX, R32_EAX); // EDX = lo
        // Request initial 64KB (or need + 64KB)
        i386_mov_rr(&c->code, R32_EBX, R32_EDX);
        i386_add_r_imm(&c->code, R32_EBX, 65536);
        i386_add_rr(&c->code, R32_EBX, R32_ESI);
        i386_mov_r_imm(&c->code, R32_EAX, 45);
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x80);
        i386_cmp_rr(&c->code, R32_EAX, R32_EBX);
        uint32_t j_ok0 = i386_jcc_rel32(&c->code, CC_AE);
        i386_xor_rr(&c->code, R32_EAX, R32_EAX);
        i386_pop_r(&c->code, R32_EDI);
        i386_pop_r(&c->code, R32_ESI);
        i386_pop_r(&c->code, R32_EBX);
        b_u8(&c->code, 0xC3);
        i386_patch_rel32(&c->code, j_ok0, c->code.len);
        // Store lo, hi, and initial free block header at [EDX]
        i386_mov_r_sym(&c->code, R32_ECX, "__i386_heap_lo");
        i386_mov_rm_r(&c->code, R32_ECX, 0, R32_EDX);
        i386_mov_r_sym(&c->code, R32_ECX, "__i386_heap_hi");
        i386_mov_rm_r(&c->code, R32_ECX, 0, R32_EBX);
        i386_sub_rr(&c->code, R32_EBX, R32_EDX);
        i386_mov_rm_r(&c->code, R32_EDX, 0, R32_EBX); // hdr.size = hi - lo
        i386_xor_rr(&c->code, R32_EAX, R32_EAX);
        i386_mov_rm_r(&c->code, R32_EDX, 4, R32_EAX); // hdr.used = 0
    } else {
        i386_mov_r_sym(&c->code, R32_EDX, "__i386_heap_pool");
        i386_mov_r_sym(&c->code, R32_ECX, "__i386_heap_lo");
        i386_mov_rm_r(&c->code, R32_ECX, 0, R32_EDX);
        i386_mov_rr(&c->code, R32_EBX, R32_EDX);
        i386_add_r_imm(&c->code, R32_EBX, 262144);
        i386_mov_r_sym(&c->code, R32_ECX, "__i386_heap_hi");
        i386_mov_rm_r(&c->code, R32_ECX, 0, R32_EBX);
        i386_mov_r_imm(&c->code, R32_EAX, 262144);
        i386_mov_rm_r(&c->code, R32_EDX, 0, R32_EAX);
        i386_xor_rr(&c->code, R32_EAX, R32_EAX);
        i386_mov_rm_r(&c->code, R32_EDX, 4, R32_EAX);
    }
    i386_patch_rel32(&c->code, j_inited, c->code.len);

    // Search loop: EDI = p = lo, EBX = hi
    uint32_t search_start = c->code.len;
    i386_mov_r_sym(&c->code, R32_EAX, "__i386_heap_lo");
    i386_mov_r_rm(&c->code, R32_EDI, R32_EAX, 0);
    i386_mov_r_sym(&c->code, R32_EAX, "__i386_heap_hi");
    i386_mov_r_rm(&c->code, R32_EBX, R32_EAX, 0);

    uint32_t slp = c->code.len;
    i386_cmp_rr(&c->code, R32_EDI, R32_EBX);
    uint32_t j_oom = i386_jcc_rel32(&c->code, CC_AE);
    // EAX = h->size, ECX = h->used
    i386_mov_r_rm(&c->code, R32_EAX, R32_EDI, 0);
    i386_mov_r_rm(&c->code, R32_ECX, R32_EDI, 4);
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC9);
    uint32_t j_used = i386_jcc_rel32(&c->code, CC_NE);

    // Coalesce adjacent free blocks
    uint32_t clp = c->code.len;
    i386_mov_rr(&c->code, R32_EDX, R32_EDI);
    i386_add_rr(&c->code, R32_EDX, R32_EAX); // EDX = next = p + h->size
    i386_cmp_rr(&c->code, R32_EDX, R32_EBX);
    uint32_t j_cend = i386_jcc_rel32(&c->code, CC_AE);
    i386_mov_r_rm(&c->code, R32_ECX, R32_EDX, 4);
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC9);
    uint32_t j_cend2 = i386_jcc_rel32(&c->code, CC_NE);
    i386_mov_r_rm(&c->code, R32_ECX, R32_EDX, 0);
    i386_add_rr(&c->code, R32_EAX, R32_ECX);
    i386_mov_rm_r(&c->code, R32_EDI, 0, R32_EAX);
    uint32_t j_clp = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_clp, clp);
    i386_patch_rel32(&c->code, j_cend, c->code.len);
    i386_patch_rel32(&c->code, j_cend2, c->code.len);

    // If EAX >= ESI (need), allocate!
    i386_cmp_rr(&c->code, R32_EAX, R32_ESI);
    uint32_t j_small = i386_jcc_rel32(&c->code, CC_B);
    // Split if EAX - ESI >= 16
    i386_mov_rr(&c->code, R32_EDX, R32_EAX);
    i386_sub_rr(&c->code, R32_EDX, R32_ESI);
    i386_cmp_r_imm(&c->code, R32_EDX, 16);
    uint32_t j_nosplit = i386_jcc_rel32(&c->code, CC_B);
    i386_mov_rr(&c->code, R32_ECX, R32_EDI);
    i386_add_rr(&c->code, R32_ECX, R32_ESI); // ECX = p + need
    i386_mov_rm_r(&c->code, R32_ECX, 0, R32_EDX);
    i386_xor_rr(&c->code, R32_EAX, R32_EAX);
    i386_mov_rm_r(&c->code, R32_ECX, 4, R32_EAX);
    i386_mov_rm_r(&c->code, R32_EDI, 0, R32_ESI);
    i386_patch_rel32(&c->code, j_nosplit, c->code.len);
    i386_mov_r_imm(&c->code, R32_EAX, 1);
    i386_mov_rm_r(&c->code, R32_EDI, 4, R32_EAX);
    i386_lea_r_disp(&c->code, R32_EAX, R32_EDI, 8);
    i386_pop_r(&c->code, R32_EDI);
    i386_pop_r(&c->code, R32_ESI);
    i386_pop_r(&c->code, R32_EBX);
    b_u8(&c->code, 0xC3);

    i386_patch_rel32(&c->code, j_used, c->code.len);
    i386_patch_rel32(&c->code, j_small, c->code.len);
    i386_add_rr(&c->code, R32_EDI, R32_EAX);
    uint32_t j_slp = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_slp, slp);

    // OOM: for ELF32 try growing via sys_brk!
    i386_patch_rel32(&c->code, j_oom, c->code.len);
    if (c->fmt == I386_FMT_ELF32) {
        // old_hi = EBX; new_hi = EBX + ESI + 65536
        i386_mov_rr(&c->code, R32_EDX, R32_EBX);
        i386_add_rr(&c->code, R32_EBX, R32_ESI);
        i386_add_r_imm(&c->code, R32_EBX, 65536);
        i386_mov_r_imm(&c->code, R32_EAX, 45);
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x80);
        i386_cmp_rr(&c->code, R32_EAX, R32_EBX);
        uint32_t j_fail = i386_jcc_rel32(&c->code, CC_B);
        i386_mov_r_sym(&c->code, R32_ECX, "__i386_heap_hi");
        i386_mov_rm_r(&c->code, R32_ECX, 0, R32_EBX);
        i386_sub_rr(&c->code, R32_EBX, R32_EDX);
        i386_mov_rm_r(&c->code, R32_EDX, 0, R32_EBX);
        i386_xor_rr(&c->code, R32_EAX, R32_EAX);
        i386_mov_rm_r(&c->code, R32_EDX, 4, R32_EAX);
        uint32_t j_retry = i386_jmp_rel32(&c->code);
        i386_patch_rel32(&c->code, j_retry, search_start);
        i386_patch_rel32(&c->code, j_fail, c->code.len);
    }
    i386_xor_rr(&c->code, R32_EAX, R32_EAX);
    i386_pop_r(&c->code, R32_EDI);
    i386_pop_r(&c->code, R32_ESI);
    i386_pop_r(&c->code, R32_EBX);
    b_u8(&c->code, 0xC3);

    // free(void *p)
    i386_def_sym(c, "free", I386_SEC_TEXT, c->code.len, true);
    i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 4);
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
    uint32_t j_fnull = i386_jcc_rel32(&c->code, CC_E);
    i386_xor_rr(&c->code, R32_ECX, R32_ECX);
    i386_mov_rm_r(&c->code, R32_EAX, -4, R32_ECX); // hdr.used = 0
    i386_patch_rel32(&c->code, j_fnull, c->code.len);
    b_u8(&c->code, 0xC3);

    // calloc(nm, sz)
    i386_def_sym(c, "calloc", I386_SEC_TEXT, c->code.len, true);
    i386_push_r(&c->code, R32_EBX);
    i386_mov_r_rm(&c->code, R32_EBX, R32_ESP, 8);
    b_u8(&c->code, 0x0F); b_u8(&c->code, 0xAF); // IMUL EBX, [ESP+12]
    b_u8(&c->code, 0x5C); b_u8(&c->code, 0x24); b_u8(&c->code, 0x0C);
    i386_push_r(&c->code, R32_EBX);
    i386_call_sym(c, "malloc");
    i386_add_r_imm(&c->code, R32_ESP, 4);
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
    uint32_t j_cn = i386_jcc_rel32(&c->code, CC_E);
    i386_push_r(&c->code, R32_EDI);
    i386_mov_rr(&c->code, R32_EDI, R32_EAX);
    i386_mov_rr(&c->code, R32_ECX, R32_EBX);
    i386_mov_rr(&c->code, R32_EDX, R32_EAX);
    i386_xor_rr(&c->code, R32_EAX, R32_EAX);
    b_u8(&c->code, 0xFC); b_u8(&c->code, 0xF3); b_u8(&c->code, 0xAA);
    i386_mov_rr(&c->code, R32_EAX, R32_EDX);
    i386_pop_r(&c->code, R32_EDI);
    i386_patch_rel32(&c->code, j_cn, c->code.len);
    i386_pop_r(&c->code, R32_EBX);
    b_u8(&c->code, 0xC3);

    // realloc(void *p, unsigned int n)
    i386_def_sym(c, "realloc", I386_SEC_TEXT, c->code.len, true);
    i386_push_r(&c->code, R32_EBX);
    i386_push_r(&c->code, R32_ESI);
    i386_push_r(&c->code, R32_EDI);
    i386_mov_r_rm(&c->code, R32_ESI, R32_ESP, 16); // p
    i386_mov_r_rm(&c->code, R32_EBX, R32_ESP, 20); // n
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xF6);
    uint32_t j_rhasp = i386_jcc_rel32(&c->code, CC_NE);
    i386_push_r(&c->code, R32_EBX);
    i386_call_sym(c, "malloc");
    i386_add_r_imm(&c->code, R32_ESP, 4);
    uint32_t j_rdone1 = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_rhasp, c->code.len);
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xDB); // n == 0?
    uint32_t j_rnz = i386_jcc_rel32(&c->code, CC_NE);
    i386_push_r(&c->code, R32_ESI);
    i386_call_sym(c, "free");
    i386_add_r_imm(&c->code, R32_ESP, 4);
    i386_xor_rr(&c->code, R32_EAX, R32_EAX);
    uint32_t j_rdone2 = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_rnz, c->code.len);
    // old_data_size = [ESI-8] - 8
    i386_mov_r_rm(&c->code, R32_EDI, R32_ESI, -8);
    i386_sub_r_imm(&c->code, R32_EDI, 8);
    i386_cmp_rr(&c->code, R32_EDI, R32_EBX);
    uint32_t j_grow = i386_jcc_rel32(&c->code, CC_B);
    i386_mov_rr(&c->code, R32_EAX, R32_ESI);
    uint32_t j_rdone3 = i386_jmp_rel32(&c->code);
    i386_patch_rel32(&c->code, j_grow, c->code.len);
    i386_push_r(&c->code, R32_EBX);
    i386_call_sym(c, "malloc");
    i386_add_r_imm(&c->code, R32_ESP, 4);
    b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
    uint32_t j_rfail = i386_jcc_rel32(&c->code, CC_E);
    // Copy min(old, new) = EDI bytes from ESI to EAX
    i386_mov_rr(&c->code, R32_EDX, R32_EAX);
    i386_mov_rr(&c->code, R32_ECX, R32_EDI);
    i386_mov_rr(&c->code, R32_EDI, R32_EAX);
    b_u8(&c->code, 0xFC); b_u8(&c->code, 0xF3); b_u8(&c->code, 0xA4);
    i386_push_r(&c->code, R32_EDX);
    i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 20); // original p
    i386_push_r(&c->code, R32_EAX);
    i386_call_sym(c, "free");
    i386_add_r_imm(&c->code, R32_ESP, 4);
    i386_pop_r(&c->code, R32_EAX);
    i386_patch_rel32(&c->code, j_rfail, c->code.len);
    i386_patch_rel32(&c->code, j_rdone1, c->code.len);
    i386_patch_rel32(&c->code, j_rdone2, c->code.len);
    i386_patch_rel32(&c->code, j_rdone3, c->code.len);
    i386_pop_r(&c->code, R32_EDI);
    i386_pop_r(&c->code, R32_ESI);
    i386_pop_r(&c->code, R32_EBX);
    b_u8(&c->code, 0xC3);
}

// PE32: push the handle at [EBP+8]. 0, 1 and 2 (never real handles) are the standard ones
static void i386_push_handle(i386_ctx_t *c) {
    i386_mov_r_rm(&c->code, R32_EAX, R32_EBP, 8);
    i386_cmp_r_imm(&c->code, R32_EAX, 3);
    uint32_t j_real = i386_jcc_rel32(&c->code, CC_AE);
    b_u8(&c->code, 0xF7); b_u8(&c->code, 0xD0); // NOT EAX
    i386_sub_r_imm(&c->code, R32_EAX, 9);       // -10 - h: STD_INPUT_HANDLE and so on
    i386_push_r(&c->code, R32_EAX);
    i386_emit_iat_call(c, "KERNEL32.dll", "GetStdHandle");
    i386_patch_rel32(&c->code, j_real, c->code.len);
    i386_push_r(&c->code, R32_EAX);
}

// ---- File I/O primitives for <stdio.h> (sgcc_libc_file2_src) ----
static void i386_rt_file_io(i386_ctx_t *c) {
    if (i386_find_sym(c, "__sgcc_f_open") >= 0) return;

    if (c->fmt == I386_FMT_ELF32) {
        // __sgcc_f_open(const char *path, int create)
        i386_def_sym(c, "__sgcc_f_open", I386_SEC_TEXT, c->code.len, true);
        i386_push_r(&c->code, R32_EBX);
        i386_mov_r_rm(&c->code, R32_EBX, R32_ESP, 8);
        i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 12);
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
        uint32_t j_wr = i386_jcc_rel32(&c->code, CC_NE);
        i386_xor_rr(&c->code, R32_ECX, R32_ECX); // O_RDONLY=0
        uint32_t j_go = i386_jmp_rel32(&c->code);
        i386_patch_rel32(&c->code, j_wr, c->code.len);
        i386_mov_r_imm(&c->code, R32_ECX, 0x241u); // O_WRONLY|O_CREAT|O_TRUNC
        i386_patch_rel32(&c->code, j_go, c->code.len);
        i386_mov_r_imm(&c->code, R32_EDX, 0644u);
        i386_mov_r_imm(&c->code, R32_EAX, 5); // sys_open
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x80);
        i386_pop_r(&c->code, R32_EBX);
        b_u8(&c->code, 0xC3);

        // __sgcc_f_read(int h, void *dst, unsigned int len)
        i386_def_sym(c, "__sgcc_f_read", I386_SEC_TEXT, c->code.len, true);
        i386_push_r(&c->code, R32_EBX);
        i386_mov_r_rm(&c->code, R32_EBX, R32_ESP, 8);
        i386_mov_r_rm(&c->code, R32_ECX, R32_ESP, 12);
        i386_mov_r_rm(&c->code, R32_EDX, R32_ESP, 16);
        i386_mov_r_imm(&c->code, R32_EAX, 3); // sys_read
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x80);
        i386_pop_r(&c->code, R32_EBX);
        b_u8(&c->code, 0xC3);

        // __sgcc_f_write(int h, const void *src, unsigned int len)
        i386_def_sym(c, "__sgcc_f_write", I386_SEC_TEXT, c->code.len, true);
        i386_push_r(&c->code, R32_EBX);
        i386_mov_r_rm(&c->code, R32_EBX, R32_ESP, 8);
        i386_mov_r_rm(&c->code, R32_ECX, R32_ESP, 12);
        i386_mov_r_rm(&c->code, R32_EDX, R32_ESP, 16);
        i386_mov_r_imm(&c->code, R32_EAX, 4); // sys_write
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x80);
        i386_pop_r(&c->code, R32_EBX);
        b_u8(&c->code, 0xC3);

        // __sgcc_f_close(int h)
        i386_def_sym(c, "__sgcc_f_close", I386_SEC_TEXT, c->code.len, true);
        i386_push_r(&c->code, R32_EBX);
        i386_mov_r_rm(&c->code, R32_EBX, R32_ESP, 8);
        i386_mov_r_imm(&c->code, R32_EAX, 6); // sys_close
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x80);
        i386_pop_r(&c->code, R32_EBX);
        b_u8(&c->code, 0xC3);

        // __sgcc_f_remove(const char *path)
        i386_def_sym(c, "__sgcc_f_remove", I386_SEC_TEXT, c->code.len, true);
        i386_push_r(&c->code, R32_EBX);
        i386_mov_r_rm(&c->code, R32_EBX, R32_ESP, 8);
        i386_mov_r_imm(&c->code, R32_EAX, 10); // sys_unlink
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x80);
        i386_pop_r(&c->code, R32_EBX);
        b_u8(&c->code, 0xC3);

        // __sgcc_f_rename(const char *from, const char *to)
        i386_def_sym(c, "__sgcc_f_rename", I386_SEC_TEXT, c->code.len, true);
        i386_push_r(&c->code, R32_EBX);
        i386_mov_r_rm(&c->code, R32_EBX, R32_ESP, 8);
        i386_mov_r_rm(&c->code, R32_ECX, R32_ESP, 12);
        i386_mov_r_imm(&c->code, R32_EAX, 38); // sys_rename
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x80);
        i386_pop_r(&c->code, R32_EBX);
        b_u8(&c->code, 0xC3);
        return;
    }

    if (c->fmt == I386_FMT_PE32) {
        // __sgcc_f_open(path, create) -> CreateFileA(...)
        i386_def_sym(c, "__sgcc_f_open", I386_SEC_TEXT, c->code.len, true);
        i386_push_r(&c->code, R32_EBP);
        i386_mov_rr(&c->code, R32_EBP, R32_ESP);
        b_u8(&c->code, 0x6A); b_u8(&c->code, 0);          // hTemplate
        b_u8(&c->code, 0x68); b_u32(&c->code, 0x80u);     // FILE_ATTRIBUTE_NORMAL
        i386_mov_r_rm(&c->code, R32_EAX, R32_EBP, 12);
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
        uint32_t j_wr = i386_jcc_rel32(&c->code, CC_NE);
        b_u8(&c->code, 0x6A); b_u8(&c->code, 3);          // OPEN_EXISTING
        b_u8(&c->code, 0x6A); b_u8(&c->code, 0);          // lpSec
        b_u8(&c->code, 0x6A); b_u8(&c->code, 1);          // FILE_SHARE_READ
        b_u8(&c->code, 0x68); b_u32(&c->code, 0x80000000u); // GENERIC_READ
        uint32_t j_go = i386_jmp_rel32(&c->code);
        i386_patch_rel32(&c->code, j_wr, c->code.len);
        b_u8(&c->code, 0x6A); b_u8(&c->code, 2);          // CREATE_ALWAYS
        b_u8(&c->code, 0x6A); b_u8(&c->code, 0);          // lpSec
        b_u8(&c->code, 0x6A); b_u8(&c->code, 0);          // dwShareMode
        b_u8(&c->code, 0x68); b_u32(&c->code, 0x40000000u); // GENERIC_WRITE
        i386_patch_rel32(&c->code, j_go, c->code.len);
        i386_mov_r_rm(&c->code, R32_EAX, R32_EBP, 8);
        i386_push_r(&c->code, R32_EAX);
        i386_emit_iat_call(c, "KERNEL32.dll", "CreateFileA");
        i386_pop_r(&c->code, R32_EBP);
        b_u8(&c->code, 0xC3);

        // __sgcc_f_read(h, dst, len)
        i386_def_sym(c, "__sgcc_f_read", I386_SEC_TEXT, c->code.len, true);
        i386_push_r(&c->code, R32_EBP);
        i386_mov_rr(&c->code, R32_EBP, R32_ESP);
        i386_sub_r_imm(&c->code, R32_ESP, 4);
        b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
        i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, -4);
        i386_push_r(&c->code, R32_EAX);
        i386_mov_r_rm(&c->code, R32_EAX, R32_EBP, 16); i386_push_r(&c->code, R32_EAX);
        i386_mov_r_rm(&c->code, R32_EAX, R32_EBP, 12); i386_push_r(&c->code, R32_EAX);
        i386_push_handle(c);
        i386_emit_iat_call(c, "KERNEL32.dll", "ReadFile");
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
        uint32_t j_rok = i386_jcc_rel32(&c->code, CC_NE);
        i386_mov_r_imm(&c->code, R32_EAX, (uint32_t)-1);
        uint32_t j_rd = i386_jmp_rel32(&c->code);
        i386_patch_rel32(&c->code, j_rok, c->code.len);
        i386_mov_r_rm(&c->code, R32_EAX, R32_EBP, -4);
        i386_patch_rel32(&c->code, j_rd, c->code.len);
        i386_mov_rr(&c->code, R32_ESP, R32_EBP);
        i386_pop_r(&c->code, R32_EBP);
        b_u8(&c->code, 0xC3);

        // __sgcc_f_write(h, src, len)
        i386_def_sym(c, "__sgcc_f_write", I386_SEC_TEXT, c->code.len, true);
        i386_push_r(&c->code, R32_EBP);
        i386_mov_rr(&c->code, R32_EBP, R32_ESP);
        i386_sub_r_imm(&c->code, R32_ESP, 4);
        b_u8(&c->code, 0x6A); b_u8(&c->code, 0);
        i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, -4);
        i386_push_r(&c->code, R32_EAX);
        i386_mov_r_rm(&c->code, R32_EAX, R32_EBP, 16); i386_push_r(&c->code, R32_EAX);
        i386_mov_r_rm(&c->code, R32_EAX, R32_EBP, 12); i386_push_r(&c->code, R32_EAX);
        i386_push_handle(c);
        i386_emit_iat_call(c, "KERNEL32.dll", "WriteFile");
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
        uint32_t j_wok = i386_jcc_rel32(&c->code, CC_NE);
        i386_mov_r_imm(&c->code, R32_EAX, (uint32_t)-1);
        uint32_t j_wd = i386_jmp_rel32(&c->code);
        i386_patch_rel32(&c->code, j_wok, c->code.len);
        i386_mov_r_rm(&c->code, R32_EAX, R32_EBP, -4);
        i386_patch_rel32(&c->code, j_wd, c->code.len);
        i386_mov_rr(&c->code, R32_ESP, R32_EBP);
        i386_pop_r(&c->code, R32_EBP);
        b_u8(&c->code, 0xC3);

        // __sgcc_f_close(h)
        i386_def_sym(c, "__sgcc_f_close", I386_SEC_TEXT, c->code.len, true);
        i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 4);
        i386_push_r(&c->code, R32_EAX);
        i386_emit_iat_call(c, "KERNEL32.dll", "CloseHandle");
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
        uint32_t j_cok = i386_jcc_rel32(&c->code, CC_NE);
        i386_mov_r_imm(&c->code, R32_EAX, (uint32_t)-1);
        b_u8(&c->code, 0xC3);
        i386_patch_rel32(&c->code, j_cok, c->code.len);
        i386_xor_rr(&c->code, R32_EAX, R32_EAX);
        b_u8(&c->code, 0xC3);

        // __sgcc_f_remove(path)
        i386_def_sym(c, "__sgcc_f_remove", I386_SEC_TEXT, c->code.len, true);
        i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 4);
        i386_push_r(&c->code, R32_EAX);
        i386_emit_iat_call(c, "KERNEL32.dll", "DeleteFileA");
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
        uint32_t j_rmok = i386_jcc_rel32(&c->code, CC_NE);
        i386_mov_r_imm(&c->code, R32_EAX, (uint32_t)-1);
        b_u8(&c->code, 0xC3);
        i386_patch_rel32(&c->code, j_rmok, c->code.len);
        i386_xor_rr(&c->code, R32_EAX, R32_EAX);
        b_u8(&c->code, 0xC3);

        // __sgcc_f_rename(from, to)
        i386_def_sym(c, "__sgcc_f_rename", I386_SEC_TEXT, c->code.len, true);
        i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 8);
        i386_push_r(&c->code, R32_EAX);
        i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 8);
        i386_push_r(&c->code, R32_EAX);
        i386_emit_iat_call(c, "KERNEL32.dll", "MoveFileA");
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
        uint32_t j_rnok = i386_jcc_rel32(&c->code, CC_NE);
        i386_mov_r_imm(&c->code, R32_EAX, (uint32_t)-1);
        b_u8(&c->code, 0xC3);
        i386_patch_rel32(&c->code, j_rnok, c->code.len);
        i386_xor_rr(&c->code, R32_EAX, R32_EAX);
        b_u8(&c->code, 0xC3);
        return;
    }

    if (c->fmt == I386_FMT_DOS32) {
        // DOS/4GW 32-bit INT 21h file I/O (EDX=path/buf, EBX=handle, ECX=count)
        i386_def_sym(c, "__sgcc_f_open", I386_SEC_TEXT, c->code.len, true);
        i386_mov_r_rm(&c->code, R32_EDX, R32_ESP, 4);
        i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 8);
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
        uint32_t j_wr = i386_jcc_rel32(&c->code, CC_NE);
        i386_mov_r_imm(&c->code, R32_EAX, 0x3D00u); // open read
        uint32_t j_go = i386_jmp_rel32(&c->code);
        i386_patch_rel32(&c->code, j_wr, c->code.len);
        i386_xor_rr(&c->code, R32_ECX, R32_ECX);
        i386_mov_r_imm(&c->code, R32_EAX, 0x3C00u); // create
        i386_patch_rel32(&c->code, j_go, c->code.len);
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x21);
        uint32_t j_nc = i386_jcc_rel32(&c->code, CC_AE); // JNC
        i386_mov_r_imm(&c->code, R32_EAX, (uint32_t)-1);
        i386_patch_rel32(&c->code, j_nc, c->code.len);
        b_u8(&c->code, 0xC3);

        i386_def_sym(c, "__sgcc_f_read", I386_SEC_TEXT, c->code.len, true);
        i386_push_r(&c->code, R32_EBX);
        i386_mov_r_rm(&c->code, R32_EBX, R32_ESP, 8);
        i386_mov_r_rm(&c->code, R32_EDX, R32_ESP, 12);
        i386_mov_r_rm(&c->code, R32_ECX, R32_ESP, 16);
        i386_mov_r_imm(&c->code, R32_EAX, 0x3F00u);
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x21);
        uint32_t j_rnc = i386_jcc_rel32(&c->code, CC_AE);
        i386_mov_r_imm(&c->code, R32_EAX, (uint32_t)-1);
        i386_patch_rel32(&c->code, j_rnc, c->code.len);
        i386_pop_r(&c->code, R32_EBX);
        b_u8(&c->code, 0xC3);

        i386_def_sym(c, "__sgcc_f_write", I386_SEC_TEXT, c->code.len, true);
        i386_push_r(&c->code, R32_EBX);
        i386_mov_r_rm(&c->code, R32_EBX, R32_ESP, 8);
        i386_mov_r_rm(&c->code, R32_EDX, R32_ESP, 12);
        i386_mov_r_rm(&c->code, R32_ECX, R32_ESP, 16);
        i386_mov_r_imm(&c->code, R32_EAX, 0x4000u);
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x21);
        uint32_t j_wnc = i386_jcc_rel32(&c->code, CC_AE);
        i386_mov_r_imm(&c->code, R32_EAX, (uint32_t)-1);
        i386_patch_rel32(&c->code, j_wnc, c->code.len);
        i386_pop_r(&c->code, R32_EBX);
        b_u8(&c->code, 0xC3);

        i386_def_sym(c, "__sgcc_f_close", I386_SEC_TEXT, c->code.len, true);
        i386_push_r(&c->code, R32_EBX);
        i386_mov_r_rm(&c->code, R32_EBX, R32_ESP, 8);
        i386_mov_r_imm(&c->code, R32_EAX, 0x3E00u);
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x21);
        uint32_t j_cnc = i386_jcc_rel32(&c->code, CC_AE);
        i386_mov_r_imm(&c->code, R32_EAX, (uint32_t)-1);
        uint32_t j_cd = i386_jmp_rel32(&c->code);
        i386_patch_rel32(&c->code, j_cnc, c->code.len);
        i386_xor_rr(&c->code, R32_EAX, R32_EAX);
        i386_patch_rel32(&c->code, j_cd, c->code.len);
        i386_pop_r(&c->code, R32_EBX);
        b_u8(&c->code, 0xC3);

        i386_def_sym(c, "__sgcc_f_remove", I386_SEC_TEXT, c->code.len, true);
        i386_mov_r_rm(&c->code, R32_EDX, R32_ESP, 4);
        i386_mov_r_imm(&c->code, R32_EAX, 0x4100u);
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x21);
        uint32_t j_unc = i386_jcc_rel32(&c->code, CC_AE);
        i386_mov_r_imm(&c->code, R32_EAX, (uint32_t)-1);
        b_u8(&c->code, 0xC3);
        i386_patch_rel32(&c->code, j_unc, c->code.len);
        i386_xor_rr(&c->code, R32_EAX, R32_EAX);
        b_u8(&c->code, 0xC3);

        i386_def_sym(c, "__sgcc_f_rename", I386_SEC_TEXT, c->code.len, true);
        i386_push_r(&c->code, R32_EDI);
        i386_mov_r_rm(&c->code, R32_EDX, R32_ESP, 8);
        i386_mov_r_rm(&c->code, R32_EDI, R32_ESP, 12);
        i386_mov_r_imm(&c->code, R32_EAX, 0x5600u);
        b_u8(&c->code, 0xCD); b_u8(&c->code, 0x21);
        uint32_t j_rnnc = i386_jcc_rel32(&c->code, CC_AE);
        i386_mov_r_imm(&c->code, R32_EAX, (uint32_t)-1);
        uint32_t j_rnd = i386_jmp_rel32(&c->code);
        i386_patch_rel32(&c->code, j_rnnc, c->code.len);
        i386_xor_rr(&c->code, R32_EAX, R32_EAX);
        i386_patch_rel32(&c->code, j_rnd, c->code.len);
        i386_pop_r(&c->code, R32_EDI);
        b_u8(&c->code, 0xC3);
        return;
    }

    // Flat fallback stubs returning -1
    static const char *const k_fnames[6] = {
        "__sgcc_f_open", "__sgcc_f_read", "__sgcc_f_write",
        "__sgcc_f_close", "__sgcc_f_remove", "__sgcc_f_rename"
    };
    for (int i = 0; i < 6; i++) {
        i386_def_sym(c, k_fnames[i], I386_SEC_TEXT, c->code.len, true);
        i386_mov_r_imm(&c->code, R32_EAX, (uint32_t)-1);
        b_u8(&c->code, 0xC3);
    }
}

// Check if symbol `name` is referenced in any fixup and not yet defined
static bool i386_sym_needed(const i386_ctx_t *c, const char *name) {
    if (i386_find_sym(c, name) >= 0) return false;
    for (int i = 0; i < c->nfix; i++) {
        if (strcmp(c->fix[i].sym, name) == 0) return true;
    }
    for (int i = 0; i < c->ngrel; i++) {
        if (strcmp(c->grel[i].sym, name) == 0) return true;
    }
    return false;
}

// Emit all referenced runtime functions (iteratively so transitive deps like puts->putchar are included)
static void i386_emit_needed_runtime(i386_ctx_t *c) {
    for (int pass = 0; pass < 4; pass++) {
        int before = c->nsym;
        if (i386_sym_needed(c, "errno")) { // <errno.h> は宣言だけなので、実体は実行時が持つ
            c->bss_len = (c->bss_len + 3u) & ~3u;
            i386_def_sym(c, "errno", I386_SEC_BSS, c->bss_len, true);
            c->bss_len += 4u;
        }
        if (i386_sym_needed(c, "_sgcc_sig_tbl")) { // <signal.h> も同じ
            c->bss_len = (c->bss_len + 3u) & ~3u;
            i386_def_sym(c, "_sgcc_sig_tbl", I386_SEC_BSS, c->bss_len, true);
            c->bss_len += 64u;
        }
        if (i386_sym_needed(c, "abort")) i386_rt_abort(c);
        if (i386_sym_needed(c, "exit")) i386_rt_exit(c);
        if (i386_sym_needed(c, "puts")) i386_rt_puts(c);
        if (i386_sym_needed(c, "putint")) i386_rt_putint(c);
        if (i386_sym_needed(c, "printf")) i386_rt_printf(c, "printf");
        if (i386_sym_needed(c, "__sgcc_rt_printf")) i386_rt_printf(c, "__sgcc_rt_printf");
        if (i386_sym_needed(c, "putchar")) i386_rt_putchar(c);
        if (i386_sym_needed(c, "getchar")) i386_rt_getchar(c);
        if (i386_sym_needed(c, "strlen")) i386_rt_strlen(c);
        if (i386_sym_needed(c, "strcmp")) i386_rt_strcmp(c);
        if (i386_sym_needed(c, "strncmp")) i386_rt_strncmp(c);
        if (i386_sym_needed(c, "strcpy")) i386_rt_strcpy(c);
        if (i386_sym_needed(c, "strncpy")) i386_rt_strncpy(c);
        if (i386_sym_needed(c, "memcpy")) i386_rt_memcpy(c);
        if (i386_sym_needed(c, "memmove")) i386_rt_memmove(c);
        if (i386_sym_needed(c, "memset")) i386_rt_memset(c);
        if (i386_sym_needed(c, "memcmp")) i386_rt_memcmp(c);
        if (i386_sym_needed(c, "setjmp")) i386_rt_setjmp(c);
        if (i386_sym_needed(c, "longjmp")) i386_rt_longjmp(c);
        if (i386_sym_needed(c, "malloc") || i386_sym_needed(c, "calloc") ||
            i386_sym_needed(c, "realloc") || i386_sym_needed(c, "free")) {
            i386_rt_heap(c);
        }
        if (i386_sym_needed(c, "__sgcc_f_open") || i386_sym_needed(c, "__sgcc_f_read") ||
            i386_sym_needed(c, "__sgcc_f_write") || i386_sym_needed(c, "__sgcc_f_close") ||
            i386_sym_needed(c, "__sgcc_f_remove") || i386_sym_needed(c, "__sgcc_f_rename")) {
            i386_rt_file_io(c);
        }
        if (c->nsym == before) break;
    }
}
