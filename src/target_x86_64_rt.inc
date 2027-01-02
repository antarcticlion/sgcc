// target_x86_64_rt.inc — x86-64 の起動コードと実行時 (MIT License)
// 機械語で書くのは、起動・setjmp / longjmp・システムコールと輸入関数への橋渡しだけ。残りは下の C の
// ソースから、呼ばれている関数だけを自分で翻訳する（文字列リテラルは使わない: 名前がぶつかる）
static const char k_x64_rt_src[] =
    "typedef unsigned long long __sgcc_rt64_u;\n"
#define X64_U "__sgcc_rt64_u"
    X64_U " strlen(const char *s) { const char *p = s; while (*p) p++; return (" X64_U ")(p - s); }\n"
    "int strcmp(const char *a, const char *b) {\n"
    "  while (*a && *a == *b) { a++; b++; }\n"
    "  return (int)(unsigned char)*a - (int)(unsigned char)*b;\n"
    "}\n"
    "int strncmp(const char *a, const char *b, " X64_U " n) {\n"
    "  for (; n; n--, a++, b++) {\n"
    "    if (*a != *b) return (int)(unsigned char)*a - (int)(unsigned char)*b;\n"
    "    if (!*a) break;\n"
    "  }\n"
    "  return 0;\n"
    "}\n"
    "char *strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++) != 0) {} return r; }\n"
    "char *strncpy(char *d, const char *s, " X64_U " n) {\n"
    "  char *r = d;\n"
    "  for (; n && *s; n--) *d++ = *s++;\n"
    "  for (; n; n--) *d++ = 0;\n"
    "  return r;\n"
    "}\n"
    "void *memcpy(void *d, const void *s, " X64_U " n) {\n"
    "  char *p = (char *)d; const char *q = (const char *)s;\n"
    "  for (; n >= 8; n -= 8, p += 8, q += 8) *(" X64_U " *)p = *(const " X64_U " *)q;\n"
    "  for (; n; n--) *p++ = *q++;\n"
    "  return d;\n"
    "}\n"
    "void *memmove(void *d, const void *s, " X64_U " n) {\n"
    "  char *p = (char *)d; const char *q = (const char *)s;\n"
    "  if (p <= q || p >= q + n) {\n"
    "    for (; n >= 8; n -= 8, p += 8, q += 8) *(" X64_U " *)p = *(const " X64_U " *)q;\n"
    "    for (; n; n--) *p++ = *q++;\n"
    "    return d;\n"
    "  }\n"
    "  while (n & 7) { n--; p[n] = q[n]; }\n"
    "  while (n) { n -= 8; *(" X64_U " *)(p + n) = *(const " X64_U " *)(q + n); }\n"
    "  return d;\n"
    "}\n"
    "void *memset(void *d, int c, " X64_U " n) {\n"
    "  char *p = (char *)d; " X64_U " v = (unsigned char)c;\n"
    "  v *= 0x0101010101010101ull;\n"
    "  for (; n >= 8; n -= 8, p += 8) *(" X64_U " *)p = v;\n"
    "  for (; n; n--) *p++ = (char)v;\n"
    "  return d;\n"
    "}\n"
    "int memcmp(const void *a, const void *b, " X64_U " n) {\n"
    "  const unsigned char *p = (const unsigned char *)a, *q = (const unsigned char *)b;\n"
    "  for (; n; n--, p++, q++) if (*p != *q) return (int)*p - (int)*q;\n"
    "  return 0;\n"
    "}\n"
    // ---- Windows ----
    "#ifdef _WIN64\n"
    "void *__k32_GetStdHandle(unsigned n);\n"
    "int __k32_WriteFile(void *h, const void *p, unsigned n, unsigned *w, void *o);\n"
    "int __k32_ReadFile(void *h, void *p, unsigned n, unsigned *r, void *o);\n"
    "void __k32_ExitProcess(unsigned code);\n"
    "void *__k32_GetProcessHeap(void);\n"
    "void *__k32_HeapAlloc(void *h, unsigned f, " X64_U " n);\n"
    "void *__k32_HeapReAlloc(void *h, unsigned f, void *p, " X64_U " n);\n"
    "int __k32_HeapFree(void *h, unsigned f, void *p);\n"
    "void *__k32_CreateFileA(const char *p, unsigned a, unsigned s, void *sec, unsigned d, unsigned f, void *t);\n"
    "int __k32_CloseHandle(void *h);\n"
    "int __k32_DeleteFileA(const char *p);\n"
    "int __k32_MoveFileA(const char *a, const char *b);\n"
    "char *__k32_GetCommandLineA(void);\n"
    "static int __sgcc_rt64_out(const void *p, unsigned n) {\n"
    "  unsigned w = 0;\n"
    "  return __k32_WriteFile(__k32_GetStdHandle(0xFFFFFFF5u), p, n, &w, (void *)0) ? (int)w : -1;\n"
    "}\n"
    "int getchar(void) {\n"
    "  unsigned char b = 0; unsigned r = 0;\n"
    "  if (!__k32_ReadFile(__k32_GetStdHandle(0xFFFFFFF6u), &b, 1u, &r, (void *)0) || r == 0) return -1;\n"
    "  return b;\n"
    "}\n"
    "void exit(int code) { __k32_ExitProcess((unsigned)code); for (;;) {} }\n"
    "void *malloc(" X64_U " n) { return __k32_HeapAlloc(__k32_GetProcessHeap(), 0u, n); }\n"
    "void *calloc(" X64_U " m, " X64_U " n) {\n"
    "  if (n != 0 && m > ~0ull / n) return (void *)0;\n"
    "  return __k32_HeapAlloc(__k32_GetProcessHeap(), 8u, m * n);\n"
    "}\n"
    "void *realloc(void *p, " X64_U " n) {\n"
    "  if (!p) return __k32_HeapAlloc(__k32_GetProcessHeap(), 0u, n);\n"
    "  return __k32_HeapReAlloc(__k32_GetProcessHeap(), 0u, p, n);\n"
    "}\n"
    "void free(void *p) { if (p) __k32_HeapFree(__k32_GetProcessHeap(), 0u, p); }\n"
    "int __sgcc_f_open(const char *p, int create) {\n" // ハンドルは 32 ビットに収まると決められている
    "  void *h = create ? __k32_CreateFileA(p, 0x40000000u, 0u, (void *)0, 2u, 0x80u, (void *)0)\n"
    "                   : __k32_CreateFileA(p, 0x80000000u, 1u, (void *)0, 3u, 0x80u, (void *)0);\n"
    "  return (int)(long long)h;\n"
    "}\n"
    "static void *__sgcc_rt64_handle(int h) {\n" // 0・1・2 は標準入出力（本当のハンドルは 4 の倍数で 0 でない）
    "  return ((unsigned)h < 3u) ? __k32_GetStdHandle(0xFFFFFFF6u - (unsigned)h) : (void *)(long long)h;\n"
    "}\n"
    "int __sgcc_f_read(int h, void *p, unsigned n) {\n"
    "  unsigned r = 0;\n"
    "  return __k32_ReadFile(__sgcc_rt64_handle(h), p, n, &r, (void *)0) ? (int)r : -1;\n"
    "}\n"
    "int __sgcc_f_write(int h, const void *p, unsigned n) {\n"
    "  unsigned w = 0;\n"
    "  return __k32_WriteFile(__sgcc_rt64_handle(h), p, n, &w, (void *)0) ? (int)w : -1;\n"
    "}\n"
    "int __sgcc_f_close(int h) { return __k32_CloseHandle((void *)(long long)h) ? 0 : -1; }\n"
    "int __sgcc_f_remove(const char *p) { return __k32_DeleteFileA(p) ? 0 : -1; }\n"
    "int __sgcc_f_rename(const char *a, const char *b) { return __k32_MoveFileA(a, b) ? 0 : -1; }\n"
    // コマンド行を分ける。二重引用符の中の空白では分けない（\" は引用符そのもの）
    "static char __sgcc_rt64_line[4096];\n"
    "static char *__sgcc_rt64_argv[128];\n"
    "int __sgcc_rt64_args(char ***out) {\n"
    "  const char *s = __k32_GetCommandLineA();\n"
    "  char *d = __sgcc_rt64_line, *end = __sgcc_rt64_line + 4094;\n"
    "  int n = 0;\n"
    "  for (;;) {\n"
    "    int q = 0;\n"
    "    while (*s == ' ' || *s == '\\t') s++;\n"
    "    if (!*s || n >= 127 || d >= end) break;\n"
    "    __sgcc_rt64_argv[n++] = d;\n"
    "    while (*s && (q || (*s != ' ' && *s != '\\t'))) {\n"
    "      if (*s == '\\\\' && s[1] == '\"') s++;\n"
    "      else if (*s == '\"') { q = !q; s++; continue; }\n"
    "      if (d < end) *d++ = *s;\n"
    "      s++;\n"
    "    }\n"
    "    *d++ = 0;\n"
    "  }\n"
    "  __sgcc_rt64_argv[n] = (char *)0;\n"
    "  *out = __sgcc_rt64_argv;\n"
    "  return n;\n"
    "}\n"
    "char *__sgcc_rt64_cmdline(void) {\n" // WinMain へはプログラムの名前を除いて渡す
    "  char *s = __k32_GetCommandLineA();\n"
    "  int q = 0;\n"
    "  while (*s && (q || (*s != ' ' && *s != '\\t'))) { if (*s == '\"') q = !q; s++; }\n"
    "  while (*s == ' ' || *s == '\\t') s++;\n"
    "  return s;\n"
    "}\n"
    "#else\n"
    // ---- Linux ----
    "long long __sgcc_rt64_sys(long long n, long long a, long long b, long long c);\n"
    "static int __sgcc_rt64_out(const void *p, unsigned n) {\n"
    "  return (int)__sgcc_rt64_sys(1, 1, (long long)p, n);\n"
    "}\n"
    "int getchar(void) {\n"
    "  unsigned char b = 0;\n"
    "  return (__sgcc_rt64_sys(0, 0, (long long)&b, 1) == 1) ? (int)b : -1;\n"
    "}\n"
    "void exit(int code) { for (;;) __sgcc_rt64_sys(231, code, 0, 0); }\n"
    // 先頭に大きさと使用中の印（16 バイト）を置く、最初に合うものを取る方式
    "typedef struct __sgcc_rt64_h { " X64_U " size, used; } __sgcc_rt64_h;\n"
    "static char *__sgcc_rt64_lo, *__sgcc_rt64_hi;\n"
    "void *malloc(" X64_U " n) {\n"
    "  if (n > 0x7FFFFFFFFFFFll) return (void *)0;\n"
    "  " X64_U " need = ((n + 15) & ~15ull) + 16;\n"
    "  if (!__sgcc_rt64_lo) {\n"
    "    char *b = (char *)((__sgcc_rt64_sys(12, 0, 0, 0) + 15) & ~15ll);\n"
    "    __sgcc_rt64_lo = __sgcc_rt64_hi = b;\n"
    "  }\n"
    "  char *p = __sgcc_rt64_lo, *last = (char *)0;\n"
    "  while (p < __sgcc_rt64_hi) {\n"
    "    __sgcc_rt64_h *h = (__sgcc_rt64_h *)p;\n"
    "    if (!h->used) {\n"
    "      char *q = p + h->size;\n"
    "      while (q < __sgcc_rt64_hi && !((__sgcc_rt64_h *)q)->used) { h->size += ((__sgcc_rt64_h *)q)->size; q = p + h->size; }\n"
    "      if (h->size >= need) break;\n"
    "    }\n"
    "    last = p;\n"
    "    p += h->size;\n"
    "  }\n"
    "  if (p >= __sgcc_rt64_hi) {\n"
    "    if (last && !((__sgcc_rt64_h *)last)->used) p = last;\n"
    "    char *want = p + ((need + 65535) & ~65535ull);\n"
    "    if ((char *)__sgcc_rt64_sys(12, (long long)want, 0, 0) != want) return (void *)0;\n"
    "    ((__sgcc_rt64_h *)p)->size = (" X64_U ")(want - p);\n"
    "    ((__sgcc_rt64_h *)p)->used = 0;\n"
    "    __sgcc_rt64_hi = want;\n"
    "  }\n"
    "  __sgcc_rt64_h *h = (__sgcc_rt64_h *)p;\n"
    "  if (h->size - need >= 32) {\n"
    "    __sgcc_rt64_h *r = (__sgcc_rt64_h *)(p + need);\n"
    "    r->size = h->size - need;\n"
    "    r->used = 0;\n"
    "    h->size = need;\n"
    "  }\n"
    "  h->used = 1;\n"
    "  return p + 16;\n"
    "}\n"
    "void free(void *p) { if (p) ((__sgcc_rt64_h *)p)[-1].used = 0; }\n"
    "void *calloc(" X64_U " m, " X64_U " n) {\n"
    "  if (n != 0 && m > ~0ull / n) return (void *)0;\n"
    "  void *p = malloc(m * n);\n"
    "  if (p) memset(p, 0, m * n);\n"
    "  return p;\n"
    "}\n"
    "void *realloc(void *p, " X64_U " n) {\n"
    "  if (!p) return malloc(n);\n"
    "  if (n == 0) { free(p); return (void *)0; }\n"
    "  " X64_U " old = ((__sgcc_rt64_h *)p)[-1].size - 16;\n"
    "  if (n <= old) return p;\n"
    "  void *q = malloc(n);\n"
    "  if (q) { memcpy(q, p, old); free(p); }\n"
    "  return q;\n"
    "}\n"
    "int __sgcc_f_open(const char *p, int create) {\n" // 0x241 = O_WRONLY | O_CREAT | O_TRUNC
    "  return (int)__sgcc_rt64_sys(2, (long long)p, create ? 0x241 : 0, 0644);\n"
    "}\n"
    "int __sgcc_f_read(int h, void *p, unsigned n) { return (int)__sgcc_rt64_sys(0, h, (long long)p, n); }\n"
    "int __sgcc_f_write(int h, const void *p, unsigned n) { return (int)__sgcc_rt64_sys(1, h, (long long)p, n); }\n"
    "int __sgcc_f_close(int h) { return (int)__sgcc_rt64_sys(3, h, 0, 0); }\n"
    "int __sgcc_f_remove(const char *p) { return (int)__sgcc_rt64_sys(87, (long long)p, 0, 0); }\n"
    "int __sgcc_f_rename(const char *a, const char *b) { return (int)__sgcc_rt64_sys(82, (long long)a, (long long)b, 0); }\n"
    "#endif\n"
    // ---- 共通 ----
    "void abort(void) { exit(134); }\n"
    "int putchar(int c) { unsigned char b = (unsigned char)c; __sgcc_rt64_out(&b, 1u); return b; }\n"
    "int puts(const char *s) {\n"
    "  unsigned char nl = 10;\n"
    "  __sgcc_rt64_out(s, (unsigned)strlen(s));\n"
    "  __sgcc_rt64_out(&nl, 1u);\n"
    "  return 0;\n"
    "}\n"
    "void putint(int v) {\n"
    "  char b[12]; int i = 12; unsigned u = v < 0 ? 0u - (unsigned)v : (unsigned)v;\n"
    "  do { b[--i] = (char)('0' + u % 10u); u /= 10u; } while (u);\n"
    "  if (v < 0) b[--i] = '-';\n"
    "  __sgcc_rt64_out(b + i, (unsigned)(12 - i));\n"
    "}\n";
