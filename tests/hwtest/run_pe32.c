// run_pe32.c — Native 32-bit IA-32 loader & test runner for Win32 PE32 (.EXE/.DLL) and DOS32 LE (.EXE)
// Build with: gcc -m32 -O1 -Wall -Wextra tests/hwtest/run_pe32.c -lm -o run_pe32
// MIT License
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <setjmp.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <ucontext.h>
#include <unistd.h>

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static sigjmp_buf g_exit_jmp;
static int g_exit_code = 0;
static bool g_trace_api = false;

// =========================================================================
// AMD 3DNow! / 3DNow!+ SIGILL Emulator (allows full execution testing on
// modern x86_64 hosts without native 3DNow! silicon)
// =========================================================================
struct k_fpreg32 { uint16_t sig[4]; uint16_t exp; };
struct k_fpxreg32 { uint16_t sig[4]; uint16_t exp; uint16_t pad[3]; };
struct k_fpstate32 {
    uint32_t cw, sw, tag, ipoff, cssel, dataoff, datasel;
    struct k_fpreg32 st[8];
    uint16_t status, magic;
    uint32_t fxsr_env[6];
    uint32_t mxcsr, reserved;
    struct k_fpxreg32 fxsr_st[8];
};

static uint64_t fpregs_get_mm(const struct k_fpstate32 *fp, int reg) {
    uint64_t v = 0;
    if (fp->magic == 0x0000u) memcpy(&v, fp->fxsr_st[reg & 7].sig, 8);
    else                      memcpy(&v, fp->st[reg & 7].sig, 8);
    return v;
}

static void fpregs_set_mm(struct k_fpstate32 *fp, int reg, uint64_t v) {
    int r = reg & 7;
    memcpy(fp->st[r].sig, &v, 8);
    fp->st[r].exp = 0xFFFFu;
    fp->tag = 0x0000u;
    fp->sw &= ~0x3800u;
    if (fp->magic == 0x0000u) {
        memcpy(fp->fxsr_st[r].sig, &v, 8);
        fp->fxsr_st[r].exp = 0xFFFFu;
        fp->fxsr_env[0] &= ~0x38000000u;
        fp->fxsr_env[1] = (fp->fxsr_env[1] & 0xFFFF0000u) | 0x00FFu;
        uint8_t *raw = (uint8_t *)fp;
        uint32_t magic1 = 0;
        memcpy(&magic1, raw + 576, 4);
        if (magic1 == 0x46505853u) { // FP_XSTATE_MAGIC1 -> ensure XFEATURE_FP bit set
            uint64_t xbv = 0;
            memcpy(&xbv, raw + 624, 8);
            xbv |= 1ULL;
            memcpy(raw + 624, &xbv, 8);
        }
    }
}

static void fpregs_femms(struct k_fpstate32 *fp) {
    fp->tag = 0xFFFFu;
    fp->sw &= ~0x3800u;
    if (fp->magic == 0x0000u) {
        fp->fxsr_env[0] &= ~0x38000000u;
        fp->fxsr_env[1] &= 0xFFFF0000u; // FTW abridged = 0 -> all 8 FPU regs empty
    }
}

static uint32_t uc_get_gpr32(const ucontext_t *uc, int r) {
    static const int k_map[8] = {
        REG_EAX, REG_ECX, REG_EDX, REG_EBX, REG_ESP, REG_EBP, REG_ESI, REG_EDI
    };
    return (uint32_t)uc->uc_mcontext.gregs[k_map[r & 7]];
}

// Decode ModR/M (+ optional SIB + disp) starting at code[pos], advancing *pos.
// Returns true if memory operand (addr in *out_addr), false if register operand (*out_rm).
static bool decode_modrm32(const ucontext_t *uc, const uint8_t *code, uint32_t *pos,
                           int *out_reg, int *out_rm, uint32_t *out_addr) {
    uint8_t modrm = code[(*pos)++];
    int mod = (modrm >> 6) & 3;
    int reg = (modrm >> 3) & 7;
    int rm  = modrm & 7;
    *out_reg = reg;
    *out_rm = rm;
    if (mod == 3) return false;
    uint32_t ea = 0;
    if (rm == 4) {
        uint8_t sib = code[(*pos)++];
        int scale = (sib >> 6) & 3;
        int idx   = (sib >> 3) & 7;
        int base  = sib & 7;
        if (base == 5 && mod == 0) {
            ea = rd32(code + *pos);
            *pos += 4;
        } else {
            ea = uc_get_gpr32(uc, base);
        }
        if (idx != 4) ea += uc_get_gpr32(uc, idx) << scale;
    } else if (rm == 5 && mod == 0) {
        ea = rd32(code + *pos);
        *pos += 4;
    } else {
        ea = uc_get_gpr32(uc, rm);
    }
    if (mod == 1) {
        ea += (uint32_t)(int32_t)(int8_t)code[(*pos)++];
    } else if (mod == 2) {
        ea += rd32(code + *pos);
        *pos += 4;
    }
    *out_addr = ea;
    return true;
}

#include "ia32_vendor_emu.h"

