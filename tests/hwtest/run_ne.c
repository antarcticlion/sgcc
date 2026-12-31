// run_ne.c — Minimal 16-bit Windows 3.x NE (.EXE / .DLL) emulator runner for sgcc tests
// Build: gcc -O1 -I../sgnano/apps/lib/cpu tests/hwtest/run_ne.c ../sgnano/apps/lib/cpu/cpu8086.c -o run_ne
// Usage: run_ne <file.exe|file.dll> [--call <EXPORT_NAME> [arg16 ...]]
#include "cpu8086.h"
#include "x87_emu.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t ram[1024 * 1024];

static uint8_t rd(void *ctx, uint32_t a) { (void)ctx; return ram[a & 0xFFFFFu]; }
static void wr(void *ctx, uint32_t a, uint8_t v) { (void)ctx; ram[a & 0xFFFFFu] = v; }

#define INT21_SEG 0xF000u
#define API_SEG   0xE800u
#define CB_RET_IP 0xFFF0u
#define DLL_RET_IP 0xFFE0u
#define LIN(seg, off) ((((uint32_t)(seg) << 4) + (uint32_t)(off)) & 0xFFFFFu)

static inline void set_sreg(cpu8086_t *c, int sr, uint16_t v) {
    c->sregs[sr] = v;
    c->seg_base[sr] = (uint32_t)v << 4;
    c->seg_limit[sr] = 0xFFFFu;
}

static uint16_t mem_r16(uint16_t seg, uint16_t off) {
    uint32_t a = LIN(seg, off);
    return (uint16_t)(ram[a] | ((uint16_t)ram[(a + 1u) & 0xFFFFFu] << 8));
}
static uint32_t mem_r32(uint16_t seg, uint16_t off) {
    return (uint32_t)mem_r16(seg, off) | ((uint32_t)mem_r16(seg, (uint16_t)(off + 2u)) << 16);
}
static void mem_w16(uint16_t seg, uint16_t off, uint16_t v) {
    uint32_t a = LIN(seg, off);
    ram[a] = (uint8_t)(v & 0xFFu);
    ram[(a + 1u) & 0xFFFFFu] = (uint8_t)(v >> 8);
}
static void mem_w32(uint16_t seg, uint16_t off, uint32_t v) {
    mem_w16(seg, off, (uint16_t)(v & 0xFFFFu));
    mem_w16(seg, (uint16_t)(off + 2u), (uint16_t)(v >> 16));
}
static uint16_t buf_r16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t buf_r32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static bool eq_ci(const char *a, const char *b) {
    while (*a && *b) {
        char x = *a++, y = *b++;
        if (x >= 'a' && x <= 'z') x = (char)(x - 32);
        if (y >= 'a' && y <= 'z') y = (char)(y - 32);
        if (x != y) return false;
    }
    return *a == 0 && *b == 0;
}

static void read_far_str(uint16_t seg, uint16_t off, char *out, size_t cap) {
    if (seg == 0 && off == 0) { snprintf(out, cap, "(null)"); return; }
    size_t n = 0;
    while (n + 1 < cap) {
        uint8_t ch = ram[LIN(seg, (uint16_t)(off + n))];
        if (ch == 0) break;
        out[n++] = (char)ch;
    }
    out[n] = '\0';
}

typedef struct {
    char mod[32];
    uint16_t ord;
} api_stub_t;

static api_stub_t g_stubs[256];
static int g_nstubs = 0;

static uint16_t intern_stub(const char *mod, uint16_t ord) {
    for (int i = 0; i < g_nstubs; i++) {
        if (g_stubs[i].ord == ord && eq_ci(g_stubs[i].mod, mod))
            return (uint16_t)(i * 4);
    }
    if (g_nstubs >= 256) return 0;
    int id = g_nstubs++;
    snprintf(g_stubs[id].mod, sizeof g_stubs[id].mod, "%s", mod);
    g_stubs[id].ord = ord;
    ram[LIN(API_SEG, (uint16_t)(id * 4))] = 0x90u;
    return (uint16_t)(id * 4);
}

// Global heap emulator (paragraph-aligned handles in 1MB RAM)
typedef struct {
    bool used;
    uint16_t para;
    uint32_t nparas;
    uint32_t size;
} gblk_t;
static gblk_t g_gblks[256];
static uint16_t g_gheap_cur = 0;
static uint16_t g_gheap_end = 0xDF00u;

static uint16_t gheap_alloc(uint32_t bytes, uint16_t flags) {
    if (bytes == 0) bytes = 1;
    uint32_t np = (bytes + 15u) >> 4;
    if (np == 0) np = 1;
    if ((uint32_t)g_gheap_cur + np > g_gheap_end) return 0;
    for (int i = 1; i < 256; i++) {
        if (!g_gblks[i].used) {
            uint16_t p = g_gheap_cur;
            g_gheap_cur = (uint16_t)(g_gheap_cur + np);
            g_gblks[i].used = true;
            g_gblks[i].para = p;
            g_gblks[i].nparas = np;
            g_gblks[i].size = bytes;
            if (flags & 0x0040u) memset(&ram[LIN(p, 0)], 0, np << 4);
            return (uint16_t)i;
        }
    }
    return 0;
}

