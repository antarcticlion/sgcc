// target_s370_os.inc — OS/360 の実行時（s370-os360）: 起動と終了、QSAM の入出力、PARM (MIT License)
// OS を直接呼ぶ所だけを命令で書き、行の組み立てと文字の変換は下の C のソース（sgcc_libc_prepare が足す）で行う。
//
// OS を呼ぶ間の R13 は、いつも __os_save（CSECT の中のセーブエリア）。スタックは使わせない。
// __os_save: +0 OS のセーブエリア（72 バイト。+4 に入口の R13）、+72 こちらの R11、+76 入口の R1、
//            +80 取った領域の番地、+84 その長さ

const char ts370_os360_src[] =
    "extern unsigned char __os_dcb_out[];\n"
    "extern unsigned char __os_dcb_err[];\n"
    "extern unsigned char __os_dcb_in[];\n"
    "extern void __os_open(unsigned int *list);\n"
    "extern void __os_close(unsigned int *list);\n"
    "extern void __os_put(unsigned char *dcb, unsigned char *rec);\n"
    "extern unsigned char *__os_get(unsigned char *dcb);\n"
    "extern void __os_return(int rc);\n"
    // IBM の Code Page 037 に '[' X'AD'・']' X'BD'・'|' X'4F' を合わせた表（s370m168 と同じ）
    "static const unsigned char __os_a2e[256] = {\n"
    "0x00,0x01,0x02,0x03,0x37,0x2D,0x2E,0x2F,0x16,0x05,0x15,0x0B,0x0C,0x0D,0x0E,0x0F,\n"
    "0x10,0x11,0x12,0x13,0x3C,0x3D,0x32,0x26,0x18,0x19,0x3F,0x27,0x1C,0x1D,0x1E,0x1F,\n"
    "0x40,0x5A,0x7F,0x7B,0x5B,0x6C,0x50,0x7D,0x4D,0x5D,0x5C,0x4E,0x6B,0x60,0x4B,0x61,\n"
    "0xF0,0xF1,0xF2,0xF3,0xF4,0xF5,0xF6,0xF7,0xF8,0xF9,0x7A,0x5E,0x4C,0x7E,0x6E,0x6F,\n"
    "0x7C,0xC1,0xC2,0xC3,0xC4,0xC5,0xC6,0xC7,0xC8,0xC9,0xD1,0xD2,0xD3,0xD4,0xD5,0xD6,\n"
    "0xD7,0xD8,0xD9,0xE2,0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,0xAD,0xE0,0xBD,0xB0,0x6D,\n"
    "0x79,0x81,0x82,0x83,0x84,0x85,0x86,0x87,0x88,0x89,0x91,0x92,0x93,0x94,0x95,0x96,\n"
    "0x97,0x98,0x99,0xA2,0xA3,0xA4,0xA5,0xA6,0xA7,0xA8,0xA9,0xC0,0x4F,0xD0,0xA1,0x07,\n"
    "0x20,0x21,0x22,0x23,0x24,0x25,0x06,0x17,0x28,0x29,0x2A,0x2B,0x2C,0x09,0x0A,0x1B,\n"
    "0x30,0x31,0x1A,0x33,0x34,0x35,0x36,0x08,0x38,0x39,0x3A,0x3B,0x04,0x14,0x3E,0xFF,\n"
    "0x41,0xAA,0x4A,0xB1,0x9F,0xB2,0x6A,0xB5,0xBB,0xB4,0x9A,0x8A,0xBA,0xCA,0xAF,0xBC,\n"
    "0x90,0x8F,0xEA,0xFA,0xBE,0xA0,0xB6,0xB3,0x9D,0xDA,0x9B,0x8B,0xB7,0xB8,0xB9,0xAB,\n"
    "0x64,0x65,0x62,0x66,0x63,0x67,0x9E,0x68,0x74,0x71,0x72,0x73,0x78,0x75,0x76,0x77,\n"
    "0xAC,0x69,0xED,0xEE,0xEB,0xEF,0xEC,0xBF,0x80,0xFD,0xFE,0xFB,0xFC,0xBA,0xAE,0x59,\n"
    "0x44,0x45,0x42,0x46,0x43,0x47,0x9C,0x48,0x54,0x51,0x52,0x53,0x58,0x55,0x56,0x57,\n"
    "0x8C,0x49,0xCD,0xCE,0xCB,0xCF,0xCC,0xE1,0x70,0xDD,0xDE,0xDB,0xDC,0x8D,0x8E,0xDF,\n"
    "};\n"
    "static const unsigned char __os_e2a[256] = {\n"
    "0x00,0x01,0x02,0x03,0x9C,0x09,0x86,0x7F,0x97,0x8D,0x8E,0x0B,0x0C,0x0D,0x0E,0x0F,\n"
    "0x10,0x11,0x12,0x13,0x9D,0x0A,0x08,0x87,0x18,0x19,0x92,0x8F,0x1C,0x1D,0x1E,0x1F,\n"
    "0x80,0x81,0x82,0x83,0x84,0x0A,0x17,0x1B,0x88,0x89,0x8A,0x8B,0x8C,0x05,0x06,0x07,\n"
    "0x90,0x91,0x16,0x93,0x94,0x95,0x96,0x04,0x98,0x99,0x9A,0x9B,0x14,0x15,0x9E,0x1A,\n"
    "0x20,0xA0,0xE2,0xE4,0xE0,0xE1,0xE3,0xE5,0xE7,0xF1,0xA2,0x2E,0x3C,0x28,0x2B,0x7C,\n"
    "0x26,0xE9,0xEA,0xEB,0xE8,0xED,0xEE,0xEF,0xEC,0xDF,0x21,0x24,0x2A,0x29,0x3B,0x7E,\n"
    "0x2D,0x2F,0xC2,0xC4,0xC0,0xC1,0xC3,0xC5,0xC7,0xD1,0xA6,0x2C,0x25,0x5F,0x3E,0x3F,\n"
    "0xF8,0xC9,0xCA,0xCB,0xC8,0xCD,0xCE,0xCF,0xCC,0x60,0x3A,0x23,0x40,0x27,0x3D,0x22,\n"
    "0xD8,0x61,0x62,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0xAB,0xBB,0xF0,0xFD,0xFE,0xB1,\n"
    "0xB0,0x6A,0x6B,0x6C,0x6D,0x6E,0x6F,0x70,0x71,0x72,0xAA,0xBA,0xE6,0xB8,0xC6,0xA4,\n"
    "0xB5,0x7E,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7A,0xA1,0xBF,0xD0,0x5B,0xDE,0xAE,\n"
    "0x5E,0xA3,0xA5,0xB7,0xA9,0xA7,0xB6,0xBC,0xBD,0xBE,0xAC,0xA8,0xAF,0x5D,0xB4,0xD7,\n"
    "0x7B,0x41,0x42,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0xAD,0xF4,0xF6,0xF2,0xF3,0xF5,\n"
    "0x7D,0x4A,0x4B,0x4C,0x4D,0x4E,0x4F,0x50,0x51,0x52,0xB9,0xFB,0xFC,0xF9,0xFA,0xFF,\n"
    "0x5C,0xF7,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5A,0xB2,0xD4,0xD6,0xD2,0xD3,0xD5,\n"
    "0x30,0x31,0x32,0x33,0x34,0x35,0x36,0x37,0x38,0x39,0xB3,0xDB,0xDC,0xD9,0xDA,0x9F,\n"
    "};\n"
    "static unsigned char __os_rec[2][132];\n"  // 書きかけの行（0 = SYSPRINT、1 = SYSTERM）
    "static int __os_col[2];\n"
    "static unsigned char __os_state[3];\n"     // 0 = まだ、1 = 開いた、2 = 開けない・閉じた
    "static unsigned char *__os_ip;\n"
    "static int __os_left;\n"                   // 読みかけの行の残り（改行を含む）
    "static char __os_text[128];\n"
    "static unsigned char *__os_dcb(int k) {\n"
    "  if (k == 0) return __os_dcb_out;\n"
    "  return k == 1 ? __os_dcb_err : __os_dcb_in;\n"
    "}\n"
    "static int __os_ready(int k) {\n"
    "  if (__os_state[k] == 0) {\n"
    "    unsigned char *d = __os_dcb(k);\n"
    "    unsigned int list = (unsigned int)d | (k == 2 ? 0x80000000u : 0x8F000000u);\n"
    "    __os_open(&list);\n"
    "    __os_state[k] = (d[48] & 0x10) ? 1 : 2;\n"
    "  }\n"
    "  return __os_state[k] == 1;\n"
    "}\n"
    "static void __os_line(int k) {\n"
    "  int i;\n"
    "  for (i = __os_col[k]; i < 132; i++) __os_rec[k][i] = 0x40;\n"
    "  __os_col[k] = 0;\n"
    "  __os_put(__os_dcb(k), __os_rec[k]);\n"
    "}\n"
    "static int __os_outc(int k, int c) {\n"
    "  c = c & 255;\n"
    "  if (k == 1 && !__os_ready(1)) k = 0;\n"
    "  if (k == 0 && !__os_ready(0)) return -1;\n"
    "  if (c == 10) { __os_line(k); return c; }\n"
    "  if (c == 13) return c;\n"
    "  if (__os_col[k] == 132) __os_line(k);\n"
    "  if (c == 9) {\n"
    "    do { __os_rec[k][__os_col[k]++] = 0x40; } while ((__os_col[k] & 7) && __os_col[k] < 132);\n"
    "    return c;\n"
    "  }\n"
    "  __os_rec[k][__os_col[k]++] = (c < 32 || (c >= 127 && c < 160)) ? 0x40 : __os_a2e[c];\n"
    "  return c;\n"
    "}\n"
    "int __os_putchar(int c) { return __os_outc(0, c); }\n"
    "int __os_getchar(void) {\n"
    "  if (__os_left == 0) {\n"
    "    unsigned char *p;\n"
    "    int n;\n"
    "    if (!__os_ready(2)) return -1;\n"
    "    if (__os_col[0]) __os_line(0);\n"
    "    if (__os_col[1]) __os_line(1);\n"
    "    p = __os_get(__os_dcb_in);\n"
    "    if (p == 0) {\n"
    "      unsigned int list = (unsigned int)__os_dcb_in | 0x80000000u;\n"
    "      __os_close(&list);\n"
    "      __os_state[2] = 2;\n"
    "      return -1;\n"
    "    }\n"
    "    if ((__os_dcb_in[36] & 0xC0) == 0x40) {\n"
    "      n = ((p[0] << 8) | p[1]) - 4;\n"
    "      p = p + 4;\n"
    "      if (n < 0) n = 0;\n"
    "    } else {\n"
    "      n = (__os_dcb_in[82] << 8) | __os_dcb_in[83];\n"
    "      while (n > 0 && p[n - 1] == 0x40) n--;\n"
    "    }\n"
    "    __os_ip = p;\n"
    "    __os_left = n + 1;\n"
    "  }\n"
    "  __os_left--;\n"
    "  return __os_left == 0 ? 10 : __os_e2a[*__os_ip++];\n"
    "}\n"
    "int __os_write(int h, const unsigned char *p, unsigned int n) {\n"
    "  unsigned int i;\n"
    "  if (h != 1 && h != 2) return -1;\n"
    "  for (i = 0; i < n; i++) {\n"
    "    if (__os_outc(h - 1, p[i]) < 0) return -1;\n"
    "  }\n"
    "  return (int)n;\n"
    "}\n"
    "int __os_read(int h, unsigned char *p, unsigned int n) {\n"
    "  unsigned int i;\n"
    "  if (h != 0) return -1;\n"
    "  for (i = 0; i < n; i++) {\n"
    "    int c = __os_getchar();\n"
    "    if (c < 0) break;\n"
    "    p[i] = (unsigned char)c;\n"
    "    if (c == 10) return (int)i + 1;\n"
    "  }\n"
    "  return (int)i;\n"
    "}\n"
    "int __os_puts(const char *s) {\n"
    "  while (*s) {\n"
    "    if (__os_outc(0, *s++) < 0) return -1;\n"
    "  }\n"
    "  return __os_outc(0, 10) < 0 ? -1 : 0;\n"
    "}\n"
    "void __os_putint(int v) {\n"
    "  char b[12];\n"
    "  int i = 0;\n"
    "  unsigned int u = v < 0 ? 0u - (unsigned int)v : (unsigned int)v;\n"
    "  if (v < 0) __os_outc(0, 45);\n"
    "  do { b[i++] = (char)(48u + u % 10u); u = u / 10u; } while (u);\n"
    "  while (i > 0) __os_outc(0, b[--i]);\n"
    "}\n"
    "void __os_exit(int rc) {\n"
    "  int k;\n"
    "  if (__os_col[0]) __os_line(0);\n"
    "  if (__os_col[1]) __os_line(1);\n"
    "  for (k = 0; k < 3; k++) {\n"
    "    if (__os_state[k] == 1) {\n"
    "      unsigned int list = (unsigned int)__os_dcb(k) | 0x80000000u;\n"
    "      __os_state[k] = 2;\n"
    "      __os_close(&list);\n"
    "    }\n"
    "  }\n"
    "  __os_return(rc & 255);\n"
    "}\n"
    "void __os_abort(void) { __os_exit(1); }\n"
    // 入口の R1 から、空白で区切った ASCII の引数を作る。1 バイト目が X'80' なら OS の PARM（2 バイトの長さと文字）、
    // ほかは CMS の 8 バイトずつの語（初めは命令名、終わりは X'FF'）。CMS を番地として読むと異常終了になる
    "char *__os_parm(unsigned char *r1) {\n"
    "  int n = 0;\n"
    "  r1 = (unsigned char *)((unsigned int)r1 & 0xFFFFFFu);\n"
    "  if (r1 && r1[0] == 0x80) {\n"
    "    unsigned char *p = (unsigned char *)(*(unsigned int *)r1 & 0xFFFFFFu);\n"
    "    int k = (p[0] << 8) | p[1];\n"
    "    while (n < k && n < 126) { __os_text[n] = (char)__os_e2a[p[2 + n]]; n++; }\n"
    "  } else if (r1 && r1[0] != 0xFF) {\n"
    "    for (r1 = r1 + 8; *r1 != 0xFF && n < 118; r1 = r1 + 8) {\n"
    "      int i;\n"
    "      if (n > 0) __os_text[n++] = 32;\n"
    "      for (i = 0; i < 8 && r1[i] != 0x40; i++) __os_text[n++] = (char)__os_e2a[r1[i]];\n"
    "    }\n"
    "  }\n"
    "  __os_text[n] = 0;\n"
    "  return __os_text;\n"
    "}\n";