static void amd3dnow_sigill(int sig, siginfo_t *si, void *uctx) {
    (void)sig; (void)si;
    ucontext_t *uc = (ucontext_t *)uctx;
    uint32_t eip = (uint32_t)uc->uc_mcontext.gregs[REG_EIP];
    const uint8_t *code = (const uint8_t *)(uintptr_t)eip;
    struct k_fpstate32 *fp = (struct k_fpstate32 *)uc->uc_mcontext.fpregs;

    if (ve_padlock(uc, code)) return;
    if (code[0] == 0x0F && code[1] == 0x0E) {
        // FEMMS
        if (fp) fpregs_femms(fp);
        uc->uc_mcontext.gregs[REG_EIP] = (greg_t)(eip + 2u);
        return;
    }
    if (code[0] == 0x0F && code[1] == 0x0D) {
        // PREFETCH / PREFETCHW (NOP on host)
        uint32_t pos = 2;
        int reg = 0, rm = 0;
        uint32_t addr = 0;
        (void)decode_modrm32(uc, code, &pos, &reg, &rm, &addr);
        uc->uc_mcontext.gregs[REG_EIP] = (greg_t)(eip + pos);
        return;
    }
    if (code[0] == 0x0F && code[1] == 0x0F && fp) {
        uint32_t pos = 2;
        int reg = 0, rm = 0;
        uint32_t addr = 0;
        bool is_mem = decode_modrm32(uc, code, &pos, &reg, &rm, &addr);
        uint8_t suf = code[pos++];

        uint64_t dst64 = fpregs_get_mm(fp, reg);
        uint64_t src64 = 0;
        if (is_mem) memcpy(&src64, (const void *)(uintptr_t)addr, 8);
        else        src64 = fpregs_get_mm(fp, rm);

        float df[2], sf[2], rf[2];
        int32_t di[2], si32[2], ri[2];
        uint32_t ru[2];
        memcpy(df, &dst64, 8); memcpy(sf, &src64, 8);
        memcpy(di, &dst64, 8); memcpy(si32, &src64, 8);
        uint64_t res64 = dst64;
        bool handled = true;

        switch (suf) {
        case 0x0C: // PI2FW
            rf[0] = (float)(int16_t)(si32[0] & 0xFFFF);
            rf[1] = (float)(int16_t)(si32[1] & 0xFFFF);
            memcpy(&res64, rf, 8);
            break;
        case 0x0D: // PI2FD
            rf[0] = (float)si32[0];
            rf[1] = (float)si32[1];
            memcpy(&res64, rf, 8);
            break;
        case 0x1C: // PF2IW
            for (int i = 0; i < 2; i++) {
                float v = sf[i];
                if (v >= 32767.0f) ri[i] = 32767;
                else if (v <= -32768.0f) ri[i] = -32768;
                else ri[i] = (int32_t)(int16_t)v;
            }
            memcpy(&res64, ri, 8);
            break;
        case 0x1D: // PF2ID
            for (int i = 0; i < 2; i++) {
                float v = sf[i];
                if (v >= 2147483648.0f) ri[i] = 0x7FFFFFFF;
                else if (v <= -2147483648.0f) ri[i] = (int32_t)0x80000000u;
                else ri[i] = (int32_t)v;
            }
            memcpy(&res64, ri, 8);
            break;
        case 0x8A: // PFNACC
            rf[0] = df[0] - df[1]; rf[1] = sf[0] - sf[1];
            memcpy(&res64, rf, 8);
            break;
        case 0x8E: // PFPNACC
            rf[0] = df[0] - df[1]; rf[1] = sf[0] + sf[1];
            memcpy(&res64, rf, 8);
            break;
        case 0x90: // PFCMPGE
            ru[0] = (df[0] >= sf[0]) ? 0xFFFFFFFFu : 0u;
            ru[1] = (df[1] >= sf[1]) ? 0xFFFFFFFFu : 0u;
            memcpy(&res64, ru, 8);
            break;
        case 0x94: // PFMIN
            rf[0] = (df[0] < sf[0]) ? df[0] : sf[0];
            rf[1] = (df[1] < sf[1]) ? df[1] : sf[1];
            memcpy(&res64, rf, 8);
            break;
        case 0x96: // PFRCP
            rf[0] = rf[1] = 1.0f / sf[0];
            memcpy(&res64, rf, 8);
            break;
        case 0x97: // PFRSQRT
            rf[0] = rf[1] = 1.0f / sqrtf(sf[0] < 0.0f ? -sf[0] : sf[0]);
            memcpy(&res64, rf, 8);
            break;
        case 0x9A: // PFSUB
            rf[0] = df[0] - sf[0]; rf[1] = df[1] - sf[1];
            memcpy(&res64, rf, 8);
            break;
        case 0x9E: // PFADD
            rf[0] = df[0] + sf[0]; rf[1] = df[1] + sf[1];
            memcpy(&res64, rf, 8);
            break;
        case 0xA0: // PFCMPGT
            ru[0] = (df[0] > sf[0]) ? 0xFFFFFFFFu : 0u;
            ru[1] = (df[1] > sf[1]) ? 0xFFFFFFFFu : 0u;
            memcpy(&res64, ru, 8);
            break;
        case 0xA4: // PFMAX
            rf[0] = (df[0] > sf[0]) ? df[0] : sf[0];
            rf[1] = (df[1] > sf[1]) ? df[1] : sf[1];
            memcpy(&res64, rf, 8);
            break;
        case 0xA6: // PFRCPIT1
            rf[0] = 2.0f - df[0] * sf[0]; rf[1] = 2.0f - df[1] * sf[1];
            memcpy(&res64, rf, 8);
            break;
        case 0xA7: // PFRSQIT1
            rf[0] = 0.5f * (3.0f - df[0] * sf[0]); rf[1] = 0.5f * (3.0f - df[1] * sf[1]);
            memcpy(&res64, rf, 8);
            break;
        case 0xAA: // PFSUBR
            rf[0] = sf[0] - df[0]; rf[1] = sf[1] - df[1];
            memcpy(&res64, rf, 8);
            break;
        case 0xAE: // PFACC
            rf[0] = df[0] + df[1]; rf[1] = sf[0] + sf[1];
            memcpy(&res64, rf, 8);
            break;
        case 0xB0: // PFCMPEQ
            ru[0] = (df[0] == sf[0]) ? 0xFFFFFFFFu : 0u;
            ru[1] = (df[1] == sf[1]) ? 0xFFFFFFFFu : 0u;
            memcpy(&res64, ru, 8);
            break;
        case 0xB4: // PFMUL
            rf[0] = df[0] * sf[0]; rf[1] = df[1] * sf[1];
            memcpy(&res64, rf, 8);
            break;
        case 0xB6: // PFRCPIT2
            rf[0] = df[0] * sf[0]; rf[1] = df[1] * sf[1];
            memcpy(&res64, rf, 8);
            break;
        case 0xB7: { // PMULHRW
            int16_t a[4], b[4], r[4];
            memcpy(a, &dst64, 8); memcpy(b, &src64, 8);
            for (int i = 0; i < 4; i++)
                r[i] = (int16_t)(((int32_t)a[i] * (int32_t)b[i] + 0x8000) >> 16);
            memcpy(&res64, r, 8);
            break;
        }
        case 0xBB: // PSWAPD
            ru[0] = (uint32_t)si32[1]; ru[1] = (uint32_t)si32[0];
            memcpy(&res64, ru, 8);
            break;
        case 0xBF: { // PAVGUSB
            uint8_t a[8], b[8], r[8];
            memcpy(a, &dst64, 8); memcpy(b, &src64, 8);
            for (int i = 0; i < 8; i++) r[i] = (uint8_t)(((unsigned)a[i] + (unsigned)b[i] + 1u) >> 1);
            memcpy(&res64, r, 8);
            break;
        }
        default:
            handled = false;
            break;
        }
        if (handled) {
            fpregs_set_mm(fp, reg, res64);
            uc->uc_mcontext.gregs[REG_EIP] = (greg_t)(eip + pos);
            return;
        }
    }
    fprintf(stderr, "run_pe32: unhandled SIGILL at EIP=0x%08X (bytes %02X %02X %02X %02X)\n",
            eip, code[0], code[1], code[2], code[3]);
    _exit(132);
}