// Local heap emulator inside DGROUP
typedef struct {
    bool used;
    uint16_t off;
    uint16_t size;
} lblk_t;
static lblk_t g_lblks[256];
static uint16_t g_dgroup_para = 0;
static uint16_t g_lheap_cur = 0;
static uint16_t g_lheap_end = 0;

static uint16_t lheap_alloc(uint16_t bytes, uint16_t flags) {
    if (bytes == 0) bytes = 1;
    uint16_t sz = (uint16_t)((bytes + 1u) & ~1u);
    if ((uint32_t)g_lheap_cur + sz > g_lheap_end) return 0;
    uint16_t off = g_lheap_cur;
    g_lheap_cur = (uint16_t)(g_lheap_cur + sz);
    for (int i = 0; i < 256; i++) {
        if (!g_lblks[i].used) {
            g_lblks[i].used = true;
            g_lblks[i].off = off;
            g_lblks[i].size = sz;
            break;
        }
    }
    if (flags & 0x0040u) memset(&ram[LIN(g_dgroup_para, off)], 0, sz);
    return off;
}

// Window / message queue state
typedef struct {
    uint16_t hwnd, msg, wp;
    uint32_t lp;
} wmsg_t;
static wmsg_t g_msgq[64];
static int g_mq_head = 0, g_mq_tail = 0;
static uint16_t g_wndproc_seg = 0, g_wndproc_off = 0;
static uint16_t g_cb_ret_cs = 0, g_cb_ret_ip = 0, g_cb_saved_ds = 0;
static bool g_in_cb = false;
static uint16_t g_cmdline_off = 0;

static void msgq_push(uint16_t hwnd, uint16_t msg, uint16_t wp, uint32_t lp) {
    if (g_mq_tail < 64) {
        g_msgq[g_mq_tail].hwnd = hwnd;
        g_msgq[g_mq_tail].msg = msg;
        g_msgq[g_mq_tail].wp = wp;
        g_msgq[g_mq_tail].lp = lp;
        g_mq_tail++;
    }
}

static void push16(cpu8086_t *c, uint16_t v) {
    c->regs[CPU8086_SP] = (uint16_t)(c->regs[CPU8086_SP] - 2u);
    mem_w16(c->sregs[CPU8086_SS], c->regs[CPU8086_SP], v);
}
static uint16_t arg16(const cpu8086_t *c, uint16_t off) {
    return mem_r16(c->sregs[CPU8086_SS], (uint16_t)(c->regs[CPU8086_SP] + 4u + off));
}
static uint32_t arg32(const cpu8086_t *c, uint16_t off) {
    return mem_r32(c->sregs[CPU8086_SS], (uint16_t)(c->regs[CPU8086_SP] + 4u + off));
}
static void api_retf(cpu8086_t *c, uint16_t arg_bytes) {
    uint16_t rip = mem_r16(c->sregs[CPU8086_SS], c->regs[CPU8086_SP]);
    uint16_t rcs = mem_r16(c->sregs[CPU8086_SS], (uint16_t)(c->regs[CPU8086_SP] + 2u));
    c->regs[CPU8086_SP] = (uint16_t)(c->regs[CPU8086_SP] + 4u + arg_bytes);
    c->ip = rip;
    set_sreg(c, CPU8086_CS, rcs);
}