// C の名前 -> 上の関数
static const struct {
    const char *name, *to;
} k_os_alias[] = {
    {"putchar", "__os_putchar"}, {"getchar", "__os_getchar"}, {"puts", "__os_puts"}, {"putint", "__os_putint"},
    {"exit", "__os_exit"}, {"_exit", "__os_exit"}, {"abort", "__os_abort"}, {"s370_wto", "__os_puts"},
    {"__sgcc_f_read", "__os_read"}, {"__sgcc_f_write", "__os_write"},
};
#define OS_NALIAS (sizeof k_os_alias / sizeof k_os_alias[0])

// この名前を OS/360 版の実行時で受けるか（need_* を立てない）
static bool os_mark(s370_cg_t *c, const char *name) {
    for (unsigned i = 0; i < OS_NALIAS; i++) {
        if (strcmp(name, k_os_alias[i].name) == 0) { c->os_want |= 1u << i; return true; }
    }
    if (is_gfx_name(name) || strcmp(name, "s370_stidp") == 0) {
        cg_err(c, 0, "'%s' is not available on --target=s370-os360", name);
        return true;
    }
    return is_sys_name(name);   // 残りの __sgcc_f_* は無い（undefined symbol になる）
}

// OS を呼ぶ前後。R13 を __os_save にし、終わったら R11・R13 を戻して帰る
static void os_enter(s370_cg_t *c) {
    e_enter(c, 0u);
    e_load_sym(c, R12, "__os_save", 0);
    e_st(c, R11, R12, 72u);
    e_lr(c, R13, R12);
}
static void os_leave(s370_cg_t *c) {
    e_l(c, R11, R13, 72u);
    e_leave(c);
}

