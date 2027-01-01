// run_pe64.c — Windows x64 の PE32+（.EXE / .DLL）を Linux 上で直接動かす試験用ローダ
// 作り方: gcc -O1 -Wall -Wextra tests/hwtest/run_pe64.c -lm -o run_pe64
// 使い方: run_pe64 [--rebase] [--trace] prog.exe [引数...]
// 呼び出し規約の確かめ: 輸入関数の手前で RSP の 16 バイト境界を調べ、影の領域（32 バイト）と
// 呼び出しで壊れてよいレジスタに乱れた値を入れる。3DNow! と SSE4a は SIGILL を受けて模擬する
// MIT License
#define _GNU_SOURCE
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>
#include "amd3dnow_emu.h"

#define WAPI __attribute__((ms_abi))
typedef uint32_t DWORD, UINT;
typedef int32_t BOOL;
typedef uint64_t SIZE_T, WPARAM;
typedef int64_t LRESULT, LPARAM;
typedef void *HANDLE;
typedef LRESULT (WAPI *wndproc_t)(HANDLE, UINT, WPARAM, LPARAM);

static uint16_t rd16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static void wr64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }

typedef struct { char name[64]; uint8_t *base; uint32_t size; uint64_t entry; bool dll; } mod_t;
static mod_t g_mod[8];
static int g_nmod;
static bool g_rebase, g_trace;
static char g_cmdline[1024], g_dir[512];
static uint8_t *g_thunk;
static uint32_t g_nthunk;

static void die(const char *m, const char *a) {
    fprintf(stderr, "run_pe64: %s %s\n", m, a ? a : "");
    _exit(125);
}

// ---- KERNEL32 ----
static void WAPI w_ExitProcess(UINT code) { fflush(stdout); _exit((int)(code & 255u)); }
static HANDLE WAPI w_GetStdHandle(DWORD n) { return (HANDLE)(intptr_t)(0x10 + (int)(0u - n)); } // -10 / -11 / -12
static int fd_of(HANDLE h) {
    const intptr_t v = (intptr_t)h;
    return v == 0x1A ? 0 : v == 0x1B ? 1 : v == 0x1C ? 2 : (v >= 0x100 && v < 0x1000) ? (int)(v - 0x100) : -1;
}
static BOOL WAPI w_WriteFile(HANDLE h, const void *b, DWORD n, DWORD *done, void *ov) {
    (void)ov;
    const ssize_t r = write(fd_of(h), b, n);
    if (done) *done = r < 0 ? 0u : (DWORD)r;
    return r >= 0;
}
static BOOL WAPI w_ReadFile(HANDLE h, void *b, DWORD n, DWORD *done, void *ov) {
    (void)ov;
    const ssize_t r = read(fd_of(h), b, n);
    if (done) *done = r < 0 ? 0u : (DWORD)r;
    return r >= 0;
}
static HANDLE WAPI w_CreateFileA(const char *path, DWORD acc, DWORD share, void *sa, DWORD disp, DWORD attr, HANDLE tmpl) {
    (void)share; (void)sa; (void)attr; (void)tmpl;
    int fl = (acc & 0xC0000000u) == 0xC0000000u ? O_RDWR : (acc & 0x40000000u) ? O_WRONLY : O_RDONLY;
    if (disp == 2) fl |= O_CREAT | O_TRUNC;
    else if (disp == 1) fl |= O_CREAT | O_EXCL;
    else if (disp == 4) fl |= O_CREAT;
    else if (disp == 5) fl |= O_TRUNC;
    const int fd = open(path, fl, 0644);
    return fd < 0 ? (HANDLE)(intptr_t)-1 : (HANDLE)(intptr_t)(fd + 0x100);
}
static BOOL WAPI w_CloseHandle(HANDLE h) { return close(fd_of(h)) == 0; }
static BOOL WAPI w_DeleteFileA(const char *p) { return unlink(p) == 0; }
static BOOL WAPI w_MoveFileA(const char *a, const char *b) { return rename(a, b) == 0; }
static DWORD WAPI w_SetFilePointer(HANDLE h, int32_t d, int32_t *hi, DWORD how) { (void)hi; return (DWORD)lseek(fd_of(h), d, (int)how); }
static HANDLE WAPI w_GetProcessHeap(void) { return (HANDLE)(uintptr_t)0xCAFE00000001ull; }
static void *WAPI w_HeapAlloc(HANDLE h, DWORD fl, SIZE_T n) {
    if (h != (HANDLE)(uintptr_t)0xCAFE00000001ull) die("HeapAlloc: bad heap", NULL);
    uint8_t *p = (uint8_t *)malloc(n ? n : 1);
    if (p) memset(p, (fl & 8u) ? 0 : 0xCD, n);
    return p;
}
static void *WAPI w_HeapReAlloc(HANDLE h, DWORD fl, void *p, SIZE_T n) { (void)h; (void)fl; return realloc(p, n ? n : 1); }
static BOOL WAPI w_HeapFree(HANDLE h, DWORD fl, void *p) { (void)h; (void)fl; free(p); return 1; }
static char *WAPI w_GetCommandLineA(void) { return g_cmdline; }
static HANDLE WAPI w_GetModuleHandleA(const char *n) { (void)n; return g_mod[0].base; }
static DWORD WAPI w_GetTickCount(void) { return 123456u; }
static DWORD WAPI w_GetLastError(void) { return 2u; }
static void WAPI w_Sleep(DWORD ms) { (void)ms; }