static bool dispatch_api(cpu8086_t *c, const api_stub_t *st, uint16_t ne_stack) {
    if (eq_ci(st->mod, "KERNEL")) {
        switch (st->ord) {
        case 1: { // FatalExit(int code)
            int code = (int16_t)arg16(c, 0);
            fprintf(stderr, "run_ne: FatalExit(%d)\n", code);
            exit(1);
        }
        case 3: // GetVersion()
            c->regs[CPU8086_AX] = 0x0A03u; // Windows 3.10
            c->regs[CPU8086_DX] = 0x0005u; // DOS 5.00
            api_retf(c, 0);
            return true;
        case 5: // LocalInit(seg, start, end)
            c->regs[CPU8086_AX] = 1u;
            api_retf(c, 6);
            return true;
        case 6: { // LocalAlloc(flags, bytes) [PASCAL: bytes=+0, flags=+2]
            uint16_t bytes = arg16(c, 0);
            uint16_t flags = arg16(c, 2);
            c->regs[CPU8086_AX] = lheap_alloc(bytes, flags);
            api_retf(c, 4);
            return true;
        }
        case 7: { // LocalReAlloc(h, bytes, flags) [flags=+0, bytes=+2, h=+4]
            uint16_t flags = arg16(c, 0);
            uint16_t bytes = arg16(c, 2);
            uint16_t h     = arg16(c, 4);
            uint16_t old_sz = 0;
            for (int i = 0; i < 256; i++) {
                if (g_lblks[i].used && g_lblks[i].off == h) {
                    old_sz = g_lblks[i].size;
                    g_lblks[i].used = false;
                    break;
                }
            }
            if (bytes == 0) { c->regs[CPU8086_AX] = 0; api_retf(c, 6); return true; }
            uint16_t nh = lheap_alloc(bytes, flags);
            if (nh && h && old_sz) {
                uint16_t cp = old_sz < bytes ? old_sz : bytes;
                memcpy(&ram[LIN(g_dgroup_para, nh)], &ram[LIN(g_dgroup_para, h)], cp);
            }
            c->regs[CPU8086_AX] = nh;
            api_retf(c, 6);
            return true;
        }
        case 8: { // LocalLock(h)
            c->regs[CPU8086_AX] = arg16(c, 0);
            api_retf(c, 2);
            return true;
        }
        case 9: // LocalUnlock(h)
            c->regs[CPU8086_AX] = 0;
            api_retf(c, 2);
            return true;
        case 11: { // LocalFree(h)
            uint16_t h = arg16(c, 0);
            for (int i = 0; i < 256; i++)
                if (g_lblks[i].used && g_lblks[i].off == h) { g_lblks[i].used = false; break; }
            c->regs[CPU8086_AX] = 0;
            api_retf(c, 2);
            return true;
        }
        case 15: { // GlobalAlloc(flags, dwBytes) [dwBytes=+0, flags=+4]
            uint32_t bytes = arg32(c, 0);
            uint16_t flags = arg16(c, 4);
            c->regs[CPU8086_AX] = gheap_alloc(bytes, flags);
            api_retf(c, 6);
            return true;
        }
        case 16: { // GlobalReAlloc(h, dwBytes, flags) [flags=+0, dwBytes=+2, h=+6]
            uint16_t flags = arg16(c, 0);
            uint32_t bytes = arg32(c, 2);
            uint16_t h     = arg16(c, 6);
            if (h == 0 || h >= 256 || !g_gblks[h].used) {
                c->regs[CPU8086_AX] = 0;
                api_retf(c, 8);
                return true;
            }
            uint16_t nh = gheap_alloc(bytes, flags);
            if (nh) {
                uint32_t cp = g_gblks[h].size < bytes ? g_gblks[h].size : bytes;
                memcpy(&ram[LIN(g_gblks[nh].para, 0)], &ram[LIN(g_gblks[h].para, 0)], cp);
                g_gblks[h].used = false;
            }
            c->regs[CPU8086_AX] = nh;
            api_retf(c, 8);
            return true;
        }
        case 17: { // GlobalFree(h)
            uint16_t h = arg16(c, 0);
            if (h > 0 && h < 256) g_gblks[h].used = false;
            c->regs[CPU8086_AX] = 0;
            api_retf(c, 2);
            return true;
        }
        case 18: { // GlobalLock(h) -> DX:AX
            uint16_t h = arg16(c, 0);
            if (h > 0 && h < 256 && g_gblks[h].used) {
                c->regs[CPU8086_DX] = g_gblks[h].para;
                c->regs[CPU8086_AX] = 0;
            } else {
                c->regs[CPU8086_DX] = 0;
                c->regs[CPU8086_AX] = 0;
            }
            api_retf(c, 2);
            return true;
        }
        case 19: // GlobalUnlock(h)
            c->regs[CPU8086_AX] = 0;
            api_retf(c, 2);
            return true;
        case 20: { // GlobalSize(h)
            uint16_t h = arg16(c, 0);
            uint32_t sz = (h > 0 && h < 256 && g_gblks[h].used) ? g_gblks[h].size : 0;
            c->regs[CPU8086_AX] = (uint16_t)(sz & 0xFFFFu);
            c->regs[CPU8086_DX] = (uint16_t)(sz >> 16);
            api_retf(c, 2);
            return true;
        }
        case 21: { // GlobalHandle(sel) -> AX=h, DX=sel
            uint16_t sel = arg16(c, 0);
            uint16_t found = 0;
            for (int i = 1; i < 256; i++) {
                if (g_gblks[i].used && g_gblks[i].para == sel) { found = (uint16_t)i; break; }
            }
            c->regs[CPU8086_AX] = found;
            c->regs[CPU8086_DX] = found ? sel : 0;
            api_retf(c, 2);
            return true;
        }
        case 30: // WaitEvent(hTask)
            c->regs[CPU8086_AX] = 0;
            api_retf(c, 2);
            return true;
        case 91: // InitTask()
            c->regs[CPU8086_AX] = 1u;
            c->regs[CPU8086_CX] = ne_stack ? ne_stack : 8192u;
            c->regs[CPU8086_DX] = 1u; // SW_SHOWNORMAL
            c->regs[CPU8086_DI] = 0x0001u; // hInstance
            c->regs[CPU8086_SI] = 0x0000u; // hPrevInstance
            set_sreg(c, CPU8086_ES, g_dgroup_para);
            c->regs[CPU8086_BX] = g_cmdline_off;
            api_retf(c, 0);
            return true;
        case 115: { // OutputDebugString(lpStr)
            uint16_t off = arg16(c, 0), seg = arg16(c, 2);
            char buf[256];
            read_far_str(seg, off, buf, sizeof buf);
            printf("[DBG] %s\n", buf);
            api_retf(c, 4);
            return true;
        }
        default: break;
        }
    } else if (eq_ci(st->mod, "USER")) {
        switch (st->ord) {
        case 1: { // MessageBox(hwnd, lpText, lpCaption, uType) [12B]
            uint16_t cap_off = arg16(c, 2), cap_seg = arg16(c, 4);
            uint16_t txt_off = arg16(c, 6), txt_seg = arg16(c, 8);
            char cap[128], txt[256];
            read_far_str(cap_seg, cap_off, cap, sizeof cap);
            read_far_str(txt_seg, txt_off, txt, sizeof txt);
            printf("[MB] %s: %s\n", cap, txt);
            c->regs[CPU8086_AX] = 1u; // IDOK
            api_retf(c, 12);
            return true;
        }
        case 5: // InitApp(hInstance)
            c->regs[CPU8086_AX] = 1u;
            api_retf(c, 2);
            return true;
        case 6: { // PostQuitMessage(nExitCode)
            uint16_t ec = arg16(c, 0);
            msgq_push(0, 0x0012u /*WM_QUIT*/, ec, 0);
            api_retf(c, 2);
            return true;
        }
        case 33: { // GetClientRect(hwnd, lpRect) [6B: lpRect=+0, hwnd=+4]
            uint16_t roff = arg16(c, 0), rseg = arg16(c, 2);
            if (rseg) {
                mem_w16(rseg, roff, 0);
                mem_w16(rseg, (uint16_t)(roff + 2), 0);
                mem_w16(rseg, (uint16_t)(roff + 4), 320);
                mem_w16(rseg, (uint16_t)(roff + 6), 200);
            }
            api_retf(c, 6);
            return true;
        }
        case 39: { // BeginPaint(hwnd, lpPaint) [6B: lpPaint=+0, hwnd=+4]
            uint16_t poff = arg16(c, 0), pseg = arg16(c, 2);
            if (pseg) {
                memset(&ram[LIN(pseg, poff)], 0, 32);
                mem_w16(pseg, poff, 0x0DC1u);
                mem_w16(pseg, (uint16_t)(poff + 2), 1);
                mem_w16(pseg, (uint16_t)(poff + 8), 320);
                mem_w16(pseg, (uint16_t)(poff + 10), 200);
            }
            c->regs[CPU8086_AX] = 0x0DC1u;
            api_retf(c, 6);
            return true;
        }
        case 40: // EndPaint(hwnd, lpPaint) [6B]
            c->regs[CPU8086_AX] = 1u;
            api_retf(c, 6);
            return true;
        case 41: { // CreateWindow [30B]
            uint16_t ttl_off = arg16(c, 22), ttl_seg = arg16(c, 24);
            uint16_t cls_off = arg16(c, 26), cls_seg = arg16(c, 28);
            char cls[128], ttl[128];
            read_far_str(cls_seg, cls_off, cls, sizeof cls);
            read_far_str(ttl_seg, ttl_off, ttl, sizeof ttl);
            printf("[WND] create %s \"%s\"\n", cls, ttl);
            uint16_t hwnd = 0x0101u;
            msgq_push(hwnd, 0x0001u /*WM_CREATE*/, 0, 0);
            msgq_push(hwnd, 0x000Fu /*WM_PAINT*/, 0, 0);
            msgq_push(hwnd, 0x0002u /*WM_DESTROY*/, 0, 0);
            c->regs[CPU8086_AX] = hwnd;
            api_retf(c, 30);
            return true;
        }
        case 42: // ShowWindow(hwnd, nCmdShow) [4B]
            c->regs[CPU8086_AX] = 1u;
            api_retf(c, 4);
            return true;
        case 57: { // RegisterClass(lpwc) [4B]
            uint16_t off = arg16(c, 0), seg = arg16(c, 2);
            g_wndproc_off = mem_r16(seg, (uint16_t)(off + 2));
            g_wndproc_seg = mem_r16(seg, (uint16_t)(off + 4));
            c->regs[CPU8086_AX] = 0xC001u; // ATOM
            api_retf(c, 4);
            return true;
        }
        case 107: // DefWindowProc(hwnd, msg, wp, lp) [10B]
            c->regs[CPU8086_AX] = 0;
            c->regs[CPU8086_DX] = 0;
            api_retf(c, 10);
            return true;
        case 108: { // GetMessage(lpMsg, hwnd, min, max) [10B: lpMsg=+6]
            uint16_t moff = arg16(c, 6), mseg = arg16(c, 8);
            if (g_mq_head >= g_mq_tail) {
                c->regs[CPU8086_AX] = 0;
                api_retf(c, 10);
                return true;
            }
            wmsg_t m = g_msgq[g_mq_head++];
            mem_w16(mseg, moff, m.hwnd);
            mem_w16(mseg, (uint16_t)(moff + 2), m.msg);
            mem_w16(mseg, (uint16_t)(moff + 4), m.wp);
            mem_w32(mseg, (uint16_t)(moff + 6), m.lp);
            mem_w32(mseg, (uint16_t)(moff + 10), 100);
            mem_w16(mseg, (uint16_t)(moff + 14), 0);
            mem_w16(mseg, (uint16_t)(moff + 16), 0);
            c->regs[CPU8086_AX] = (m.msg == 0x0012u) ? 0u : 1u;
            api_retf(c, 10);
            return true;
        }
        case 113: // TranslateMessage(lpMsg) [4B]
            c->regs[CPU8086_AX] = 0;
            api_retf(c, 4);
            return true;
        case 114: { // DispatchMessage(lpMsg) [4B] -> actually call registered WndProc!
            uint16_t moff = arg16(c, 0), mseg = arg16(c, 2);
            uint16_t hwnd = mem_r16(mseg, moff);
            uint16_t msg  = mem_r16(mseg, (uint16_t)(moff + 2));
            uint16_t wp   = mem_r16(mseg, (uint16_t)(moff + 4));
            uint32_t lp   = mem_r32(mseg, (uint16_t)(moff + 6));
            if (g_wndproc_seg == 0) {
                c->regs[CPU8086_AX] = 0; c->regs[CPU8086_DX] = 0;
                api_retf(c, 4);
                return true;
            }
            g_cb_ret_ip = mem_r16(c->sregs[CPU8086_SS], c->regs[CPU8086_SP]);
            g_cb_ret_cs = mem_r16(c->sregs[CPU8086_SS], (uint16_t)(c->regs[CPU8086_SP] + 2u));
            c->regs[CPU8086_SP] = (uint16_t)(c->regs[CPU8086_SP] + 8u); // pop ret + lpMsg
            g_cb_saved_ds = c->sregs[CPU8086_DS];
            g_in_cb = true;
            // Scramble DS to verify CALLBACK prologue loads DGROUP and epilogue restores DS!
            set_sreg(c, CPU8086_DS, 0x0500u);
            // Push WndProc(hwnd, msg, wp, lp) in Win16 FAR PASCAL order (left-to-right)
            push16(c, hwnd);
            push16(c, msg);
            push16(c, wp);
            push16(c, (uint16_t)(lp >> 16));
            push16(c, (uint16_t)(lp & 0xFFFFu));
            // Return trampoline at API_SEG:CB_RET_IP
            push16(c, API_SEG);
            push16(c, CB_RET_IP);
            set_sreg(c, CPU8086_CS, g_wndproc_seg);
            c->ip = g_wndproc_off;
            return true;
        }
        case 124: // UpdateWindow(hwnd) [2B]
            c->regs[CPU8086_AX] = 1u;
            api_retf(c, 2);
            return true;
        case 125: // InvalidateRect(hwnd, lpRect, bErase) [8B]
            api_retf(c, 8);
            return true;
        case 173: // LoadCursor(hInst, lpName) [6B]
            c->regs[CPU8086_AX] = 0x0C01u;
            api_retf(c, 6);
            return true;
        case 174: // LoadIcon(hInst, lpName) [6B]
            c->regs[CPU8086_AX] = 0x0A01u;
            api_retf(c, 6);
            return true;
        default: break;
        }
    } else if (eq_ci(st->mod, "GDI")) {
        switch (st->ord) {
        case 2: // SetBkMode(hdc, mode) [4B]
            c->regs[CPU8086_AX] = 1u;
            api_retf(c, 4);
            return true;
        case 9: // SetTextColor(hdc, color) [6B]
            c->regs[CPU8086_AX] = 0; c->regs[CPU8086_DX] = 0;
            api_retf(c, 6);
            return true;
        case 19: // LineTo(hdc, x, y) [6B]
            c->regs[CPU8086_AX] = 1u;
            api_retf(c, 6);
            return true;
        case 20: // MoveTo(hdc, x, y) [6B]
            c->regs[CPU8086_AX] = 0; c->regs[CPU8086_DX] = 0;
            api_retf(c, 6);
            return true;
        case 27: // Rectangle(hdc, l, t, r, b) [10B]
            c->regs[CPU8086_AX] = 1u;
            api_retf(c, 10);
            return true;
        case 33: { // TextOut(hdc, x, y, lpStr, nCount) [12B: n=+0, s=+2, y=+6, x=+8, hdc=+10]
            uint16_t cnt = arg16(c, 0);
            uint16_t soff = arg16(c, 2), sseg = arg16(c, 4);
            int16_t y = (int16_t)arg16(c, 6);
            int16_t x = (int16_t)arg16(c, 8);
            char buf[256];
            size_t n = cnt < sizeof(buf) - 1 ? cnt : sizeof(buf) - 1;
            for (size_t i = 0; i < n; i++) buf[i] = (char)ram[LIN(sseg, (uint16_t)(soff + i))];
            buf[n] = '\0';
            printf("[TEXT] (%d,%d) %s\n", (int)x, (int)y, buf);
            c->regs[CPU8086_AX] = 1u;
            api_retf(c, 12);
            return true;
        }
        case 87: { // GetStockObject(n) [2B]
            uint16_t n = arg16(c, 0);
            c->regs[CPU8086_AX] = (uint16_t)(0x8000u | n);
            api_retf(c, 2);
            return true;
        }
        default: break;
        }
    }
    fprintf(stderr, "run_ne: unimplemented Win16 import %s.%u\n", st->mod, (unsigned)st->ord);
    return false;
}