#undef X64_U

typedef struct { bool main, main_args, winmain, dllmain, dll; } x64_entry_t;

static void x64_startup(x64_ctx_t *c, const x64_entry_t *e) {
    x64_def_sym(c, "_start", X64_SEC_TEXT, c->code.len, true);
    if (c->fmt == X64_FMT_ELF) {
        x64_rr(c, 0, 0, 0x33, RBP, RBP);
        x64_ld64(c, RDI, x64_m(RSP, 0));   // argc
        x64_lea(c, RSI, x64_m(RSP, 8));    // argv
        x64_raw(c, 4, 0x48, 0x8D, 0x54, 0xFE); // LEA RDX, [RSI + RDI * 8 + 8]（環境変数）
        e8(c, 8);
        x64_alu_imm(c, 4, RSP, -16, 8);
        x64_call_sym(c, "main");
        x64_mov32_rr(c, RDI, RAX);
        x64_mov_imm(c, RAX, 231, false); // exit_group
        x64_raw(c, 3, 0x0F, 0x05, 0xF4, 0);
        return;
    }
    const uint32_t start = c->code.len;
    x64_push_r(c, RBP);
    x64_rr(c, 0, F_W, 0x8B, RBP, RSP);
    x64_alu_imm(c, 5, RSP, 48, 8);
    if (e->dll) { // 引数はレジスタに入ったまま渡る
        if (e->dllmain) x64_call_sym(c, "DllMain");
        else x64_mov_imm(c, RAX, 1, false);
        e8(c, 0xC9);
        e8(c, 0xC3);
    } else {
        if (e->winmain && !e->main) {
            x64_call_sym(c, "__sgcc_rt64_cmdline");
            x64_st64(c, x64_m(RBP, -8), RAX);
            x64_mov_imm(c, RCX, 0, false);
            x64_iat(c, 0x15, "KERNEL32.dll", "GetModuleHandleA");
            x64_mov_rr(c, RCX, RAX);
            x64_mov_imm(c, RDX, 0, false);
            x64_ld64(c, R8, x64_m(RBP, -8));
            x64_mov_imm(c, R9, 1, false); // SW_SHOWNORMAL
            x64_call_sym(c, "WinMain");
        } else {
            if (e->main_args) {
                x64_lea(c, RCX, x64_m(RBP, -8));
                x64_call_sym(c, "__sgcc_rt64_args");
                x64_mov32_rr(c, RCX, RAX);
                x64_ld64(c, RDX, x64_m(RBP, -8));
            }
            x64_call_sym(c, "main");
        }
        x64_mov32_rr(c, RCX, RAX);
        x64_iat(c, 0x15, "KERNEL32.dll", "ExitProcess");
        e8(c, 0xCC);
    }
    pl_add(&c->fstart, start);
    pl_add(&c->fend, c->code.len);
}