// ---- USER32 / GDI32（窓の手続きの呼び戻しを確かめる最小限） ----
static wndproc_t g_proc;
static int g_step, g_quit;
static int WAPI w_MessageBoxA(HANDLE h, const char *t, const char *c, UINT ty) {
    (void)h;
    printf("[MessageBoxA %s: %s (0x%X)]\n", c ? c : "", t ? t : "", ty);
    fflush(stdout);
    return 1;
}
static uint16_t WAPI w_RegisterClassA(const uint8_t *wc) {
    g_proc = (wndproc_t)(uintptr_t)rd64(wc + 8); // style 4 + 詰め 4 の次
    printf("[RegisterClassA %s]\n", (const char *)(uintptr_t)rd64(wc + 64));
    fflush(stdout);
    return 1;
}
static HANDLE WAPI w_CreateWindowExA(DWORD ex, const char *cls, const char *title, DWORD st, int x, int y, int w, int h,
                                     HANDLE par, HANDLE menu, HANDLE inst, void *param) {
    (void)ex; (void)st; (void)x; (void)y; (void)par; (void)menu; (void)param;
    printf("[CreateWindowExA %s '%s' %dx%d inst=%d]\n", cls, title, w, h, inst == (HANDLE)g_mod[0].base);
    fflush(stdout);
    if (g_proc) g_proc((HANDLE)(uintptr_t)0x1234, 1u, 0, 0); // WM_CREATE
    return (HANDLE)(uintptr_t)0x1234;
}
static BOOL WAPI w_ShowWindow(HANDLE h, int c) { (void)h; (void)c; return 1; }
static BOOL WAPI w_UpdateWindow(HANDLE h) { (void)h; return 1; }
static BOOL WAPI w_GetMessageA(uint8_t *m, HANDLE h, UINT a, UINT b) {
    (void)h; (void)a; (void)b;
    static const UINT seq[3] = {0x000Fu, 0x0201u, 0x0002u}; // WM_PAINT, WM_LBUTTONDOWN, WM_DESTROY
    memset(m, 0, 48);
    if (g_step >= 3) { wr64(m + 16, (uint64_t)g_quit); return 0; }
    wr64(m, 0x1234);
    memcpy(m + 8, &seq[g_step], 4);
    wr64(m + 16, 0x1122334455667788ull);
    wr64(m + 24, (uint64_t)(int64_t)-7);
    g_step++;
    return 1;
}
static BOOL WAPI w_TranslateMessage(const uint8_t *m) { (void)m; return 1; }
static LRESULT WAPI w_DispatchMessageA(const uint8_t *m) {
    return g_proc ? g_proc((HANDLE)(uintptr_t)rd64(m), rd32(m + 8), rd64(m + 16), (LPARAM)rd64(m + 24)) : 0;
}
static LRESULT WAPI w_DefWindowProcA(HANDLE h, UINT m, WPARAM w, LPARAM l) { (void)h; (void)m; (void)w; (void)l; return 0; }
static void WAPI w_PostQuitMessage(int c) { g_quit = c; }
static HANDLE WAPI w_BeginPaint(HANDLE h, uint8_t *ps) { (void)h; memset(ps, 0, 72); return (HANDLE)(uintptr_t)0x77; }
static BOOL WAPI w_EndPaint(HANDLE h, const uint8_t *ps) { (void)h; (void)ps; return 1; }
static BOOL WAPI w_TextOutA(HANDLE dc, int x, int y, const char *s, int n) {
    (void)dc;
    printf("[TextOutA %d,%d %.*s]\n", x, y, n, s);
    fflush(stdout);
    return 1;
}
static HANDLE WAPI w_LoadA(HANDLE i, const char *n) { (void)i; (void)n; return (HANDLE)(uintptr_t)1; }
static HANDLE WAPI w_GetStockObject(int n) { return (HANDLE)(uintptr_t)(0x3000 + n); }