static void os_start(s370_cg_t *c) {
    char lp[48], dn[48], ok[48];
    new_lbl(c, lp); new_lbl(c, dn); new_lbl(c, ok);
    sym_define_here(c, "_start");
    e_rs(c, 0x90u, R14, R12, R13, 12u);     // STM 14,12,12(13)
    e_load_sym(c, R12, "__os_save", 0);
    e_st(c, R13, R12, 4u);
    e_st(c, R12, R13, 8u);
    e_st(c, R1, R12, 76u);
    e_lr(c, R13, R12);
    e_load_sym(c, R4, "__bss_start", 0);    // .bss を 0 にする（4 バイトずつ。両端は 8 の倍数）
    e_load_sym(c, R5, "__bss_end", 0);
    e_sr(c, R0, R0);
    sym_define_here(c, lp);
    e_clr(c, R4, R5);
    e_jcc(c, CC_GE, dn);
    e_st(c, R0, R4, 0u);
    e_la(c, R4, 0, R4, 4u);
    e_jmp(c, lp);
    sym_define_here(c, dn);
    // GETMAIN VC（64KB + 24KB から 1MB）。終わりの 24KB は返す（OPEN がバッファに使う）
    e_load_sym(c, R1, "__os_getmain", 0);
    e_svc(c, 4u);
    e_ltr(c, R15, R15);
    e_jcc(c, CC_EQ, ok);
    e_l(c, R13, R13, 4u);
    e_l(c, R14, R13, 12u);
    e_rs(c, 0x98u, R0, R12, R13, 20u);      // LM 0,12,20(13)
    e_la(c, R15, 0, 0, 16u);
    e_bcr(c, CC_ALL, R14);
    sym_define_here(c, ok);
    e_l(c, R8, R13, 84u);
    e_imm32(c, R0, 24576u);
    e_sr(c, R8, R0);
    e_st(c, R8, R13, 84u);
    e_l(c, R1, R13, 80u);
    e_ar(c, R1, R8);
    e_la(c, R1, 0, R1, 0u);                 // 上位バイトを 0 に
    e_lr(c, R9, R1);
    e_svc(c, 10u);
    e_l(c, R7, R13, 76u);                   // 入口の R1
    e_lr(c, R13, R9);                       // スタックは領域の終わりから
    e_lr(c, R11, R13);
    if (c->unit->args_wrapper) {
        e_push(c, R7);
        e_call_sym(c, "__os_parm");
        e_add_sp(c, 4u);
        e_push(c, R1);
        e_call_sym(c, "__sgcc_start_main");
        e_add_sp(c, 4u);
    } else {
        e_call_sym(c, "main");
    }
    e_push(c, R1);
    e_call_sym(c, "__os_exit");
}