// =========================================================================
// Win32 stdcall stubs (KERNEL32 / USER32 / GDI32)
// =========================================================================
#define WAPI __attribute__((stdcall))

typedef uint32_t DWORD, UINT, WPARAM, COLORREF, ATOM;
typedef int32_t BOOL, LONG, LPARAM, LRESULT;
typedef void *HANDLE, *HINSTANCE, *HMODULE, *HWND, *HDC, *HMENU, *HICON, *HCURSOR, *HBRUSH, *HGDIOBJ;
typedef LRESULT (WAPI *WNDPROC_T)(HWND, UINT, WPARAM, LPARAM);

typedef struct { LONG x, y; } W32_POINT;
typedef struct { LONG left, top, right, bottom; } W32_RECT;
typedef struct {
    HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; W32_POINT pt;
} W32_MSG;
typedef struct {
    UINT style; WNDPROC_T lpfnWndProc; int cbClsExtra; int cbWndExtra;
    HINSTANCE hInstance; HICON hIcon; HCURSOR hCursor; HBRUSH hbrBackground;
    const char *lpszMenuName; const char *lpszClassName;
} W32_WNDCLASSA;
typedef struct {
    HDC hdc; BOOL fErase; W32_RECT rcPaint; BOOL fRestore; BOOL fIncUpdate; uint8_t rgbReserved[32];
} W32_PAINTSTRUCT;

static void *g_pe_image_base = NULL;
static WNDPROC_T g_reg_wndproc = NULL;
static int g_msg_step = 0;
static int g_quit_code = 0;
static bool g_quit_posted = false;

// ---- KERNEL32.dll ----
static void WAPI w32_ExitProcess(UINT code) {
    g_exit_code = (int)code;
    siglongjmp(g_exit_jmp, 1);
}
static HANDLE WAPI w32_GetStdHandle(DWORD n) {
    if (n == (DWORD)-10) return (HANDLE)(uintptr_t)0x1000; // stdin
    if (n == (DWORD)-11) return (HANDLE)(uintptr_t)0x1001; // stdout
    if (n == (DWORD)-12) return (HANDLE)(uintptr_t)0x1002; // stderr
    return (HANDLE)(intptr_t)-1;
}
static int handle_to_fd(HANDLE h) {
    uintptr_t v = (uintptr_t)h;
    if (v == 0x1000) return 0;
    if (v == 0x1001) return 1;
    if (v == 0x1002) return 2;
    if (v >= 0x2000 && v < 0x3000) return (int)(v - 0x2000);
    return -1;
}
static BOOL WAPI w32_WriteFile(HANDLE h, const void *buf, DWORD n, DWORD *written, void *ov) {
    (void)ov;
    int fd = handle_to_fd(h);
    if (fd < 0) return 0;
    ssize_t w = write(fd, buf, n);
    if (w < 0) { if (written) *written = 0; return 0; }
    if (written) *written = (DWORD)w;
    return 1;
}
static BOOL WAPI w32_ReadFile(HANDLE h, void *buf, DWORD n, DWORD *nread, void *ov) {
    (void)ov;
    int fd = handle_to_fd(h);
    if (fd < 0) return 0;
    ssize_t r = read(fd, buf, n);
    if (r < 0) { if (nread) *nread = 0; return 0; }
    if (nread) *nread = (DWORD)r;
    return 1;
}
static HANDLE WAPI w32_CreateFileA(const char *path, DWORD access, DWORD share,
                                   void *sec, DWORD disp, DWORD flags, HANDLE tmpl) {
    (void)share; (void)sec; (void)flags; (void)tmpl;
    int of = 0;
    if (disp == 2) of = O_WRONLY | O_CREAT | O_TRUNC;
    else if (access & 0x40000000u) of = O_RDWR | O_CREAT;
    else of = O_RDONLY;
    int fd = open(path, of, 0644);
    if (fd < 0) return (HANDLE)(intptr_t)-1;
    return (HANDLE)(uintptr_t)(0x2000 + fd);
}
static BOOL WAPI w32_CloseHandle(HANDLE h) {
    int fd = handle_to_fd(h);
    if (fd <= 2) return 1;
    return close(fd) == 0 ? 1 : 0;
}
static BOOL WAPI w32_DeleteFileA(const char *path) { return unlink(path) == 0 ? 1 : 0; }
static BOOL WAPI w32_MoveFileA(const char *a, const char *b) { return rename(a, b) == 0 ? 1 : 0; }
static HANDLE WAPI w32_GetProcessHeap(void) { return (HANDLE)(uintptr_t)0xCAFE0001u; }
static void *WAPI w32_HeapAlloc(HANDLE h, DWORD flags, DWORD sz) {
    (void)h;
    void *p = (flags & 8u) ? calloc(1, sz ? sz : 1) : malloc(sz ? sz : 1);
    return p;
}
static void *WAPI w32_HeapReAlloc(HANDLE h, DWORD flags, void *mem, DWORD sz) {
    (void)h; (void)flags;
    return realloc(mem, sz ? sz : 1);
}
static BOOL WAPI w32_HeapFree(HANDLE h, DWORD flags, void *mem) {
    (void)h; (void)flags;
    free(mem);
    return 1;
}
static DWORD WAPI w32_GetTickCount(void) { return 123456u; }
static DWORD WAPI w32_GetVersion(void) { return 0x0A280105u; } // Win2000/XP-like
static HMODULE WAPI w32_GetModuleHandleA(const char *name) {
    (void)name;
    return g_pe_image_base;
}
static char *WAPI w32_GetCommandLineA(void) {
    static char cmd[] = "app.exe";
    return cmd;
}
static void WAPI w32_OutputDebugStringA(const char *s) {
    if (g_trace_api) printf("[DEBUG] %s\n", s ? s : "");
}