static const struct { const char *name; void *fn; } k_api[] = {
#define A(n) {#n, (void *)w_##n}
    A(ExitProcess), A(GetStdHandle), A(WriteFile), A(ReadFile), A(CreateFileA), A(CloseHandle), A(DeleteFileA), A(MoveFileA),
    A(SetFilePointer), A(GetProcessHeap), A(HeapAlloc), A(HeapReAlloc), A(HeapFree), A(GetCommandLineA), A(GetModuleHandleA),
    A(GetTickCount), A(GetLastError), A(Sleep), A(MessageBoxA), A(RegisterClassA), A(CreateWindowExA), A(ShowWindow),
    A(UpdateWindow), A(GetMessageA), A(TranslateMessage), A(DispatchMessageA), A(DefWindowProcA), A(PostQuitMessage),
    A(BeginPaint), A(EndPaint), A(TextOutA), A(GetStockObject),
#undef A
    {"LoadCursorA", (void *)w_LoadA}, {"LoadIconA", (void *)w_LoadA},
};

static void WAPI trace_name(const char *n) { fprintf(stderr, "[api %s]\n", n); }

// 輸入関数の手前に置く小さな命令列
static uint64_t make_thunk(void *fn, const char *name) {
    uint8_t *t = g_thunk + 128u * g_nthunk++, *p = t;
    if (g_nthunk >= 512u) die("too many imports", NULL);
    static const uint8_t chk[] = {0x40, 0xF6, 0xC4, 0x08, 0x75, 0x02, 0x0F, 0x0B,       // test spl, 8 / jnz +2 / ud2
                                  0x48, 0xB8, 0xEF, 0xBE, 0xAD, 0xDE, 0xEF, 0xBE, 0xAD, 0xDE, // mov rax, DEADBEEF…
                                  0x48, 0x89, 0x44, 0x24, 0x08, 0x48, 0x89, 0x44, 0x24, 0x10, // mov [rsp+8..32], rax
                                  0x48, 0x89, 0x44, 0x24, 0x18, 0x48, 0x89, 0x44, 0x24, 0x20,
                                  0x49, 0x89, 0xC2, 0x66, 0x48, 0x0F, 0x6E, 0xE0, 0x66, 0x48, 0x0F, 0x6E, 0xE8}; // r10, xmm4, xmm5
    memcpy(p, chk, sizeof chk);
    p += sizeof chk;
    if (g_trace) { // push rcx,rdx,r8,r9; sub rsp,40; mov rcx,name; mov rax,trace; call rax; add rsp,40; pop ...
        static const uint8_t a[] = {0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x48, 0x83, 0xEC, 0x28, 0x48, 0xB9};
        static const uint8_t b[] = {0xFF, 0xD0, 0x48, 0x83, 0xC4, 0x28, 0x41, 0x59, 0x41, 0x58, 0x5A, 0x59};
        memcpy(p, a, sizeof a); p += sizeof a;
        wr64(p, (uint64_t)(uintptr_t)strdup(name)); p += 8;
        *p++ = 0x48; *p++ = 0xB8; wr64(p, (uint64_t)(uintptr_t)trace_name); p += 8;
        memcpy(p, b, sizeof b); p += sizeof b;
    }
    *p++ = 0x49; *p++ = 0xBB; wr64(p, (uint64_t)(uintptr_t)fn); p += 8; // mov r11, fn
    *p++ = 0x41; *p++ = 0xFF; *p++ = 0xE3;                               // jmp r11
    return (uint64_t)(uintptr_t)t;
}

