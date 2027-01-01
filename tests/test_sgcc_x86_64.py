#!/usr/bin/env python3
"""sgcc の x86-64 バックエンドの確認。
  - ターゲットの一覧・別名・定義済みマクロ・--cpu
  - ELF64（直接の出力、.o とリンク、gcc の .o との相互リンク）
  - Windows PE32+（.EXE / .DLL / 窓のあるプログラム）。--run-pe64 でローダを渡すと実行まで見る
  - SSE2 から SSE4.2 / AES までの SIMD と、世代ごとの可否
  - 3DNow! / SSE4a（run_pe64 の模擬で実行）
  - 逆アセンブラ
"""
import argparse
import os
import platform
import shutil
import subprocess
import sys
import tempfile

from x86_simd_src import EXPECT, SIMD_C

PASSED = 0
FAILED = 0
OPTS = ("-O0", "-O1", "-Os")
TARGETS = ("x86-64", "athlon64", "k10", "bobcat", "bdver1", "nocona", "core2", "penryn", "nehalem", "westmere", "x86-64-v2")


def run_cmd(cmd, cwd=None, timeout=60):
    return subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=timeout)


def check(name, cond, detail=""):
    global PASSED, FAILED
    if cond:
        PASSED += 1
        print(f"  [PASS] {name}")
    else:
        FAILED += 1
        print(f"  [FAIL] {name}: {detail}")