static bool lookup_ne_export(const uint8_t *img, size_t len, uint32_t lfanew,
                             const char *want_name, uint8_t *out_seg, uint16_t *out_off) {
    const uint8_t *nh = img + lfanew;
    uint16_t ne_restab = buf_r16(nh + 0x26);
    uint16_t ne_enttab = buf_r16(nh + 0x04);
    uint16_t want_ord = 0;
    uint32_t rp = lfanew + ne_restab;
    int idx = 0;
    while (rp < len && img[rp] != 0) {
        uint8_t nl = img[rp];
        if (rp + 1u + nl + 2u > len) break;
        uint16_t ord = buf_r16(img + rp + 1u + nl);
        if (idx > 0 && nl < 128) {
            char nm[128];
            memcpy(nm, img + rp + 1u, nl);
            nm[nl] = '\0';
            if (eq_ci(nm, want_name)) { want_ord = ord; break; }
        }
        rp += 1u + nl + 2u;
        idx++;
    }
    if (want_ord == 0) return false;
    uint32_t ep = lfanew + ne_enttab;
    uint16_t cur_ord = 1;
    while (ep + 1u < len) {
        uint8_t cnt = img[ep++];
        if (cnt == 0) break;
        uint8_t ind = img[ep++];
        if (ind == 0x00u) {
            cur_ord = (uint16_t)(cur_ord + cnt);
        } else if (ind == 0xFFu) {
            for (uint8_t i = 0; i < cnt && ep + 6u <= len; i++, cur_ord++) {
                uint8_t seg = img[ep + 3];
                uint16_t off = buf_r16(img + ep + 4);
                ep += 6;
                if (cur_ord == want_ord) { *out_seg = seg; *out_off = off; return true; }
            }
        } else {
            for (uint8_t i = 0; i < cnt && ep + 3u <= len; i++, cur_ord++) {
                uint16_t off = buf_r16(img + ep + 1);
                ep += 3;
                if (cur_ord == want_ord) { *out_seg = ind; *out_off = off; return true; }
            }
        }
    }
    return false;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: run_ne <file.exe|file.dll> [--call NAME [args...]]\n"); return 2; }
    const char *call_export = NULL;
    x87_mode_t fpu_mode = X87_MODE_287;
    const char *path = NULL;
    uint16_t call_args[8];
    int n_call_args = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--8087") == 0 || strcmp(argv[i], "--fpu=8087") == 0) {
            fpu_mode = X87_MODE_8087;
        } else if (strcmp(argv[i], "--287") == 0 || strcmp(argv[i], "--fpu=287") == 0) {
            fpu_mode = X87_MODE_287;
        } else if (strcmp(argv[i], "--call") == 0 && i + 1 < argc) {
            call_export = argv[++i];
        } else if (!path) {
            path = argv[i];
        } else if (call_export && n_call_args < 8) {
            call_args[n_call_args++] = (uint16_t)strtol(argv[i], NULL, 0);
        }
    }
    if (!path) { fprintf(stderr, "usage: run_ne [--8087|--287] <file.exe|file.dll> [--call NAME [args...]]\n"); return 2; }

    FILE *fp = fopen(path, "rb");
    if (!fp) { perror("fopen"); return 2; }
    static uint8_t img[1024 * 1024];
    size_t n = fread(img, 1, sizeof img, fp);
    fclose(fp);

    if (n < 64 || img[0] != 'M' || img[1] != 'Z' || buf_r16(img + 24) < 0x40u) {
        fprintf(stderr, "run_ne: not an NE file (bad MZ stub)\n");
        return 2;
    }
    uint32_t lfanew = buf_r32(img + 60);
    if (lfanew + 64u > n || img[lfanew] != 'N' || img[lfanew + 1] != 'E') {
        fprintf(stderr, "run_ne: missing NE header at 0x%X\n", (unsigned)lfanew);
        return 2;
    }
    const uint8_t *nh = img + lfanew;
    uint16_t ne_flags    = buf_r16(nh + 0x0C);
    uint16_t ne_autodata = buf_r16(nh + 0x0E);
    uint16_t ne_heap     = buf_r16(nh + 0x10);
    uint16_t ne_stack    = buf_r16(nh + 0x12);
    uint16_t ne_ip       = buf_r16(nh + 0x14);
    uint16_t ne_cs       = buf_r16(nh + 0x16);
    uint16_t ne_sp       = buf_r16(nh + 0x18);
    uint16_t ne_ss       = buf_r16(nh + 0x1A);
    uint16_t ne_cseg     = buf_r16(nh + 0x1C);
    uint16_t ne_cmod     = buf_r16(nh + 0x1E);
    uint16_t ne_segtab   = buf_r16(nh + 0x22);
    uint16_t ne_modtab   = buf_r16(nh + 0x28);
    uint16_t ne_imptab   = buf_r16(nh + 0x2A);
    uint16_t ne_align    = buf_r16(nh + 0x32);
    uint32_t shift = (ne_align == 0 || ne_align > 16u) ? 9u : (uint32_t)ne_align;
    bool is_dll = (ne_flags & 0x8000u) != 0;

    if (ne_cseg == 0 || ne_cseg > 64) {
        fprintf(stderr, "run_ne: invalid ne_cseg=%u\n", (unsigned)ne_cseg);
        return 2;
    }

    // Parse imported module names (1-based)
    char mod_names[65][32];
    memset(mod_names, 0, sizeof mod_names);
    for (uint16_t m = 0; m < ne_cmod && m < 64; m++) {
        uint16_t ioff = buf_r16(img + lfanew + ne_modtab + (uint32_t)m * 2u);
        uint32_t p = lfanew + ne_imptab + ioff;
        if (p < n) {
            uint8_t ml = img[p];
            uint8_t cp = ml < 31 ? ml : 31;
            memcpy(mod_names[m + 1], img + p + 1, cp);
            mod_names[m + 1][cp] = '\0';
        }
    }

    // Load segments into 1MB RAM with distinct segment paragraphs
    uint16_t seg_para[65];
    uint32_t seg_foff[65], seg_flen[65];
    uint16_t seg_sflags[65];
    uint16_t next_para = 0x1000u;
    uint16_t dgroup_sp = 0;

    for (uint16_t s = 1; s <= ne_cseg; s++) {
        const uint8_t *se = img + lfanew + ne_segtab + (uint32_t)(s - 1u) * 8u;
        uint16_t sec   = buf_r16(se + 0);
        uint16_t flen0 = buf_r16(se + 2);
        uint16_t sfl   = buf_r16(se + 4);
        uint16_t alen0 = buf_r16(se + 6);
        uint32_t foff  = (uint32_t)sec << shift;
        uint32_t flen  = (sec == 0) ? 0u : (flen0 == 0 ? 0x10000u : (uint32_t)flen0);
        uint32_t alen  = (alen0 == 0 && (sec != 0 || flen0 != 0)) ? 0x10000u : (uint32_t)alen0;
        if (alen < flen) alen = flen;
        uint32_t total_sz = alen;
        if (s == ne_autodata) {
            uint32_t stk = ne_stack ? (uint32_t)ne_stack : 4096u;
            uint32_t hp  = ne_heap ? (uint32_t)ne_heap : 2048u;
            g_lheap_cur = (uint16_t)((alen + 15u) & ~15u);
            g_cmdline_off = g_lheap_cur;
            g_lheap_cur = (uint16_t)(g_lheap_cur + 16u); // 16 bytes for empty cmdline
            g_lheap_end = (uint16_t)(g_lheap_cur + hp);
            total_sz = (uint32_t)g_lheap_end + stk;
            if (total_sz > 0xFFFEu) total_sz = 0xFFFEu;
            dgroup_sp = (uint16_t)(total_sz & ~1u);
            g_dgroup_para = next_para;
        }
        uint32_t np = (total_sz + 15u) >> 4;
        if (np < 16u) np = 16u;
        if ((uint32_t)next_para + np >= 0xDF00u) {
            fprintf(stderr, "run_ne: out of 1MB RAM loading segment %u\n", (unsigned)s);
            return 2;
        }
        seg_para[s] = next_para;
        seg_foff[s] = foff;
        seg_flen[s] = flen;
        seg_sflags[s] = sfl;
        memset(&ram[LIN(next_para, 0)], 0, np << 4);
        if (flen > 0 && foff + flen <= n)
            memcpy(&ram[LIN(next_para, 0)], img + foff, flen);
        next_para = (uint16_t)(next_para + np);
    }
    g_gheap_cur = next_para;

    // Apply per-segment NE relocations
    for (uint16_t s = 1; s <= ne_cseg; s++) {
        if (!(seg_sflags[s] & 0x0100u) || seg_flen[s] == 0) continue;
        uint32_t roff = seg_foff[s] + seg_flen[s];
        if (roff + 2u > n) continue;
        uint16_t nrel = buf_r16(img + roff);
        roff += 2u;
        for (uint16_t r = 0; r < nrel && roff + 8u <= n; r++, roff += 8u) {
            uint8_t stype = img[roff + 0];
            uint8_t rfl   = img[roff + 1];
            uint16_t soff = buf_r16(img + roff + 2);
            uint16_t t1   = buf_r16(img + roff + 4);
            uint16_t t2   = buf_r16(img + roff + 6);
            uint8_t rtype = rfl & 0x03u;
            bool additive = (rfl & 0x04u) != 0;

            uint16_t val_seg = 0, val_off = 0;
            if (rtype == 0) { // INTERNALREF
                if (t1 < 1 || t1 > ne_cseg) {
                    fprintf(stderr, "run_ne: bad INTERNALREF seg %u\n", (unsigned)t1);
                    return 2;
                }
                val_seg = seg_para[t1];
                val_off = t2;
            } else if (rtype == 1) { // IMPORTORDINAL
                const char *mname = (t1 >= 1 && t1 <= ne_cmod) ? mod_names[t1] : "?";
                val_seg = API_SEG;
                val_off = intern_stub(mname, t2);
            } else {
                fprintf(stderr, "run_ne: unsupported reloc flags 0x%02X\n", (unsigned)rfl);
                return 2;
            }

            uint16_t cur = soff;
            for (int guard = 0; guard < 1024; guard++) {
                uint16_t next = additive ? 0xFFFFu : mem_r16(seg_para[s], cur);
                if (stype == 2) { // SELECTOR16
                    uint16_t nv = additive ? (uint16_t)(next + val_seg) : val_seg;
                    mem_w16(seg_para[s], cur, nv);
                } else if (stype == 3) { // POINTER32
                    mem_w16(seg_para[s], cur, val_off);
                    mem_w16(seg_para[s], (uint16_t)(cur + 2u), val_seg);
                } else if (stype == 5) { // OFFSET16
                    uint16_t nv = additive ? (uint16_t)(next + val_off) : val_off;
                    mem_w16(seg_para[s], cur, nv);
                } else {
                    fprintf(stderr, "run_ne: unsupported reloc src_type %u\n", (unsigned)stype);
                    return 2;
                }
                if (next == 0xFFFFu) break;
                cur = next;
            }
        }
    }

    // Initialize CPU & x87 FPU
    cpu8086_t c;
    x87_t fpu;
    if (fpu_mode == X87_MODE_8087) cpu8086_init(&c, rd, wr, NULL);
    else cpu80286_init(&c, rd, wr, NULL);
    x87_init(&fpu, fpu_mode);
    ram[0x21 * 4 + 0] = 0; ram[0x21 * 4 + 1] = 0;
    ram[0x21 * 4 + 2] = (uint8_t)(INT21_SEG & 0xFF);
    ram[0x21 * 4 + 3] = (uint8_t)(INT21_SEG >> 8);
    ram[LIN(INT21_SEG, 0)] = 0xCFu; // IRET

    if (ne_cs < 1 || ne_cs > ne_cseg) {
        fprintf(stderr, "run_ne: invalid entry CS=%u\n", (unsigned)ne_cs);
        return 2;
    }
    uint16_t init_ss = (ne_ss >= 1 && ne_ss <= ne_cseg) ? seg_para[ne_ss] : g_dgroup_para;
    uint16_t init_sp = ne_sp ? ne_sp : dgroup_sp;
    set_sreg(&c, CPU8086_DS, g_dgroup_para);
    set_sreg(&c, CPU8086_ES, g_dgroup_para);
    set_sreg(&c, CPU8086_SS, init_ss);
    c.regs[CPU8086_SP]  = init_sp;

    bool dll_stage_export = false;
    uint8_t exp_seg = 0;
    uint16_t exp_off = 0;
    if (call_export) {
        if (!lookup_ne_export(img, n, lfanew, call_export, &exp_seg, &exp_off) ||
            exp_seg < 1 || exp_seg > ne_cseg) {
            fprintf(stderr, "run_ne: export '%s' not found\n", call_export);
            return 2;
        }
    }

    if (is_dll) {
        // Call LibEntry first: DI=hModule, DS=DGROUP, CX=ne_heap, ES:SI=cmdline
        c.regs[CPU8086_DI] = 0x0002u;
        c.regs[CPU8086_CX] = ne_heap;
        c.regs[CPU8086_SI] = g_cmdline_off;
        push16(&c, API_SEG);
        push16(&c, DLL_RET_IP);
        set_sreg(&c, CPU8086_CS, seg_para[ne_cs]);
        c.ip = ne_ip;
    } else {
        set_sreg(&c, CPU8086_CS, seg_para[ne_cs]);
        c.ip = ne_ip;
    }

    for (unsigned long step = 0; step < 200000000UL; step++) {
        if (c.sregs[CPU8086_CS] == API_SEG) {
            if (c.ip == CB_RET_IP && g_in_cb) {
                g_in_cb = false;
                if (c.sregs[CPU8086_DS] != 0x0500u) {
                    fprintf(stderr, "run_ne: CALLBACK failed to restore caller DS (got 0x%04X, expected 0x0500)\n",
                            (unsigned)c.sregs[CPU8086_DS]);
                    return 3;
                }
                set_sreg(&c, CPU8086_DS, g_cb_saved_ds);
                set_sreg(&c, CPU8086_CS, g_cb_ret_cs);
                c.ip = g_cb_ret_ip;
                continue;
            }
            if (c.ip == DLL_RET_IP) {
                if (call_export && !dll_stage_export) {
                    if (c.regs[CPU8086_AX] == 0) {
                        fprintf(stderr, "run_ne: LibMain returned 0\n");
                        return 4;
                    }
                    dll_stage_export = true;
                    // Push args left-to-right (FAR PASCAL) and invoke exported function
                    for (int i = 0; i < n_call_args; i++) push16(&c, call_args[i]);
                    push16(&c, API_SEG);
                    push16(&c, DLL_RET_IP);
                    set_sreg(&c, CPU8086_CS, seg_para[exp_seg]);
                    c.ip = exp_off;
                    continue;
                }
                fflush(stdout);
                return c.regs[CPU8086_AX] & 0xFF;
            }
            int sid = (int)(c.ip / 4u);
            if (sid < 0 || sid >= g_nstubs) {
                fprintf(stderr, "run_ne: invalid API stub IP=0x%04X\n", (unsigned)c.ip);
                return 2;
            }
            if (!dispatch_api(&c, &g_stubs[sid], ne_stack)) return 2;
            continue;
        }
        if (c.sregs[CPU8086_CS] == INT21_SEG && c.ip == 0) {
            uint8_t ah = (uint8_t)(c.regs[CPU8086_AX] >> 8);
            uint16_t dx = c.regs[CPU8086_DX];
            uint32_t fl = LIN(c.sregs[CPU8086_SS], (uint16_t)(c.regs[CPU8086_SP] + 4u));
            switch (ah) {
            case 0x02: putchar(dx & 0xFF); break;
            case 0x4C: fflush(stdout); return c.regs[CPU8086_AX] & 0xFF;
            case 0x40: {
                uint16_t cx = c.regs[CPU8086_CX];
                for (uint16_t i = 0; i < cx; i++) putchar(ram[LIN(c.sregs[CPU8086_DS], (uint16_t)(dx + i))]);
                c.regs[CPU8086_AX] = cx;
                ram[fl] &= ~1u;
                break;
            }
            default: break;
            }
        }
        if (x87_try_step(&fpu, &c, ram)) {
            if (fpu.fault) {
                fprintf(stderr, "run_ne: x87 fault at %04X:%04X: %s\n",
                        (unsigned)c.sregs[CPU8086_CS], (unsigned)c.ip, fpu.fault_msg);
                return 125;
            }
            continue;
        }
        (void)cpu8086_step(&c);
        if (c.halted) break;
    }
    fprintf(stderr, "run_ne: timeout/halt at CS:IP=%04X:%04X\n",
            (unsigned)c.sregs[CPU8086_CS], (unsigned)c.ip);
    return 124;
}