static mod_t *load_pe(const char *path, const char *name);

static uint64_t find_export(const mod_t *m, const char *name) {
    const uint8_t *b = m->base, *opt = b + rd32(b + 60) + 24;
    const uint32_t ed = rd32(opt + 112);
    if (!ed) return 0;
    const uint32_t n = rd32(b + ed + 24), eat = rd32(b + ed + 28), npt = rd32(b + ed + 32), ord = rd32(b + ed + 36);
    const char *prev = NULL;
    uint64_t r = 0;
    for (uint32_t i = 0; i < n; i++) {
        const char *s = (const char *)b + rd32(b + npt + 4 * i);
        if (prev && strcmp(prev, s) >= 0) die("export names are not sorted:", s);
        prev = s;
        if (strcmp(s, name) == 0) r = (uint64_t)(uintptr_t)(b + rd32(b + eat + 4u * rd16(b + ord + 2 * i)));
    }
    return r;
}

static uint64_t resolve(const char *dll, const char *sym) {
    if (strcasecmp(dll, "KERNEL32.dll") == 0 || strcasecmp(dll, "USER32.dll") == 0 || strcasecmp(dll, "GDI32.dll") == 0) {
        for (size_t i = 0; i < sizeof k_api / sizeof k_api[0]; i++)
            if (strcmp(k_api[i].name, sym) == 0) return make_thunk(k_api[i].fn, sym);
        die("no stub for", sym);
    }
    mod_t *m = NULL;
    for (int i = 0; i < g_nmod; i++) if (strcasecmp(g_mod[i].name, dll) == 0) m = &g_mod[i];
    if (!m) {
        char p[1024];
        snprintf(p, sizeof p, "%s/%s", g_dir, dll);
        m = load_pe(p, dll);
    }
    const uint64_t v = find_export(m, sym);
    if (!v) die("export not found:", sym);
    return v;
}