# LP64（Linux）でも LLP64（Windows）でも同じ出力になるように、幅の決まった型だけを使う
CORE_C = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <setjmp.h>
#include <math.h>
#include <errno.h>
typedef long long i64; typedef unsigned long long u64;
typedef struct { i64 a; double b; } Mix;
typedef struct { float x, y, z; } Vec;
typedef struct { char c[24]; } Big;
typedef struct { unsigned lo : 5; signed mid : 7; u64 hi : 40; } Bits;
static Mix mk_mix(i64 a, double b) { Mix m; m.a = a * 2; m.b = b / 2; return m; }
static Vec scale(Vec v, float k) { v.x *= k; v.y *= k; v.z *= k; return v; }
static Big mk_big(const char *s, Big old) { Big b = old; strcpy(b.c, s); old.c[0] = '?'; return b; }
static double many(int a, double b, i64 c, float d, char e, double f, short g, double h, unsigned i, double j, i64 k, Mix m) {
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + j * 10 + k * 11 + m.a * 12 + m.b * 13;
}
static double vsum(int n, ...) {
    va_list ap, aq; double s = 0;
    va_start(ap, n); va_copy(aq, ap);
    for (int i = 0; i < n; i++) s += (i & 1) ? va_arg(ap, double) : (double)va_arg(ap, int);
    for (int i = 0; i < n; i++) s += (i & 1) ? va_arg(aq, double) * 100 : (double)va_arg(aq, int) * 100;
    va_end(ap); va_end(aq);
    return s;
}
static int cmp(const void *a, const void *b) { const int x = *(const int *)a, y = *(const int *)b; return (x > y) - (x < y); }
static jmp_buf jb;
static int deep(int n) { if (n == 0) longjmp(jb, 42); return deep(n - 1) + 1; }
static i64 gcounter = 5; static const char *const names[] = {"zero", "one", "two"};
int main(void) {
    volatile i64 a = -1234567890123LL, b = 9876543; volatile u64 u = 0xFEDCBA9876543210ULL; volatile int sh = 13;
    printf("%lld %lld %lld %llu %llu\n", a * b, a / b, a % b, u / 1000003u, u % 1000003u);
    printf("%llx %llx %llx %lld\n", u << sh, u >> sh, (u << 40) ^ (u >> 24), a >> sh);
    printf("%d %d %u %d\n", (int)a, (short)b, (unsigned)u, (signed char)(u >> 4));
    volatile double d = 2.5e10; volatile float f = -3.75f;
    printf("%lld %d %llu %.3f %.6g\n", (i64)d, (int)f, (u64)(d * 7e8), (double)u / 3.0, (double)(float)(d / f));
    printf("%.10f %.10f %.6f %.6f %.3f\n", sqrt(2.0), sin(1.0), pow(1.5, 7.0), exp(-1.25), fmod(-17.5, 4.0));
    printf("%.1f %.1f %.1f %.1f %d %d\n", floor(-2.5), ceil(-2.5), trunc(2.7), fabs(-9.5), isnan(0.0 / (d - d)) != 0, isinf(d / (d - d)) != 0);
    Mix m = mk_mix(21, 5.0); Vec v = {1, 2, 3}; v = scale(v, 1.5f); Big g0 = {"old"}, g1 = mk_big("struct by value", g0);
    printf("%lld %.2f %.1f %.1f %.1f %s %s\n", m.a, m.b, v.x, v.y, v.z, g0.c, g1.c);
    printf("%.3f %.3f\n", many(1, 2.5, -3, 4.5f, 'A', 6.25, -7, 8.5, 9u, 10.125, 11, m), vsum(6, 1, 2.5, 3, 4.5, 5, 6.5));
    Bits bf; bf.lo = 77; bf.mid = -33; bf.hi = 0xABCDEF0123456ULL; bf.hi++; bf.mid += 5;
    printf("%u %d %llx\n", bf.lo, bf.mid, (u64)bf.hi);
    int r = setjmp(jb); if (r == 0) r = deep(50); printf("jmp %d\n", r);
    int arr[9] = {5, -3, 99, 0, 12, 7, -44, 8, 1}; qsort(arr, 9, sizeof arr[0], cmp);
    for (int i = 0; i < 9; i++) printf("%d%c", arr[i], i == 8 ? '\n' : ' ');
    char *p = malloc(100000), *q = calloc(10, 10); memset(p, 'x', 99999); p[99999] = 0; q = realloc(q, 500);
    printf("%d %d %s\n", (int)strlen(p), q[50], strstr("hello world", "wor")); free(p); free(q);
    char buf[128]; int n = snprintf(buf, sizeof buf, "%-8s|%08.3f|%+5d|%#x|%5.2e|%c|%lld", names[2], -3.14159, 42, 255, 12345.678, 'Z', gcounter++);
    printf("%d [%s] %lld\n", n, buf, gcounter);
    int x1 = 0; double x2 = 0; char w[16]; n = sscanf("  -77 3.5e2 token", "%d %lf %15s", &x1, &x2, w); printf("%d %d %.1f %s\n", n, x1, x2, w);
    printf("%lld %llu %.5f %d\n", strtoll("-9000000000", NULL, 10), strtoull("ffffffffffffffff", NULL, 16), strtod("1.25e-3", NULL), atoi("123abc"));
    u64 h = 14695981039346656037ULL; for (int i = 0; i < 1000; i++) { h ^= (u64)(i * 31 & 255); h *= 1099511628211ULL; h = (h << 7) | (h >> 57); }
    switch ((int)(h & 7)) { case 0: case 1: printf("low "); break; case 2: case 3: case 4: printf("mid "); break; default: printf("high "); }
    printf("%016llx\n", h);
    errno = 0; printf("%d %d\n", fopen("/nonexistent/zz", "r") == NULL, errno == ENOENT);
    return 37;
}
"""
# gcc 11 -O0 の出力
CORE_OUT = """\
6253481220490466827 -125000 -15123 18364703450382 713574
97530eca86420000 7f6e5d4c3b2a1 543210fedcba9876 -150704089
-1912276171 -19393 1985229328 33
25000000000 -3 17500000000000000000 6121586181497688064.000 -6.66667e+09
1.4142135624 0.8414709848 17.085938 0.286505 -1.500
-3.0 -2.0 2.0 9.5 1 1
42 2.50 1.5 3.0 4.5 old struct by value
1236.250 2272.500
13 -28 def0123457
jmp 42
-44 -3 0 1 5 7 8 12 99
99999 0 world
41 [two     |-003.142|  +42|0xff|1.23e+04|Z|5] 6
3 -77 350.0 token
-9000000000 18446744073709551615 0.00125 123
high ebb9fd13080d9ebd
1 0
"""

LIB_C = r"""
#include <stdarg.h>
#include <string.h>
typedef struct { long long a; double b; } S1; typedef struct { char c[24]; } S2; typedef struct { float x, y; int z; } S3;
int shared = 1234; const char *names[] = {"one", "two"}; extern int mainvar; static int zero[10];
long long add8(long long a, long long b, long long c, long long d, long long e, long long f, long long g, long long h) {
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h; }
double mix(int a, double b, float c, long long d) { return a + b * 10 + c * 100 + d * 1000; }
S1 mk1(long long a, double b) { S1 s; s.a = a * 2; s.b = b * 2; return s; }
S2 mk2(const char *p) { S2 s; memset(&s, 0, sizeof s); strcpy(s.c, p); return s; }
S3 mk3(float x, float y, int z) { S3 s; s.x = x; s.y = y; s.z = z; return s; }
long long use(S1 a, S2 b, S3 c, long long d) { return a.a + (long long)a.b + b.c[0] + (long long)c.x + (long long)c.y + c.z + d + zero[3]; }
int vsum(int n, ...) { va_list ap; int s = 0; va_start(ap, n); while (n--) s += va_arg(ap, int); va_end(ap); return s; }
int getmv(void) { return mainvar; }
int cb(int (*f)(int), int x) { return f(x); }
"""
MAIN_C = r"""
#include <stdio.h>
#include <string.h>
typedef struct { long long a; double b; } S1; typedef struct { char c[24]; } S2; typedef struct { float x, y; int z; } S3;
extern long long add8(long long, long long, long long, long long, long long, long long, long long, long long);
extern double mix(int, double, float, long long); extern S1 mk1(long long, double); extern S2 mk2(const char *); extern S3 mk3(float, float, int);
extern long long use(S1, S2, S3, long long); extern int vsum(int n, ...); extern int shared; extern const char *names[];
int mainvar = 77; extern int getmv(void); extern int cb(int (*f)(int), int);
static int tw(int x) { return x * 2; }
int main(void) {
    S1 a = mk1(5, 2.5); S2 b = mk2("hello"); S3 c = mk3(1.5f, 2.5f, 9);
    printf("%lld %.3f %lld %.2f %s %.1f %.1f %d\n", add8(1, 2, 3, 4, 5, 6, 7, 8), mix(1, 2.0, 3.0f, 4), a.a, a.b, b.c, c.x, c.y, c.z);
    printf("%lld %d %d %s %s %d %d\n", use(a, b, c, 100), vsum(7, 1, 2, 3, 4, 5, 6, 7), shared, names[0], names[1], getmv(), cb(tw, 21));
    return 0;
}
"""
LINK_OUT = "204 4321.000 10 5.00 hello 1.5 2.5 9\n231 28 1234 one two 77 42\n"

DLL_C = r"""
#include <windows.h>
static int inited;
typedef struct { long long x, y, z; } BIG; typedef struct { int a, b; } SM8;
__attribute__((dllexport)) int addmul(int a, int b, double c, long long d, int e, float f) {
    return a + b * 2 + (int)c * 3 + (int)d * 4 + e * 5 + (int)f * 6 + inited; }