// 機械語で書く実行時。jmp_buf は RBX・RBP・R12〜R15・RSP・戻り番地、Win64 はさらに RDI・RSI・XMM6〜15
static bool x64_rt_native(x64_ctx_t *c, const char *name) {
    static const uint8_t keep[] = {RBX, RBP, R12, R13, R14, R15, RDI, RSI};
    const bool pe = (c->fmt == X64_FMT_PE);
    const int env = pe ? RCX : RDI, val = pe ? RDX : RSI;
    const int nk = pe ? 8 : 6;
    if (sgcc_is_shared_var(name)) {
        c->bss_len = (c->bss_len + 7u) & ~7u;
        x64_def_sym(c, name, X64_SEC_BSS, c->bss_len, true);
        c->bss_len += name[0] == 'e' ? 4u : 128u; // errno / 16 個のシグナルの表
        return true;
    }
    if (pe && strncmp(name, "__k32_", 6) == 0) {
        x64_def_sym(c, name, X64_SEC_TEXT, c->code.len, false);
        x64_iat(c, 0x25, "KERNEL32.dll", name + 6);
        return true;
    }
    if (!pe && strcmp(name, "__sgcc_rt64_sys") == 0) {
        x64_def_sym(c, name, X64_SEC_TEXT, c->code.len, false);
        x64_mov_rr(c, RAX, RDI);
        x64_mov_rr(c, RDI, RSI);
        x64_mov_rr(c, RSI, RDX);
        x64_mov_rr(c, RDX, RCX);
        x64_raw(c, 3, 0x0F, 0x05, 0xC3, 0);
        return true;
    }
    if (strcmp(name, "setjmp") == 0 || strcmp(name, "_setjmp") == 0) {
        x64_def_sym(c, name, X64_SEC_TEXT, c->code.len, true);
        for (int i = 0; i < nk; i++) x64_st64(c, x64_m(env, 16 + i * 8), keep[i]);
        x64_lea(c, RAX, x64_m(RSP, 8));
        x64_st64(c, x64_m(env, 0), RAX);
        x64_ld64(c, RAX, x64_m(RSP, 0));
        x64_st64(c, x64_m(env, 8), RAX);
        for (int i = 6; pe && i < 16; i++) x64_rm(c, 0, 0, 0x0F11, i, x64_m(env, 80 + (i - 6) * 16), 0);
        x64_mov_imm(c, RAX, 0, false);
        e8(c, 0xC3);
        return true;
    }
    if (strcmp(name, "longjmp") == 0) {
        x64_def_sym(c, name, X64_SEC_TEXT, c->code.len, true);
        x64_mov32_rr(c, RAX, val);
        x64_test(c, RAX, 4);
        const uint32_t j = x64_jcc(c, CC_NE);
        x64_mov_imm(c, RAX, 1, false);
        x64_patch_here(c, j);
        x64_mov_rr(c, RDX, env);
        for (int i = 6; pe && i < 16; i++) x64_rm(c, 0, 0, 0x0F10, i, x64_m(RDX, 80 + (i - 6) * 16), 0);
        for (int i = 0; i < nk; i++) x64_ld64(c, keep[i], x64_m(RDX, 16 + i * 8));
        x64_ld64(c, RSP, x64_m(RDX, 0));
        x64_rm(c, 0, 0, 0xFF, 4, x64_m(RDX, 8), 0); // JMP [RDX + 8]
        return true;
    }
    return false;
}