static mod_t *load_pe(const char *path, const char *name) {
    FILE *f = fopen(path, "rb");
    if (!f) die("cannot open", path);
    fseek(f, 0, SEEK_END);
    const long len = ftell(f);
    rewind(f);
    uint8_t *d = (uint8_t *)malloc((size_t)len + 1);
    if (len < 0x200 || fread(d, 1, (size_t)len, f) != (size_t)len) die("cannot read", path);
    fclose(f);
    const uint32_t nt = rd32(d + 60);
    if (memcmp(d, "MZ", 2) || (long)nt + 264 > len || memcmp(d + nt, "PE\0", 4) || rd16(d + nt + 4) != 0x8664 || rd16(d + nt + 24) != 0x20B)
        die("not a PE32+ image:", path);
    const uint8_t *opt = d + nt + 24, *sec = opt + rd16(d + nt + 20);
    const uint32_t size = rd32(opt + 56), hdr = rd32(opt + 60);
    const int nsec = rd16(d + nt + 6);
    const uint64_t pref = rd64(opt + 24);
    if (rd32(opt + 32) != 0x1000u || (size & 0xFFFu)) die("bad alignment in", path);
    mod_t *m = &g_mod[g_nmod++];
    void *want = (void *)(uintptr_t)(g_rebase ? 0x5A0000000ull + 0x10000000ull * (uint64_t)g_nmod : pref);
    m->base = (uint8_t *)mmap(want, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (m->base == MAP_FAILED) die("cannot map", path);
    m->size = size;
    m->dll = (rd16(d + nt + 22) & 0x2000u) != 0;
    snprintf(m->name, sizeof m->name, "%s", name);
    memcpy(m->base, d, hdr);
    uint32_t prev = hdr;
    for (int i = 0; i < nsec; i++) {
        const uint8_t *s = sec + 40 * i;
        const uint32_t vs = rd32(s + 8), va = rd32(s + 12), rs = rd32(s + 16), rp = rd32(s + 20);
        if (va < prev || (va & 0xFFFu) || va + vs > size || (uint64_t)rp + rs > (uint64_t)len || (rs & 0x1FFu) || (rp & 0x1FFu))
            die("bad section table in", path);
        prev = va + vs;
        memcpy(m->base + va, d + rp, rs < vs ? rs : vs);
    }
    const uint8_t *dir = opt + 112;
    // 再配置
    const int64_t delta = (int64_t)((uint64_t)(uintptr_t)m->base - pref);
    for (uint32_t o = 0, r = rd32(dir + 40); o < rd32(dir + 44);) {
        const uint32_t page = rd32(m->base + r + o), sz = rd32(m->base + r + o + 4);
        if (sz < 8 || (sz & 3u) || o + sz > rd32(dir + 44)) die("bad .reloc in", path);
        for (uint32_t k = 8; k + 2 <= sz; k += 2) {
            const uint16_t e = rd16(m->base + r + o + k);
            if ((e >> 12) == 0) continue;
            if ((e >> 12) != 10 || page + (e & 0xFFFu) + 8u > size) die("bad relocation in", path);
            uint8_t *p = m->base + page + (e & 0xFFFu);
            const uint64_t v = rd64(p);
            if (v < pref || v > pref + size) die("relocation does not point into the image:", path);
            wr64(p, v + (uint64_t)delta);
        }
        o += sz;
    }
    // .pdata: 範囲は昇順で重ならず、どの関数も PUSH RBP; MOV RBP, RSP で始まる
    for (uint32_t o = 0, end = 0, r = rd32(dir + 24); o < rd32(dir + 28); o += 12) {
        const uint8_t *e = m->base + r + o;
        const uint8_t *f = m->base + rd32(e); // 48 89 E5 と 48 8B EC は同じ命令の 2 通りの書き方
        if (rd32(e) < end || rd32(e + 4) <= rd32(e) || (memcmp(f, "\x55\x48\x89\xE5", 4) && memcmp(f, "\x55\x48\x8B\xEC", 4))) die("bad .pdata in", path);
        end = rd32(e + 4);
    }
    // 輸入
    if (rd32(dir + 12)) {
        for (const uint8_t *i = m->base + rd32(dir + 8); rd32(i + 12); i += 20) {
            const char *dll = (const char *)m->base + rd32(i + 12);
            const uint8_t *ilt = m->base + rd32(i);
            uint8_t *iat = m->base + rd32(i + 16);
            for (; rd64(ilt); ilt += 8, iat += 8) {
                if (rd64(ilt) >> 63) die("import by ordinal in", path);
                wr64(iat, resolve(dll, (const char *)m->base + (uint32_t)rd64(ilt) + 2));
            }
        }
    }
    m->entry = (uint64_t)(uintptr_t)m->base + rd32(opt + 16);
    for (int i = 0; i < nsec; i++) { // 区画ごとの保護
        const uint8_t *s = sec + 40 * i;
        const uint32_t ch = rd32(s + 36), vs = (rd32(s + 8) + 0xFFFu) & ~0xFFFu;
        if ((ch & 0xA0000000u) == 0xA0000000u) die("writable code section in", path);
        mprotect(m->base + rd32(s + 12), vs, ((ch >> 30) & 1u ? PROT_READ : 0) | ((ch >> 31) ? PROT_WRITE : 0) | ((ch >> 29) & 1u ? PROT_EXEC : 0));
    }
    mprotect(m->base, 0x1000, PROT_READ);
    free(d);
    if (m->dll && ((BOOL (WAPI *)(void *, DWORD, void *))(uintptr_t)m->entry)(m->base, 1, NULL) == 0) die("DllMain failed in", path);
    return m;
}

// ---- 3DNow! / SSE4a の模擬 ----
static uint64_t gpr(const ucontext_t *uc, unsigned r) {
    static const int k[16] = {REG_RAX, REG_RCX, REG_RDX, REG_RBX, REG_RSP, REG_RBP, REG_RSI, REG_RDI,
                              REG_R8, REG_R9, REG_R10, REG_R11, REG_R12, REG_R13, REG_R14, REG_R15};
    return (uint64_t)uc->uc_mcontext.gregs[k[r & 15u]];
}
// ModR/M を読む。tail は後ろに続く即値の長さ（RIP 相対に要る）
static bool modrm(const ucontext_t *uc, const uint8_t *c, uint32_t *i, uint8_t rex, unsigned tail, unsigned *reg, unsigned *rm, uint64_t *ea) {
    const uint8_t m = c[(*i)++];
    const unsigned mod = m >> 6;
    *reg = ((m >> 3) & 7u) | ((rex & 4u) << 1);
    *rm = (m & 7u) | ((rex & 1u) << 3);
    if (mod == 3u) return false;
    uint64_t a = 0;
    bool rip = false, d32 = (mod == 2u);
    if ((m & 7u) == 4u) {
        const uint8_t s = c[(*i)++];
        const unsigned ix = ((s >> 3) & 7u) | ((rex & 2u) << 2);
        if (ix != 4u) a = gpr(uc, ix) << (s >> 6);
        if ((s & 7u) == 5u && mod == 0u) d32 = true;
        else a += gpr(uc, (s & 7u) | ((rex & 1u) << 3));
    } else if ((m & 7u) == 5u && mod == 0u) {
        rip = d32 = true;
    } else {
        a = gpr(uc, *rm);
    }
    if (mod == 1u) a += (uint64_t)(int64_t)(int8_t)c[(*i)++];
    else if (d32) { a += (uint64_t)(int64_t)(int32_t)rd32(c + *i); *i += 4; }
    if (rip) a += (uint64_t)(uintptr_t)c + *i + tail;
    *ea = a;
    return true;
}
static void on_ill(int sig, siginfo_t *si, void *ctx) {
    (void)sig; (void)si;
    ucontext_t *uc = (ucontext_t *)ctx;
    const uint8_t *c = (const uint8_t *)(uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    uint8_t *fx = (uint8_t *)uc->uc_mcontext.fpregs; // FXSAVE の形: ST/MM は +32、XMM は +160、XSTATE_BV は +512
    uint8_t pfx = 0, rex = 0;
    uint32_t i = 0;
    while (c[i] == 0x66 || c[i] == 0xF2 || c[i] == 0xF3) pfx = c[i++];
    if ((c[i] & 0xF0u) == 0x40u) rex = c[i++];
    unsigned reg = 0, rm = 0;
    uint64_t ea = 0;
    if (c[i] != 0x0F) goto bad;
    const uint8_t op = c[i + 1];
    i += 2;
    if (op == 0x0E) { // FEMMS
        fx[4] = 0;
    } else if (op == 0x0D) { // PREFETCH / PREFETCHW
        modrm(uc, c, &i, rex, 0, &reg, &rm, &ea);
    } else if (op == 0x0F) {
        uint64_t d, s, r = 0;
        if (modrm(uc, c, &i, rex, 1, &reg, &rm, &ea)) s = rd64((const uint8_t *)(uintptr_t)ea);
        else s = rd64(fx + 32 + 16 * (rm & 7u));
        d = rd64(fx + 32 + 16 * (reg & 7u));
        if (!amd3dnow_op(c[i++], d, s, &r)) goto bad;
        uint8_t *st = fx + 32 + 16 * (reg & 7u);
        wr64(st, r);
        st[8] = st[9] = 0xFF;
        fx[3] &= (uint8_t)~0x38u; // TOP = 0
        fx[4] = 0xFF;             // すべて使用中
        fx[512] |= 1;
    } else if (op == 0x78 || op == 0x79) { // EXTRQ / INSERTQ
        if (modrm(uc, c, &i, rex, 2, &reg, &rm, &ea)) goto bad;
        uint8_t *x = fx + 160 + 16 * (pfx == 0x66 && op == 0x78 ? rm : reg), *y = fx + 160 + 16 * rm;
        unsigned ln, ix;
        if (op == 0x78) { ln = c[i] & 63u; ix = c[i + 1] & 63u; i += 2; }
        else { const uint8_t *q = y + (pfx == 0x66 ? 0 : 8); ln = q[0] & 63u; ix = q[1] & 63u; }
        const uint64_t mask = ln ? (1ull << ln) - 1u : ~0ull;
        if (pfx == 0x66) wr64(x, (rd64(x) >> ix) & mask);
        else if (pfx == 0xF2) wr64(x, (rd64(x) & ~(mask << ix)) | ((rd64(y) & mask) << ix));
        else goto bad;
    } else if (op == 0x2B && (pfx == 0xF2 || pfx == 0xF3)) { // MOVNTSD / MOVNTSS
        if (!modrm(uc, c, &i, rex, 0, &reg, &rm, &ea)) goto bad;
        memcpy((void *)(uintptr_t)ea, fx + 160 + 16 * reg, pfx == 0xF2 ? 8 : 4);
    } else {
        goto bad;
    }
    uc->uc_mcontext.gregs[REG_RIP] += i;
    return;
bad:
    fprintf(stderr, "run_pe64: unhandled SIGILL at %p (%02X %02X %02X %02X %02X)\n", (const void *)c, c[0], c[1], c[2], c[3], c[4]);
    _exit(132);
}
static void on_segv(int sig, siginfo_t *si, void *ctx) {
    const uint64_t ip = (uint64_t)((ucontext_t *)ctx)->uc_mcontext.gregs[REG_RIP];
    fprintf(stderr, "run_pe64: signal %d at RIP=0x%llX address=%p\n", sig, (unsigned long long)ip, si->si_addr);
    _exit(128 + sig);
}

int main(int argc, char **argv) {
    int a = 1;
    for (; a < argc && strncmp(argv[a], "--", 2) == 0; a++) {
        if (strcmp(argv[a], "--rebase") == 0) g_rebase = true;
        else if (strcmp(argv[a], "--trace") == 0) g_trace = true;
    }
    if (a >= argc) die("usage: run_pe64 [--rebase] [--trace] prog.exe [args]", NULL);
    size_t n = 0;
    for (int i = a; i < argc && n < sizeof g_cmdline - 8; i++) {
        const bool q = strchr(argv[i], ' ') != NULL || argv[i][0] == '\0';
        n += (size_t)snprintf(g_cmdline + n, sizeof g_cmdline - n, "%s%s%s%s", i > a ? " " : "", q ? "\"" : "", argv[i], q ? "\"" : "");
    }
    snprintf(g_dir, sizeof g_dir, "%s", argv[a]);
    char *sl = strrchr(g_dir, '/');
    if (sl) *sl = '\0'; else strcpy(g_dir, ".");
    g_thunk = (uint8_t *)mmap(NULL, 65536, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    static uint8_t alt[65536];
    stack_t ss = {.ss_sp = alt, .ss_size = sizeof alt};
    sigaltstack(&ss, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sa.sa_sigaction = on_ill;
    sigaction(SIGILL, &sa, NULL);
    sa.sa_sigaction = on_segv;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGFPE, &sa, NULL);
    const mod_t *m = load_pe(argv[a], sl ? strrchr(argv[a], '/') + 1 : argv[a]);
    if (m->dll) return 0;
    const int r = ((int (WAPI *)(void))(uintptr_t)m->entry)();
    fflush(stdout);
    return r & 255;
}