__attribute__((dllexport)) BIG mkbig(long long a, BIG q) { BIG r; r.x = a; r.y = q.x + 1; r.z = q.z; q.x = 99; return r; }
__attribute__((dllexport)) SM8 mk8(SM8 a) { a.a++; a.b *= 2; return a; }
BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID p) { if (r == 1) inited = 1000; return TRUE; }
"""
USE_DLL_C = r"""
#include <stdio.h>
#include <windows.h>
typedef struct { long long x, y, z; } BIG; typedef struct { int a, b; } SM8;
__attribute__((win32_import("d.dll", "addmul"))) int addmul(int, int, double, long long, int, float);
__attribute__((win32_import("d.dll", "mkbig"))) BIG mkbig(long long, BIG);
__attribute__((win32_import("d.dll", "mk8"))) SM8 mk8(SM8);
int main(int argc, char **argv) {
    BIG b = {1, 2, 3}; BIG c = mkbig(7, b); SM8 s = {4, 5}; s = mk8(s);
    printf("%d %lld %lld %lld %lld %d %d argc=%d %s\n", addmul(1, 2, 3.5, 4, 5, 6.5f), c.x, c.y, c.z, b.x, s.a, s.b, argc, argc > 2 ? argv[2] : "-");
    return 3;
}
"""
WIN_C = r"""
#include <windows.h>
#include <stdio.h>
LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: printf("create\n"); return 0;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); TextOutA(dc, 10, 20, "Hello64", 7); EndPaint(h, &ps); return 0; }
    case WM_DESTROY: PostQuitMessage(9); return 0;
    }
    return DefWindowProcA(h, m, w, l);
}
int WINAPI WinMain(HINSTANCE hi, HINSTANCE p, LPSTR cmd, int show) {
    WNDCLASSA wc; MSG m; memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = WndProc; wc.hInstance = hi; wc.lpszClassName = "C64"; wc.hCursor = LoadCursorA(0, IDC_ARROW);
    printf("%d %d %d\n", (int)sizeof wc, (int)sizeof m, (int)sizeof(PAINTSTRUCT));
    RegisterClassA(&wc);
    HWND h = CreateWindowExA(0, "C64", "T", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 320, 200, 0, 0, hi, 0);
    ShowWindow(h, show); UpdateWindow(h);
    while (GetMessageA(&m, 0, 0, 0)) { TranslateMessage(&m); DispatchMessageA(&m); }
    return (int)m.wParam;
}
"""
# 3DNow! と SSE4a は今の CPU にないので、結果をプログラムの中で照合する
AMD_C = r"""
#include <stdio.h>
#include <string.h>
#include <x86intrin.h>
static int bad;
static void ck(const char *n, int ok) { if (!ok) { printf("NG %s\n", n); bad++; } }
static __m64 F2(float a, float b) { __m64 m; float *p = (float *)&m; p[0] = a; p[1] = b; return m; }
static int eq(__m64 m, float a, float b) { float *p = (float *)&m; return p[0] == a && p[1] == b; }
static int eqi(__m64 m, int a, int b) { int *p = (int *)&m; return p[0] == a && p[1] == b; }
int main(void) {
    __m64 a = F2(1.5f, -2.0f), b = F2(4.0f, 8.0f);
    ck("pfadd", eq(_m_pfadd(a, b), 5.5f, 6.0f)); ck("pfsub", eq(_m_pfsub(a, b), -2.5f, -10.0f)); ck("pfsubr", eq(_m_pfsubr(a, b), 2.5f, 10.0f));
    ck("pfmul", eq(_m_pfmul(a, b), 6.0f, -16.0f)); ck("pfacc", eq(_m_pfacc(a, b), -0.5f, 12.0f)); ck("pfmin", eq(_m_pfmin(a, b), 1.5f, -2.0f));
    ck("pfmax", eq(_m_pfmax(a, b), 4.0f, 8.0f)); ck("pf2id", eqi(_m_pf2id(a), 1, -2)); ck("pi2fd", eq(_m_pi2fd(_mm_set_pi32(-3, 7)), 7.0f, -3.0f));
    ck("pfcmpgt", eqi(_m_pfcmpgt(b, a), -1, -1)); ck("pfcmpeq", eqi(_m_pfcmpeq(a, b), 0, 0)); ck("pfrcp", eq(_m_pfrcp(b), 0.25f, 0.25f));
    ck("pfnacc", eq(_m_pfnacc(a, b), 3.5f, -4.0f)); ck("pfpnacc", eq(_m_pfpnacc(a, b), 3.5f, 12.0f)); ck("pswapd", eq(_m_pswapd(a), -2.0f, 1.5f));
    ck("pavgusb", _m_pavgusb(0x0102030405060708LL, 0x0304050607080910LL) == 0x020304050607080CLL);
    _m_femms();
#ifdef __SSE4A__
    __m128i x = _mm_set_epi64x(-1, 0x123456789ABCDEF0LL), y = _mm_set_epi64x(0x0810, 0xFFLL); long long q[2];
    _mm_storeu_si128((__m128i *)q, _mm_extracti_si64(x, 16, 8)); ck("extrq imm", q[0] == 0xBCDE);
    _mm_storeu_si128((__m128i *)q, _mm_extract_si64(x, _mm_set_epi64x(0, 0x0414))); ck("extrq", q[0] == 0xBCDEF);
    _mm_storeu_si128((__m128i *)q, _mm_inserti_si64(x, y, 8, 16)); ck("insertq imm", q[0] == 0x123456789AFFDEF0LL);
    _mm_storeu_si128((__m128i *)q, _mm_insert_si64(x, y)); ck("insertq", q[0] == 0x123456789A00FFF0LL);
    printf("sse4a\n");
#endif
    printf("bad %d\n", bad);
    return bad;
}
"""
MISC_C = r"""
#include <stdio.h>
#include <x86intrin.h>
int main(void) {
    static long long m[4] __attribute__((aligned(16))) = {1, 2, 3, 4}; long long c[2] = {1, 2};
    int a = _InterlockedCompareExchange128(m, 20, 10, c); c[0] = 5; int b = _InterlockedCompareExchange128(m, 7, 8, c);
    printf("%d %d %lld %lld %lld %d\n", a, b, m[0], m[1], c[0], _popcnt32(255) + (int)_popcnt64(-1LL));
    return 0;
}
"""

MACROS = ("__x86_64__", "__SSE2__", "__SSE3__", "__SSSE3__", "__SSE4A__", "__SSE4_1__", "__SSE4_2__", "__POPCNT__", "__LZCNT__",
          "__AES__", "__PCLMUL__", "__3dNOW__", "__GCC_HAVE_SYNC_COMPARE_AND_SWAP_16")
BASE = "x86_64 SSE2"
FEATS = {  # ターゲット → 立つはずの機能（__ を除いた名前）
    "x86-64": BASE, "athlon64": BASE + " 3dNOW", "k10": BASE + " 3dNOW SSE3 SSE4A POPCNT LZCNT CX16",
    "bobcat": BASE + " SSE3 SSSE3 SSE4A POPCNT LZCNT CX16",
    "bdver1": BASE + " SSE3 SSSE3 SSE4A SSE4_1 SSE4_2 POPCNT LZCNT AES PCLMUL CX16",
    "nocona": BASE + " SSE3 CX16", "core2": BASE + " SSE3 SSSE3 CX16", "penryn": BASE + " SSE3 SSSE3 SSE4_1 CX16",
    "nehalem": BASE + " SSE3 SSSE3 SSE4_1 SSE4_2 POPCNT CX16", "westmere": BASE + " SSE3 SSSE3 SSE4_1 SSE4_2 POPCNT AES PCLMUL CX16",
    "x86-64-v2": BASE + " SSE3 SSSE3 SSE4_1 SSE4_2 POPCNT CX16",
}
ALIASES = {"amd64": "x86-64", "k8": "athlon64", "opteron": "athlon64", "phenom": "k10", "barcelona": "k10", "btver1": "bobcat", "bulldozer": "bdver1",
           "em64t": "nocona", "conroe": "core2", "wolfdale": "penryn", "corei7": "nehalem", "clarkdale": "westmere"}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sgcc", default="build/sgcc")
    ap.add_argument("--run-pe64", default=None, help="tests/hwtest/run_pe64.c を gcc で作ったもの")
    args = ap.parse_args()
    sgcc = os.path.abspath(args.sgcc)
    pe64 = os.path.abspath(args.run_pe64) if args.run_pe64 else None
    native = platform.system() == "Linux" and platform.machine() == "x86_64"
    flags = set()
    if native:
        with open("/proc/cpuinfo") as f:
            flags = set(next((ln for ln in f if ln.startswith("flags")), "").split())
    gcc = shutil.which("gcc") if native else None

    with tempfile.TemporaryDirectory(prefix="sgcc_x64_") as td:
        def write(name, text):
            p = os.path.join(td, name)
            with open(p, "w") as f:
                f.write(text)
            return p

        def cc(name, text, out, target, *extra):
            return run_cmd([sgcc, f"--target={target}", *extra, "-o", os.path.join(td, out), write(name, text)], cwd=td)

        def expect_run(name, r, cmd, want, rc=0, really=True):
            """翻訳の結果 r がよければ実行して、出力と終了コードを見る"""
            ok, det = r.returncode == 0, r.stdout + r.stderr
            if ok and really:
                rr = run_cmd(cmd, cwd=td)
                ok = rr.stdout == want and rr.returncode == rc
                det = f"rc={rr.returncode} out={rr.stdout[-400:]!r} err={rr.stderr[-200:]!r}"
            check(name, ok, det)

        def reject(name, target, text, *extra, want=""):
            r = cc("rej.c", text, "rej.out", target, *extra)
            check(name, r.returncode != 0 and "error" in r.stderr and want in r.stderr, r.stderr)

        def disasm(path):
            r = run_cmd([sgcc, "--disasm", os.path.join(td, path)])
            return r.stdout if r.returncode == 0 else ""

        print("=== 1. ターゲットとマクロ ===")
        r = run_cmd([sgcc, "--list-targets"])
        names = {ln.split()[0] for ln in r.stdout.splitlines() if ln.strip()}
        want = {t + e for t in TARGETS for e in ("", "-pe")}
        check("--list-targets に 22 のターゲットがある", want <= names, f"missing {want - names}")
        src = write("mac.c", "".join(f"#ifdef {m}\nint has{m};\n#endif\n" for m in MACROS) + "int lsz = sizeof(long);\n#ifdef _WIN64\nint w64;\n#endif\n")

        def macros(t, *extra):
            r = run_cmd([sgcc, f"--target={t}", *extra, "-E", src])
            return {m for m in MACROS if f"int has{m};" in r.stdout} if r.returncode == 0 else r.stderr

        def macset(t):
            return {"__GCC_HAVE_SYNC_COMPARE_AND_SWAP_16" if f == "CX16" else f"__{f}__" for f in FEATS[t].split()}
        for t in TARGETS:
            check(f"{t}: 機能のマクロ", macros(t) == macset(t), f"got {macros(t)}")
        for a, t in ALIASES.items():
            check(f"{a} は {t} の別名（-pe も）", macros(a) == macset(t) and macros(a + "-pe") == macset(t), str(macros(a)))
        check("--cpu で世代を選ぶ", macros("x86-64", "--cpu=penryn") == macset("penryn"))
        check("--cpu=athlon64-sse3", macros("athlon64", "--cpu=athlon64-sse3") == macset("athlon64") | {"__SSE3__"} or
              macros("athlon64", "--cpu=athlon64-sse3") == macset("athlon64") | {"__SSE3__", "__GCC_HAVE_SYNC_COMPARE_AND_SWAP_16"})
        check("_WIN64 は -pe だけ", "int w64;" in run_cmd([sgcc, "--target=k8-pe", "-E", src]).stdout and
              "int w64;" not in run_cmd([sgcc, "--target=k8", "-E", src]).stdout)
        ok_main = "int main(void){return 0;}\n"
        reject("知らない --cpu は誤り", "x86-64", ok_main, "--cpu=foo", want="foo")

        print("=== 2. ELF64 ===")
        for o in OPTS:
            r = cc("core.c", CORE_C, "core", "athlon64", o)
            expect_run(f"C99 の総合確認 {o}", r, [os.path.join(td, "core")], CORE_OUT, 37, native)
        r = cc("args.c", "#include <stdio.h>\n#include <stdlib.h>\nint main(int c, char **v){ printf(\"%d %s %d %d\\n\", c, v[c-1], "
               "(int)sizeof(long), (int)sizeof(void *)); exit(c); }\n", "args", "x86-64")
        expect_run("main の引数と LP64", r, [os.path.join(td, "args"), "a b", "終"], "3 終 8 8\n", 3, native)

        print("=== 3. .o とリンク ===")
        for o in OPTS:
            ra, rb = cc("m.c", MAIN_C, "m.o", "athlon64", "-c", o), cc("l.c", LIB_C, "l.o", "athlon64", "-c", o)
            r = run_cmd([sgcc, "-o", os.path.join(td, "ml"), os.path.join(td, "m.o"), os.path.join(td, "l.o")])
            r.stderr = ra.stderr + rb.stderr + r.stderr
            expect_run(f"2 つの .o（ターゲットは ELF から）{o}", r, [os.path.join(td, "ml")], LINK_OUT, 0, native)
        if gcc:
            for nm, gopt in (("既定", []), ("-fno-pic", ["-fno-pic"]), ("-fno-plt", ["-fPIC", "-fno-plt"])):
                for who, sf, gf in (("main=sgcc lib=gcc", "m.o", "l.c"), ("main=gcc lib=sgcc", "l.o", "m.c")):
                    g = run_cmd([gcc, "-O1", "-U_FORTIFY_SOURCE", "-fno-stack-protector", *gopt, "-c", os.path.join(td, gf), "-o", os.path.join(td, "g.o")])
                    r = run_cmd([sgcc, "-o", os.path.join(td, "mix"), os.path.join(td, sf), os.path.join(td, "g.o")])
                    r.stderr = g.stderr + r.stderr
                    expect_run(f"gcc の .o と相互リンク（{nm}、{who}）", r, [os.path.join(td, "mix")], LINK_OUT)
        else:
            print("  [SKIP] gcc がないので相互リンクは省く")
        reject("リンカスクリプトは未対応と報告", "x86-64", ok_main, "-T", write("s.ld", "SECTIONS { .text 0x1000 : { *(.text) } }\n"))
        reject("--fmt=flat は未対応と報告", "x86-64", ok_main, "--fmt=flat")

        print("=== 4. Windows PE32+ ===")
        loader = [pe64] if pe64 else []
        for o in OPTS:
            r = cc("core.c", CORE_C, "core.exe", "athlon64-pe", o)
            for opt in ([], ["--rebase"]):
                expect_run(f"C99 の総合確認 {o} {' '.join(opt)}", r, loader + opt + [os.path.join(td, "core.exe")], CORE_OUT, 37, pe64)
        with open(os.path.join(td, "core.exe"), "rb") as f:
            img = f.read()
        pe = int.from_bytes(img[0x3C:0x40], "little")
        check("PE32+ のヘッダ（AMD64 / 20Bh）", img[pe:pe + 6] == b"PE\0\0\x64\x86" and img[pe + 24:pe + 26] == b"\x0b\x02")
        r1, r = cc("d.c", DLL_C, "d.dll", "athlon64-pe"), cc("u.c", USE_DLL_C, "u.exe", "athlon64-pe")
        r.returncode |= r1.returncode
        r.stderr += r1.stderr
        expect_run("DLL の輸出と輸入、構造体・浮動小数点の引数", r, loader + [os.path.join(td, "u.exe"), "x", "a b"],
                   "1091 7 2 3 1 5 10 argc=3 a b\n", 3, pe64)
        r = cc("w.c", WIN_C, "w.exe", "k10-pe")
        ok, det = r.returncode == 0, r.stderr
        if ok and pe64:
            rr = run_cmd([pe64, os.path.join(td, "w.exe")])
            ok, det = rr.returncode == 9 and "72 48 72\n" in rr.stdout and "create\n" in rr.stdout, f"rc={rr.returncode} {rr.stdout} {rr.stderr}"
        check("WinMain と窓の手続き", ok, det)

        print("=== 5. SIMD ===")
        need = {"SSE2": "sse2", "SSE3": "pni", "SSSE3": "ssse3", "SSE4_1": "sse4_1", "SSE4_2": "sse4_2", "POPCNT": "popcnt", "AES": "aes"}
        for t in TARGETS:
            fs = [f for f in need if f in FEATS[t].split()]
            want = sorted(ln for f in fs for ln in EXPECT[f])
            runs = native and all(need[f] in flags for f in fs)
            for o in OPTS:
                r = cc("simd.c", SIMD_C, "simd", t, o)
                ok, det = r.returncode == 0, r.stderr
                if ok and runs:
                    got = sorted(run_cmd([os.path.join(td, "simd")]).stdout.splitlines())
                    ok, det = got == want, str(set(want) ^ set(got))
                check(f"{t} {o}: {' '.join(fs)}{'' if runs else '（翻訳だけ）'}", ok, det)
        r = cc("misc.c", MISC_C, "misc", "nehalem")
        expect_run("CMPXCHG16B と POPCNT", r, [os.path.join(td, "misc")], "1 0 10 20 10 72\n", 0, {"cx16", "popcnt"} <= flags)
        for t, h in (("x86-64", "mm3dnow"), ("x86-64", "pmmintrin"), ("athlon64", "pmmintrin"), ("nocona", "tmmintrin"), ("core2", "smmintrin"),
                     ("penryn", "nmmintrin"), ("nehalem", "wmmintrin"), ("bobcat", "mm3dnow"), ("westmere", "ammintrin"), ("k10", "tmmintrin")):
            reject(f"<{h}.h> は {t} では誤り", t, f"#include <{h}.h>\n{ok_main}", want="requires")
        reject("即値が定数でなければ誤り", "x86-64", "#include <emmintrin.h>\nint main(int n, char **v){ __m128i a = _mm_set1_epi32(n); "
               "a = _mm_shuffle_epi32(a, n); return _mm_cvtsi128_si32(a); }\n", want="constant")
        for t, want in (("athlon64-pe", "bad 0\n"), ("k10-pe", "sse4a\nbad 0\n")):
            for o in ("-O0", "-O1"):
                r = cc("amd.c", AMD_C, "amd.exe", t, o)
                expect_run(f"{t} {o}: 3DNow!{' と SSE4a' if t[0] == 'k' else ''}", r, loader + [os.path.join(td, "amd.exe")], want, 0, pe64)

        print("=== 6. 逆アセンブラ ===")
        cc("simd.c", SIMD_C, "simd.o", "westmere", "-c")
        d = disasm("simd.o")
        miss = [m for m in ("push rbp", "mov rbp, rsp", "pshufb xmm0", "pmulld xmm0", "crc32 eax", "aesenc xmm0", "pclmulqdq", "pcmpistri", "popcnt eax",
                            "haddpd", "pshufd xmm0", "cvtpd2ps", "pslldq xmm0, 05h") if m not in d]
        check(".o（SSE4.2 と AES まで）", not miss and ".byte" not in d, f"missing={miss}")
        cc("amd.c", AMD_C, "amd.o", "k10", "-c")
        d = disasm("amd.o")
        miss = [m for m in ("pfadd", "pswapd", "femms", "extrq", "insertq") if m not in d]
        check(".o（3DNow! と SSE4a）", not miss, f"missing={miss}")
        r = cc("m1.c", ok_main, "m1", "x86-64")
        check("ELF64 の実行形式", r.returncode == 0 and "ELF64" in disasm("m1") and "syscall" in disasm("m1"))
        r = cc("m1.c", ok_main, "m1.exe", "x86-64-pe")
        check("PE32+ の実行形式", r.returncode == 0 and "PE32+" in disasm("m1.exe"))

    print(f"\n=== Summary: {PASSED} passed, {FAILED} failed ===")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