// DCB（96 バイト、DSORG=PS）。値は IBM のマクロが作るものと同じ
static void os_dcb(s370_cg_t *c, const char *sym, const uint8_t dd[8], bool in) {
    static const struct { uint8_t at, v; } k_same[] = {
        {23, 1}, {26, 0x40}, {31, 1}, {35, 1}, {48, 2}, {55, 1}, {59, 1}, {71, 1}, {75, 1}, {79, 1}, {87, 1}, {95, 1}};
    uint8_t d[96];
    memset(d, 0, sizeof d);
    for (unsigned i = 0; i < sizeof k_same / sizeof k_same[0]; i++) d[k_same[i].at] = k_same[i].v;
    memcpy(d + 40, dd, 8);
    if (in) {
        d[35] = 0;
        d[50] = 0x48;                       // MACRF=(GL)
    } else {
        d[36] = 0x80;                       // RECFM=F
        d[51] = 0x50;                       // MACRF=(PM)
        d[63] = d[83] = 132;                // BLKSIZE、LRECL
    }
    align_img(c, 4u);
    sym_define_here(c, sym);
    const uint32_t at = c->img.len;
    for (unsigned i = 0; i < sizeof d; i++) b8(c, d[i]);
    if (in) {
        add_fix32(c, at + 32u, "__os_eod", 0);      // EODAD
        add_fix32(c, at + 36u, "__os_exlst", 0);    // EXLST（RECFM は 0 で、OPEN が入れる）
    }
}