// ---- USER32.dll ----
static int WAPI w32_MessageBoxA(HWND hw, const char *text, const char *cap, UINT type) {
    (void)hw;
    if (g_trace_api) printf("[USER32] MessageBoxA(\"%s\", \"%s\", 0x%X)\n",
                            cap ? cap : "", text ? text : "", (unsigned)type);
    return 1; // IDOK
}
static ATOM WAPI w32_RegisterClassA(const W32_WNDCLASSA *wc) {
    if (wc) {
        g_reg_wndproc = wc->lpfnWndProc;
        if (g_trace_api) printf("[USER32] RegisterClassA(\"%s\")\n",
                                wc->lpszClassName ? wc->lpszClassName : "");
    }
    return 0xC001;
}
static HWND WAPI w32_CreateWindowExA(DWORD ex, const char *cls, const char *title, DWORD style,
                                     int x, int y, int w, int h, HWND par, HMENU menu,
                                     HINSTANCE inst, void *param) {
    (void)ex; (void)style; (void)x; (void)y; (void)w; (void)h; (void)par; (void)menu; (void)inst; (void)param;
    HWND hw = (HWND)(uintptr_t)0x00100001u;
    if (g_trace_api) printf("[USER32] CreateWindowExA(\"%s\", \"%s\")\n",
                            cls ? cls : "", title ? title : "");
    g_msg_step = 0;
    g_quit_posted = false;
    if (g_reg_wndproc) g_reg_wndproc(hw, 0x0001 /* WM_CREATE */, 0, 0);
    return hw;
}
static BOOL WAPI w32_ShowWindow(HWND hw, int cmd) { (void)hw; (void)cmd; return 1; }
static BOOL WAPI w32_UpdateWindow(HWND hw) { (void)hw; return 1; }
static BOOL WAPI w32_DestroyWindow(HWND hw) {
    if (g_reg_wndproc) g_reg_wndproc(hw, 0x0002 /* WM_DESTROY */, 0, 0);
    return 1;
}
static BOOL WAPI w32_GetMessageA(W32_MSG *msg, HWND hw, UINT mn, UINT mx) {
    (void)hw; (void)mn; (void)mx;
    memset(msg, 0, sizeof(*msg));
    msg->hwnd = (HWND)(uintptr_t)0x00100001u;
    if (g_quit_posted) {
        msg->message = 0x0012; // WM_QUIT
        msg->wParam = (WPARAM)g_quit_code;
        return 0;
    }
    if (g_msg_step == 0) { g_msg_step++; msg->message = 0x000F; /* WM_PAINT */ return 1; }
    if (g_msg_step == 1) { g_msg_step++; msg->message = 0x0002; /* WM_DESTROY */ return 1; }
    msg->message = 0x0012;
    msg->wParam = (WPARAM)g_quit_code;
    return 0;
}
static BOOL WAPI w32_TranslateMessage(const W32_MSG *msg) { (void)msg; return 1; }
static LRESULT WAPI w32_DispatchMessageA(const W32_MSG *msg) {
    if (msg && g_reg_wndproc) {
        return g_reg_wndproc(msg->hwnd, msg->message, msg->wParam, msg->lParam);
    }
    return 0;
}
static LRESULT WAPI w32_DefWindowProcA(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    (void)hw; (void)msg; (void)wp; (void)lp;
    return 0;
}
static void WAPI w32_PostQuitMessage(int code) {
    g_quit_code = code;
    g_quit_posted = true;
    if (g_trace_api) printf("[USER32] PostQuitMessage(%d)\n", code);
}
static BOOL WAPI w32_PostMessageA(HWND hw, UINT m, WPARAM wp, LPARAM lp) {
    (void)hw; (void)m; (void)wp; (void)lp; return 1;
}
static LRESULT WAPI w32_SendMessageA(HWND hw, UINT m, WPARAM wp, LPARAM lp) {
    if (g_reg_wndproc) return g_reg_wndproc(hw, m, wp, lp);
    return 0;
}
static HDC WAPI w32_BeginPaint(HWND hw, W32_PAINTSTRUCT *ps) {
    (void)hw;
    if (ps) {
        memset(ps, 0, sizeof(*ps));
        ps->hdc = (HDC)(uintptr_t)0x00200001u;
        ps->rcPaint.right = 320; ps->rcPaint.bottom = 240;
    }
    return (HDC)(uintptr_t)0x00200001u;
}
static BOOL WAPI w32_EndPaint(HWND hw, const W32_PAINTSTRUCT *ps) { (void)hw; (void)ps; return 1; }
static BOOL WAPI w32_GetClientRect(HWND hw, W32_RECT *r) {
    (void)hw;
    if (r) { r->left = 0; r->top = 0; r->right = 320; r->bottom = 240; }
    return 1;
}
static int WAPI w32_FillRect(HDC hdc, const W32_RECT *r, HBRUSH br) { (void)hdc; (void)r; (void)br; return 1; }
static int WAPI w32_DrawTextA(HDC hdc, const char *s, int n, W32_RECT *r, UINT fmt) {
    (void)hdc; (void)r; (void)fmt;
    if (g_trace_api) printf("[USER32] DrawTextA(\"%.*s\")\n", n < 0 ? (int)strlen(s) : n, s ? s : "");
    return 16;
}
static HCURSOR WAPI w32_LoadCursorA(HINSTANCE hi, const char *nm) { (void)hi; (void)nm; return (HCURSOR)(uintptr_t)1; }
static HICON WAPI w32_LoadIconA(HINSTANCE hi, const char *nm) { (void)hi; (void)nm; return (HICON)(uintptr_t)1; }

// ---- GDI32.dll ----
static BOOL WAPI w32_TextOutA(HDC hdc, int x, int y, const char *s, int n) {
    (void)hdc;
    if (g_trace_api) printf("[GDI32] TextOutA(%d,%d,\"%.*s\")\n", x, y, n, s ? s : "");
    return 1;
}
static BOOL WAPI w32_Rectangle(HDC hdc, int l, int t, int r, int b) { (void)hdc; (void)l; (void)t; (void)r; (void)b; return 1; }
static BOOL WAPI w32_Ellipse(HDC hdc, int l, int t, int r, int b) { (void)hdc; (void)l; (void)t; (void)r; (void)b; return 1; }
static BOOL WAPI w32_LineTo(HDC hdc, int x, int y) { (void)hdc; (void)x; (void)y; return 1; }
static HGDIOBJ WAPI w32_GetStockObject(int fn) { return (HGDIOBJ)(uintptr_t)(0x3000 + fn); }
static HGDIOBJ WAPI w32_SelectObject(HDC hdc, HGDIOBJ o) { (void)hdc; return o; }
static BOOL WAPI w32_DeleteObject(HGDIOBJ o) { (void)o; return 1; }
static HBRUSH WAPI w32_CreateSolidBrush(COLORREF c) { return (HBRUSH)(uintptr_t)(0x40000000u | c); }
static HGDIOBJ WAPI w32_CreatePen(int st, int w, COLORREF c) { (void)st; (void)w; return (HGDIOBJ)(uintptr_t)(0x50000000u | c); }
static COLORREF WAPI w32_SetTextColor(HDC hdc, COLORREF c) { (void)hdc; return c; }
static COLORREF WAPI w32_SetBkColor(HDC hdc, COLORREF c) { (void)hdc; return c; }
static int WAPI w32_SetBkMode(HDC hdc, int m) { (void)hdc; return m; }

