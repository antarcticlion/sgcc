#!/usr/bin/env python3
"""x86 16-bit Windows 3.x NE (.EXE / .DLL) comprehensive test suite.

Verifies NE binary structure, segment tables, import/export tables, relocations,
--disasm output, memory models (small/medium/compact/large), and (when --run-ne
is provided) executes compiled Win16 NE .EXE and .DLL binaries on the 8086 Win16
NE emulator (tests/hwtest/run_ne.c).
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile

NE_MODELS = ("small", "medium", "compact", "large")


def parse_ne(path):
    with open(path, "rb") as f:
        d = f.read()
    assert len(d) >= 192 and d[:2] == b"MZ", "missing MZ stub"
    e_lfarlc = struct.unpack_from("<H", d, 24)[0]
    assert e_lfarlc >= 0x40, f"e_lfarlc={e_lfarlc:#x} < 0x40"
    lfanew = struct.unpack_from("<I", d, 60)[0]
    assert lfanew + 64 <= len(d) and d[lfanew:lfanew + 2] == b"NE", "missing NE header"
    nh = d[lfanew:lfanew + 64]
    info = {
        "data": d,
        "lfanew": lfanew,
        "enttab": struct.unpack_from("<H", nh, 0x04)[0],
        "cbenttab": struct.unpack_from("<H", nh, 0x06)[0],
        "flags": struct.unpack_from("<H", nh, 0x0C)[0],
        "autodata": struct.unpack_from("<H", nh, 0x0E)[0],
        "heap": struct.unpack_from("<H", nh, 0x10)[0],
        "stack": struct.unpack_from("<H", nh, 0x12)[0],
        "ip": struct.unpack_from("<H", nh, 0x14)[0],
        "cs": struct.unpack_from("<H", nh, 0x16)[0],
        "sp": struct.unpack_from("<H", nh, 0x18)[0],
        "ss": struct.unpack_from("<H", nh, 0x1A)[0],
        "cseg": struct.unpack_from("<H", nh, 0x1C)[0],
        "cmod": struct.unpack_from("<H", nh, 0x1E)[0],
        "cbnrestab": struct.unpack_from("<H", nh, 0x20)[0],
        "segtab": struct.unpack_from("<H", nh, 0x22)[0],
        "rsrctab": struct.unpack_from("<H", nh, 0x24)[0],
        "restab": struct.unpack_from("<H", nh, 0x26)[0],
        "modtab": struct.unpack_from("<H", nh, 0x28)[0],
        "imptab": struct.unpack_from("<H", nh, 0x2A)[0],
        "nrestab": struct.unpack_from("<I", nh, 0x2C)[0],
        "align": struct.unpack_from("<H", nh, 0x32)[0],
        "exetyp": nh[0x36],
        "expver": struct.unpack_from("<H", nh, 0x3E)[0],
    }
    shift = info["align"] or 9
    # Parse imported module names
    mods = []
    for i in range(info["cmod"]):
        ioff = struct.unpack_from("<H", d, lfanew + info["modtab"] + i * 2)[0]
        p = lfanew + info["imptab"] + ioff
        ml = d[p]
        mods.append(d[p + 1:p + 1 + ml].decode("ascii"))
    info["mods"] = mods

    # Parse resident name table
    rp = lfanew + info["restab"]
    res_names = []
    while rp < len(d) and d[rp] != 0:
        nl = d[rp]
        nm = d[rp + 1:rp + 1 + nl].decode("ascii")
        ordv = struct.unpack_from("<H", d, rp + 1 + nl)[0]
        res_names.append((nm, ordv))
        rp += 1 + nl + 2
    info["res_names"] = res_names

    # Parse segments & relocation counts
    segs = []
    for s in range(info["cseg"]):
        sec, flen, sfl, alen = struct.unpack_from("<HHHH", d, lfanew + info["segtab"] + s * 8)
        foff = sec << shift
        nrel = 0
        if (sfl & 0x0100) and sec != 0:
            rf = flen if flen else 0x10000
            nrel = struct.unpack_from("<H", d, foff + rf)[0]
        segs.append({
            "sec": sec, "foff": foff, "flen": flen, "flags": sfl, "alen": alen,
            "is_data": bool(sfl & 1), "nrel": nrel,
        })
    info["segs"] = segs
    return info


MAIN_C = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

typedef struct { int a; long b; } Pair;
static int g_init = 42;
static int g_bss[8];

static int fn_add(int a, int b) { return a + b; }
static int fn_mul(int a, int b) { return a * b; }
static int (*g_ops[2])(int, int) = { fn_add, fn_mul };

static int WINAPI pas_sub(int a, int b, long c) {
    return (int)((long)(a - b) + c);
}

int main(void) {
    int ok = 1;
    DWORD ver = GetVersion();
    if ((ver & 0xFF) != 3) ok = 0;

    int bss_zero = 1;
    for (int i = 0; i < 8; i++) if (g_bss[i] != 0) bss_zero = 0;
    if (!bss_zero || g_init != 42) ok = 0;

    /* Test FAR PASCAL user function */
    int pv = pas_sub(100, 37, 1000L);
    if (pv != 1063) ok = 0;

    /* Indirect cdecl call */
    if (g_ops[0](12, 30) != 42 || g_ops[1](6, 7) != 42) ok = 0;

    /* Heap: GlobalAlloc/LocalAlloc via malloc/calloc/realloc/free */
    char *p = (char *)malloc(64);
    if (!p) ok = 0;
    else {
        strcpy(p, "Win16NE");
        p = (char *)realloc(p, 128);
        if (!p || strcmp(p, "Win16NE") != 0) ok = 0;
        free(p);
    }
    int *z = (int *)calloc(16, sizeof(int));
    if (!z) ok = 0;
    else {
        for (int i = 0; i < 16; i++) if (z[i] != 0) ok = 0;
        z[0] = 10; z[15] = 99;
        if ((&z[15] - &z[0]) != 15) ok = 0;
        if (!(&z[0] < &z[15])) ok = 0;
        free(z);
    }

    char buf[64];
    snprintf(buf, sizeof buf, "pv=%d ptr=%d", pv, (int)sizeof(void *));
    printf("NE:%s ok=%d\n", buf, ok);
    return ok ? 0 : 1;
}
'''

WIN16_GUI_C = r'''
#include <windows.h>
#include <string.h>

static int g_events = 0;
static const char *g_msg = "Hello from sgcc Win16 NE!";

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    switch (msg) {
    case WM_CREATE:
        g_events += 1;
        OutputDebugString("WM_CREATE");
        return 0;
    case WM_PAINT:
        g_events += 10;
        hdc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);
        SetBkMode(hdc, TRANSPARENT);
        TextOut(hdc, 10, 20, g_msg, (int)strlen(g_msg));
        EndPaint(hwnd, &ps);
        return 0;
    case WM_DESTROY:
        g_events += 100;
        PostQuitMessage(42);
        return 0;
    default:
        return DefWindowProc(hwnd, msg, wp, lp);
    }
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    HWND hwnd;
    MSG msg;
    (void)hPrev; (void)lpCmd;

    memset(&wc, 0, sizeof wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(0, IDI_APPLICATION);
    wc.hCursor = LoadCursor(0, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.lpszClassName = "SgccWin16Cls";

    if (!RegisterClass(&wc)) return 10;
    hwnd = CreateWindow("SgccWin16Cls", "SGCC Win16", WS_OVERLAPPEDWINDOW,
                        CW_USEDEFAULT, CW_USEDEFAULT, 320, 200,
                        0, 0, hInst, NULL);
    if (!hwnd) return 11;
    ShowWindow(hwnd, nShow);
    UpdateWindow(hwnd);

    while (GetMessage(&msg, 0, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    if (g_events == 111) {
        MessageBox(0, "All events ok", "SGCC", MB_OK);
    }
    return (g_events == 111 && msg.wParam == 42) ? 0 : 12;
}
'''

DLL_C = r'''
#include <windows.h>

static int g_base = 0;

int PASCAL LibMain(HINSTANCE hMod, WORD wDataSeg, WORD cbHeap, LPSTR lpCmd) {
    (void)hMod; (void)wDataSeg; (void)cbHeap; (void)lpCmd;
    g_base = 100;
    return 1;
}

int CALLBACK EXPORT AddScaled(int a, int b) {
    return g_base + a * 2 + b;
}

int CALLBACK EXPORT SubVal(int a, int b) {
    return a - b;
}
'''

MULTISEG_C = r'''
#include <stdio.h>

static int a1[180] = { 1, 2, 3 };
static int a2[180] = { 4, 5, 6 };
static int a3[180] = { 7, 8, 9 };
static int b1[180];
static int b2[180];

static int f1(int x) { return x + a1[0] + a1[2]; }
static int f2(int x) { return x + a2[0] + a2[2]; }
static int f3(int x) { return x + a3[0] + a3[2]; }
static int f4(int x) { return f1(x) + f2(x) + f3(x); }

int main(void) {
    b1[179] = 11;
    b2[179] = 22;
    int r = f4(10) + b1[179] + b2[179];
    printf("MULTI=%d\n", r);
    return (r == 93) ? 0 : 1;
}
'''

INDIRECT_PASCAL_C = r'''
#include <stdio.h>
#include <windows.h>

static int g_acc = 0;

static long CALLBACK cb_calc(HWND h, UINT m, WPARAM w, LPARAM l) {
    g_acc += (int)h + (int)m;
    return (long)w * 10L + l;
}

int main(void) {
    WNDPROC fp = cb_calc;
    long r1 = fp(3, 5, 7, 100L);
    long r2 = (*fp)(10, 20, 4, 2L);
    printf("IND=%ld,%ld,%d\n", r1, r2, g_acc);
    return (r1 == 170L && r2 == 42L && g_acc == 38) ? 0 : 1;
}
'''


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sgcc", required=True)
    ap.add_argument("--run-ne", default=None)
    args = ap.parse_args()

    passed = 0
    failed = 0

    def check(cond, msg):
        nonlocal passed, failed
        if cond:
            passed += 1
        else:
            failed += 1
            print(f"FAIL: {msg}", file=sys.stderr)

    def compile_c(src, out, extra=(), env=None):
        with tempfile.NamedTemporaryFile("w", suffix=".c", delete=False) as tf:
            tf.write(src)
            cpath = tf.name
        try:
            cmd = [args.sgcc, "--target=x86-ne", *extra, cpath, "-o", out]
            r = subprocess.run(cmd, capture_output=True, text=True, env=env)
            return r
        finally:
            os.unlink(cpath)

    with tempfile.TemporaryDirectory() as tmp:
        # 1. Test all 4 supported NE memory models + macros + structural NE checks + execution
        for model in NE_MODELS:
            out = os.path.join(tmp, f"main_{model}.exe")
            r = compile_c(MAIN_C, out, extra=(f"--model={model}",))
            check(r.returncode == 0, f"compile main ({model}): {r.stderr}")
            if r.returncode != 0:
                continue
            ne = parse_ne(out)
            check(ne["exetyp"] == 2 and ne["expver"] == 0x0300, f"{model}: Win 3.00 NE header")
            check((ne["flags"] & 0x8000) == 0, f"{model}: EXE flag (not DLL)")
            check("KERNEL" in ne["mods"] and "USER" in ne["mods"],
                  f"{model}: imports KERNEL & USER (got {ne['mods']})")
            check(ne["autodata"] >= 2 and ne["segs"][ne["autodata"] - 1]["is_data"],
                  f"{model}: valid DGROUP autodata={ne['autodata']}")

            # --disasm test
            dr = subprocess.run([args.sgcc, "--disasm", out], capture_output=True, text=True)
            check(dr.returncode == 0 and "Win16 NE .EXE disassembly" in dr.stdout,
                  f"{model}: --disasm output")

            if args.run_ne:
                rr = subprocess.run([args.run_ne, out], capture_output=True, text=True)
                exp_ptr = 4 if model in ("compact", "large") else 2
                exp_line = f"NE:pv=1063 ptr={exp_ptr} ok=1"
                check(rr.returncode == 0 and exp_line in rr.stdout,
                      f"{model}: run_ne rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # 2. Test target aliases (win16, ne) and rejection of tiny/huge
        for alias in ("win16", "ne", "win31"):
            out = os.path.join(tmp, f"alias_{alias}.exe")
            with tempfile.NamedTemporaryFile("w", suffix=".c", delete=False) as tf:
                tf.write("int main(void){ return 0; }\n")
                cp = tf.name
            r = subprocess.run([args.sgcc, f"--target={alias}", cp, "-o", out],
                               capture_output=True, text=True)
            os.unlink(cp)
            check(r.returncode == 0 and os.path.exists(out), f"alias --target={alias}: {r.stderr}")

        for bad_m in ("tiny", "huge"):
            out = os.path.join(tmp, f"bad_{bad_m}.exe")
            r = compile_c("int main(void){return 0;}\n", out, extra=(f"--model={bad_m}",))
            check(r.returncode != 0, f"reject --model={bad_m} for x86-ne")

        # 3. Full Win16 GUI app (WinMain + WndProc CALLBACK + RegisterClass/CreateWindow/MessageLoop/TextOut/MessageBox)
        for model in ("large", "compact"):
            out = os.path.join(tmp, f"gui_{model}.exe")
            r = compile_c(WIN16_GUI_C, out, extra=(f"--model={model}",))
            check(r.returncode == 0, f"compile Win16 GUI ({model}): {r.stderr}")
            if r.returncode != 0:
                continue
            ne = parse_ne(out)
            check({"KERNEL", "USER", "GDI"}.issubset(set(ne["mods"])),
                  f"GUI ({model}): imports KERNEL/USER/GDI (got {ne['mods']})")
            exp_names = [nm for nm, ordv in ne["res_names"] if ordv != 0]
            check("WNDPROC" in exp_names, f"GUI ({model}): WNDPROC exported in Resident Name Table ({exp_names})")
            if args.run_ne:
                rr = subprocess.run([args.run_ne, out], capture_output=True, text=True)
                check(rr.returncode == 0, f"GUI ({model}) run_ne rc={rr.returncode} err={rr.stderr!r}")
                check("[WND] create SgccWin16Cls \"SGCC Win16\"" in rr.stdout,
                      f"GUI ({model}): CreateWindow logged ({rr.stdout!r})")
                check("[DBG] WM_CREATE" in rr.stdout, f"GUI ({model}): WM_CREATE callback ran")
                check("[TEXT] (10,20) Hello from sgcc Win16 NE!" in rr.stdout,
                      f"GUI ({model}): WM_PAINT TextOut ran ({rr.stdout!r})")
                check("[MB] SGCC: All events ok" in rr.stdout,
                      f"GUI ({model}): MessageBox ran after loop ({rr.stdout!r})")

        # 4. Win16 DLL test (LibMain + exported CALLBACK functions + auto WEP)
        dll_out = os.path.join(tmp, "mylib.dll")
        r = compile_c(DLL_C, dll_out)
        check(r.returncode == 0, f"compile Win16 DLL: {r.stderr}")
        if r.returncode == 0:
            ne = parse_ne(dll_out)
            check((ne["flags"] & 0x8000) != 0, f"DLL: LIBRARY flag set ({ne['flags']:#x})")
            exp_names = [nm for nm, ordv in ne["res_names"] if ordv != 0]
            check("ADDSCALED" in exp_names and "SUBVAL" in exp_names and "WEP" in exp_names,
                  f"DLL exports: {exp_names}")
            dr = subprocess.run([args.sgcc, "--disasm", dll_out], capture_output=True, text=True)
            check(dr.returncode == 0 and "Win16 NE .DLL disassembly" in dr.stdout,
                  "DLL: --disasm identifies .DLL")
            if args.run_ne:
                rr1 = subprocess.run([args.run_ne, dll_out, "--call", "AddScaled", "15", "7"],
                                     capture_output=True, text=True)
                # g_base(100) + 15*2 + 7 = 137
                check(rr1.returncode == 137, f"DLL AddScaled(15,7) -> {rr1.returncode} (err={rr1.stderr!r})")
                rr2 = subprocess.run([args.run_ne, dll_out, "--call", "SubVal", "90", "33"],
                                     capture_output=True, text=True)
                check(rr2.returncode == 57, f"DLL SubVal(90,33) -> {rr2.returncode} (err={rr2.stderr!r})")
                rr3 = subprocess.run([args.run_ne, dll_out, "--call", "WEP", "0"],
                                     capture_output=True, text=True)
                check(rr3.returncode == 1, f"DLL auto WEP(0) -> {rr3.returncode} (err={rr3.stderr!r})")

        # 5. Multi-segment CODE & DATA NE test (forced segment splits)
        ms_out = os.path.join(tmp, "multiseg.exe")
        env = os.environ.copy()
        env["SGCC_X86_CSEG_LIMIT"] = "128"
        env["SGCC_X86_DSEG_LIMIT"] = "256"
        r = compile_c(MULTISEG_C, ms_out, env=env)
        check(r.returncode == 0, f"compile multiseg NE: {r.stderr}")
        if r.returncode == 0:
            ne = parse_ne(ms_out)
            n_code = sum(1 for s in ne["segs"] if not s["is_data"])
            n_data = sum(1 for s in ne["segs"] if s["is_data"])
            check(n_code >= 2 and n_data >= 3,
                  f"multiseg NE has >=2 CODE ({n_code}) and >=3 DATA ({n_data}) segments")
            if args.run_ne:
                rr = subprocess.run([args.run_ne, ms_out], capture_output=True, text=True)
                check(rr.returncode == 0 and "MULTI=93" in rr.stdout,
                      f"multiseg run_ne rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # 6. Indirect FAR PASCAL / CALLBACK pointer call & stack balance check
        ind_out = os.path.join(tmp, "ind_pascal.exe")
        r = compile_c(INDIRECT_PASCAL_C, ind_out)
        check(r.returncode == 0, f"compile indirect CALLBACK: {r.stderr}")
        if r.returncode == 0 and args.run_ne:
            rr = subprocess.run([args.run_ne, ind_out], capture_output=True, text=True)
            check(rr.returncode == 0 and "IND=170,42,38" in rr.stdout,
                  f"indirect CALLBACK run_ne rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # 7. --cpu=286 & --fpu=287 compile check for x86-ne + --list-targets check
        fpu_out = os.path.join(tmp, "fpu_ne.exe")
        r = compile_c("double f(double a, double b){return a*b+1.5;} int main(void){return (int)f(2.0, 3.0);}\n",
                      fpu_out, extra=("--cpu=286", "--fpu=287"))
        check(r.returncode == 0 and os.path.exists(fpu_out), f"compile x86-ne 286/287: {r.stderr}")
        lr = subprocess.run([args.sgcc, "--list-targets"], capture_output=True, text=True)
        check(lr.returncode == 0 and "x86-ne" in lr.stdout, "--list-targets lists x86-ne")

    print(f"test_sgcc_x86_ne: {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