static void x64_globals(x64_ctx_t *c, const sgcc_unit_t *u) {
    for (const sgcc_obj_t *g = u->globals; g; g = g->next) {
        if (g->is_func || g->is_extern) continue;
        const int tsz = (g->ty && g->ty->size > 0) ? g->ty->size : (g->init_len > 0 ? 0 : 4);
        const uint32_t sz = (uint32_t)((g->init_len > tsz) ? g->init_len : tsz);
        uint32_t al = (g->ty && g->ty->align > 0) ? (uint32_t)g->ty->align : 4u;
        if (sz >= 16u && al < 16u) al = 16u;
        if (al > 16u) al = 16u;
        const bool str = (strncmp(g->name, ".Lstr", 5) == 0);
        if (!str && !g->has_init && !g->init_data && !g->init_relocs) {
            c->bss_len = (c->bss_len + al - 1u) & ~(al - 1u);
            x64_def_sym(c, g->name, X64_SEC_BSS, c->bss_len, !g->is_static);
            c->bss_len += sz;
            continue;
        }
        x64_buf_t *b = str ? &c->rodata : &c->data;
        const int sec = str ? X64_SEC_RODATA : X64_SEC_DATA;
        if (str && g->ty && g->ty->base) al = (uint32_t)(g->ty->base->align > 0 ? g->ty->base->align : 1);
        while (b->len & (al - 1u)) bn(b, NULL, 1);
        const uint32_t off = b->len;
        x64_def_sym(c, g->name, sec, off, !str && !g->is_static);
        if (g->init_data && g->init_len > 0) bn(b, g->init_data, (uint32_t)g->init_len);
        if (b->len < off + sz) bn(b, NULL, off + sz - b->len);
        for (const sgcc_greloc_t *r = g->init_relocs; r; r = r->next) {
            const char *sym = r->sym_name;
            char thk[160];
            for (const sgcc_obj_t *f = u->globals; f; f = f->next) {
                if (!f->is_func || strcmp(f->name, sym) != 0 || !x64_is_import(c, f)) continue;
                (void)x64_var_mem(c, f, 0); // 輸入関数の番地は橋渡しの番地
                snprintf(thk, sizeof thk, "__thk_%s", f->name);
                sym = thk;
                break;
            }
            x64_add_grel(c, sec, off + (uint32_t)r->offset, sym, r->addend);
        }
    }
}