static void *resolve_win32_api(const char *dll, const char *sym) {
    static const struct { const char *dll, *sym; void *fn; } k_api[] = {
        {"KERNEL32.dll", "ExitProcess", (void *)w32_ExitProcess},
        {"KERNEL32.dll", "GetStdHandle", (void *)w32_GetStdHandle},
        {"KERNEL32.dll", "WriteFile", (void *)w32_WriteFile},
        {"KERNEL32.dll", "ReadFile", (void *)w32_ReadFile},
        {"KERNEL32.dll", "CreateFileA", (void *)w32_CreateFileA},
        {"KERNEL32.dll", "CloseHandle", (void *)w32_CloseHandle},
        {"KERNEL32.dll", "DeleteFileA", (void *)w32_DeleteFileA},
        {"KERNEL32.dll", "MoveFileA", (void *)w32_MoveFileA},
        {"KERNEL32.dll", "GetProcessHeap", (void *)w32_GetProcessHeap},
        {"KERNEL32.dll", "HeapAlloc", (void *)w32_HeapAlloc},
        {"KERNEL32.dll", "HeapReAlloc", (void *)w32_HeapReAlloc},
        {"KERNEL32.dll", "HeapFree", (void *)w32_HeapFree},
        {"KERNEL32.dll", "GetTickCount", (void *)w32_GetTickCount},
        {"KERNEL32.dll", "GetVersion", (void *)w32_GetVersion},
        {"KERNEL32.dll", "GetModuleHandleA", (void *)w32_GetModuleHandleA},
        {"KERNEL32.dll", "GetCommandLineA", (void *)w32_GetCommandLineA},
        {"KERNEL32.dll", "OutputDebugStringA", (void *)w32_OutputDebugStringA},
        {"USER32.dll", "MessageBoxA", (void *)w32_MessageBoxA},
        {"USER32.dll", "RegisterClassA", (void *)w32_RegisterClassA},
        {"USER32.dll", "CreateWindowExA", (void *)w32_CreateWindowExA},
        {"USER32.dll", "ShowWindow", (void *)w32_ShowWindow},
        {"USER32.dll", "UpdateWindow", (void *)w32_UpdateWindow},
        {"USER32.dll", "DestroyWindow", (void *)w32_DestroyWindow},
        {"USER32.dll", "GetMessageA", (void *)w32_GetMessageA},
        {"USER32.dll", "TranslateMessage", (void *)w32_TranslateMessage},
        {"USER32.dll", "DispatchMessageA", (void *)w32_DispatchMessageA},
        {"USER32.dll", "DefWindowProcA", (void *)w32_DefWindowProcA},
        {"USER32.dll", "PostQuitMessage", (void *)w32_PostQuitMessage},
        {"USER32.dll", "PostMessageA", (void *)w32_PostMessageA},
        {"USER32.dll", "SendMessageA", (void *)w32_SendMessageA},
        {"USER32.dll", "BeginPaint", (void *)w32_BeginPaint},
        {"USER32.dll", "EndPaint", (void *)w32_EndPaint},
        {"USER32.dll", "GetClientRect", (void *)w32_GetClientRect},
        {"USER32.dll", "FillRect", (void *)w32_FillRect},
        {"USER32.dll", "DrawTextA", (void *)w32_DrawTextA},
        {"USER32.dll", "LoadCursorA", (void *)w32_LoadCursorA},
        {"USER32.dll", "LoadIconA", (void *)w32_LoadIconA},
        {"GDI32.dll", "TextOutA", (void *)w32_TextOutA},
        {"GDI32.dll", "Rectangle", (void *)w32_Rectangle},
        {"GDI32.dll", "Ellipse", (void *)w32_Ellipse},
        {"GDI32.dll", "LineTo", (void *)w32_LineTo},
        {"GDI32.dll", "GetStockObject", (void *)w32_GetStockObject},
        {"GDI32.dll", "SelectObject", (void *)w32_SelectObject},
        {"GDI32.dll", "DeleteObject", (void *)w32_DeleteObject},
        {"GDI32.dll", "CreateSolidBrush", (void *)w32_CreateSolidBrush},
        {"GDI32.dll", "CreatePen", (void *)w32_CreatePen},
        {"GDI32.dll", "SetTextColor", (void *)w32_SetTextColor},
        {"GDI32.dll", "SetBkColor", (void *)w32_SetBkColor},
        {"GDI32.dll", "SetBkMode", (void *)w32_SetBkMode},
    };
    for (size_t i = 0; i < sizeof(k_api) / sizeof(k_api[0]); i++) {
        if (strcasecmp(k_api[i].dll, dll) == 0 && strcmp(k_api[i].sym, sym) == 0)
            return k_api[i].fn;
    }
    return NULL;
}