static void emit_rt_os(s370_cg_t *c) {
    static const uint8_t k_dd[3][8] = {
        {0xE2, 0xE8, 0xE2, 0xD7, 0xD9, 0xC9, 0xD5, 0xE3},   // SYSPRINT
        {0xE2, 0xE8, 0xE2, 0xE3, 0xC5, 0xD9, 0xD4, 0x40},   // SYSTERM
        {0xE2, 0xE8, 0xE2, 0xC9, 0xD5, 0x40, 0x40, 0x40}};  // SYSIN
    // SYSIN の DCB exit。R1 = DCB、R15 = ここ。決まっていない項目だけを F・80・LRECL と同じ値にする
    static const uint8_t k_exit[] = {
        0x95, 0x00, 0x10, 0x24, 0x47, 0x70, 0xF0, 0x0C, 0x92, 0x80, 0x10, 0x24,     // CLI 36(1),0; BNE; MVI 36(1),X'80'
        0x48, 0x00, 0x10, 0x52, 0x12, 0x00, 0x47, 0x70, 0xF0, 0x1E,                 // LH 0,82(,1); LTR; BNZ
        0x41, 0x00, 0x00, 0x50, 0x40, 0x00, 0x10, 0x52,                             // LA 0,80; STH 0,82(,1)
        0x48, 0x00, 0x10, 0x3E, 0x12, 0x00, 0x47, 0x70, 0xF0, 0x30,                 // LH 0,62(,1); LTR; BNZ
        0x48, 0x00, 0x10, 0x52, 0x40, 0x00, 0x10, 0x3E, 0x07, 0xFE};                // LH 0,82(,1); STH 0,62(,1); BR 14

    for (unsigned i = 0; i < OS_NALIAS; i++) {
        if (!(c->os_want & (1u << i))) continue;
        align_img(c, 2u);
        sym_define_here(c, k_os_alias[i].name);
        e_jmp(c, k_os_alias[i].to);
    }
    align_img(c, 2u);
    static const struct { const char *name; uint8_t svc; } k_list[] = {{"__os_open", 19u}, {"__os_close", 20u}};
    for (unsigned i = 0; i < 2u; i++) {
        sym_define_here(c, k_list[i].name);
        os_enter(c);
        e_l(c, R1, R11, 8u);
        e_svc(c, k_list[i].svc);
        os_leave(c);
    }
    sym_define_here(c, "__os_put");
    os_enter(c);
    e_l(c, R1, R11, 8u);
    e_l(c, R0, R11, 12u);
    e_l(c, R15, R1, 48u);
    e_balr(c, R14, R15);
    os_leave(c);

    // ロケートモードの GET。レコードの番地か 0（終わり）を返す
    char done[48];
    new_lbl(c, done);
    sym_define_here(c, "__os_get");
    os_enter(c);
    e_l(c, R1, R11, 8u);
    e_l(c, R15, R1, 48u);
    e_balr(c, R14, R15);
    e_la(c, R1, 0, R1, 0u);
    sym_define_here(c, done);
    os_leave(c);
    sym_define_here(c, "__os_eod");         // OS はここへ直接来る
    e_load_sym(c, R13, "__os_save", 0);
    e_sr(c, R1, R1);
    e_jmp(c, done);

    // 領域を返し、入口のレジスタに戻して OS へ
    sym_define_here(c, "__os_return");
    e_l(c, R9, R13, 0u);
    e_load_sym(c, R13, "__os_save", 0);
    e_l(c, R1, R13, 80u);
    e_l(c, R0, R13, 84u);
    e_svc(c, 10u);
    e_lr(c, R15, R9);
    e_l(c, R13, R13, 4u);
    e_l(c, R14, R13, 12u);
    e_rs(c, 0x98u, R0, R12, R13, 20u);
    e_bcr(c, CC_ALL, R14);

    sym_define_here(c, "__os_dcbexit");
    for (unsigned i = 0; i < sizeof k_exit; i++) b8(c, k_exit[i]);

    align_img(c, 8u);
    sym_define_here(c, "__os_save");
    for (unsigned i = 0; i < 88u; i++) b8(c, 0u);
    sym_define_here(c, "__os_getmain");
    add_fix32(c, c->img.len, "__os_minmax", 0);
    b32(c, 0u);
    add_fix32(c, c->img.len, "__os_save", 80);
    b32(c, 0u);
    b32(c, 0xE0000000u);                    // VC、サブプール 0
    sym_define_here(c, "__os_minmax");
    b32(c, 65536u + 24576u);
    b32(c, 1048576u);
    sym_define_here(c, "__os_exlst");
    add_fix32(c, c->img.len, "__os_dcbexit", (int32_t)0x85000000u);
    b32(c, 0u);
    os_dcb(c, "__os_dcb_out", k_dd[0], false);
    os_dcb(c, "__os_dcb_err", k_dd[1], false);
    os_dcb(c, "__os_dcb_in", k_dd[2], true);
}