// u の変数と関数を出す。rt なら、もうある名前は飛ばす（利用者の関数が優先）
static void x64_unit_code(x64_ctx_t *c, const sgcc_unit_t *u, bool rt) {
    x64_globals(c, u);
    for (sgcc_obj_t *g = u->globals; g && !c->diag->has_error; g = g->next) {
        if (!g->is_func || !g->is_defined) continue;
        if (rt && x64_find_sym(c, g->name) >= 0) continue;
        x64_func(c, g);
    }
}

static void x64_need_name(sgcc_names_t *l, const char *name) {
    for (int i = 0; i < l->n; i++)
        if (strcmp(l->names[i], name) == 0) return;
    if (l->n >= l->cap) {
        l->cap = l->cap ? l->cap * 2 : 32;
        l->names = (const char **)realloc(l->names, (size_t)l->cap * sizeof(*l->names));
    }
    l->names[l->n++] = name;
}

// 参照されていて、まだ無い名前を実行時から足す。extra はほかのオブジェクトが要る名前
static void x64_runtime(x64_ctx_t *c, const char *const *extra, int n_extra) {
    const sgcc_unit_t *const user = c->unit;
    sgcc_opts_t opts;
    memset(&opts, 0, sizeof opts);
    if (c->opts) opts = *c->opts;
    else opts.opt_level = SGCC_OS;
    opts.n_defs = 0;
    opts.emit_object = false;
    for (int pass = 0; pass < 4 && !c->diag->has_error; pass++) {
        const int before = c->nsym;
        sgcc_names_t need;
        memset(&need, 0, sizeof need);
        for (int i = 0; i < n_extra; i++)
            if (extra[i] && x64_find_sym(c, extra[i]) < 0) x64_need_name(&need, extra[i]);
        for (int i = 0; i < c->nfix; i++)
            if (c->fix[i].kind != X64_FX_IAT && x64_find_sym(c, c->fix[i].sym) < 0) x64_need_name(&need, c->fix[i].sym);
        for (int i = 0; i < c->ngrel; i++)
            if (x64_find_sym(c, c->grel[i].sym) < 0) x64_need_name(&need, c->grel[i].sym);
        if (need.n == 0) { free(need.names); break; }
        // 表が動いても困らないように、名前を写しておく
        for (int i = 0; i < need.n; i++) need.names[i] = x64_dup(need.names[i]);
        for (int i = 0; i < need.n; i++) (void)x64_rt_native(c, need.names[i]);
        sgcc_unit_t *u = (sgcc_unit_t *)calloc(1, sizeof *u);
        u->target = user->target;
        u->x86_hw_fp = true;
        if (sgcc_parse_add_source(u, x64_dup(k_x64_rt_src), "<x86-64-rt>", &need, &opts, c->diag)) {
            for (const sgcc_obj_t *g = u->globals; g; g = g->next)
                if (g->is_func && g->is_defined) sgcc_add_type(u, g->body);
            sgcc_lower(u, c->diag);
            u->reach_roots = need.names;
            u->n_reach_roots = need.n;
            sgcc_optimize(u, &opts);
            u->reach_roots = NULL;
            u->n_reach_roots = 0;
            c->unit = u;
            x64_unit_code(c, u, true);
            c->unit = user;
        }
        sgcc_free_unit(u);
        for (int i = 0; i < need.n; i++) free((char *)(uintptr_t)need.names[i]);
        free(need.names);
        if (c->nsym == before) break;
    }
}

// 番地を取られた輸入関数の橋渡し（x64_var_mem が名前だけ用意している）
static void x64_thunks(x64_ctx_t *c) {
    if (c->fmt != X64_FMT_PE) return;
    for (const sgcc_obj_t *g = c->unit->globals; g; g = g->next) {
        if (!x64_is_import(c, g)) continue;
        char thk[160];
        snprintf(thk, sizeof thk, "__thk_%s", g->name);
        const int i = x64_find_sym(c, thk);
        if (i < 0 || c->syms[i].sec >= 0) continue;
        c->syms[i].sec = X64_SEC_TEXT;
        c->syms[i].off = c->code.len;
        x64_iat(c, 0x25, g->import_mod, g->import_sym);
    }
}