// =========================================================================
// PE32 Loader & Runner
// =========================================================================
static int run_pe32(const uint8_t *file, size_t flen, uint32_t lfanew,
                    bool force_reloc, const char *call_exp,
                    int n_args, int32_t *args) {
    if (lfanew + 24u + 224u > flen) { fprintf(stderr, "pe32: truncated header\n"); return 1; }
    const uint8_t *cf = file + lfanew + 4;
    uint16_t mach = rd16(cf + 0);
    uint16_t nsec = rd16(cf + 2);
    uint16_t optsz = rd16(cf + 16);
    uint16_t chars = rd16(cf + 18);
    if (mach != 0x014Cu) { fprintf(stderr, "pe32: machine 0x%04X != 0x014C\n", mach); return 1; }
    const uint8_t *oh = cf + 20;
    if (rd16(oh + 0) != 0x010Bu) { fprintf(stderr, "pe32: magic != 0x010B\n"); return 1; }

    uint32_t entry_rva = rd32(oh + 16);
    uint32_t pref_base = rd32(oh + 28);
    uint32_t img_size  = rd32(oh + 56);
    uint32_t hdr_size  = rd32(oh + 60);
    const uint8_t *dd  = oh + 96;
    uint32_t exp_rva = rd32(dd + 0), exp_sz = rd32(dd + 4);
    uint32_t imp_rva = rd32(dd + 8), imp_sz = rd32(dd + 12);
    uint32_t rel_rva = rd32(dd + 40), rel_sz = rd32(dd + 44);
    bool is_dll = (chars & 0x2000u) != 0;

    void *hint = force_reloc ? (void *)(uintptr_t)0x23450000u : (void *)(uintptr_t)pref_base;
    uint8_t *base = (uint8_t *)mmap(hint, img_size, PROT_READ | PROT_WRITE | PROT_EXEC,
                                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED) { perror("mmap"); return 1; }
    if (force_reloc && (uintptr_t)base == (uintptr_t)pref_base) {
        // Force a different address by mapping twice
        uint8_t *b2 = (uint8_t *)mmap(NULL, img_size, PROT_READ | PROT_WRITE | PROT_EXEC,
                                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        munmap(base, img_size);
        base = b2;
        if (base == MAP_FAILED) { perror("mmap"); return 1; }
    }
    memset(base, 0, img_size);
    memcpy(base, file, hdr_size <= flen ? hdr_size : flen);

    uint32_t sh_off = lfanew + 24u + optsz;
    for (uint16_t i = 0; i < nsec; i++) {
        const uint8_t *sh = file + sh_off + i * 40u;
        uint32_t rva  = rd32(sh + 12);
        uint32_t rsz  = rd32(sh + 16);
        uint32_t rptr = rd32(sh + 20);
        if (rsz > 0 && rptr + rsz <= flen && rva + rsz <= img_size) {
            memcpy(base + rva, file + rptr, rsz);
        }
    }

    // Apply base relocations if loaded at different address
    int32_t delta = (int32_t)((uintptr_t)base - (uintptr_t)pref_base);
    if (delta != 0) {
        if (rel_rva == 0 || rel_sz == 0) {
            fprintf(stderr, "pe32: relocated (delta=0x%X) but no .reloc table\n", (unsigned)delta);
            return 1;
        }
        uint32_t off = rel_rva;
        uint32_t end = rel_rva + rel_sz;
        while (off + 8 <= end) {
            uint32_t page_rva = rd32(base + off);
            uint32_t blk_sz   = rd32(base + off + 4);
            if (blk_sz < 8) break;
            uint32_t cnt = (blk_sz - 8) / 2;
            for (uint32_t k = 0; k < cnt; k++) {
                uint16_t e = rd16(base + off + 8 + k * 2);
                uint16_t type = e >> 12;
                uint16_t roff = e & 0x0FFFu;
                if (type == 3) { // IMAGE_REL_BASED_HIGHLOW
                    uint32_t site = page_rva + roff;
                    wr32(base + site, (uint32_t)((int32_t)rd32(base + site) + delta));
                }
            }
            off += blk_sz;
        }
    }

    // Resolve imports
    if (imp_rva != 0 && imp_sz != 0) {
        uint32_t idt = imp_rva;
        while (idt + 20 <= img_size) {
            uint32_t ilt_rva  = rd32(base + idt + 0);
            uint32_t name_rva = rd32(base + idt + 12);
            uint32_t iat_rva  = rd32(base + idt + 16);
            if (ilt_rva == 0 && name_rva == 0 && iat_rva == 0) break;
            const char *dll = (const char *)(base + name_rva);
            uint32_t src_rva = ilt_rva ? ilt_rva : iat_rva;
            for (uint32_t idx = 0; ; idx++) {
                uint32_t entry = rd32(base + src_rva + idx * 4u);
                if (entry == 0) break;
                const char *fn_name = (const char *)(base + entry + 2u);
                void *fn = resolve_win32_api(dll, fn_name);
                if (!fn) {
                    fprintf(stderr, "pe32: unresolved import %s!%s\n", dll, fn_name);
                    return 1;
                }
                wr32(base + iat_rva + idx * 4u, (uint32_t)(uintptr_t)fn);
            }
            idt += 20u;
        }
    }

    g_pe_image_base = base;
    if (is_dll) {
        typedef BOOL (WAPI *dllmain_t)(HINSTANCE, DWORD, void *);
        dllmain_t dm = (dllmain_t)(base + entry_rva);
        BOOL ok = dm(base, 1 /* DLL_PROCESS_ATTACH */, NULL);
        if (!ok) { fprintf(stderr, "pe32: DllMain returned FALSE\n"); return 1; }

        int rc = 0;
        if (call_exp && exp_rva != 0 && exp_sz != 0) {
            uint32_t nnames = rd32(base + exp_rva + 24);
            uint32_t eat    = rd32(base + exp_rva + 28);
            uint32_t npt    = rd32(base + exp_rva + 32);
            uint32_t ordt   = rd32(base + exp_rva + 36);
            void *target = NULL;
            for (uint32_t i = 0; i < nnames; i++) {
                const char *en = (const char *)(base + rd32(base + npt + i * 4u));
                if (strcmp(en, call_exp) == 0) {
                    uint16_t ord = rd16(base + ordt + i * 2u);
                    uint32_t frva = rd32(base + eat + ord * 4u);
                    target = base + frva;
                    break;
                }
            }
            if (!target) {
                fprintf(stderr, "pe32: export '%s' not found\n", call_exp);
                return 1;
            }
            int32_t ret = 0;
            if (n_args == 0)      ret = ((int32_t (WAPI *)(void))target)();
            else if (n_args == 1) ret = ((int32_t (WAPI *)(int32_t))target)(args[0]);
            else if (n_args == 2) ret = ((int32_t (WAPI *)(int32_t, int32_t))target)(args[0], args[1]);
            else if (n_args == 3) ret = ((int32_t (WAPI *)(int32_t, int32_t, int32_t))target)(args[0], args[1], args[2]);
            else                  ret = ((int32_t (WAPI *)(int32_t, int32_t, int32_t, int32_t))target)(args[0], args[1], args[2], args[3]);
            printf("RET=%d\n", (int)ret);
            fflush(stdout);
        }
        dm(base, 0 /* DLL_PROCESS_DETACH */, NULL);
        munmap(base, img_size);
        return rc;
    }

    // EXE execution
    if (sigsetjmp(g_exit_jmp, 1) == 0) {
        void (*ep)(void) = (void (*)(void))(base + entry_rva);
        ep();
        g_exit_code = 0;
    }
    fflush(stdout);
    munmap(base, img_size);
    return g_exit_code;
}

// =========================================================================
// DOS32 LE Loader & INT 21h SIGSEGV Handler
// =========================================================================
static void dos32_sigsegv(int sig, siginfo_t *si, void *uctx) {
    (void)sig; (void)si;
    ucontext_t *uc = (ucontext_t *)uctx;
    uint32_t eip = (uint32_t)uc->uc_mcontext.gregs[REG_EIP];
    const uint8_t *code = (const uint8_t *)(uintptr_t)eip;
    if (ve_privileged(uc, code)) return;
    if (code[0] == 0xCD && code[1] == 0x21) {
        uint32_t eax = (uint32_t)uc->uc_mcontext.gregs[REG_EAX];
        uint32_t ebx = (uint32_t)uc->uc_mcontext.gregs[REG_EBX];
        uint32_t ecx = (uint32_t)uc->uc_mcontext.gregs[REG_ECX];
        uint32_t edx = (uint32_t)uc->uc_mcontext.gregs[REG_EDX];
        uint32_t edi = (uint32_t)uc->uc_mcontext.gregs[REG_EDI];
        uint8_t ah = (uint8_t)((eax >> 8) & 0xFFu);
        uint32_t efl = (uint32_t)uc->uc_mcontext.gregs[REG_EFL];
        efl &= ~1u; // clear CF by default

        if (ah == 0x4C) {
            g_exit_code = (int)(eax & 0xFFu);
            siglongjmp(g_exit_jmp, 1);
        } else if (ah == 0x02) {
            uint8_t ch = (uint8_t)(edx & 0xFFu);
            ssize_t nw = write(1, &ch, 1);
            (void)nw;
            eax = (eax & ~0xFFu) | ch;
        } else if (ah == 0x3D) {
            int fd = open((const char *)(uintptr_t)edx, O_RDONLY);
            if (fd < 0) { efl |= 1u; eax = 2; }
            else eax = (uint32_t)fd;
        } else if (ah == 0x3C) {
            int fd = open((const char *)(uintptr_t)edx, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd < 0) { efl |= 1u; eax = 5; }
            else eax = (uint32_t)fd;
        } else if (ah == 0x3F) {
            ssize_t r = read((int)ebx, (void *)(uintptr_t)edx, ecx);
            if (r < 0) { efl |= 1u; eax = 5; }
            else eax = (uint32_t)r;
        } else if (ah == 0x40) {
            ssize_t w = write((int)ebx, (const void *)(uintptr_t)edx, ecx);
            if (w < 0) { efl |= 1u; eax = 5; }
            else eax = (uint32_t)w;
        } else if (ah == 0x3E) {
            if (close((int)ebx) < 0) { efl |= 1u; eax = 6; }
            else eax = 0;
        } else if (ah == 0x41) {
            if (unlink((const char *)(uintptr_t)edx) < 0) { efl |= 1u; eax = 2; }
            else eax = 0;
        } else if (ah == 0x56) {
            if (rename((const char *)(uintptr_t)edx, (const char *)(uintptr_t)edi) < 0) { efl |= 1u; eax = 2; }
            else eax = 0;
        }
        uc->uc_mcontext.gregs[REG_EAX] = (greg_t)eax;
        uc->uc_mcontext.gregs[REG_EFL] = (greg_t)efl;
        uc->uc_mcontext.gregs[REG_EIP] = (greg_t)(eip + 2u);
        return;
    }
    fprintf(stderr, "dos32: unhandled SIGSEGV at EIP=0x%08X (bytes %02X %02X)\n",
            eip, code[0], code[1]);
    _exit(139);
}

// PE32 側: 特権命令だけを受ける（それ以外の SIGSEGV は番地を出して終わる）
static void pe32_sigsegv(int sig, siginfo_t *si, void *uctx) {
    (void)sig;
    ucontext_t *uc = (ucontext_t *)uctx;
    uint32_t eip = (uint32_t)uc->uc_mcontext.gregs[REG_EIP];
    if (si->si_addr != (void *)(uintptr_t)eip && ve_privileged(uc, (const uint8_t *)(uintptr_t)eip)) return;
    fprintf(stderr, "run_pe32: SIGSEGV at EIP=0x%08X (address %p)\n", eip, si->si_addr);
    _exit(139);
}

static int run_dos32_le(const uint8_t *file, size_t flen, uint32_t lfanew) {
    if (lfanew + 0xC4u > flen) { fprintf(stderr, "le: truncated header\n"); return 1; }
    const uint8_t *lh = file + lfanew;
    uint16_t cpu_t   = rd16(lh + 0x08);
    uint32_t npages  = rd32(lh + 0x14);
    uint32_t eip_obj = rd32(lh + 0x18);
    uint32_t eip_off = rd32(lh + 0x1C);
    uint32_t esp_obj = rd32(lh + 0x20);
    uint32_t esp_off = rd32(lh + 0x24);
    uint32_t pg_sz   = rd32(lh + 0x28);
    uint32_t last_pg = rd32(lh + 0x2C);
    uint32_t obj_off = rd32(lh + 0x40);
    uint32_t obj_cnt = rd32(lh + 0x44);
    uint32_t pgt_off = rd32(lh + 0x48);
    uint32_t fpt_off = rd32(lh + 0x68);
    uint32_t frt_off = rd32(lh + 0x6C);
    uint32_t dp_off  = rd32(lh + 0x80);
    if ((cpu_t < 2 || cpu_t > 5) || pg_sz != 4096u || obj_cnt < 1 || obj_cnt > 16) {
        fprintf(stderr, "le: unsupported header (cpu=%u pg=%u objs=%u)\n", cpu_t, pg_sz, obj_cnt);
        return 1;
    }

    uint8_t *obj_mem[16] = {0};
    uint32_t obj_vsz[16] = {0};
    uint32_t obj_pidx[16] = {0};
    uint32_t obj_pcnt[16] = {0};

    for (uint32_t o = 0; o < obj_cnt; o++) {
        const uint8_t *oe = lh + obj_off + o * 24u;
        uint32_t vsz  = rd32(oe + 0);
        uint32_t pidx = rd32(oe + 12);
        uint32_t pcnt = rd32(oe + 16);
        uint32_t alloc_sz = (vsz + 4095u) & ~4095u;
        if (alloc_sz < pcnt * pg_sz) alloc_sz = pcnt * pg_sz;
        if (alloc_sz == 0) alloc_sz = 4096u;
        obj_mem[o] = (uint8_t *)mmap(NULL, alloc_sz, PROT_READ | PROT_WRITE | PROT_EXEC,
                                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (obj_mem[o] == MAP_FAILED) { perror("mmap"); return 1; }
        memset(obj_mem[o], 0, alloc_sz);
        obj_vsz[o] = alloc_sz;
        obj_pidx[o] = pidx;
        obj_pcnt[o] = pcnt;
        for (uint32_t p = 0; p < pcnt; p++) {
            uint32_t entry_idx = (pidx - 1u) + p;
            const uint8_t *pte = lh + pgt_off + entry_idx * 4u;
            uint32_t phys_1 = ((uint32_t)pte[1] << 8) | pte[2];
            if (phys_1 == 0 || phys_1 > npages) continue;
            uint32_t foff = dp_off + (phys_1 - 1u) * pg_sz;
            uint32_t copy_n = (phys_1 == npages) ? last_pg : pg_sz;
            if (foff + copy_n <= flen) {
                memcpy(obj_mem[o] + p * pg_sz, file + foff, copy_n);
            }
        }
    }

    // Apply LE Fixups per object & page
    for (uint32_t o = 0; o < obj_cnt; o++) {
        for (uint32_t p = 0; p < obj_pcnt[o]; p++) {
            uint32_t pg_idx = (obj_pidx[o] - 1u) + p;
            uint32_t r0 = rd32(lh + fpt_off + pg_idx * 4u);
            uint32_t r1 = rd32(lh + fpt_off + (pg_idx + 1u) * 4u);
            uint32_t cur = r0;
            while (cur < r1) {
                const uint8_t *rec = lh + frt_off + cur;
                uint8_t src_type = rec[0];
                uint8_t flags = rec[1];
                int16_t src_off = (int16_t)rd16(rec + 2);
                uint8_t tobj = rec[4];
                uint32_t toff = (flags & 0x10u) ? rd32(rec + 5) : (uint32_t)rd16(rec + 5);
                cur += (flags & 0x10u) ? 9u : 7u;
                if ((src_type & 0x0Fu) == 0x07 && (flags & 3u) == 0 && tobj >= 1 && tobj <= obj_cnt) {
                    int32_t dst_off = (int32_t)(p * pg_sz) + (int32_t)src_off;
                    if (dst_off >= 0 && (uint32_t)dst_off + 4u <= obj_vsz[o]) {
                        uint32_t val = (uint32_t)(uintptr_t)(obj_mem[tobj - 1] + toff);
                        wr32(obj_mem[o] + dst_off, val);
                    }
                }
            }
        }
    }

    // Install SIGSEGV handler for INT 21h
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = dos32_sigsegv;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL);

    uint32_t entry = (uint32_t)(uintptr_t)(obj_mem[eip_obj - 1] + eip_off);
    uint32_t stack_top = (uint32_t)(uintptr_t)(obj_mem[esp_obj - 1] + esp_off);

    if (sigsetjmp(g_exit_jmp, 1) == 0) {
        __asm__ volatile(
            "movl %0, %%esp\n\t"
            "jmp *%1\n\t"
            :
            : "r"(stack_top), "r"(entry)
            : "memory"
        );
    }
    fflush(stdout);
    for (uint32_t o = 0; o < obj_cnt; o++) {
        if (obj_mem[o]) munmap(obj_mem[o], obj_vsz[o]);
    }
    return g_exit_code;
}

int main(int argc, char **argv) {
    const char *path = NULL;
    bool force_reloc = false;
    const char *call_exp = NULL;
    int32_t args[4] = {0, 0, 0, 0};
    int n_args = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--reloc") == 0) { force_reloc = true; }
        else if (strcmp(argv[i], "--trace") == 0) { g_trace_api = true; }
        else if (strcmp(argv[i], "--call") == 0 && i + 1 < argc) { call_exp = argv[++i]; }
        else if (!path) { path = argv[i]; }
        else if (n_args < 4) { args[n_args++] = (int32_t)strtol(argv[i], NULL, 0); }
    }
    if (!path) {
        fprintf(stderr, "usage: run_pe32 [--reloc] [--trace] [--call ExportName] <file.exe|file.dll> [args...]\n");
        return 2;
    }

    FILE *fp = fopen(path, "rb");
    if (!fp) { perror(path); return 2; }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    rewind(fp);
    if (sz < 64) { fclose(fp); fprintf(stderr, "file too small\n"); return 2; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (fread(buf, 1, (size_t)sz, fp) != (size_t)sz) { fclose(fp); free(buf); return 2; }
    fclose(fp);

    if (buf[0] != 'M' || buf[1] != 'Z') {
        fprintf(stderr, "not an MZ/PE/LE executable\n");
        free(buf);
        return 2;
    }
    // Install SIGILL handler for AMD 3DNow! / 3DNow!+, VIA PadLock and Zhaoxin GMI emulation
    struct sigaction sa_ill;
    memset(&sa_ill, 0, sizeof sa_ill);
    sa_ill.sa_sigaction = amd3dnow_sigill;
    sa_ill.sa_flags = SA_SIGINFO;
    sigaction(SIGILL, &sa_ill, NULL);
    struct sigaction sa_segv = sa_ill; // DOS32 LE は INT 21h も受けるので、run_dos32_le で差し替える
    sa_segv.sa_sigaction = pe32_sigsegv;
    sigaction(SIGSEGV, &sa_segv, NULL);

    uint32_t lfanew = rd32(buf + 60);
    int rc = 2;
    if (lfanew + 4 <= (uint32_t)sz && memcmp(buf + lfanew, "PE\0\0", 4) == 0) {
        rc = run_pe32(buf, (size_t)sz, lfanew, force_reloc, call_exp, n_args, args);
    } else if (lfanew + 2 <= (uint32_t)sz && memcmp(buf + lfanew, "LE", 2) == 0) {
        rc = run_dos32_le(buf, (size_t)sz, lfanew);
    } else {
        fprintf(stderr, "unrecognized header at 0x%X\n", (unsigned)lfanew);
    }
    free(buf);
    return rc;
}
